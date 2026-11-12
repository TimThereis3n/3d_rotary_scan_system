"""Offline single-position detail trial; preserves the saved supported geometry.

Requires NumPy, SciPy, h5py, Pillow and Matplotlib. Does not run ICP or change
the engine, saved classifications, poses or default fusion policy.
"""
import argparse
from dataclasses import asdict, dataclass
import html
import itertools
import json
import math
import os
from pathlib import Path
import re

import h5py
import numpy as np
from PIL import Image
from scipy.io import loadmat
from scipy.sparse import coo_matrix
from scipy.sparse.csgraph import connected_components
from scipy.spatial import cKDTree

from analyze_registration_quality import load_scan, read_ply, require, sha256, write_csv
from compare_fusion_outputs import fusion_labels, normals, rasterize, region_mask, shade
from validate_common_visibility import read_camera, read_depth


@dataclass(frozen=True)
class Policy:
    normalized_modulation: float = .6
    closure: float = .1
    amplitude: float = 8.
    contrast: float = 20.
    saturation: float = 245.
    neighbors: int = 8
    neighborhood_mm: float = .5
    plane_rms_mm: float = .06
    thickness_ratio: float = .05
    view_cosine: float = .3
    attachment_mm: float = 1.5
    voxel_mm: float = .2
    anchor_voxel_mm: float = .5

    def validate(self):
        values = asdict(self)
        require(all(math.isfinite(v) and v > 0 for v in values.values()), "Positive finite policy values required")
        require(isinstance(self.neighbors,int) and self.neighbors >= 3, "At least three neighbors required")
        require(self.thickness_ratio < 1 and self.view_cosine < 1 and self.saturation <= 255, "Invalid policy bounds")


def optical_metrics(samples):
    """Floating arithmetic follows decode_t16_cyclic.m, without phase recovery."""
    p1,p2,p3,p4,white,black = np.asarray(samples,dtype=float)
    amplitude = .5*np.hypot(p4-p2,p1-p3)
    contrast = white-black
    return {"amplitude":amplitude,"contrast":contrast,
            "normalized_modulation":2*amplitude/np.maximum(contrast,1),
            "closure":np.abs(p1+p3-p2-p4)/np.maximum(4*amplitude,1),
            "maximum_intensity":np.max(samples,axis=0)}


def optical_mask(metrics, policy):
    return ((metrics["amplitude"] >= policy.amplitude) & (metrics["contrast"] >= policy.contrast)
            & (metrics["normalized_modulation"] >= policy.normalized_modulation)
            & (metrics["closure"] <= policy.closure) & (metrics["maximum_intensity"] < policy.saturation))


def local_geometry(points, query_indices, policy, workers=2):
    """PCA of source-view measured coordinates only; never moves a source point."""
    if len(points) < policy.neighbors or not len(query_indices):
        return np.zeros(len(query_indices),dtype=bool),np.full(len(query_indices),np.nan)
    distance,ids = cKDTree(points).query(points[query_indices],k=policy.neighbors,workers=workers)
    accepted = np.zeros(len(query_indices),dtype=bool)
    rms = np.zeros(len(query_indices))
    for start in range(0,len(ids),8192):
        selected = slice(start,start+8192)
        nearby = points[ids[selected]]
        centered = nearby-nearby.mean(axis=1,keepdims=True)
        covariance = np.einsum("nki,nkj->nij",centered,centered)/policy.neighbors
        eigenvalues,eigenvectors = np.linalg.eigh(covariance)
        eigenvalues = np.maximum(eigenvalues,0)
        rms[selected] = np.sqrt(eigenvalues[:,0])
        direction = points[query_indices[selected]]
        facing = np.abs(np.sum(eigenvectors[:,:,0]*direction,axis=1))/np.maximum(np.linalg.norm(direction,axis=1),1e-12)
        accepted[selected] = ((distance[selected,-1] <= policy.neighborhood_mm) & (rms[selected] <= policy.plane_rms_mm)
            & (eigenvalues[:,1] > 1e-8) & (eigenvalues[:,0] <= policy.thickness_ratio*eigenvalues[:,1])
            & (facing >= policy.view_cosine))
    return accepted,rms


def single_position_mask(unknown, support, conflict):
    require(support.shape == conflict.shape and support.ndim == 2 and support.shape[0] == len(unknown), "Invalid vote dimensions")
    return unknown & (support.sum(axis=1) == 1) & ~conflict.any(axis=1)


