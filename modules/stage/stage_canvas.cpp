#include "stage_canvas.h"

#include "core/config/project_settings.h"
#include "core/input/input_event.h"
#include "scene/main/window.h"
#include "scene/resources/font.h"
#include "servers/display/display_server.h"
#include "stage_ui.h"
#include "stage_windows.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {

const Color kBg(0.055f, 0.063f, 0.086f);
const Color kPanel(0.078f, 0.091f, 0.122f);
const Color kPanel2(0.098f, 0.114f, 0.152f);
const Color kPanelBorder(0.145f, 0.17f, 0.22f);
const Color kGrid(0.115f, 0.135f, 0.175f);
const Color kCell(0.063f, 0.074f, 0.1f);
const Color kText(0.9f, 0.92f, 0.95f);
const Color kDim(0.52f, 0.57f, 0.65f);
const Color kAccent(0.16f, 0.78f, 0.67f);
const Color kPlaying(0.24f, 0.86f, 0.59f);
const Color kPaused(0.95f, 0.72f, 0.29f);
const Color kDanger(0.95f, 0.36f, 0.42f);
const Color kDark(0.05f, 0.06f, 0.08f);

constexpr float kHeaderH = 64.0f;
constexpr float kFooterH = 84.0f;
constexpr float kMixerH = 144.0f;
constexpr float kDeviceW = 384.0f;
constexpr float kSceneColW = 128.0f;
constexpr float kGridHeaderH = 48.0f;
constexpr float kMargin = 16.0f;
constexpr int kBeatsPerBar = 4;

float synth_param_to_norm(int p_param, float p_value) {
	switch (p_param) {
		case 0:
		case 1: {
			const float v = std::clamp(p_value, 0.001f, 2.0f);
			return std::clamp(std::log(v / 0.001f) / std::log(2000.0f), 0.0f, 1.0f);
		}
		case 2:
			return std::clamp(p_value, 0.0f, 1.0f);
		default: {
			const float v = std::clamp(p_value, 0.005f, 4.0f);
			return std::clamp(std::log(v / 0.005f) / std::log(800.0f), 0.0f, 1.0f);
		}
	}
}

float synth_param_from_norm(int p_param, float p_norm) {
	const float n = std::clamp(p_norm, 0.0f, 1.0f);
	switch (p_param) {
		case 0:
		case 1:
			return 0.001f * std::pow(2000.0f, n);
		case 2:
			return n;
		default:
			return 0.005f * std::pow(800.0f, n);
	}
}

} // namespace

// Default constructor is required by ClassDB::register_class.
StageCanvas::StageCanvas() :
		engine(nullptr), ui(nullptr), windows(nullptr) {
	set_process(true);
	set_focus_mode(FOCUS_ALL);
	set_mouse_filter(MOUSE_FILTER_STOP);
}

StageCanvas::StageCanvas(stage::Engine *p_engine) :
		engine(p_engine), ui(nullptr), windows(nullptr) {
	set_process(true);
	set_focus_mode(FOCUS_ALL);
	set_mouse_filter(MOUSE_FILTER_STOP);
}

StageCanvas::StageCanvas(stage::Engine *p_engine, StageUiState *p_ui, StageWindows *p_windows) :
		engine(p_engine), ui(p_ui), windows(p_windows) {
	set_process(true);
	set_focus_mode(FOCUS_ALL);
	set_mouse_filter(MOUSE_FILTER_STOP);
}

String StageCanvas::_format_time(double p_seconds, int p_decimals) {
	const double seconds = std::max(0.0, p_seconds);
	const int minutes = (int)(seconds / 60.0);
	const double rest = seconds - minutes * 60.0;
	char buf[64];
	if (p_decimals <= 0) {
		std::snprintf(buf, sizeof(buf), "%02d:%04.0f", minutes, rest);
	} else {
		std::snprintf(buf, sizeof(buf), "%02d:%04.1f", minutes, rest);
	}
	return String::utf8(buf);
}

String StageCanvas::_format_number(double p_value, int p_decimals) {
	char buf[64];
	std::snprintf(buf, sizeof(buf), "%.*f", p_decimals, p_value);
	return String::utf8(buf);
}

String StageCanvas::_clip_text(const Ref<Font> &p_font, const String &p_text, int p_font_size, float p_max_width) {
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

Color StageCanvas::_track_color(int p_track) {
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

String StageCanvas::project_path() const {
	return ProjectSettings::get_singleton()->globalize_path("res://stage_project.json");
}

void *StageCanvas::_owner_hwnd() const {
	Window *win = get_window();
	DisplayServer *ds = DisplayServer::get_singleton();
	if (!win || !ds) {
		return nullptr;
	}
	return (void *)(intptr_t)ds->window_get_native_handle(DisplayServerEnums::WINDOW_HANDLE, win->get_window_id());
}

void StageCanvas::_add_hit(const Rect2 &p_rect, int p_action, int p_a, int p_b) {
	HitRegion h;
	h.rect = p_rect;
	h.action = p_action;
	h.a = p_a;
	h.b = p_b;
	hits.push_back(h);
}

const StageCanvas::HitRegion *StageCanvas::_find_hit(int p_action, int p_a) const {
	for (int i = (int)hits.size() - 1; i >= 0; --i) {
		const HitRegion &h = hits[(size_t)i];
		if (h.action == p_action && h.a == p_a) {
			return &h;
		}
	}
	return nullptr;
}

void StageCanvas::_button(const Ref<Font> &p_font, const Rect2 &p_rect, const String &p_text, bool p_active, int p_font_size, const Color &p_active_color) {
	const Color fill = p_active ? p_active_color : kPanel2;
	const Color border = p_active ? p_active_color : kPanelBorder;
	const Color text = p_active ? kDark : kText;
	draw_rect(p_rect, fill);
	draw_rect(p_rect, border, false, 1.0f);
	const float baseline = p_rect.position.y + p_rect.size.y * 0.5f + (float)p_font_size * 0.36f;
	draw_string(p_font, Vector2(p_rect.position.x, baseline), p_text, HORIZONTAL_ALIGNMENT_CENTER, p_rect.size.x, p_font_size, text);
}

void StageCanvas::_slider(const Rect2 &p_rect, float p_norm, const Color &p_color) {
	draw_rect(p_rect, kDark);
	const float norm = std::clamp(p_norm, 0.0f, 1.0f);
	const float w = norm * p_rect.size.x;
	if (w > 0.5f) {
		draw_rect(Rect2(p_rect.position, Vector2(w, p_rect.size.y)), p_color);
	}
	draw_rect(Rect2(p_rect.position.x + std::clamp(w - 2.0f, 0.0f, std::max(0.0f, p_rect.size.x - 4.0f)), p_rect.position.y - 2.0f, 4.0f, p_rect.size.y + 4.0f), kText);
	draw_rect(p_rect, kPanelBorder, false, 1.0f);
}

void StageCanvas::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_READY: {
			set_process(true);
			set_focus_mode(FOCUS_ALL);
			if (engine) {
				engine->new_demo_project();
				engine->refresh_midi_inputs();
				engine->scan_plugins();
				telemetry = engine->telemetry();
			}
			grab_focus();
			queue_redraw();
		} break;

		case NOTIFICATION_PROCESS: {
			if (engine) {
				engine->poll_plugins();
				telemetry = engine->telemetry();
			}
			queue_redraw();
		} break;

		case NOTIFICATION_RESIZED: {
			queue_redraw();
		} break;

		case NOTIFICATION_FOCUS_EXIT:
		case NOTIFICATION_APPLICATION_FOCUS_OUT: {
			_release_note_keys();
		} break;

		case NOTIFICATION_DRAW: {
			_draw_ui();
		} break;

		default:
			break;
	}
}

// ============================================================================
// Input
// ============================================================================

