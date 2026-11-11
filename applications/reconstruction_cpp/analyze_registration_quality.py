"""Read-only, full-resolution diagnostics for saved row-vector scan poses.

Requires NumPy, SciPy and Matplotlib. Does not run ICP or modify scan inputs.
"""
import argparse
import csv
from functools import lru_cache
import hashlib
import html
import json
import math
import os
from pathlib import Path

import numpy as np
from scipy.spatial import cKDTree


def require(condition, message):
    if not condition:
        raise ValueError(message)


def read_ply(path):
    """Read scalar XYZ (optionally RGB) from a binary little-endian vertex PLY."""
    types = {"float": "<f4", "float32": "<f4", "double": "<f8", "float64": "<f8",
             "uchar": "u1", "uint8": "u1", "char": "i1", "int8": "i1",
             "ushort": "<u2", "uint16": "<u2", "short": "<i2", "int16": "<i2",
             "uint": "<u4", "uint32": "<u4", "int": "<i4", "int32": "<i4"}
    with Path(path).open("rb") as stream:
        require(stream.readline().strip() == b"ply", f"Not a PLY: {path}")
        properties, count, element, encoding = [], None, None, None
        for _ in range(256):
            line = stream.readline().decode("ascii").strip()
            require(line, f"Incomplete PLY header: {path}")
            fields = line.split()
            if fields[0] == "format":
                encoding = fields[1]
            elif fields[0] == "element":
                element = fields[1]
                if element == "vertex":
                    require(count is None, f"Duplicate vertex element: {path}")
                    count = int(fields[2])
                elif count is None:
                    require(int(fields[2]) == 0, f"Vertex must be first nonempty PLY element: {path}")
            elif fields[0] == "property" and element == "vertex":
                require(len(fields) == 3 and fields[1] in types, f"Unsupported vertex property: {path}")
                properties.append((fields[2], types[fields[1]]))
            elif line == "end_header":
                break
        else:
            raise ValueError(f"PLY header too long: {path}")
        require(encoding == "binary_little_endian", f"Expected binary little-endian PLY: {path}")
        require(count is not None and count > 0, f"Empty vertex cloud: {path}")
        require({"x", "y", "z"} <= {name for name, _ in properties}, f"Missing XYZ: {path}")
        dtype = np.dtype(properties)
        payload = stream.read(count*dtype.itemsize)
        require(len(payload) == count*dtype.itemsize, f"Truncated PLY payload: {path}")
        vertices = np.frombuffer(payload, dtype=dtype, count=count)
        points = np.column_stack([vertices[axis].astype(np.float64) for axis in ("x", "y", "z")])
    require(np.isfinite(points).all(), f"Nonfinite XYZ: {path}")
    return points


def read_pose(value):
    rotation = np.asarray(value["Rrow"], dtype=np.float64)
    translation = np.asarray(value["trow"], dtype=np.float64).reshape(3)
    require(rotation.shape == (3, 3) and np.isfinite(rotation).all() and np.isfinite(translation).all(),
            "Invalid row-vector pose")
    require(np.allclose(rotation.T@rotation, np.eye(3), rtol=0, atol=1e-5)
            and abs(np.linalg.det(rotation)-1) < 1e-5, "Nonrigid row-vector pose")
    if "columnHomogeneous" in value:
        expected = np.eye(4)
        expected[:3, :3], expected[:3, 3] = rotation.T, translation
        require(np.allclose(value["columnHomogeneous"], expected, rtol=0, atol=1e-8),
                "Row/column pose mismatch")
    return rotation, translation


def csv_rows(path):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        rows = list(csv.DictReader(stream))
    require(all(None not in row and None not in row.values() for row in rows), f"Malformed CSV: {path}")
    return rows


