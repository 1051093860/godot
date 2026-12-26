#include "piano_roll_canvas.h"

#include "core/input/input_event.h"
#include "scene/resources/font.h"

#include <algorithm>
#include <cmath>

using namespace stage_ui;

namespace {

const String kNoteNames[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };

bool is_black_key(int p_pitch) {
	const int pc = ((p_pitch % 12) + 12) % 12;
	return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
}

} // namespace

PianoRollCanvas::PianoRollCanvas() :
		engine(nullptr), ui(nullptr) {
	set_process(true);
	set_focus_mode(FOCUS_ALL);
	set_mouse_filter(MOUSE_FILTER_STOP);
}

PianoRollCanvas::PianoRollCanvas(stage::Engine *p_engine, StageUiState *p_ui) :
		engine(p_engine), ui(p_ui) {
	set_process(true);
	set_focus_mode(FOCUS_ALL);
	set_mouse_filter(MOUSE_FILTER_STOP);
}

String PianoRollCanvas::_note_name(int p_pitch) {
	const int octave = p_pitch / 12 - 1;
	return kNoteNames[((p_pitch % 12) + 12) % 12] + String::num_int64(octave);
}

String PianoRollCanvas::_snap_label() const {
	if (snap <= 0.26) {
		return "1/16";
	}
	if (snap <= 0.51) {
		return "1/8";
	}
	return "1/4";
}

double PianoRollCanvas::_clip_len() const {
	return have_clip && clip_info.length_beats > 0.1 ? clip_info.length_beats : 4.0;
}

void PianoRollCanvas::_layout() {
	const Size2 size = get_size();
	header_h = 52.0f;
	time_h = 26.0f;
	key_w = 66.0f;
	grid_x0 = key_w;
	grid_y0 = header_h + time_h;
	grid_w = std::max(20.0f, size.x - grid_x0 - 10.0f);
	grid_h = std::max(20.0f, size.y - grid_y0 - 24.0f);
	// Pick a 3-octave pitch window that covers the clip's notes so bass lines
	// and high leads are both visible without scrolling. Default: C3..C6.
	// Recomputed only when the clip changes, so adding a note at the edge of
	// the grid does not shift the view under the cursor.
	if (loaded_clip != pitch_view_clip) {
		pitch_view_clip = loaded_clip;
		min_pitch = 48;
		max_pitch = 84;
		if (!notes.empty()) {
			int lo = 127;
			int hi = 0;
			for (const stage::MidiNote &n : notes) {
				lo = std::min(lo, n.pitch);
				hi = std::max(hi, n.pitch);
			}
			if (hi - lo <= 36) {
				min_pitch = lo - 3;
				max_pitch = min_pitch + 36;
				if (max_pitch < hi + 2) {
					max_pitch = hi + 2;
					min_pitch = max_pitch - 36;
				}
				min_pitch = std::clamp(min_pitch, 12, 127 - 36);
				max_pitch = min_pitch + 36;
			}
		}
	}
	rows = max_pitch - min_pitch + 1;
	row_h = grid_h / (float)rows;
	px_per_beat = grid_w / (float)std::max(0.1, _clip_len());
}

float PianoRollCanvas::_x_of_beat(double p_beat) const {
	return grid_x0 + (float)(p_beat * (double)px_per_beat);
}

double PianoRollCanvas::_beat_of_x(float p_x) const {
	return (double)(p_x - grid_x0) / (double)std::max(1.0f, px_per_beat);
}

float PianoRollCanvas::_y_of_pitch(int p_pitch) const {
	return grid_y0 + (float)(max_pitch - p_pitch) * row_h;
}

int PianoRollCanvas::_pitch_at_y(float p_y) const {
	int row = (int)std::floor((p_y - grid_y0) / std::max(1.0f, row_h));
	row = std::clamp(row, 0, rows - 1);
	return max_pitch - row;
}

Rect2 PianoRollCanvas::_note_rect(int p_index) const {
	const stage::MidiNote &n = notes[(size_t)p_index];
	const float x = _x_of_beat(n.start_beats);
	const float w = std::max(6.0f, (float)(n.length_beats * (double)px_per_beat));
	const float y = _y_of_pitch(n.pitch);
	return Rect2(x, y + 1.0f, w, std::max(4.0f, row_h - 2.0f));
}

