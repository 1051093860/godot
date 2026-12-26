#include "rack_canvas.h"

#include "core/input/input_event.h"
#include "scene/resources/font.h"
#include "servers/display/display_server.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace stage_ui;

namespace {

constexpr float kHeaderH = 54.0f;
constexpr float kUnitHeaderH = 30.0f;
constexpr float kParamUnitH = 114.0f;
constexpr float kEmptyUnitH = 44.0f;
constexpr float kUnitGap = 8.0f;
constexpr float kUnitBodyH = kParamUnitH - kUnitHeaderH;
constexpr float kSidebarW = 212.0f;

float adsr_to_norm(int p_param, float p_value) {
	switch (p_param) {
		case 0:
		case 1: {
			const float v = std::clamp(p_value, 0.001f, 5.0f);
			return std::clamp(std::log(v / 0.001f) / std::log(5000.0f), 0.0f, 1.0f);
		}
		case 2:
			return std::clamp(p_value, 0.0f, 1.0f);
		default: {
			const float v = std::clamp(p_value, 0.005f, 8.0f);
			return std::clamp(std::log(v / 0.005f) / std::log(1600.0f), 0.0f, 1.0f);
		}
	}
}

float adsr_from_norm(int p_param, float p_norm) {
	const float n = std::clamp(p_norm, 0.0f, 1.0f);
	switch (p_param) {
		case 0:
		case 1:
			return 0.001f * std::pow(5000.0f, n);
		case 2:
			return n;
		default:
			return 0.005f * std::pow(1600.0f, n);
	}
}

} // namespace

RackCanvas::RackCanvas() :
		engine(nullptr), ui(nullptr) {
	set_process(true);
	set_focus_mode(FOCUS_ALL);
	set_mouse_filter(MOUSE_FILTER_STOP);
}

RackCanvas::RackCanvas(stage::Engine *p_engine, StageUiState *p_ui) :
		engine(p_engine), ui(p_ui) {
	set_process(true);
	set_focus_mode(FOCUS_ALL);
	set_mouse_filter(MOUSE_FILTER_STOP);
}

void RackCanvas::_add_hit(const Rect2 &p_rect, int p_action, int p_a, int p_b) {
	stage_ui::add_hit(hits, p_rect, p_action, p_a, p_b);
}

void RackCanvas::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_READY: {
			set_process(true);
			set_focus_mode(FOCUS_ALL);
			queue_redraw();
		} break;
		case NOTIFICATION_PROCESS: {
			if (is_visible_in_tree()) {
				queue_redraw();
			}
		} break;
		case NOTIFICATION_RESIZED: {
			queue_redraw();
		} break;
		case NOTIFICATION_DRAW: {
			_draw_ui();
		} break;
		default:
			break;
	}
}

void RackCanvas::gui_input(const Ref<InputEvent> &p_event) {
	if (!engine) {
		return;
	}
	Ref<InputEventKey> key = p_event;
	if (key.is_valid() && key->is_pressed()) {
		if (key->is_echo()) {
			return;
		}
		if (key->get_keycode() == Key::F12) {
			save_viewport_shot(this, "rack");
			accept_event();
			return;
		}
		if (key->get_keycode() == Key::ESCAPE && browser_open) {
			browser_open = false;
			accept_event();
		}
		return;
	}
	Ref<InputEventMouseButton> mb = p_event;
	if (mb.is_valid()) {
		const int bi = (int)mb->get_button_index();
		if (bi == (int)MouseButton::WHEEL_UP || bi == (int)MouseButton::WHEEL_DOWN) {
			if (browser_open && mb->is_pressed()) {
				const int count = engine->available_plugin_count();
				int matching = 0;
				const bool want_inst = browser_slot < 0;
				for (int i = 0; i < count; ++i) {
					stage::AvailablePlugin ap;
					if (engine->available_plugin_info(i, &ap) && ap.is_instrument == want_inst) {
						++matching;
					}
				}
				const int visible = 15;
				const int max_scroll = std::max(0, matching - visible);
				const int delta = (bi == (int)MouseButton::WHEEL_UP) ? -2 : 2;
				browser_scroll = std::clamp(browser_scroll + delta, 0, max_scroll);
			}
			accept_event();
			return;
		}
		if (bi == (int)MouseButton::LEFT) {
			if (mb->is_pressed()) {
				grab_focus();
				_on_mouse_down(mb->get_position(), false);
			} else {
				drag_kind = 0;
			}
			accept_event();
		} else if (bi == (int)MouseButton::RIGHT && mb->is_pressed()) {
			_on_mouse_down(mb->get_position(), true);
			accept_event();
		}
		return;
	}
	Ref<InputEventMouseMotion> mm = p_event;
	if (mm.is_valid() && drag_kind != 0) {
		_apply_drag(mm->get_position());
		accept_event();
	}
}

