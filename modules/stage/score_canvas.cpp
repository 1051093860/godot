#include "score_canvas.h"

#include "core/input/input_event.h"
#include "scene/resources/font.h"

#include <algorithm>
#include <cmath>

using namespace stage_ui;

namespace {

const String kScoreNoteNames[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };

} // namespace

ScoreCanvas::ScoreCanvas() :
		engine(nullptr), ui(nullptr) {
	set_process(true);
	set_focus_mode(FOCUS_ALL);
	set_mouse_filter(MOUSE_FILTER_STOP);
}

ScoreCanvas::ScoreCanvas(stage::Engine *p_engine, StageUiState *p_ui) :
		engine(p_engine), ui(p_ui) {
	set_process(true);
	set_focus_mode(FOCUS_ALL);
	set_mouse_filter(MOUSE_FILTER_STOP);
}

String ScoreCanvas::_note_name(int p_pitch) {
	const int octave = p_pitch / 12 - 1;
	return kScoreNoteNames[((p_pitch % 12) + 12) % 12] + String::num_int64(octave);
}

int ScoreCanvas::_mode() const {
	return ui ? std::clamp(ui->score_mode, 0, 1) : 0;
}

String ScoreCanvas::_snap_label() const {
	if (snap <= 0.26) {
		return "1/16";
	}
	if (snap <= 0.51) {
		return "1/8";
	}
	return "1/4";
}

double ScoreCanvas::_clip_len() const {
	return have_clip && clip_info.length_beats > 0.1 ? clip_info.length_beats : 4.0;
}

int ScoreCanvas::_pitch_from_step(int p_rel_step, int p_accidental) {
	const int oct = (int)std::floor((double)p_rel_step / 7.0);
	int idx = p_rel_step - oct * 7;
	idx = ((idx % 7) + 7) % 7;
	static const int semis[7] = { 0, 2, 4, 5, 7, 9, 11 };
	return std::clamp(12 * (5 + oct) + semis[idx] + p_accidental, 0, 127);
}

void ScoreCanvas::_step_of_pitch(int p_pitch, int *p_rel_step, int *p_accidental) {
	static const int within[12] = { 0, 0, 1, 1, 2, 3, 3, 4, 4, 5, 5, 6 };
	static const int acc[12] = { 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 0 };
	const int pitch = std::clamp(p_pitch, 0, 127);
	const int octave = pitch / 12 - 1;
	const int pc = pitch % 12;
	const int step = octave * 7 + within[pc];
	if (p_rel_step) {
		*p_rel_step = step - 28; // relative to C4
	}
	if (p_accidental) {
		*p_accidental = acc[pc];
	}
}

// Fit the jianpu row range to the clip's notes: whole octaves, at least two
// octaves tall, at most four (C2..C6). When p_reset is false the range only
// grows, so transposing a note past the top/bottom row keeps it visible
// instead of shifting the grid under the cursor.
void ScoreCanvas::_fit_jp_range(bool p_reset) {
	int lo = 127;
	int hi = -127;
	for (const stage::MidiNote &n : notes) {
		int step = 0;
		_step_of_pitch(n.pitch, &step, nullptr);
		lo = std::min(lo, step);
		hi = std::max(hi, step);
	}
	int bottom = jp_bottom_step;
	int top = jp_top_step;
	if (p_reset) {
		if (notes.empty()) {
			bottom = 0;
			top = 6;
		} else {
			bottom = (int)std::floor((double)lo / 7.0) * 7;
			top = (int)std::floor((double)hi / 7.0) * 7 + 6;
		}
	} else {
		if (lo < bottom) {
			bottom = (int)std::floor((double)lo / 7.0) * 7;
		}
		if (hi > top) {
			top = (int)std::floor((double)hi / 7.0) * 7 + 6;
		}
	}
	if (top - bottom + 1 < 14) {
		if (bottom - 7 >= -14) {
			bottom -= 7;
		} else {
			top += 7;
		}
	}
	bottom = std::max(bottom, -14);
	top = std::min(top, 14);
	jp_bottom_step = bottom;
	jp_top_step = top;
}

void ScoreCanvas::_layout() {
	const Size2 size = get_size();
	header_h = 52.0f;
	paper = Rect2(12.0f, header_h + 8.0f, std::max(50.0f, size.x - 24.0f), std::max(50.0f, size.y - header_h - 34.0f));
	step_h = 9.5f;
	staff_space = 19.0f;
	const double len = _clip_len();
	if (_mode() == 0) {
		const bool first = (loaded_clip != jp_view_clip);
		jp_view_clip = loaded_clip;
		_fit_jp_range(first);
		jp_x0 = paper.position.x + 76.0f;
		jp_x1 = paper.position.x + paper.size.x - 16.0f;
		jp_y0 = paper.position.y + 56.0f;
		jp_row_h = std::max(12.0f, (paper.size.y - 66.0f) / (float)(jp_top_step - jp_bottom_step + 1));
		grid_x0 = jp_x0;
		grid_x1 = jp_x1;
		px_per_beat = (grid_x1 - grid_x0) / (float)std::max(0.1, len);
	} else {
		staff_cy = paper.position.y + paper.size.y * 0.47f;
		staff_x0 = paper.position.x + 114.0f;
		staff_x1 = paper.position.x + paper.size.x - 26.0f;
		grid_x0 = staff_x0;
		grid_x1 = staff_x1;
		px_per_beat = (grid_x1 - grid_x0) / (float)std::max(0.1, len);
	}
}

