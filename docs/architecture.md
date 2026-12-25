# 舞台系统架构记录

> 状态：M1 已完成（片段/场景、速度与小节、混音器、VST3/CLAP 宿主与原生编辑器窗口、MIDI 输入、工程保存/恢复）。本文档随决策更新。

## 1. 定位

- 纯自用、爱好项目、开源（AGPLv3）。
- 平时当作曲工具（类 Ableton Live：Session 片段启动、Arrangement、混音、第三方插件），
  演出时作为舞台系统（低延迟、稳定、可控灯光/机械等舞台设施）。
- 目标平台：**Windows 优先**。后续平台待定。
- 舞台设施接入依赖另一自研 OS 的虚拟总线，当前**只记录、不开发**，见
  `docs/future/stage-bus.md`。

## 2. 已确定的技术选型

| 项 | 决定 |
|---|---|
| UI / 宿主 | **Godot 4.8-stable 源码定制**（2026-12-10 发布），直接修改引擎 |
| 引擎扩展方式 | 以原生 C++ 模块编进引擎，不用 GDExtension、不走 GDExtension ABI |
| 开发方式 | **纯代码，不使用 Godot 编辑器**：无 `.tscn` / `.tres`，界面树全部由 C++ 构造 |
| 构建目标 | 只编 `template_debug` / `template_release`（`tools=no`），不编 editor |
| 功能裁剪 | **只裁剪编译，不删除代码**：SCons 选项、模块开关、手写 `.gdbuild` build profile |
| 音频核心 | C++20 + JUCE 8（ASIO / WASAPI 独占），AGPLv3 |
| 第三方插件 | VST3 + CLAP（Windows 无 AU）；VST3 走 JUCE 8 `AudioPluginFormatManager`，CLAP 用自写原生宿主（JUCE 8 不支持 CLAP 宿主），只引入 CLAP 头文件 |
| 插件编辑器 GUI | 原生 Win32 窗口，owner 设为引擎窗口；同进程内后续可 `SetParent` 嵌入 |
| 音频路径 | 不使用 Godot AudioServer；Godot 只负责渲染、输入、场景与窗口 |
| 许可证 | Godot 保持 MIT（修改随 fork 开源）；自写模块与音频核心 AGPLv3 |

## 3. 进程与模块划分（MVP：单进程）

```
stage.exe（定制 Godot 4.8）
├─ modules/stage        Godot 原生模块（绑定层 + C++ 控件 + 插件窗口宿主）
│    ├─ AudioTimelineControl / ClipGridControl / MixerControl（C++ _draw）
│    └─ 绑定 stage_core 的节点与信号
├─ modules/stage_core   C++20 静态库，不依赖 Godot；JUCE 音频核心
│    ├─ 设备 I/O、transport / 速度映射
│    ├─ 片段/场景调度、Arrangement、混音
│    ├─ 插件宿主（VST3 / CLAP）
│    ├─ 工程模型（命令模式、撤销重做）、录音
│    └─ Show 事件队列 → 设备命令（带目标时间）
└─ modules/stage_io     无框架 C++ 库/进程，设备适配器（M2 起）
     └─ 驱动定位器 → 原生驱动 / 模拟设备；未来接 OS 虚拟总线
app/project.godot       极简手写工程设置（窗口、渲染器、主循环类型）
assets/                 原始字体、图标（运行时直接加载，不走导入管线）
tools/build/            裁剪配置（dev.py）、stage_core 与引擎的构建脚本
build/                  构建输出（已 gitignore）
```

要点：

- **不使用编辑器、不产出场景文件**：界面由 C++ 代码在启动时构造。
  入口是 `modules/stage` 里注册的自定义 `MainLoop`/`SceneTree` 子类，
  通过手写 `project.godot` 的 `application/run/main_loop_type` 指定；
  若 Godot 4.8 的启动路径不支持直接选用自定义主循环，就小改
  `main/main.cpp` 作为 fork 的补丁。整个界面是代码里 `new` 出来的 `Control` 树。
- 资源不走导入管线：字体用 `FontFile::load_dynamic_font` 或直接加载 TTF，
  图片用 `Image::load_from_file` + `ImageTexture`（需要 SVG 图标则保留 `svg` 模块）。
  中文显示必须保留 `text_server_adv` + `freetype`，并自带一份 CJK 字体（OFL 授权）。