void RackCanvas::_on_mouse_down(const Vector2 &p_pos, bool p_right) {
	const HitRegion *h = find_hit(hits, p_pos);
	if (!h) {
		drag_kind = 0;
		return;
	}
	const int action = h->action;
	const int a = h->a;
	const int b = h->b;
	const bool browser_action = (action == A_BROWSER_CLOSE || action == A_BROWSER_SCAN || action == A_BROWSER_ITEM);
	if (browser_open && !browser_action) {
		return;
	}
	if (p_right) {
		return;
	}
	if (action == A_PARAM) {
		stage::PluginParamInfo info;
		if (!engine->plugin_param_info(b, a, &info)) {
			return;
		}
		drag_kind = 1;
		drag_a = a;
		drag_b = b;
		drag_rect = h->rect;
		drag_min = info.min_value;
		drag_max = info.max_value;
		if (drag_max <= drag_min + 1e-9f) {
			drag_max = drag_min + 1.0f;
		}
		_apply_drag(p_pos);
		return;
	}
	if (action == A_ADSR) {
		drag_kind = 2;
		drag_a = a;
		drag_b = b;
		drag_rect = h->rect;
		_apply_drag(p_pos);
		return;
	}
	drag_kind = 0;
	_perform(action, a, b);
}

void RackCanvas::_apply_drag(const Vector2 &p_pos) {
	if (!engine || drag_kind == 0) {
		return;
	}
	const float norm = std::clamp((p_pos.x - drag_rect.position.x) / std::max(1.0f, drag_rect.size.x), 0.0f, 1.0f);
	if (drag_kind == 1) {
		engine->set_plugin_param(drag_b, drag_a, drag_min + norm * (drag_max - drag_min));
	} else if (drag_kind == 2) {
		stage::TrackInfo ti;
		if (!engine->track_info(drag_b, &ti)) {
			return;
		}
		const float v = adsr_from_norm(drag_a, norm);
		float atk = ti.synth_attack;
		float dec = ti.synth_decay;
		float sus = ti.synth_sustain;
		float rel = ti.synth_release;
		switch (drag_a) {
			case 0: atk = v; break;
			case 1: dec = v; break;
			case 2: sus = v; break;
			default: rel = v; break;
		}
		engine->set_track_synth(drag_b, ti.synth_wave, atk, dec, sus, rel);
	}
}

void RackCanvas::_open_browser(int p_slot) {
	browser_open = true;
	browser_slot = p_slot;
	browser_scroll = 0;
}