def load_scan(report_path, cloud_dir=None):
    report_path = Path(report_path).resolve()
    scan = json.loads(report_path.read_text(encoding="utf-8-sig"))
    require(scan.get("finalized"), "Scan must be finalized before analysis")
    require(scan.get("coordinateUnits") == "mm", "Only millimetre scan coordinates are supported")
    groups = {int(group["id"]): group for group in scan["groups"]}
    require(len(groups) == len(scan["groups"]), "Duplicate group IDs")
    registered = {key: value for key, value in groups.items() if value["status"] == "Registered"}
    require(len(registered) >= 2, "At least two registered groups are needed")
    require(len(registered) == scan["registeredCount"], "Registered count mismatch")
    paths, poses = {}, {}
    summary_path = report_path.parent / "registration_summary.csv"
    summary = {}
    if summary_path.exists():
        rows = csv_rows(summary_path)
        summary = {int(row["id"]): row for row in rows}
        require(len(summary) == len(rows) and set(summary) == set(groups), "Summary/group ID mismatch")
        for key, row in summary.items():
            require(row["status"] == groups[key]["status"]
                    and int(row["referenceGroup"]) == groups[key]["referenceId"], "Summary/pose reference mismatch")
    for key, group in registered.items():
        name = group["name"]
        require(name and "/" not in name and "\\" not in name and name not in (".", ".."), "Invalid group name")
        if cloud_dir is not None:
            path = Path(cloud_dir) / f"{name}_postprocessed_local.ply"
        else:
            require(group.get("localFile"), "Local PLY paths were not saved; supply --cloud-dir")
            path = Path(group["localFile"])
            if not path.is_absolute():
                path = report_path.parent / path
        paths[key] = path.resolve(strict=True)
        poses[key] = read_pose(group["globalPose"])
    # Validate the saved row-transform chain before applying each global pose once.
    for key, group in registered.items():
        visited, current = set(), key
        while current:
            require(current in registered and current not in visited, "Broken or cyclic reference chain")
            visited.add(current)
            current = int(registered[current]["referenceId"])
        reference = int(group["referenceId"])
        if reference and "relativePose" in group:
            r, t = read_pose(group["relativePose"])
            rr, tr = poses[reference]
            rg, tg = poses[key]
            require(np.allclose(r@rr, rg, rtol=0, atol=1e-6)
                    and np.allclose(t@rr+tr, tg, rtol=0, atol=1e-6), "Relative/global pose accumulation mismatch")
    pairs = [{"kind": "selected", "source_id": key, "target_id": int(group["referenceId"])}
             for key, group in sorted(registered.items()) if group["referenceId"]]
    loop_path = report_path.parent / "loop_quality.csv"
    if loop_path.exists():
        seen = set()
        for row in csv_rows(loop_path):
            source, target = int(row["sourceId"]), int(row["targetId"])
            require(source in registered and target in registered and source != target, "Invalid loop pair")
            require((source, target) not in seen, "Duplicate loop pair")
            seen.add((source, target))
            pairs.append({"kind": "loop", "source_id": source, "target_id": target,
                          "recorded_rmse_mm": float(row["rmseMM"]), "recorded_overlap": float(row["overlap"])})
    for pair in pairs:
        if pair["kind"] == "selected" and pair["source_id"] in summary:
            row = summary[pair["source_id"]]
            pair.update(recorded_rmse_mm=float(row["verifiedRMSE"]), recorded_overlap=float(row["overlap"]))
    inputs = [report_path, *paths.values()]
    inputs.extend(path for path in (summary_path, loop_path) if path.exists())
    return scan, registered, paths, poses, summary, pairs, inputs


def distance_statistics(distances, distance_mm, tight_mm):
    inside = distances <= distance_mm
    values = distances[inside]
    return {"points": len(distances), "within_points": int(inside.sum()),
            "within_fraction": float(inside.mean()), "tight_fraction": float((distances <= tight_mm).mean()),
            "rmse_mm": float(np.sqrt(np.mean(values**2))) if len(values) else None,
            "median_mm": float(np.median(values)) if len(values) else None,
            "p95_mm": float(np.quantile(values, .95)) if len(values) else None,
            "p99_mm": float(np.quantile(values, .99)) if len(values) else None,
            "max_mm": float(values.max()) if len(values) else None}


