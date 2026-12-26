#!/usr/bin/env python3
"""Generate 5 realistic mm-scale PLY/STL test models for ScanCompanion v0.4."""

import math
import os
import random
import struct
import sys
from collections import defaultdict

OUT_DIR = sys.argv[1] if len(sys.argv) > 1 else "/tmp/test_models"
os.makedirs(OUT_DIR, exist_ok=True)


def write_binary_ply_points(path, points, colors):
    n = len(points)
    header = (
        "ply\n"
        "format binary_little_endian 1.0\n"
        f"element vertex {n}\n"
        "property float x\n"
        "property float y\n"
        "property float z\n"
        "property uchar red\n"
        "property uchar green\n"
        "property uchar blue\n"
        "end_header\n"
    ).encode("ascii")
    with open(path, "wb") as f:
        f.write(header)
        buf = bytearray()
        pack = struct.pack
        for (x, y, z), (r, g, b) in zip(points, colors):
            buf += pack("<fffBBB", x, y, z, r, g, b)
        f.write(buf)


def write_binary_ply_mesh(path, vertices, colors, faces):
    nv = len(vertices)
    nf = len(faces)
    header = (
        "ply\n"
        "format binary_little_endian 1.0\n"
        f"element vertex {nv}\n"
        "property float x\n"
        "property float y\n"
        "property float z\n"
        "property uchar red\n"
        "property uchar green\n"
        "property uchar blue\n"
        f"element face {nf}\n"
        "property list uchar int vertex_indices\n"
        "end_header\n"
    ).encode("ascii")
    with open(path, "wb") as f:
        f.write(header)
        vbuf = bytearray()
        for (x, y, z), (r, g, b) in zip(vertices, colors):
            vbuf += struct.pack("<fffBBB", x, y, z, r, g, b)
        f.write(vbuf)
        fbuf = bytearray()
        for a, b, c in faces:
            fbuf += struct.pack("<Biii", 3, a, b, c)
        f.write(fbuf)


def write_binary_stl(path, vertices, faces, header_text="ScanCompanion v0.4 Test Mesh (mm)"):
    header = header_text.encode("ascii")[:80].ljust(80, b"\x00")
    assert not header.startswith(b"solid"), "Binary STL header must not start with 'solid'"
    with open(path, "wb") as f:
        f.write(header)
        f.write(struct.pack("<I", len(faces)))
        buf = bytearray()
        for a, b, c in faces:
            p0, p1, p2 = vertices[a], vertices[b], vertices[c]
            ux, uy, uz = p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]
            vx, vy, vz = p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2]
            nx = uy * vz - uz * vy
            ny = uz * vx - ux * vz
            nz = ux * vy - uy * vx
            ln = math.sqrt(nx * nx + ny * ny + nz * nz)
            if ln > 1e-12:
                nx, ny, nz = nx / ln, ny / ln, nz / ln
            else:
                nx, ny, nz = 0.0, 0.0, 1.0
            buf += struct.pack(
                "<12fH",
                nx, ny, nz,
                p0[0], p0[1], p0[2],
                p1[0], p1[1], p1[2],
                p2[0], p2[1], p2[2],
                0,
            )
        f.write(buf)