int PianoRollCanvas::_note_at(const Vector2 &p_pos) const {
	for (int i = (int)notes.size() - 1; i >= 0; --i) {
		const int pitch = notes[(size_t)i].pitch;
		if (pitch < min_pitch || pitch > max_pitch) {
			continue;
		}
		const Rect2 r = _note_rect(i);
		const float x1 = r.position.x + std::max(r.size.x, 10.0f);
		if (p_pos.x >= r.position.x - 2.0f && p_pos.x <= x1 && p_pos.y >= r.position.y && p_pos.y <= r.position.y + r.size.y) {
			return i;
		}
	}
	return -1;
}

double PianoRollCanvas::_snap_time(double p_time, bool p_round) const {
	const double s = snap > 0.01 ? snap : 0.25;
	const double v = p_round ? std::round(p_time / s) * s : std::floor(p_time / s) * s;
	return std::max(0.0, v);
}

void PianoRollCanvas::_sync_clip() {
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
		// A local drag is in progress; defer any external refresh until it ends.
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

void PianoRollCanvas::_commit() {
	if (!engine || !have_clip || loaded_clip < 0) {
		return;
	}
	engine->replace_clip_notes(loaded_clip, notes.empty() ? nullptr : notes.data(), (int)notes.size());
	loaded_revision = engine->clip_revision();
}

void PianoRollCanvas::_cancel_interaction() {
	if (drag.note >= 0 && drag.preview_pitch >= 0 && have_clip) {
		engine->preview_note_off(clip_info.track, drag.preview_pitch);
	}
	drag = DragState{};
	if (key_preview && key_preview_pitch >= 0 && have_clip) {
		engine->preview_note_off(clip_info.track, key_preview_pitch);
	}
	key_preview = false;
	key_preview_pitch = -1;
}

void PianoRollCanvas::_cycle_clip(int p_dir) {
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

void PianoRollCanvas::_notification(int p_what) {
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

void PianoRollCanvas::_handle_header_click(const Vector2 &p_pos) {
	const HitRegion *h = find_hit(hits, p_pos);
	if (!h) {
		return;
	}
	switch (h->action) {
		case A_SNAP:
			snap = snap <= 0.26 ? 0.5 : (snap <= 0.51 ? 1.0 : 0.25);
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

void PianoRollCanvas::_on_mouse_down(const Vector2 &p_pos, bool p_right) {
	if (!engine) {
		return;
	}
	_sync_clip();
	_layout();
	if (p_pos.y < header_h) {
		if (!p_right) {
			_handle_header_click(p_pos);
		}
		return;
	}
	if (!have_clip) {
		return;
	}
	if (p_pos.x < key_w && p_pos.y >= grid_y0) {
		if (!p_right && drag.note < 0) {
			const int pitch = _pitch_at_y(p_pos.y);
			key_preview = true;
			key_preview_pitch = pitch;
			engine->preview_note_on(clip_info.track, pitch, 0.85f);
		}
		return;
	}
	if (p_pos.x < grid_x0 || p_pos.x > grid_x0 + grid_w || p_pos.y < grid_y0 || p_pos.y > grid_y0 + grid_h) {
		return;
	}
	const int hit = _note_at(p_pos);
	if (p_right) {
		if (hit >= 0) {
			if (hit == drag.note) {
				drag = DragState{};
			}
			notes.erase(notes.begin() + hit);
			selected_note = -1;
			_commit();
		}
		return;
	}
	if (drag.note >= 0) {
		// A previous press without release; finish it first.
		_cancel_interaction();
	}
	if (hit >= 0) {
		selected_note = hit;
		const stage::MidiNote &n = notes[(size_t)hit];
		const Rect2 r = _note_rect(hit);
		drag.note = hit;
		drag.changed = false;
		drag.preview_pitch = n.pitch;
		if (p_pos.x >= r.position.x + r.size.x - 6.0f) {
			drag.mode = DRAG_RESIZE;
			drag.grab_offset = 0.0;
		} else {
			drag.mode = DRAG_MOVE;
			drag.grab_offset = _beat_of_x(p_pos.x) - n.start_beats;
		}
		engine->preview_note_on(clip_info.track, n.pitch, 0.85f);
		return;
	}
	// Empty cell: create a note.
	const double len_total = _clip_len();
	double start = _snap_time(_beat_of_x(p_pos.x), false);
	if (start >= len_total) {
		start = std::max(0.0, len_total - snap);
	}
	double length = std::max(snap, 0.5);
	if (start + length > len_total) {
		length = std::max(snap, len_total - start);
	}
	const int pitch = _pitch_at_y(p_pos.y);
	stage::MidiNote n;
	n.start_beats = start;
	n.length_beats = length;
	n.pitch = pitch;
	n.velocity = 0.8f;
	notes.push_back(n);
	selected_note = (int)notes.size() - 1;
	drag.note = selected_note;
	drag.mode = DRAG_MOVE;
	drag.grab_offset = _beat_of_x(p_pos.x) - start;
	drag.changed = false;
	drag.preview_pitch = pitch;
	_commit();
	engine->preview_note_on(clip_info.track, pitch, 0.85f);
}

void PianoRollCanvas::_on_mouse_up() {
	if (drag.note >= 0) {
		if (drag.changed) {
			_commit();
		}
		if (drag.preview_pitch >= 0 && have_clip) {
			engine->preview_note_off(clip_info.track, drag.preview_pitch);
		}
		drag = DragState{};
	}
	if (key_preview) {
		if (key_preview_pitch >= 0 && have_clip) {
			engine->preview_note_off(clip_info.track, key_preview_pitch);
		}
		key_preview = false;
		key_preview_pitch = -1;
	}
}

void PianoRollCanvas::_on_mouse_motion(const Vector2 &p_pos) {
	if (!have_clip || drag.note < 0 || drag.note >= (int)notes.size()) {
		return;
	}
	stage::MidiNote &n = notes[(size_t)drag.note];
	const double len_total = _clip_len();
	if (drag.mode == DRAG_MOVE) {
		double ns = _snap_time(_beat_of_x(p_pos.x) - drag.grab_offset, true);
		ns = std::clamp(ns, 0.0, std::max(0.0, len_total - n.length_beats));
		const int np = _pitch_at_y(std::clamp(p_pos.y, grid_y0, grid_y0 + grid_h - 0.5f));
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

void PianoRollCanvas::_delete_selected() {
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

void PianoRollCanvas::_transpose_selected(int p_semitones) {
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

void PianoRollCanvas::_nudge_selected(double p_delta_beats) {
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

void PianoRollCanvas::gui_input(const Ref<InputEvent> &p_event) {
	if (!engine) {
		return;
	}
	Ref<InputEventKey> key = p_event;
	if (key.is_valid()) {
		if (!key->is_pressed()) {
			return;
		}
		if (key->is_echo()) {
			return;
		}
		switch (key->get_keycode()) {
			case Key::F12:
				save_viewport_shot(this, "pianoroll");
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
				_nudge_selected(-snap);
				accept_event();
				return;
			case Key::RIGHT:
				_nudge_selected(snap);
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

void PianoRollCanvas::_draw_ui() {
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
	if (have_clip) {
		_draw_body(font);
	} else {
		draw_string(font, Vector2(size.x * 0.5f - 250.0f, size.y * 0.46f), "No MIDI clip selected.", HORIZONTAL_ALIGNMENT_CENTER, 500.0f, 18, col_dim);
		draw_string(font, Vector2(size.x * 0.5f - 250.0f, size.y * 0.46f + 28.0f), "Click a MIDI clip cell in the main window, or use < > above to cycle through clips.", HORIZONTAL_ALIGNMENT_CENTER, 500.0f, 11, col_dim);
	}
}

void PianoRollCanvas::_draw_header(const Ref<Font> &p_font) {
	const float w = get_size().x;
	draw_rect(Rect2(0.0f, 0.0f, w, header_h), col_panel);
	draw_line(Vector2(0.0f, header_h), Vector2(w, header_h), col_border, 1.0f);
	draw_string(p_font, Vector2(18.0f, 29.0f), "PIANO ROLL", HORIZONTAL_ALIGNMENT_LEFT, -1, 18, col_text);
	draw_string(p_font, Vector2(18.0f, 44.0f), "clip note editor", HORIZONTAL_ALIGNMENT_LEFT, -1, 9, col_dim);

	const float rx = w - 14.0f;
	const Rect2 r_next(rx - 28.0f, 12.0f, 28.0f, 28.0f);
	const Rect2 r_prev(r_next.position.x - 4.0f - 28.0f, 12.0f, 28.0f, 28.0f);
	const Rect2 r_snap(r_prev.position.x - 10.0f - 112.0f, 12.0f, 112.0f, 28.0f);
	draw_button(this, p_font, r_prev, "<", false, 14);
	stage_ui::add_hit(hits, r_prev, A_PREV_CLIP);
	draw_button(this, p_font, r_next, ">", false, 14);
	stage_ui::add_hit(hits, r_next, A_NEXT_CLIP);
	draw_button(this, p_font, r_snap, "SNAP " + _snap_label(), snap <= 0.26, 11, col_accent);
	stage_ui::add_hit(hits, r_snap, A_SNAP);

	const float info_x = 160.0f;
	const float info_w = std::max(0.0f, r_snap.position.x - 12.0f - info_x);
	if (have_clip) {
		stage::SceneInfo si;
		String scene_name = engine->scene_info(clip_info.scene, &si) ? String::utf8(si.name) : String("Scene");
		String info = "TRACK " + String::num_int64(clip_info.track + 1) + "  /  " + scene_name + "  /  " + String::utf8(clip_info.name) + "   -   " + String::num_int64((int)notes.size()) + " notes";
		if (selected_note >= 0 && selected_note < (int)notes.size()) {
			const stage::MidiNote &n = notes[(size_t)selected_note];
			info += "   |   sel " + _note_name(n.pitch) + " @ " + format_number(n.start_beats, 2);
		}
		draw_string(p_font, Vector2(info_x, 32.0f), clip_text(p_font, info, 12, info_w), HORIZONTAL_ALIGNMENT_LEFT, -1, 12, col_text);
	} else {
		draw_string(p_font, Vector2(info_x, 32.0f), clip_text(p_font, "No MIDI clip selected", 12, info_w), HORIZONTAL_ALIGNMENT_LEFT, -1, 12, col_dim);
	}
}

void PianoRollCanvas::_draw_body(const Ref<Font> &p_font) {
	const Size2 size = get_size();
	const float len_total = _clip_len();
	const Color track_col = track_color(clip_info.track);

	// ---- Time ruler ----
	draw_rect(Rect2(key_w, header_h, size.x - key_w, time_h), col_panel);
	draw_rect(Rect2(0.0f, header_h, key_w, time_h), col_panel2);
	draw_string(p_font, Vector2(8.0f, header_h + 17.0f), "PITCH", HORIZONTAL_ALIGNMENT_LEFT, -1, 9, col_dim);
	draw_line(Vector2(0.0f, grid_y0), Vector2(size.x, grid_y0), col_border, 1.0f);
	const int beats_total = (int)std::ceil(len_total - 1e-6);
	for (int b = 0; b <= beats_total; ++b) {
		const float x = _x_of_beat((double)b);
		if (x > grid_x0 + grid_w + 0.5f) {
			break;
		}
		if (b > 0 && (double)b >= len_total - 1e-6) {
			break; // the clip end is marked by the grid's bar line, no label needed
		}
		draw_line(Vector2(x, header_h + 6.0f), Vector2(x, grid_y0), col_border, 1.0f);
		if (b % 4 == 0) {
			draw_string(p_font, Vector2(x + 5.0f, header_h + 18.0f), "BAR " + String::num_int64(b / 4 + 1), HORIZONTAL_ALIGNMENT_LEFT, -1, 9, col_text);
		} else {
			draw_string(p_font, Vector2(x + 5.0f, header_h + 18.0f), String::num_int64(b % 4 + 1), HORIZONTAL_ALIGNMENT_LEFT, -1, 9, col_dim);
		}
	}

	// ---- Pitch rows ----
	const Color row_white(0.086f, 0.1f, 0.134f);
	const Color row_black(0.061f, 0.071f, 0.096f);
	for (int row = 0; row < rows; ++row) {
		const int pitch = max_pitch - row;
		const float y = grid_y0 + row * row_h;
		draw_rect(Rect2(grid_x0, y, grid_w, row_h + 0.5f), is_black_key(pitch) ? row_black : row_white);
		if (pitch % 12 == 0) {
			draw_line(Vector2(grid_x0, y), Vector2(grid_x0 + grid_w, y), col_border, 1.0f);
		}
	}

	// ---- Vertical time grid (snap / beat / bar) ----
	const double s = snap > 0.01 ? snap : 0.25;
	const int steps = std::max(1, (int)std::llround(len_total / s));
	for (int i = 0; i <= steps; ++i) {
		const double beat = (double)i * s;
		const float x = _x_of_beat(beat);
		if (x > grid_x0 + grid_w + 0.5f) {
			break;
		}
		Color lc(1.0f, 1.0f, 1.0f, 0.035f);
		float lw = 1.0f;
		const double bar_rem = std::fmod(beat + 1e-6, 4.0);
		const double beat_rem = std::fmod(beat + 1e-6, 1.0);
		if (bar_rem < 1e-3 || bar_rem > 4.0 - 1e-3) {
			lc = col_border;
		} else if (beat_rem < 1e-3 || beat_rem > 1.0 - 1e-3) {
			lc = Color(0.24f, 0.28f, 0.36f, 0.9f);
		}
		draw_line(Vector2(x, grid_y0), Vector2(x, grid_y0 + grid_h), lc, lw);
	}

	// ---- Piano keyboard ----
	for (int row = 0; row < rows; ++row) {
		const int pitch = max_pitch - row;
		const float y = grid_y0 + row * row_h;
		if (is_black_key(pitch)) {
			draw_rect(Rect2(0.0f, y, key_w, row_h + 0.5f), Color(0.8f, 0.82f, 0.86f));
			draw_line(Vector2(0.0f, y + row_h), Vector2(key_w, y + row_h), Color(0.0f, 0.0f, 0.0f, 0.22f), 1.0f);
			draw_rect(Rect2(0.0f, y + 0.5f, key_w * 0.6f, row_h - 1.0f), Color(0.11f, 0.12f, 0.15f));
		} else {
			draw_rect(Rect2(0.0f, y, key_w, row_h + 0.5f), Color(0.84f, 0.86f, 0.9f));
			draw_line(Vector2(0.0f, y + row_h), Vector2(key_w, y + row_h), Color(0.0f, 0.0f, 0.0f, 0.25f), 1.0f);
			if (pitch % 12 == 0) {
				const int octave = pitch / 12 - 1;
				draw_string(p_font, Vector2(key_w - 32.0f, y + row_h * 0.5f + 3.5f), "C" + String::num_int64(octave), HORIZONTAL_ALIGNMENT_RIGHT, 27.0f, row_h >= 14.0f ? 9 : 8, Color(0.13f, 0.14f, 0.18f));
			}
		}
	}
	draw_line(Vector2(key_w, grid_y0), Vector2(key_w, grid_y0 + grid_h), col_border, 1.0f);

	// ---- Notes ----
	for (int i = 0; i < (int)notes.size(); ++i) {
		const stage::MidiNote &n = notes[(size_t)i];
		if (n.pitch < min_pitch || n.pitch > max_pitch) {
			continue;
		}
		const Rect2 r = _note_rect(i);
		const float x0 = std::clamp(r.position.x, grid_x0, grid_x0 + grid_w);
		const float x1 = std::clamp(r.position.x + r.size.x, grid_x0, grid_x0 + grid_w);
		if (x1 <= x0 + 0.5f) {
			continue;
		}
		const bool sel = (i == selected_note);
		const Rect2 dr(x0, r.position.y, x1 - x0, r.size.y);
		Color fill = track_col;
		fill.a = sel ? 0.95f : (0.45f + 0.42f * std::clamp(n.velocity, 0.0f, 1.0f));
		draw_rect(dr, fill);
		draw_rect(dr, sel ? Color(1.0f, 1.0f, 1.0f, 0.95f) : Color(0.0f, 0.0f, 0.0f, 0.55f), false, sel ? 2.0f : 1.0f);
	}

	// ---- Playhead ----
	const stage::Telemetry tm = engine->telemetry();
	if (tm.tracks[clip_info.track].playing_clip == loaded_clip) {
		double phase = std::fmod(tm.tracks[clip_info.track].clip_phase_beats, len_total);
		if (phase < 0.0) {
			phase += len_total;
		}
		const float px = _x_of_beat(phase);
		if (px >= grid_x0 && px <= grid_x0 + grid_w) {
			draw_line(Vector2(px, grid_y0), Vector2(px, grid_y0 + grid_h), Color(1.0f, 0.36f, 0.45f), 2.0f);
		}
	}

	// ---- Footer hint ----
	const String hint = "Click empty grid to add a note | drag a note to move, drag its right edge to resize | right-click deletes | Up/Down transpose, Left/Right nudge | Delete removes | Space play/pause | F12 screenshot";
	draw_string(p_font, Vector2(12.0f, size.y - 8.0f), clip_text(p_font, hint, 9, size.x - 24.0f), HORIZONTAL_ALIGNMENT_LEFT, -1, 9, col_dim);
}
