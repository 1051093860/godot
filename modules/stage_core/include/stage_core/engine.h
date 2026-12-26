// stage_core - Godot-independent realtime audio core for the Stage system.
// AGPL-3.0-or-later. This header must stay free of JUCE and Godot includes.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace stage {

constexpr int kMaxTracks = 8;
constexpr int kMaxScenes = 8;
constexpr int kMaxInserts = 4;
constexpr int kMaxLoadedPlugins = 32;
constexpr int kMaxMidiInputs = 16;

enum class TrackKind : int {
	Instrument = 0,
	Audio = 1,
};

enum class ClipType : int {
	Empty = 0,
	Midi = 1,
	Audio = 2,
};

enum class SynthWave : int {
	Sine = 0,
	Saw = 1,
	Square = 2,
	Triangle = 3,
	Noise = 4,
};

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

	// M1 session state.
	int track_count = 0;
	int scene_count = 0;
	float master_gain = 0.8f;
	float master_peak_left = 0.0f;
	float master_peak_right = 0.0f;
	int launch_quantize_beats = 4;
	uint64_t midi_events = 0;
	int midi_input_count = 0;
	int midi_inputs_enabled = 0;

	struct TrackTelemetry {
		float peak_left = 0.0f;
		float peak_right = 0.0f;
		int playing_clip = -1; // clip id, -1 = none
		int pending_clip = -1; // clip id queued for launch, -1 = none
		bool clip_playing = false;
		double clip_phase_beats = 0.0;
	} tracks[kMaxTracks];
};

struct TrackInfo {
	int id = 0;
	char name[64] = {};
	TrackKind kind = TrackKind::Instrument;
	float gain = 0.8f;
	float pan = 0.0f;
	bool mute = false;
	bool solo = false;
	bool armed = false;
	int synth_wave = 0;
	float synth_attack = 0.005f;
	float synth_decay = 0.12f;
	float synth_sustain = 0.6f;
	float synth_release = 0.25f;
	int instrument_plugin = -1; // loaded plugin id, -1 = built-in synth
	int inserts[kMaxInserts] = { -1, -1, -1, -1 };
};

struct SceneInfo {
	int id = 0;
	char name[64] = {};
};

struct ClipInfo {
	int id = 0;
	int track = 0;
	int scene = 0;
	ClipType type = ClipType::Empty;
	char name[64] = {};
	double length_beats = 4.0;
	bool loop = true;
	int note_count = 0;
	char audio_path[512] = {};
};

struct PluginInfo {
	int id = 0;
	char name[128] = {};
	char format[16] = {};
	char path[512] = {};
	char uid[128] = {};
	bool bypass = false;
	bool editor_open = false;
	bool is_instrument = false;
	int param_count = 0;
};

struct PluginParamInfo {
	int index = 0;
	char name[96] = {};
	float value = 0.0f;
	float min_value = 0.0f;
	float max_value = 1.0f;
	char text[64] = {};
};

struct AvailablePlugin {
	char name[128] = {};
	char vendor[96] = {};
	char format[16] = {};
	char path[512] = {};
	char uid[128] = {};
	bool is_instrument = false;
};

struct MidiInputInfo {
	char name[128] = {};
	bool enabled = false;
};

struct MidiNote {
	double start_beats = 0.0;
	double length_beats = 1.0;
	int pitch = 60;
	float velocity = 0.8f;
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

	// Transport. All thread-safe; intended to be called from the main thread.
	void play();
	void pause();
	void toggle_play();
	void locate_beats(double beats);
	void set_tempo(double bpm);
	void set_metronome(bool enabled);
	void set_metronome_gain(float gain);
	void set_master_gain(float gain);
	void set_launch_quantize(int beats); // 0 = immediate, 1 = beat, 4 = bar

	Telemetry telemetry() const;

	// ---- Project / session model (main thread only) ----
	void new_demo_project();
	void clear_project();