def analyze_mesh(vertices, faces):
    edges = defaultdict(int)
    area = 0.0
    vol6 = 0.0
    cx = sum(v[0] for v in vertices) / len(vertices)
    cy = sum(v[1] for v in vertices) / len(vertices)
    cz = sum(v[2] for v in vertices) / len(vertices)
    for a, b, c in faces:
        for u, v in ((a, b), (b, c), (c, a)):
            key = (u, v) if u < v else (v, u)
            edges[key] += 1
        p0, p1, p2 = vertices[a], vertices[b], vertices[c]
        ux, uy, uz = p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]
        vx, vy, vz = p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2]
        crx = uy * vz - uz * vy
        cry = uz * vx - ux * vz
        crz = ux * vy - uy * vx
        area += 0.5 * math.sqrt(crx * crx + cry * cry + crz * crz)
        ax, ay, az = p0[0] - cx, p0[1] - cy, p0[2] - cz
        bx, by, bz = p1[0] - cx, p1[1] - cy, p1[2] - cz
        dx, dy, dz = p2[0] - cx, p2[1] - cy, p2[2] - cz
        vol6 += ax * (by * dz - bz * dy) - ay * (bx * dz - bz * dx) + az * (bx * dy - by * dx)
    boundary = sum(1 for c in edges.values() if c == 1)
    non_manifold = sum(1 for c in edges.values() if c > 2)
    adj = defaultdict(list)
    for (u, v), cnt in edges.items():
        if cnt == 1:
            adj[u].append(v)
            adj[v].append(u)
    visited = set()
    loops = 0
    for node in adj:
        if node not in visited:
            loops += 1
            stack = [node]
            visited.add(node)
            while stack:
                cur = stack.pop()
                for nxt in adj[cur]:
                    if nxt not in visited:
                        visited.add(nxt)
                        stack.append(nxt)
    watertight = boundary == 0 and non_manifold == 0
    vol_cm3 = abs(vol6) / 6000.0 if watertight else None
    pla_g = vol_cm3 * 1.24 if vol_cm3 is not None else None
    xs = [v[0] for v in vertices]
    ys = [v[1] for v in vertices]
    zs = [v[2] for v in vertices]
    dims = (max(xs) - min(xs), max(ys) - min(ys), max(zs) - min(zs))
    return {
        "verts": len(vertices),
        "faces": len(faces),
        "boundary": boundary,
        "non_manifold": non_manifold,
        "holes": loops,
        "watertight": watertight,
        "area_cm2": area / 100.0,
        "vol_cm3": vol_cm3,
        "pla_g": pla_g,
        "dims": dims,
    }


def gen_01_aspheric_lens_cloud():
    """60,000-pt optical aspheric lens assembly (mm): 80mm aperture, 104mm flange, 30mm sag."""
    rng = random.Random(20261226)
    pts = []
    cols = []

    # 1. Optical aspheric dome (diameter 80.0 mm -> r in [0, 40], center peak y = 30.0 mm)
    for _ in range(28000):
        r = 40.0 * math.sqrt(rng.random())
        theta = rng.random() * math.tau
        x = r * math.cos(theta)
        z = r * math.sin(theta)
        rn = r / 40.0
        y = 30.0 - 19.0 * (rn ** 2) - 3.0 * (rn ** 4) + rng.gauss(0.0, 0.06)
        pts.append((x, y, z))
        # Optical glass subtle cyan-silver coating tint
        t = max(0.0, min(1.0, (y - 8.0) / 22.0))
        cols.append((int(120 + 95 * t), int(195 + 45 * t), int(235 + 15 * t)))

    # 2. Precision mounting flange (r in [40, 52] -> outer dia 104.0 mm, height 8.0 mm -> 0.0 mm)
    for _ in range(18000):
        theta = rng.random() * math.tau
        if rng.random() < 0.55:
            r = 40.0 + rng.random() * 12.0
            y = 8.0
            # 4 kinematic alignment notches
            if math.cos(4.0 * theta) > 0.90 and r > 44.0:
                y -= 3.5
            y += rng.gauss(0.0, 0.05)
        else:
            r = 52.0 + rng.gauss(0.0, 0.04)
            y = rng.random() * 8.0
        x = r * math.cos(theta)
        z = r * math.sin(theta)
        pts.append((x, y, z))
        cols.append((196, 174, 126))  # anodized brass-gold mount

    # 3. Reference stage baseplate (120 x 120 mm, cutout r < 52 mm, y = 0.0 mm)
    added = 0
    while added < 14000:
        x = (rng.random() * 2.0 - 1.0) * 60.0
        z = (rng.random() * 2.0 - 1.0) * 60.0
        if x * x + z * z < 52.0 * 52.0:
            continue
        y = rng.gauss(0.0, 0.06)
        pts.append((x, y, z))
        cols.append((95, 118, 132))  # slate aluminum stage
        added += 1

    path = os.path.join(OUT_DIR, "01_aspheric_lens_scan.ply")
    write_binary_ply_points(path, pts, cols)
    print(f"[01] {path} -> {len(pts)} pts, {os.path.getsize(path)/1024:.1f} KB")


