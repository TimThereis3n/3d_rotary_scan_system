"""Compare native Windows reconstruction against saved MATLAB measurements."""
from pathlib import Path
import argparse
import hashlib
import json
import sys

import h5py
import numpy as np
from PIL import Image


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('native',type=Path)
    parser.add_argument('reference',type=Path)
    args=parser.parse_args()
    matlab=Path(__file__).resolve().parents[1]/'PST16_CyclicGC/matlab'
    sys.path.insert(0,str(matlab/'build/depth_validation'))
    from verify_standard_objects import read_ply
    records=[]
    for group in sorted((args.reference/'groups').glob('group_*')):
        name=group.name
        with h5py.File(group/'continuous_mapping.mat','r') as stream:
            depth=stream['continuousDepthMM'][:].T
            evidence=stream['continuousEvidenceMask'][:].T.astype(bool)
        folder=args.native/'validation_data'/name
        actual=np.fromfile(folder/'depth_f32.bin',dtype='<f4').reshape(depth.shape)
        mask=np.isfinite(depth);actual_mask=np.isfinite(actual)
        assert np.array_equal(mask,actual_mask),f'{name}: valid pixels differ'
        assert np.array_equal(depth,actual,equal_nan=True),f'{name}: depth values differ'
        actual_evidence=np.array(Image.open(folder/'direct_evidence.png'))>0
        assert np.array_equal(evidence,actual_evidence),f'{name}: direct evidence differs'
        expected=read_ply(args.reference/'local_clouds'/f'{name}_postprocessed_local.ply')
        actual_points=read_ply(folder/'raw_points.ply')
        assert len(expected)==len(actual_points)==mask.sum()
        for coordinate in 'xyz':
            assert np.array_equal(expected[coordinate],actual_points[coordinate]),f'{name}: {coordinate} coordinates differ'
        records.append({'group':name,'points':len(expected),'all_depth_values_equal':True,
                        'all_xyz_values_equal':True,'evidence_equal':True})
        print(f'[Verified T16] {name}: {len(expected)} points, all depth/XYZ/evidence exactly equal',flush=True)
    assert len(records)==24
    manifest=json.loads((args.reference/'input_manifest.json').read_text(encoding='utf-8-sig'))
    unchanged=0
    for relative,entry in manifest.items():
        if relative.endswith('ICP_reconstruction.exe'):
            continue  # The intentionally rebuilt executable is the task output.
        with (matlab.parents[2]/relative).open('rb') as stream:
            assert hashlib.file_digest(stream,'sha256').hexdigest()==entry['sha256'],relative
        unchanged+=1
    result={'passed':True,'groups':records,'unchanged_source_inputs':unchanged,
            'comparison':'All finite masks, depth float32 values, XYZ float32 values, point order and evidence match exactly'}
    (args.native/'matlab_equivalence.json').write_text(json.dumps(result,indent=2),encoding='utf-8')


if __name__=='__main__':
    main()
