"""Conservative common-view diagnostics; no ICP, fusion or residual-based gating.

Requires NumPy, SciPy, h5py and Matplotlib. MATLAB depth maps use 1-based
distorted camera pixels by default. Possible target occlusion remains measured.
"""
import argparse
from dataclasses import dataclass
from functools import lru_cache
import html
import json
import math
import os
from pathlib import Path
import re

import h5py
import numpy as np
from scipy.spatial import cKDTree

from analyze_registration_quality import load_scan, read_ply, require, sha256, write_csv


LABELS = ("candidate", "source_geometry_boundary", "behind_camera", "outside_view",
          "source_self_occlusion", "target_missing", "target_geometry_boundary",
          "source_backface_or_grazing", "target_backface_or_grazing")


@dataclass
class Camera:
    matrix: np.ndarray
    radial: np.ndarray
    tangent: np.ndarray
    width: int
    height: int
    pixel_origin: int = 1

    def project(self, points):
        z = np.where(points[:,2] > 0, points[:,2], np.nan)
        x,y = points[:,0]/z, points[:,1]/z
        r2 = x*x+y*y
        k,p = self.radial,self.tangent
        factor = 1+r2*(k[0]+r2*(k[1]+r2*k[2]))
        xd = x*factor+2*p[0]*x*y+p[1]*(r2+2*x*x)
        yd = y*factor+p[0]*(r2+2*y*y)+2*p[1]*x*y
        return np.column_stack((self.matrix[0,0]*xd+self.matrix[0,1]*yd+self.matrix[0,2]-self.pixel_origin,
                                self.matrix[1,1]*yd+self.matrix[1,2]-self.pixel_origin))

    def unproject(self, u, v, z):
        yd = (v+self.pixel_origin-self.matrix[1,2])/self.matrix[1,1]
        xd = (u+self.pixel_origin-self.matrix[0,2]-self.matrix[0,1]*yd)/self.matrix[0,0]
        x,y = xd.copy(),yd.copy()
        k,p = self.radial,self.tangent
        for _ in range(12):
            r2 = x*x+y*y
            factor = 1+r2*(k[0]+r2*(k[1]+r2*k[2]))
            x,y = ((xd-2*p[0]*x*y-p[1]*(r2+2*x*x))/factor,
                   (yd-p[0]*(r2+2*y*y)-2*p[1]*x*y)/factor)
        return np.column_stack((x*z,y*z,z))


def read_camera(path, pixel_origin=1):
    text = Path(path).read_text(encoding="utf-8-sig")
    def values(name, count):
        match = re.search(r"\b"+name+r":.*?data:\s*\[([^\]]+)\]",text,re.S)
        require(match is not None, f"Missing camera matrix: {name}")
        array = np.fromstring(match[1],sep=",")
        require(len(array) == count and np.isfinite(array).all(), f"Invalid camera matrix: {name}")
        return array
    def size(name):
        match = re.search(r"\b"+name+r":\s*(\d+)",text)
        require(match is not None and int(match[1]) > 1, f"Invalid camera size: {name}")
        return int(match[1])
    camera = Camera(values("intrinsic_matrix",9).reshape(3,3),values("radial_distortion",3),
                    values("tangential_distortion",2),size("image_width"),size("image_height"),pixel_origin)
    require(camera.matrix[0,0] > 0 and camera.matrix[1,1] > 0, "Nonpositive focal length")
    return camera


def read_depth(path, camera):
    with h5py.File(path,"r") as stream:
        depth = stream["continuousDepthMM"][:].T
        evidence = stream["continuousEvidenceMask"][:].T.astype(bool)
    require(depth.shape == evidence.shape == (camera.height,camera.width), "Depth/camera shape mismatch")
    require(not np.any(evidence & ~np.isfinite(depth)), "Evidence outside finite depth")
    return depth,evidence