def build_revolved_mesh(n_rings=120, n_seg=96, height=66.0, open_holes=False):
    """Build a revolved smooth optical vase/housing mesh (closed watertight or with 2 holes)."""
    verts = []
    faces = []

    def profile_r(t):
        # t in [0, 1], smooth G2 spline-like profile
        return 26.0 + 11.5 * math.sin(t * math.pi * 1.45 - 0.35) + 3.2 * math.cos(t * math.pi * 3.0)

    def radius_at(t, theta):
        base = profile_r(t)
        # Gentle optical fluting in middle band
        envelope = math.sin(t * math.pi) ** 1.5
        ripple = 1.6 * envelope * math.cos(8.0 * theta + 1.8 * t)
        return base + ripple

    # Rings 0..n_rings
    for j in range(n_rings + 1):
        t = j / n_rings
        y = t * height
        for i in range(n_seg):
            theta = i * math.tau / n_seg
            r = radius_at(t, theta)
            verts.append((r * math.cos(theta), y, r * math.sin(theta)))

    bottom_center = len(verts)
    verts.append((0.0, 0.0, 0.0))
    top_center = len(verts)
    verts.append((0.0, height, 0.0))

    # Side quads -> triangles (outward CCW normals)
    for j in range(n_rings):
        for i in range(n_seg):
            if open_holes:
                # Carve a clean rectangular/elliptical side reflection hole around mid-height
                dj = (j - n_rings * 0.56) / 11.0
                di = (i - n_seg * 0.25) / 8.0
                if dj * dj + di * di < 1.0:
                    continue
            i_next = (i + 1) % n_seg
            v00 = j * n_seg + i
            v01 = j * n_seg + i_next
            v10 = (j + 1) * n_seg + i
            v11 = (j + 1) * n_seg + i_next
            faces.append((v00, v10, v11))
            faces.append((v00, v11, v01))

    # Top cap (always closed)
    top_ring = n_rings * n_seg
    for i in range(n_seg):
        i_next = (i + 1) % n_seg
        faces.append((top_center, top_ring + i_next, top_ring + i))

    # Bottom cap (closed for watertight model, omitted for open_holes model -> 2nd hole loop)
    if not open_holes:
        for i in range(n_seg):
            i_next = (i + 1) % n_seg
            faces.append((bottom_center, i, i_next))

    # Remove unreferenced bottom_center if open_holes
    if open_holes:
        used = sorted({idx for tri in faces for idx in tri})
        remap = {old: new for new, old in enumerate(used)}
        verts = [verts[old] for old in used]
        faces = [(remap[a], remap[b], remap[c]) for a, b, c in faces]

    return verts, faces


def gen_02_watertight_stl():
    verts, faces = build_revolved_mesh(n_rings=110, n_seg=96, height=66.0, open_holes=False)
    path = os.path.join(OUT_DIR, "02_optical_housing_watertight.stl")
    write_binary_stl(path, verts, faces, "ScanCompanion v0.4 Watertight Optical Housing (mm)")
    info = analyze_mesh(verts, faces)
    print(f"[02] {path} -> {os.path.getsize(path)/1024:.1f} KB | {info}")
    assert info["watertight"] and info["holes"] == 0 and info["non_manifold"] == 0


def gen_03_holes_stl():
    verts, faces = build_revolved_mesh(n_rings=96, n_seg=84, height=82.0, open_holes=True)
    path = os.path.join(OUT_DIR, "03_scanned_vase_with_holes.stl")
    write_binary_stl(path, verts, faces, "ScanCompanion v0.4 Scanned Vase With 2 Holes (mm)")
    info = analyze_mesh(verts, faces)
    print(f"[03] {path} -> {os.path.getsize(path)/1024:.1f} KB | {info}")
    assert (not info["watertight"]) and info["holes"] == 2 and info["boundary"] > 50