float ScoreCanvas::_x_of_beat(double p_beat) const {
	return grid_x0 + (float)(p_beat * (double)px_per_beat);
}

double ScoreCanvas::_beat_of_x(float p_x) const {
	return (double)(p_x - grid_x0) / (double)std::max(1.0f, px_per_beat);
}

double ScoreCanvas::_snap_time(double p_time, bool p_round) const {
	const double s = snap > 0.01 ? snap : 0.25;
	const double v = p_round ? std::round(p_time / s) * s : std::floor(p_time / s) * s;
	return std::max(0.0, v);
}

float ScoreCanvas::_staff_y_of_step(int p_rel_step) const {
	return staff_cy - (float)(p_rel_step - 6) * step_h;
}

int ScoreCanvas::_staff_step_at_y(float p_y) const {
	const int step = (int)std::llround((staff_cy - p_y) / step_h) + 6;
	return std::clamp(step, -5, 16);
}

float ScoreCanvas::_jp_y_of_step(int p_rel_step) const {
	return jp_y0 + (float)(jp_top_step - p_rel_step) * jp_row_h + jp_row_h * 0.5f;
}

int ScoreCanvas::_jp_step_at_y(float p_y) const {
	const int row = (int)std::floor((p_y - jp_y0) / std::max(1.0f, jp_row_h));
	const int step = jp_top_step - row;
	return std::clamp(step, jp_bottom_step, jp_top_step);
}

Rect2 ScoreCanvas::_jp_note_rect(int p_index) const {
	const stage::MidiNote &n = notes[(size_t)p_index];
	int step = 0;
	int acc = 0;
	_step_of_pitch(n.pitch, &step, &acc);
	if (step < jp_bottom_step || step > jp_top_step) {
		return Rect2(-10000.0f, -10000.0f, 0.0f, 0.0f);
	}
	const float y = jp_y0 + (float)(jp_top_step - step) * jp_row_h;
	const float x = _x_of_beat(n.start_beats);
	const float w = std::max(28.0f, (float)(n.length_beats * (double)px_per_beat) - 2.0f);
	return Rect2(x, y + 1.0f, w, jp_row_h - 2.0f);
}

Rect2 ScoreCanvas::_staff_note_hit_rect(int p_index) const {
	const stage::MidiNote &n = notes[(size_t)p_index];
	int step = 0;
	int acc = 0;
	_step_of_pitch(n.pitch, &step, &acc);
	const float x = _x_of_beat(n.start_beats);
	const float y = _staff_y_of_step(step);
	return Rect2(x - 11.0f, y - 10.0f, 22.0f, 20.0f);
}

int ScoreCanvas::_note_at(const Vector2 &p_pos) const {
	for (int i = (int)notes.size() - 1; i >= 0; --i) {
		if (_mode() == 0) {
			const Rect2 r = _jp_note_rect(i);
			if (r.size.x > 0.0f && p_pos.x >= r.position.x - 3.0f && p_pos.x <= r.position.x + std::max(r.size.x, 10.0f) && p_pos.y >= r.position.y && p_pos.y <= r.position.y + r.size.y) {
				return i;
			}
		} else {
			const Rect2 r = _staff_note_hit_rect(i);
			if (r.has_point(p_pos)) {
				return i;
			}
			// also allow grabbing the notehead slightly wider
			if (std::abs(p_pos.x - (r.position.x + 11.0f)) <= 14.0f && std::abs(p_pos.y - (r.position.y + 10.0f)) <= 12.0f) {
				return i;
			}
		}
	}
	return -1;
}

void ScoreCanvas::_sync_clip() {
	if (!engine) {
		return;
	}
	const int cid = ui ? ui->selected_clip : -1;
	const uint64_t rev = engine->clip_revision();
	const bool dragging = drag.note >= 0;
	const bool clip_changed = (cid != loaded_clip);
	if (clip_changed) {
		_cancel_interaction();
		selected_note = -1;
		loaded_clip = cid;
		loaded_revision = 0;
	}
	if (!clip_changed && !dragging && loaded_revision == rev) {
		return;
	}
	if (!clip_changed && dragging) {
		return;
	}
	have_clip = false;
	stage::ClipInfo ci;
	if (cid >= 0 && engine->clip_info(cid, &ci) && ci.type == stage::ClipType::Midi) {
		have_clip = true;
		clip_info = ci;
		const int n = engine->clip_notes(cid, nullptr, 0);
		notes.clear();
		if (n > 0) {
			notes.resize((size_t)n);
			const int got = engine->clip_notes(cid, notes.data(), n);
			if (got >= 0 && got < n) {
				notes.resize((size_t)got);
			}
		}
		if (selected_note >= (int)notes.size()) {
			selected_note = -1;
		}
	} else {
		notes.clear();
		selected_note = -1;
	}
	loaded_clip = cid;
	loaded_revision = rev;
}

void ScoreCanvas::_commit() {
	if (!engine || !have_clip || loaded_clip < 0) {
		return;
	}
	engine->replace_clip_notes(loaded_clip, notes.empty() ? nullptr : notes.data(), (int)notes.size());
	loaded_revision = engine->clip_revision();
}

void ScoreCanvas::_cancel_interaction() {
	if (drag.note >= 0 && drag.preview_pitch >= 0 && have_clip) {
		engine->preview_note_off(clip_info.track, drag.preview_pitch);
	}
	drag = DragState{};
}