void RackCanvas::_perform(int p_action, int p_a, int p_b) {
	if (!engine) {
		return;
	}
	const int track = std::clamp(ui ? ui->selected_track : 0, 0, stage::kMaxTracks - 1);
	switch (p_action) {
		case A_TRACK:
			if (ui) {
				ui->selected_track = std::clamp(p_a, 0, stage::kMaxTracks - 1);
			}
			break;
		case A_SCAN:
			engine->scan_plugins();
			break;
		case A_EDIT: {
			DisplayServer *ds = DisplayServer::get_singleton();
			void *owner = ds ? (void *)(intptr_t)ds->window_get_native_handle(DisplayServerEnums::WINDOW_HANDLE, DisplayServerEnums::MAIN_WINDOW_ID) : nullptr;
			engine->open_plugin_editor(p_a, owner);
		} break;
		case A_BYPASS: {
			stage::PluginInfo pi;
			if (engine->loaded_plugin_info(p_a, &pi)) {
				engine->set_plugin_bypass(p_a, !pi.bypass);
			}
		} break;
		case A_CLEAR:
			engine->assign_instrument(track, -1);
			break;
		case A_SLOT_CLEAR:
			engine->assign_insert(track, p_a, -1);
			break;
		case A_SLOT_LOAD:
			_open_browser(p_a);
			break;
		case A_WAVE: {
			stage::TrackInfo ti;
			if (engine->track_info(p_a, &ti)) {
				engine->set_track_synth(p_a, (ti.synth_wave + 1) % 5, ti.synth_attack, ti.synth_decay, ti.synth_sustain, ti.synth_release);
			}
		} break;
		case A_BROWSER_CLOSE:
			browser_open = false;
			break;
		case A_BROWSER_SCAN:
			engine->scan_plugins();
			break;
		case A_BROWSER_ITEM: {
			stage::AvailablePlugin ap;
			if (engine->available_plugin_info(p_a, &ap)) {
				const int pid = engine->load_plugin(ap.format, ap.path, ap.uid, ap.name);
				if (pid > 0) {
					if (browser_slot < 0) {
						engine->assign_instrument(track, pid);
					} else {
						engine->assign_insert(track, browser_slot, pid);
					}
					browser_open = false;
				}
			}
		} break;
		default:
			break;
	}
}

// ============================================================================
// Drawing
// ============================================================================

void RackCanvas::_draw_ui() {
	const Size2 size = get_size();
	if (size.x < 100.0f || size.y < 100.0f) {
		return;
	}
	hits.clear();
	draw_rect(Rect2(Vector2(), size), col_bg);
	Ref<Font> font = get_theme_default_font();
	if (font.is_null()) {
		return;
	}
	_draw_header(font);
	_draw_sidebar(font);
	_draw_chain(font);
	if (browser_open) {
		_draw_browser(font);
	}
}

void RackCanvas::_draw_header(const Ref<Font> &p_font) {
	const float w = get_size().x;
	draw_rect(Rect2(0.0f, 0.0f, w, kHeaderH), col_panel);
	draw_line(Vector2(0.0f, kHeaderH), Vector2(w, kHeaderH), col_border, 1.0f);
	draw_string(p_font, Vector2(20.0f, 30.0f), "VIRTUAL RACK", HORIZONTAL_ALIGNMENT_LEFT, -1, 20, col_text);
	draw_string(p_font, Vector2(20.0f, 46.0f), "device chain, insert effects and live plugin parameters", HORIZONTAL_ALIGNMENT_LEFT, -1, 10, col_dim);

	const bool scanning = engine && engine->is_scanning_plugins();
	const Rect2 r_scan(w - 14.0f - 78.0f, 12.0f, 78.0f, 30.0f);
	const String msg = engine && engine->last_message() ? String::utf8(engine->last_message()) : String();
	const float msg_x = 300.0f;
	const float msg_w = std::max(0.0f, r_scan.position.x - 12.0f - msg_x);
	if (!msg.is_empty() && msg_w > 30.0f) {
		draw_string(p_font, Vector2(msg_x, 32.0f), clip_text(p_font, msg, 10, msg_w), HORIZONTAL_ALIGNMENT_RIGHT, msg_w, 10, col_accent);
	}
	draw_button(this, p_font, r_scan, scanning ? "SCANNING" : "SCAN", scanning, 11, col_accent);
	_add_hit(r_scan, A_SCAN);
}

