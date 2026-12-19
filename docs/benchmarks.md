# Reproducing the GPU measurements

These tests measure **this library** with synthetic textures already on the GPU. The comparison toggles host-side code paths while keeping the model, precision and input sequence fixed. It does not compare against the commercial Lossless Scaling app or lsfg-vk 2.0. There is no decoder, renderer, network, game, display or power measurement in this test.

## Direct output and reusable commands

Baseline A uses a temporary output followed by an image copy and re-records all dispatches. B writes directly to a storage image and reuses per-pass secondary command buffers. The benchmark alternates **A, B, B, A** per size and factor. The two changes are measured together. All marker runs use Balanced (lightweight kernels, 85% flow), FP32. The optional guard was disabled.

| GPU and environment | Driver reported by Vulkan | Pairs per run | Results |
| --- | ---: | ---: | --- |
| Adreno 840, HONOR YLP-W00, Android 17, arm64 | 2150932533 | 120 | [36 runs](runs/android-marker.txt) |
| RTX 3080 Ti, Windows x64, MSVC | 2605432832 | 240 | [36 runs](runs/windows-marker.txt) |

The Android build used NDK 27.0.12077973. Windows used Vulkan headers 1.4.321 and the installed system loader. Separately, Debian under WSL used Mesa **llvmpipe** with validation enabled to check the command path. No native Linux GPU results are claimed.

| Resolution | Factor | Android A → B (ms) | Windows A → B (ms) |
| --- | ---: | ---: | ---: |
| 1280×720 | 2× | 2.194 → 2.071 | 0.746 → 0.599 |
| 1280×720 | 3× | 3.054 → 2.902 | 1.102 → 0.996 |
| 1280×720 | 4× | 3.982 → 3.765 | 1.446 → 1.325 |
| 1920×1080 | 2× | 3.272 → 3.192 | 0.888 → 0.798 |
| 1920×1080 | 3× | 4.740 → 4.568 | 1.374 → 1.287 |
| 1920×1080 | 4× | 6.303 → 6.069 | 2.013 → 1.900 |
| 2560×1440 | 2× | 4.780 → 4.589 | 1.169 → 1.082 |
| 2560×1440 | 3× | 7.169 → 6.854 | 1.963 → 1.836 |
| 2560×1440 | 4× | 9.553 → 9.178 | 2.668 → 2.442 |

Each value averages the two reported means from that variant. The benchmark seeds history and warms up for six pairs, then measures wall time from immediately before submit through the last wait. `submit_ms` includes CPU recording and driver submission. `first_ms` includes submitting all passes and waiting for the first fence. `total_ms` includes all fences. Upload, final readback, pipeline creation and image allocation are excluded. No GPU timestamp queries are used.

Short tests are sensitive to clocks, OS load and driver behavior. For example the average of the two 1080p 2× Windows P95 values increased from 1.837 to 1.862 ms even as the mean decreased. Sampled Android thermal status was 0 before each marker run. Averages of percentiles in the script are **not pooled percentiles**.

### Verify or rerun

```sh
python3 tools/compare.py docs/runs/android-marker.txt docs/runs/windows-marker.txt
# Local shell example for a single group. DLL is the path to your own copy.
for b in 0 1 1 0 ; do
  ./build/frameflow-bench "$DLL" 1920 1080 4 240 "$b" 0 balanced "$b"
done > build/marker.txt
python3 tools/compare.py build/marker.txt
```

The moving marker is a textured red square on a gray patterned background. A six-step sweep always ends at the same pair. The script checks that the measured red centroids are ordered between the two source positions and compares final readback checksums across variants. Every final output matched for all 18 device / resolution / multiplier combinations. Checksums cover the last pair of each run, not every timed output. Do not expect identical hashes across GPUs.

`ordered=1` alone cannot rule out a crossfade. `mask_l1_pct` reports absolute red-mask error normalized by the ideal marker mass, with fractional coverage at the edges. `spill_pct` is the fraction of measured red mass outside the ideal footprint. The [Android precision sweep](runs/android-models.txt) is a separate 1080p exploratory test with 90 pairs per configuration. Quality 2× dropped from 14.209 to 6.452 ms with FP16, while Balanced 2× went from 3.169 to 3.241 ms. Those results depend on the GPU and kernel family.

## Stationary edge experiment

This is an opt-in GLSL pass in [static_guard.comp](../src/static_guard.comp). It checks the two source frames for a stable surface on three sides of a pixel, a high-contrast moving neighbor, and support farther inside the edge. A confidence weight pulls a deviating prediction toward the local endpoint average. This adds compute work. It cannot recover detail hidden from both inputs.

Build with `-DFRAMEFLOW_STATIC_GUARD=ON`. On Android use the NDK's host-specific `shader-tools/<host>/glslc` if it is not on PATH. In this experiment direct output and reusable commands stay on. Only the last switch before the scene name changes.

```sh
for g in 0 1 1 0 ; do
  ./build/frameflow-bench "$DLL" 1920 1080 2 120 1 0 balanced 1 "$g" occlusion
done
```

A stationary dark silhouette with a thin brim occludes a translating procedural fence. The reference renders the true intermediate position analytically. The fence travels 12, 24 and 36 pixels per input interval at 720p, 1080p and 1440p respectively. No game assets are used. Errors are mean absolute differences per RGB channel on a 0–255 scale for the final midpoint. Lower is better.

| Adreno 840, 2× | Inside 3 px | Outside 3 px | Revealed background | Whole frame | Mean time (ms) |
| --- | ---: | ---: | ---: | ---: | ---: |
| 720p | 6.199 → 2.661 | 9.780 → 9.780 | 21.636 → 21.636 | 1.967 → 1.956 | 2.133 → 2.168 |
| 1080p | 2.637 → 1.365 | 13.825 → 13.825 | 28.427 → 28.406 | 7.669 → 7.662 | 3.200 → 3.486 |
| 1440p | 3.555 → 1.922 | 21.299 → 21.299 | 15.170 → 15.170 | 6.161 → 6.168 | 4.671 → 5.178 |

[Raw occlusion results](runs/android-occlusion.txt). The test scene was used to tune the guard. The silhouette is deliberately stationary and flat. Foreground error improved, the outer edge did not, and the full-frame result at 1440p regressed slightly. Keep the pass disabled for general playback until tests include moving foreground, compressed textures, scene cuts, transparent edges and blind comparisons on real footage. An occlusion test exit code of zero indicates a valid measurement, not a quality threshold.

## Next comparisons

1. Replay held-out high-frame-rate scenes with every second frame removed. Compare predicted frames against the withheld references, especially just outside moving silhouettes.
2. Instrument decoder-buffer lifetime, queue backpressure and actual present times in a separate player integration. Do not extrapolate visible FPS from this headless benchmark.
3. On the same GPU, compare the unmodified reference application on identical inputs and at equal output cadence, then measure sustained power and latency before claiming an end-to-end improvement.