void ScoreCanvas::_cycle_clip(int p_dir) {
	if (!engine || !ui) {
		return;
	}
	std::vector<int> ids;
	for (int s = 0; s < engine->scene_count(); ++s) {
		for (int t = 0; t < engine->track_count(); ++t) {
			const int cid = engine->clip_id_at(t, s);
			stage::ClipInfo ci;
			if (cid >= 0 && engine->clip_info(cid, &ci) && ci.type == stage::ClipType::Midi) {
				ids.push_back(cid);
			}
		}
	}
	if (ids.empty()) {
		return;
	}
	int cur = -1;
	for (int i = 0; i < (int)ids.size(); ++i) {
		if (ids[(size_t)i] == ui->selected_clip) {
			cur = i;
			break;
		}
	}
	int next = 0;
	if (cur >= 0) {
		next = (cur + p_dir + (int)ids.size()) % (int)ids.size();
	} else {
		next = p_dir > 0 ? 0 : (int)ids.size() - 1;
	}
	stage::ClipInfo ci;
	if (engine->clip_info(ids[(size_t)next], &ci)) {
		ui->selected_clip = ci.id;
		ui->selected_track = ci.track;
	}
}

void ScoreCanvas::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_READY: {
			set_process(true);
			set_focus_mode(FOCUS_ALL);
			queue_redraw();
		} break;
		case NOTIFICATION_PROCESS: {
			if (is_visible_in_tree()) {
				if (engine) {
					_sync_clip();
				}
				queue_redraw();
			}
		} break;
		case NOTIFICATION_RESIZED: {
			queue_redraw();
		} break;
		case NOTIFICATION_FOCUS_EXIT:
		case NOTIFICATION_APPLICATION_FOCUS_OUT: {
			_cancel_interaction();
		} break;
		case NOTIFICATION_DRAW: {
			_sync_clip();
			_draw_ui();
		} break;
		default:
			break;
	}
}

void ScoreCanvas::_perform_header(int p_action) {
	switch (p_action) {
		case A_MODE_JIANPU:
			if (ui) {
				_cancel_interaction();
				ui->score_mode = 0;
			}
			break;
		case A_MODE_STAFF:
			if (ui) {
				_cancel_interaction();
				ui->score_mode = 1;
			}
			break;
		case A_SNAP:
			snap = snap <= 0.26 ? 0.5 : (snap <= 0.51 ? 1.0 : 0.25);
			break;
		case A_SHARP:
			sharp_new = !sharp_new;
			break;
		case A_PREV_CLIP:
			_cycle_clip(-1);
			break;
		case A_NEXT_CLIP:
			_cycle_clip(1);
			break;
		default:
			break;
	}
}

void ScoreCanvas::_on_mouse_down(const Vector2 &p_pos, bool p_right) {
	if (!engine) {
		return;
	}
	_sync_clip();
	_layout();
	if (p_pos.y < header_h) {
		if (!p_right) {
			const HitRegion *h = find_hit(hits, p_pos);
			if (h) {
				_perform_header(h->action);
			}
		}
		return;
	}
	if (!have_clip) {
		return;
	}
	if (drag.note >= 0) {
		_on_mouse_up();
	}
	if (p_right) {
		const int hit = _note_at(p_pos);
		if (hit >= 0) {
			notes.erase(notes.begin() + hit);
			selected_note = -1;
			_commit();
		}
		return;
	}
	const int hit = _note_at(p_pos);
	const double len_total = _clip_len();
	if (hit >= 0) {
		selected_note = hit;
		const stage::MidiNote &n = notes[(size_t)hit];
		int step = 0;
		int acc = 0;
		_step_of_pitch(n.pitch, &step, &acc);
		drag.note = hit;
		drag.mode = DRAG_MOVE;
		drag.grab_offset = _beat_of_x(p_pos.x) - n.start_beats;
		drag.orig_accidental = acc;
		drag.changed = false;
		drag.preview_pitch = n.pitch;
		if (_mode() == 0) {
			const Rect2 r = _jp_note_rect(hit);
			if (p_pos.x >= r.position.x + r.size.x - 6.0f) {
				drag.mode = DRAG_RESIZE;
				drag.grab_offset = 0.0;
			}
		}
		engine->preview_note_on(clip_info.track, n.pitch, 0.85f);
		return;
	}

	// Empty spot: create a note at the snapped time and the clicked staff/degree position.
	double start = 0.0;
	int step = 0;
	bool in_grid = false;
	if (_mode() == 0) {
		if (p_pos.x >= jp_x0 - 2.0f && p_pos.x <= jp_x1 + 2.0f && p_pos.y >= jp_y0 && p_pos.y <= jp_y0 + (float)(jp_top_step - jp_bottom_step + 1) * jp_row_h) {
			in_grid = true;
			step = _jp_step_at_y(p_pos.y);
			start = _snap_time(_beat_of_x(p_pos.x), false);
		}
	} else {
		const float top = staff_cy - 11.5f * step_h;
		const float bottom = staff_cy + 11.5f * step_h;
		if (p_pos.x >= staff_x0 - 8.0f && p_pos.x <= staff_x1 + 4.0f && p_pos.y >= top && p_pos.y <= bottom) {
			in_grid = true;
			step = _staff_step_at_y(p_pos.y);
			start = _snap_time(_beat_of_x(p_pos.x), false);
		}
	}
	if (!in_grid) {
		return;
	}
	if (start >= len_total) {
		start = std::max(0.0, len_total - snap);
	}
	double length = std::max(snap, 0.5);
	if (start + length > len_total) {
		length = std::max(snap, len_total - start);
	}
	stage::MidiNote n;
	n.start_beats = start;
	n.length_beats = length;
	n.pitch = _pitch_from_step(step, sharp_new ? 1 : 0);
	n.velocity = 0.8f;
	notes.push_back(n);
	selected_note = (int)notes.size() - 1;
	drag.note = selected_note;
	drag.mode = DRAG_MOVE;
	drag.grab_offset = _beat_of_x(p_pos.x) - start;
	drag.orig_accidental = sharp_new ? 1 : 0;
	drag.changed = false;
	drag.preview_pitch = n.pitch;
	_commit();
	engine->preview_note_on(clip_info.track, n.pitch, 0.85f);
}

