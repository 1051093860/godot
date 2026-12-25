# 构建与运行（M0 / M1）

## 环境

- Windows 10/11 x64
- Visual Studio 2026（MSVC 14.5，含 C++ 桌面工作负载与 Windows SDK 10.0.26100）
- CMake 3.22+、Ninja、Python 3、SCons 4.10.1+
- JUCE 8.0.15 位于 `thirdparty/juce`（git 子模块，浅克隆）
- CLAP 1.2 头文件位于 `thirdparty/clap`（git 子模块，浅克隆；只用到头文件）

首次克隆后拉取子模块：

```bat
git submodule update --init --depth 1 thirdparty/juce thirdparty/clap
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

### M1 构建要点

- **HarfBuzz 重名隔离**：JUCE 的 `juce_graphics` 自带一份较老的 HarfBuzz 源码，
  引擎（`text_server_adv`）又链接了新的内置 HarfBuzz，直接链接会出现大量
  `LNK2005`。`modules/stage_core/cmake/prefix_harfbuzz.cmake` 在 CMake 配置阶段
  把 JUCE 自带的 HarfBuzz 复制到 `build/stage_core/hb_shadow` 并把 `hb_*` /
  `_hb_*` 标识符统一改名为 `stage_juce_hb_*`，同时生成宏映射头
  `juce_hb_prefix.h` 用 `/FI` 强制包含进 `juce_graphics.cpp`。HarfBuzz 源码
  内部还有几个非 `hb_` 前缀的全局符号与 `OT` 命名空间也会碰撞，由同一脚本处理。
  脚本只在内容变化时写文件，增量构建不会反复重编 JUCE。
- **系统库**：`modules/stage/SCsub` 额外链接 `comdlg32.lib`（JUCE 的 Win32 文件
  对话框）。`stage_audio_processors` / `audio_formats` / `gui_basics` /
  `gui_extra` 由 JUCE CMake 目标带入 `stage_core`。
- **插件宿主**：VST3 走 JUCE `VST3PluginFormat`；CLAP 宿主是
  `modules/stage_core/src/plugin_host.cpp` 里的原生实现（只依赖 CLAP 头文件）。
- 插件编辑器是原生 Win32 窗口（`StagePluginEditorWindow`），owner 为 Godot 主窗口，
  `Engine::poll_plugins()` 每帧在主线程泵插件的 `onMainThread` 回调。

## 运行

```bat
bin\godot.windows.template_debug.x86_64.console.exe --path app
```

`app/project.godot` 是手写的最小工程文件，指定
`application/run/main_loop_type="StageTree"` 与 `application/run/max_fps=60`；
`StageTree` 在 `initialize()` 里用 C++ 构造 `StageCanvas` 并挂到根窗口，
不使用任何场景/资源文件。`dev.py` 里设置了 `disable_path_overrides=no`，
模板二进制才能用 `--path` 直接跑工程。

启动日志里的 `ERROR: Could not load global script cache.` 是模板构建没有
`.godot` 缓存导致的良性提示，不影响运行。

## 操作（M1）

| 按键 / 操作 | 作用 |
|---|---|
| Space | 播放 / 暂停 |
| R | 回到开头（第 1 小节第 1 拍） |
| ← / → | 向前 / 向后跳 1 小节 |
| ↑ / ↓ | 速度 ±1 BPM（20–300） |
| M | 节拍器开 / 关 |
| A W S E D F T G Y H U J K O L P | 电脑键盘弹奏 C4–D#5，经虚拟 MIDI 输入送到已 ARM 的轨道 |
| 点击场景名左侧 | 启动整个场景（量化到 LAUNCH 设置） |
| 点击片段格 | 有片段则启动/停止；空格子会新建一个 4 拍 MIDI 片段并启动 |
| 右键点击片段格 | 删除该片段 |
| 点击轨道名 / 混音条 | 选中轨道，右侧设备面板随之切换 |
| 设备面板 BROWSE / 插入槽 `+ add effect...` | 打开插件浏览器，选择 VST3 / CLAP 插件加载到乐器位或插入效果位 |
| 设备面板 EDIT / BYP / X | 打开原生插件编辑器 / 旁路 / 移除 |
| 设备面板 WAVE 与 ADSR 滑块 | 内置合成器（未挂乐器插件时生效） |
| 底部混音条 | 推子、声像、M / S / ARM、电平表、主推子 |
| 顶栏 SAVE / LOAD | 保存 / 读取 `app/stage_project.json` |
| 插件浏览器 SCAN | 扫描 `Program Files\Common Files\VST3`、`CLAP` 等目录（`VST3_PATH` / `CLAP_PATH` 可追加） |

界面底部状态栏显示音频驱动、设备名、采样率、缓冲帧数、声道数、CPU 占用、
xrun、回调计数、MIDI 输入数量与事件数，以及最近一条状态/错误消息。
插件列表扫描完成、MIDI 输入刷新等结果都会写在这里。没有可用音频设备时自动退回
静默时钟线程，状态栏显示 `SILENT FALLBACK CLOCK`。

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
- 打开的插件编辑器窗口与 Godot 主窗口相互独立；插件编辑器关闭后可在设备面板
  再次点 EDIT 重新打开。
- 插件卸载采用“延迟到引擎销毁再释放”的僵尸列表策略，避免音频线程仍在使用时
  释放插件对象；重复加载/卸载会让僵尸列表增长，但单次会话内可忽略。
- 无 MIDI 硬件时，MIDI 输入列表里仍有内置的 `Virtual MIDI (Keyboard)` 项
  （由电脑键盘弹奏驱动，可在设备面板关闭）。
- 工程路径含中文等非 ASCII 字符时，`cl.exe /showIncludes` 的输出编码若不匹配会让
  Ninja 无法定位依赖文件并导致每次全量重编；`build_stage_core.bat` 在构建前执行
  `chcp 65001` 解决该问题。HarfBuzz 影子副本脚本只在内容变化时写文件，CMake
  重新配置本身约 4–5 秒，正常情况下 `build_stage_core.bat` 增量构建约 20 秒。
