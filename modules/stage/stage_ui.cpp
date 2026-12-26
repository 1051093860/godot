#include "stage_ui.h"

#include "core/config/project_settings.h"
#include "core/io/dir_access.h"
#include "core/io/image.h"
#include "scene/main/viewport.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace stage_ui {

const Color col_bg(0.055f, 0.063f, 0.086f);
const Color col_panel(0.078f, 0.091f, 0.122f);
const Color col_panel2(0.098f, 0.114f, 0.152f);
const Color col_border(0.145f, 0.17f, 0.22f);
const Color col_grid(0.115f, 0.135f, 0.175f);
const Color col_cell(0.063f, 0.074f, 0.1f);
const Color col_text(0.9f, 0.92f, 0.95f);
const Color col_dim(0.52f, 0.57f, 0.65f);
const Color col_accent(0.16f, 0.78f, 0.67f);
const Color col_success(0.24f, 0.86f, 0.59f);
const Color col_warn(0.95f, 0.72f, 0.29f);
const Color col_danger(0.95f, 0.36f, 0.42f);
const Color col_dark(0.05f, 0.06f, 0.08f);
const Color col_paper(0.94f, 0.925f, 0.885f);

Color track_color(int p_track) {
	switch (p_track) {
		case 0:
			return Color(0.95f, 0.62f, 0.25f);
		case 1:
			return Color(0.33f, 0.58f, 0.96f);
		case 2:
			return Color(0.65f, 0.47f, 0.93f);
		case 3:
			return Color(0.2f, 0.77f, 0.7f);
		case 4:
			return Color(0.92f, 0.44f, 0.6f);
		case 5:
			return Color(0.42f, 0.78f, 0.38f);
		case 6:
			return Color(0.95f, 0.8f, 0.3f);
		default:
			return Color(0.3f, 0.8f, 0.9f);
	}
}

String clip_text(const Ref<Font> &p_font, const String &p_text, int p_font_size, float p_max_width) {
	if (p_font.is_null() || p_max_width <= 0.0f) {
		return String();
	}
	if (p_font->get_string_size(p_text, HORIZONTAL_ALIGNMENT_LEFT, -1, p_font_size).x <= p_max_width) {
		return p_text;
	}
	String out = p_text;
	while (out.length() > 0) {
		String candidate = out + "...";
		if (p_font->get_string_size(candidate, HORIZONTAL_ALIGNMENT_LEFT, -1, p_font_size).x <= p_max_width) {
			return candidate;
		}
		out = out.substr(0, out.length() - 1);
	}
	return String("...");
}

String format_number(double p_value, int p_decimals) {
	char buf[64];
	std::snprintf(buf, sizeof(buf), "%.*f", p_decimals, p_value);
	return String::utf8(buf);
}

void add_hit(std::vector<HitRegion> &p_hits, const Rect2 &p_rect, int p_action, int p_a, int p_b) {
	HitRegion h;
	h.rect = p_rect;
	h.action = p_action;
	h.a = p_a;
	h.b = p_b;
	p_hits.push_back(h);
}

const HitRegion *find_hit(const std::vector<HitRegion> &p_hits, const Vector2 &p_pos) {
	for (int i = (int)p_hits.size() - 1; i >= 0; --i) {
		if (p_hits[(size_t)i].rect.has_point(p_pos)) {
			return &p_hits[(size_t)i];
		}
	}
	return nullptr;
}

const HitRegion *find_hit_action(const std::vector<HitRegion> &p_hits, int p_action, int p_a) {
	for (int i = (int)p_hits.size() - 1; i >= 0; --i) {
		const HitRegion &h = p_hits[(size_t)i];
		if (h.action == p_action && h.a == p_a) {
			return &h;
		}
	}
	return nullptr;
}

void draw_button(Control *p_canvas, const Ref<Font> &p_font, const Rect2 &p_rect, const String &p_text, bool p_active, int p_font_size, const Color &p_active_color) {
	const Color fill = p_active ? p_active_color : col_panel2;
	const Color border = p_active ? p_active_color : col_border;
	const Color text = p_active ? col_dark : col_text;
	p_canvas->draw_rect(p_rect, fill);
	p_canvas->draw_rect(p_rect, border, false, 1.0f);
	const float baseline = p_rect.position.y + p_rect.size.y * 0.5f + (float)p_font_size * 0.36f;
	p_canvas->draw_string(p_font, Vector2(p_rect.position.x, baseline), p_text, HORIZONTAL_ALIGNMENT_CENTER, p_rect.size.x, p_font_size, text);
}

void draw_slider(Control *p_canvas, const Rect2 &p_rect, float p_norm, const Color &p_color) {
	p_canvas->draw_rect(p_rect, col_dark);
	const float norm = std::clamp(p_norm, 0.0f, 1.0f);
	const float w = norm * p_rect.size.x;
	if (w > 0.5f) {
		p_canvas->draw_rect(Rect2(p_rect.position, Vector2(w, p_rect.size.y)), p_color);
	}
	const float kx = p_rect.position.x + std::clamp(w - 2.0f, 0.0f, std::max(0.0f, p_rect.size.x - 4.0f));
	p_canvas->draw_rect(Rect2(kx, p_rect.position.y - 2.0f, 4.0f, p_rect.size.y + 4.0f), col_text);
	p_canvas->draw_rect(p_rect, col_border, false, 1.0f);
}

void draw_text(Control *p_canvas, const Ref<Font> &p_font, const Vector2 &p_pos, const String &p_text, const Color &p_color, int p_font_size, HorizontalAlignment p_align, float p_width) {
	p_canvas->draw_string(p_font, p_pos, p_text, p_align, p_width, p_font_size, p_color);
}

void save_viewport_shot(Control *p_canvas, const char *p_name) {
	if (!p_canvas) {
		return;
	}
	Viewport *vp = p_canvas->get_viewport();
	if (!vp) {
		return;
	}
	Ref<Image> img = vp->get_texture()->get_image();
	if (img.is_null()) {
		return;
	}
	const String root = ProjectSettings::get_singleton()->globalize_path("res://").path_join("..").simplify_path();
	const String dir = root.path_join("build");
	DirAccess::make_dir_recursive_absolute(dir);
	img->save_png(dir.path_join(String("shot_") + p_name + ".png"));
}

} // namespace stage_ui
