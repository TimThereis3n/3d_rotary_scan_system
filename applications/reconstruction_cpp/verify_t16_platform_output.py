"""Validate ARM64 T16 output against the saved Windows measurements."""
from pathlib import Path
import argparse
import csv
import json
import numpy as np
from PIL import Image


def read_ply(path):
    types={'float':'<f4','double':'<f8','uchar':'u1'}
    with path.open('rb') as stream:
        assert stream.readline().strip()==b'ply'
        assert stream.readline().strip()==b'format binary_little_endian 1.0'
        fields=[];count=0
        while True:
            line=stream.readline().decode('ascii').split()
            assert line,'Incomplete PLY header'
            if line[:2]==['element','vertex']:count=int(line[2])
            elif line[0]=='property':fields.append((line[2],types[line[1]]))
            elif line[0]=='end_header':break
        offset=stream.tell()
    dtype=np.dtype(fields)
    assert count>0 and path.stat().st_size==offset+count*dtype.itemsize
    return np.memmap(path,dtype=dtype,mode='r',offset=offset,shape=(count,))


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument('--reference',type=Path,required=True)
    parser.add_argument('--run',type=Path,action='append',required=True)
    parser.add_argument('--windows-scan',type=Path)
    parser.add_argument('--tolerance-mm',type=float,default=1e-4)
    parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args();records=[]
    for expected_folder in sorted(args.reference.glob('group_*')):
        if not expected_folder.is_dir():continue
        group=expected_folder.name
        matches=[root for root in args.run if (root/'group_maps'/group).is_dir()]
        assert len(matches)==1,(group,'Expected exactly one native run')
        root=matches[0];folder=root/'group_maps'/group
        expected=np.fromfile(expected_folder/'continuous_depth_f32.bin',dtype='<f4')
        actual=np.fromfile(folder/'continuous_depth_f32.bin',dtype='<f4')
        assert actual.shape==expected.shape and np.array_equal(np.isfinite(actual),np.isfinite(expected)),group
        finite=np.isfinite(expected);error=float(np.max(abs(actual[finite]-expected[finite])))
        assert error<=args.tolerance_mm,(group,error)
        assert np.array_equal(np.asarray(Image.open(expected_folder/'direct_evidence.png'))>0,
                              np.asarray(Image.open(folder/'direct_evidence.png'))>0),group
        expected_cloud=read_ply(args.reference/(group+'_postprocessed_local.ply'))
        candidates=list((root/'group_pointclouds').glob(group+'_*postprocessed*.ply'))
        # Full-scan suffix is postprocessed_local; single-frame suffix differs.
        assert len(candidates)==1,(group,candidates)
        cloud=read_ply(candidates[0]);assert len(cloud)==len(expected_cloud)==int(finite.sum()),group
        xyz=max(float(np.max(abs(cloud[c]-expected_cloud[c]))) for c in 'xyz')
        assert xyz<=args.tolerance_mm,(group,xyz)
        records.append({'group':group,'points':len(cloud),'depth_max_error_mm':error,
                        'xyz_max_error_mm':xyz,'valid_mask_equal':True,'evidence_equal':True})
        print('[Verified]',records[-1],flush=True)
    scans=[]
    for root in args.run:
        if not (root/'scan_run.json').exists():continue
        report=json.loads((root/'scan_run.json').read_text())
        assert report['complete'] and report['finalized']
        groups={g['id']:g for g in report['groups']}
        for g in groups.values():
            rotation=np.asarray(g['globalPose']['Rrow']);translation=np.asarray(g['globalPose']['trow']).ravel()
            assert np.max(abs(rotation@rotation.T-np.eye(3)))<1e-5 and abs(np.linalg.det(rotation)-1)<1e-5
            if g['referenceId']:
                ref=groups[g['referenceId']];r=np.asarray(g['relativePose']['Rrow']);t=np.asarray(g['relativePose']['trow']).ravel()
                assert np.max(abs(r@np.asarray(ref['globalPose']['Rrow'])-rotation))<1e-6
                assert np.max(abs(t@np.asarray(ref['globalPose']['Rrow'])+np.asarray(ref['globalPose']['trow']).ravel()-translation))<1e-6
        with (root/'fusion/fusion_quality.csv').open() as stream:votes=list(csv.DictReader(stream))
        assert len(votes)==len(groups)
        for row in votes:
            group=row['group'];classes=np.fromfile(root/'fusion'/(group+'_classification_u8.bin'),dtype='u1')
            assert len(classes)==int(row['total'])
            for value,column in [(0,'uncertain'),(1,'supported'),(2,'conflicting')]:
                assert np.count_nonzero(classes==value)==int(row[column])
            if args.windows_scan:
                expected=np.fromfile(args.windows_scan/'fusion'/(group+'_classification_u8.bin'),dtype='u1')
                assert np.array_equal(classes,expected),(group,'visibility differs')
        scans.append({'registered':report['registeredCount'],'pose_chain_passed':True,
                      'fusion_partition_passed':True,'windows_classes_equal':bool(args.windows_scan)})
    result={'passed':True,'groups':records,'scans':scans,'tolerance_mm':args.tolerance_mm}
    args.output.write_text(json.dumps(result,indent=2),encoding='utf-8')


if __name__=='__main__':
    main()
