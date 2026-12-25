# 构建与运行（M0）

## 环境

- Windows 10/11 x64
- Visual Studio 2026（MSVC 14.5，含 C++ 桌面工作负载与 Windows SDK 10.0.26100）
- CMake 3.22+、Ninja、Python 3、SCons 4.10.1+
- JUCE 8.0.15 位于 `thirdparty/juce`（git 子模块，浅克隆）

首次克隆后拉取子模块：

```bat
git submodule update --init --depth 1 thirdparty/juce
```

## 构建

```bat
tools\build\build_stage.bat
```

脚本依次做两件事：

1. `tools\build\build_stage_core.bat`：用 CMake + Ninja 把 `modules/stage_core`
   构建成静态库 `build\stage_core\stage_core.lib`（JUCE 8，静态 CRT `/MT`）。
2. `scons platform=windows target=template_debug arch=x86_64 profile=tools/build/dev.py -j 4`：
   构建裁剪后的 Godot 模板，产物为
   `bin\godot.windows.template_debug.x86_64.exe`（及 `.console.exe`）。

并行度可用环境变量 `STAGE_JOBS` 覆盖（默认 4；16 GB 内存的机器不建议调高）。
只重编引擎、不改 `stage_core` 时可直接运行 scons 命令。

## 运行

```bat
bin\godot.windows.template_debug.x86_64.console.exe --path app
```

`app/project.godot` 是手写的最小工程文件，指定
`application/run/main_loop_type="StageTree"`；`StageTree` 在 `initialize()` 里
用 C++ 构造 `StageCanvas` 并挂到根窗口，不使用任何场景/资源文件。
`dev.py` 里设置了 `disable_path_overrides=no`，模板二进制才能用 `--path` 直接跑工程。

启动日志里的 `ERROR: Could not load global script cache.` 是模板构建没有
`.godot` 缓存导致的良性提示，不影响运行。

## M0 操作

| 按键 | 作用 |
|---|---|
| Space | 播放 / 暂停 |
| R | 回到开头（第 1 小节第 1 拍） |
| ← / → | 向前 / 向后跳 1 小节 |
| ↑ / ↓ | 速度 ±1 BPM（20–300） |
| M | 节拍器开 / 关 |

界面底部状态栏显示当前音频驱动、设备名、采样率、缓冲帧数、输出声道数、
CPU 占用、xrun 次数与回调计数。没有可用音频设备时自动退回静默时钟线程，
transport 与界面仍可工作，状态栏会显示 `SILENT FALLBACK CLOCK`。

## 当前裁剪（`tools/build/dev.py`）

- 目标：`template_debug`，`arch=x86_64`，不编编辑器。
- 关闭：3D、2D/3D 物理、2D/3D 导航、XR、deprecated、minizip、accesskit、
  xaudio2、RenderingDevice / Forward+ / Mobile、Vulkan、D3D12、Metal、Volk、
  ANGLE、SDL、brotli、graphite。
- 渲染：OpenGL3 Compatibility。
- 模块：`modules_enabled_by_default=no`，白名单为
  `stage`、`text_server_adv`、`freetype`、`msdfgen`、`svg`。
- 所有裁剪都只通过编译开关完成，没有删除引擎源码。

## 已知事项

- `stage_core` 与引擎必须使用相同的 CRT（当前都是 `/MT`）；若以后改
  `use_static_cpp=no`，需同步修改 `modules/stage_core/CMakeLists.txt` 里的
  `CMAKE_MSVC_RUNTIME_LIBRARY`。
- 目前 `stage_core` 只启用 WASAPI / DirectSound（`JUCE_ASIO=0`），
  ASIO 留到后续里程碑再打开。
- 模板二进制标题栏带 `(DEBUG)` 后缀，是 Godot 对 debug 构建的默认行为。
