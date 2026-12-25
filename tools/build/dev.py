# Stage development build profile (template_debug, Windows x86_64).
# M0 trimming baseline: no editor target, no 3D / physics / navigation / XR,
# OpenGL3 Compatibility renderer only, only the modules the M0 UI needs.
# Features are switched off at compile time only; no engine source is removed.

platform = "windows"
target = "template_debug"
arch = "x86_64"

# Allow running the template binary directly against app/project.godot.
disable_path_overrides = "no"

# Engine features not needed by the M0 UI.
disable_3d = "yes"
disable_physics_2d = "yes"
disable_physics_3d = "yes"
disable_navigation_2d = "yes"
disable_navigation_3d = "yes"
disable_xr = "yes"
deprecated = "no"
minizip = "no"
accesskit = "no"
xaudio2 = "no"

# Rendering: GL Compatibility (OpenGL3) only.
rendering_device = "no"
forward_plus_renderer = "no"
forward_mobile_renderer = "no"
vulkan = "no"
d3d12 = "no"
metal = "no"
use_volk = "no"
angle = "no"
opengl3 = "yes"
sdl = "no"

# Fonts / text: only what the built-in label rendering needs.
brotli = "no"
graphite = "no"

# Modules: everything off, then whitelist.
modules_enabled_by_default = "no"
module_stage_enabled = "yes"
module_text_server_adv_enabled = "yes"
module_freetype_enabled = "yes"
module_msdfgen_enabled = "yes"
module_svg_enabled = "yes"
