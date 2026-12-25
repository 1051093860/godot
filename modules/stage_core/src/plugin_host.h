// stage_core plugin hosting: VST3 (via JUCE) and CLAP (native host).
// AGPL-3.0-or-later.
#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace stage {

struct PluginParam {
	std::string name;
	float value = 0.0f;
	float min_value = 0.0f;
	float max_value = 1.0f;
	std::string text;
	bool stepped = false;
	bool read_only = false;
};

struct AvailablePluginEntry {
	std::string name;
	std::string vendor;
	std::string format; // "VST3" or "CLAP"
	std::string path;
	std::string uid;
	bool is_instrument = false;
	std::string vst3_xml; // serialized juce::PluginDescription (VST3 only)
};

struct PluginMidiEvent {
	int sample_offset = 0;
	uint8_t data[3] = {};
	uint8_t size = 0;
};

class PluginInstance {
public:
	// Host-side bypass flag; set from the main thread, read by the audio thread.
	std::atomic<bool> bypass_flag{ false };

	virtual ~PluginInstance() = default;

	virtual const std::string &name() const = 0;
	virtual const std::string &format() const = 0;
	virtual const std::string &path() const = 0;
	virtual const std::string &uid() const = 0;
	virtual bool isInstrument() const = 0;

	virtual int paramCount() const = 0;
	virtual bool paramInfo(int index, PluginParam *out) const = 0;
	virtual void setParam(int index, float value) = 0;

	// Raw plugin state bytes (opaque, format-specific).
	virtual bool getState(std::string *out) const = 0;
	virtual bool setState(const std::string &data) = 0;

	// Called on the main thread before the instance is handed to the audio thread.
	virtual void prepare(double sample_rate, int max_block) = 0;
	// Realtime audio thread. Stereo buffers, may alias. midi events sorted by sample_offset.
	virtual void process(float *left, float *right, int num_samples, const PluginMidiEvent *midi, int midi_count) = 0;
	// Realtime audio thread: drop all voices / reset filters.
	virtual void reset() = 0;
	// Realtime audio thread: transport snapshot for tempo-synced plugins.
	virtual void setTransport(bool playing, double tempo_bpm, double beats, double seconds) {}

	// Editor window (main thread). owner_hwnd is the Godot window handle.
	virtual bool openEditor(void *owner_hwnd) = 0;
	virtual void closeEditor() = 0;
	virtual bool isEditorOpen() const = 0;

	// Called periodically on the main thread (CLAP on_main_thread requests).
	virtual void onMainThread() {}
};

std::unique_ptr<PluginInstance> createVst3Plugin(const juce::PluginDescription &desc, double sample_rate, int max_block, std::string *error);
std::unique_ptr<PluginInstance> createClapPlugin(const std::string &path, const std::string &plugin_id, double sample_rate, int max_block, std::string *error);

void scanVst3Plugins(std::vector<AvailablePluginEntry> *out, std::atomic<bool> *cancel);
void scanClapPlugins(std::vector<AvailablePluginEntry> *out, std::atomic<bool> *cancel);

// Shared native editor window host (Win32).
class EditorWindowHost {
public:
	virtual ~EditorWindowHost() = default;
	virtual void onEditorWindowResized(int width, int height) = 0;
	virtual void onEditorWindowClosed() = 0;
};

void *createEditorWindow(void *owner_hwnd, const std::string &title, int width, int height, bool resizable, EditorWindowHost *host);
void destroyEditorWindow(void *hwnd);
void resizeEditorWindowClient(void *hwnd, int width, int height);

} // namespace stage
