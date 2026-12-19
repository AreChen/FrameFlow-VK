# FrameFlow-VK

**Vulkan frame interpolation for streaming clients.** A C++17 library that runs on a host application's compute queue. Give it RGBA8 frames and a local copy of the supported Lossless Scaling resource DLL. It produces one, two or three intermediate images per pair for 2×, 3× or 4× playback.

[简体中文](README.zh-CN.md) · [Measurements and limitations](docs/benchmarks.md) · [API](include/frameflow/engine.hpp) · [Provenance](NOTICE.md)

The library grew out of [XStreaming's Android Vulkan path](https://github.com/Geocld/XStreaming/pull/363). It implements the Vulkan host, scheduling and synchronization. **The LSFG model and its compute kernels still come from Lossless Scaling.** No DLL or extracted shader is distributed. This is a developer library, with no game injection, screen capture, video decoder or presentation layer.

## What works

- One input history on the host GPU. Feature extraction runs once per input. Each prediction has its own fence so a host can consume the first result early.
- Optional direct writes to storage-capable output images and reusable compute commands. The portable copy path stays available.
- FP32 and FP16 variants, plus cadence helpers for dropped frames and mismatched display refresh.
- A headless test with real GPU output readback. One scene measures translation and image order. A second measures silhouette and background errors against an analytic reference.
- Optional experimental protection for stationary edges. It stays off by default. See [why](docs/benchmarks.md#stationary-edge-experiment).

On an Adreno 840, the two scheduling optimizations together took 1440p 4× from **9.553 to 9.178 ms** per input pair in a synthetic test. On an RTX 3080 Ti the same comparison was **2.668 to 2.442 ms**. The baseline is this library with those switches off. We have no controlled comparison with the commercial Windows application.

## Build and test without a DLL

Use CMake 3.20+, a C++17 compiler, Vulkan development headers and loader. CMake fetches one pinned, checksum-verified PicoSHA2 header. For offline builds, supply `-DPICOSHA2_INCLUDE_DIR=/path/to/PicoSHA2`.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
python3 tools/compare.py docs/runs/android-marker.txt docs/runs/windows-marker.txt
```

On Windows use a Vulkan SDK and MSVC. The executable normally lands in `build/Release`. On Linux install the Vulkan development package. To compile the experimental pass, add `-DFRAMEFLOW_STATIC_GUARD=ON` with `glslc` on PATH or specify `-DFRAMEFLOW_GLSLC=/path/to/glslc`.

### Android arm64

Tested with NDK 27, API 29 target. The GPU and driver must also satisfy the Vulkan requirements below.

```sh
cmake -S . -B build-android -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 -DANDROID_STL=c++_static
cmake --build build-android
adb push build-android/frameflow-bench /data/local/tmp/
adb shell chmod +x /data/local/tmp/frameflow-bench
adb shell /data/local/tmp/frameflow-bench /sdcard/Download/lsfg-vk.dll 1920 1080 2 120 1 0 balanced 1
```

## Run on your GPU

Use your licensed copy of `lsfg-vk.dll` from the Steam `lsfg-vk` branch, tested build **24979361**. Only the matching file is accepted. SHA-256 is `d22b2d3f77b31fb7926a08dec2a118c6e83ba6e772fe0f16476abf986c865804`. The library reads resources in memory and never executes the DLL. The classic `Lossless.dll` uses a different interface. Do not attach either file or any extracted resources to issues.

```sh
./build/frameflow-bench /path/to/lsfg-vk.dll 1920 1080 2 120 1 0 balanced 1
```

Arguments after the DLL are width, height, factor, iterations, direct output, FP16, mode, reusable commands, static guard and scene. Use `--help` for defaults. Check `device=` and `cpu_device=` before reporting results. `ordered=1` checks marker order only. Wall time to a fence excludes video decoding and display.

## Integrate

Link the CMake target `FrameFlow::VK`. Configure with `FRAMEFLOW_BENCH=OFF` to omit the CLI. The example assumes a 1920×1080 input and an existing device with storage-image support.

```cpp
#include <frameflow/engine.hpp>

void interpolate(frameflow::Device gpu, const std::vector<uint8_t>& dll,
                 VkImage previous, VkImage current, VkImage midpoint) {
    frameflow::Config cfg{{1920, 1080}};
    cfg.performance = true;
    cfg.inverseScale = 1.f / 0.85f;
    cfg.directOutput = true;
    cfg.reuseCommands = true;
    frameflow::Engine engine;
    engine.init(gpu, cfg, dll, {midpoint});
    engine.submit(previous, 1);
    engine.wait(0);
    engine.submit(current, 2);
    engine.wait(0);
}
```

Keep the engine alive across frames. Create a new engine on a resize, device change or hard history reset.

- **Device.** Vulkan 1.2, compute queue supporting 32×32 groups (1024 invocations), 111 sampled and 111 storage image descriptors per stage and set, 226 resources per stage. Enable `shaderStorageImageExtendedFormats` and, for FP16, `shaderFloat16` when creating the logical device. Follow [the device setup example](tools/bench.cpp) for dynamic indexing. Physical support alone cannot enable logical device features.
- **Images.** Use separate single-sample, single-layer `VK_FORMAT_R8G8B8A8_UNORM` images of the configured size in `GENERAL`. Inputs need `TRANSFER_SRC`. Outputs need `TRANSFER_DST` for the copy path or `STORAGE` for direct writes. The caller owns the device, queue and images. Keep outputs alive through engine destruction and inputs alive through completion. Flow dimensions must each be at least 128.
- **Synchronization.** Serialize host access to the engine and queue. Submit producer and consumer work on that queue, or supply your own semaphore and family transitions outside the library. External Android buffers need acquisition and release by the host. The engine still copies each input into its two-layer history. Direct output removes one full-resolution copy per prediction.
- **Timing.** Provide 1–3 outputs at initialization. Use factor 1 to seed or advance history without predictions, for example after a gap detected by [FrameTiming](include/frameflow/cadence.hpp). For factor N, consume slots 0 through N−2 in order and wait for the last slot before another submission. The first prediction after a cold start has no predecessor and must be discarded if you skipped seeding. A wait timeout throws. Destruction still drains pending work, so do this off the UI thread.

## License

GNU AGPL version 3. See [LICENSE](LICENSE) and [third-party notices](NOTICE.md).
