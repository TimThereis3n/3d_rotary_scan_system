"""Independent analytic check of ROI calibration sensitivity and read-only output."""
from pathlib import Path
import hashlib
import importlib.util
import json
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
DEPENDENCIES = all(importlib.util.find_spec(name) for name in ("numpy", "PIL", "h5py", "matplotlib"))


@unittest.skipUnless(DEPENDENCIES, "requires NumPy, Pillow, h5py and Matplotlib")
class PhaseRoiTests(unittest.TestCase):
    def test_known_quadratic_and_input_preservation(self):
        import h5py
        import numpy as np
        from PIL import Image
        temporary_root = ROOT / "applications/reconstruction_gui/build/test-temp"
        temporary_root.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="phase-roi-", dir=temporary_root) as folder:
            root = Path(folder)
            images = root / "images"
            images.mkdir()
            values = {"PS1": 140, "PS2": 100, "PS3": 60, "PS4": 100, "black": 10, "white": 210}
            for bit in range(1, 7):
                values[f"GC{bit}"] = 190
                values[f"GC{bit}_inv"] = 30
            for name, value in values.items():
                Image.fromarray(np.full((2, 3), value, dtype=np.uint8)).save(images / (name + ".bmp"))
            validation = root / "reconstruction/validation_data/group_001"
            validation.mkdir(parents=True)
            phase = np.full((2, 3), 2, dtype="<f4")
            depth = np.full((2, 3), 402.25, dtype="<f4")
            phase[0, 1] = depth[0, 1] = np.nan
            phase.tofile(validation / "phase_f32.bin")
            depth.tofile(validation / "depth_f32.bin")
            calibration = root / "calibration.mat"
            with h5py.File(calibration, "w") as f:
                f["phase_center"] = np.zeros((3, 2), dtype="f4")
                f["phase_scale"] = np.full((3, 2), 2, dtype="f4")
                coeff = np.empty((3, 3, 2), dtype="f4")
                coeff[0], coeff[1], coeff[2] = 0.25, 2, 400
                f["coeffs_map"] = coeff
            inputs = [p for p in root.rglob("*") if p.is_file()]
            hashes = {p: hashlib.sha256(p.read_bytes()).digest() for p in inputs}
            command = [sys.executable, str(ROOT / "applications/reconstruction_cpp/inspect_phase_roi.py"),
                       "--images", str(images), "--reconstruction", str(root / "reconstruction"),
                       "--group", "group_001", "--calibration", str(calibration),
                       "--roi", "0", "0", "2", "2", "--output", str(root / "output")]
            result = subprocess.run(command, capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            report = json.loads((root / "output/summary.json").read_text())
            self.assertEqual(report["validDepthPixels"], 3)
            self.assertEqual(report["unwrappedIntegerPeriodAtValidDepth"]["max"], 0)
            self.assertEqual(report["depthSensitivityMMPerRad"]["median"], 1.25)
            self.assertAlmostEqual(report["hypotheticalPlusOnePeriodDepthDeltaMM"]["median"], 2.5*np.pi + 0.25*np.pi**2)
            self.assertAlmostEqual(report["hypotheticalMinusOnePeriodDepthDeltaMM"]["median"], -2.5*np.pi + 0.25*np.pi**2)
            self.assertEqual(report["calibrationVsSavedPostprocessedDepthAbsoluteMM"]["max"], 0)
            self.assertTrue((root / "output/phase_depth_evidence.png").is_file())
            self.assertEqual(hashes, {p: hashlib.sha256(p.read_bytes()).digest() for p in inputs})
            # Reusing an output must fail, preserving the first evidence set.
            repeated = subprocess.run(command, capture_output=True)
            self.assertNotEqual(repeated.returncode, 0)


if __name__ == "__main__":
    unittest.main()