def additions(points, supported, voxel_mm):
    """Average candidate observations in a fixed grid; existing cells stay intact."""
    if not len(points):
        return np.empty((0,3)),np.empty((0,3),dtype=np.int64),np.array([],dtype=np.int64)
    cells,inverse,counts = np.unique(np.floor(points/voxel_mm).astype(np.int64),axis=0,return_inverse=True,return_counts=True)
    centroids = np.column_stack([np.bincount(inverse,weights=points[:,axis])/counts for axis in range(3)])
    existing = {tuple(cell) for cell in np.floor(supported/voxel_mm).astype(np.int64)}
    keep = np.array([tuple(cell) not in existing for cell in cells])
    return centroids[keep],cells[keep],counts[keep]


def largest_component(points, voxel_mm):
    """26-connected occupied grid, choosing the component with most saved points."""
    cells,inverse,counts = np.unique(np.floor(points/voxel_mm).astype(np.int64),axis=0,return_inverse=True,return_counts=True)
    pairs = cKDTree(cells).query_pairs(math.sqrt(3)+1e-6,output_type="ndarray")
    graph = coo_matrix((np.ones(len(pairs),dtype=np.uint8),(pairs[:,0],pairs[:,1])),shape=(len(cells),len(cells))).tocsr()
    number,labels = connected_components(graph,directed=False)
    weights = np.bincount(labels,weights=counts)
    selected = labels[inverse] == np.argmax(weights)
    return selected,{"components":int(number),"anchor_points":int(selected.sum()),"excluded_anchor_points":int((~selected).sum())}


def write_ply(path, points):
    values = np.asarray(points,dtype="<f8")
    with Path(path).open("wb") as stream:
        stream.write((f"ply\nformat binary_little_endian 1.0\nelement vertex {len(points)}\n"
                      "property double x\nproperty double y\nproperty double z\nend_header\n").encode("ascii"))
        stream.write(values.tobytes())


def read_measurements(folder, u, v, shape):
    samples = []
    for name in ("PS1","PS2","PS3","PS4","White","Black"):
        with Image.open(folder/(name+".bmp")) as frame:
            data = np.asarray(frame)
            require(data.shape == shape and data.dtype == np.uint8, "Expected matching 8-bit grayscale raw frames")
            samples.append(data[v,u].astype(float))
    return optical_metrics(np.array(samples))


def draw(path, clouds, normal_arrays, bounds, views, crop=True, size=(620,750)):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    fig,axes = plt.subplots(len(views),3,figsize=(16,5*len(views)),squeeze=False,layout="constrained")
    for row,yaw in enumerate(views):
        for column,(label,points) in enumerate(clouds.items()):
            mask = region_mask(points,bounds) if crop else np.ones(len(points),dtype=bool)
            axes[row,column].imshow(rasterize(points[mask],shade(normal_arrays[label][mask],yaw),bounds,yaw,size))
            axes[row,column].set_title(f"{label} | yaw {yaw:g} deg | {mask.sum():,} points")
            axes[row,column].axis("off")
    fig.suptitle("Same camera, scale, radius and lighting; source coordinates preserved before added-layer voxel averaging")
    fig.savefig(path,dpi=120)
    plt.close(fig)


def evaluate(merged, supported, trial, added, config, workers):
    before = cKDTree(supported).query(merged,workers=workers)[0]
    after = cKDTree(trial).query(merged,workers=workers)[0]
    rows = []
    for region in [{"name":"full_scene","bounds":None},*config["regions"],{"name":"outside_object","bounds":None}]:
        name = region["name"]
        masks = [np.ones(len(p),dtype=bool) if region["bounds"] is None else region_mask(p,region["bounds"]) for p in (merged,supported,trial,added)]
        if name == "outside_object":
            masks = [~region_mask(p,config["object"]["bounds"]) for p in (merged,supported,trial,added)]
        m,s,t,a = masks
        count = int(m.sum())
        rows.append({"region":name,"ordinary_points":count,"supported_points":int(s.sum()),"trial_points":int(t.sum()),
            "added_points":int(a.sum()),"supported_coverage_percent":float(np.mean(before[m] <= .5)*100) if count else None,
            "trial_coverage_percent":float(np.mean(after[m] <= .5)*100) if count else None,
            "recovered_ordinary_points":int(np.count_nonzero((before[m] > .5) & (after[m] <= .5))),
            "supported_p95_mm":float(np.quantile(before[m],.95)) if count else None,
            "trial_p95_mm":float(np.quantile(after[m],.95)) if count else None})
    return rows


