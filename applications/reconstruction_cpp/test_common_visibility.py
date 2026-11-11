"""Visibility regressions include deliberately large, retained misalignments."""
import json
from pathlib import Path
import tempfile
import unittest

import h5py
import numpy as np

import validate_common_visibility as visibility
from test_registration_quality import pose, write_ply


class CommonVisibilityTest(unittest.TestCase):
    def setUp(self):
        self.camera = visibility.Camera(np.array([[100.,0,16.],[0,100.,16.],[0,0,1.]]),np.zeros(3),np.zeros(2),32,32)
        self.depth = np.full((32,32),400.,dtype=np.float32)
        self.v,self.u = np.unravel_index(np.arange(32*32),self.depth.shape,order="F")
        self.u,self.v = self.u.astype(float),self.v.astype(float)
        self.evidence = np.ones(self.depth.shape,dtype=bool)

    def points(self, depth):
        return self.camera.unproject(self.u,self.v,np.full(len(self.u),depth))

    def measure(self, depth, ordering_margin=1):
        own_depth = np.full_like(self.depth,depth)
        source = self.points(depth)
        normal,valid = visibility.surface_normals(own_depth,self.u,self.v,self.camera,2,3)
        measured = visibility.classify(source,normal,valid,self.depth,self.evidence,np.eye(3),np.zeros(3),self.camera,radius=2)
        nearest = visibility.cKDTree(self.points(400)).query(measured["moved"])[0]
        record = visibility.summarize(measured,nearest,np.ones(len(source),dtype=bool),ordering_margin)
        return measured,record

    def test_distorted_pixel_roundtrip_and_one_based_origin(self):
        self.camera.radial = np.array([-.27,2.23,0])
        self.camera.tangent = np.array([.001,-.002])
        self.camera.matrix[0,1] = .4
        points = self.camera.unproject(self.u,self.v,np.full(len(self.u),400.))
        np.testing.assert_allclose(self.camera.project(points),np.column_stack((self.u,self.v)),atol=1e-8)
        self.assertTrue(np.array_equal(visibility.Camera(np.eye(3),np.zeros(3),np.zeros(2),32,32).project(np.array([[0.,0,1.]])),[[-1.,-1.]]))

    def test_relative_pose_direction(self):
        rs = np.array([[0.,1,0],[-1,0,0],[0,0,1]])
        rt = np.array([[1.,0,0],[0,0,1],[0,-1,0]])
        ts,tt = np.array([1.,2,3]),np.array([4.,5,6])
        r,t = visibility.relative_pose((rs,ts),(rt,tt))
        p = np.array([[2.,4,10],[1,5,20]])
        np.testing.assert_allclose((p@r+t)@rt+tt,p@rs+ts,atol=1e-12)

    def test_aligned_plane_is_candidate_with_zero_error(self):
        measured,record = self.measure(400)
        self.assertGreater(record["nearest"]["count"],500)
        self.assertLess(record["nearest"]["rmse_mm"],1e-10)
        self.assertLess(record["projective_depth"]["rmse_mm"],1e-10)
        self.assertEqual(sum(record["category_counts"].values()),len(measured["code"]))

    def test_behind_surface_is_marked_but_large_error_is_retained(self):
        _,record = self.measure(402)
        self.assertGreater(record["nearest"]["rmse_mm"],1.99)
        self.assertEqual(record["possible_occlusion_or_behind"],record["nearest"]["count"])
        self.assertAlmostEqual(record["projective_depth"]["rmse_mm"],2)
        _,other = self.measure(402,ordering_margin=3)
        self.assertEqual(other["possible_occlusion_or_behind"],0)
        self.assertEqual(record["nearest"],other["nearest"])

    def test_in_front_and_over_five_mm_errors_remain(self):
        _,front = self.measure(398)
        self.assertEqual(front["in_front_or_conflict"],front["nearest"]["count"])
        _,large = self.measure(410)
        self.assertGreaterEqual(large["nearest"]["rmse_mm"],10)
        self.assertEqual(large["candidate_distance_over_5mm"],large["nearest"]["count"])

    def test_missing_depth_and_reverse_facing_are_excluded_geometrically(self):
        own = self.points(400)
        normal,valid = visibility.surface_normals(self.depth,self.u,self.v,self.camera,2,3)
        missing = np.full_like(self.depth,np.nan)
        measured = visibility.classify(own,normal,valid,missing,self.evidence,np.eye(3),np.zeros(3),self.camera,radius=2)
        self.assertFalse(np.any(measured["code"] == 0))
        reversed_normals = -normal
        measured = visibility.classify(own,reversed_normals,valid,self.depth,self.evidence,np.eye(3),np.zeros(3),self.camera,radius=2)
        self.assertFalse(np.any(measured["code"] == 0))

    def test_source_self_occlusion_uses_only_source_geometry(self):
        points = np.array([[0.,0,400],[0,0,410],[8,0,410]])
        visible = visibility.self_visible(points,self.camera.project(points),self.camera,1,1)
        np.testing.assert_array_equal(visible,[True,False,True])

    def test_empty_candidate_statistics_are_json_safe(self):
        value = visibility.stats(np.array([]))
        self.assertIsNone(value["rmse_mm"])
        json.dumps(value,allow_nan=False)

    def test_end_to_end_depth_alignment_report_and_source_protection(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            clouds,maps = root/"clouds",root/"maps"
            clouds.mkdir(); maps.mkdir()
            groups = []
            for key,depth in ((1,400),(2,402)):
                name = f"group_{key:03d}"
                write_ply(clouds/f"{name}_postprocessed_local.ply",self.points(depth))
                (maps/name).mkdir()
                with h5py.File(maps/name/"continuous_mapping.mat","w") as stream:
                    stream["continuousDepthMM"] = np.full_like(self.depth,depth).T
                    stream["continuousEvidenceMask"] = self.evidence.astype(np.uint8).T
                groups.append({"id":key,"name":name,"status":"Registered","referenceId":key-1,"localPoints":1024,
                    "globalPose":pose(np.eye(3),np.zeros(3)),"relativePose":pose(np.eye(3),np.zeros(3))})
            report = root/"scan_run.json"
            report.write_text(json.dumps({"finalized":True,"coordinateUnits":"mm","registeredCount":2,"groups":groups}),encoding="utf-8")
            camera = root/"camera.yml"
            camera.write_text("image_width: 32\nimage_height: 32\nintrinsic_matrix: {data: [100,0,16,0,100,16,0,0,1]}\n"
                              "radial_distortion: {data: [0,0,0]}\ntangential_distortion: {data: [0,0]}\n",encoding="utf-8")
            baseline = root/"baseline.json"
            baseline.write_text(json.dumps({"source_report":str(report),"pairs":[{"source_id":2,"target_id":1,"symmetric_rmse_mm":2}]}),encoding="utf-8")
            result = visibility.analyze(report,clouds,maps,camera,baseline,root/"output",[(2,1)],workers=1,radius=2)
            self.assertTrue(result["source_hashes_unchanged"])
            self.assertGreater(result["pairs"][0]["candidate_symmetric_rmse_mm"],1.99)
            self.assertTrue((root/"output/index.html").exists())
            self.assertTrue((root/"output/direction_002_001.npz").exists())
            with self.assertRaisesRegex(ValueError,"new output"):
                visibility.analyze(report,clouds,maps,camera,baseline,root/"output",[(2,1)])


if __name__ == "__main__":
    unittest.main()