- 默认全 C++（控件绘制 + 界面装配），`gdscript` 模块默认不编；
  哪天想用脚本做胶水，打开编译开关即可，不算架构变更。
- `stage_core` 不 include 任何 Godot 头文件，可单独测试，将来可拆成无头
  `stage-engine.exe`（进程隔离、崩溃恢复、演出模式）而不改核心。
- 不再需要 UI 与引擎之间的 IPC：同进程内，UI→引擎走命令队列，
  引擎→UI 的遥测（电平、播放头、片段状态）写无锁环形缓冲，
  Godot 主线程每帧或每两帧轮询一次。
- 音频线程（JUCE 回调）内零分配、零锁、零磁盘；不触碰任何 Godot 对象。
- 重绘密集的控件用 C++ `Control` 子类直接调用绘制 API；
  表单、菜单、面板拼装用 GDScript。
- 单进程的代价：插件或引擎崩溃会拖垮音频。可接受；后续通过插件宿主子进程
  和/或无头引擎进程解决，接口已经为此留好。

## 3.1 M1 实现（Session / 混音 / 插件宿主 / MIDI / 工程文件）

M1 的全部逻辑仍在 `modules/stage`（纯代码 UI）与 `modules/stage_core`（引擎）内，
没有新增依赖与进程。

- **固定容量**：8 轨、8 场景、每轨 4 个插入槽、最多 32 个已加载插件、16 个 MIDI 输入。
  全部是编译期常量（`engine.h`），音频线程不做任何动态分配。
- **线程模型**：
  - 主线程独占工程模型；推子/声像/静音/独奏/ARM/合成器参数/插件指针用原子量发布给音频线程。
  - 启动/停止/重置/同步命令经 SPSC 无锁环 `commands` 送给音频线程；`Sync` 命令带原子
    ack，主线程 `sync_audio_thread()` 用它等待音频线程处理完命令（加载/清空工程时使用）。
  - 片段数据 `ClipData` 用 `shared_ptr` 管理并永久保留在 `clip_keepalive` 中，
    删除片段不会在音频线程仍持有时释放内存。
  - 卸载插件时先解除轨道引用并关闭编辑器，再把实例移入 `zombie_plugins_`，
    直到引擎销毁才真正释放（音频线程可能仍在收尾当前块）。
  - 遥测（电平、播放片段/待启动片段、片段相位、主电平、MIDI 计数）均为无锁原子量，
    由 `Engine::telemetry()` 在主线程打包读取。
- **片段与场景**：
  - 片段分 MIDI（音符列表，默认 4 拍循环）与音频（WAV 等，由 JUCE 读入并重采样到设备采样率）。
  - 启动量化 `launch_quantize`：0 立即、1 拍、4 拍（小节）；UI 的 LAUNCH 按钮在
    OFF / BEAT / BAR 间循环。
  - 启动在下一个量化边界生效；停止态启动片段或场景会同时启动 transport；
    场景启动会对该场景下没有片段的轨道排队停止。
  - 音频按 ≤2048 帧分块渲染，块内按采样精确调度片段音符与实时 MIDI 事件。
  - 内置合成器：正弦/锯齿/方波/三角/噪声，16 复音，ADSR；未挂乐器插件的轨道由它发声。
  - 混音：每轨增益/声像（等功率）/静音/独奏/电平表（0.90 衰减）；主增益与主电平表；
    节拍器在主混音后叠加。Demo 工程包含一段 48 kHz / 2 s / 4 拍的“鼓”生成音频片段
    （工程文件只存 `"generated":"drums"` 标记，读取时重新生成）。
