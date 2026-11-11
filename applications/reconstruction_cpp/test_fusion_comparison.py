"""Regression checks for fusion comparison geometry, rendering and provenance."""
import json
from pathlib import Path
import tempfile
import unittest

import h5py
import numpy as np

import compare_fusion_outputs as comparison
from test_registration_quality import pose,write_ply


class FusionComparisonTest(unittest.TestCase):
    def test_region_coordinates_and_half_open_edges(self):
        p = np.array([[-1.,0,0],[0,0,0],[1,0,0]])
        np.testing.assert_array_equal(comparison.region_mask(p,[[-1,-1,-1],[1,1,1]]),[True,True,False])
        with self.assertRaises(ValueError):
            comparison.region_mask(p,[[0,0,0],[0,1,1]])

    def test_zbuffer_nearest_surface_is_order_independent(self):
        p = np.array([[0.,0,10],[0,0,12]])
        bounds = np.array([[-1,-1,9],[1,1,13]])
        intensity = np.array([.3,.9])
        a = comparison.rasterize(p,intensity,bounds,size=(100,100),radius_mm=0)
        b = comparison.rasterize(p[::-1],intensity[::-1],bounds,size=(100,100),radius_mm=0)
        np.testing.assert_array_equal(a,b)
        self.assertEqual(a[50,50,0],round(.3*255))
        self.assertTrue(np.isfinite(comparison.rasterize(np.empty((0,3)),np.array([]),bounds,size=(100,100))).all())

    def test_plane_normals_do_not_move_coordinates(self):
        p = np.array([[x,y,10.] for x in range(4) for y in range(4)],dtype=float)
        before = p.copy()
        n = comparison.normals(p,workers=1)
        self.assertTrue(np.all(np.abs(n[:,2]) > .999))
        np.testing.assert_array_equal(p,before)

    def test_coverage_preserves_distant_points_and_negative_voxels(self):
        p = np.array([[-.1,0,0],[.1,0,0],[2,0,0]])
        result = comparison.coverage(p,np.array([0.,0.,2.]),.5,.2)
        self.assertEqual(result['uncovered_points'],1)
        self.assertEqual(result['occupied_voxels'],3)
        self.assertAlmostEqual(result['within_fraction'],2/3)

    def test_end_to_end_sources_and_no_input_overwrite(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            clouds,fusion = root/'clouds',root/'fusion'
            clouds.mkdir(); fusion.mkdir()
            p = np.array([[x,y,10.] for x in range(4) for y in range(4)],dtype=float)
            groups = []
            for key in (1,2):
                name = f'group_{key:03d}'
                write_ply(clouds/f'{name}_postprocessed_local.ply',p)
                groups.append({'id':key,'name':name,'status':'Registered','referenceId':key-1,'localPoints':16,
                    'globalPose':pose(np.eye(3),np.zeros(3)),'relativePose':pose(np.eye(3),np.zeros(3))})
                with h5py.File(fusion/f'{name}_visibility.mat','w') as stream:
                    stream['good'] = np.array([1]*14+[0,0],dtype=np.uint8)[None,:]
                    stream['bad'] = np.array([0]*15+[1],dtype=np.uint8)[None,:]
                    stream['unknown'] = np.array([0]*14+[1,0],dtype=np.uint8)[None,:]
            report = root/'scan_run.json'
            report.write_text(json.dumps({'finalized':True,'coordinateUnits':'mm','registeredCount':2,'groups':groups}),encoding='utf-8')
            merged,supported = root/'merged.ply',root/'supported.ply'
            write_ply(merged,p); write_ply(supported,p[:14])
            regions = root/'regions.json'
            box = [[-1,-1,9],[4,4,11]]
            regions.write_text(json.dumps({'object':{'bounds':box},'regions':[{'name':'test','label':'测试区域','bounds':box}]}),encoding='utf-8')
            result = comparison.compare(report,clouds,fusion,merged,supported,regions,root/'output',workers=1,image_size=(100,120))
            self.assertEqual(result['source_observations'],32)
            self.assertEqual(result['regions'][0]['merged_to_supported']['uncovered_points'],2)
            self.assertTrue(result['source_hashes_unchanged'])
            for row in result['source_contributions']:
                self.assertEqual(row['observations'],16)
                self.assertEqual(row['saved_supported'],14)
                self.assertEqual(row['saved_conflicting'],1)
                self.assertEqual(row['uncovered_observations'],2)
                self.assertEqual(row['uncovered_uncertain'],1)
                self.assertEqual(row['uncovered_conflicting'],1)
                self.assertEqual(row['uncovered_supported'],0)
            self.assertTrue((root/'output/index.html').exists())
            self.assertTrue((root/'output/test.png').exists())
            with self.assertRaisesRegex(ValueError,'new output'):
                comparison.compare(report,clouds,fusion,merged,supported,regions,root/'output')
            reserved = root/'reserved.json'
            reserved.write_text(json.dumps({'object':{'bounds':box},'regions':[{'name':'scene','bounds':box}]}),encoding='utf-8')
            with self.assertRaisesRegex(ValueError,'Reserved region name'):
                comparison.compare(report,clouds,fusion,merged,supported,reserved,root/'reserved-output')
            self.assertFalse((root/'reserved-output').exists())
            diagnostic = root/'diagnostic'
            diagnostic.mkdir()
            (diagnostic/'summary.json').write_text(json.dumps({'source_report':str(report)}),encoding='utf-8')
            hashes = {str(path.resolve()):comparison.sha256(path) for path in [report,*clouds.glob('*.ply')]}
            (diagnostic/'input_manifest.json').write_text(json.dumps(hashes),encoding='utf-8')
            np.savez(diagnostic/'direction_002_001.npz',code=np.zeros(16,dtype=np.uint8),nearest_mm=np.array([0.]*14+[2.,2.]))
            traced = comparison.compare(report,clouds,fusion,merged,supported,regions,root/'traced',diagnostic,workers=1,image_size=(100,120))
            self.assertEqual(traced['flagged_traces'][0]['points'],2)
            self.assertEqual(traced['flagged_traces'][0]['saved_conflicting'],1)
            self.assertEqual(traced['flagged_traces'][0]['within_supported_fraction'],0)
            hashes[str(report.resolve())] = 'wrong_hash'
            (diagnostic/'input_manifest.json').write_text(json.dumps(hashes),encoding='utf-8')
            with self.assertRaisesRegex(ValueError,'inputs changed'):
                comparison.compare(report,clouds,fusion,merged,supported,regions,root/'stale',diagnostic)


if __name__ == '__main__':
    unittest.main()