void ScoreCanvas::_on_mouse_up() {
	if (drag.note >= 0) {
		if (drag.changed) {
			_commit();
		}
		if (drag.preview_pitch >= 0 && have_clip) {
			engine->preview_note_off(clip_info.track, drag.preview_pitch);
		}
		drag = DragState{};
	}
}

void ScoreCanvas::_on_mouse_motion(const Vector2 &p_pos) {
	if (!have_clip || drag.note < 0 || drag.note >= (int)notes.size()) {
		return;
	}
	stage::MidiNote &n = notes[(size_t)drag.note];
	const double len_total = _clip_len();
	if (drag.mode == DRAG_MOVE) {
		double ns = _snap_time(_beat_of_x(p_pos.x) - drag.grab_offset, true);
		ns = std::clamp(ns, 0.0, std::max(0.0, len_total - n.length_beats));
		int step = 0;
		if (_mode() == 0) {
			step = _jp_step_at_y(std::clamp(p_pos.y, jp_y0, jp_y0 + (float)(jp_top_step - jp_bottom_step + 1) * jp_row_h - 0.5f));
		} else {
			step = _staff_step_at_y(std::clamp(p_pos.y, staff_cy - 11.0f * step_h, staff_cy + 11.0f * step_h));
		}
		const int np = _pitch_from_step(step, drag.orig_accidental);
		bool changed = false;
		if (std::abs(ns - n.start_beats) > 1e-9) {
			n.start_beats = ns;
			changed = true;
		}
		if (np != n.pitch) {
			if (drag.preview_pitch >= 0) {
				engine->preview_note_off(clip_info.track, drag.preview_pitch);
			}
			n.pitch = np;
			drag.preview_pitch = np;
			engine->preview_note_on(clip_info.track, np, 0.85f);
			changed = true;
		}
		if (changed) {
			drag.changed = true;
		}
	} else if (drag.mode == DRAG_RESIZE) {
		const double end = _snap_time(_beat_of_x(p_pos.x), true);
		const double nl = std::clamp(end - n.start_beats, snap, std::max(snap, len_total - n.start_beats));
		if (std::abs(nl - n.length_beats) > 1e-9) {
			n.length_beats = nl;
			drag.changed = true;
		}
	}
}

void ScoreCanvas::_delete_selected() {
	if (!have_clip || selected_note < 0 || selected_note >= (int)notes.size()) {
		return;
	}
	if (drag.note == selected_note) {
		_cancel_interaction();
	}
	notes.erase(notes.begin() + selected_note);
	selected_note = -1;
	_commit();
}

void ScoreCanvas::_transpose_selected(int p_semitones) {
	if (!have_clip || selected_note < 0 || selected_note >= (int)notes.size()) {
		return;
	}
	stage::MidiNote &n = notes[(size_t)selected_note];
	const int np = std::clamp(n.pitch + p_semitones, 0, 127);
	if (np != n.pitch) {
		n.pitch = np;
		_commit();
	}
}

void ScoreCanvas::_nudge_selected(double p_delta_beats) {
	if (!have_clip || selected_note < 0 || selected_note >= (int)notes.size()) {
		return;
	}
	stage::MidiNote &n = notes[(size_t)selected_note];
	const double len_total = _clip_len();
	const double ns = std::clamp(n.start_beats + p_delta_beats, 0.0, std::max(0.0, len_total - n.length_beats));
	if (std::abs(ns - n.start_beats) > 1e-9) {
		n.start_beats = ns;
		_commit();
	}
}

void ScoreCanvas::_resize_selected(double p_delta_beats) {
	if (!have_clip || selected_note < 0 || selected_note >= (int)notes.size()) {
		return;
	}
	stage::MidiNote &n = notes[(size_t)selected_note];
	const double len_total = _clip_len();
	const double nl = std::clamp(n.length_beats + p_delta_beats, snap, std::max(snap, len_total - n.start_beats));
	if (std::abs(nl - n.length_beats) > 1e-9) {
		n.length_beats = nl;
		_commit();
	}
}