int StageCanvas::_note_for_key(Key p_keycode) {
	switch (p_keycode) {
		case Key::A: return 60;
		case Key::W: return 61;
		case Key::S: return 62;
		case Key::E: return 63;
		case Key::D: return 64;
		case Key::F: return 65;
		case Key::T: return 66;
		case Key::G: return 67;
		case Key::Y: return 68;
		case Key::H: return 69;
		case Key::U: return 70;
		case Key::J: return 71;
		case Key::K: return 72;
		case Key::O: return 73;
		case Key::L: return 74;
		case Key::P: return 75;
		default: return -1;
	}
}

void StageCanvas::_release_note_keys() {
	if (!engine) {
		return;
	}
	for (int n = 0; n < 128; ++n) {
		if (note_keys_down[n]) {
			note_keys_down[n] = false;
			const uint8_t msg[3] = { 0x80, (uint8_t)n, 0 };
			engine->send_virtual_midi(msg, 3);
		}
	}
}

void StageCanvas::gui_input(const Ref<InputEvent> &p_event) {
	if (!engine) {
		return;
	}

	Ref<InputEventKey> key = p_event;
	if (key.is_valid()) {
		if (!key->is_pressed()) {
			const int note = _note_for_key(key->get_keycode());
			if (note >= 0 && note_keys_down[note]) {
				note_keys_down[note] = false;
				const uint8_t msg[3] = { 0x80, (uint8_t)note, 0 };
				engine->send_virtual_midi(msg, 3);
				accept_event();
			}
			return;
		}
		if (key->get_keycode() == Key::ESCAPE && !key->is_echo()) {
			if (browser_open) {
				browser_open = false;
				accept_event();
			}
			return;
		}
		if (key->get_keycode() == Key::F12 && !key->is_echo()) {
			stage_ui::save_viewport_shot(this, "main");
			accept_event();
			return;
		}
		// Computer keyboard as a live input source (Virtual MIDI slot):
		// A W S E D F T G Y H U J K O L P play C4..D#5 on armed tracks.
		const int note = _note_for_key(key->get_keycode());
		if (note >= 0 && !key->is_echo() && !browser_open &&
				!key->is_ctrl_pressed() && !key->is_alt_pressed() && !key->is_meta_pressed()) {
			if (!note_keys_down[note]) {
				note_keys_down[note] = true;
				const uint8_t msg[3] = { 0x90, (uint8_t)note, 100 };
				engine->send_virtual_midi(msg, 3);
			}
			accept_event();
			return;
		}
		const bool echo = key->is_echo();
		const double beats = engine->telemetry().transport_beats;
		const int bar_index = (int)std::floor(beats / (double)kBeatsPerBar);
		switch (key->get_keycode()) {
			case Key::SPACE: {
				if (!echo) {
					engine->toggle_play();
				}
				accept_event();
			} break;
			case Key::R: {
				if (!echo) {
					engine->locate_beats(0.0);
				}
				accept_event();
			} break;
			case Key::M: {
				if (!echo) {
					engine->set_metronome(!engine->telemetry().metronome);
				}
				accept_event();
			} break;
			case Key::UP: {
				engine->set_tempo(engine->telemetry().tempo_bpm + 1.0);
				accept_event();
			} break;
			case Key::DOWN: {
				engine->set_tempo(engine->telemetry().tempo_bpm - 1.0);
				accept_event();
			} break;
			case Key::LEFT: {
				const int target_bar = std::max(0, bar_index - 1);
				engine->locate_beats((double)target_bar * kBeatsPerBar);
				accept_event();
			} break;
			case Key::RIGHT: {
				engine->locate_beats((double)(bar_index + 1) * kBeatsPerBar);
				accept_event();
			} break;
			default:
				break;
		}
		return;
	}

	Ref<InputEventMouseButton> mb = p_event;
	if (mb.is_valid()) {
		const int bi = (int)mb->get_button_index();
		if (bi == (int)MouseButton::WHEEL_UP || bi == (int)MouseButton::WHEEL_DOWN) {
			if (browser_open && mb->is_pressed()) {
				const int count = engine->available_plugin_count();
				const int visible = 15;
				const int max_scroll = std::max(0, count - visible);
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
				drag_action = A_NONE;
			}
			accept_event();
		} else if (bi == (int)MouseButton::RIGHT && mb->is_pressed()) {
			_on_mouse_down(mb->get_position(), true);
			accept_event();
		}
		return;
	}

	Ref<InputEventMouseMotion> mm = p_event;
	if (mm.is_valid() && drag_action != A_NONE) {
		_apply_drag(mm->get_position());
		accept_event();
	}
}

void StageCanvas::_on_mouse_down(const Vector2 &p_pos, bool p_right) {
	if (!engine) {
		return;
	}
	const HitRegion *found = nullptr;
	for (int i = (int)hits.size() - 1; i >= 0; --i) {
		if (hits[(size_t)i].rect.has_point(p_pos)) {
			found = &hits[(size_t)i];
			break;
		}
	}
	if (!found) {
		drag_action = A_NONE;
		return;
	}
	const int action = found->action;
	const int a = found->a;
	const int b = found->b;
	const bool browser_hit = (action == A_BROWSER_CLOSE || action == A_BROWSER_SCAN || action == A_BROWSER_ITEM);
	if (browser_open && !browser_hit) {
		return;
	}
	if (p_right) {
		if (action == A_CELL) {
			const int cid = engine->clip_id_at(a, b);
			if (cid >= 0) {
				engine->delete_clip(cid);
				if (ui && ui->selected_clip == cid) {
					ui->selected_clip = -1;
				}
			}
		}
		return;
	}
	if (action == A_FADER || action == A_MASTER_FADER || action == A_PAN ||
			(action >= A_SYNTH_ATTACK && action <= A_SYNTH_RELEASE)) {
		drag_action = action;
		drag_a = a;
		_apply_drag(p_pos);
		return;
	}
	drag_action = A_NONE;
	_perform_action(action, a, b);
}

void StageCanvas::_apply_drag(const Vector2 &p_pos) {
	if (!engine || drag_action == A_NONE) {
		return;
	}
	const HitRegion *hit = _find_hit(drag_action, drag_a);
	if (!hit) {
		return;
	}
	const Rect2 r = hit->rect;
	if (drag_action == A_FADER) {
		const float norm = std::clamp(1.0f - (p_pos.y - r.position.y) / r.size.y, 0.0f, 1.0f);
		engine->set_track_gain(drag_a, norm * 1.5f);
	} else if (drag_action == A_MASTER_FADER) {
		const float norm = std::clamp(1.0f - (p_pos.y - r.position.y) / r.size.y, 0.0f, 1.0f);
		engine->set_master_gain(norm * 1.5f);
	} else if (drag_action == A_PAN) {
		const float norm = std::clamp((p_pos.x - r.position.x) / r.size.x, 0.0f, 1.0f);
		engine->set_track_pan(drag_a, norm * 2.0f - 1.0f);
	} else if (drag_action >= A_SYNTH_ATTACK && drag_action <= A_SYNTH_RELEASE) {
		const int param = drag_action - A_SYNTH_ATTACK;
		stage::TrackInfo ti;
		if (!engine->track_info(drag_a, &ti)) {
			return;
		}
		const float norm = std::clamp((p_pos.x - r.position.x) / r.size.x, 0.0f, 1.0f);
		const float v = synth_param_from_norm(param, norm);
		float atk = ti.synth_attack;
		float dec = ti.synth_decay;
		float sus = ti.synth_sustain;
		float rel = ti.synth_release;
		if (param == 0) {
			atk = v;
		} else if (param == 1) {
			dec = v;
		} else if (param == 2) {
			sus = v;
		} else {
			rel = v;
		}
		engine->set_track_synth(drag_a, ti.synth_wave, atk, dec, sus, rel);
	}
}