	int add_track(const char *name, TrackKind kind, int synth_wave);
	void set_track_name(int track, const char *name);
	void set_track_gain(int track, float gain);
	void set_track_pan(int track, float pan);
	void set_track_mute(int track, bool mute);
	void set_track_solo(int track, bool solo);
	void set_track_armed(int track, bool armed);
	void set_track_synth(int track, int wave, float attack, float decay, float sustain, float release);

	int add_scene(const char *name);

	int create_midi_clip(int track, int scene, const char *name, double length_beats);
	void add_midi_note(int clip_id, double start_beats, double length_beats, int pitch, float velocity);
	int create_audio_clip(int track, int scene, const char *name, const char *path);
	void delete_clip(int clip_id);
	int clip_id_at(int track, int scene) const;
	bool clip_info(int clip_id, ClipInfo *out) const;

	// ---- Clip note editing (piano roll / score, main thread) ----
	// Monotonic counter bumped whenever clip content changes; editors watch it
	// to refresh when another window edits the same clip.
	uint64_t clip_revision() const;
	// Copies up to max_notes notes of a MIDI clip into out_notes and returns
	// the total note count (or -1 if the clip does not exist / is not MIDI).
	int clip_notes(int clip_id, MidiNote *out_notes, int max_notes) const;
	// Replaces all notes of a MIDI clip with a new immutable snapshot and hands
	// it to the audio thread (CoW; the previous snapshot stays alive).
	bool replace_clip_notes(int clip_id, const MidiNote *notes, int count);

	int track_count() const;
	bool track_info(int track, TrackInfo *out) const;
	int scene_count() const;
	bool scene_info(int scene, SceneInfo *out) const;

	// Clip / scene launching (quantized to the launch quantization).
	void launch_clip(int track, int scene);
	void launch_scene(int scene);
	void stop_track(int track);
	void stop_all_clips();

	// ---- Plugins (main thread only, except audio processing) ----
	void scan_plugins(); // asynchronous; poll is_scanning_plugins()
	bool is_scanning_plugins() const;
	int available_plugin_count() const;
	bool available_plugin_info(int index, AvailablePlugin *out) const;

	int load_plugin(const char *format, const char *path, const char *uid, const char *name);
	void unload_plugin(int plugin_id);
	int loaded_plugin_count() const;
	int loaded_plugin_id_at(int index) const;
	bool loaded_plugin_info(int plugin_id, PluginInfo *out) const;
	void poll_plugins(); // pump main-thread callbacks for hosted plugins (call from UI tick)
	void assign_instrument(int track, int plugin_id);
	void assign_insert(int track, int slot, int plugin_id);
	void set_plugin_bypass(int plugin_id, bool bypass);
	bool open_plugin_editor(int plugin_id, void *owner_hwnd);
	void close_plugin_editor(int plugin_id);
	int plugin_param_count(int plugin_id) const;
	bool plugin_param_info(int plugin_id, int index, PluginParamInfo *out) const;
	void set_plugin_param(int plugin_id, int index, float value);

	// ---- MIDI input ----
	void refresh_midi_inputs(); // index 0 is always the built-in "Virtual MIDI (Keyboard)" slot
	int midi_input_count() const;
	bool midi_input_info(int index, MidiInputInfo *out) const;
	void set_midi_input_enabled(int index, bool enabled);
	// Pushes a short (2-3 byte) MIDI message into the live MIDI input path
	// (same ring buffer the hardware MIDI callbacks feed). Main thread only.
	void send_virtual_midi(const uint8_t *data, int size);
	// Auditions a note on one track regardless of its arm state (piano roll,
	// score and rack previews). Routes to the instrument plugin or built-in synth.
	void preview_note_on(int track, int pitch, float velocity = 0.8f);
	void preview_note_off(int track, int pitch);

	// ---- Project file ----
	bool save_project(const char *path);
	bool load_project(const char *path);

	// Last status/error message for the UI (main thread).
	const char *last_message() const;

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};

} // namespace stage