void ScoreCanvas::gui_input(const Ref<InputEvent> &p_event) {
	if (!engine) {
		return;
	}
	Ref<InputEventKey> key = p_event;
	if (key.is_valid()) {
		if (!key->is_pressed() || key->is_echo()) {
			return;
		}
		switch (key->get_keycode()) {
			case Key::F12:
				save_viewport_shot(this, "score");
				accept_event();
				return;
			case Key::ESCAPE:
				_cancel_interaction();
				accept_event();
				return;
			case Key::SPACE:
				engine->toggle_play();
				accept_event();
				return;
			case Key::KEY_DELETE:
			case Key::BACKSPACE:
				_delete_selected();
				accept_event();
				return;
			case Key::UP:
				_transpose_selected(1);
				accept_event();
				return;
			case Key::DOWN:
				_transpose_selected(-1);
				accept_event();
				return;
			case Key::LEFT:
				if (key->is_shift_pressed()) {
					_resize_selected(-snap);
				} else {
					_nudge_selected(-snap);
				}
				accept_event();
				return;
			case Key::RIGHT:
				if (key->is_shift_pressed()) {
					_resize_selected(snap);
				} else {
					_nudge_selected(snap);
				}
				accept_event();
				return;
			default:
				break;
		}
		return;
	}
	Ref<InputEventMouseButton> mb = p_event;
	if (mb.is_valid()) {
		const int bi = (int)mb->get_button_index();
		if (bi == (int)MouseButton::WHEEL_UP || bi == (int)MouseButton::WHEEL_DOWN) {
			accept_event();
			return;
		}
		if (bi == (int)MouseButton::LEFT) {
			if (mb->is_pressed()) {
				grab_focus();
				_on_mouse_down(mb->get_position(), false);
			} else {
				_on_mouse_up();
			}
			accept_event();
		} else if (bi == (int)MouseButton::RIGHT && mb->is_pressed()) {
			_on_mouse_down(mb->get_position(), true);
			accept_event();
		}
		return;
	}
	Ref<InputEventMouseMotion> mm = p_event;
	if (mm.is_valid() && drag.note >= 0) {
		_on_mouse_motion(mm->get_position());
		accept_event();
	}
}

// ============================================================================
// Drawing
// ============================================================================

void ScoreCanvas::_draw_digit_with_dots(Control *p_canvas, const Ref<Font> &p_font, float p_cx, float p_baseline, const String &p_text, int p_octave, int p_font_size, const Color &p_color) {
	const float tw = p_font->get_string_size(p_text, HORIZONTAL_ALIGNMENT_LEFT, -1, p_font_size).x;
	p_canvas->draw_string(p_font, Vector2(p_cx - tw * 0.5f, p_baseline), p_text, HORIZONTAL_ALIGNMENT_LEFT, -1, p_font_size, p_color);
	const int dots = std::min(3, std::abs(p_octave));
	for (int k = 0; k < dots; ++k) {
		float dy;
		if (p_octave > 0) {
			dy = p_baseline - (float)p_font_size * 0.92f - 2.5f - (float)k * 4.5f;
		} else {
			dy = p_baseline + 3.0f + (float)k * 4.5f;
		}
		p_canvas->draw_circle(Vector2(p_cx, dy), 1.9f, p_color);
	}
}

void ScoreCanvas::_draw_treble_clef(const Vector2 &p_pos, float p_s, const Color &p_color) {
	const float lw = 2.3f;
	Vector<Vector2> spine;
	spine.push_back(p_pos + Vector2(0.0f, -3.4f * p_s));
	spine.push_back(p_pos + Vector2(0.16f * p_s, -2.0f * p_s));
	spine.push_back(p_pos + Vector2(0.05f * p_s, -0.4f * p_s));
	spine.push_back(p_pos + Vector2(-0.10f * p_s, 1.2f * p_s));
	spine.push_back(p_pos + Vector2(0.10f * p_s, 2.4f * p_s));
	spine.push_back(p_pos + Vector2(0.42f * p_s, 3.05f * p_s));
	draw_polyline(spine, p_color, lw, true);
	draw_arc(p_pos + Vector2(0.33f * p_s, -2.35f * p_s), 0.5f * p_s, 2.3f, 5.7f, 18, p_color, lw, true);
	draw_arc(p_pos + Vector2(0.05f * p_s, -0.1f * p_s), 0.82f * p_s, 0.4f, 5.9f, 28, p_color, lw, true);
	draw_arc(p_pos + Vector2(-0.12f * p_s, 0.15f * p_s), 0.38f * p_s, 1.2f, 5.4f, 20, p_color, lw * 0.9f, true);
	draw_arc(p_pos + Vector2(-0.05f * p_s, 3.0f * p_s), 0.45f * p_s, 0.1f, 2.6f, 16, p_color, lw, true);
}

void ScoreCanvas::_draw_playhead(const Color &p_color) {
	if (!have_clip || !engine) {
		return;
	}
	const stage::Telemetry tm = engine->telemetry();
	if (tm.tracks[clip_info.track].playing_clip != loaded_clip) {
		return;
	}
	const double len = _clip_len();
	double phase = std::fmod(tm.tracks[clip_info.track].clip_phase_beats, len);
	if (phase < 0.0) {
		phase += len;
	}
	const float px = _x_of_beat(phase);
	if (_mode() == 0) {
		if (px < jp_x0 - 0.5f || px > jp_x1 + 0.5f) {
			return;
		}
		draw_line(Vector2(px, jp_y0), Vector2(px, jp_y0 + (float)(jp_top_step - jp_bottom_step + 1) * jp_row_h), p_color, 2.0f);
	} else {
		if (px < staff_x0 - 0.5f || px > staff_x1 + 0.5f) {
			return;
		}
		draw_line(Vector2(px, _staff_y_of_step(11) - 4.0f), Vector2(px, _staff_y_of_step(1) + 4.0f), p_color, 2.0f);
	}
}

