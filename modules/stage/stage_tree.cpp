#include "stage_tree.h"

#include "stage_canvas.h"

#include "scene/main/window.h"

StageTree::StageTree() = default;

StageTree::~StageTree() = default;

void StageTree::initialize() {
	SceneTree::initialize();

	engine = std::make_unique<stage::Engine>();
	engine->start();

	Window *root_window = get_root();
	if (!root_window) {
		ERR_PRINT("StageTree: SceneTree has no root window.");
		return;
	}

	root_window->set_title("Stage");

	canvas = memnew(StageCanvas(engine.get()));
	canvas->set_name("StageCanvas");
	root_window->add_child(canvas);
	canvas->set_anchors_and_offsets_preset(Control::PRESET_FULL_RECT);
}

void StageTree::finalize() {
	if (canvas) {
		if (canvas->get_parent()) {
			canvas->get_parent()->remove_child(canvas);
		}
		memdelete(canvas);
		canvas = nullptr;
	}
	if (engine) {
		engine->shutdown();
		engine.reset();
	}
	SceneTree::finalize();
}