- **插件宿主（`src/plugin_host.cpp`）**：
  - 抽象基类 `PluginInstance`；`JucePluginInstance`（VST3）与 `ClapPluginInstance`（CLAP）。
  - VST3：JUCE `VST3PluginFormat` 扫描 `Program Files\Common Files\VST3`、
    `Program Files (x86)\Common Files\VST3`、`%LOCALAPPDATA%\Programs\Common\VST3`、
    `VST3_PATH`（分号分隔）；实例化走 `createPluginInstance` / `createEditorIfNeeded`。
  - CLAP：自写宿主，枚举 `Program Files\Common Files\CLAP`、`Program Files (x86)\Common Files\CLAP`、
    `%LOCALAPPDATA%\Programs\Common\CLAP`、`CLAP_PATH` 下的 `*.clap`，`LoadLibrary` 后取
    `clap_entry`；实现 thread-check / params / state / latency / note-ports / audio-ports /
    gui 等 host 扩展；参数值经无锁 pending 数组同步到音频线程，音频端口/音符事件直接
    适配 `PluginInstance::process`；目前参数上限 128、块上限 2048、事件上限 512。
  - 扫描在后台线程进行，结果写回后在主线程 `poll_plugins()` 的 `merge_scan_results()` 合并，
    并更新状态栏消息。
  - 插件编辑器是独立的原生 Win32 窗口（`StagePluginEditorWindow`，owner 为 Godot 主窗口
    HWND）：VST3 用 JUCE `AudioProcessorEditor::addToDesktop(0, owner_hwnd)`；CLAP 用
    `clap_plugin_gui`（Win32 API）创建并 `set_parent`；窗口尺寸变化经 `EditorWindowHost`
    回调给插件；关闭时销毁编辑器并清空引用，可再次打开。
  - 引擎 API：`scan_plugins()`、`load_plugin()`、`unload_plugin()`、`assign_instrument()`、
    `assign_insert()`、`open_plugin_editor()`、`set_plugin_bypass()`、`poll_plugins()` 等。
- **MIDI 输入**：
  - `refresh_midi_inputs()` 枚举 JUCE `MidiInput` 设备；槽位 0 恒为内置
    `Virtual MIDI (Keyboard)`，由界面里的电脑键盘（A W S E D F T G Y H U J K O L P → C4..D#5）
    通过 `Engine::send_virtual_midi()` 写入，与硬件回调共用同一 SPSC 环与消费路径。
  - 每个输入槽一个 SPSC 环；音频线程每个块最多排空 128 条消息，Note On/Off 路由到所有
    ARM 轨道（有乐器插件则作为插件 MIDI 事件，否则驱动内置合成器），并累计 MIDI 事件计数。
  - 硬件槽通过 `MidiInput::openDevice()` 打开/关闭；UI 设备面板列出所有输入并可逐个开关。
- **工程文件**：`app/stage_project.json`（`res://stage_project.json`），JSON，UTF-8：
  - 顶层：`format:"stage-project"`, `version:1`, `tempo`, `metronome`, `metronome_gain`,
    `master_gain`, `quantize`, `tracks[]`, `scenes[]`, `clips[]`, `plugins[]`。
  - 轨道：名称、类型、增益/声像/静音/独奏/ARM、内置合成器波形与 ADSR、
    `instrument_plugin`、`inserts[]`（插件 id）。
  - 片段：轨道/场景、类型（MIDI 带 `notes[]`；音频带 `audio_path` 或 `generated` 标记）、
    名称、长度、循环标志。
  - 插件：旧 id、格式、路径、uid、名称、`state`（`juce::Base64` 编码的插件状态）。
  - 读取时先清空当前工程与已加载插件，再按顺序加载插件、恢复状态、重建轨道/片段/场景，
    把旧的插件 id 映射为新 id；transport 回到开头并停止。路径字符串按 UTF-8 解码。
- **界面**：仍为单个代码绘制的 `StageCanvas`（无 `.tscn` / `.tres`）：
  顶栏（transport、速度、小节/拍/时间、LAUNCH 量化、SAVE/LOAD）、8×8 Session 网格
  （场景启动列、轨道头、片段格、播放进度条）、右侧设备面板（乐器槽、内置合成器参数、
  4 个插入槽、插件浏览器入口、MIDI 输入列表）、底部混音条与状态栏、全屏插件浏览器浮层。
  命中区域每帧重算，鼠标/键盘事件直接分派。

## 4. 裁剪策略（只关编译开关，不删源码）

- **不编编辑器**：只出 `template_debug`（开发）和 `template_release`（发布），
  从源头省掉 editor 相关代码与编辑器模块，也就不需要“编辑器构建”这套配置。
