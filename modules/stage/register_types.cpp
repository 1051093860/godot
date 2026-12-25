#include "register_types.h"

#include "stage_canvas.h"
#include "stage_tree.h"

#include "core/object/class_db.h"

void initialize_stage_module(ModuleInitializationLevel p_level) {
	if (p_level == MODULE_INITIALIZATION_LEVEL_SCENE) {
		GDREGISTER_CLASS(StageCanvas);
		GDREGISTER_CLASS(StageTree);
	}
}

void uninitialize_stage_module(ModuleInitializationLevel p_level) {
}
