#pragma once

#include "scene/main/scene_tree.h"

#include "stage_core/engine.h"
#include "ui_state.h"

#include <memory>

class StageCanvas;
class StageWindows;

// Custom main loop selected via project setting application/run/main_loop_type.
// Builds the whole UI tree in code (main session canvas + native tool windows);
// no scene files are used.
class StageTree : public SceneTree {
	GDCLASS(StageTree, SceneTree);

	std::unique_ptr<stage::Engine> engine;
	StageCanvas *canvas = nullptr;
	StageUiState ui_state;
	StageWindows *windows = nullptr;

public:
	void initialize() override;
	void finalize() override;

	StageTree();
	~StageTree();

protected:
	static void _bind_methods() {}
};
