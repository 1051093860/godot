// stage_core - Godot-independent realtime audio core for the Stage system.
// AGPL-3.0-or-later. This header must stay free of JUCE and Godot includes.
#pragma once

#include <cstdint>
#include <memory>

namespace stage {

// Plain snapshot of engine state for the UI. Filled by Engine::telemetry().
struct Telemetry {
	bool audio_active = false; // true when a real audio device is running; false = silent fallback clock
	bool playing = false;
	bool metronome = false;
	double tempo_bpm = 120.0;
	double sample_rate = 0.0;
	int buffer_frames = 0;
	int output_channels = 0;
	double transport_seconds = 0.0;
	double transport_beats = 0.0;
	uint64_t callbacks = 0;
	int xruns = 0;
	double cpu_load = 0.0;
	char device_name[128] = {};
	char driver_name[32] = {};
	char last_error[256] = {};
};

class Engine {
public:
	Engine();
	~Engine();

	Engine(const Engine &) = delete;
	Engine &operator=(const Engine &) = delete;

	// Opens the default output device and starts the audio callback.
	// Returns false if no audio device is available; the transport then runs on
	// a silent fallback clock so the UI stays usable.
	bool start();
	void shutdown();

	// All thread-safe; intended to be called from the main thread.
	void play();
	void pause();
	void toggle_play();
	void locate_beats(double beats);

	void set_tempo(double bpm);
	void set_metronome(bool enabled);
	void set_metronome_gain(float gain);

	Telemetry telemetry() const;

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};

} // namespace stage