def sample_depth(depth, u, v, evidence=None):
    h,w = depth.shape
    valid = np.isfinite(u) & np.isfinite(v) & (u >= 0) & (v >= 0) & (u < w-1) & (v < h-1)
    safe_u,safe_v = np.where(valid,u,0),np.where(valid,v,0)
    x,y = np.floor(safe_u).astype(int),np.floor(safe_v).astype(int)
    dx,dy = safe_u-x,safe_v-y
    corners = np.column_stack((depth[y,x],depth[y,x+1],depth[y+1,x],depth[y+1,x+1])).astype(float)
    finite = np.isfinite(corners).all(axis=1) & (corners > 0).all(axis=1)
    valid &= finite
    weights = np.column_stack(((1-dx)*(1-dy),dx*(1-dy),(1-dx)*dy,dx*dy))
    z = np.sum(np.where(np.isfinite(corners),corners,0)*weights,axis=1)
    z[~valid] = np.nan
    span = np.ptp(np.where(np.isfinite(corners),corners,0),axis=1)
    direct = np.ones(len(u),dtype=bool) if evidence is None else (
        evidence[y,x] & evidence[y,x+1] & evidence[y+1,x] & evidence[y+1,x+1])
    return z,valid,span,direct & valid


def surface_normals(depth, u, v, camera, radius, maximum_span):
    samples = [sample_depth(depth,u+dx,v+dy) for dx,dy in ((0,0),(-radius,0),(radius,0),(0,-radius),(0,radius))]
    depths = np.column_stack([sample[0] for sample in samples])
    valid = np.logical_and.reduce([sample[1] & (sample[2] <= maximum_span) for sample in samples])
    valid &= np.ptp(np.where(np.isfinite(depths),depths,0),axis=1) <= maximum_span
    left = camera.unproject(u-radius,v,depths[:,1]); right = camera.unproject(u+radius,v,depths[:,2])
    top = camera.unproject(u,v-radius,depths[:,3]); bottom = camera.unproject(u,v+radius,depths[:,4])
    normal = np.cross(right-left,bottom-top)
    length = np.linalg.norm(normal,axis=1)
    valid &= np.isfinite(length) & (length > 1e-12)
    normal /= np.where(valid,length,1)[:,None]
    center = camera.unproject(u,v,depths[:,0])
    normal[np.sum(normal*center,axis=1) > 0] *= -1
    normal[~valid] = 0
    return normal,valid


def relative_pose(source_pose, target_pose):
    rs,ts = source_pose
    rt,tt = target_pose
    return rs@rt.T,(ts-tt)@rt.T


def self_visible(points, uv, camera, block, margin):
    valid = (points[:,2] > 0) & np.isfinite(uv).all(axis=1)
    valid &= (uv[:,0] >= 0) & (uv[:,1] >= 0) & (uv[:,0] < camera.width) & (uv[:,1] < camera.height)
    width = math.ceil(camera.width/block)
    depth_buffer = np.full(math.ceil(camera.height/block)*width,np.inf)
    indices = np.flatnonzero(valid)
    cells = (np.floor(uv[indices,1]/block).astype(int)*width + np.floor(uv[indices,0]/block).astype(int))
    np.minimum.at(depth_buffer,cells,points[indices,2])
    visible = np.zeros(len(points),dtype=bool)
    visible[indices] = points[indices,2] <= depth_buffer[cells]+margin
    return visible


