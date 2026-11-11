"""Compare saved merged/supported geometry and trace coverage back to source groups.

Read-only. Requires NumPy, SciPy, h5py and Matplotlib. Regions are explicit
anchor-frame boxes supplied in JSON; they are presentation/analysis crops only.
"""
import argparse
import html
import itertools
import json
import math
import os
from pathlib import Path
import re

import h5py
import numpy as np
from scipy.spatial import cKDTree

from analyze_registration_quality import load_scan, read_ply, require, sha256, write_csv


def region_mask(points, bounds):
    bounds = np.asarray(bounds,dtype=float)
    require(bounds.shape == (2,3) and np.isfinite(bounds).all() and np.all(bounds[1] > bounds[0]), "Invalid region bounds")
    return ((points >= bounds[0]) & (points < bounds[1])).all(axis=1)


def normals(points, workers=2, neighbors=16):
    if len(points) < 3:
        return np.tile([0.,0.,-1.],(len(points),1))
    ids = cKDTree(points).query(points,k=min(neighbors,len(points)),workers=workers)[1]
    result = np.empty_like(points)
    for start in range(0,len(points),16384):
        local = points[ids[start:start+16384]]
        local = local-local.mean(axis=1,keepdims=True)
        covariance = np.einsum("nki,nkj->nij",local,local)
        result[start:start+len(local)] = np.linalg.eigh(covariance)[1][:,:,0]
    return result


def rotation(yaw):
    c,s = math.cos(math.radians(yaw)),math.sin(math.radians(yaw))
    return np.array([[c,0,s],[0,1,0],[-s,0,c]])


def rasterize(points, intensity, bounds, yaw=0, size=(660,820), radius_mm=.12):
    """Orthographic z-buffer; ties keep the earlier point. Shared physical viewport."""
    width,height = size
    r = rotation(yaw)
    bounds = np.asarray(bounds,dtype=float)
    center = bounds.mean(axis=0)
    corners = np.array(list(itertools.product(*zip(bounds[0],bounds[1]))))
    view_corners = (corners-center)@r.T
    lower,upper = view_corners[:,:2].min(axis=0),view_corners[:,:2].max(axis=0)
    scale = max((upper[0]-lower[0])/(width-16),(upper[1]-lower[1])/(height-16),1e-6)
    image = np.full((height,width,3),[25,30,36],dtype=np.uint8)
    if not len(points):
        return image
    view = (points-center)@r.T
    u = np.rint((view[:,0]-(lower[0]+upper[0])/2)/scale+width/2).astype(int)
    v = np.rint((view[:,1]-(lower[1]+upper[1])/2)/scale+height/2).astype(int)
    ids,keys,zvalues = [],[],[]
    radius = int(math.ceil(radius_mm/scale))
    for dy in range(-radius,radius+1):
        for dx in range(-radius,radius+1):
            if dx*dx+dy*dy > (radius_mm/scale)**2 and (dx or dy):
                continue
            x,y = u+dx,v+dy
            valid = (x >= 0) & (x < width) & (y >= 0) & (y < height)
            index = np.flatnonzero(valid)
            ids.append(index); keys.append(y[index]*width+x[index]); zvalues.append(view[index,2])
    if not ids:
        return image
    ids,keys,zvalues = np.concatenate(ids),np.concatenate(keys),np.concatenate(zvalues)
    if not len(ids):
        return image
    order = np.lexsort((ids,zvalues,keys))
    ordered_keys = keys[order]
    first = np.r_[True,np.diff(ordered_keys) != 0]
    chosen = order[first]
    grey = np.clip(np.rint(intensity[ids[chosen]]*255),0,255).astype(np.uint8)
    image.reshape(-1,3)[keys[chosen]] = grey[:,None]
    return image


def shade(normal, yaw):
    value = normal@rotation(yaw).T
    value = value*np.where(value[:,2] > 0,-1.,1.)[:,None]
    light = np.array([-.25,-.35,-1.]); light /= np.linalg.norm(light)
    return .23+.72*np.maximum(0,value@light)


def save_comparison(path, merged, supported, merged_normals, supported_normals, bounds, views, title, size):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    fig,axes = plt.subplots(len(views),2,figsize=(12,5*len(views)),squeeze=False,layout="constrained")
    for row,yaw in enumerate(views):
        for column,(p,n,label) in enumerate(((merged,merged_normals,"Ordinary merged"),(supported,supported_normals,"Visibility supported"))):
            image = rasterize(p,shade(n,yaw),bounds,yaw,size)
            axes[row,column].imshow(image)
            axes[row,column].set_title(f"{label} | yaw {yaw:g} deg | {len(p):,} points")
            axes[row,column].axis("off")
    fig.suptitle(title+"\nSame camera, scale, point radius and lighting; no XYZ smoothing")
    fig.savefig(path,dpi=130)
    plt.close(fig)