void RackCanvas::_draw_sidebar(const Ref<Font> &p_font) {
	const float h = get_size().y;
	const float x = 14.0f;
	const float y = kHeaderH + 10.0f;
	const float w = kSidebarW;
	const float sh = h - y - 14.0f;
	draw_rect(Rect2(x, y, w, sh), col_panel);
	draw_rect(Rect2(x, y, w, sh), col_border, false, 1.0f);
	draw_string(p_font, Vector2(x + 12.0f, y + 20.0f), "TRACKS", HORIZONTAL_ALIGNMENT_LEFT, -1, 10, col_dim);

	const float row_step = std::min(64.0f, (sh - 32.0f) / (float)stage::kMaxTracks);
	const float row_h = row_step - 6.0f;
	float ry = y + 30.0f;
	for (int t = 0; t < stage::kMaxTracks; ++t) {
		stage::TrackInfo ti;
		engine->track_info(t, &ti);
		const bool sel = (ui ? ui->selected_track : 0) == t;
		const Rect2 row(x + 8.0f, ry, w - 16.0f, row_h);
		draw_rect(row, sel ? col_panel2 : Color(1.0f, 1.0f, 1.0f, 0.02f));
		if (sel) {
			draw_rect(Rect2(row.position.x, row.position.y, 3.0f, row.size.y), track_color(t));
		}
		draw_rect(row, sel ? track_color(t) : col_border, false, 1.0f);

		draw_string(p_font, Vector2(row.position.x + 10.0f, row.position.y + 17.0f), String::num_int64(t + 1), HORIZONTAL_ALIGNMENT_LEFT, -1, 9, col_dim);
		draw_string(p_font, Vector2(row.position.x + 28.0f, row.position.y + 18.0f), clip_text(p_font, String::utf8(ti.name), 12, row.size.x - 36.0f), HORIZONTAL_ALIGNMENT_LEFT, -1, 12, col_text);

		String sub = ti.kind == stage::TrackKind::Audio ? String("AUDIO") : String("INST");
		if (ti.instrument_plugin >= 0) {
			stage::PluginInfo pi;
			if (engine->loaded_plugin_info(ti.instrument_plugin, &pi)) {
				sub += " | " + String::utf8(pi.name);
			}
		} else if (ti.kind == stage::TrackKind::Instrument) {
			sub += " | Built-in Synth";
		}
		int fx = 0;
		for (int s = 0; s < stage::kMaxInserts; ++s) {
			if (ti.inserts[s] >= 0) {
				++fx;
			}
		}
		if (fx > 0) {
			sub += " | " + String::num_int64(fx) + " FX";
		}
		draw_string(p_font, Vector2(row.position.x + 10.0f, row.position.y + row.size.y - 7.0f), clip_text(p_font, sub, 9, row.size.x - 16.0f), HORIZONTAL_ALIGNMENT_LEFT, -1, 9, col_dim);
		_add_hit(row, A_TRACK, t);
		ry += row_step;
	}
}

