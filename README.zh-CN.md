# FrameFlow-VK

给串流播放器使用的 C++17 Vulkan 插帧库。它在播放器现有的 GPU 设备上运行，支持 2×、3×、4×。输入为连续的 RGBA8 图像，输出依次为两帧之间的预测图像。

[英文接入文档](README.md) · [测试方法与数据](docs/benchmarks.md) · [公开接口](include/frameflow/engine.hpp) · [代码来源](NOTICE.md)

## 项目范围

项目从 [XStreaming Android #363](https://github.com/Geocld/XStreaming/pull/363) 的自研 Vulkan 路径独立出来。我们实现了资源读取、纹理管理、计算调度和同步。LSFG 模型和原有计算着色器仍由用户本地的正版 Lossless Scaling 提供。仓库不含 DLL、提取的着色器、游戏素材或播放器。

仅支持 Steam 的 `lsfg-vk` 分支构建 24979361 对应的 `lsfg-vk.dll`，会校验文件大小和 SHA-256，只在内存中读取资源。旧版 `Lossless.dll` 的接口不同。请勿在反馈中上传任何 DLL 或提取物。

## 怎么使用

- 开发者可通过 CMake 链接 `FrameFlow::VK`，要求 Vulkan 1.2，计算工作组至少支持 32×32，描述符等限制见[接入说明](README.md#integrate)。
- 在配置时设置 `directOutput`，可以直接写入支持存储操作的输出纹理。`reuseCommands` 允许复用每个插帧时刻的计算指令。两个开关可以单独对照。输入帧仍要写入历史纹理。
- 尚未将本仓库的新增优化回接到 XStreaming。要测播放器的实际显示帧率、输入延迟、发热和耗电，需要另做端到端测试。
- 实验性的静止边缘保护默认关闭。它尝试修正静止前景被移动背景拉扯的问题。合成测试中帽檐内侧有所改善，外侧仍有误差。在人物移动、转头或者背景重复的场景下还需要更多测试。

## 复测

桌面平台准备 CMake、C++17 编译器和 Vulkan SDK。Android 交叉编译与平板命令见[这里](README.md#android-arm64)。普通构建及单元测试无需 DLL。首次配置会下载固定版本的 PicoSHA2 头文件，离线环境可指定 `PICOSHA2_INCLUDE_DIR`。

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
python3 tools/compare.py docs/runs/android-marker.txt docs/runs/windows-marker.txt
```

用自己的 DLL 运行 1080p 2× 均衡档。Windows 多配置构建的程序通常在 `build/Release` 目录。

```sh
./build/frameflow-bench /path/to/lsfg-vk.dll 1920 1080 2 120 1 0 balanced 1
```

命令参数依次是 DLL 路径、宽、高、倍率、测试次数、直接输出、FP16、档位、指令复用、边缘保护和场景。最后两项默认关闭保护并使用移动标记场景。观察设备名、`cpu_device`、中间帧位置、顺序和误差。请在反馈时说明显卡型号、驱动、参数、截图或报错。

代码沿用 [AGPLv3](LICENSE)，第三方资源不在该许可范围内。