void ScoreCanvas::_draw_ui() {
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
	_layout();
	_draw_header(font);
	if (!have_clip) {
		draw_string(font, Vector2(size.x * 0.5f - 250.0f, size.y * 0.46f), "No MIDI clip selected.", HORIZONTAL_ALIGNMENT_CENTER, 500.0f, 18, col_dim);
		draw_string(font, Vector2(size.x * 0.5f - 250.0f, size.y * 0.46f + 28.0f), "Click a MIDI clip cell in the main window, or use < > above to cycle through clips.", HORIZONTAL_ALIGNMENT_CENTER, 500.0f, 11, col_dim);
		return;
	}
	draw_rect(paper, col_paper);
	draw_rect(Rect2(paper.position.x + 3.0f, paper.position.y + 3.0f, paper.size.x, paper.size.y), Color(0.0f, 0.0f, 0.0f, 0.25f), false, 2.0f);
	draw_rect(paper, Color(0.25f, 0.22f, 0.2f, 0.55f), false, 1.0f);
	if (_mode() == 0) {
		_draw_jianpu(font);
	} else {
		_draw_staff(font);
	}
	const String hint = _mode() == 0 ? String("Click a cell to add a note | drag to move, drag box right edge to resize | right-click deletes | Up/Down transpose, Left/Right nudge, Shift+Left/Right duration | Space play/pause | F12 screenshot")
									: String("Click the staff to add a note (# toggle adds a sharp) | drag noteheads to move | right-click deletes | Up/Down transpose, Left/Right nudge, Shift+Left/Right duration | Space play/pause | F12 screenshot");
	draw_string(font, Vector2(12.0f, size.y - 8.0f), clip_text(font, hint, 9, size.x - 24.0f), HORIZONTAL_ALIGNMENT_LEFT, -1, 9, col_dim);
}

void ScoreCanvas::_draw_header(const Ref<Font> &p_font) {
	const float w = get_size().x;
	draw_rect(Rect2(0.0f, 0.0f, w, header_h), col_panel);
	draw_line(Vector2(0.0f, header_h), Vector2(w, header_h), col_border, 1.0f);
	draw_string(p_font, Vector2(18.0f, 29.0f), "SCORE", HORIZONTAL_ALIGNMENT_LEFT, -1, 18, col_text);
	draw_string(p_font, Vector2(18.0f, 44.0f), "jianpu / staff editor", HORIZONTAL_ALIGNMENT_LEFT, -1, 9, col_dim);

	const float rx = w - 14.0f;
	const Rect2 r_next(rx - 28.0f, 12.0f, 28.0f, 28.0f);
	const Rect2 r_prev(r_next.position.x - 4.0f - 28.0f, 12.0f, 28.0f, 28.0f);
	const Rect2 r_snap(r_prev.position.x - 10.0f - 104.0f, 12.0f, 104.0f, 28.0f);
	const Rect2 r_staff(r_snap.position.x - 8.0f - 72.0f, 12.0f, 72.0f, 28.0f);
	const Rect2 r_jianpu(r_staff.position.x - 4.0f - 72.0f, 12.0f, 72.0f, 28.0f);
	const Rect2 r_sharp(r_jianpu.position.x - 8.0f - 34.0f, 12.0f, 34.0f, 28.0f);

	draw_button(this, p_font, r_prev, "<", false, 14);
	stage_ui::add_hit(hits, r_prev, A_PREV_CLIP);
	draw_button(this, p_font, r_next, ">", false, 14);
	stage_ui::add_hit(hits, r_next, A_NEXT_CLIP);
	draw_button(this, p_font, r_snap, "SNAP " + _snap_label(), snap <= 0.26, 11, col_accent);
	stage_ui::add_hit(hits, r_snap, A_SNAP);
	draw_button(this, p_font, r_jianpu, "JIANPU", _mode() == 0, 11, col_accent);
	stage_ui::add_hit(hits, r_jianpu, A_MODE_JIANPU);
	draw_button(this, p_font, r_staff, "STAFF", _mode() == 1, 11, col_accent);
	stage_ui::add_hit(hits, r_staff, A_MODE_STAFF);
	draw_button(this, p_font, r_sharp, "#", sharp_new, 13, col_warn);
	stage_ui::add_hit(hits, r_sharp, A_SHARP);

	const float info_x = 150.0f;
	const float info_w = std::max(0.0f, r_sharp.position.x - 12.0f - info_x);
	if (have_clip) {
		stage::SceneInfo si;
		String scene_name = engine->scene_info(clip_info.scene, &si) ? String::utf8(si.name) : String("Scene");
		String info = "TRACK " + String::num_int64(clip_info.track + 1) + "  /  " + scene_name + "  /  " + String::utf8(clip_info.name) + "   -   " + String::num_int64((int)notes.size()) + " notes";
		if (selected_note >= 0 && selected_note < (int)notes.size()) {
			const stage::MidiNote &n = notes[(size_t)selected_note];
			info += "   |   sel " + _note_name(n.pitch) + " @ " + format_number(n.start_beats, 2) + " len " + format_number(n.length_beats, 2);
		}
		draw_string(p_font, Vector2(info_x, 32.0f), clip_text(p_font, info, 12, info_w), HORIZONTAL_ALIGNMENT_LEFT, -1, 12, col_text);
	} else {
		draw_string(p_font, Vector2(info_x, 32.0f), clip_text(p_font, "No MIDI clip selected", 12, info_w), HORIZONTAL_ALIGNMENT_LEFT, -1, 12, col_dim);
	}
}