void RackCanvas::_draw_chain(const Ref<Font> &p_font) {
	const Size2 size = get_size();
	const float mx = 14.0f + kSidebarW + 12.0f;
	const float mw = size.x - mx - 14.0f;
	if (mw < 320.0f) {
		return;
	}
	const int t = std::clamp(ui ? ui->selected_track : 0, 0, stage::kMaxTracks - 1);
	stage::TrackInfo ti;
	engine->track_info(t, &ti);

	float y = kHeaderH + 10.0f;
	// Track title row.
	String num = "TRACK " + String::num_int64(t + 1);
	draw_string(p_font, Vector2(mx + 2.0f, y + 12.0f), num, HORIZONTAL_ALIGNMENT_LEFT, -1, 9, col_dim);
	draw_string(p_font, Vector2(mx + 2.0f, y + 34.0f), clip_text(p_font, String::utf8(ti.name), 18, mw - 130.0f), HORIZONTAL_ALIGNMENT_LEFT, -1, 18, col_text);
	const String kind = ti.kind == stage::TrackKind::Audio ? String("AUDIO") : String("INSTRUMENT");
	const Rect2 badge(mx + mw - 96.0f, y + 10.0f, 96.0f, 22.0f);
	draw_rect(badge, col_panel2);
	draw_rect(badge, col_border, false, 1.0f);
	draw_string(p_font, Vector2(badge.position.x, badge.position.y + 15.0f), kind, HORIZONTAL_ALIGNMENT_CENTER, badge.size.x, 10, col_dim);
	y += 44.0f;

	// ---- Instrument unit ----
	{
		stage::PluginInfo pi;
		const bool has_plugin = ti.instrument_plugin >= 0 && engine->loaded_plugin_info(ti.instrument_plugin, &pi);
		const Rect2 unit(mx, y, mw, kParamUnitH);
		draw_rect(unit, col_panel);
		draw_rect(unit, col_border, false, 1.0f);
		const Rect2 head(mx, y, mw, kUnitHeaderH);
		draw_rect(head, col_panel2);
		draw_rect(Rect2(mx, y, 4.0f, unit.size.y), track_color(t));

		if (has_plugin) {
			const String label = "INSTRUMENT / " + String::utf8(pi.format);
			draw_string(p_font, Vector2(mx + 12.0f, y + 20.0f), label, HORIZONTAL_ALIGNMENT_LEFT, -1, 9, col_dim);
			const float rx = mx + mw - 8.0f;
			const Rect2 r_x(rx - 24.0f, y + 4.0f, 24.0f, 22.0f);
			const Rect2 r_byp(r_x.position.x - 4.0f - 38.0f, y + 4.0f, 38.0f, 22.0f);
			const Rect2 r_edit(r_byp.position.x - 4.0f - 48.0f, y + 4.0f, 48.0f, 22.0f);
			const float name_x = mx + 162.0f;
			const float name_w = r_edit.position.x - name_x - 8.0f;
			draw_string(p_font, Vector2(name_x, y + 20.0f), clip_text(p_font, String::utf8(pi.name), 13, name_w), HORIZONTAL_ALIGNMENT_LEFT, -1, 13, col_text);
			draw_button(this, p_font, r_edit, "EDIT", false, 10);
			_add_hit(r_edit, A_EDIT, pi.id);
			draw_button(this, p_font, r_byp, "BYP", pi.bypass, 10, col_warn);
			_add_hit(r_byp, A_BYPASS, pi.id);
			draw_button(this, p_font, r_x, "X", false, 10, col_danger);
			_add_hit(r_x, A_CLEAR, pi.id);
			_draw_plugin_params(p_font, Rect2(mx + 4.0f, y + kUnitHeaderH, mw - 8.0f, kUnitBodyH), pi.id);
		} else {
			draw_string(p_font, Vector2(mx + 12.0f, y + 20.0f), "INSTRUMENT / BUILT-IN", HORIZONTAL_ALIGNMENT_LEFT, -1, 9, col_dim);
			const Rect2 r_load(mx + mw - 8.0f - 96.0f, y + 4.0f, 96.0f, 22.0f);
			const float name_x = mx + 162.0f;
			const String nm = ti.kind == stage::TrackKind::Audio ? String("Audio track (no instrument)") : String("Built-in Synth");
			draw_string(p_font, Vector2(name_x, y + 20.0f), clip_text(p_font, nm, 13, r_load.position.x - name_x - 8.0f), HORIZONTAL_ALIGNMENT_LEFT, -1, 13, col_text);
			draw_button(this, p_font, r_load, "LOAD PLUGIN", false, 10);
			_add_hit(r_load, A_SLOT_LOAD, -1);
			if (ti.kind == stage::TrackKind::Instrument) {
				_draw_builtin_synth(p_font, Rect2(mx + 4.0f, y + kUnitHeaderH, mw - 8.0f, kUnitBodyH), ti);
			} else {
				draw_string(p_font, Vector2(mx + 14.0f, y + kUnitHeaderH + 24.0f), "Audio track: clips play audio through the insert effects below.", HORIZONTAL_ALIGNMENT_LEFT, -1, 11, col_dim);
			}
		}
		y += kParamUnitH + kUnitGap;
	}

	// ---- Insert slots ----
	for (int s = 0; s < stage::kMaxInserts; ++s) {
		const int pid = ti.inserts[s];
		stage::PluginInfo pi;
		const bool has_plugin = pid >= 0 && engine->loaded_plugin_info(pid, &pi);
		const float uh = has_plugin ? kParamUnitH : kEmptyUnitH;
		const Rect2 unit(mx, y, mw, uh);
		draw_rect(unit, col_panel);
		draw_rect(unit, col_border, false, 1.0f);
		const Rect2 head(mx, y, mw, kUnitHeaderH);
		draw_rect(head, col_panel2);
		draw_rect(Rect2(mx, y, 4.0f, uh), col_accent);

		const String slot_label = "FX " + String::num_int64(s + 1);
		if (has_plugin) {
			draw_string(p_font, Vector2(mx + 12.0f, y + 20.0f), slot_label + " / " + String::utf8(pi.format), HORIZONTAL_ALIGNMENT_LEFT, -1, 9, col_dim);
			const float rx = mx + mw - 8.0f;
			const Rect2 r_x(rx - 24.0f, y + 4.0f, 24.0f, 22.0f);
			const Rect2 r_byp(r_x.position.x - 4.0f - 38.0f, y + 4.0f, 38.0f, 22.0f);
			const Rect2 r_edit(r_byp.position.x - 4.0f - 48.0f, y + 4.0f, 48.0f, 22.0f);
			const float name_x = mx + 162.0f;
			const float name_w = r_edit.position.x - name_x - 8.0f;
			draw_string(p_font, Vector2(name_x, y + 20.0f), clip_text(p_font, String::utf8(pi.name), 13, name_w), HORIZONTAL_ALIGNMENT_LEFT, -1, 13, col_text);
			draw_button(this, p_font, r_edit, "EDIT", false, 10);
			_add_hit(r_edit, A_EDIT, pi.id);
			draw_button(this, p_font, r_byp, "BYP", pi.bypass, 10, col_warn);
			_add_hit(r_byp, A_BYPASS, pi.id);
			draw_button(this, p_font, r_x, "X", false, 10, col_danger);
			_add_hit(r_x, A_SLOT_CLEAR, s);
			_draw_plugin_params(p_font, Rect2(mx + 4.0f, y + kUnitHeaderH, mw - 8.0f, kUnitBodyH), pid);
		} else {
			draw_string(p_font, Vector2(mx + 12.0f, y + 20.0f), slot_label + " / EMPTY", HORIZONTAL_ALIGNMENT_LEFT, -1, 9, col_dim);
			draw_string(p_font, Vector2(mx + 162.0f, y + 20.0f), "Click to load an effect (VST3 / CLAP)", HORIZONTAL_ALIGNMENT_LEFT, -1, 11, col_dim);
			const Rect2 r_load(mx + mw - 8.0f - 96.0f, y + 4.0f, 96.0f, 22.0f);
			draw_button(this, p_font, r_load, "+ LOAD FX", false, 10);
			_add_hit(unit, A_SLOT_LOAD, s);
			_add_hit(r_load, A_SLOT_LOAD, s);
		}
		y += uh + kUnitGap;
	}
}