void StageCanvas::_open_browser(int p_track, int p_slot) {
	browser_open = true;
	browser_track = std::clamp(p_track, 0, stage::kMaxTracks - 1);
	browser_slot = p_slot;
	browser_scroll = 0;
}

void StageCanvas::_perform_action(int p_action, int p_a, int p_b) {
	if (!engine) {
		return;
	}
	switch (p_action) {
		case A_PLAY:
			engine->toggle_play();
			break;
		case A_STOP:
			engine->pause();
			engine->stop_all_clips();
			break;
		case A_RESTART:
			engine->locate_beats(0.0);
			break;
		case A_METRO:
			engine->set_metronome(!engine->telemetry().metronome);
			break;
		case A_TEMPO_DOWN:
			engine->set_tempo(engine->telemetry().tempo_bpm - 1.0);
			break;
		case A_TEMPO_UP:
			engine->set_tempo(engine->telemetry().tempo_bpm + 1.0);
			break;
		case A_QUANTIZE: {
			const int q = engine->telemetry().launch_quantize_beats;
			engine->set_launch_quantize(q >= 4 ? 1 : (q == 1 ? 0 : 4));
		} break;
		case A_SAVE: {
			const String p = project_path();
			engine->save_project(p.utf8().get_data());
		} break;
		case A_LOAD: {
			const String p = project_path();
			if (engine->load_project(p.utf8().get_data())) {
				if (ui) {
					ui->selected_track = std::clamp(ui->selected_track, 0, stage::kMaxTracks - 1);
					ui->selected_clip = -1;
				}
			}
		} break;
		case A_SCENE:
			engine->launch_scene(p_a);
			break;
		case A_CELL: {
			const int t = p_a;
			const int s = p_b;
			int cid = engine->clip_id_at(t, s);
			if (cid < 0) {
				cid = engine->create_midi_clip(t, s, "Clip", 4.0);
				if (cid >= 0) {
					engine->add_midi_note(cid, 0.0, 0.9, 60, 0.82f);
					engine->add_midi_note(cid, 1.0, 0.9, 64, 0.78f);
					engine->add_midi_note(cid, 2.0, 0.9, 67, 0.82f);
					engine->add_midi_note(cid, 3.0, 0.9, 72, 0.85f);
					engine->launch_clip(t, s);
				}
			} else {
				const stage::Telemetry tm = engine->telemetry();
				if (tm.tracks[t].playing_clip == cid) {
					engine->stop_track(t);
				} else {
					engine->launch_clip(t, s);
				}
			}
			if (ui && cid >= 0) {
				ui->selected_track = t;
				ui->selected_clip = cid;
			}
		} break;
		case A_TRACK_SELECT:
			if (ui) {
				ui->selected_track = std::clamp(p_a, 0, stage::kMaxTracks - 1);
			}
			break;
		case A_TRACK_MUTE: {
			stage::TrackInfo ti;
			if (engine->track_info(p_a, &ti)) {
				engine->set_track_mute(p_a, !ti.mute);
			}
		} break;
		case A_TRACK_SOLO: {
			stage::TrackInfo ti;
			if (engine->track_info(p_a, &ti)) {
				engine->set_track_solo(p_a, !ti.solo);
			}
		} break;
		case A_TRACK_ARM: {
			stage::TrackInfo ti;
			if (engine->track_info(p_a, &ti)) {
				engine->set_track_armed(p_a, !ti.armed);
			}
		} break;
		case A_WAVE: {
			stage::TrackInfo ti;
			if (engine->track_info(p_a, &ti)) {
				engine->set_track_synth(p_a, (ti.synth_wave + 1) % 5, ti.synth_attack, ti.synth_decay, ti.synth_sustain, ti.synth_release);
			}
		} break;
		case A_BROWSER_OPEN:
			_open_browser(sel_track(), -1);
			break;
		case A_INSERT_SLOT:
			_open_browser(p_a, p_b);
			break;
		case A_INSTRUMENT_EDIT:
		case A_INS_EDIT:
			engine->open_plugin_editor(p_a, _owner_hwnd());
			break;
		case A_INS_BYPASS: {
			stage::PluginInfo pi;
			if (engine->loaded_plugin_info(p_a, &pi)) {
				engine->set_plugin_bypass(p_a, !pi.bypass);
			}
		} break;
		case A_INS_CLEAR:
			if (p_a < 0) {
				engine->assign_instrument(sel_track(), -1);
			} else {
				engine->assign_insert(sel_track(), p_a, -1);
			}
			break;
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
						engine->assign_instrument(browser_track, pid);
					} else {
						engine->assign_insert(browser_track, browser_slot, pid);
					}
					browser_open = false;
				}
			}
		} break;
		case A_MIDI_TOGGLE: {
			stage::MidiInputInfo mi;
			if (engine->midi_input_info(p_a, &mi)) {
				engine->set_midi_input_enabled(p_a, !mi.enabled);
			}
		} break;
		case A_MIDI_REFRESH:
			engine->refresh_midi_inputs();
			break;
		case A_WIN_RACK:
			if (windows) {
				windows->toggle_rack();
			}
			break;
		case A_WIN_PIANO:
			if (windows) {
				windows->toggle_piano_roll();
			}
			break;
		case A_WIN_SCORE:
			if (windows) {
				windows->toggle_score();
			}
			break;
		default:
			break;
	}
}

// ============================================================================
// Drawing
// ============================================================================

void StageCanvas::_draw_ui() {
	const Size2 size = get_size();
	if (size.x <= 1.0f || size.y <= 1.0f) {
		return;
	}
	hits.clear();

	draw_rect(Rect2(Vector2(), size), kBg);

	Ref<Font> font = get_theme_default_font();
	if (font.is_null()) {
		return;
	}

	_draw_header(font);
	_draw_grid(font);
	_draw_device(font);
	_draw_mixer(font);
	_draw_footer(font);
	if (browser_open) {
		_draw_browser(font);
	}
}