def coverage(points, distances, threshold, voxel_mm):
    if not len(points):
        return {"points":0,"occupied_voxels":0,"within_fraction":None,"uncovered_points":0,"p95_mm":None,"maximum_mm":None}
    cells = np.unique(np.floor(points/voxel_mm).astype(np.int64),axis=0)
    return {"points":len(points),"occupied_voxels":len(cells),
            "within_fraction":float(np.mean(distances <= threshold)),"uncovered_points":int(np.count_nonzero(distances > threshold)),
            "p95_mm":float(np.quantile(distances,.95)),"maximum_mm":float(distances.max())}


def fusion_labels(path, count):
    with h5py.File(path,"r") as stream:
        masks = [stream[key][:].ravel().astype(bool) for key in ("good","bad","unknown")]
    require(all(len(mask) == count for mask in masks), "Fusion/source count mismatch")
    require(np.all(sum(mask.astype(int) for mask in masks) == 1), "Fusion labels do not partition observations")
    return masks


def write_report(output, result):
    esc = lambda value: html.escape(str(value),quote=True)
    fmt = lambda value: "—" if value is None else f"{value:.5f}"
    rows = []
    for region in result["regions"]:
        m,s = region["merged_to_supported"],region["supported_to_merged"]
        rows.append("<tr>"+"".join(f"<td>{cell}</td>" for cell in (esc(region["label"]),str(m["points"]),str(s["points"]),
            fmt(m["within_fraction"]*100) if m["within_fraction"] is not None else "—",str(m["uncovered_points"]),fmt(m["p95_mm"]),
            str(m["occupied_voxels"]),str(s["occupied_voxels"])))+"</tr>")
    figures = "".join(f'<h2>{esc(region["label"])}</h2><p>锚帧区域范围：{esc(region["bounds"])}</p><img src="{esc(region["image"])}">'
                      for region in result["regions"])
    trace_rows = []
    for record in result["flagged_traces"]:
        trace_rows.append("<tr>"+"".join(f"<td>{cell}</td>" for cell in (
            f"{record['source_id']:03d}→{record['target_id']:03d}",str(record["points"]),str(record["saved_supported"]),
            str(record["saved_conflicting"]),str(record["saved_uncertain"]),
            fmt(record["within_supported_fraction"]*100) if record["within_supported_fraction"] is not None else "—",fmt(record["p95_supported_distance_mm"])))+"</tr>")
    top_rows = []
    for region in result["regions"]:
        contributions = sorted([row for row in result["source_contributions"] if row["region"] == region["name"]],
                               key=lambda row:(-row["uncovered_observations"],row["group_id"]))[:5]
        for row in contributions:
            top_rows.append("<tr>"+"".join(f"<td>{esc(row[key])}</td>" for key in
                ("region","group_id","observations","uncovered_observations","uncovered_supported","uncovered_conflicting","uncovered_uncertain"))+"</tr>")
    output.joinpath("summary.json").write_text(json.dumps(result,ensure_ascii=False,indent=2,allow_nan=False),encoding="utf-8")
    write_csv(output/"source_contributions.csv",result["source_contributions"])
    if result["flagged_traces"]:
        write_csv(output/"flagged_traces.csv",result["flagged_traces"])
    output.joinpath("index.html").write_text('''<!doctype html><html lang="zh-CN"><meta charset="utf-8"><title>普通合并与支持融合对比</title>
<style>body{font:16px system-ui;max-width:1400px;margin:28px auto;padding:0 20px;color:#203040}p{line-height:1.7}
table{border-collapse:collapse;width:100%;margin:18px 0}td,th{border:1px solid #d2dde7;padding:8px;text-align:right}th{background:#edf3f7}img{max-width:100%}</style>
<h1>普通合并与可见性支持融合对比</h1><p>使用同一套保存位姿，同角度、比例、光照与点半径绘制。仅估计法向用于光照，不平滑 XYZ。
全场图保留所有输出点；主体与局部图使用下列明确的人工区域，不表示精确解剖分割。所有范围都是首组相机锚帧毫米坐标。</p>
<p>覆盖比例表示普通合并点在支持融合中有 ≤ '''+fmt(result["coverage_mm"])+''' mm 近邻，不等于尺寸准确率；缺少覆盖也不能自动判为坏点或真实孔洞。
输出分别经过体素平均，支持融合不是普通合并点的严格子集，不能把输出点数相减解释为删除的原始点数。原始观测是否参与融合以保存分类为准，近邻覆盖仅说明附近有输出几何。固定零原点体素数仅用于统一空间覆盖比较。
来源表统计原始观测，跨组会重复看到同一表面，不是唯一表面点数。</p>
<p><a href="summary.json">完整统计/区域参数</a> · <a href="source_contributions.csv">全部来源组 CSV</a> · <a href="input_manifest.json">输入哈希</a></p>
<h2>全场同视角</h2><img src="scene.png"><h2>主体同视角</h2><img src="object.png">
<h2>局部覆盖</h2><div style="overflow-x:auto"><table><tr><th>区域</th><th>普通输出点</th><th>支持输出点</th><th>近邻覆盖/%</th><th>未覆盖普通点</th><th>近邻P95/mm</th><th>普通体素</th><th>支持体素</th></tr>'''+"".join(rows)+"</table></div>"+figures+
        '<h2>较大配对距离点在最终输出中的去向</h2><p>沿用上一轮逐点诊断中候选近邻距离 &gt;1 mm 的点；仅追踪，不额外删点。已有融合标签为保存结果，不是新推断的真值。</p>'
        '<table><tr><th>源→目标</th><th>观测数</th><th>已有支持</th><th>已有冲突</th><th>支持不足</th><th>支持输出近邻覆盖/%</th><th>支持输出距离P95/mm</th></tr>'+"".join(trace_rows)+"</table>"+
        '<h2>各区域未覆盖观测最多的来源组</h2><table><tr><th>区域</th><th>组</th><th>观测数</th><th>未覆盖观测</th><th>其中已有支持</th><th>其中已有冲突</th><th>其中支持不足</th></tr>'+"".join(top_rows)+
        "</table><p>分析前后输入 SHA256 核对一致；不修改点云、位姿、融合配置或原始图像。</p></html>",encoding="utf-8")