def run(report, cloud_dir, maps_dir, capture_dir, fusion_dir, merged_path, supported_path, camera_path,
        regions_path, output, policy=Policy(), workers=2, render=True, connected_anchors=True):
    policy.validate()
    require(isinstance(workers,int) and workers > 0, "Positive worker count required")
    _,groups,paths,poses,_,_,inputs = load_scan(report,cloud_dir)
    config = json.loads(Path(regions_path).read_text(encoding="utf-8-sig"))
    names = [region["name"] for region in config["regions"]]
    require(names and len(set(names)) == len(names), "Distinct regions required")
    for region in [config["object"],*config["regions"]]:
        region_mask(np.empty((0,3)),region["bounds"])
    require(all(re.fullmatch(r"[A-Za-z0-9_-]+",name) and name not in ("scene","object","full_scene","outside_object") for name in names), "Invalid/reserved region name")
    camera = read_camera(camera_path)
    group_inputs = {}
    for key,group in groups.items():
        name = group["name"]
        folder = Path(capture_dir)/name
        group_inputs[key] = [Path(maps_dir)/name/"continuous_mapping.mat",Path(fusion_dir)/(name+"_visibility.mat"),
            Path(maps_dir)/name/"reconstruction_stats.mat",*[folder/(frame+".bmp") for frame in ("PS1","PS2","PS3","PS4","White","Black")]]
    input_paths = list(dict.fromkeys([*inputs,Path(camera_path),Path(regions_path),Path(merged_path),Path(supported_path),
                                    *itertools.chain.from_iterable(group_inputs.values())]))
    manifest = {str(path.resolve()):sha256(path) for path in input_paths}
    output = Path(output).resolve()
    require(not output.exists(), "Choose a new output directory")
    protected_dirs = [Path(cloud_dir),Path(maps_dir),Path(capture_dir),Path(fusion_dir),Path(merged_path).parent,Path(supported_path).parent]
    require(all(output != folder.resolve() and folder.resolve() not in output.parents for folder in protected_dirs), "Output must be outside source directories")
    output.mkdir(parents=True)
    os.environ.setdefault("MPLCONFIGDIR",str(output/"_matplotlib"))
    merged,supported = read_ply(merged_path),read_ply(supported_path)
    tree = cKDTree(supported)
    anchor_mask,anchor_info = largest_component(supported,policy.anchor_voxel_mm)
    if not connected_anchors:
        anchor_mask = np.ones(len(supported),dtype=bool)
    anchor_tree = cKDTree(supported[anchor_mask])
    candidates,source_rows = [],[]
    # Strict thresholds provide a fixed sensitivity control, independent of ROI results.
    strict_policy = Policy(**{**asdict(policy),"normalized_modulation":max(.8,policy.normalized_modulation),"attachment_mm":min(.75,policy.attachment_mm)})
    strict_candidates = []
    for key,group in sorted(groups.items()):
        depth_path,vote_path,stats_path,*_ = group_inputs[key]
        stats = loadmat(stats_path,simplify_cells=True)
        stored_path = Path(str(stats["inputDir"]).replace("\\\\","\\"))
        require(stored_path.resolve() == (Path(capture_dir)/group["name"]).resolve() and int(stats["frameCount"]) == 16,
                "Capture/reconstruction provenance mismatch")
        local = read_ply(paths[key])
        depth,evidence = read_depth(depth_path,camera)
        pixel_ids = np.flatnonzero(np.isfinite(depth).ravel(order="F"))
        require(len(pixel_ids) == len(local) == int(group["localPoints"]), "Depth/PLY/report count mismatch")
        v,u = np.unravel_index(pixel_ids,depth.shape,order="F")
        require(np.max(np.abs(local[:,2]-depth[v,u])) < 1e-4 and
                np.max(np.abs(camera.project(local)-np.column_stack((u,v)))) < .01, "Depth/PLY pixel ordering mismatch")
        good,bad,unknown = fusion_labels(vote_path,len(local))
        with h5py.File(vote_path,"r") as stream:
            support = stream["support"][:].T.astype(bool)
            conflict = stream["conflict"][:].T.astype(bool)
        base = single_position_mask(unknown,support,conflict) & evidence[v,u]
        index = np.flatnonzero(base)
        metrics = read_measurements(Path(capture_dir)/group["name"],u[index],v[index],depth.shape)
        optical = optical_mask(metrics,policy)
        direct_ids = np.flatnonzero(evidence[v,u])
        direct_index = np.full(len(local),-1,dtype=np.int64)
        direct_index[direct_ids] = np.arange(len(direct_ids))
        geometry,rms = local_geometry(local[direct_ids],direct_index[index],policy,workers)
        r,t = poses[key]
        world = local[index]@r+t
        distance = anchor_tree.query(world,workers=workers)[0]
        selected = optical & geometry & (distance <= policy.attachment_mm)
        strict = optical_mask(metrics,strict_policy) & geometry & (distance <= strict_policy.attachment_mm)
        candidates.append(world[selected]); strict_candidates.append(world[strict])
        np.savez_compressed(output/(group["name"]+"_candidates.npz"),source_indices=index,
            selected=selected,strict_selected=strict,attachment_distance_mm=distance,plane_rms_mm=rms,
            geometry=geometry,**metrics)
        source_rows.append({"group_id":key,"source_points":len(local),"unknown_points":int(unknown.sum()),
            "single_position_direct_no_conflict":len(index),"optical_pass":int(optical.sum()),
            "geometry_pass":int(geometry.sum()),"both_pass":int((optical&geometry).sum()),
            "selected_observations":int(selected.sum()),"strict_observations":int(strict.sum())})
        print(f"{group['name']}: {selected.sum():,} candidates from {unknown.sum():,} uncertain observations",flush=True)
    candidate_points = np.concatenate(candidates)
    added,cells,counts = additions(candidate_points,supported,policy.voxel_mm)
    strict_added,_,_ = additions(np.concatenate(strict_candidates),supported,policy.voxel_mm)
    trial = np.concatenate([supported,added])
    strict_trial = np.concatenate([supported,strict_added])
    write_ply(output/"trial_supported_plus_details.ply",trial)
    write_ply(output/"candidate_details.ply",added)
    write_ply(output/"strict_supported_plus_details.ply",strict_trial)
    np.savez_compressed(output/"added_voxels.npz",cells=cells,observations=counts)
    rows = evaluate(merged,supported,trial,added,config,workers)
    strict_rows = evaluate(merged,supported,strict_trial,strict_added,config,workers)
    if render:
        clouds = {"Ordinary merged":merged,"Visibility supported":supported,"Supported + candidate details":trial}
        ns = {name:normals(points,workers) for name,points in clouds.items()}
        full_bounds = np.array([np.minimum(merged.min(axis=0),trial.min(axis=0)),np.maximum(merged.max(axis=0),trial.max(axis=0))+.001])
        draw(output/"scene.png",clouds,ns,full_bounds,[0,90],crop=False)
        draw(output/"object.png",clouds,ns,config["object"]["bounds"],[0,90,-45])
        for region in config["regions"]:
            draw(output/(region["name"]+".png"),clouds,ns,region["bounds"],[0,90])
    distances = tree.query(added,workers=workers)[0] if len(added) else np.array([])
    ordinary_distance = cKDTree(merged).query(added,workers=workers)[0] if len(added) else np.array([])
    result = {"source_report":str(Path(report).resolve()),"policy":asdict(policy),"strict_policy":asdict(strict_policy),
        "connected_anchors":connected_anchors,"anchor_info":anchor_info,
        "regions":config,"source_groups":len(groups),"source_observations":sum(int(g["localPoints"]) for g in groups.values()),
        "supported_points":len(supported),"added_points":len(added),"strict_added_points":len(strict_added),
        "trial_points":len(trial),"source_counts":source_rows,"coverage":rows,"strict_coverage":strict_rows,
        "added_distance_to_supported_p95_mm":float(np.quantile(distances,.95)) if len(distances) else None,
        "added_distance_to_ordinary_p95_mm":float(np.quantile(ordinary_distance,.95)) if len(distances) else None,
        "added_farther_than_0_5mm_from_ordinary":int(np.count_nonzero(ordinary_distance > .5)),
        "source_hashes_unchanged":True,"input_files":len(manifest)}
    require(all(sha256(Path(path)) == digest for path,digest in manifest.items()), "Input changed during trial")
    (output/"summary.json").write_text(json.dumps(result,ensure_ascii=False,indent=2,allow_nan=False),encoding="utf-8")
    (output/"input_manifest.json").write_text(json.dumps(manifest,indent=2),encoding="utf-8")
    write_csv(output/"source_counts.csv",source_rows)
    write_csv(output/"coverage.csv",rows)
    write_csv(output/"strict_coverage.csv",strict_rows)
    report_html(output,result,render)
    print(f"Trial report: {output/'index.html'}",flush=True)
    return result


