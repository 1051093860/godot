#pragma once

#include "scene/gui/control.h"

#include "stage_core/engine.h"

// M0 workspace canvas: draws the whole UI in code (header, transport timeline,
// status bar). No scene files, no editor-authored resources.
class StageCanvas : public Control {
	GDCLASS(StageCanvas, Control);

	stage::Engine *engine = nullptr;
	stage::Telemetry telemetry;

	void _draw_ui();
	void _draw_header(const Ref<Font> &p_font);
	void _draw_timeline(const Ref<Font> &p_font);
	void _draw_footer(const Ref<Font> &p_font);

	static String _format_time(double p_seconds, int p_decimals = 1);
	static String _format_number(double p_value, int p_decimals);
	static String _clip_text(const Ref<Font> &p_font, const String &p_text, int p_font_size, float p_max_width);

protected:
	static void _bind_methods() {}
	void _notification(int p_what);

public:
	StageCanvas();
	explicit StageCanvas(stage::Engine *p_engine);
	void gui_input(const Ref<InputEvent> &p_event) override;
};
