#!/usr/bin/env python3
"""Make absolute links relative inside a copied sysroot, never on the target."""
import argparse
import os
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("sysroot", type=Path)
args = parser.parse_args()
root = args.sysroot.resolve()
if root == Path("/") or not (root / "usr/include").is_dir():
    parser.error("expected a populated, isolated sysroot")
count = 0
for directory, dirs, files in os.walk(root, followlinks=False):
    for name in dirs + files:
        path = Path(directory) / name
        if path.is_symlink():
            target = os.readlink(path)
            if target.startswith("/"):
                relative = os.path.relpath(root / target.lstrip("/"), path.parent)
                path.unlink()
                path.symlink_to(relative)
                count += 1
print(f"Relocated {count} absolute symlinks inside {root}")
