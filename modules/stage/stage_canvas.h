#pragma once

#include "core/os/keyboard.h"
#include "scene/gui/control.h"

#include "stage_core/engine.h"
#include "ui_state.h"

#include <vector>

class StageWindows;

// Main session canvas: draws the whole UI in code (transport header, session
// grid, device panel, mixer, plugin browser overlay, footer). No scene files,
// no editor-authored resources.
class StageCanvas : public Control {
	GDCLASS(StageCanvas, Control);

	enum Action {
		A_NONE = 0,
		A_PLAY,
		A_STOP,
		A_RESTART,
		A_METRO,
		A_TEMPO_DOWN,
		A_TEMPO_UP,
		A_QUANTIZE,
		A_SAVE,
		A_LOAD,
		A_SCENE,
		A_CELL,
		A_TRACK_SELECT,
		A_TRACK_MUTE,
		A_TRACK_SOLO,
		A_TRACK_ARM,
		A_WAVE,
		A_BROWSER_OPEN,
		A_INSTRUMENT_EDIT,
		A_INS_EDIT,
		A_INS_BYPASS,
		A_INS_CLEAR,
		A_INSERT_SLOT,
		A_BROWSER_CLOSE,
		A_BROWSER_SCAN,
		A_BROWSER_ITEM,
		A_MIDI_TOGGLE,
		A_MIDI_REFRESH,
		A_FADER,
		A_MASTER_FADER,
		A_PAN,
		A_SYNTH_ATTACK,
		A_SYNTH_DECAY,
		A_SYNTH_SUSTAIN,
		A_SYNTH_RELEASE,
		A_WIN_RACK,
		A_WIN_PIANO,
		A_WIN_SCORE,
	};

	struct HitRegion {
		Rect2 rect;
		int action = A_NONE;
		int a = 0;
		int b = 0;
	};

	stage::Engine *engine = nullptr;
	StageUiState *ui = nullptr;
	StageWindows *windows = nullptr;
	stage::Telemetry telemetry;
	std::vector<HitRegion> hits;

	int sel_track() const { return ui ? ui->selected_track : 0; }
	bool browser_open = false;
	int browser_track = 0;
	int browser_slot = -1; // -1 = instrument browser, >= 0 = insert slot
	int browser_scroll = 0;
	int drag_action = A_NONE;
	int drag_a = 0;

	// Computer-keyboard musical typing -> Virtual MIDI input.
	bool note_keys_down[128] = {};
	static int _note_for_key(Key p_keycode);
	void _release_note_keys();

	String project_path() const;
	void *_owner_hwnd() const;

	void _add_hit(const Rect2 &p_rect, int p_action, int p_a = 0, int p_b = 0);
	const HitRegion *_find_hit(int p_action, int p_a) const;
	void _button(const Ref<Font> &p_font, const Rect2 &p_rect, const String &p_text, bool p_active, int p_font_size = 12, const Color &p_active_color = Color(0.16f, 0.78f, 0.67f));
	void _slider(const Rect2 &p_rect, float p_norm, const Color &p_color);

	void _on_mouse_down(const Vector2 &p_pos, bool p_right);
	void _apply_drag(const Vector2 &p_pos);
	void _perform_action(int p_action, int p_a, int p_b);
	void _open_browser(int p_track, int p_slot);

	void _draw_ui();
	void _draw_header(const Ref<Font> &p_font);
	void _draw_grid(const Ref<Font> &p_font);
	void _draw_device(const Ref<Font> &p_font);
	void _draw_mixer(const Ref<Font> &p_font);
	void _draw_browser(const Ref<Font> &p_font);
	void _draw_footer(const Ref<Font> &p_font);

	static String _format_time(double p_seconds, int p_decimals = 1);
	static String _format_number(double p_value, int p_decimals);
	static String _clip_text(const Ref<Font> &p_font, const String &p_text, int p_font_size, float p_max_width);
	static Color _track_color(int p_track);

protected:
	static void _bind_methods() {}
	void _notification(int p_what);

public:
	StageCanvas();
	explicit StageCanvas(stage::Engine *p_engine);
	StageCanvas(stage::Engine *p_engine, StageUiState *p_ui, StageWindows *p_windows);
	void gui_input(const Ref<InputEvent> &p_event) override;
};
