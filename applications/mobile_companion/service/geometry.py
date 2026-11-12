"""Read project PLY/STL without modifying coordinates; build bounded previews."""
from __future__ import annotations

import array
import math
import struct
from pathlib import Path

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
