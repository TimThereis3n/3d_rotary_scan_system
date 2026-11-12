"""Synthetic optical, geometric, provenance and immutable-prefix trial checks."""
import json
from pathlib import Path
import tempfile
import unittest

import h5py
import numpy as np
from PIL import Image
from scipy.io import savemat

from analyze_registration_quality import read_ply
from test_registration_quality import pose, write_ply
import trial_detail_retention as trial


class DetailRetentionTest(unittest.TestCase):
    def test_optical_arithmetic_and_reject_weak_saturated_bad_closure(self):
        samples = np.array([[160,102,250,160],[100,100,100,140],[40,98,40,40],
                            [100,100,100,100],[180,180,200,180],[0,0,0,0]],dtype=np.uint8)
        metrics = trial.optical_metrics(samples)
        np.testing.assert_array_equal(trial.optical_mask(metrics,trial.Policy()),[True,False,False,False])
        self.assertAlmostEqual(metrics['amplitude'][0],60)
        self.assertAlmostEqual(metrics['normalized_modulation'][0],2/3)
        self.assertAlmostEqual(metrics['closure'][3],40/(2*np.hypot(40,120)))

    def test_single_position_requires_unknown_and_zero_conflicts(self):
        unknown = np.array([1,1,1,1,0],dtype=bool)
        support = np.array([[1,0],[0,0],[1,1],[1,0],[1,0]],dtype=bool)
        conflict = np.zeros_like(support);conflict[3,1] = True
        np.testing.assert_array_equal(trial.single_position_mask(unknown,support,conflict),[1,0,0,0,0])

    def test_local_geometry_rejects_sparse_line_and_thick_cloud(self):
        plane = np.array([[x*.1,y*.1,10.] for x in range(5) for y in range(5)])
        before = plane.copy()
        ok,rms = trial.local_geometry(plane,np.arange(len(plane)),trial.Policy(),workers=1)
        self.assertTrue(ok.all());self.assertTrue((rms < 1e-8).all())
        np.testing.assert_array_equal(before,plane)
        sparse = plane*100
        self.assertFalse(trial.local_geometry(sparse,np.arange(len(sparse)),trial.Policy(),1)[0].any())
        line = np.array([[x*.01,0,10.] for x in range(20)])
        self.assertFalse(trial.local_geometry(line,np.arange(len(line)),trial.Policy(),1)[0].any())
        rng = np.random.default_rng(5)
        thick = rng.uniform(-.1,.1,size=(80,3))+[0,0,10]
        policy = trial.Policy(plane_rms_mm=.001)
        self.assertFalse(trial.local_geometry(thick,np.arange(80),policy,1)[0].any())

    def test_voxel_centroids_exclude_occupied_cells_and_keep_negative_origin(self):
        source = np.array([[-.1,0,1],[-.05,0,1],[.01,0,1],[.3,0,1]])
        supported = np.array([[.05,0,1]])
        added,cells,count = trial.additions(source,supported,.2)
        np.testing.assert_allclose(added,[[-.075,0,1],[.3,0,1]])
        np.testing.assert_array_equal(cells,[[-1,0,5],[1,0,5]])
        np.testing.assert_array_equal(count,[2,1])
        self.assertEqual(len(trial.additions(np.empty((0,3)),supported,.2)[0]),0)

    def test_end_to_end_preserves_support_and_rejects_mismatched_raw_data(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            clouds,maps,capture,fusion = [root/name for name in ('clouds','maps','raw','fusion')]
            for folder in (clouds,maps,capture,fusion):folder.mkdir()
            size = 20
            depth = np.full((size,size),np.nan,dtype=np.float32)
            depth[5:13,5:13] = 10.
            ids = np.flatnonzero(np.isfinite(depth).ravel(order='F'))
            v,u = np.unravel_index(ids,depth.shape,order='F')
            p = np.column_stack((u*.1,v*.1,np.full(len(u),10.)))
            good = u < 8
            groups = []
            for key in (1,2):
                name = f'group_{key:03d}'
                (maps/name).mkdir();(capture/name).mkdir()
                write_ply(clouds/(name+'_postprocessed_local.ply'),p)
                groups.append({'id':key,'name':name,'status':'Registered','referenceId':key-1,'localPoints':len(p),
                    'globalPose':pose(np.eye(3),np.zeros(3)),'relativePose':pose(np.eye(3),np.zeros(3))})
                with h5py.File(maps/name/'continuous_mapping.mat','w') as f:
                    f['continuousDepthMM'] = depth.T
                    f['continuousEvidenceMask'] = np.isfinite(depth).T.astype(np.uint8)
                with h5py.File(fusion/(name+'_visibility.mat'),'w') as f:
                    f['good'] = good[None,:];f['bad'] = np.zeros((1,len(p)),dtype=np.uint8)
                    f['unknown'] = (~good)[None,:]
                    f['support'] = np.array([np.ones(len(p)),good],dtype=np.uint8)
                    f['conflict'] = np.zeros((2,len(p)),dtype=np.uint8)
                savemat(maps/name/'reconstruction_stats.mat',{'inputDir':str(capture/name),'frameCount':16})
                for frame,value in zip(('PS1','PS2','PS3','PS4','White','Black'),(160,100,40,100,180,0)):
                    Image.fromarray(np.full((size,size),value,dtype=np.uint8)).save(capture/name/(frame+'.bmp'))
            report = root/'scan.json'
            report.write_text(json.dumps({'finalized':True,'coordinateUnits':'mm','registeredCount':2,'groups':groups}),encoding='utf-8')
            merged,supported = root/'ordinary.ply',root/'supported.ply'
            write_ply(merged,p);write_ply(supported,p[good])
            camera = root/'camera.yml'
            camera.write_text('intrinsic_matrix: {data: [100,0,1,0,100,1,0,0,1]}\nradial_distortion: {data: [0,0,0]}\ntangential_distortion: {data: [0,0]}\nimage_width: 20\nimage_height: 20\n',encoding='utf-8')
            regions = root/'regions.json'
            regions.write_text(json.dumps({'object':{'bounds':[[-1,-1,9],[3,3,11]]},
                'regions':[{'name':'detail','label':'细节','bounds':[[.8,0,9],[2,2,11]]}]}),encoding='utf-8')
            # Outputs must be outside the saved cloud/depth/raw/fusion folders;
            # saved ordinary/support inputs also reside in their own directory.
            with tempfile.TemporaryDirectory(dir=root.parent) as outroot:
                output = Path(outroot)/'trial'
                args = (report,clouds,maps,capture,fusion,merged,supported,camera,regions)
                result = trial.run(*args,output,workers=1)
                self.assertGreater(result['added_points'],0)
                self.assertEqual(result['strict_added_points'],0)
                model = read_ply(output/'trial_supported_plus_details.ply')
                saved = read_ply(supported)
                np.testing.assert_array_equal(model[:len(saved)],saved)
                self.assertGreater(result['coverage'][1]['trial_coverage_percent'],result['coverage'][1]['supported_coverage_percent'])
                self.assertTrue(result['source_hashes_unchanged'])
                self.assertTrue((output/'group_001_candidates.npz').exists())
                self.assertTrue((output/'detail.png').exists())
                with self.assertRaisesRegex(ValueError,'new output'):
                    trial.run(*args,output,workers=1,render=False)
                savemat(maps/'group_001/reconstruction_stats.mat',{'inputDir':str(root/'wrong'),'frameCount':16})
                with self.assertRaisesRegex(ValueError,'provenance mismatch'):
                    trial.run(*args,Path(outroot)/'wrong',workers=1,render=False)

    def test_invalid_policy(self):
        for policy in (trial.Policy(attachment_mm=-1),trial.Policy(neighbors=2),trial.Policy(closure=float('nan'))):
            with self.assertRaises(ValueError):policy.validate()

    def test_anchor_component_uses_saved_point_weight_and_26_connectivity(self):
        points = np.array([[.01,0,0],[.02,0,0],[.03,0,0],[.04,0,0],[10.,0,0],[10.5,.5,.5]])
        selected,info = trial.largest_component(points,.5)
        np.testing.assert_array_equal(selected,[1,1,1,1,0,0])
        self.assertEqual(info['components'],2)
        self.assertEqual(info['anchor_points'],4)
        self.assertEqual(info['excluded_anchor_points'],2)


if __name__ == '__main__':
    unittest.main()