def classify(source, source_normals, source_geometry, target_depth, target_evidence, r, t, camera,
             radius=4, maximum_span=3.0, minimum_cosine=.2, block=4, self_margin=1.0):
    moved = source@r+t
    uv = camera.project(moved)
    z,valid,span,direct = sample_depth(target_depth,uv[:,0],uv[:,1],target_evidence)
    target_normal,target_geometry = surface_normals(target_depth,uv[:,0],uv[:,1],camera,radius,maximum_span)
    own_visible = self_visible(moved,uv,camera,block,self_margin)
    normal = source_normals@r
    direction = -moved/np.maximum(np.linalg.norm(moved,axis=1),1e-12)[:,None]
    source_facing = np.sum(normal*direction,axis=1) >= minimum_cosine
    target_point = camera.unproject(uv[:,0],uv[:,1],z)
    target_to_source_camera = t-target_point
    target_to_source_camera /= np.maximum(np.linalg.norm(target_to_source_camera,axis=1),1e-12)[:,None]
    target_facing = np.sum(target_normal*target_to_source_camera,axis=1) >= minimum_cosine
    in_view = np.isfinite(uv).all(axis=1) & (uv[:,0] >= 0) & (uv[:,1] >= 0)
    in_view &= (uv[:,0] < camera.width-1) & (uv[:,1] < camera.height-1)
    code = np.zeros(len(source),dtype=np.uint8)
    conditions = (~source_geometry, moved[:,2] <= 0, ~in_view, ~own_visible, ~valid,
                  ~target_geometry | (span > maximum_span), ~source_facing, ~target_facing)
    for label,condition in enumerate(conditions,1):
        code[(code == 0) & condition] = label
    # No test on source-vs-target depth agreement is used to admit candidates.
    dz = moved[:,2]-z
    normal_residual = np.sum((moved-target_point)*target_normal,axis=1)
    return {"code":code,"moved":moved,"depth_delta_mm":dz,
            "normal_residual_mm":normal_residual,"target_direct":direct}


def stats(values):
    if len(values) == 0:
        return {"count":0,"rmse_mm":None,"median_mm":None,"p95_abs_mm":None,"maximum_abs_mm":None}
    require(np.isfinite(values).all(), "Nonfinite candidate residual")
    return {"count":len(values),"rmse_mm":float(np.sqrt(np.mean(values**2))),
            "median_mm":float(np.median(values)),"p95_abs_mm":float(np.quantile(np.abs(values),.95)),
            "maximum_abs_mm":float(np.abs(values).max())}


def summarize(measurement, nearest, source_direct, ordering_margin=1.0):
    candidate = measurement["code"] == 0
    dz = measurement["depth_delta_mm"][candidate]
    direct = candidate & source_direct & measurement["target_direct"]
    return {"total_points":len(nearest),"category_counts":{name:int(np.count_nonzero(measurement["code"] == i)) for i,name in enumerate(LABELS)},
            "candidate_fraction":float(candidate.mean()),"nearest":stats(nearest[candidate]),
            "projective_depth":stats(dz),"projective_normal":stats(measurement["normal_residual_mm"][candidate]),
            "both_direct_nearest":stats(nearest[direct]),
            "possible_occlusion_or_behind":int(np.count_nonzero(dz > ordering_margin)),
            "in_front_or_conflict":int(np.count_nonzero(dz < -ordering_margin)),
            "within_ordering_margin":int(np.count_nonzero(np.abs(dz) <= ordering_margin)),
            "candidate_distance_over_1mm":int(np.count_nonzero(nearest[candidate] > 1)),
            "candidate_distance_over_5mm":int(np.count_nonzero(nearest[candidate] > 5))}


def save_figure(path, pair, directions, camera_limit=1.0, budget=30000):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib.colors import Normalize,TwoSlopeNorm
    fig,axes = plt.subplots(3,2,figsize=(12,13),layout="constrained")
    for column,(name,points,measurement,nearest) in enumerate(directions):
        ids = np.linspace(0,len(points)-1,min(len(points),budget),dtype=int)
        p = points[ids]
        candidate = measurement["code"][ids] == 0
        for row,(values,cmap,norm,title) in enumerate(((nearest[ids],"turbo",Normalize(0,camera_limit,clip=True),"Candidate nearest distance"),
                (measurement["depth_delta_mm"][ids],"coolwarm",TwoSlopeNorm(0,-camera_limit,camera_limit),"Candidate signed projective depth"))):
            ax = axes[row,column]
            ax.scatter(p[~candidate,0],p[~candidate,1],c="#b7bdc4",s=1)
            image = ax.scatter(p[candidate,0],p[candidate,1],c=values[candidate],s=2,cmap=cmap,norm=norm)
            ax.set_aspect("equal"); ax.invert_yaxis()
            ax.set_xlabel("Anchor X / mm"); ax.set_ylabel("Anchor Y / mm")
            ax.set_title(name+"\n"+title)
            fig.colorbar(image,ax=ax,label="mm",shrink=.8,extend="both" if row else "max")
        ax = axes[2,column]
        mask = measurement["code"] == 0
        shown_all = nearest[nearest <= 5]
        shown_candidates = nearest[mask & (nearest <= 5)]
        if len(shown_all):
            ax.hist(shown_all,bins=np.linspace(0,5,101),density=True,histtype="step",color="#8d949e",label="All points, <=5mm")
        if len(shown_candidates):
            ax.hist(shown_candidates,bins=np.linspace(0,5,101),density=True,histtype="step",color="#1265a8",label="Geometric candidates")
        ax.set_xlabel("Nearest distance / mm (display 0..5; metrics uncut)")
        ax.set_ylabel("Density"); ax.legend()
    fig.suptitle(f"Common-view candidates: {pair[0]:03d} / {pair[1]:03d}\n"
                 "Grey: geometric exclusions. Behind-target candidates remain in every main metric.")
    fig.savefig(path,dpi=140)
    plt.close(fig)