def compare(report, cloud_dir, fusion_dir, merged_path, supported_path, regions_path, output,
            diagnostic_dir=None, coverage_mm=.5, voxel_mm=.2, workers=2, image_size=(660,820)):
    require(all(math.isfinite(value) and value > 0 for value in (coverage_mm,voxel_mm)), "Positive finite distances required")
    require(workers >= 1 and min(image_size) > 32, "Invalid rendering/query budget")
    _,groups,paths,poses,_,_,inputs = load_scan(report,cloud_dir)
    config = json.loads(Path(regions_path).read_text(encoding="utf-8-sig"))
    require(config["regions"] and len({r["name"] for r in config["regions"]}) == len(config["regions"]), "Distinct regions required")
    for region in [config["object"],*config["regions"]]:
        region_mask(np.empty((0,3)),region["bounds"])
        if "name" in region:
            require(re.fullmatch(r"[A-Za-z0-9_-]+",region["name"]) is not None, "Invalid region name")
            require(region["name"] not in ("scene","object"), "Reserved region name")
    fusion_paths = {key:Path(fusion_dir)/f"{groups[key]['name']}_visibility.mat" for key in groups}
    diagnostic_paths = sorted(Path(diagnostic_dir).glob("direction_*.npz")) if diagnostic_dir else []
    diagnostic_metadata = []
    if diagnostic_dir:
        info_path = Path(diagnostic_dir)/"summary.json"
        info = json.loads(info_path.read_text(encoding="utf-8-sig"))
        require(Path(info["source_report"]).resolve() == Path(report).resolve(), "Diagnostic belongs to another scan")
        require(diagnostic_paths, "No per-point diagnostics found")
        manifest_path = Path(diagnostic_dir)/"input_manifest.json"
        diagnostic_inputs = json.loads(manifest_path.read_text(encoding="utf-8-sig"))
        for path in [Path(report),*paths.values()]:
            require(diagnostic_inputs.get(str(path.resolve())) == sha256(path), "Diagnostic source inputs changed")
        diagnostic_metadata.extend([info_path,manifest_path])
    input_paths = list(dict.fromkeys([*inputs,Path(merged_path),Path(supported_path),Path(regions_path),*fusion_paths.values(),*diagnostic_paths,*diagnostic_metadata]))
    manifest = {str(path.resolve()):sha256(path) for path in input_paths}
    output = Path(output).resolve()
    require(not output.exists(), "Choose a new output directory")
    require(all(output != path.parent.resolve() and path.parent.resolve() not in output.parents for path in paths.values()),
            "Output must be outside source cloud directories")
    output.mkdir(parents=True)
    os.environ.setdefault("MPLCONFIGDIR",str(output/"_matplotlib"))
    merged,supported = read_ply(merged_path),read_ply(supported_path)
    merged_tree,supported_tree = cKDTree(merged),cKDTree(supported)
    forward = supported_tree.query(merged,workers=workers)[0]
    backward = merged_tree.query(supported,workers=workers)[0]
    nmerged,nsupported = normals(merged,workers),normals(supported,workers)
    full_bounds = np.array([np.minimum(merged.min(axis=0),supported.min(axis=0)),np.maximum(merged.max(axis=0),supported.max(axis=0))])
    full_bounds[1] += .001
    save_comparison(output/"scene.png",merged,supported,nmerged,nsupported,full_bounds,[0,90],"Full scene (uncropped)",image_size)
    object_bounds = config["object"]["bounds"]
    a,b = region_mask(merged,object_bounds),region_mask(supported,object_bounds)
    save_comparison(output/"object.png",merged[a],supported[b],nmerged[a],nsupported[b],object_bounds,[0,90,-45],"Object box (explicit crop)",image_size)
    regions = []
    for region in config["regions"]:
        a,b = region_mask(merged,region["bounds"]),region_mask(supported,region["bounds"])
        filename = region["name"]+".png"
        save_comparison(output/filename,merged[a],supported[b],nmerged[a],nsupported[b],region["bounds"],[0,90],region["name"]+" (explicit crop)",image_size)
        regions.append({**region,"image":filename,"merged_to_supported":coverage(merged[a],forward[a],coverage_mm,voxel_mm),
                        "supported_to_merged":coverage(supported[b],backward[b],coverage_mm,voxel_mm)})
    contributions,traces = [],[]
    for key,group in sorted(groups.items()):
        local = read_ply(paths[key])
        require(len(local) == int(group["localPoints"]), "Source/report point count mismatch")
        r,t = poses[key]
        global_points = local@r+t
        good,bad,unknown = fusion_labels(fusion_paths[key],len(local))
        masks = [region_mask(global_points,region["bounds"]) for region in regions]
        selected = np.logical_or.reduce(masks)
        near = np.full(len(local),np.nan)
        near[selected] = supported_tree.query(global_points[selected],workers=workers)[0]
        for region,mask in zip(regions,masks):
            uncovered = mask & (near > coverage_mm)
            contributions.append({"region":region["name"],"group_id":key,"observations":int(mask.sum()),
                "saved_supported":int((mask&good).sum()),"saved_conflicting":int((mask&bad).sum()),"saved_uncertain":int((mask&unknown).sum()),
                "uncovered_observations":int(uncovered.sum()),"uncovered_supported":int((uncovered&good).sum()),
                "uncovered_conflicting":int((uncovered&bad).sum()),"uncovered_uncertain":int((uncovered&unknown).sum())})
        for path in diagnostic_paths:
            _,source,target = path.stem.split("_")
            if int(source) != key:
                continue
            with np.load(path) as data:
                require(len(data["code"]) == len(local), "Diagnostic/source count mismatch")
                flagged = (data["code"] == 0) & (data["nearest_mm"] > 1)
            distances = supported_tree.query(global_points[flagged],workers=workers)[0]
            traces.append({"source_id":key,"target_id":int(target),"points":int(flagged.sum()),
                "saved_supported":int((flagged&good).sum()),"saved_conflicting":int((flagged&bad).sum()),"saved_uncertain":int((flagged&unknown).sum()),
                "within_supported_fraction":float(np.mean(distances <= coverage_mm)) if len(distances) else None,
                "p95_supported_distance_mm":float(np.quantile(distances,.95)) if len(distances) else None})
        print(f"Traced {group['name']}: {len(local):,} observations",flush=True)
    require(all(sha256(Path(path)) == digest for path,digest in manifest.items()), "Input changed during comparison")
    result = {"source_report":str(Path(report).resolve()),"coverage_mm":coverage_mm,"voxel_mm":voxel_mm,
        "merged_points":len(merged),"supported_points":len(supported),"source_observations":sum(int(g["localPoints"]) for g in groups.values()),
        "source_groups":len(groups),"object_bounds":object_bounds,"source_hashes_unchanged":True,"input_files":len(manifest),
        "regions":regions,"source_contributions":contributions,"flagged_traces":traces,
        "full_scene_merged_to_supported":coverage(merged,forward,coverage_mm,voxel_mm),
        "full_scene_supported_to_merged":coverage(supported,backward,coverage_mm,voxel_mm)}
    (output/"input_manifest.json").write_text(json.dumps(manifest,indent=2),encoding="utf-8")
    write_report(output,result)
    print(f"Report: {output/'index.html'}",flush=True)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("report","cloud-dir","fusion-dir","merged","supported","regions","output"):
        parser.add_argument("--"+name,type=Path,required=True)
    parser.add_argument("--diagnostic-dir",type=Path)
    parser.add_argument("--coverage-mm",type=float,default=.5)
    parser.add_argument("--workers",type=int,default=2)
    args = parser.parse_args()
    try:
        compare(args.report,args.cloud_dir,args.fusion_dir,args.merged,args.supported,args.regions,args.output,
                args.diagnostic_dir,args.coverage_mm,workers=args.workers)
    except (ValueError,KeyError,OSError,TypeError) as error:
        parser.exit(1,f"Comparison failed: {error}\n")


if __name__ == "__main__":
    main()
