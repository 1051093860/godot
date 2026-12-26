#pragma once

#include "core/input/input_enums.h"
#include "core/math/color.h"
#include "scene/gui/control.h"
#include "scene/resources/font.h"

#include <vector>

// Small drawing / hit-testing helpers shared by the code-drawn windows
// (main session, virtual rack, piano roll, score).
namespace stage_ui {

extern const Color col_bg;
extern const Color col_panel;
extern const Color col_panel2;
extern const Color col_border;
extern const Color col_grid;
extern const Color col_cell;
extern const Color col_text;
extern const Color col_dim;
extern const Color col_accent;
extern const Color col_success;
extern const Color col_warn;
extern const Color col_danger;
extern const Color col_dark;
extern const Color col_paper;

struct HitRegion {
	Rect2 rect;
	int action = 0;
	int a = 0;
	int b = 0;
};

Color track_color(int p_track);

String clip_text(const Ref<Font> &p_font, const String &p_text, int p_font_size, float p_max_width);
String format_number(double p_value, int p_decimals);

void add_hit(std::vector<HitRegion> &p_hits, const Rect2 &p_rect, int p_action, int p_a = 0, int p_b = 0);
const HitRegion *find_hit(const std::vector<HitRegion> &p_hits, const Vector2 &p_pos);
const HitRegion *find_hit_action(const std::vector<HitRegion> &p_hits, int p_action, int p_a = 0);

void draw_button(Control *p_canvas, const Ref<Font> &p_font, const Rect2 &p_rect, const String &p_text, bool p_active, int p_font_size = 12, const Color &p_active_color = Color(0.16f, 0.78f, 0.67f));
void draw_slider(Control *p_canvas, const Rect2 &p_rect, float p_norm, const Color &p_color);
void draw_text(Control *p_canvas, const Ref<Font> &p_font, const Vector2 &p_pos, const String &p_text, const Color &p_color, int p_font_size = 12, HorizontalAlignment p_align = HORIZONTAL_ALIGNMENT_LEFT, float p_width = -1.0f);

// F12 debug helper: saves the whole viewport of the canvas to build/shot_<name>.png.
// Works even when the native window is hidden behind other applications.
void save_viewport_shot(Control *p_canvas, const char *p_name);

} // namespace stage_ui