void RackCanvas::_draw_plugin_params(const Ref<Font> &p_font, const Rect2 &p_body, int p_plugin_id) {
	const int total = engine->plugin_param_count(p_plugin_id);
	const int shown = std::min(6, total);
	if (shown <= 0) {
		draw_string(p_font, Vector2(p_body.position.x + 10.0f, p_body.position.y + 24.0f), "No editable parameters - use EDIT to open the plugin window.", HORIZONTAL_ALIGNMENT_LEFT, -1, 11, col_dim);
		return;
	}
	const float col_w = (p_body.size.x - 28.0f) * 0.5f;
	const float row_h = 24.0f;
	for (int i = 0; i < shown; ++i) {
		stage::PluginParamInfo info;
		if (!engine->plugin_param_info(p_plugin_id, i, &info)) {
			continue;
		}
		const int col = i % 2;
		const int row = i / 2;
		const float cx = p_body.position.x + 10.0f + col * (col_w + 8.0f);
		const float cy = p_body.position.y + 2.0f + row * row_h;
		const float label_w = col_w * 0.36f;
		draw_string(p_font, Vector2(cx, cy + 15.0f), clip_text(p_font, String::utf8(info.name), 10, label_w - 6.0f), HORIZONTAL_ALIGNMENT_LEFT, -1, 10, col_text);
		const Rect2 sr(cx + label_w, cy + 6.0f, col_w - label_w - 58.0f, 10.0f);
		const float range = info.max_value - info.min_value;
		const float norm = range > 1e-9f ? std::clamp((info.value - info.min_value) / range, 0.0f, 1.0f) : 0.0f;
		draw_slider(this, sr, norm, col_accent);
		const String vt = info.text[0] != '\0' ? String::utf8(info.text) : format_number(info.value, 2);
		draw_string(p_font, Vector2(cx + col_w - 54.0f, cy + 15.0f), clip_text(p_font, vt, 9, 52.0f), HORIZONTAL_ALIGNMENT_RIGHT, 52.0f, 9, col_dim);
		_add_hit(Rect2(sr.position.x, cy + 3.0f, sr.size.x, 16.0f), A_PARAM, i, p_plugin_id);
	}
}

