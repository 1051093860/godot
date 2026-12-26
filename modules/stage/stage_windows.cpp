#include "stage_windows.h"

#include "piano_roll_canvas.h"
#include "rack_canvas.h"
#include "score_canvas.h"
#include "stage_core/engine.h"

StageToolWindow::StageToolWindow() {
	set_flag(FLAG_RESIZE_DISABLED, false);
}

void StageToolWindow::_notification(int p_what) {
	if (p_what == NOTIFICATION_WM_CLOSE_REQUEST) {
		hide();
		return;
	}
	Window::_notification(p_what);
}

StageToolWindow *StageWindows::_create_window(const String &p_title, const Size2i &p_min_size) {
	StageToolWindow *win = memnew(StageToolWindow());
	win->set_title(p_title);
	win->set_min_size(p_min_size);
	win->set_size(p_min_size);
	win->set_transient(true);
	win->set_visible(false);
	root->add_child(win);
	return win;
}

void StageWindows::init(stage::Engine *p_engine, Window *p_root, StageUiState *p_ui) {
	engine = p_engine;
	root = p_root;
	ui = p_ui;
	if (!engine || !root || !ui) {
		return;
	}

	rack_window = _create_window("Stage - Virtual Rack", Size2i(880, 660));
	rack_canvas = memnew(RackCanvas(engine, ui));
	rack_canvas->set_name("RackCanvas");
	rack_window->add_child(rack_canvas);
	rack_canvas->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);

	piano_window = _create_window("Stage - Piano Roll", Size2i(900, 560));
	piano_canvas = memnew(PianoRollCanvas(engine, ui));
	piano_canvas->set_name("PianoRollCanvas");
	piano_window->add_child(piano_canvas);
	piano_canvas->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);

	score_window = _create_window("Stage - Score", Size2i(940, 580));
	score_canvas = memnew(ScoreCanvas(engine, ui));
	score_canvas->set_name("ScoreCanvas");
	score_window->add_child(score_canvas);
	score_canvas->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
}

void StageWindows::_toggle(StageToolWindow *p_window, Control *p_canvas, const Point2i &p_pos, const Size2i &p_size) {
	if (!p_window || !p_canvas) {
		return;
	}
	if (p_window->is_visible()) {
		p_window->hide();
		return;
	}
	p_window->popup(Rect2i(p_pos, p_size));
	p_window->set_position(p_pos);
	if (p_canvas->is_inside_tree()) {
		p_canvas->grab_focus();
	}
}

void StageWindows::toggle_rack() {
	_toggle(rack_window, rack_canvas, Point2i(260, 54), Size2i(1000, 740));
}

void StageWindows::toggle_piano_roll() {
	_toggle(piano_window, piano_canvas, Point2i(180, 80), Size2i(1120, 680));
}

void StageWindows::toggle_score() {
	_toggle(score_window, score_canvas, Point2i(180, 80), Size2i(1120, 680));
}

bool StageWindows::is_open(int p_kind) const {
	switch (p_kind) {
		case STAGE_TOOL_RACK:
			return rack_window && rack_window->is_visible();
		case STAGE_TOOL_PIANO:
			return piano_window && piano_window->is_visible();
		case STAGE_TOOL_SCORE:
			return score_window && score_window->is_visible();
		default:
			return false;
	}
}

void StageWindows::close_all() {
	if (rack_window) {
		rack_window->hide();
	}
	if (piano_window) {
		piano_window->hide();
	}
	if (score_window) {
		score_window->hide();
	}
}

void StageWindows::_destroy(StageToolWindow **p_window, Control **p_canvas) {
	if (*p_canvas) {
		if ((*p_canvas)->get_parent()) {
			(*p_canvas)->get_parent()->remove_child(*p_canvas);
		}
		memdelete(*p_canvas);
		*p_canvas = nullptr;
	}
	if (*p_window) {
		if ((*p_window)->get_parent()) {
			(*p_window)->get_parent()->remove_child(*p_window);
		}
		memdelete(*p_window);
		*p_window = nullptr;
	}
}

void StageWindows::shutdown() {
	_destroy(&score_window, (Control **)&score_canvas);
	_destroy(&piano_window, (Control **)&piano_canvas);
	_destroy(&rack_window, (Control **)&rack_canvas);
	engine = nullptr;
	root = nullptr;
	ui = nullptr;
}