def write_report(output, result):
    fmt = lambda value: "—" if value is None else f"{value:.5f}"
    rows = []
    csv_rows = []
    for pair in result["pairs"]:
        for direction,measurement in pair["directions"].items():
            row = {"source_id":int(direction.split(":")[0]),"target_id":int(direction.split(":")[1]),
                   "candidate_fraction":measurement["candidate_fraction"],
                   "nearest_rmse_mm":measurement["nearest"]["rmse_mm"],"nearest_p95_mm":measurement["nearest"]["p95_abs_mm"],
                   "nearest_maximum_mm":measurement["nearest"]["maximum_abs_mm"],
                   "candidate_over_5mm":measurement["candidate_distance_over_5mm"],
                   "projective_depth_rmse_mm":measurement["projective_depth"]["rmse_mm"],
                   "possible_occlusion_or_behind":measurement["possible_occlusion_or_behind"],
                   "in_front_or_conflict":measurement["in_front_or_conflict"],**measurement["category_counts"]}
            csv_rows.append(row)
            rows.append("<tr>"+"".join(f"<td>{cell}</td>" for cell in (direction,fmt(row["candidate_fraction"]*100)+"%",
                str(measurement["nearest"]["count"]),fmt(row["nearest_rmse_mm"]),fmt(row["nearest_p95_mm"]),
                fmt(row["nearest_maximum_mm"]),str(row["candidate_over_5mm"]),
                fmt(row["projective_depth_rmse_mm"]),str(row["possible_occlusion_or_behind"]),str(row["in_front_or_conflict"])))+"</tr>")
    figures = "".join(f'<h2>{p["source_id"]:03d} → {p["target_id"]:03d}</h2><img src="{html.escape(p["figure"],quote=True)}">'
                      f'<p>原全点近邻报告对称 RMSE：{fmt(p["baseline_symmetric_rmse_mm"])} mm（≤5 mm，未裁剪）；'
                      f'本次候选对称 RMSE：{fmt(p["candidate_symmetric_rmse_mm"])} mm（不按距离裁剪）。</p>' for p in result["pairs"])
    output.joinpath("summary.json").write_text(json.dumps(result,ensure_ascii=False,indent=2,allow_nan=False),encoding="utf-8")
    write_csv(output/"directions.csv",csv_rows)
    output.joinpath("index.html").write_text('''<!doctype html><html lang="zh-CN"><meta charset="utf-8"><title>共同可见候选验证</title>
<style>body{font:16px system-ui;max-width:1400px;margin:28px auto;padding:0 20px;color:#203040}p{line-height:1.7}
table{border-collapse:collapse;width:100%}td,th{border:1px solid #d1dbe3;padding:8px;text-align:right}th{background:#eef3f7}img{max-width:100%}pre{white-space:pre-wrap}</style>
<h1>共同可见候选验证</h1><p>候选范围由有效视野、深度连续性、双相机朝向及源点云自身遮挡决定，不使用两组深度是否接近来筛点。
目标表面后方的点可能是遮挡，也可能是配准偏差，因此只标注“遮挡疑似/后方”，仍计入所有关键误差。不能将候选区视为有真值保证的共同可见区。</p>
<p>灰色是几何范围排除。色标为近邻距离 0～1 mm、带符号投影深度 ±1 mm，超范围颜色饱和。
直方图仅显示 0～5 mm，核心 RMSE/P95 不裁剪距离；大残差保留。直接测量子集另见 JSON。深度正值表示源点位于目标观测之后。</p>
<p><a href="directions.csv">方向统计 CSV</a> · <a href="summary.json">完整参数/分类 JSON</a> · <a href="input_manifest.json">输入哈希</a></p>
<div style="overflow-x:auto"><table><tr><th>源:目标</th><th>候选比例</th><th>候选点数</th><th>近邻 RMSE/mm</th><th>近邻 P95/mm</th><th>最大距离/mm</th><th>&gt;5mm 点数</th><th>投影深度 RMSE/mm</th><th>遮挡疑似/后方</th><th>前方/冲突</th></tr>'''+"".join(rows)+"</table></div>"+figures+
        "<h2>验证参数</h2><pre>"+html.escape(json.dumps(result["parameters"],ensure_ascii=False,indent=2))+"</pre></html>",encoding="utf-8")