void RackCanvas::_draw_builtin_synth(const Ref<Font> &p_font, const Rect2 &p_body, const stage::TrackInfo &p_ti) {
	const float x = p_body.position.x + 10.0f;
	const float y = p_body.position.y;
	static const char *wave_names[5] = { "SINE", "SAW", "SQUARE", "TRI", "NOISE" };
	const float bw = 52.0f;
	const float gap = 4.0f;
	for (int i = 0; i < 5; ++i) {
		const Rect2 r(x + i * (bw + gap), y + 5.0f, bw, 21.0f);
		draw_button(this, p_font, r, wave_names[i], p_ti.synth_wave == i, 9, col_accent);
		_add_hit(r, A_WAVE, p_ti.id);
	}
	draw_string(p_font, Vector2(x + 5.0f * (bw + gap) + 8.0f, y + 20.0f), "WAVE (click to cycle)", HORIZONTAL_ALIGNMENT_LEFT, -1, 9, col_dim);

	static const char *labels[4] = { "ATTACK", "DECAY", "SUSTAIN", "RELEASE" };
	const float vals[4] = { p_ti.synth_attack, p_ti.synth_decay, p_ti.synth_sustain, p_ti.synth_release };
	const float col_w = (p_body.size.x - 28.0f) * 0.5f;
	for (int i = 0; i < 4; ++i) {
		const int col = i % 2;
		const int row = i / 2;
		const float cx = x + col * (col_w + 8.0f);
		const float cy = y + 31.0f + row * 25.0f;
		const float label_w = col_w * 0.36f;
		draw_string(p_font, Vector2(cx, cy + 14.0f), labels[i], HORIZONTAL_ALIGNMENT_LEFT, -1, 10, col_text);
		const Rect2 sr(cx + label_w, cy + 5.0f, col_w - label_w - 58.0f, 10.0f);
		draw_slider(this, sr, adsr_to_norm(i, vals[i]), col_accent);
		const String vt = i == 2 ? (format_number(vals[i] * 100.0, 0) + "%") : (format_number(vals[i], vals[i] < 0.1f ? 3 : 2) + "s");
		draw_string(p_font, Vector2(cx + col_w - 54.0f, cy + 14.0f), vt, HORIZONTAL_ALIGNMENT_RIGHT, 52.0f, 9, col_dim);
		_add_hit(Rect2(sr.position.x, cy + 2.0f, sr.size.x, 16.0f), A_ADSR, i, p_ti.id);
	}
}