void StageCanvas::_draw_header(const Ref<Font> &p_font) {
	const float w = get_size().x;

	draw_rect(Rect2(0.0f, 0.0f, w, kHeaderH), kPanel);
	draw_line(Vector2(0.0f, kHeaderH), Vector2(w, kHeaderH), kPanelBorder, 1.0f);

	// Brand.
	draw_string(p_font, Vector2(20.0f, 35.0f), "STAGE", HORIZONTAL_ALIGNMENT_LEFT, -1, 24, kText);
	draw_string(p_font, Vector2(20.0f, 52.0f), "session", HORIZONTAL_ALIGNMENT_LEFT, -1, 10, kDim);

	// Transport.
	const bool playing = telemetry.playing;
	const Rect2 r_play(112.0f, 14.0f, 88.0f, 36.0f);
	_button(p_font, r_play, playing ? "PAUSE" : "PLAY", playing, 13, kPlaying);
	_add_hit(r_play, A_PLAY);

	const Rect2 r_stop(206.0f, 14.0f, 60.0f, 36.0f);
	_button(p_font, r_stop, "STOP", false, 12);
	_add_hit(r_stop, A_STOP);

	const Rect2 r_restart(272.0f, 14.0f, 44.0f, 36.0f);
	_button(p_font, r_restart, "|<<", false, 12);
	_add_hit(r_restart, A_RESTART);

	const Rect2 r_metro(322.0f, 14.0f, 74.0f, 36.0f);
	_button(p_font, r_metro, "METRO", telemetry.metronome, 12, kAccent);
	_add_hit(r_metro, A_METRO);

	// Tempo.
	const Rect2 r_tm(412.0f, 14.0f, 28.0f, 36.0f);
	_button(p_font, r_tm, "-", false, 16);
	_add_hit(r_tm, A_TEMPO_DOWN);

	const Rect2 r_tv(444.0f, 14.0f, 92.0f, 36.0f);
	draw_rect(r_tv, kPanel2);
	draw_rect(r_tv, kPanelBorder, false, 1.0f);
	draw_string(p_font, Vector2(r_tv.position.x, 37.0f), _format_number(telemetry.tempo_bpm, 1) + " BPM", HORIZONTAL_ALIGNMENT_CENTER, r_tv.size.x, 15, kText);

	const Rect2 r_tp(540.0f, 14.0f, 28.0f, 36.0f);
	_button(p_font, r_tp, "+", false, 16);
	_add_hit(r_tp, A_TEMPO_UP);

	// Musical position.
	const double beats = std::max(0.0, telemetry.transport_beats) + 1e-6;
	const int total_beats = (int)std::floor(beats);
	const int beat_in_bar = total_beats % kBeatsPerBar + 1;
	const int bar = total_beats / kBeatsPerBar + 1;
	char pos_buf[64];
	std::snprintf(pos_buf, sizeof(pos_buf), "BAR %03d  |  BEAT %d / 4", bar, beat_in_bar);
	draw_string(p_font, Vector2(588.0f, 28.0f), String::utf8(pos_buf), HORIZONTAL_ALIGNMENT_LEFT, -1, 15, kText);
	draw_string(p_font, Vector2(588.0f, 47.0f), _format_time(telemetry.transport_seconds), HORIZONTAL_ALIGNMENT_LEFT, -1, 11, kDim);

	// Launch quantization.
	const int q = telemetry.launch_quantize_beats;
	String qlabel;
	if (q <= 0) {
		qlabel = "LAUNCH: OFF";
	} else if (q == 1) {
		qlabel = "LAUNCH: BEAT";
	} else if (q == 4) {
		qlabel = "LAUNCH: BAR";
	} else {
		qlabel = "LAUNCH: " + String::num_int64(q) + " BEATS";
	}
	const Rect2 r_q(758.0f, 14.0f, 128.0f, 36.0f);
	_button(p_font, r_q, qlabel, q > 0, 11, kAccent);
	_add_hit(r_q, A_QUANTIZE);

	// Save / load.
	const Rect2 r_load(w - kMargin - 66.0f, 14.0f, 66.0f, 36.0f);
	const Rect2 r_save(r_load.position.x - 8.0f - 66.0f, 14.0f, 66.0f, 36.0f);
	if (r_save.position.x > r_q.position.x + r_q.size.x + 12.0f) {
		_button(p_font, r_save, "SAVE", false, 12);
		_add_hit(r_save, A_SAVE);
		_button(p_font, r_load, "LOAD", false, 12);
		_add_hit(r_load, A_LOAD);
	}

	// Multi-window tools: virtual rack, piano roll, score (jianpu / staff).
	const Rect2 r_score(r_save.position.x - 14.0f - 70.0f, 14.0f, 70.0f, 36.0f);
	const Rect2 r_piano(r_score.position.x - 6.0f - 86.0f, 14.0f, 86.0f, 36.0f);
	const Rect2 r_rack(r_piano.position.x - 6.0f - 64.0f, 14.0f, 64.0f, 36.0f);
	if (r_rack.position.x > r_q.position.x + r_q.size.x + 70.0f) {
		draw_string(p_font, Vector2(r_rack.position.x - 66.0f, 37.0f), "WINDOWS", HORIZONTAL_ALIGNMENT_LEFT, -1, 9, kDim);
		const bool rack_open = windows && windows->is_open(STAGE_TOOL_RACK);
		const bool piano_open = windows && windows->is_open(STAGE_TOOL_PIANO);
		const bool score_open = windows && windows->is_open(STAGE_TOOL_SCORE);
		_button(p_font, r_rack, "RACK", rack_open, 11, kAccent);
		_add_hit(r_rack, A_WIN_RACK);
		_button(p_font, r_piano, "PIANO ROLL", piano_open, 11, kAccent);
		_add_hit(r_piano, A_WIN_PIANO);
		_button(p_font, r_score, "SCORE", score_open, 11, kAccent);
		_add_hit(r_score, A_WIN_SCORE);
	}
}