def pair_statistics(forward, backward, distance_mm, tight_mm):
    f = distance_statistics(forward, distance_mm, tight_mm)
    b = distance_statistics(backward, distance_mm, tight_mm)
    valid = f["rmse_mm"] is not None and b["rmse_mm"] is not None
    return {"forward": f, "backward": b,
            "minimum_within_fraction": min(f["within_fraction"], b["within_fraction"]),
            "symmetric_rmse_mm": math.sqrt((f["rmse_mm"]**2+b["rmse_mm"]**2)/2) if valid else None,
            "worst_p95_mm": max(f["p95_mm"], b["p95_mm"]) if valid else None}


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024*1024), b""):
            digest.update(block)
    return digest.hexdigest()


def sampled_indices(count, budget):
    return np.linspace(0, count-1, min(count, budget), dtype=np.int64)


def save_heatmap(path, pair, source, target, forward, backward, distance_mm, color_mm, budget):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib.colors import Normalize
    fig, axes = plt.subplots(2, 3, figsize=(14, 9), layout="constrained")
    norm = Normalize(0, color_mm, clip=True)
    combined = np.concatenate([source[sampled_indices(len(source),budget)], target[sampled_indices(len(target),budget)]])
    low, high = combined.min(axis=0), combined.max(axis=0)
    for row, (points, distances, label) in enumerate(((source,forward,"source -> target"), (target,backward,"target -> source"))):
        indices = sampled_indices(len(points), budget)
        p, d = points[indices], distances[indices]
        within = d <= distance_mm
        for column, (x, y) in enumerate(((0,1),(2,1),(0,2))):
            ax = axes[row,column]
            ax.scatter(p[~within,x],p[~within,y],s=1,c="#a7adb5",rasterized=True)
            ax.scatter(p[within,x],p[within,y],s=1,c=d[within],cmap="turbo",norm=norm,rasterized=True)
            span = max(high[x]-low[x], high[y]-low[y],1)
            ax.set_xlim((low[x]+high[x]-span*1.06)/2,(low[x]+high[x]+span*1.06)/2)
            ax.set_ylim((low[y]+high[y]-span*1.06)/2,(low[y]+high[y]+span*1.06)/2)
            if y == 1:
                ax.invert_yaxis()
            ax.set_aspect("equal",adjustable="box")
            ax.set_xlabel("XYZ"[x]+" / mm"); ax.set_ylabel("XYZ"[y]+" / mm")
            ax.set_title(label)
    fig.colorbar(plt.cm.ScalarMappable(norm=norm,cmap="turbo"),ax=axes,
                 label=f"Unsigned nearest-neighbour distance / mm (clipped at {color_mm:.5f})",shrink=.75)
    fig.suptitle(f"{pair['kind']}: group {pair['source_id']:03d} / {pair['target_id']:03d}\n"
                 f"Grey: distance > {distance_mm:.5f} mm; both directions; display sampled, statistics use every point")
    fig.savefig(path,dpi=150)
    plt.close(fig)


def save_overview(path, pairs):
    import matplotlib.pyplot as plt
    fig, axes = plt.subplots(2,1,figsize=(13,7),layout="constrained",sharex=True)
    labels = [f"{p['source_id']:02d}/{p['target_id']:02d}" for p in pairs]
    x = np.arange(len(pairs))
    colors = ["#377eb8" if p["kind"] == "selected" else "#e68613" for p in pairs]
    axes[0].bar(x,[p["symmetric_rmse_mm"] if p["symmetric_rmse_mm"] is not None else np.nan for p in pairs],color=colors,label="Symmetric RMSE")
    axes[0].plot(x,[p["worst_p95_mm"] if p["worst_p95_mm"] is not None else np.nan for p in pairs],"k.",label="Worse directional P95")
    axes[0].set_ylabel("Distance / mm"); axes[0].legend()
    axes[1].bar(x,[p["minimum_within_fraction"]*100 for p in pairs],color=colors)
    axes[1].set_ylabel("Minimum within-range / %"); axes[1].set_ylim(0,100)
    axes[1].set_xticks(x,labels,rotation=65)
    fig.suptitle("Full-resolution nearest-neighbour diagnostics: blue = selected, orange = saved loop pairs")
    fig.savefig(path,dpi=150)
    plt.close(fig)


