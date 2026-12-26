#pragma once

#include "scene/main/window.h"
#include "ui_state.h"

class RackCanvas;
class PianoRollCanvas;
class ScoreCanvas;
namespace stage {
class Engine;
}

enum StageToolKind {
	STAGE_TOOL_RACK = 0,
	STAGE_TOOL_PIANO = 1,
	STAGE_TOOL_SCORE = 2,
};

// Native OS window hosting one tool canvas. Closing the window hides it
// instead of destroying it, so it can be reopened with its state intact.
class StageToolWindow : public Window {
	GDCLASS(StageToolWindow, Window);

protected:
	void _notification(int p_what);

public:
	StageToolWindow();
};

// Owns the multi-window tools (virtual rack, piano roll, score): creation,
// show/hide toggling, and cleanup on shutdown.
class StageWindows {
	stage::Engine *engine = nullptr;
	Window *root = nullptr;
	StageUiState *ui = nullptr;

	StageToolWindow *rack_window = nullptr;
	StageToolWindow *piano_window = nullptr;
	StageToolWindow *score_window = nullptr;
	RackCanvas *rack_canvas = nullptr;
	PianoRollCanvas *piano_canvas = nullptr;
	ScoreCanvas *score_canvas = nullptr;

	StageToolWindow *_create_window(const String &p_title, const Size2i &p_min_size);
	void _toggle(StageToolWindow *p_window, Control *p_canvas, const Point2i &p_pos, const Size2i &p_size);
	void _destroy(StageToolWindow **p_window, Control **p_canvas);

public:
	void init(stage::Engine *p_engine, Window *p_root, StageUiState *p_ui);
	void shutdown();

	void toggle_rack();
	void toggle_piano_roll();
	void toggle_score();
	bool is_open(int p_kind) const;
	void close_all();
};