void StageCanvas::_draw_grid(const Ref<Font> &p_font) {
	const Size2 size = get_size();
	const float w = size.x;
	const float h = size.y;
	const float mixer_y = h - kFooterH - kMixerH;
	const float grid_x = kMargin;
	const float grid_y = kHeaderH + 12.0f;
	const float grid_w = w - kDeviceW - kMargin * 3.0f;
	const float grid_h = mixer_y - grid_y - 12.0f;
	if (grid_w < 200.0f || grid_h < 140.0f) {
		return;
	}
	const float col_w = (grid_w - kSceneColW) / (float)stage::kMaxTracks;
	const float row_h = (grid_h - kGridHeaderH) / (float)stage::kMaxScenes;
	const float rows_y = grid_y + kGridHeaderH;

	draw_rect(Rect2(grid_x, grid_y, grid_w, grid_h), Color(0.047f, 0.055f, 0.075f));
	draw_rect(Rect2(grid_x, grid_y, grid_w, grid_h), kPanelBorder, false, 1.0f);

	// Corner + track headers.
	draw_rect(Rect2(grid_x, grid_y, kSceneColW, kGridHeaderH), kPanel);
	draw_rect(Rect2(grid_x, grid_y, kSceneColW, kGridHeaderH), kPanelBorder, false, 1.0f);
	draw_string(p_font, Vector2(grid_x + 12.0f, grid_y + 29.0f), "SCENES", HORIZONTAL_ALIGNMENT_LEFT, -1, 11, kDim);

	for (int t = 0; t < stage::kMaxTracks; ++t) {
		const Rect2 hr(grid_x + kSceneColW + t * col_w, grid_y, col_w, kGridHeaderH);
		stage::TrackInfo ti;
		engine->track_info(t, &ti);
		draw_rect(hr, t == sel_track() ? kPanel2 : kPanel);
		if (t == sel_track()) {
			draw_rect(Rect2(hr.position.x, hr.position.y, hr.size.x, 2.0f), _track_color(t));
		}
		draw_rect(hr, kPanelBorder, false, 1.0f);
		draw_string(p_font, Vector2(hr.position.x + 8.0f, hr.position.y + 17.0f), String::num_int64(t + 1), HORIZONTAL_ALIGNMENT_LEFT, -1, 9, kDim);
		draw_string(p_font, Vector2(hr.position.x + 24.0f, hr.position.y + 18.0f), _clip_text(p_font, String::utf8(ti.name), 11, col_w - 30.0f), HORIZONTAL_ALIGNMENT_LEFT, -1, 11, kText);
		_add_hit(hr, A_TRACK_SELECT, t);

		const float bw = (col_w - 14.0f - 8.0f) / 3.0f;
		const float by = hr.position.y + (kGridHeaderH - 22.0f);
		if (bw > 10.0f) {
			const Rect2 rm(hr.position.x + 7.0f, by, bw, 17.0f);
			const Rect2 rs(rm.position.x + bw + 4.0f, by, bw, 17.0f);
			const Rect2 ra(rs.position.x + bw + 4.0f, by, bw, 17.0f);
			_button(p_font, rm, "M", ti.mute, 9, kPaused);
			_add_hit(rm, A_TRACK_MUTE, t);
			_button(p_font, rs, "S", ti.solo, 9, kAccent);
			_add_hit(rs, A_TRACK_SOLO, t);
			_button(p_font, ra, "ARM", ti.armed, 9, kDanger);
			_add_hit(ra, A_TRACK_ARM, t);
		}
	}

	// Scene rows + clip cells.
	for (int s = 0; s < stage::kMaxScenes; ++s) {
		const float y = rows_y + s * row_h;

		const Rect2 lr(grid_x, y, kSceneColW, row_h);
		bool scene_active = false;
		for (int t = 0; t < stage::kMaxTracks; ++t) {
			const int pc = telemetry.tracks[t].playing_clip;
			if (pc >= 0) {
				stage::ClipInfo ci;
				if (engine->clip_info(pc, &ci) && ci.scene == s) {
					scene_active = true;
					break;
				}
			}
		}
		const Rect2 lr_inner(lr.position.x + 1.0f, lr.position.y + 1.0f, lr.size.x - 2.0f, lr.size.y - 3.0f);
		draw_rect(lr_inner, scene_active ? Color(0.16f, 0.78f, 0.67f, 0.16f) : kPanel);
		draw_rect(lr_inner, scene_active ? kAccent : kPanelBorder, false, 1.0f);
		stage::SceneInfo si;
		engine->scene_info(s, &si);
		draw_string(p_font, Vector2(lr.position.x + 12.0f, lr.position.y + row_h * 0.5f + 1.0f), _clip_text(p_font, String::utf8(si.name), 13, kSceneColW - 62.0f), HORIZONTAL_ALIGNMENT_LEFT, -1, 13, scene_active ? kAccent : kText);
		draw_string(p_font, Vector2(lr.position.x + kSceneColW - 48.0f, lr.position.y + row_h * 0.5f + 1.0f), scene_active ? "PLAY" : "GO", HORIZONTAL_ALIGNMENT_RIGHT, 36.0f, 9, scene_active ? kAccent : kDim);
		_add_hit(lr, A_SCENE, s);

		for (int t = 0; t < stage::kMaxTracks; ++t) {
			const float cx = grid_x + kSceneColW + t * col_w;
			const Rect2 cell(cx + 2.0f, y + 2.0f, col_w - 4.0f, row_h - 5.0f);
			const int cid = engine->clip_id_at(t, s);
			stage::ClipInfo ci;
			if (cid >= 0 && engine->clip_info(cid, &ci)) {
				const Color base = ci.type == stage::ClipType::Audio ? Color(0.2f, 0.77f, 0.7f) : _track_color(t);
				const bool is_playing = telemetry.tracks[t].playing_clip == cid;
				const bool pending = telemetry.tracks[t].pending_clip == cid;
				Color fill = base;
				fill.a = is_playing ? 0.95f : (pending ? 0.62f : 0.38f);
				draw_rect(cell, fill);
				draw_rect(Rect2(cell.position.x, cell.position.y, 4.0f, cell.size.y), base);
				if (is_playing) {
					const double ph = telemetry.tracks[t].clip_phase_beats;
					const double len = ci.length_beats > 0.05 ? ci.length_beats : 4.0;
					double frac = std::fmod(ph, len) / len;
					if (frac < 0.0) {
						frac += 1.0;
					}
					const float fw = cell.size.x * (float)std::clamp(frac, 0.0, 1.0);
					draw_rect(Rect2(cell.position.x, cell.position.y + cell.size.y - 4.0f, fw, 4.0f), Color(1.0f, 1.0f, 1.0f, 0.75f));
				}
				draw_rect(cell, is_playing ? kPlaying : (pending ? kPaused : base), false, (is_playing || pending) ? 2.0f : 1.0f);
				const Color tc = is_playing ? kDark : kText;
				draw_string(p_font, Vector2(cell.position.x + 10.0f, cell.position.y + cell.size.y * 0.5f - 1.0f), _clip_text(p_font, String::utf8(ci.name), 12, cell.size.x - 18.0f), HORIZONTAL_ALIGNMENT_LEFT, -1, 12, tc);
				const String tag = ci.type == stage::ClipType::Audio ? String("WAV") : (String("MIDI ") + String::num_int64(ci.note_count));
				draw_string(p_font, Vector2(cell.position.x + 10.0f, cell.position.y + cell.size.y - 9.0f), tag, HORIZONTAL_ALIGNMENT_LEFT, -1, 8, is_playing ? Color(0.05f, 0.06f, 0.08f, 0.75f) : Color(0.9f, 0.92f, 0.95f, 0.6f));
			} else {
				draw_rect(cell, kCell);
				draw_rect(cell, kGrid, false, 1.0f);
				draw_string(p_font, Vector2(cell.position.x, cell.position.y + cell.size.y * 0.5f + 5.0f), "+", HORIZONTAL_ALIGNMENT_CENTER, cell.size.x, 15, Color(0.52f, 0.57f, 0.65f, 0.28f));
			}
			_add_hit(cell, A_CELL, t, s);
		}
	}
}

