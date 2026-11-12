# Optional CUDA phase reconstruction

## T16 support (2026-11-12)

T16 now accelerates its 16-frame phase/Gray decoding and continuous depth mapping
on CUDA. The same build options below retain the legacy T40 decoder. Use
`--pattern-set t16-gc5 --reconstruction-backend auto|cpu|cuda`; GUI defaults use
`auto`. An unavailable device falls back only in `auto`; explicit CUDA requests
and runtime failures report errors. `[T16 backend]` identifies the actual path.
Prior correction, seam/surface recovery, point order, filtering and registration
retain the CPU algorithms and thresholds. Windows CPU builds need no CUDA SDK.

On Jetson, five old views (2,861,735 raw points) produced identical CPU/CUDA
phase/depth/evidence/PLY files and poses. Three-view replay with GUI defaults had
CPU/CUDA medians of 16.27734/12.91176 seconds (20.67651% shorter, three runs each).
This includes initialization and transfer, rather than kernel timing alone.
The deployed path, exact checks, rollback and scope are in the
[T16 CUDA report](reports/T16_CUDA_20261112.md). The following 18-frame decoder
details describe the retained T40 implementation.

The CUDA build accelerates the existing 18-frame Mono8 phase-shift/Gray-code
decoder and its saturation, confidence, boundary-recovery and optical-quality
checks. Depth evaluation, depth filtering, point-cloud filtering, ICP and fusion
continue to use their existing CPU algorithms. Calibration and camera-ray caches
also reduce repeated CPU work. No capture timings or quality thresholds change.

## Build

The normal CMake configuration remains CPU-only; Windows does not require CUDA.
On Jetson Orin, build a separate native directory using the installed CUDA toolkit
and the project's existing OpenCV, Eigen, HDF5 and PCL development packages:

```sh
cmake -S applications/reconstruction_cpp -B build/reconstruction-cuda -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON \
  -DRECONSTRUCTION_REQUIRE_PCL=ON -DRECONSTRUCTION_ENABLE_CUDA=ON \
  -DRECONSTRUCTION_CUDA_TESTS=ON -DCMAKE_CUDA_ARCHITECTURES=87 \
  -DCMAKE_CUDA_COMPILER=/usr/local/cuda/bin/nvcc
cmake --build build/reconstruction-cuda --parallel 2
ctest --test-dir build/reconstruction-cuda --output-on-failure
```

The existing WSL cross-build remains CPU-only. Its source synchronization now
includes `.cu` files, but does not implicitly enable CUDA or change toolchains.
CUDA tests require a real visible GPU; they are enabled separately from the build.

## Select a backend and compare results

All existing reconstruction modes accept:

- `--reconstruction-backend auto`: default; CUDA when built and available,
  otherwise CPU. Allocation or kernel failures remain errors rather than silently
  rerunning part of an interrupted reconstruction.
- `--reconstruction-backend cpu`: force the reference decoder without querying
  the GPU.
- `--reconstruction-backend cuda`: require CUDA; fail clearly if unavailable.
- `--no-reconstruction-cache`: disable both calibration and camera-ray caches
  for comparison with the previous streaming implementation.

Use identical inputs, calibration, depth range and quality/filter settings in
separate result directories. `--save-validation-data` exports float32 phase/depth
and raw/voxel point clouds; `--save-group-pointclouds` exports filtered clouds.
Check masks, float arrays and filtered point clouds before accepting a speedup.
`--phase-backend-self-test --output DIR` exercises CPU/CUDA equivalence, including
quality gates, saturation, Gray-boundary recovery and partial CUDA blocks.

Mono8 image differences have only 511×511 possible pairs. A lookup table evaluates
the reference CPU math for these pairs and all 64 Gray indices once per process,
then stays on the GPU. This preserves CPU phase rounding instead of allowing
small CUDA/libm differences to change voxel membership. The GPU table uses about
66 MiB; the CPU keeps its source copy. Device image/output buffers are reused.

The per-calibration-reader caches retain about 246 MiB of calibration arrays and
94 MiB of lazily computed camera rays at 4096×3000. They are scoped to the reader;
ray entries are invalidated if camera intrinsics or distortion coefficients change.
CPU/GPU input and working buffers consume additional memory.

## Timings and validation scope

Successful groups append `reconstruction_timings.csv` to the selected output
directory and print `[Timing]` lines. The CSV separates image reads, other phase
work, elapsed CUDA launch/synchronization time, calibration/depth evaluation, depth filtering, projection,
validation exports and point filtering. `phase_other_seconds` includes packing,
lookup initialization, allocation, transfers and optional quality-map exports;
it is not pure GPU execution. `cuda_kernel_seconds` is nested within that stage.
The first group includes lazy cache/table initialization. Final map/PLY exports
outside `reconstructGroup`, queue waits, ICP and fusion are excluded from its
`total_seconds`; pipeline reports retain the end-to-end timings.

On 2026-10-27, Orin NX/CUDA 12.6 replayed David groups 001, 007 and 013 with the
existing calibration. Against the deployed previous backend, all three groups'
phase/depth masks and arrays, raw points and filtered PLYs were identical. Three
sequential timing repetitions, without validation/map/image/PLY exports, measured:

| Mode | Mean group reconstruction | Mean wall time for three groups |
| --- | ---: | ---: |
| CPU, streaming calibration, uncached rays | 3.398 s | 10.224 s |
| CPU, cached calibration/rays | 2.643 s | 7.970 s |
| CUDA phase, cached calibration/rays | 1.701 s | 5.195 s |

These measurements include first-group initialization, with a warm OS file cache,
on sequential offline replay. They are not a measurement of a new 24-group hardware
scan and do not predict total scan time under concurrent capture/ICP load. The
pipeline worker's automatic CUDA selection, CPU fallback with no visible device,
explicit-CUDA failure, and output hashes were also checked using one replay group.
Windows Release/three existing CTests and Jetson CUDA/four CTests passed.

Deploy only after local validation, preserve the previous executable for rollback,
and check dependencies at the deployed path. GUI tasks start a new backend process,
so an updated backend is used on the next task without restarting the GUI. A later
CPU-only cross-build/deployment can replace it; check the CSV `backend` column.