void RackCanvas::_draw_browser(const Ref<Font> &p_font) {
	const Size2 size = get_size();
	const float w = size.x;
	const float h = size.y;
	draw_rect(Rect2(0.0f, 0.0f, w, h), Color(0.0f, 0.0f, 0.0f, 0.55f));

	const float bw = std::min(720.0f, w - 80.0f);
	const float bh = std::min(520.0f, h - 100.0f);
	const float bx = (w - bw) * 0.5f;
	const float by = (h - bh) * 0.5f;
	draw_rect(Rect2(bx, by, bw, bh), col_panel);
	draw_rect(Rect2(bx, by, bw, bh), col_accent, false, 1.5f);

	const int track = std::clamp(ui ? ui->selected_track : 0, 0, stage::kMaxTracks - 1);
	String title;
	if (browser_slot < 0) {
		title = "PLUGIN BROWSER  -  INSTRUMENT for track " + String::num_int64(track + 1);
	} else {
		title = "PLUGIN BROWSER  -  INSERT " + String::num_int64(browser_slot + 1) + " for track " + String::num_int64(track + 1);
	}
	draw_string(p_font, Vector2(bx + 16.0f, by + 28.0f), title, HORIZONTAL_ALIGNMENT_LEFT, -1, 14, col_text);

	const bool scanning = engine->is_scanning_plugins();
	const Rect2 r_close(bx + bw - 14.0f - 64.0f, by + 10.0f, 64.0f, 26.0f);
	const Rect2 r_scan(r_close.position.x - 8.0f - 82.0f, by + 10.0f, 82.0f, 26.0f);
	draw_button(this, p_font, r_scan, scanning ? "SCANNING" : "SCAN", scanning, 11, col_accent);
	_add_hit(r_scan, A_BROWSER_SCAN);
	draw_button(this, p_font, r_close, "CLOSE", false, 11);
	_add_hit(r_close, A_BROWSER_CLOSE);

	const Rect2 list_rect(bx + 14.0f, by + 46.0f, bw - 28.0f, bh - 46.0f - 30.0f);
	draw_rect(list_rect, col_dark);
	draw_rect(list_rect, col_border, false, 1.0f);

	const bool want_inst = browser_slot < 0;
	std::vector<int> ids;
	const int total = engine->available_plugin_count();
	for (int i = 0; i < total; ++i) {
		stage::AvailablePlugin ap;
		if (engine->available_plugin_info(i, &ap) && ap.is_instrument == want_inst) {
			ids.push_back(i);
		}
	}
	const int count = (int)ids.size();
	const float row_h = 28.0f;
	const int visible = std::max(1, (int)(list_rect.size.y / row_h));
	const int max_scroll = std::max(0, count - visible);
	browser_scroll = std::clamp(browser_scroll, 0, max_scroll);

	if (count == 0) {
		const String msg = scanning ? String("Scanning for VST3 and CLAP plugins...") : (want_inst ? String("No instrument plugins found. Press SCAN.") : String("No effect plugins found. Press SCAN."));
		draw_string(p_font, Vector2(list_rect.position.x + 16.0f, list_rect.position.y + 34.0f), msg, HORIZONTAL_ALIGNMENT_LEFT, -1, 12, col_dim);
	} else {
		const int shown = std::min(visible, count - browser_scroll);
		for (int row = 0; row < shown; ++row) {
			const int idx = ids[(size_t)(browser_scroll + row)];
			stage::AvailablePlugin ap;
			if (!engine->available_plugin_info(idx, &ap)) {
				continue;
			}
			const float ry = list_rect.position.y + row * row_h;
			const Rect2 rrow(list_rect.position.x + 1.0f, ry + 1.0f, list_rect.size.x - 2.0f, row_h - 2.0f);
			draw_rect(rrow, (row % 2 == 0) ? Color(1.0f, 1.0f, 1.0f, 0.025f) : Color(1.0f, 1.0f, 1.0f, 0.055f));
			_add_hit(rrow, A_BROWSER_ITEM, idx);
			const float baseline = ry + 18.0f;
			draw_string(p_font, Vector2(list_rect.position.x + 12.0f, baseline), clip_text(p_font, String::utf8(ap.name), 12, 300.0f), HORIZONTAL_ALIGNMENT_LEFT, -1, 12, col_text);
			draw_string(p_font, Vector2(list_rect.position.x + 322.0f, baseline), clip_text(p_font, String::utf8(ap.vendor), 11, 170.0f), HORIZONTAL_ALIGNMENT_LEFT, -1, 11, col_dim);
			const String type = ap.is_instrument ? String("INSTRUMENT") : String("EFFECT");
			draw_string(p_font, Vector2(list_rect.position.x + list_rect.size.x - 150.0f, baseline), type, HORIZONTAL_ALIGNMENT_RIGHT, 88.0f, 9, ap.is_instrument ? col_accent : col_warn);
			draw_string(p_font, Vector2(list_rect.position.x + list_rect.size.x - 52.0f, baseline), String::utf8(ap.format), HORIZONTAL_ALIGNMENT_RIGHT, 42.0f, 10, col_text);
		}
		if (count > visible) {
			const float frac = (float)visible / (float)count;
			const float pos = (float)browser_scroll / (float)count;
			const float bar_h = std::max(24.0f, list_rect.size.y * frac);
			draw_rect(Rect2(list_rect.position.x + list_rect.size.x - 4.0f, list_rect.position.y + list_rect.size.y * pos, 3.0f, bar_h), col_accent);
		}
	}
	const String status = scanning ? String("Scanning...") : (String::num_int64(count) + " plugin(s) available" + (engine->last_message() ? String("   |   ") + String::utf8(engine->last_message()) : String()));
	draw_string(p_font, Vector2(bx + 16.0f, by + bh - 11.0f), clip_text(p_font, status, 10, bw - 32.0f), HORIZONTAL_ALIGNMENT_LEFT, -1, 10, col_dim);
}