void StageCanvas::_draw_device(const Ref<Font> &p_font) {
	const Size2 size = get_size();
	const float w = size.x;
	const float h = size.y;
	const float mixer_y = h - kFooterH - kMixerH;
	const float dx = w - kDeviceW - kMargin;
	const float dy = kHeaderH + 12.0f;
	const float dh = mixer_y - dy - 12.0f;

	draw_rect(Rect2(dx, dy, kDeviceW, dh), kPanel);
	draw_rect(Rect2(dx, dy, kDeviceW, dh), kPanelBorder, false, 1.0f);

	const int t = std::clamp(sel_track(), 0, stage::kMaxTracks - 1);
	stage::TrackInfo ti;
	engine->track_info(t, &ti);

	char hdr[64];
	std::snprintf(hdr, sizeof(hdr), "DEVICE   |   TRACK %02d", t + 1);
	draw_string(p_font, Vector2(dx + 14.0f, dy + 20.0f), String::utf8(hdr), HORIZONTAL_ALIGNMENT_LEFT, -1, 10, kDim);
	draw_string(p_font, Vector2(dx + 14.0f, dy + 44.0f), _clip_text(p_font, String::utf8(ti.name), 18, kDeviceW - 130.0f), HORIZONTAL_ALIGNMENT_LEFT, -1, 18, kText);
	const String kind = ti.kind == stage::TrackKind::Audio ? "AUDIO" : "INSTRUMENT";
	draw_rect(Rect2(dx + kDeviceW - 14.0f - 88.0f, dy + 26.0f, 88.0f, 22.0f), kPanel2);
	draw_rect(Rect2(dx + kDeviceW - 14.0f - 88.0f, dy + 26.0f, 88.0f, 22.0f), kPanelBorder, false, 1.0f);
	draw_string(p_font, Vector2(dx + kDeviceW - 14.0f - 88.0f, dy + 41.0f), kind, HORIZONTAL_ALIGNMENT_CENTER, 88.0f, 10, kDim);

	float y = dy + 58.0f;
	const float bx = dx + 12.0f;
	const float bw = kDeviceW - 24.0f;

	// ---- Instrument box ----
	draw_rect(Rect2(bx, y, bw, 62.0f), kPanel2);
	draw_rect(Rect2(bx, y, bw, 62.0f), kPanelBorder, false, 1.0f);
	draw_string(p_font, Vector2(bx + 10.0f, y + 15.0f), "INSTRUMENT", HORIZONTAL_ALIGNMENT_LEFT, -1, 9, kDim);

	bool has_plugin = false;
	stage::PluginInfo pi;
	if (ti.instrument_plugin >= 0 && engine->loaded_plugin_info(ti.instrument_plugin, &pi)) {
		has_plugin = true;
	}
	if (has_plugin) {
		const float rx = bx + bw - 10.0f;
		const Rect2 r_x(rx - 24.0f, y + 24.0f, 24.0f, 24.0f);
		const Rect2 r_byp(r_x.position.x - 6.0f - 38.0f, y + 24.0f, 38.0f, 24.0f);
		const Rect2 r_edit(r_byp.position.x - 6.0f - 46.0f, y + 24.0f, 46.0f, 24.0f);
		draw_string(p_font, Vector2(bx + 10.0f, y + 41.0f), _clip_text(p_font, String::utf8(pi.name), 14, r_edit.position.x - (bx + 10.0f) - 6.0f), HORIZONTAL_ALIGNMENT_LEFT, -1, 14, kText);
		char sub[128];
		std::snprintf(sub, sizeof(sub), "%s  |  %d params", pi.format, pi.param_count);
		draw_string(p_font, Vector2(bx + 10.0f, y + 56.0f), String::utf8(sub), HORIZONTAL_ALIGNMENT_LEFT, -1, 9, kDim);
		_button(p_font, r_edit, "EDIT", false, 10);
		_add_hit(r_edit, A_INSTRUMENT_EDIT, pi.id);
		_button(p_font, r_byp, "BYP", pi.bypass, 10, kPaused);
		_add_hit(r_byp, A_INS_BYPASS, pi.id);
		_button(p_font, r_x, "X", false, 10, kDanger);
		_add_hit(r_x, A_INS_CLEAR, -1);
	} else {
		draw_string(p_font, Vector2(bx + 10.0f, y + 41.0f), "Built-in Synth", HORIZONTAL_ALIGNMENT_LEFT, -1, 14, kText);
		const Rect2 r_br(bx + bw - 10.0f - 62.0f, y + 16.0f, 62.0f, 30.0f);
		const Rect2 r_wave(r_br.position.x - 6.0f - 86.0f, y + 16.0f, 86.0f, 30.0f);
		static const char *wave_names[5] = { "SINE", "SAW", "SQUARE", "TRI", "NOISE" };
		_button(p_font, r_wave, wave_names[std::clamp(ti.synth_wave, 0, 4)], ti.synth_wave != 0, 11, kAccent);
		_add_hit(r_wave, A_WAVE, t);
		_button(p_font, r_br, "BROWSE", false, 10);
		_add_hit(r_br, A_BROWSER_OPEN);
		draw_string(p_font, Vector2(bx + 10.0f, y + 56.0f), "WAVE cycles  |  BROWSE loads VST3 / CLAP", HORIZONTAL_ALIGNMENT_LEFT, -1, 9, kDim);
	}
	y += 62.0f + 8.0f;

	// ---- Built-in synth sliders (only when no plugin instrument) ----
	if (!has_plugin) {
		static const char *labels[4] = { "ATTACK", "DECAY", "SUSTAIN", "RELEASE" };
		const float vals[4] = { ti.synth_attack, ti.synth_decay, ti.synth_sustain, ti.synth_release };
		for (int i = 0; i < 4; ++i) {
			const float ry = y + i * 23.0f;
			draw_string(p_font, Vector2(dx + 16.0f, ry + 15.0f), labels[i], HORIZONTAL_ALIGNMENT_LEFT, -1, 9, kDim);
			const Rect2 sr(dx + 78.0f, ry + 4.0f, bw - 78.0f - 50.0f, 14.0f);
			_slider(sr, synth_param_to_norm(i, vals[i]), kAccent);
			_add_hit(sr, A_SYNTH_ATTACK + i, t);
			const String vt = (i == 2) ? (_format_number(vals[i] * 100.0f, 0) + "%") : (_format_number(vals[i], vals[i] < 0.1f ? 3 : 2) + "s");
			draw_string(p_font, Vector2(sr.position.x + sr.size.x + 6.0f, ry + 15.0f), vt, HORIZONTAL_ALIGNMENT_LEFT, -1, 9, kText);
		}
		y += 4.0f * 23.0f + 6.0f;
	} else {
		y += 6.0f;
	}

	// ---- Inserts ----
	draw_string(p_font, Vector2(dx + 14.0f, y + 10.0f), "INSERTS  (audio effects)", HORIZONTAL_ALIGNMENT_LEFT, -1, 9, kDim);
	y += 18.0f;
	for (int s = 0; s < stage::kMaxInserts; ++s) {
		const Rect2 row(bx, y, bw, 26.0f);
		const int pid = ti.inserts[s];
		stage::PluginInfo fpi;
		if (pid >= 0 && engine->loaded_plugin_info(pid, &fpi)) {
			draw_rect(row, kPanel2);
			draw_rect(row, kPanelBorder, false, 1.0f);
			const float rx = bx + bw - 6.0f;
			const Rect2 r_x(rx - 22.0f, y + 3.0f, 22.0f, 20.0f);
			const Rect2 r_b(r_x.position.x - 4.0f - 36.0f, y + 3.0f, 36.0f, 20.0f);
			const Rect2 r_e(r_b.position.x - 4.0f - 38.0f, y + 3.0f, 38.0f, 20.0f);
			const String nm = String::num_int64(s + 1) + "  " + String::utf8(fpi.name);
			draw_string(p_font, Vector2(bx + 8.0f, y + 17.0f), _clip_text(p_font, nm, 11, r_e.position.x - (bx + 8.0f) - 6.0f), HORIZONTAL_ALIGNMENT_LEFT, -1, 11, kText);
			_button(p_font, r_e, "EDIT", false, 9);
			_add_hit(r_e, A_INS_EDIT, fpi.id);
			_button(p_font, r_b, "BYP", fpi.bypass, 9, kPaused);
			_add_hit(r_b, A_INS_BYPASS, fpi.id);
			_button(p_font, r_x, "X", false, 9, kDanger);
			_add_hit(r_x, A_INS_CLEAR, s);
		} else {
			draw_rect(row, kCell);
			draw_rect(row, kPanelBorder, false, 1.0f);
			draw_string(p_font, Vector2(bx + 8.0f, y + 17.0f), String::num_int64(s + 1) + "    + add effect...", HORIZONTAL_ALIGNMENT_LEFT, -1, 11, kDim);
			_add_hit(row, A_INSERT_SLOT, t, s);
		}
		y += 28.0f;
	}
	y += 4.0f;

	// ---- MIDI input ----
	if (y + 20.0f < dy + dh) {
		draw_string(p_font, Vector2(dx + 14.0f, y + 11.0f), "MIDI INPUT  (click to toggle, plays armed tracks)", HORIZONTAL_ALIGNMENT_LEFT, -1, 9, kDim);
		const Rect2 r_ref(dx + kDeviceW - 12.0f - 62.0f, y, 62.0f, 18.0f);
		_button(p_font, r_ref, "REFRESH", false, 9);
		_add_hit(r_ref, A_MIDI_REFRESH);
		y += 22.0f;
		const int mc = engine->midi_input_count();
		const int max_rows = std::min(8, std::max(0, (int)((dy + dh - 8.0f - y) / 20.0f)));
		if (mc <= 0) {
			draw_string(p_font, Vector2(dx + 16.0f, y + 13.0f), "No MIDI inputs found", HORIZONTAL_ALIGNMENT_LEFT, -1, 11, kDim);
		} else {
			const int shown = std::min(mc, max_rows);
			for (int i = 0; i < shown; ++i) {
				stage::MidiInputInfo mi;
				if (!engine->midi_input_info(i, &mi)) {
					continue;
				}
				const Rect2 row(dx + 10.0f, y, kDeviceW - 20.0f, 19.0f);
				draw_rect(row, mi.enabled ? Color(0.16f, 0.78f, 0.67f, 0.14f) : Color(1.0f, 1.0f, 1.0f, 0.02f));
				if (mi.enabled) {
					draw_rect(Rect2(row.position.x, row.position.y, 3.0f, row.size.y), kAccent);
				}
				draw_string(p_font, Vector2(row.position.x + 10.0f, y + 13.0f), _clip_text(p_font, String::utf8(mi.name), 11, kDeviceW - 20.0f - 64.0f), HORIZONTAL_ALIGNMENT_LEFT, -1, 11, mi.enabled ? kText : kDim);
				draw_string(p_font, Vector2(row.position.x + row.size.x - 42.0f, y + 13.0f), mi.enabled ? "ON" : "off", HORIZONTAL_ALIGNMENT_RIGHT, 34.0f, 10, mi.enabled ? kAccent : kDim);
				_add_hit(row, A_MIDI_TOGGLE, i);
				y += 20.0f;
			}
			if (mc > shown) {
				draw_string(p_font, Vector2(dx + 16.0f, y + 12.0f), "+" + String::num_int64(mc - shown) + " more...", HORIZONTAL_ALIGNMENT_LEFT, -1, 9, kDim);
			}
		}
	}
}

