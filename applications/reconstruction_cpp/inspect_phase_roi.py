"""Read-only phase/depth evidence for an image-space ROI; never repairs a cloud.

Requires NumPy, Pillow, h5py and Matplotlib. The ROI is exploratory, not a truth mask.
Input paths are explicit; existing scan outputs are never overwritten.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path

import h5py
import numpy as np
from PIL import Image


def stats(values):
    values = np.asarray(values)
    values = values[np.isfinite(values)]
    if not values.size:
        return {"count": 0}
    return {"count": int(values.size), "min": float(values.min()),
            "p05": float(np.percentile(values, 5)), "median": float(np.median(values)),
            "p95": float(np.percentile(values, 95)), "max": float(values.max())}


def digest(path):
    result = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            result.update(block)
    return result.hexdigest()


def inspect(args):
    x0, y0, x1, y1 = args.roi
    with Image.open(args.images / "white.bmp") as source:
        width, height = source.size
    if not (0 <= x0 < x1 <= width and 0 <= y0 < y1 <= height):
        raise ValueError("ROI must be a nonempty rectangle inside the original camera image")
    args.output.mkdir(parents=True, exist_ok=False)
    os.environ["MPLCONFIGDIR"] = str(args.output / "plot-cache")
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    def image(name):
        with Image.open(args.images / name) as source:
            if source.size != (width, height):
                raise ValueError("Input image dimensions differ: " + name)
            return np.asarray(source.convert("L").crop(tuple(args.roi)), dtype=np.float32)

    validation = args.reconstruction / "validation_data" / args.group

    def matrix(name):
        path = validation / name
        if path.stat().st_size != height * width * 4:
            raise ValueError("Float32 dump dimensions differ: " + str(path))
        return np.array(np.memmap(path, dtype="<f4", mode="r", shape=(height, width))[y0:y1, x0:x1])

    phase, depth = matrix("phase_f32.bin"), matrix("depth_f32.bin")
    white, black = image("white.bmp"), image("black.bmp")
    contrast = white - black
    steps = [image(f"PS{i}.bmp") for i in range(1, 5)]
    amplitude = 0.5 * np.hypot(steps[0] - steps[2], steps[3] - steps[1])
    modulation = 2 * amplitude / np.maximum(contrast, 1)
    closure = np.abs(steps[0] + steps[2] - steps[1] - steps[3]) / np.maximum(4 * amplitude, 1)
    gray_margins, failed_gray = [], np.zeros(phase.shape, dtype=np.uint8)
    saturation = np.zeros(phase.shape, dtype=bool)
    for frame in steps + [white, black]:
        saturation |= frame >= 245
    for bit in range(1, 7):
        a, b = image(f"GC{bit}.bmp"), image(f"GC{bit}_inv.bmp")
        margin = 0.5 * np.abs(a - b)
        gray_margins.append(margin / np.maximum(contrast, 1))
        failed_gray += margin <= np.maximum(0.05 * contrast, 0)
        saturation |= (a >= 245) | (b >= 245)
    gray_margin = np.min(gray_margins, axis=0)
    valid = np.isfinite(depth)
    with h5py.File(args.calibration, "r") as calibration:
        roi = np.s_[x0:x1, y0:y1]
        center = np.asarray(calibration["phase_center"][roi]).T
        scale = np.asarray(calibration["phase_scale"][roi]).T
        coefficients = np.asarray(calibration["coeffs_map"][:, x0:x1, y0:y1]).transpose(0, 2, 1)
    scale = np.where(np.isfinite(scale) & (np.abs(scale) >= np.finfo(np.float32).eps), scale, 1)
    normalized = (phase.astype(float) - center) / scale

    def evaluate(phi):
        n = (phi - center) / scale
        return (coefficients[0] * n + coefficients[1]) * n + coefficients[2]

    predicted = evaluate(phase.astype(float))
    sensitivity = (2 * coefficients[0] * normalized + coefficients[1]) / scale
    plus = evaluate(phase.astype(float) + 2 * np.pi) - predicted
    minus = evaluate(phase.astype(float) - 2 * np.pi) - predicted
    wrapped = np.arctan2(steps[3] - steps[1], steps[0] - steps[2])
    wrapped = np.mod(wrapped, np.float32(2 * np.pi))
    periods = np.rint((phase - wrapped) / np.float32(2 * np.pi))
    # Saved depth is postprocessed. Only compare shared valid pixels; enabled
    # smoothing could make this difference nonzero without a calibration error.
    report = {"group": args.group, "roiXYXY0Based": args.roi, "imageSizeWH": [width, height],
              "roiIsExploratoryNotGroundTruth": True,
              "validDepthPixels": int(valid.sum()), "validPhasePixels": int(np.isfinite(phase).sum()),
              "whiteAtValidDepth": stats(white[valid]), "contrastAtValidDepth": stats(contrast[valid]),
              "amplitudeAtValidDepth": stats(amplitude[valid]), "normalizedModulationAtValidDepth": stats(modulation[valid]),
              "fourStepClosureAtValidDepth": stats(closure[valid]),
              "minimumGrayMarginOverContrastAtValidDepth": stats(gray_margin[valid]),
              "survivingSaturatedPixels": int(np.count_nonzero(valid & saturation)),
              "survivingFailedGrayBits": {str(i): int(np.count_nonzero(valid & (failed_gray == i))) for i in range(7)},
              "survivingBelowModulationGate": int(np.count_nonzero(valid & (modulation < 0.20))),
              "survivingAboveClosureGate": int(np.count_nonzero(valid & (closure > 0.20))),
              "depthMM": stats(depth[valid]), "absolutePhaseRad": stats(phase[valid]),
              "unwrappedIntegerPeriodAtValidDepth": stats(periods[valid]),
              "depthSensitivityMMPerRad": stats(sensitivity[valid]),
              "hypotheticalPlusOnePeriodDepthDeltaMM": stats(plus[valid]),
              "hypotheticalMinusOnePeriodDepthDeltaMM": stats(minus[valid]),
              "calibrationVsSavedPostprocessedDepthAbsoluteMM": stats(np.abs(predicted[valid] - depth[valid])),
              "inputs": {"images": str(args.images.resolve()), "calibrationSHA256": digest(args.calibration),
                         "phaseSHA256": digest(validation / "phase_f32.bin"),
                         "depthSHA256": digest(validation / "depth_f32.bin")},
              "interpretation": ["Quality gates passing does not prove correct direct illumination.",
                                 "Period-shift deltas are hypotheses; they do not identify a wrong Gray period.",
                                 "No screenshot-to-camera ground-truth correspondence or correction is inferred."]}
    (args.output / "summary.json").write_text(json.dumps(report, indent=2, allow_nan=False) + "\n", encoding="utf-8")
    fig, axes = plt.subplots(2, 4, figsize=(16, 8), constrained_layout=True)
    panels = [(white, "White image", "gray", 0, 255),
              (modulation, "Normalized modulation", "viridis", 0, 1),
              (closure, "Four-step closure", "magma", 0, 0.2),
              (gray_margin, "Min Gray margin / contrast", "viridis", 0, 0.2),
              (phase, "Absolute phase (rad)", "turbo", None, None),
              (depth, "Depth (mm)", "turbo", None, None),
              (periods, "Unwrapped integer period", "tab20", None, None),
              (np.where(valid, sensitivity, np.nan), "Local dZ/dphase (mm/rad)", "coolwarm", None, None)]
    for axis, (data, title, cmap, lo, hi) in zip(axes.flat, panels):
        plot = axis.imshow(data, cmap=cmap, vmin=lo, vmax=hi, extent=(x0, x1, y1, y0), interpolation="nearest")
        axis.set_title(title)
        axis.set_xlabel("Camera column (0-based)"); axis.set_ylabel("Camera row (0-based)")
        fig.colorbar(plot, ax=axis, shrink=0.75)
    fig.savefig(args.output / "phase_depth_evidence.png", dpi=150)
    plt.close(fig)
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--images", type=Path, required=True, help="Directory containing the 18 source BMPs")
    parser.add_argument("--reconstruction", type=Path, required=True, help="Reconstruction output with validation_data")
    parser.add_argument("--group", required=True)
    parser.add_argument("--calibration", type=Path, required=True)
    parser.add_argument("--roi", nargs=4, type=int, required=True)
    parser.add_argument("--output", type=Path, required=True, help="New diagnostic directory")
    inspect(parser.parse_args())