def report_html(output, result, render):
    esc = lambda value:html.escape(str(value))
    fmt = lambda value:"—" if value is None else f"{value:.5f}"
    header = "<tr>"+"".join(f"<th>{title}</th>" for title in ("范围","普通点数","支持点数","试验点数","新增点数","支持覆盖/%","试验覆盖/%","恢复普通点数"))+"</tr>"
    def table(rows):
        return "<table>"+header+"".join("<tr>"+"".join(f"<td>{v}</td>" for v in (esc(row["region"]),row["ordinary_points"],row["supported_points"],row["trial_points"],row["added_points"],
            fmt(row["supported_coverage_percent"]),fmt(row["trial_coverage_percent"]),row["recovered_ordinary_points"]))+"</tr>" for row in rows)+"</table>"
    figures = "".join(f'<h2>{esc(label)}</h2><img src="{esc(name)}.png">' for name,label in
        [("scene","全场，未裁剪"),("object","主体人工范围"),*[(r["name"],r["label"]) for r in result["regions"]["regions"]]]) if render else ""
    page = '''<!doctype html><html lang="zh-CN"><meta charset="utf-8"><title>单方位细节保留试验</title>
<style>body{font:16px system-ui;max-width:1500px;margin:28px auto;padding:0 20px;color:#203040}p{line-height:1.7}img{max-width:100%}table{border-collapse:collapse;width:100%}td,th{border:1px solid #ccd8e3;padding:8px;text-align:right}th{background:#edf3f7}</style>
<h1>单方位细节保留：独立离线试验</h1><p>候选来自已有 unknown 层，仅有一个转台方位支持、没有任何已保存冲突，且有直接测量标记。
重新读取六帧原图核对调制度、闭合误差、对比度和饱和；在源视角检查密度、PCA 平面厚度和视向，再限定候选靠近已支持表面。默认以支持点云占据体素的26连通分量中点数最多的一部分作为附着参考，所有原有支持点仍保留。
所有筛选在全场一致应用；人工区域只用于展示与统计。
现有支持点逐点保持，候选单独按固定零原点体素平均，忽略已有支持占据的体素；没有插值补面。输出无颜色 XYZ。</p>
<p>新增候选不等于可靠真值：直接测量和局部连续不能证明没有系统误差，单方位没有新增跨方位验证。
≤0.5mm 近邻覆盖只说明普通输出附近有试验几何，不是准确率或真实孔洞尺寸。框外计数是背景风险代理，框外也可能包含主体，框内也可能含散点；不能称为背景误删率。
试验没有改动原点云、ICP、位姿、融合分类或 GUI 默认。</p>
<p><a href="summary.json">参数与全部统计</a> · <a href="source_counts.csv">来源/筛选计数</a> · <a href="coverage.csv">覆盖 CSV</a> · <a href="input_manifest.json">输入哈希</a> ·
<a href="trial_supported_plus_details.ply">试验模型</a> · <a href="candidate_details.ply">候选新增层</a> · <a href="strict_supported_plus_details.ply">严格对照模型</a></p>'''
    page += f'<h2>主试验：新增 {result["added_points"]:,} 点</h2>'+table(result["coverage"])
    page += '<p>仅以最大连通部分作为附着参考：'+esc(result["connected_anchors"])+"；分量信息："+esc(result["anchor_info"])+"。该规则假定主体是主要连通对象，多物体/断裂模型不一定适用。</p>"
    page += f'<h2>严格对照：新增 {result["strict_added_points"]:,} 点</h2><p>仅将调制度下限提高至 '+fmt(result["strict_policy"]["normalized_modulation"])+"、附着距离收紧至 "+fmt(result["strict_policy"]["attachment_mm"])+" mm，其余规则相同。</p>"+table(result["strict_coverage"])
    page += figures+"<h2>主试验参数</h2><pre>"+esc(json.dumps(result["policy"],indent=2))+"</pre><p>分析前后全部输入 SHA256 一致。</p></html>"
    (output/"index.html").write_text(page,encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("report","cloud-dir","maps-dir","capture-dir","fusion-dir","merged","supported","camera","regions","output"):
        parser.add_argument("--"+name,type=Path,required=True)
    parser.add_argument("--workers",type=int,default=2)
    parser.add_argument("--no-render",action="store_true")
    parser.add_argument("--all-support-anchors",action="store_true",help="Ablation: also allow attachment to disconnected supported clutter")
    args = parser.parse_args()
    try:
        run(args.report,args.cloud_dir,args.maps_dir,args.capture_dir,args.fusion_dir,args.merged,args.supported,args.camera,
            args.regions,args.output,workers=args.workers,render=not args.no_render,connected_anchors=not args.all_support_anchors)
    except (ValueError,KeyError,OSError,TypeError) as error:
        parser.exit(1,f"Detail trial failed: {error}\n")


if __name__ == "__main__":
    main()