def number(value):
    return "—" if value is None else f"{value:.5f}"


def write_csv(path, rows):
    with path.open("w",encoding="utf-8-sig",newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)


def pair_csv_row(pair):
    row = {key: pair.get(key) for key in ("rank","kind","source_id","target_id","recorded_rmse_mm","recorded_overlap",
        "minimum_within_fraction","symmetric_rmse_mm","worst_p95_mm","heatmap")}
    for direction in ("forward", "backward"):
        row.update({direction+"_"+key:value for key,value in pair[direction].items()})
    return row


def write_html(path, result):
    esc = lambda value: html.escape(str(value),quote=True)
    rows = []
    for pair in result["pairs"]:
        link = f'<a href="{esc(pair["heatmap"])}">误差图</a>' if pair.get("heatmap") else "—"
        rows.append("<tr>"+"".join(f"<td>{cell}</td>" for cell in (
            str(pair["rank"]),esc(pair["kind"]),f'{pair["source_id"]:03d} → {pair["target_id"]:03d}',
            number(pair["recorded_rmse_mm"]) if "recorded_rmse_mm" in pair else "—",
            number(pair["symmetric_rmse_mm"]),number(pair["worst_p95_mm"]),
            number(pair["forward"]["within_fraction"]*100)+"%",number(pair["backward"]["within_fraction"]*100)+"%",link))+"</tr>")
    group_rows = []
    for group in result["groups"]:
        cells = [esc(group.get(key,"")) for key in ("id","name","status","reference_id","points")]
        cells += [number(group.get(key)) for key in ("symmetric_rmse_mm","worst_p95_mm")]
        cells += [number(group["minimum_within_fraction"]*100) if group.get("minimum_within_fraction") is not None else "—"]
        cells += [esc(group.get(key,"")) for key in ("attempt_count","recovered","failure_reason")]
        group_rows.append("<tr>"+"".join(f"<td>{cell}</td>" for cell in cells)+"</tr>")
    figures = "".join(f'<figure><a href="{esc(p["heatmap"])}"><img loading="lazy" src="{esc(p["heatmap"])}"></a>'
                      f'<figcaption>排名 {p["rank"]}：{p["kind"]}，{p["source_id"]:03d} → {p["target_id"]:03d}</figcaption></figure>'
                      for p in result["pairs"] if p.get("heatmap"))
    refinement = esc(json.dumps(result.get("pose_refinement",{}),ensure_ascii=False,indent=2))
    path.write_text(f'''<!doctype html><html lang="zh-CN"><meta charset="utf-8">
<title>离线拼接质量报告</title><style>body{{font:16px system-ui;max-width:1400px;margin:28px auto;padding:0 20px;color:#203040}}
table{{border-collapse:collapse;width:100%;margin:18px 0}}td,th{{border:1px solid #d4dce4;padding:8px;text-align:right}}
th{{background:#edf3f8}}img{{max-width:100%}}figure{{margin:24px 0}}pre{{white-space:pre-wrap;background:#f1f4f6;padding:15px}}
.scroll{{overflow-x:auto}}p{{line-height:1.7}}</style><h1>离线拼接质量报告</h1>
<p>源报告：{esc(result['source_report'])}<br>已注册 {result['registered_count']} 组；
选中配对 {result['selected_pairs']} 对，保存的首尾配对 {result['loop_pairs']} 对。
统计覆盖所有输入点，最近邻为精确双向查询；仅图片抽样。</p>
<p>对应距离范围为 ≤ {result['distance_mm']:.5f} mm。范围内统计未裁剪 RMSE / P95；
对称 RMSE 为两个方向均方误差的等权平方根，排名按较差方向 P95 从高到低。
灰色点为超出对应距离范围，可能涉及遮挡、视野差异或错位，不能直接判为错误点。
色标统一 0 ～ {result['color_limit_mm']:.5f} mm，超出色标但仍在对应范围内的点饱和为红色。</p>
<p>原报告 RMSE 使用原 ICP 点集及裁剪规则，本报告使用全分辨率点和最终位姿，两者口径不同。
距离为无符号欧氏距离，表示拼接一致性；没有外部真值，不能解释为绝对尺寸精度。
{esc(result['attempt_log_note'])}</p>
<p><a href="pairs.csv">配对 CSV（完整数值精度）</a> · <a href="groups.csv">逐组 CSV</a> ·
<a href="summary.json">完整 JSON</a> · <a href="input_manifest.json">输入哈希</a></p>
<img src="overview.png" alt="逐配对误差及范围内比例">
<h2>配对排名</h2><div class="scroll"><table><tr><th>排名</th><th>类型</th><th>源 → 参考</th><th>原报告 RMSE / mm</th>
<th>全量对称 RMSE / mm</th><th>较差方向 P95 / mm</th><th>源方向范围内</th><th>反方向范围内</th><th>查看</th></tr>{''.join(rows)}</table></div>
<h2>逐组状态</h2><div class="scroll"><table><tr><th>ID</th><th>名称</th><th>状态</th><th>参考 ID</th><th>点数</th>
<th>对称 RMSE / mm</th><th>较差 P95 / mm</th><th>最小范围内 / %</th>
<th>已记录尝试次数</th><th>回溯恢复</th><th>失败原因</th></tr>{''.join(group_rows)}</table></div>
<h2>误差较大的配对</h2>{figures}<h2>原报告全局优化记录</h2><pre>{refinement}</pre>
<p>输入 SHA256 已在分析前后核对一致。本工具不执行 ICP、位姿优化、滤波、融合或硬件操作。</p></html>''',encoding="utf-8")


