# 舞台系统架构记录

> 状态：M0 已完成（引擎可编译、可运行，音频核心与纯代码 UI 已打通）。本文档随决策更新。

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
| 第三方插件 | VST3 + CLAP（Windows 无 AU），JUCE `AudioPluginFormatManager` 宿主 |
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
- **M1**：片段/场景启动、速度与小节、混音器、VST3/CLAP 宿主与插件编辑器窗口、
  MIDI 输入、工程保存/恢复。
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
