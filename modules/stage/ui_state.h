#pragma once

// Shared UI state between the main session window and the tool windows
// (virtual rack, piano roll, score). All windows run on the Godot main thread.
struct StageUiState {
	int selected_track = 0;
	int selected_clip = -1; // clip id currently selected for editing, -1 = none
	int score_mode = 0;     // 0 = jianpu (numbered notation), 1 = staff notation
};
