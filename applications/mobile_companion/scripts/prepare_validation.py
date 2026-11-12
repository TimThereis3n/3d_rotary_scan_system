"""Publish explicitly selected existing results for a local emulator check."""
import argparse
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/"service"))
from scan_service import digest, initialize, pairing, publish


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--store",type=Path,required=True)
    parser.add_argument("--point-cloud",type=Path,required=True)
    parser.add_argument("--mesh",type=Path,required=True)
    parser.add_argument("--openssl",default="openssl")
    parser.add_argument("--address",default="https://10.0.2.2:8443")
    args=parser.parse_args()
    before={str(p.resolve()):digest(p) for p in (args.point_cloud,args.mesh)}
    if not (args.store/"config.json").exists():initialize(args.store,args.openssl)
    publish(args.store,args.mesh,"大卫 · 历史网格","mesh",True)
    publish(args.store,args.point_cloud,"大卫 · 24组普通合并","merged",True)
    pairing(args.store,args.address)
    after={path:digest(path) for path in before}
    if before!=after:raise RuntimeError("Source changed during validation preparation")
    (args.store/"source-verification.json").write_text(json.dumps({"before":before,"after":after,"unchanged":True},ensure_ascii=False,indent=2),encoding="utf-8")
    print("Validation snapshots and local pairing file prepared; input hashes unchanged.")


if __name__=="__main__":main()
