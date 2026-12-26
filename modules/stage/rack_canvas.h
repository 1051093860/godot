#pragma once

#include "core/os/keyboard.h"
#include "scene/gui/control.h"
#include "stage_core/engine.h"
#include "stage_ui.h"
#include "ui_state.h"

#include <vector>

// Virtual rack window content: shows the device chain (instrument + 4 insert
// effects) of the selected track as rack units with live parameter sliders,
// plus a plugin browser overlay for loading plugins into empty slots.
class RackCanvas : public Control {
	GDCLASS(RackCanvas, Control);

	enum Action {
		A_NONE = 0,
		A_TRACK,
		A_SCAN,
		A_EDIT,
		A_BYPASS,
		A_CLEAR,
		A_SLOT_LOAD,
		A_SLOT_CLEAR,
		A_WAVE,
		A_ADSR,
		A_PARAM,
		A_BROWSER_CLOSE,
		A_BROWSER_SCAN,
		A_BROWSER_ITEM,
	};

	stage::Engine *engine = nullptr;
	StageUiState *ui = nullptr;
	std::vector<stage_ui::HitRegion> hits;

	bool browser_open = false;
	int browser_slot = -1; // -1 = instrument, 0..3 = insert slot
	int browser_scroll = 0;

	int drag_kind = 0; // 0 none, 1 plugin param, 2 synth ADSR
	int drag_a = 0;
	int drag_b = 0;
	Rect2 drag_rect;
	float drag_min = 0.0f;
	float drag_max = 1.0f;

	void _add_hit(const Rect2 &p_rect, int p_action, int p_a = 0, int p_b = 0);
	void _on_mouse_down(const Vector2 &p_pos, bool p_right);
	void _apply_drag(const Vector2 &p_pos);
	void _perform(int p_action, int p_a, int p_b);
	void _open_browser(int p_slot);

	void _draw_ui();
	void _draw_header(const Ref<Font> &p_font);
	void _draw_sidebar(const Ref<Font> &p_font);
	void _draw_chain(const Ref<Font> &p_font);
	void _draw_plugin_params(const Ref<Font> &p_font, const Rect2 &p_body, int p_plugin_id);
	void _draw_builtin_synth(const Ref<Font> &p_font, const Rect2 &p_body, const stage::TrackInfo &p_ti);
	void _draw_browser(const Ref<Font> &p_font);

protected:
	static void _bind_methods() {}
	void _notification(int p_what);

public:
	RackCanvas();
	RackCanvas(stage::Engine *p_engine, StageUiState *p_ui);
	void gui_input(const Ref<InputEvent> &p_event) override;
};
