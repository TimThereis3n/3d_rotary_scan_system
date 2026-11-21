"""Read project PLY/STL without modifying coordinates; build bounded previews."""
from __future__ import annotations

import array
import json
import math
import re
import struct
import threading
from pathlib import Path

_TOPOLOGY_CACHE_LOCK = threading.Lock()

MAX_VERTICES = 5_000_000
MAX_FACES = 3_000_000
TYPES = {"char": "b", "int8": "b", "uchar": "B", "uint8": "B", "short": "h",
         "int16": "h", "ushort": "H", "uint16": "H", "int": "i", "int32": "i",
         "uint": "I", "uint32": "I", "float": "f", "float32": "f", "double": "d", "float64": "d"}


def _normal(a, b, c):
    u = [b[i] - a[i] for i in range(3)]
    v = [c[i] - a[i] for i in range(3)]
    n = (u[1]*v[2]-u[2]*v[1], u[2]*v[0]-u[0]*v[2], u[0]*v[1]-u[1]*v[0])
    length = math.sqrt(sum(x*x for x in n))
    return tuple(x / length for x in n) if length > 1e-20 else (0., 0., 1.)


def inspect_model(path: Path, preview_path: Path, budget=150_000):
    """Return full-data bounds/counts; preview coordinates stay in source mm."""
    budget = max(3, min(int(budget), 600_000))
    xyz, colors, faces = _read_ply(path) if path.suffix.lower() == ".ply" else _read_stl(path)
    count = len(xyz) // 3
    if not count:
        raise ValueError("Model contains no vertices")
    bounds = [[min(xyz[i::3]) for i in range(3)], [max(xyz[i::3]) for i in range(3)]]
    output = array.array("f")
    if faces:
        face_count = len(faces) // 3
        stride = max(1, math.ceil(face_count / max(1, budget // 3)))
        for face in range(0, face_count, stride):
            ids = faces[face*3:face*3+3]
            vertices = [xyz[j*3:j*3+3] for j in ids]
            normal = _normal(*vertices)
            for j, vertex in zip(ids, vertices):
                output.extend((*vertex, *colors[j*3:j*3+3], *normal))
    else:
        stride = max(1, math.ceil(count / budget))
        for i in range(0, count, stride):
            output.extend((*xyz[i*3:i*3+3], *colors[i*3:i*3+3], 0., 0., 0.))
    import sys
    if sys.byteorder != "little":
        output.byteswap()
    with preview_path.open("wb") as stream:
        stream.write(struct.pack("<4sII", b"SCN1", 1 if faces else 0, len(output)//9))
        output.tofile(stream)
    return {"kind": "mesh" if faces else "point_cloud", "vertices": count,
            "faces": len(faces)//3, "bounds_mm": bounds,
            "preview_vertices": len(output)//9, "unit": "mm", "coordinates": "source"}


def _checked_vertex(values):
    if len(values) != 3 or not all(math.isfinite(x) and abs(x) <= 1e9 for x in values):
        raise ValueError("Invalid/non-finite model coordinates")


def _read_ply(path):
    xyz, colors, faces = array.array("f"), array.array("f"), array.array("I")
    with path.open("rb") as stream:
        if stream.readline().strip() != b"ply":
            raise ValueError("Invalid PLY signature")
        elements, encoding, current = [], None, None
        for _ in range(2048):
            line = stream.readline(8193)
            if not line or len(line) > 8192:
                raise ValueError("Invalid PLY header")
            words = line.decode("ascii").strip().split()
            if not words:
                continue
            if words[0] == "end_header":
                break
            if words[0] == "format":
                encoding = words[1]
            elif words[0] == "element":
                current = [words[1], int(words[2]), []]
                elements.append(current)
            elif words[0] == "property":
                if current is None:
                    raise ValueError("PLY property without element")
                current[2].append(words[1:])
        else:
            raise ValueError("PLY header too long")
        if encoding not in ("ascii", "binary_little_endian", "binary_big_endian"):
            raise ValueError("Unsupported PLY encoding")
        if not elements or elements[0][0] != "vertex" or any(e[0] not in ("vertex", "face") for e in elements):
            raise ValueError("Expected vertex followed by optional face element")
        if len({e[0] for e in elements}) != len(elements):
            raise ValueError("Duplicate PLY elements")
        endian = ">" if encoding == "binary_big_endian" else "<"
        for name, count, properties in elements:
            limit = MAX_VERTICES if name == "vertex" else MAX_FACES
            if count < 0 or count > limit:
                raise ValueError("Model exceeds supported element limit")
            prop_names = [p[-1] for p in properties]
            if name == "vertex" and not {"x", "y", "z"}.issubset(prop_names):
                raise ValueError("PLY missing XYZ")
            for _ in range(count):
                values = {}
                tokens = iter(stream.readline(65537).decode("ascii").split()) if encoding == "ascii" else None
                for prop in properties:
                    def scalar(type_name):
                        code = TYPES.get(type_name)
                        if not code:
                            raise ValueError("Unsupported PLY scalar type")
                        if tokens is not None:
                            return float(next(tokens)) if code in "fd" else int(next(tokens))
                        size = struct.calcsize(code)
                        data = stream.read(size)
                        if len(data) != size:
                            raise ValueError("Truncated PLY data")
                        return struct.unpack(endian+code, data)[0]
                    if prop[0] == "list":
                        n = scalar(prop[1])
                        if n < 0 or n > 4096:
                            raise ValueError("Invalid PLY list length")
                        values[prop[-1]] = [scalar(prop[2]) for _ in range(n)]
                    else:
                        values[prop[-1]] = scalar(prop[0])
                if name == "vertex":
                    vertex = [float(values[k]) for k in ("x", "y", "z")]
                    _checked_vertex(vertex)
                    xyz.extend(vertex)
                    color = [max(0., min(1., float(values.get(k, d))/255.))
                             for k, d in zip(("red", "green", "blue"), (103, 222, 187))]
                    colors.extend(color)
                else:
                    ids = values.get("vertex_indices", values.get("vertex_index"))
                    if not isinstance(ids, list) or len(ids) != 3:
                        raise ValueError("Only triangular PLY faces are supported")
                    if any(not isinstance(i, int) or i < 0 or i >= len(xyz)//3 for i in ids):
                        raise ValueError("PLY face index out of bounds")
                    faces.extend(ids)
    return xyz, colors, faces


def _read_stl(path):
    xyz, faces = array.array("f"), array.array("I")
    size = path.stat().st_size
    with path.open("rb") as stream:
        header = stream.read(84)
        binary_faces = struct.unpack("<I", header[80:84])[0] if len(header) == 84 else -1
        if size == 84 + binary_faces * 50:
            if binary_faces > MAX_FACES or binary_faces*3 > MAX_VERTICES:
                raise ValueError("STL exceeds supported size")
            for _ in range(binary_faces):
                record = struct.unpack("<12fH", stream.read(50))
                for j in (3, 6, 9):
                    vertex = record[j:j+3]
                    _checked_vertex(vertex)
                    faces.append(len(xyz)//3)
                    xyz.extend(vertex)
        else:
            stream.seek(0)
            for line in stream:
                words = line.decode("ascii").strip().split()
                if words and words[0].lower() == "vertex":
                    vertex = [float(v) for v in words[1:]]
                    _checked_vertex(vertex)
                    if len(xyz)//3 >= MAX_VERTICES:
                        raise ValueError("STL exceeds supported size")
                    faces.append(len(xyz)//3)
                    xyz.extend(vertex)
            if len(faces) % 3 or not faces:
                raise ValueError("Invalid STL triangle data")
    colors = array.array("f", (c for _ in range(len(xyz)//3) for c in (.40, .87, .73)))
    return xyz, colors, faces


def _skipped_topology(max_faces: int) -> dict:
    return {
        "topology_applicable": True,
        "closed_edge_topology": None,
        "boundary_edges": None,
        "nonmanifold_edges": None,
        "inconsistent_winding_edges": None,
        "degenerate_faces": None,
        "signed_volume_mm3": None,
        "volume_cm3": None,
        "self_intersections_checked": False,
        "topology_note": f"面数超过 {max_faces}，已跳过实时边拓扑扫描",
    }


def _ply_face_count(path: Path) -> int:
    with path.open("rb") as stream:
        if stream.readline().strip() != b"ply":
            raise ValueError("Invalid PLY signature")
        for _ in range(2048):
            line = stream.readline(8193)
            if not line or len(line) > 8192:
                raise ValueError("Invalid PLY header")
            words = line.decode("ascii").strip().split()
            if not words:
                continue
            if words[0] == "end_header":
                break
            if words[0] == "element" and len(words) >= 3 and words[1] == "face":
                return int(words[2])
    return 0


def _compute_mesh_topology(triangle_iter) -> dict:
    vertex_ids: dict[tuple[float, float, float], int] = {}
    edge_counts: dict[int, int] = {}
    edge_dirs: dict[int, int] = {}
    degenerate = 0
    volume = 0.0
    triangles = 0

    for a, b, c in triangle_iter:
        triangles += 1
        ux, uy, uz = b[0] - a[0], b[1] - a[1], b[2] - a[2]
        vx, vy, vz = c[0] - a[0], c[1] - a[1], c[2] - a[2]
        cx = uy * vz - uz * vy
        cy = uz * vx - ux * vz
        cz = ux * vy - uy * vx
        if cx * cx + cy * cy + cz * cz < 1e-18:
            degenerate += 1
        volume += (
            a[0] * (b[1] * c[2] - b[2] * c[1])
            - a[1] * (b[0] * c[2] - b[2] * c[0])
            + a[2] * (b[0] * c[1] - b[1] * c[0])
        ) / 6.0

        ia = vertex_ids.get(a)
        if ia is None:
            ia = len(vertex_ids)
            vertex_ids[a] = ia
        ib = vertex_ids.get(b)
        if ib is None:
            ib = len(vertex_ids)
            vertex_ids[b] = ib
        ic = vertex_ids.get(c)
        if ic is None:
            ic = len(vertex_ids)
            vertex_ids[c] = ic

        for x, y in ((ia, ib), (ib, ic), (ic, ia)):
            key = (x << 32) | y if x < y else (y << 32) | x
            edge_counts[key] = edge_counts.get(key, 0) + 1
            edge_dirs[key] = edge_dirs.get(key, 0) + (1 if x < y else -1)

    if triangles == 0:
        return {"topology_applicable": False, "topology_note": "当前模型不含三角面"}

    boundary = 0
    nonmanifold = 0
    winding = 0
    for key, count in edge_counts.items():
        if count == 1:
            boundary += 1
        elif count > 2:
            nonmanifold += 1
        elif edge_dirs[key] != 0:
            winding += 1

    closed = (boundary == 0 and nonmanifold == 0 and winding == 0)
    signed_vol = round(volume, 3)
    return {
        "topology_applicable": True,
        "unique_vertices": len(vertex_ids),
        "closed_edge_topology": closed,
        "boundary_edges": boundary,
        "nonmanifold_edges": nonmanifold,
        "inconsistent_winding_edges": winding,
        "degenerate_faces": degenerate,
        "signed_volume_mm3": signed_vol,
        "volume_cm3": round(abs(volume) / 1000.0, 3),
        "self_intersections_checked": False,
        "topology_note": "",
    }


def inspect_mesh_topology(path: Path, max_faces: int = 600_000) -> dict:
    """Read-only edge-topology inspection for STL and triangular PLY meshes."""
    path = Path(path)
    suffix = path.suffix.lower()
    if suffix == ".stl":
        size = path.stat().st_size
        with path.open("rb") as stream:
            header = stream.read(84)
            binary_faces = struct.unpack("<I", header[80:84])[0] if len(header) == 84 else -1
            if size == 84 + binary_faces * 50:
                if binary_faces == 0:
                    return {"topology_applicable": False, "topology_note": "当前模型不含三角面"}
                if binary_faces > max_faces:
                    return _skipped_topology(max_faces)
                raw = stream.read()
                return _compute_mesh_topology(
                    (rec[3:6], rec[6:9], rec[9:12]) for rec in struct.iter_unpack("<12fH", raw)
                )
        xyz, _, faces = _read_stl(path)
    elif suffix == ".ply":
        face_count = _ply_face_count(path)
        if face_count == 0:
            return {"topology_applicable": False, "topology_note": "当前模型不含三角面"}
        if face_count > max_faces:
            return _skipped_topology(max_faces)
        xyz, _, faces = _read_ply(path)
    else:
        return {"topology_applicable": False, "topology_note": "当前模型不含三角面"}

    face_count = len(faces) // 3
    if face_count == 0:
        return {"topology_applicable": False, "topology_note": "当前模型不含三角面"}
    if face_count > max_faces:
        return _skipped_topology(max_faces)

    return _compute_mesh_topology(
        (
            (xyz[faces[i] * 3], xyz[faces[i] * 3 + 1], xyz[faces[i] * 3 + 2]),
            (xyz[faces[i + 1] * 3], xyz[faces[i + 1] * 3 + 1], xyz[faces[i + 1] * 3 + 2]),
            (xyz[faces[i + 2] * 3], xyz[faces[i + 2] * 3 + 1], xyz[faces[i + 2] * 3 + 2]),
        )
        for i in range(0, len(faces), 3)
    )


def model_parameters(
    store: Path,
    model_id: str,
    include_topology: bool = True,
    topology_cache: dict | None = None,
) -> dict:
    """Return bounded, read-only model geometry and optional mesh topology parameters."""
    if not isinstance(model_id, str) or not re.fullmatch(r"[a-f0-9]{24}", model_id):
        raise ValueError("Invalid model ID")
    folder = Path(store) / "models" / model_id
    meta_path = folder / "model.json"
    if not meta_path.is_file():
        raise FileNotFoundError("Model not found")
    meta = json.loads(meta_path.read_text(encoding="utf-8"))
    bounds = meta["bounds_mm"]
    bmin = [float(bounds[0][i]) for i in range(3)]
    bmax = [float(bounds[1][i]) for i in range(3)]
    size_xyz = [bmax[i] - bmin[i] for i in range(3)]
    center = [(bmin[i] + bmax[i]) * 0.5 for i in range(3)]
    diagonal = math.sqrt(sum(d * d for d in size_xyz))
    bbox_volume_cm3 = (size_xyz[0] * size_xyz[1] * size_xyz[2]) / 1000.0
    orig = meta["files"]["original"]
    file_name = str(orig["name"])
    if file_name not in ("original.ply", "original.stl"):
        raise ValueError("Unsupported model file name")

    result = {
        "id": meta["id"],
        "revision": meta["revision"],
        "name": meta["name"],
        "kind": meta["kind"],
        "result_type": meta.get("result_type", "other"),
        "created": meta.get("created", ""),
        "unit": meta.get("unit", "mm"),
        "coordinates": meta.get("coordinates", "source"),
        "vertices": int(meta["vertices"]),
        "faces": int(meta.get("faces", 0)),
        "preview_vertices": int(meta.get("preview_vertices", 0)),
        "file_name": file_name,
        "file_size_bytes": int(orig["size"]),
        "bbox_min_mm": [round(v, 3) for v in bmin],
        "bbox_max_mm": [round(v, 3) for v in bmax],
        "size_xyz_mm": [round(v, 3) for v in size_xyz],
        "height_axis": "y",
        "height_mm": round(size_xyz[1], 3),
        "center_mm": [round(v, 3) for v in center],
        "diagonal_mm": round(diagonal, 3),
        "bbox_volume_cm3": round(bbox_volume_cm3, 3),
    }

    if meta["kind"] == "point_cloud":
        result.update({
            "topology_applicable": False,
            "closed_edge_topology": None,
            "boundary_edges": None,
            "nonmanifold_edges": None,
            "inconsistent_winding_edges": None,
            "degenerate_faces": None,
            "signed_volume_mm3": None,
            "volume_cm3": None,
            "self_intersections_checked": False,
            "topology_note": "点云不含三角面",
        })
        return result

    if include_topology:
        cache_key = (meta["id"], meta["revision"])
        topo = None
        if topology_cache is not None:
            with _TOPOLOGY_CACHE_LOCK:
                cached = topology_cache.get(cache_key)
                if cached is not None:
                    topo = dict(cached)
        if topo is None:
            topo = inspect_mesh_topology(folder / file_name)
            if topology_cache is not None:
                with _TOPOLOGY_CACHE_LOCK:
                    if cache_key not in topology_cache and len(topology_cache) >= 16:
                        topology_cache.pop(next(iter(topology_cache)), None)
                    topology_cache[cache_key] = dict(topo)
        result.update({
            "closed_edge_topology": None,
            "boundary_edges": None,
            "nonmanifold_edges": None,
            "inconsistent_winding_edges": None,
            "degenerate_faces": None,
            "signed_volume_mm3": None,
            "volume_cm3": None,
            "self_intersections_checked": False,
            **topo,
        })
    else:
        result.update({
            "topology_applicable": True,
            "closed_edge_topology": None,
            "boundary_edges": None,
            "nonmanifold_edges": None,
            "inconsistent_winding_edges": None,
            "degenerate_faces": None,
            "signed_volume_mm3": None,
            "volume_cm3": None,
            "self_intersections_checked": False,
            "topology_note": "按请求跳过边拓扑检查",
        })
    return result