void ScoreCanvas::_draw_jianpu(const Ref<Font> &p_font) {
	const Color ink(0.09f, 0.09f, 0.12f);
	const int rows = jp_top_step - jp_bottom_step + 1; // 22
	const float grid_right = paper.position.x + paper.size.x - 16.0f;

	draw_string(p_font, Vector2(paper.position.x + 18.0f, paper.position.y + 24.0f), "JIANPU  -  numbered notation  -  1 = C", HORIZONTAL_ALIGNMENT_LEFT, -1, 13, ink);
	draw_string(p_font, Vector2(paper.position.x + 18.0f, paper.position.y + 40.0f), "rows are degrees 1-7 with octave dots (dot above = higher octave, below = lower); columns are time", HORIZONTAL_ALIGNMENT_LEFT, -1, 9, Color(0.32f, 0.31f, 0.3f));

	const float label_x = paper.position.x + 34.0f;
	const float col_x = paper.position.x + 62.0f;
	// Rows + degree labels.
	for (int row = 0; row < rows; ++row) {
		const int step = jp_top_step - row;
		const float y = jp_y0 + row * jp_row_h;
		const int oct = (int)std::floor((double)step / 7.0);
		const int idx = step - oct * 7;
		Color row_fill = (idx == 0) ? Color(0.80f, 0.76f, 0.66f, 0.55f) : Color(0.0f, 0.0f, 0.0f, 0.022f);
		draw_rect(Rect2(col_x, y, grid_right - col_x, jp_row_h), row_fill);
		if (idx == 6) {
			draw_line(Vector2(col_x, y + jp_row_h), Vector2(grid_right, y + jp_row_h), Color(ink.r, ink.g, ink.b, 0.45f), 1.4f);
		} else {
			draw_line(Vector2(col_x, y + jp_row_h), Vector2(grid_right, y + jp_row_h), Color(ink.r, ink.g, ink.b, 0.10f), 1.0f);
		}
		const Color lc = (idx == 0) ? ink : Color(ink.r, ink.g, ink.b, 0.72f);
		const int lfs = (int)std::min(17.0f, jp_row_h * 0.66f + 4.0f);
		_draw_digit_with_dots(this, p_font, label_x, y + jp_row_h * 0.5f + (float)lfs * 0.34f, String::num_int64(idx + 1), oct, lfs, lc);
	}
	draw_line(Vector2(col_x, jp_y0), Vector2(col_x, jp_y0 + rows * jp_row_h), Color(ink.r, ink.g, ink.b, 0.35f), 1.0f);

	// Time grid (bar / beat / snap lines).
	const double s = snap > 0.01 ? snap : 0.25;
	const double len = _clip_len();
	const int steps = std::max(1, (int)std::llround(len / s));
	for (int i = 0; i <= steps; ++i) {
		const double beat = (double)i * s;
		const float x = _x_of_beat(beat);
		if (x > jp_x1 + 0.5f) {
			break;
		}
		const double bar_rem = std::fmod(beat + 1e-6, 4.0);
		const double beat_rem = std::fmod(beat + 1e-6, 1.0);
		const bool is_bar = bar_rem < 1e-3 || bar_rem > 4.0 - 1e-3;
		const bool is_beat = beat_rem < 1e-3 || beat_rem > 1.0 - 1e-3;
		Color lc = Color(ink.r, ink.g, ink.b, 0.08f);
		float lw = 1.0f;
		if (is_bar) {
			lc = Color(ink.r, ink.g, ink.b, 0.55f);
			lw = 1.8f;
		} else if (is_beat) {
			lc = Color(ink.r, ink.g, ink.b, 0.26f);
		}
		draw_line(Vector2(x, jp_y0), Vector2(x, jp_y0 + rows * jp_row_h), lc, lw);
		if (is_bar && beat > 0.5) {
			draw_string(p_font, Vector2(x + 4.0f, jp_y0 - 6.0f), "bar " + String::num_int64((int)std::llround(beat / 4.0) + 1), HORIZONTAL_ALIGNMENT_LEFT, -1, 8, Color(ink.r, ink.g, ink.b, 0.55f));
		}
	}

	// Notes as numbered notation cells.
	for (int i = 0; i < (int)notes.size(); ++i) {
		const stage::MidiNote &n = notes[(size_t)i];
		int step = 0;
		int acc = 0;
		_step_of_pitch(n.pitch, &step, &acc);
		if (step < jp_bottom_step || step > jp_top_step) {
			continue;
		}
		const Rect2 r = _jp_note_rect(i);
		const int oct = (int)std::floor((double)step / 7.0);
		const int idx = step - oct * 7;
		const int degree = idx + 1;
		const bool sel = (i == selected_note);
		const Color tc = track_color(clip_info.track);
		Color fill = tc;
		fill.a = sel ? 0.60f : 0.30f;
		draw_rect(r, fill);
		draw_rect(r, sel ? ink : Color(tc.r * 0.4f, tc.g * 0.4f, tc.b * 0.4f, 0.95f), false, sel ? 2.2f : 1.2f);
		const int fs = (int)std::clamp(r.size.y * 0.72f + 3.0f, 11.0f, 18.0f);
		float cx = r.position.x + (acc != 0 ? 17.0f : 12.0f);
		if (r.size.x >= 56.0f) {
			cx = r.position.x + (acc != 0 ? 22.0f : 15.0f);
		}
		const float baseline = r.position.y + r.size.y * 0.5f + (float)fs * 0.34f;
		if (acc != 0) {
			draw_string(p_font, Vector2(r.position.x + 4.0f, baseline - 1.0f), "#", HORIZONTAL_ALIGNMENT_LEFT, -1, std::max(9, fs - 3), ink);
		}
		_draw_digit_with_dots(this, p_font, cx, baseline, String::num_int64(degree), oct, fs, ink);

		const double nlen = n.length_beats;
		if (nlen < 0.95) {
			draw_line(Vector2(cx - 5.0f, baseline + 4.0f), Vector2(cx + 5.0f, baseline + 4.0f), ink, 1.5f);
			if (nlen < 0.40) {
				draw_line(Vector2(cx - 5.0f, baseline + 7.0f), Vector2(cx + 5.0f, baseline + 7.0f), ink, 1.5f);
			}
		} else {
			const int dashes = std::clamp((int)std::floor(nlen + 1e-6) - 1, 0, 3);
			for (int k = 0; k < dashes; ++k) {
				const float dx = cx + 11.0f + (float)k * 9.0f;
				if (dx + 4.0f < r.position.x + r.size.x + 14.0f) {
					draw_line(Vector2(dx, baseline - (float)fs * 0.22f), Vector2(dx + 5.0f, baseline - (float)fs * 0.22f), ink, 1.8f);
				}
			}
		}
	}
	_draw_playhead(Color(0.82f, 0.2f, 0.24f));
}