void StageCanvas::_draw_mixer(const Ref<Font> &p_font) {
	const Size2 size = get_size();
	const float w = size.x;
	const float h = size.y;
	const float my = h - kFooterH - kMixerH;

	draw_rect(Rect2(0.0f, my, w, kMixerH), kPanel);
	draw_line(Vector2(0.0f, my), Vector2(w, my), kPanelBorder, 1.0f);

	const float gap = 4.0f;
	const float strip_w = (w - kMargin * 2.0f - gap * 8.0f) / 9.0f;
	if (strip_w < 60.0f) {
		return;
	}

	for (int i = 0; i < 9; ++i) {
		const bool is_master = (i == 8);
		const float sx = kMargin + i * (strip_w + gap);
		const Rect2 strip(sx, my + 8.0f, strip_w, kMixerH - 16.0f);
		draw_rect(strip, is_master ? Color(0.088f, 0.1f, 0.135f) : Color(0.066f, 0.078f, 0.105f));
		draw_rect(strip, (!is_master && i == sel_track()) ? kAccent : kPanelBorder, false, (!is_master && i == sel_track()) ? 1.5f : 1.0f);

		stage::TrackInfo ti;
		if (!is_master) {
			engine->track_info(i, &ti);
		}
		const float y0 = strip.position.y;
		const float x0 = strip.position.x;

		// Name row.
		if (is_master) {
			draw_rect(Rect2(x0 + 8.0f, y0 + 6.0f, 6.0f, 6.0f), kAccent);
			draw_string(p_font, Vector2(x0 + 18.0f, y0 + 16.0f), "MASTER", HORIZONTAL_ALIGNMENT_LEFT, -1, 11, kText);
		} else {
			const bool clip_playing = telemetry.tracks[i].clip_playing;
			draw_rect(Rect2(x0 + 8.0f, y0 + 6.0f, 6.0f, 6.0f), clip_playing ? kPlaying : _track_color(i));
			const String nm = String::num_int64(i + 1) + " " + String::utf8(ti.name);
			draw_string(p_font, Vector2(x0 + 18.0f, y0 + 16.0f), _clip_text(p_font, nm, 11, strip_w - 24.0f), HORIZONTAL_ALIGNMENT_LEFT, -1, 11, kText);
			const Rect2 name_hit(x0 + 1.0f, y0 + 1.0f, strip_w - 2.0f, 20.0f);
			_add_hit(name_hit, A_TRACK_SELECT, i);
		}

		// Fader.
		const Rect2 fader(x0 + 12.0f, y0 + 24.0f, 12.0f, 60.0f);
		const float gain = is_master ? telemetry.master_gain : ti.gain;
		const float gnorm = std::clamp(gain / 1.5f, 0.0f, 1.0f);
		draw_rect(fader, kDark);
		const float fill_h = fader.size.y * gnorm;
		draw_rect(Rect2(fader.position.x, fader.position.y + fader.size.y - fill_h, fader.size.x, fill_h), is_master ? kAccent : _track_color(i));
		draw_rect(Rect2(fader.position.x - 2.0f, fader.position.y + fader.size.y - fill_h - 2.0f, fader.size.x + 4.0f, 4.0f), kText);
		draw_rect(fader, kPanelBorder, false, 1.0f);
		_add_hit(fader, is_master ? A_MASTER_FADER : A_FADER, i);

		// Meters.
		const float peak_l = is_master ? telemetry.master_peak_left : telemetry.tracks[i].peak_left;
		const float peak_r = is_master ? telemetry.master_peak_right : telemetry.tracks[i].peak_right;
		const float peaks[2] = { peak_l, peak_r };
		for (int c = 0; c < 2; ++c) {
			const Rect2 mr(x0 + 32.0f + c * 10.0f, y0 + 24.0f, 7.0f, 60.0f);
			draw_rect(mr, kDark);
			const float pk = std::clamp(peaks[c], 0.0f, 1.2f);
			const float vis = std::pow(std::min(1.0f, pk), 0.55f);
			const float mh = mr.size.y * vis;
			Color mc = kPlaying;
			if (pk > 0.95f) {
				mc = kDanger;
			} else if (pk > 0.7f) {
				mc = kPaused;
			}
			if (mh > 0.5f) {
				draw_rect(Rect2(mr.position.x, mr.position.y + mr.size.y - mh, mr.size.x, mh), mc);
			}
		}

		// Right column: gain text, pan, buttons.
		const float cx = x0 + 56.0f;
		const float cw = strip_w - 56.0f - 8.0f;
		draw_string(p_font, Vector2(cx, y0 + 34.0f), _format_number(gain, 2), HORIZONTAL_ALIGNMENT_LEFT, -1, 12, kText);
		if (!is_master && cw > 20.0f) {
			draw_string(p_font, Vector2(cx, y0 + 52.0f), "PAN", HORIZONTAL_ALIGNMENT_LEFT, -1, 8, kDim);
			const Rect2 panr(cx, y0 + 56.0f, cw, 10.0f);
			_slider(panr, (ti.pan + 1.0f) * 0.5f, kAccent);
			_add_hit(panr, A_PAN, i);
			draw_string(p_font, Vector2(cx, y0 + 80.0f), _format_number(ti.pan, 2), HORIZONTAL_ALIGNMENT_LEFT, -1, 9, kDim);

			const float bw = (cw - 8.0f) / 3.0f;
			if (bw > 8.0f) {
				const Rect2 rm(cx, y0 + 92.0f, bw, 20.0f);
				const Rect2 rs(cx + bw + 4.0f, y0 + 92.0f, bw, 20.0f);
				const Rect2 ra(cx + (bw + 4.0f) * 2.0f, y0 + 92.0f, bw, 20.0f);
				_button(p_font, rm, "M", ti.mute, 10, kPaused);
				_add_hit(rm, A_TRACK_MUTE, i);
				_button(p_font, rs, "S", ti.solo, 10, kAccent);
				_add_hit(rs, A_TRACK_SOLO, i);
				_button(p_font, ra, "ARM", ti.armed, 10, kDanger);
				_add_hit(ra, A_TRACK_ARM, i);
			}
		}
	}
}

