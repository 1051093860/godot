#pragma once

#include "core/os/keyboard.h"
#include "scene/gui/control.h"
#include "stage_core/engine.h"
#include "stage_ui.h"
#include "ui_state.h"

#include <vector>

// Score editor for the selected MIDI clip with two interchangeable views:
//   - JIANPU: numbered notation grid (degrees 1-7 with octave dots, durations)
//   - STAFF:  five-line staff with treble clef, noteheads, stems, accidentals
// Both views edit the same notes as the piano roll (shared Engine snapshots).
class ScoreCanvas : public Control {
	GDCLASS(ScoreCanvas, Control);

	enum Action {
		A_NONE = 0,
		A_MODE_JIANPU,
		A_MODE_STAFF,
		A_SNAP,
		A_SHARP,
		A_PREV_CLIP,
		A_NEXT_CLIP,
	};

	enum DragMode {
		DRAG_NONE = 0,
		DRAG_MOVE = 1,
		DRAG_RESIZE = 2,
	};

	struct DragState {
		int note = -1;
		int mode = DRAG_NONE;
		double grab_offset = 0.0;
		int orig_accidental = 0;
		bool changed = false;
		int preview_pitch = -1;
	};

	stage::Engine *engine = nullptr;
	StageUiState *ui = nullptr;
	std::vector<stage_ui::HitRegion> hits;

	int loaded_clip = -1;
	uint64_t loaded_revision = 0;
	bool have_clip = false;
	stage::ClipInfo clip_info;
	std::vector<stage::MidiNote> notes;
	int selected_note = -1;
	double snap = 0.5;
	bool sharp_new = false;
	DragState drag;

	// Layout cache.
	float header_h = 52.0f;
	Rect2 paper;
	float px_per_beat = 80.0f;
	float grid_x0 = 0.0f;
	float grid_x1 = 0.0f;
	// staff mode
	float staff_cy = 0.0f;
	float step_h = 8.0f;
	float staff_space = 16.0f;
	float staff_x0 = 0.0f;
	float staff_x1 = 0.0f;
	// jianpu mode
	float jp_y0 = 0.0f;
	float jp_row_h = 22.0f;
	float jp_x0 = 0.0f;
	float jp_x1 = 0.0f;
	int jp_view_clip = -1;
	int jp_top_step = 14;
	int jp_bottom_step = -14;

	double _clip_len() const;
	int _mode() const;
	void _fit_jp_range(bool p_reset);
	void _layout();
	void _sync_clip();
	void _commit();
	void _cancel_interaction();
	void _cycle_clip(int p_dir);
	String _snap_label() const;

	float _x_of_beat(double p_beat) const;
	double _beat_of_x(float p_x) const;
	double _snap_time(double p_time, bool p_round) const;

	// Staff geometry.
	float _staff_y_of_step(int p_rel_step) const;
	int _staff_step_at_y(float p_y) const;
	// Jianpu geometry.
	float _jp_y_of_step(int p_rel_step) const;
	int _jp_step_at_y(float p_y) const;
	Rect2 _jp_note_rect(int p_index) const;
	Rect2 _staff_note_hit_rect(int p_index) const;

	int _note_at(const Vector2 &p_pos) const;
	static int _pitch_from_step(int p_rel_step, int p_accidental);
	static void _step_of_pitch(int p_pitch, int *p_rel_step, int *p_accidental);

	void _perform_header(int p_action);
	void _on_mouse_down(const Vector2 &p_pos, bool p_right);
	void _on_mouse_up();
	void _on_mouse_motion(const Vector2 &p_pos);
	void _delete_selected();
	void _transpose_selected(int p_semitones);
	void _nudge_selected(double p_delta_beats);
	void _resize_selected(double p_delta_beats);

	void _draw_ui();
	void _draw_header(const Ref<Font> &p_font);
	void _draw_scale_mode(const Ref<Font> &p_font);
	void _draw_jianpu(const Ref<Font> &p_font);
	void _draw_staff(const Ref<Font> &p_font);
	void _draw_treble_clef(const Vector2 &p_pos, float p_s, const Color &p_color);
	void _draw_playhead(const Color &p_color);
	static void _draw_digit_with_dots(Control *p_canvas, const Ref<Font> &p_font, float p_cx, float p_baseline, const String &p_text, int p_octave, int p_font_size, const Color &p_color);

	static String _note_name(int p_pitch);

protected:
	static void _bind_methods() {}
	void _notification(int p_what);

public:
	ScoreCanvas();
	ScoreCanvas(stage::Engine *p_engine, StageUiState *p_ui);
	void gui_input(const Ref<InputEvent> &p_event) override;
};
