"""Synthetic, independently checked regressions for the read-only diagnostic."""
import csv
import json
from pathlib import Path
import tempfile
import unittest

import numpy as np
from PIL import Image

import analyze_registration_quality as quality


def write_ply(path, points, color=True):
    dtype = [(axis,"<f4") for axis in ("x","y","z")]
    if color:
        dtype += [(channel,"u1") for channel in ("red","green","blue")]
    values = np.zeros(len(points),dtype=dtype)
    for axis,column in zip(("x","y","z"),np.asarray(points).T):
        values[axis] = column
    properties = "property float x\nproperty float y\nproperty float z\n"
    if color:
        values["red"] = 255
        properties += "property uchar red\nproperty uchar green\nproperty uchar blue\n"
    path.write_bytes((f"ply\nformat binary_little_endian 1.0\nelement vertex {len(points)}\n"
                      +properties+"end_header\n").encode("ascii")+values.tobytes())


def pose(r, t):
    column = np.eye(4)
    column[:3,:3],column[:3,3] = np.asarray(r).T,t
    return {"Rrow":np.asarray(r).tolist(),"trow":[np.asarray(t).tolist()],"columnHomogeneous":column.tolist()}


class RegistrationQualityTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.clouds = self.root/"clouds"
        self.clouds.mkdir()
        self.registration = self.root/"registration"
        self.registration.mkdir()
        self.report = self.registration/"scan_run.json"
        self.target = np.array([[0,0,10],[1,0,10],[0,1,10],[1,1,10]],dtype=float)
        self.rotation = np.array([[0,1,0],[-1,0,0],[0,0,1]],dtype=float)
        self.translation = np.array([3,4,5],dtype=float)
        self.source = (self.target-self.translation)@self.rotation.T
        self.scan = {"coordinateUnits":"mm","finalized":True,"complete":True,"registeredCount":2,
            "attempts":[],"groups":[
                {"id":1,"name":"group_001","status":"Registered","referenceId":0,"localPoints":4,
                 "localFile":"","globalPose":pose(np.eye(3),np.zeros(3)),"recovered":False},
                {"id":2,"name":"group_002","status":"Registered","referenceId":1,"localPoints":4,
                 "localFile":"","globalPose":pose(self.rotation,self.translation),
                 "relativePose":pose(self.rotation,self.translation),"recovered":True}]}
        self.write_scan()
        for group,points in ((1,self.target),(2,self.source)):
            write_ply(self.clouds/f"group_{group:03d}_postprocessed_local.ply",points)
        self.loop = self.registration/"loop_quality.csv"
        self.loop.write_text("sourceId,targetId,overlap,rmseMM\n2,1,1,0\n",encoding="utf-8")

    def tearDown(self):
        self.temp.cleanup()

    def write_scan(self):
        self.report.write_text(json.dumps(self.scan),encoding="utf-8")

    def test_rgb_ply_and_exact_row_pose(self):
        parsed = quality.load_scan(self.report,self.clouds)
        points = quality.read_ply(parsed[2][2])
        r,t = parsed[3][2]
        np.testing.assert_array_equal(points,self.source)
        np.testing.assert_allclose(points@r+t,self.target,atol=0)
        # Independent pairwise distances catch transposition/double-transform errors.
        nearest = quality.cKDTree(self.target).query(points@r+t,eps=0)[0]
        brute = np.linalg.norm((points@r+t)[:,None,:]-self.target[None,:,:],axis=2).min(axis=1)
        np.testing.assert_allclose(nearest,brute,atol=0)
        self.assertEqual(float(nearest.max()),0)

    def test_range_separation_and_symmetric_statistics(self):
        result = quality.pair_statistics(np.array([0.,1.,9.]),np.array([2.,2.]),2,1)
        self.assertAlmostEqual(result["forward"]["within_fraction"],2/3)
        self.assertEqual(result["forward"]["tight_fraction"],2/3)
        self.assertEqual(result["forward"]["max_mm"],1)
        self.assertAlmostEqual(result["symmetric_rmse_mm"],1.5)
        self.assertEqual(result["worst_p95_mm"],2)
        empty = quality.pair_statistics(np.array([10.]),np.array([10.]),2,1)
        self.assertIsNone(empty["symmetric_rmse_mm"])
        self.assertIsNone(empty["worst_p95_mm"])
        json.dumps(empty,allow_nan=False)

    def test_reject_wrong_pose_direction_and_reference_cycle(self):
        self.scan["groups"][1]["globalPose"] = pose(self.rotation.T,self.translation)
        self.write_scan()
        with self.assertRaisesRegex(ValueError,"accumulation"):
            quality.load_scan(self.report,self.clouds)
        self.scan["groups"][1]["globalPose"] = pose(self.rotation,self.translation)
        self.scan["groups"][0]["referenceId"] = 2
        self.write_scan()
        with self.assertRaisesRegex(ValueError,"cyclic"):
            quality.load_scan(self.report,self.clouds)

    def test_reject_truncated_nonfinite_and_missing_clouds(self):
        path = self.clouds/"group_002_postprocessed_local.ply"
        path.write_bytes(path.read_bytes()[:-1])
        with self.assertRaisesRegex(ValueError,"Truncated"):
            quality.read_ply(path)
        write_ply(path,[[np.nan,0,0]])
        with self.assertRaisesRegex(ValueError,"Nonfinite"):
            quality.read_ply(path)
        with self.assertRaisesRegex(ValueError,"cloud-dir"):
            quality.load_scan(self.report)

    def test_end_to_end_report_has_all_points_and_preserves_inputs(self):
        output = self.root/"diagnostic"
        before = {str(p):quality.sha256(p) for p in [self.report,self.loop,*self.clouds.glob("*.ply")]}
        result = quality.analyze(self.report,output,self.clouds,heatmap_count=1,display_points=2,workers=1)
        self.assertEqual(result["selected_pairs"],1)
        self.assertEqual(result["loop_pairs"],1)
        self.assertIn("未保存",result["attempt_log_note"])
        self.assertEqual(result["pairs"][0]["forward"]["points"],4)
        self.assertEqual(result["pairs"][0]["symmetric_rmse_mm"],0)
        self.assertEqual(result["groups"][1]["recovered"],True)
        self.assertEqual(result["groups"][1]["symmetric_rmse_mm"],0)
        self.assertIsNone(result["groups"][0]["symmetric_rmse_mm"])
        self.assertTrue(result["source_hashes_unchanged"])
        self.assertEqual(before,{str(p):quality.sha256(Path(p)) for p in before})
        with (output/"pairs.csv").open(encoding="utf-8-sig",newline="") as stream:
            rows = list(csv.DictReader(stream))
        self.assertEqual(len(rows),2)
        self.assertEqual(int(rows[0]["forward_points"]),4)
        for filename in ("overview.png",result["pairs"][0]["heatmap"]):
            with Image.open(output/filename) as image:
                self.assertGreater(image.width,1000)
        text = (output/"index.html").read_text(encoding="utf-8")
        self.assertIn("0.00000",text)
        self.assertIn("超出对应距离",text)
        with self.assertRaisesRegex(ValueError,"existing"):
            quality.analyze(self.report,output,self.clouds)

    def test_invalid_budgets_and_point_counts_do_not_succeed(self):
        with self.assertRaisesRegex(ValueError,"positive"):
            quality.analyze(self.report,self.root/"bad",self.clouds,distance_mm=float("nan"))
        self.scan["groups"][1]["localPoints"] = 5
        self.write_scan()
        with self.assertRaisesRegex(ValueError,"point count"):
            quality.analyze(self.report,self.root/"bad",self.clouds)


if __name__ == "__main__":
    unittest.main()