void StageCanvas::_draw_browser(const Ref<Font> &p_font) {
	const Size2 size = get_size();
	const float w = size.x;
	const float h = size.y;
	draw_rect(Rect2(0.0f, 0.0f, w, h), Color(0.0f, 0.0f, 0.0f, 0.55f));

	const float bw = std::min(700.0f, w - 80.0f);
	const float bh = std::min(520.0f, h - 100.0f);
	const float bx = (w - bw) * 0.5f;
	const float by = (h - bh) * 0.5f;

	draw_rect(Rect2(bx, by, bw, bh), kPanel);
	draw_rect(Rect2(bx, by, bw, bh), kAccent, false, 1.5f);

	String title;
	if (browser_slot < 0) {
		title = "PLUGIN BROWSER  -  INSTRUMENT for track " + String::num_int64(browser_track + 1);
	} else {
		title = "PLUGIN BROWSER  -  INSERT " + String::num_int64(browser_slot + 1) + " for track " + String::num_int64(browser_track + 1);
	}
	draw_string(p_font, Vector2(bx + 16.0f, by + 28.0f), title, HORIZONTAL_ALIGNMENT_LEFT, -1, 14, kText);

	const bool scanning = engine->is_scanning_plugins();
	const Rect2 r_close(bx + bw - 14.0f - 64.0f, by + 10.0f, 64.0f, 26.0f);
	const Rect2 r_scan(r_close.position.x - 8.0f - 82.0f, by + 10.0f, 82.0f, 26.0f);
	_button(p_font, r_scan, scanning ? "SCANNING" : "SCAN", scanning, 11, kAccent);
	_add_hit(r_scan, A_BROWSER_SCAN);
	_button(p_font, r_close, "CLOSE", false, 11);
	_add_hit(r_close, A_BROWSER_CLOSE);

	const Rect2 list_rect(bx + 14.0f, by + 46.0f, bw - 28.0f, bh - 46.0f - 30.0f);
	draw_rect(list_rect, kDark);
	draw_rect(list_rect, kPanelBorder, false, 1.0f);

	const int count = engine->available_plugin_count();
	const float row_h = 28.0f;
	const int visible = std::max(1, (int)(list_rect.size.y / row_h));
	const int max_scroll = std::max(0, count - visible);
	browser_scroll = std::clamp(browser_scroll, 0, max_scroll);

	if (count == 0) {
		const String msg = scanning ? "Scanning for VST3 and CLAP plugins..." : "No plugins found yet. Press SCAN (searches Program Files/Common Files CLAP & VST3).";
		draw_string(p_font, Vector2(list_rect.position.x + 16.0f, list_rect.position.y + 34.0f), msg, HORIZONTAL_ALIGNMENT_LEFT, -1, 12, kDim);
	} else {
		const int shown = std::min(visible, count - browser_scroll);
		for (int row = 0; row < shown; ++row) {
			const int idx = browser_scroll + row;
			stage::AvailablePlugin ap;
			if (!engine->available_plugin_info(idx, &ap)) {
				continue;
			}
			const float ry = list_rect.position.y + row * row_h;
			const Rect2 rrow(list_rect.position.x + 1.0f, ry + 1.0f, list_rect.size.x - 2.0f, row_h - 2.0f);
			draw_rect(rrow, (row % 2 == 0) ? Color(1.0f, 1.0f, 1.0f, 0.025f) : Color(1.0f, 1.0f, 1.0f, 0.055f));
			_add_hit(rrow, A_BROWSER_ITEM, idx);

			const float baseline = ry + 18.0f;
			draw_string(p_font, Vector2(list_rect.position.x + 12.0f, baseline), _clip_text(p_font, String::utf8(ap.name), 12, 290.0f), HORIZONTAL_ALIGNMENT_LEFT, -1, 12, kText);
			draw_string(p_font, Vector2(list_rect.position.x + 310.0f, baseline), _clip_text(p_font, String::utf8(ap.vendor), 11, 170.0f), HORIZONTAL_ALIGNMENT_LEFT, -1, 11, kDim);
			const String type = ap.is_instrument ? "INSTRUMENT" : "EFFECT";
			draw_string(p_font, Vector2(list_rect.position.x + list_rect.size.x - 150.0f, baseline), type, HORIZONTAL_ALIGNMENT_RIGHT, 88.0f, 9, ap.is_instrument ? kAccent : kPaused);
			draw_string(p_font, Vector2(list_rect.position.x + list_rect.size.x - 52.0f, baseline), String::utf8(ap.format), HORIZONTAL_ALIGNMENT_RIGHT, 42.0f, 10, kText);
		}
		if (count > visible) {
			const float frac = (float)visible / (float)count;
			const float pos = (float)browser_scroll / (float)count;
			const float bar_h = std::max(24.0f, list_rect.size.y * frac);
			draw_rect(Rect2(list_rect.position.x + list_rect.size.x - 4.0f, list_rect.position.y + list_rect.size.y * pos, 3.0f, bar_h), kAccent);
		}
	}

	const String status = scanning ? String("Scanning...") : (String::num_int64(count) + " plugin(s) available" + (engine->last_message() ? String("   |   ") + String::utf8(engine->last_message()) : String()));
	draw_string(p_font, Vector2(bx + 16.0f, by + bh - 11.0f), _clip_text(p_font, status, 10, bw - 32.0f), HORIZONTAL_ALIGNMENT_LEFT, -1, 10, kDim);
}

void StageCanvas::_draw_footer(const Ref<Font> &p_font) {
	const float w = get_size().x;
	const float h = get_size().y;
	const float y0 = h - kFooterH;

	draw_rect(Rect2(0.0f, y0, w, kFooterH), kPanel);
	draw_line(Vector2(0.0f, y0), Vector2(w, y0), kPanelBorder, 1.0f);

	const bool live = telemetry.audio_active;
	const Color dot_color = live ? kPlaying : kPaused;
	draw_circle(Vector2(30.0f, y0 + 24.0f), 8.0f, Color(dot_color.r, dot_color.g, dot_color.b, 0.18f));
	draw_circle(Vector2(30.0f, y0 + 24.0f), 4.5f, dot_color);

	char line1[320];
	char line2[320];
	if (live) {
		std::snprintf(line1, sizeof(line1), "%s  |  %s  |  %.0f Hz  |  %d frames  |  %d ch",
				telemetry.driver_name, telemetry.device_name, telemetry.sample_rate, telemetry.buffer_frames, telemetry.output_channels);
		std::snprintf(line2, sizeof(line2), "CPU %.1f%%  |  xruns %d  |  callbacks %lld  |  MIDI in %d/%d  |  MIDI events %lld",
				telemetry.cpu_load * 100.0, telemetry.xruns, (long long)telemetry.callbacks,
				telemetry.midi_inputs_enabled, telemetry.midi_input_count, (long long)telemetry.midi_events);
	} else {
		std::snprintf(line1, sizeof(line1), "SILENT FALLBACK CLOCK  |  no audio device (transport still runs)");
		if (telemetry.last_error[0] != '\0') {
			std::snprintf(line2, sizeof(line2), "device error: %s", telemetry.last_error);
		} else {
			std::snprintf(line2, sizeof(line2), "callbacks %lld  |  MIDI in %d/%d", (long long)telemetry.callbacks, telemetry.midi_inputs_enabled, telemetry.midi_input_count);
		}
	}

	const String msg = engine->last_message() ? String::utf8(engine->last_message()) : String();
	const float msg_w = std::min(420.0f, w * 0.32f);
	if (msg.is_empty()) {
		draw_string(p_font, Vector2(50.0f, y0 + 27.0f), _clip_text(p_font, String::utf8(line1), 13, w - 80.0f), HORIZONTAL_ALIGNMENT_LEFT, -1, 13, kText);
		draw_string(p_font, Vector2(50.0f, y0 + 47.0f), _clip_text(p_font, String::utf8(line2), 11, w - 80.0f), HORIZONTAL_ALIGNMENT_LEFT, -1, 11, live ? kDim : kPaused);
	} else {
		draw_string(p_font, Vector2(50.0f, y0 + 27.0f), _clip_text(p_font, String::utf8(line1), 13, w - 80.0f - msg_w - 16.0f), HORIZONTAL_ALIGNMENT_LEFT, -1, 13, kText);
		draw_string(p_font, Vector2(50.0f, y0 + 47.0f), _clip_text(p_font, String::utf8(line2), 11, w - 80.0f - msg_w - 16.0f), HORIZONTAL_ALIGNMENT_LEFT, -1, 11, live ? kDim : kPaused);
		draw_string(p_font, Vector2(w - kMargin - msg_w, y0 + 27.0f), _clip_text(p_font, msg, 11, msg_w), HORIZONTAL_ALIGNMENT_RIGHT, msg_w, 11, kAccent);
	}

	const String hints = "SPACE play/pause | R restart | Left/Right bar | Up/Down tempo | M metronome | click cell creates/launches, right-click deletes | A..P keys play notes on armed tracks";
	draw_string(p_font, Vector2(50.0f, y0 + 68.0f), _clip_text(p_font, hints, 10, w - 80.0f), HORIZONTAL_ALIGNMENT_LEFT, -1, 10, kDim);
}