def torus_knot_point(u, v, tube_r=8.5, scale=36.0):
    p, q = 3.0, 2.0
    r_core = (1.0 + 0.36 * math.cos(q * u)) * scale
    cx = r_core * math.cos(p * u)
    cy = 0.42 * scale * math.sin(q * u)
    cz = r_core * math.sin(p * u)

    du = 1e-4
    r2 = (1.0 + 0.36 * math.cos(q * (u + du))) * scale
    tx = r2 * math.cos(p * (u + du)) - cx
    ty = 0.42 * scale * math.sin(q * (u + du)) - cy
    tz = r2 * math.sin(p * (u + du)) - cz
    tl = math.sqrt(tx * tx + ty * ty + tz * tz)
    tx, ty, tz = tx / tl, ty / tl, tz / tl

    # Stable parallel frame reference using radial vector from origin
    rl = math.sqrt(cx * cx + cy * cy + cz * cz)
    rx, ry, rz = cx / rl, cy / rl, cz / rl
    # n = normalize(r - (r.t)*t)
    dot = rx * tx + ry * ty + rz * tz
    nx, ny, nz = rx - dot * tx, ry - dot * ty, rz - dot * tz
    nl = math.sqrt(nx * nx + ny * ny + nz * nz)
    nx, ny, nz = nx / nl, ny / nl, nz / nl
    # b = t x n
    bx = ty * nz - tz * ny
    by = tz * nx - tx * nz
    bz = tx * ny - ty * nx

    cv, sv = math.cos(v) * tube_r, math.sin(v) * tube_r
    return (
        cx + nx * cv + bx * sv,
        cy + ny * cv + by * sv,
        cz + nz * cv + bz * sv,
    )


def gen_04_and_05_torus_pair():
    nu, nv = 240, 48
    verts = []
    cols = []
    faces = []
    for iu in range(nu):
        u = iu * math.tau / nu
        for iv in range(nv):
            v = iv * math.tau / nv
            x, y, z = torus_knot_point(u, v)
            verts.append((x, y, z))
            # Smooth cyan-to-amber parametric RGB color along curve
            s = 0.5 + 0.5 * math.sin(u * 3.0)
            r = int(42 + 195 * s)
            g = int(190 - 25 * s)
            b = int(218 - 145 * s)
            cols.append((r, g, b))

    for iu in range(nu):
        iu_n = (iu + 1) % nu
        for iv in range(nv):
            iv_n = (iv + 1) % nv
            a = iu * nv + iv
            b = iu_n * nv + iv
            c = iu_n * nv + iv_n
            d = iu * nv + iv_n
            faces.append((a, c, b))
            faces.append((a, d, c))

    mesh_path = os.path.join(OUT_DIR, "04_torus_knot_mesh_rgb.ply")
    write_binary_ply_mesh(mesh_path, verts, cols, faces)
    info = analyze_mesh(verts, faces)
    print(f"[04] {mesh_path} -> {os.path.getsize(mesh_path)/1024:.1f} KB | {info}")
    assert info["watertight"] and info["holes"] == 0 and info["non_manifold"] == 0

    # Companion point cloud in the SAME millimeter frame with subtle scan noise + 1.4mm local drift for A/B compare
    rng = random.Random(20261227)
    c_pts = []
    c_cols = []
    for _ in range(45000):
        u = rng.random() * math.tau
        v = rng.random() * math.tau
        # Simulate slight radial scan calibration drift (+0.8mm) + 0.25mm noise
        x, y, z = torus_knot_point(u, v, tube_r=8.95)
        x += 1.2 + rng.gauss(0.0, 0.25)
        y += 0.4 + rng.gauss(0.0, 0.25)
        z -= 0.7 + rng.gauss(0.0, 0.25)
        c_pts.append((x, y, z))
        c_cols.append((245, 178, 66))

    cloud_path = os.path.join(OUT_DIR, "05_torus_knot_cloud_compare.ply")
    write_binary_ply_points(cloud_path, c_pts, c_cols)
    print(f"[05] {cloud_path} -> {len(c_pts)} pts, {os.path.getsize(cloud_path)/1024:.1f} KB")


if __name__ == "__main__":
    gen_01_aspheric_lens_cloud()
    gen_02_watertight_stl()
    gen_03_holes_stl()
    gen_04_and_05_torus_pair()
    print("ALL 5 TEST MODELS GENERATED AND VERIFIED SUCCESSFULLY.")