void ScoreCanvas::_draw_staff(const Ref<Font> &p_font) {
	const Color ink(0.09f, 0.09f, 0.12f);
	const Color ink_soft(ink.r, ink.g, ink.b, 0.6f);
	draw_string(p_font, Vector2(paper.position.x + 16.0f, paper.position.y + 20.0f), "STAFF  -  treble clef  -  C major (black keys are drawn with #)", HORIZONTAL_ALIGNMENT_LEFT, -1, 12, ink);
	// Staff lines.
	for (int ls = 2; ls <= 10; ls += 2) {
		const float y = _staff_y_of_step(ls);
		draw_line(Vector2(paper.position.x + 16.0f, y), Vector2(staff_x1, y), ink, 1.25f);
	}
	// Clef and time signature.
	_draw_treble_clef(Vector2(paper.position.x + 56.0f, staff_cy), staff_space, ink);
	const float ts_x = paper.position.x + 90.0f;
	draw_string(p_font, Vector2(ts_x - 12.0f, _staff_y_of_step(8) + 7.0f), "4", HORIZONTAL_ALIGNMENT_CENTER, 24.0f, 18, ink);
	draw_string(p_font, Vector2(ts_x - 12.0f, _staff_y_of_step(4) + 7.0f), "4", HORIZONTAL_ALIGNMENT_CENTER, 24.0f, 18, ink);

	// Barlines.
	const int measures = std::max(1, (int)std::ceil(_clip_len() / 4.0 - 1e-6));
	const float bar_top = _staff_y_of_step(10);
	const float bar_bottom = _staff_y_of_step(2);
	for (int m = 1; m <= measures; ++m) {
		float x = _x_of_beat((double)m * 4.0);
		if (x > staff_x1 - 4.0f) {
			break;
		}
		draw_line(Vector2(x, bar_top), Vector2(x, bar_bottom), ink, 1.6f);
	}
	// Final double barline.
	draw_line(Vector2(staff_x1 - 5.0f, bar_top), Vector2(staff_x1 - 5.0f, bar_bottom), ink, 1.3f);
	draw_line(Vector2(staff_x1, bar_top), Vector2(staff_x1, bar_bottom), ink, 2.6f);
	for (int m = 0; m < measures; ++m) {
		const float x = _x_of_beat((double)m * 4.0) + 4.0f;
		draw_string(p_font, Vector2(x, bar_top - 9.0f), "bar " + String::num_int64(m + 1), HORIZONTAL_ALIGNMENT_LEFT, -1, 8, ink_soft);
	}

	// Notes.
	for (int i = 0; i < (int)notes.size(); ++i) {
		const stage::MidiNote &n = notes[(size_t)i];
		int step = 0;
		int acc = 0;
		_step_of_pitch(n.pitch, &step, &acc);
		const float x = _x_of_beat(n.start_beats);
		const float y = _staff_y_of_step(step);
		// Ledger lines.
		if (step <= 0) {
			for (int ls = 0; ls >= step; ls -= 2) {
				const float ly = _staff_y_of_step(ls);
				draw_line(Vector2(x - 13.0f, ly), Vector2(x + 13.0f, ly), ink, 1.25f);
			}
		}
		if (step >= 12) {
			for (int ls = 12; ls <= step; ls += 2) {
				const float ly = _staff_y_of_step(ls);
				draw_line(Vector2(x - 13.0f, ly), Vector2(x + 13.0f, ly), ink, 1.25f);
			}
		}
		const bool sel = (i == selected_note);
		// Stem (before the head so the head sits on top).
		if (step < 6) {
			draw_line(Vector2(x + 6.2f, y - 1.0f), Vector2(x + 6.2f, y - staff_space * 3.1f), ink, 1.5f);
		} else {
			draw_line(Vector2(x - 6.2f, y + 1.0f), Vector2(x - 6.2f, y + staff_space * 3.1f), ink, 1.5f);
		}
		// Notehead (tilted ellipse).
		draw_set_transform(Vector2(x, y), -0.32f, Vector2(1.25f, 0.88f));
		draw_circle(Vector2(), staff_space * 0.37f, ink);
		draw_set_transform(Vector2(), 0.0f, Vector2(1.0f, 1.0f));
		if (acc != 0) {
			draw_string(p_font, Vector2(x - 24.0f, y + 5.0f), "#", HORIZONTAL_ALIGNMENT_LEFT, -1, 15, ink);
		}
		if (sel) {
			draw_arc(Vector2(x, y), staff_space * 0.62f, 0.0f, 6.2831853f, 24, Color(0.92f, 0.28f, 0.22f), 2.2f, true);
		}
	}
	_draw_playhead(Color(0.82f, 0.2f, 0.24f));
}