def analyze(report, cloud_dir, maps_dir, camera_file, baseline_file, output, pairs, workers=2,
            radius=4, maximum_span=3.0, minimum_cosine=.2, block=4, self_margin=1.0, ordering_margin=1.0):
    require(workers >= 1 and radius >= 1 and block >= 1, "Positive integer budgets required")
    require(all(math.isfinite(x) and x > 0 for x in (maximum_span,self_margin,ordering_margin)), "Positive finite depth tolerances required")
    require(0 <= minimum_cosine < 1, "Cosine must be in [0,1)")
    scan,groups,paths,poses,_,_,inputs = load_scan(report,cloud_dir)
    camera = read_camera(camera_file)
    require(pairs and len(set(pairs)) == len(pairs), "Provide distinct pairs")
    for a,b in pairs:
        require(a in groups and b in groups and a != b, "Invalid group pair")
    baseline = json.loads(Path(baseline_file).read_text(encoding="utf-8-sig"))
    require(Path(baseline["source_report"]).resolve() == Path(report).resolve(), "Baseline belongs to another scan")
    baseline_pairs = {(p["source_id"],p["target_id"]):p for p in baseline["pairs"]}
    require(all(pair in baseline_pairs for pair in pairs), "Pair is absent from baseline")
    maps = {key:Path(maps_dir)/groups[key]["name"]/"continuous_mapping.mat" for pair in pairs for key in pair}
    input_paths = list(dict.fromkeys([*inputs,Path(camera_file).resolve(),Path(baseline_file).resolve(),*maps.values()]))
    manifest = {str(path.resolve()):sha256(path) for path in input_paths}
    output = Path(output).resolve()
    require(not output.exists(), "Choose a new output directory")
    require(all(path.parent.resolve() != output and path.parent.resolve() not in output.parents for path in [*paths.values(),*maps.values()]),
            "Output must be outside cloud and depth directories")
    output.mkdir(parents=True)
    os.environ.setdefault("MPLCONFIGDIR",str(output/"_matplotlib"))

    @lru_cache(maxsize=2)
    def load(key):
        points = read_ply(paths[key])
        depth,evidence = read_depth(maps[key],camera)
        ids = np.flatnonzero(np.isfinite(depth).ravel(order="F"))
        require(len(points) == len(ids) == int(groups[key]["localPoints"]), "Depth/PLY count mismatch")
        v,u = np.unravel_index(ids,depth.shape,order="F")
        pixel_error = float(np.max(np.abs(camera.project(points)-np.column_stack((u,v)))))
        depth_error = float(np.max(np.abs(points[:,2]-depth[v,u])))
        require(pixel_error < .01 and depth_error < 1e-4, "Depth/PLY pixel order or camera mismatch")
        normal,geometry = surface_normals(depth,u.astype(float),v.astype(float),camera,radius,maximum_span)
        return {"points":points,"depth":depth,"evidence":evidence,"direct":evidence[v,u],"normal":normal,"geometry":geometry,
                "tree":cKDTree(points),"pixel_error":pixel_error}

    results = []
    for source,target in pairs:
        directions,plot_data = {},[]
        for a,b in ((source,target),(target,source)):
            own,other = load(a),load(b)
            r,t = relative_pose(poses[a],poses[b])
            measurement = classify(own["points"],own["normal"],own["geometry"],other["depth"],other["evidence"],r,t,camera,
                                   radius,maximum_span,minimum_cosine,block,self_margin)
            nearest = other["tree"].query(measurement["moved"],eps=0,workers=workers)[0]
            record = summarize(measurement,nearest,own["direct"],ordering_margin)
            record["source_pixel_roundtrip_max_px"] = own["pixel_error"]
            directions[f"{a}:{b}"] = record
            np.savez_compressed(output/f"direction_{a:03d}_{b:03d}.npz",code=measurement["code"],nearest_mm=nearest,
                depth_delta_mm=measurement["depth_delta_mm"],normal_residual_mm=measurement["normal_residual_mm"],
                source_direct=own["direct"],target_direct=measurement["target_direct"])
            rg,tg = poses[a]
            plot_data.append((f"{a:03d} -> {b:03d}",own["points"]@rg+tg,measurement,nearest))
            print(f"{a:03d}->{b:03d}: {record['nearest']}",flush=True)
        rmse = [d["nearest"]["rmse_mm"] for d in directions.values()]
        figure = f"pair_{source:03d}_{target:03d}.png"
        save_figure(output/figure,(source,target),plot_data)
        results.append({"source_id":source,"target_id":target,"directions":directions,"figure":figure,
                        "baseline_symmetric_rmse_mm":baseline_pairs[(source,target)]["symmetric_rmse_mm"],
                        "candidate_symmetric_rmse_mm":math.sqrt(sum(x*x for x in rmse)/2) if all(x is not None for x in rmse) else None})
    require(all(sha256(Path(path)) == value for path,value in manifest.items()), "Input changed during verification")
    result = {"source_report":str(Path(report).resolve()),"parameters":{"normal_radius_px":radius,"maximum_local_depth_span_mm":maximum_span,
        "minimum_view_cosine":minimum_cosine,"self_buffer_block_px":block,"self_occlusion_margin_mm":self_margin,
        "depth_ordering_margin_mm":ordering_margin,"camera_pixel_origin":camera.pixel_origin,
        "candidate_rule":"FOV, continuous local geometry, both-facing, source self-visibility; no target-depth agreement gate",
        "possible_occlusion_policy":"Marked but retained in all candidate metrics","residual_cutoff_mm":None},
        "source_hashes_unchanged":True,"input_files":len(manifest),"pairs":results}
    (output/"input_manifest.json").write_text(json.dumps(manifest,indent=2),encoding="utf-8")
    write_report(output,result)
    print(f"Report: {output/'index.html'}",flush=True)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("report","cloud-dir","maps-dir","camera","baseline","output"):
        parser.add_argument("--"+name,type=Path,required=True)
    parser.add_argument("--pairs",nargs="+",default=["7:6","24:3"])
    parser.add_argument("--workers",type=int,default=2)
    parser.add_argument("--minimum-cosine",type=float,default=.2)
    parser.add_argument("--self-margin-mm",type=float,default=1.0)
    args = parser.parse_args()
    try:
        pairs = [tuple(map(int,pair.split(":"))) for pair in args.pairs]
        require(all(len(pair) == 2 for pair in pairs), "Pairs must use source:target")
        analyze(args.report,args.cloud_dir,args.maps_dir,args.camera,args.baseline,args.output,pairs,args.workers,
                minimum_cosine=args.minimum_cosine,self_margin=args.self_margin_mm)
    except (ValueError,KeyError,OSError,TypeError) as error:
        parser.exit(1,f"Verification failed: {error}\n")


if __name__ == "__main__":
    main()
