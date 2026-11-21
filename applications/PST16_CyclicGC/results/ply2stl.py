"""Convert a binary/ascii PLY mesh to binary STL (no external deps).

Usage: python ply2stl.py input.ply [output.stl]
The output name defaults to the input name with an .stl suffix.
Polygon faces are fan-triangulated; normals are recomputed from the triangles.
"""
import os
import struct
import sys

TYPES = {
    "char": "b", "int8": "b", "uchar": "B", "uint8": "B",
    "short": "h", "int16": "h", "ushort": "H", "uint16": "H",
    "int": "i", "int32": "i", "uint": "I", "uint32": "I",
    "float": "f", "float32": "f", "double": "d", "float64": "d",
}


def read_ply(path):
    with open(path, "rb") as f:
        data = f.read()
    end = data.find(b"end_header")
    if end < 0:
        raise SystemExit("no end_header")
    end = data.find(b"\n", end) + 1
    header = data[:end].decode("ascii", "replace").splitlines()
    if header[0].strip() != "ply":
        raise SystemExit("not a ply file")
    fmt = None
    elements = []  # [name, count, [props]]
    for line in header[1:]:
        tok = line.split()
        if not tok:
            continue
        if tok[0] == "format":
            fmt = tok[1]
        elif tok[0] == "element":
            elements.append([tok[1], int(tok[2]), []])
        elif tok[0] == "property":
            if not elements:
                raise SystemExit("property before element")
            if tok[1] == "list":
                elements[-1][2].append((tok[4], ("list", TYPES[tok[2]], TYPES[tok[3]])))
            else:
                elements[-1][2].append((tok[2], TYPES[tok[1]]))
    if fmt not in ("binary_little_endian", "binary_big_endian", "ascii"):
        raise SystemExit("unsupported format " + str(fmt))

    if fmt == "ascii":
        rows = data[end:].decode("ascii", "replace").split("\n")
        pos = 0
        result = {}
        for name, count, props in elements:
            values = []
            for _ in range(count):
                while pos < len(rows) and not rows[pos].strip():
                    pos += 1
                tok = rows[pos].split()
                pos += 1
                row, k = [], 0
                for pname, ptype in props:
                    if isinstance(ptype, tuple):
                        n = int(tok[k]); k += 1
                        row.append([int(tok[k + i]) for i in range(n)]); k += n
                    else:
                        row.append(float(tok[k])); k += 1
                values.append(row)
            result[name] = (props, values)
        return result

    order = "<" if fmt == "binary_little_endian" else ">"
    result = {}
    off = end
    for name, count, props in elements:
        values = []
        if all(not isinstance(p[1], tuple) for p in props):
            st = struct.Struct(order + "".join(p[1] for p in props))
            for _ in range(count):
                values.append(list(st.unpack_from(data, off)))
                off += st.size
        else:
            for _ in range(count):
                row = []
                for pname, ptype in props:
                    if isinstance(ptype, tuple):
                        n = struct.unpack_from(order + ptype[1], data, off)[0]
                        off += struct.calcsize(order + ptype[1])
                        vals = list(struct.unpack_from(order + ptype[2] * n, data, off))
                        off += struct.calcsize(order + ptype[2]) * n
                        row.append(vals)
                    else:
                        row.append(struct.unpack_from(order + ptype, data, off)[0])
                        off += struct.calcsize(order + ptype)
                values.append(row)
        result[name] = (props, values)
    if off != len(data):
        sys.stderr.write("warning: %d trailing bytes\n" % (len(data) - off))
    return result


def main(src, dst=None):
    if not dst:
        dst = os.path.splitext(src)[0] + ".stl"
    ply = read_ply(src)
    vprops, verts = ply["vertex"]
    names = [p[0] for p in vprops]
    ix, iy, iz = names.index("x"), names.index("y"), names.index("z")
    xyz = [(v[ix], v[iy], v[iz]) for v in verts]

    faces = []
    if "face" in ply:
        fprops, frows = ply["face"]
        idx = [i for i, p in enumerate(fprops) if isinstance(p[1], tuple)]
        if not idx:
            raise SystemExit("face element has no list property")
        for row in frows:
            poly = row[idx[0]]
            if len(poly) < 3:
                continue
            for k in range(1, len(poly) - 1):
                faces.append((poly[0], poly[k], poly[k + 1]))

    with open(dst, "wb") as out:
        out.write(b"reconstruction".ljust(80, b"\0"))
        out.write(struct.pack("<I", len(faces)))
        for a, b, c in faces:
            pa, pb, pc = xyz[a], xyz[b], xyz[c]
            ux, uy, uz = pb[0] - pa[0], pb[1] - pa[1], pb[2] - pa[2]
            vx, vy, vz = pc[0] - pa[0], pc[1] - pa[1], pc[2] - pa[2]
            nx, ny, nz = uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx
            ln = (nx * nx + ny * ny + nz * nz) ** 0.5
            if ln > 0:
                nx, ny, nz = nx / ln, ny / ln, nz / ln
            out.write(struct.pack("<12fH", nx, ny, nz, pa[0], pa[1], pa[2],
                                  pb[0], pb[1], pb[2], pc[0], pc[1], pc[2], 0))
    print("vertices=%d triangles=%d -> %s" % (len(xyz), len(faces), dst))


if __name__ == "__main__":
    if len(sys.argv) not in (2, 3):
        print(__doc__.strip())
        raise SystemExit(1)
    main(*sys.argv[1:])