def write_outputs(output, result):
    """Export tables from the same pair statistics, without rounding stored values."""
    selected = {pair["source_id"]:pair for pair in result["pairs"] if pair["kind"] == "selected"}
    for group in result["groups"]:
        pair = selected.get(group["id"],{})
        for key in ("recorded_rmse_mm","recorded_overlap","symmetric_rmse_mm","worst_p95_mm","minimum_within_fraction"):
            group[key] = pair.get(key)
    (output/"summary.json").write_text(json.dumps(result,ensure_ascii=False,indent=2,allow_nan=False),encoding="utf-8")
    write_csv(output/"pairs.csv",[pair_csv_row(pair) for pair in result["pairs"]])
    write_csv(output/"groups.csv",result["groups"])
    write_html(output/"index.html",result)


def analyze(report_path, output, cloud_dir=None, distance_mm=5.0, tight_mm=1.0,
            color_mm=1.0, heatmap_count=5, display_points=30000, workers=2):
    require(all(math.isfinite(value) and value > 0 for value in (distance_mm,tight_mm,color_mm)), "Distances must be positive and finite")
    require(tight_mm <= distance_mm, "Tight distance must not exceed correspondence distance")
    require(heatmap_count >= 1 and display_points >= 1 and workers >= 1, "Budgets and workers must be positive")
    scan, groups, paths, poses, summary, pairs, inputs = load_scan(report_path,cloud_dir)
    output = Path(output).resolve()
    require(not output.exists(), "Choose a new output directory; existing results will not be overwritten")
    # Avoid mixing generated files into the source cloud directory.
    require(all(output != path.parent and path.parent not in output.parents for path in paths.values()),
            "Output must be outside input cloud directories")
    manifest = {str(path):sha256(path) for path in inputs}
    output.mkdir(parents=True)
    os.environ.setdefault("MPLCONFIGDIR",str(output / "_matplotlib"))

    @lru_cache(maxsize=2)
    def cloud(key):
        local = read_ply(paths[key])
        require(len(local) == int(groups[key]["localPoints"]), f"PLY/report point count mismatch: {key}")
        r, t = poses[key]
        points = local@r+t
        return points, cKDTree(points)

    def distances(pair):
        source, source_tree = cloud(pair["source_id"])
        target, target_tree = cloud(pair["target_id"])
        forward = target_tree.query(source,k=1,eps=0,workers=workers)[0]
        backward = source_tree.query(target,k=1,eps=0,workers=workers)[0]
        return source,target,forward,backward

    for index,pair in enumerate(pairs,1):
        _,_,forward,backward = distances(pair)
        pair.update(pair_statistics(forward,backward,distance_mm,tight_mm))
        print(f"[{index}/{len(pairs)}] {pair['kind']} {pair['source_id']:03d}->{pair['target_id']:03d}: "
              f"RMSE={number(pair['symmetric_rmse_mm'])}, P95={number(pair['worst_p95_mm'])}",flush=True)
    pairs.sort(key=lambda p: (-(p["worst_p95_mm"] if p["worst_p95_mm"] is not None else math.inf),
                              -(p["symmetric_rmse_mm"] if p["symmetric_rmse_mm"] is not None else math.inf),
                              p["kind"],p["source_id"],p["target_id"]))
    for rank,pair in enumerate(pairs,1):
        pair["rank"] = rank
        pair["heatmap"] = ""
        if rank <= heatmap_count:
            filename = f"pair_{rank:02d}_{pair['kind']}_{pair['source_id']:03d}_{pair['target_id']:03d}.png"
            source,target,forward,backward = distances(pair)
            save_heatmap(output/filename,pair,source,target,forward,backward,distance_mm,color_mm,display_points)
            pair["heatmap"] = filename
    group_rows = [{"id":g["id"],"name":g["name"],"status":g["status"],"reference_id":g["referenceId"],
                   "points":int(g["localPoints"]),"attempt_count":summary.get(g["id"],{}).get("attemptCount",""),
                   "recovered":bool(g.get("recovered",False)),"failure_reason":g.get("failureReason","")}
                  for g in scan["groups"]]
    result = {"source_report":str(Path(report_path).resolve()),"registered_count":len(groups),
              "selected_pairs":sum(p["kind"] == "selected" for p in pairs),
              "loop_pairs":sum(p["kind"] == "loop" for p in pairs),
              "distance_mm":distance_mm,"tight_mm":tight_mm,"color_limit_mm":color_mm,
              "statistics":"Full-resolution unsigned exact nearest neighbours; within-range only, no trimming; symmetric equal directional MSE",
              "display_points_per_direction":display_points,
              "attempt_log_note":"逐次候选日志已保存。" if scan.get("attempts") else "逐次候选日志未保存，不能还原候选拒绝原因。",
              "pose_refinement":scan.get("poseRefinement",{}),"groups":group_rows,"pairs":pairs}
    save_overview(output/"overview.png",sorted(pairs,key=lambda p:(p["kind"] == "loop",p["source_id"],p["target_id"])))
    require(all(sha256(Path(path)) == digest for path,digest in manifest.items()), "Input changed during analysis")
    result["source_hashes_unchanged"] = True
    (output/"input_manifest.json").write_text(json.dumps(manifest,indent=2),encoding="utf-8")
    write_outputs(output,result)
    print(f"Report: {output/'index.html'}",flush=True)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--report",type=Path,required=True,help="Saved scan_run.json")
    parser.add_argument("--cloud-dir",type=Path,help="Override local PLY directory (<group>_postprocessed_local.ply)")
    parser.add_argument("--output",type=Path,required=True,help="New output directory")
    parser.add_argument("--distance-mm",type=float,default=5.0,help="Nearest-neighbour range, not an acceptance threshold")
    parser.add_argument("--tight-mm",type=float,default=1.0,help="Additional near-surface fraction")
    parser.add_argument("--color-mm",type=float,default=1.0,help="Common clipped heatmap scale")
    parser.add_argument("--heatmaps",type=int,default=5,help="Number of worst pairs to plot")
    parser.add_argument("--display-points",type=int,default=30000,help="Plot budget per direction; statistics remain full resolution")
    parser.add_argument("--workers",type=int,default=2)
    args = parser.parse_args()
    try:
        analyze(args.report,args.output,args.cloud_dir,args.distance_mm,args.tight_mm,
                args.color_mm,args.heatmaps,args.display_points,args.workers)
    except (ValueError,OSError,KeyError,TypeError) as error:
        parser.exit(1,f"Analysis failed: {error}\n")


if __name__ == "__main__":
    main()
