#pragma once

#include "core/os/keyboard.h"
#include "scene/gui/control.h"
#include "stage_core/engine.h"
#include "stage_ui.h"
#include "ui_state.h"

#include <vector>

// Piano roll editor for the selected MIDI clip: pitch/time grid with piano
// keyboard, note creation, drag move / resize, delete, transposition and note
// preview. Shares the Engine's copy-on-write clip snapshots with the score
// window, so edits in one window show up in the other.
class PianoRollCanvas : public Control {
	GDCLASS(PianoRollCanvas, Control);

	enum Action {
		A_NONE = 0,
		A_SNAP,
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
		bool changed = false;
		int preview_pitch = -1;
	};

	stage::Engine *engine = nullptr;
	StageUiState *ui = nullptr;
	std::vector<stage_ui::HitRegion> hits;

	// Clip state synced from the engine.
	int loaded_clip = -1;
	uint64_t loaded_revision = 0;
	bool have_clip = false;
	stage::ClipInfo clip_info;
	std::vector<stage::MidiNote> notes;
	int selected_note = -1;
	double snap = 0.5;
	DragState drag;
	bool key_preview = false;
	int key_preview_pitch = -1;

	// Layout cache (computed from canvas size + clip length).
	float header_h = 52.0f;
	float time_h = 26.0f;
	float key_w = 66.0f;
	float grid_x0 = 66.0f;
	float grid_y0 = 78.0f;
	float grid_w = 100.0f;
	float grid_h = 100.0f;
	float px_per_beat = 100.0f;
	float row_h = 16.0f;
	int max_pitch = 84;
	int min_pitch = 48;
	int pitch_view_clip = -1;
	int rows = 37;

	double _clip_len() const;
	void _layout();
	void _sync_clip();
	void _commit();
	void _cancel_interaction();
	void _cycle_clip(int p_dir);
	String _snap_label() const;

	float _x_of_beat(double p_beat) const;
	double _beat_of_x(float p_x) const;
	float _y_of_pitch(int p_pitch) const;
	int _pitch_at_y(float p_y) const;
	Rect2 _note_rect(int p_index) const;
	int _note_at(const Vector2 &p_pos) const;
	double _snap_time(double p_time, bool p_round) const;

	void _on_mouse_down(const Vector2 &p_pos, bool p_right);
	void _on_mouse_up();
	void _on_mouse_motion(const Vector2 &p_pos);
	void _delete_selected();
	void _transpose_selected(int p_semitones);
	void _nudge_selected(double p_delta_beats);
	void _handle_header_click(const Vector2 &p_pos);

	void _draw_ui();
	void _draw_header(const Ref<Font> &p_font);
	void _draw_body(const Ref<Font> &p_font);

	static String _note_name(int p_pitch);

protected:
	static void _bind_methods() {}
	void _notification(int p_what);

public:
	PianoRollCanvas();
	PianoRollCanvas(stage::Engine *p_engine, StageUiState *p_ui);
	void gui_input(const Ref<InputEvent> &p_event) override;
};