- 候选开关（以 Godot 4.8 实际选项为准）：
  `modules_enabled_by_default=no` + 白名单 `module_*_enabled=yes`；
  `disable_3d=yes`、`disable_navigation_2d/3d`、`disable_xr`、`vulkan=no`（走
  Compatibility/OpenGL3 渲染）、`deprecated=no`、`minizip=no`、`accesskit=no` 等。
- 白名单起步只有：`text_server_adv` + `freetype`（中文文本），按需加 `svg`；
  `gdscript` 默认关，需要脚本胶水时再加。其余模块（3D 导入、物理、导航、XR、网络、
  音视频解码等）全关。
- `build_profile=xxx.gdbuild` 关闭未用到的类与资源。没有编辑器可自动探测，
  **`.gdbuild` 由仓库手写维护**，每关一批类跑一次冒烟测试。
- 每次裁剪后必须编译通过并跑冒烟测试；不确定的开关不放进发布配置。
- 自写模块同样用 `config.py` 开关控制，不在源码里删功能。
- 收益：无编辑器意味着无 `.tscn`/`.tres`/`.import` 等编辑器产物，
  仓库里只有源码与原始资源，全部文本可 diff。

## 5. 里程碑

- **M0（已完成）**：Godot 4.8 fork 与裁剪配置可编译（只编模板目标）；自定义启动入口；
  `stage_core` 最小引擎（设备 I/O、transport、遥测）；纯 C++ 构造出主窗口、
  片段网格与播放头。构建与运行见 `docs/build.md`。
- **M1（已完成）**：片段/场景启动（量化）、速度与小节、混音器、内置合成器、
  VST3 + CLAP 宿主与原生插件编辑器窗口、MIDI 输入（含键盘虚拟 MIDI）、
  工程 JSON 保存/恢复。实现见 §3.1，构建与操作见 `docs/build.md`。
- **M2**：`stage_io` + 设备适配器接口 + 模拟设备后端 + 带目标时间的设备命令；
  第一个真实设备适配器；OSC 仅作为可选遥控/兼容入口。
- **M3**：Arrangement、录音、Setlist；自研 OS 总线成熟后只新增驱动定位器实现。

## 6. 决策变更日志

- 初版：C++ 引擎 + Godot UI 分进程，GDExtension + IPC。
- 修订 1：改为直接定制 Godot 4.8 源码，核心以原生模块同进程集成，去掉 GDExtension。
- 修订 2：总线是驱动虚拟化而非消息协议，OSC 降级为可选；总线开发暂缓，只记录。
- 修订 3：纯代码开发，不使用 Godot 编辑器；不编 editor 目标，界面与入口均由 C++ 构造，
  资源运行时直接加载，`.gdbuild` 手写维护。
- 修订 4（M0 落地）：入口为 `modules/stage` 注册的 `StageTree : SceneTree`，
  由 `application/run/main_loop_type` 选中；`main/main.cpp` 打了一个小补丁，
  允许“自定义主循环 + 无主场景”的工程直接启动。`stage_core` 用 CMake + Ninja
  单独构建为静态库（`/MT`，与 Godot 的 `use_static_cpp` 默认值一致），
  由 `modules/stage/SCsub` 链接进引擎。M0 白名单模块为
  `stage`、`text_server_adv`、`freetype`、`msdfgen`、`svg`。
- 修订 5（M1 落地）：CLAP 宿主不用 JUCE（JUCE 8 无 CLAP 宿主），在
  `stage_core/src/plugin_host.cpp` 自写，只引入 `thirdparty/clap` 头文件（注册为浅克隆子模块）。
  JUCE 自带 HarfBuzz 与引擎内置 HarfBuzz 重名，CMake 配置阶段生成改名后的影子副本
  （`modules/stage_core/cmake/prefix_harfbuzz.cmake`），不改 JUCE 子模块源码。
  `stage_core` 额外链接 `comdlg32.lib`。新增内置 `Virtual MIDI (Keyboard)` 输入槽：
  电脑键盘经与硬件 MIDI 完全相同的无锁环路径驱动已 ARM 轨道，便于无 MIDI 设备时验证与使用。
  插件编辑器为独立原生窗口，owner 为 Godot 主窗口；插件卸载延迟释放（僵尸列表）。
