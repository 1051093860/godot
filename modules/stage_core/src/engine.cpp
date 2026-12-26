// stage_core - JUCE-based implementation of the Stage audio engine.
// AGPL-3.0-or-later.
#include "stage_core/engine.h"
#include "plugin_host.h"

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace stage {

namespace {

constexpr uint64_t NO_LOCATE = std::numeric_limits<uint64_t>::max();
constexpr double kMinBpm = 20.0;
constexpr double kMaxBpm = 300.0;
constexpr double kFallbackSampleRate = 48000.0;
constexpr int kFallbackBlock = 480;

constexpr int kMaxBlock = 2048;
constexpr int kMaxVoices = 16;
constexpr int kMaxBlockMidiEvents = 512;
constexpr int kMaxLiveMidiDrain = 128;
constexpr double kTwoPi = 6.28318530717958647692;

// juce::String(const char*) assumes ASCII; paths/strings crossing the engine
// API are UTF-8 (Godot strings, project JSON), so decode them explicitly.
juce::String utf8_string(const char *text) {
	if (!text) {
		return juce::String();
	}
	return juce::String::fromUTF8(text, (int)std::strlen(text));
}

void copy_str(char *dst, size_t dst_size, const char *src) {
	if (!dst || dst_size == 0) {
		return;
	}
	if (!src) {
		dst[0] = '\0';
		return;
	}
	const size_t len = std::min<size_t>(std::strlen(src), dst_size - 1);
	std::memcpy(dst, src, len);
	dst[len] = '\0';
}

template <typename T, uint32_t N>
struct SpscRing {
	static_assert((N & (N - 1)) == 0, "ring size must be a power of two");
	T buf[N];
	std::atomic<uint32_t> head{ 0 };
	std::atomic<uint32_t> tail{ 0 };

	bool push(const T &v) noexcept {
		const uint32_t h = head.load(std::memory_order_relaxed);
		const uint32_t t = tail.load(std::memory_order_acquire);
		if (h - t >= N) {
			return false;
		}
		buf[h & (N - 1)] = v;
		head.store(h + 1, std::memory_order_release);
		return true;
	}

	bool pop(T &v) noexcept {
		const uint32_t t = tail.load(std::memory_order_relaxed);
		const uint32_t h = head.load(std::memory_order_acquire);
		if (t == h) {
			return false;
		}
		v = buf[t & (N - 1)];
		tail.store(t + 1, std::memory_order_release);
		return true;
	}
};

struct LiveMidiMsg {
	uint8_t size = 0;
	uint8_t data[3] = {};
};

struct MidiInputSlot final : public juce::MidiInputCallback {
	std::string identifier;
	std::string name;
	std::unique_ptr<juce::MidiInput> input;
	bool enabled = false;
	SpscRing<LiveMidiMsg, 512> ring;

	void handleIncomingMidiMessage(juce::MidiInput *, const juce::MidiMessage &m) override {
		const uint8_t *raw = m.getRawData();
		const int sz = m.getRawDataSize();
		if (!raw || sz <= 0 || sz > 3) {
			return;
		}
		LiveMidiMsg msg;
		msg.size = (uint8_t)sz;
		std::memcpy(msg.data, raw, (size_t)sz);
		ring.push(msg);
	}
};

enum class CmdType : int {
	Launch = 0,
	StopTrack = 1,
	StopAll = 2,
	ResetTrackSound = 3,
	Sync = 4,
	UpdateClip = 5, // replace playing/pending clip snapshots with a new edit
	PreviewNoteOn = 6,
	PreviewNoteOff = 7,
};

struct Command {
	CmdType type = CmdType::Sync;
	int track = 0;
	const void *ptr = nullptr;
	int pitch = 0;
	float velocity = 0.8f;
};

struct MidiNoteData {
	double start = 0.0;
	double length = 1.0;
	int pitch = 60;
	float velocity = 0.8f;
};

struct ClipData {
	int id = 0;
	int track = 0;
	int scene = 0;
	ClipType type = ClipType::Empty;
	std::string name;
	double length = 4.0;
	bool loop = true;
	std::vector<MidiNoteData> notes;
	std::vector<float> audio_l;
	std::vector<float> audio_r;
	double audio_sr = 48000.0;
	std::string audio_path;
	std::string generated;
};

struct TrackModel {
	std::string name;
	TrackKind kind = TrackKind::Instrument;
	float gain = 0.8f;
	float pan = 0.0f;
	bool mute = false;
	bool solo = false;
	bool armed = false;
	int wave = 0;
	float attack = 0.005f;
	float decay = 0.12f;
	float sustain = 0.6f;
	float release = 0.25f;
	int instrument_plugin = -1;
	int inserts[kMaxInserts] = { -1, -1, -1, -1 };
};

struct LoadedPlugin {
	int id = 0;
	std::unique_ptr<PluginInstance> instance;
	std::string name;
	std::string format;
	std::string path;
	std::string uid;
	bool is_instrument = false;
};

struct Voice {
	bool active = false;
	int pitch = 60;
	float velocity = 0.0f;
	double phase = 0.0;
	double phase_inc = 0.0;
	float env = 0.0f;
	float release_dec = 0.0f;
	int stage = 0; // 0 attack, 1 decay, 2 sustain, 3 release
	uint32_t rng = 1;
};

struct TrackPlay {
	const ClipData *clip = nullptr;
	const ClipData *pending = nullptr;
	bool has_pending = false;
	bool pending_stop = false;
	double pending_at = 0.0;
	double start_beat = 0.0;
	double event_cursor = 0.0;
	double audio_pos = 0.0;
	bool audio_finished = false;
	bool sounding[128] = {};
	Voice voices[kMaxVoices];
	int next_voice = 0;
};

struct ScheduledEvent {
	double beat = 0.0;
	int pitch = 60;
	float velocity = 0.8f;
	bool on = true;
};

// Builds a synthesized 4-beat drum loop (120 BPM, 2 seconds) at 48 kHz.
void generate_demo_audio(ClipData &c) {
	const double sr = 48000.0;
	const int n = (int)(sr * 2.0);
	c.audio_l.assign((size_t)n, 0.0f);
	c.audio_r.assign((size_t)n, 0.0f);
	c.audio_sr = sr;

	uint32_t rng = 0x1234567u;
	auto noise = [&rng]() -> float {
		rng ^= rng << 13;
		rng ^= rng >> 17;
		rng ^= rng << 5;
		return ((float)(rng & 0xFFFFFFu) / 8388608.0f) - 1.0f;
	};
	auto add = [&c, n](int i, float v) {
		if (i >= 0 && i < n) {
			c.audio_l[(size_t)i] += v;
			c.audio_r[(size_t)i] += v;
		}
	};

	// Kick on every beat.
	for (int beat = 0; beat < 4; ++beat) {
		const int start = (int)(beat * 0.5 * sr);
		double phase = 0.0;
		const int len = (int)(0.30 * sr);
		for (int j = 0; j < len; ++j) {
			const double t = j / sr;
			const double freq = 44.0 + 120.0 * std::exp(-t * 30.0);
			phase += kTwoPi * freq / sr;
			const float amp = (float)std::exp(-t * 11.0) * 0.85f;
			add(start + j, (float)std::sin(phase) * amp);
		}
	}
	// Snare on beats 2 and 4.
	for (int beat = 1; beat < 4; beat += 2) {
		const int start = (int)(beat * 0.5 * sr);
		const int len = (int)(0.22 * sr);
		float prev = 0.0f;
		for (int j = 0; j < len; ++j) {
			const double t = j / sr;
			const float w = noise();
			const float hp = w - prev * 0.6f;
			prev = w;
			const float env = (float)std::exp(-t * 24.0);
			const float tone = (float)std::sin(kTwoPi * 185.0 * t) * 0.20f;
			add(start + j, (hp * 0.32f + tone) * env);
		}
	}
	// Hi-hats on every 8th.
	for (int step = 0; step < 16; ++step) {
		const int start = (int)(step * 0.125 * sr);
		const int len = (int)(0.05 * sr);
		float prev = 0.0f;
		const float vel = (step % 2 == 0) ? 0.12f : 0.075f;
		for (int j = 0; j < len; ++j) {
			const double t = j / sr;
			const float w = noise();
			const float hp = w - prev;
			prev = w;
			add(start + j, hp * vel * (float)std::exp(-t * 85.0));
		}
	}
	// Soft sub bass pulse on off-beats gives the loop some tone.
	for (int beat = 0; beat < 4; ++beat) {
		const int start = (int)((beat * 0.5 + 0.25) * sr);
		const int len = (int)(0.20 * sr);
		for (int j = 0; j < len; ++j) {
			const double t = j / sr;
			const float env = (float)std::exp(-t * 14.0);
			add(start + j, (float)std::sin(kTwoPi * 55.0 * t) * env * 0.22f);
		}
	}
}

} // namespace

struct Engine::Impl final : public juce::AudioIODeviceCallback {
	// JUCE GUI/message initialiser must outlive device manager and plugins.
	juce::ScopedJuceInitialiser_GUI juce_init;
	std::unique_ptr<juce::AudioDeviceManager> device_manager;
	std::string device_manager_error;

	// ---- Transport atomics ----
	std::atomic<bool> playing{ false };
	std::atomic<double> bpm{ 120.0 };
	std::atomic<bool> metronome{ false };
	std::atomic<float> metronome_gain{ 0.22f };
	std::atomic<float> master_gain{ 0.8f };
	std::atomic<int> launch_quantize{ 4 };
	std::atomic<uint64_t> position_samples{ 0 };
	std::atomic<uint64_t> pending_locate{ NO_LOCATE };
	std::atomic<uint64_t> callbacks{ 0 };
	std::atomic<uint64_t> midi_event_counter{ 0 };
	std::atomic<double> current_sample_rate{ 0.0 };
	std::atomic<bool> audio_running{ false };

	// ---- Track parameter atomics (main -> audio) ----
	std::atomic<float> track_gain[kMaxTracks];
	std::atomic<float> track_pan[kMaxTracks];
	std::atomic<bool> track_mute[kMaxTracks];
	std::atomic<bool> track_solo[kMaxTracks];
	std::atomic<bool> track_armed[kMaxTracks];
	std::atomic<int> track_wave[kMaxTracks];
	std::atomic<float> track_attack[kMaxTracks];
	std::atomic<float> track_decay[kMaxTracks];
	std::atomic<float> track_sustain[kMaxTracks];
	std::atomic<float> track_release[kMaxTracks];

	// ---- Plugin routing atomics (main -> audio) ----
	std::atomic<PluginInstance *> track_instrument[kMaxTracks];
	std::atomic<PluginInstance *> track_inserts[kMaxTracks][kMaxInserts];

	// ---- Telemetry atomics (audio -> main) ----
	std::atomic<float> meter_l[kMaxTracks];
	std::atomic<float> meter_r[kMaxTracks];
	std::atomic<int> playing_clip_id[kMaxTracks];
	std::atomic<int> pending_clip_id[kMaxTracks];
	std::atomic<double> clip_phase[kMaxTracks];
	std::atomic<float> master_peak_l{ 0.0f };
	std::atomic<float> master_peak_r{ 0.0f };

	// ---- Audio-thread state ----
	uint64_t last_beat = std::numeric_limits<uint64_t>::max();
	int click_remaining = 0;
	int click_total = 0;
	double click_phase = 0.0;
	double click_freq = 880.0;
	float click_amp = 0.0f;

	TrackPlay play[kMaxTracks];
	float track_l[kMaxTracks][kMaxBlock] = {};
	float track_r[kMaxTracks][kMaxBlock] = {};
	float master_l[kMaxBlock] = {};
	float master_r[kMaxBlock] = {};
	PluginMidiEvent midi_events[kMaxTracks][kMaxBlockMidiEvents] = {};
	int midi_event_count[kMaxTracks] = {};

	SpscRing<Command, 256> commands;

	// ---- Silent fallback clock ----
	std::thread fallback_thread;
	std::atomic<bool> fallback_running{ false };

	// ---- Main-thread session model ----
	TrackModel tracks[kMaxTracks];
	std::string scene_names[kMaxScenes];
	int track_count_ = 0;
	int scene_count_ = 0;
	std::unordered_map<int, std::shared_ptr<ClipData>> clips;
	std::vector<std::shared_ptr<ClipData>> clip_keepalive;
	int next_clip_id_ = 1;
	std::atomic<uint64_t> clip_revision_{ 0 };

	// ---- Plugins (main thread) ----
	int next_plugin_id_ = 1;
	std::vector<std::unique_ptr<LoadedPlugin>> all_plugins_;
	std::vector<LoadedPlugin *> active_plugins_;
	std::vector<std::unique_ptr<LoadedPlugin>> zombie_plugins_;

	std::atomic<bool> scanning_{ false };
	std::atomic<bool> scan_cancel_{ false };
	std::thread scan_thread_;
	std::mutex scan_mutex_;
	std::vector<AvailablePluginEntry> scan_results_;
	bool scan_results_ready_ = false;
	std::vector<AvailablePluginEntry> available_;

	// ---- MIDI input ----
	std::unique_ptr<MidiInputSlot> midi_slots[kMaxMidiInputs];
	std::vector<std::unique_ptr<MidiInputSlot>> midi_zombies_;
	std::atomic<int> midi_slot_count{ 0 };
	std::atomic<int> midi_enabled_count{ 0 };
	int midi_input_count_ = 0;

	// ---- Misc ----
	std::string last_message_;

	Impl() {
		reset_model();
		for (int t = 0; t < kMaxTracks; ++t) {
			meter_l[t].store(0.0f);
			meter_r[t].store(0.0f);
			playing_clip_id[t].store(-1);
			pending_clip_id[t].store(-1);
			clip_phase[t].store(0.0);
		}
	}

	~Impl() override {
		scan_cancel_.store(true);
		if (scan_thread_.joinable()) {
			scan_thread_.join();
		}
		stop_fallback();
		if (device_manager) {
			device_manager->removeAudioCallback(this);
			device_manager->closeAudioDevice();
			device_manager.reset();
		}
		for (int i = 0; i < kMaxMidiInputs; ++i) {
			if (midi_slots[i]) {
				midi_slots[i]->input.reset();
				midi_slots[i]->enabled = false;
			}
		}
		midi_slot_count.store(0);
		for (auto *lp : active_plugins_) {
			if (lp && lp->instance) {
				lp->instance->closeEditor();
			}
		}
		// Destroy plugins only after the audio thread has been stopped.
		active_plugins_.clear();
		all_plugins_.clear();
		zombie_plugins_.clear();
	}

	void reset_model() {
		for (int t = 0; t < kMaxTracks; ++t) {
			tracks[t] = TrackModel{};
			tracks[t].name = "Track " + std::to_string(t + 1);
			track_gain[t].store(tracks[t].gain);
			track_pan[t].store(0.0f);
			track_mute[t].store(false);
			track_solo[t].store(false);
			track_armed[t].store(false);
			track_wave[t].store(0);
			track_attack[t].store(0.005f);
			track_decay[t].store(0.12f);
			track_sustain[t].store(0.6f);
			track_release[t].store(0.25f);
			track_instrument[t].store(nullptr);
			for (int s = 0; s < kMaxInserts; ++s) {
				track_inserts[t][s].store(nullptr);
			}
		}
		for (int s = 0; s < kMaxScenes; ++s) {
			scene_names[s] = "Scene " + std::to_string(s + 1);
		}
		track_count_ = 0;
		scene_count_ = 0;
	}

	// ========================================================================
	// Command helpers
	// ========================================================================
	void push_command(CmdType type, int track = 0, const void *ptr = nullptr) {
		Command c;
		c.type = type;
		c.track = track;
		c.ptr = ptr;
		commands.push(c);
	}

	void push_note_command(CmdType type, int track, int pitch, float velocity) {
		Command c;
		c.type = type;
		c.track = track;
		c.pitch = pitch;
		c.velocity = velocity;
		commands.push(c);
	}

	void bump_clip_revision() {
		clip_revision_.fetch_add(1, std::memory_order_release);
	}

	bool sync_audio_thread() {
		if (!audio_running.load(std::memory_order_acquire)) {
			return false;
		}
		std::atomic<bool> ack{ false };
		push_command(CmdType::Sync, 0, &ack);
		for (int i = 0; i < 400; ++i) {
			if (ack.load(std::memory_order_acquire)) {
				return true;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		return false;
	}

	// ========================================================================
	// Fallback clock / audio device callbacks
	// ========================================================================
	void stop_fallback() {
		fallback_running.store(false, std::memory_order_release);
		if (fallback_thread.joinable()) {
			fallback_thread.join();
		}
		audio_running.store(false, std::memory_order_release);
	}

	bool start() {
		if (device_manager) {
			return true;
		}
		auto manager = std::make_unique<juce::AudioDeviceManager>();
		const juce::String error = manager->initialiseWithDefaultDevices(0, 2);
		if (error.isNotEmpty()) {
			device_manager_error = error.toStdString();
			stop_fallback();
			current_sample_rate.store(0.0, std::memory_order_relaxed);
			fallback_running.store(true, std::memory_order_release);
			audio_running.store(true, std::memory_order_release);
			Impl *impl = this;
			impl->fallback_thread = std::thread([impl]() {
				using clock = std::chrono::steady_clock;
				auto next = clock::now();
				while (impl->fallback_running.load(std::memory_order_acquire)) {
					impl->render_block(nullptr, 0, kFallbackBlock);
					impl->callbacks.fetch_add(1, std::memory_order_relaxed);
					next += std::chrono::microseconds((long long)(kFallbackBlock * 1e6 / kFallbackSampleRate));
					std::this_thread::sleep_until(next);
				}
			});
			return false;
		}
		device_manager_error.clear();
		manager->addAudioCallback(this);
		device_manager = std::move(manager);
		return true;
	}

	void shutdown() {
		stop_fallback();
		if (device_manager) {
			device_manager->removeAudioCallback(this);
			device_manager->closeAudioDevice();
			device_manager.reset();
		}
	}

	// ========================================================================
	// Audio-thread renderer. Never allocates, locks or touches Godot.
	// ========================================================================
	void trigger_click(uint64_t beat_index, int sample_rate) {
		click_total = std::max(1, (int)(sample_rate * 0.035));
		click_remaining = click_total;
		click_phase = 0.0;
		const bool accent = (beat_index % 4) == 0;
		click_freq = accent ? 1320.0 : 880.0;
		click_amp = accent ? 1.0f : 0.8f;
	}

	void synth_note_on(int t, int pitch, float vel) {
		TrackPlay &tp = play[t];
		int chosen = -1;
		for (int i = 0; i < kMaxVoices; ++i) {
			const int idx = (tp.next_voice + i) % kMaxVoices;
			if (!tp.voices[idx].active) {
				chosen = idx;
				break;
			}
		}
		if (chosen < 0) {
			chosen = tp.next_voice % kMaxVoices;
		}
		tp.next_voice = (chosen + 1) % kMaxVoices;
		Voice &v = tp.voices[chosen];
		v.active = true;
		v.pitch = pitch;
		v.velocity = std::clamp(vel, 0.0f, 1.0f);
		v.phase = 0.0;
		const double sr = current_sample_rate.load(std::memory_order_relaxed) > 0.0
				? current_sample_rate.load(std::memory_order_relaxed)
				: kFallbackSampleRate;
		const double freq = 440.0 * std::pow(2.0, ((double)pitch - 69.0) / 12.0);
		v.phase_inc = freq / sr;
		v.env = 0.0f;
		v.release_dec = 0.0f;
		v.stage = 0;
		v.rng = 0x9E3779B9u ^ (uint32_t)(pitch * 2654435761u) ^ (uint32_t)(tp.next_voice + 1);
	}

	void synth_note_off(int t, int pitch) {
		TrackPlay &tp = play[t];
		const double sr = current_sample_rate.load(std::memory_order_relaxed) > 0.0
				? current_sample_rate.load(std::memory_order_relaxed)
				: kFallbackSampleRate;
		const float rel = std::max(0.005f, track_release[t].load(std::memory_order_relaxed));
		for (int i = 0; i < kMaxVoices; ++i) {
			Voice &v = tp.voices[i];
			if (v.active && v.pitch == pitch && v.stage != 3) {
				v.release_dec = v.env / (rel * (float)sr);
				v.stage = 3;
			}
		}
	}

	void synth_all_off(int t) {
		TrackPlay &tp = play[t];
		for (int i = 0; i < kMaxVoices; ++i) {
			tp.voices[i].active = false;
		}
	}

	void push_midi_event(int t, int offset, uint8_t a, uint8_t b, uint8_t c_byte, uint8_t size) {
		const int idx = midi_event_count[t];
		if (idx >= kMaxBlockMidiEvents) {
			return;
		}
		PluginMidiEvent &ev = midi_events[t][idx];
		ev.sample_offset = std::max(0, offset);
		ev.size = size;
		ev.data[0] = a;
		ev.data[1] = b;
		ev.data[2] = c_byte;
		midi_event_count[t] = idx + 1;
	}

	void play_note_on(int t, int pitch, float vel, int offset) {
		pitch = std::clamp(pitch, 0, 127);
		const uint8_t v = (uint8_t)std::clamp((int)std::lround(vel * 127.0f), 1, 127);
		push_midi_event(t, offset, 0x90, (uint8_t)pitch, v, 3);
		if (!track_instrument[t].load(std::memory_order_acquire)) {
			synth_note_on(t, pitch, vel);
		}
	}

	void play_note_off(int t, int pitch, int offset) {
		pitch = std::clamp(pitch, 0, 127);
		push_midi_event(t, offset, 0x80, (uint8_t)pitch, 0, 3);
		if (!track_instrument[t].load(std::memory_order_acquire)) {
			synth_note_off(t, pitch);
		}
	}

	void stop_clip_now(int t) {
		TrackPlay &tp = play[t];
		for (int p = 0; p < 128; ++p) {
			if (tp.sounding[p]) {
				tp.sounding[p] = false;
				play_note_off(t, p, 0);
			}
		}
		tp.clip = nullptr;
		tp.audio_finished = false;
	}

	void request_launch(int t, const ClipData *clip, double b0) {
		TrackPlay &tp = play[t];
		const bool is_launch = clip != nullptr;
		const bool is_playing = playing.load(std::memory_order_relaxed);
		if (is_launch && !is_playing) {
			playing.store(true, std::memory_order_relaxed);
		}
		const int q = launch_quantize.load(std::memory_order_relaxed);
		double at = b0;
		if (is_playing || is_launch) {
			if (q > 0) {
				const double rem = std::fmod(std::max(0.0, b0), (double)q);
				if (rem > 1e-6 && (double)q - rem > 1e-6) {
					at = b0 + ((double)q - rem);
				}
			}
		}
		tp.pending = clip;
		tp.pending_stop = !is_launch;
		tp.has_pending = true;
		tp.pending_at = at;
	}

	void apply_pending(int t) {
		TrackPlay &tp = play[t];
		// Release any sounding notes from the previous clip.
		for (int p = 0; p < 128; ++p) {
			if (tp.sounding[p]) {
				tp.sounding[p] = false;
				play_note_off(t, p, 0);
			}
		}
		if (tp.pending_stop || !tp.pending) {
			tp.clip = nullptr;
		} else {
			tp.clip = tp.pending;
			tp.start_beat = tp.pending_at;
			tp.event_cursor = tp.pending_at;
			tp.audio_pos = 0.0;
			tp.audio_finished = false;
		}
		tp.pending = nullptr;
		tp.has_pending = false;
		tp.pending_stop = false;
	}

	void schedule_clip_events(int t, double b0, double bps, int n) {
		TrackPlay &tp = play[t];
		const ClipData *c = tp.clip;
		if (!c) {
			return;
		}
		const double b1 = b0 + (double)n * bps;
		if (!tp.has_pending && std::abs(tp.event_cursor - b0) > 0.5) {
			tp.event_cursor = b0;
		}
		double sched_start = std::max(tp.event_cursor, tp.start_beat);
		double clip_end = std::numeric_limits<double>::max();
		if (!c->loop) {
			clip_end = tp.start_beat + std::max(0.05, c->length);
		}
		double sched_end = std::min(b1, clip_end);
		if (tp.has_pending && tp.pending_at < sched_end) {
			sched_end = std::max(sched_start, tp.pending_at);
		}
		if (sched_end <= sched_start) {
			tp.event_cursor = std::max(tp.event_cursor, sched_end);
			return;
		}
		tp.event_cursor = sched_end;

		if (c->type != ClipType::Midi || c->notes.empty()) {
			return;
		}

		const double len = c->length > 0.05 ? c->length : 4.0;
		int kmin = 0;
		int kmax = 0;
		if (c->loop) {
			kmin = (int)std::floor((sched_start - tp.start_beat) / len) - 1;
			kmax = (int)std::floor((sched_end - tp.start_beat) / len);
		}

		bool active_at_start[128] = {};
		ScheduledEvent evs[1024];
		int ev_count = 0;

		for (int k = kmin; k <= kmax; ++k) {
			const double base = tp.start_beat + (double)k * len;
			if (base + len < sched_start - 1e-9 || base > sched_end + 1e-9) {
				continue;
			}
			for (const MidiNoteData &note : c->notes) {
				const double ns = base + note.start;
				double ne = ns + std::max(0.02, note.length);
				const double cycle_end = base + len;
				if (ne > cycle_end) {
					ne = cycle_end;
				}
				if (!c->loop && ne > clip_end) {
					ne = clip_end;
				}
				const int pitch = std::clamp(note.pitch, 0, 127);
				if (ns < sched_start - 1e-9 && ne > sched_start + 1e-9) {
					active_at_start[pitch] = true;
				}
				if (ev_count < 1020) {
					if (ns >= sched_start - 1e-9 && ns < sched_end - 1e-9) {
						evs[ev_count++] = { ns, pitch, note.velocity, true };
					}
					if (ne > sched_start + 1e-9 && ne <= sched_end + 1e-9) {
						evs[ev_count++] = { ne, pitch, note.velocity, false };
					}
				}
			}
		}

		auto offset_of = [b0, bps, n](double beat) -> int {
			const double off = (beat - b0) / (bps > 1e-12 ? bps : 1e-12);
			if (off <= 0.0) {
				return 0;
			}
			const int i = (int)std::llround(off);
			return std::clamp(i, 0, n - 1);
		};

		// Notes that span the block start (or already sounding notes that ended).
		for (int p = 0; p < 128; ++p) {
			if (active_at_start[p] != tp.sounding[p]) {
				tp.sounding[p] = active_at_start[p];
				if (active_at_start[p]) {
					play_note_on(t, p, 0.8f, 0);
				} else {
					play_note_off(t, p, 0);
				}
			}
		}

		std::sort(evs, evs + ev_count, [](const ScheduledEvent &a, const ScheduledEvent &b) {
			if (a.beat != b.beat) {
				return a.beat < b.beat;
			}
			if (a.on != b.on) {
				return !a.on; // note-offs before note-ons at the same time
			}
			return a.pitch < b.pitch;
		});

		for (int i = 0; i < ev_count; ++i) {
			const ScheduledEvent &e = evs[i];
			const int off = offset_of(e.beat);
			if (e.on) {
				tp.sounding[e.pitch] = true;
				play_note_on(t, e.pitch, e.velocity, off);
			} else {
				tp.sounding[e.pitch] = false;
				play_note_off(t, e.pitch, off);
			}
		}
	}

	void render_chunk(float *const *outputs, int num_outputs, int n, int out_offset) {
		const double sr = current_sample_rate.load(std::memory_order_relaxed) > 0.0
				? current_sample_rate.load(std::memory_order_relaxed)
				: kFallbackSampleRate;
		const double tempo = std::clamp(bpm.load(std::memory_order_relaxed), kMinBpm, kMaxBpm);
		const double bps = tempo / (60.0 * sr); // beats per sample

		uint64_t pos = position_samples.load(std::memory_order_relaxed);
		double b0 = (double)pos * bps;

		for (int t = 0; t < kMaxTracks; ++t) {
			midi_event_count[t] = 0;
		}

		// ---- Commands from the main thread ----
		Command cmd;
		while (commands.pop(cmd)) {
			switch (cmd.type) {
				case CmdType::Launch: {
					const ClipData *clip = (const ClipData *)cmd.ptr;
					if (cmd.track >= 0 && cmd.track < kMaxTracks) {
						request_launch(cmd.track, clip, b0);
					}
					break;
				}
				case CmdType::StopTrack: {
					if (cmd.track >= 0 && cmd.track < kMaxTracks) {
						request_launch(cmd.track, nullptr, b0);
					}
					break;
				}
				case CmdType::StopAll: {
					for (int t = 0; t < kMaxTracks; ++t) {
						request_launch(t, nullptr, b0);
					}
					break;
				}
				case CmdType::ResetTrackSound: {
					if (cmd.track >= 0 && cmd.track < kMaxTracks) {
						TrackPlay &tp = play[cmd.track];
						for (int p = 0; p < 128; ++p) {
							if (tp.sounding[p]) {
								tp.sounding[p] = false;
								play_note_off(cmd.track, p, 0);
							}
						}
						synth_all_off(cmd.track);
					}
					break;
				}
				case CmdType::Sync: {
					auto *ack = (std::atomic<bool> *)cmd.ptr;
					if (ack) {
						ack->store(true, std::memory_order_release);
					}
					break;
				}
				case CmdType::UpdateClip: {
					const ClipData *updated = (const ClipData *)cmd.ptr;
					if (updated) {
						for (int t = 0; t < kMaxTracks; ++t) {
							TrackPlay &tp = play[t];
							bool playing_this = false;
							if (tp.clip && tp.clip->id == updated->id) {
								tp.clip = updated;
								playing_this = true;
							}
							if (tp.pending && tp.pending->id == updated->id) {
								tp.pending = updated;
							}
							if (playing_this) {
								// Release notes from the old snapshot so removed notes
								// cannot get stuck, then let schedule_clip_events rebuild
								// the sounding state from the new snapshot at the current beat.
								for (int p = 0; p < 128; ++p) {
									if (tp.sounding[p]) {
										tp.sounding[p] = false;
										play_note_off(t, p, 0);
									}
								}
								synth_all_off(t);
								tp.event_cursor = b0;
							}
						}
					}
					break;
				}
				case CmdType::PreviewNoteOn: {
					if (cmd.track >= 0 && cmd.track < kMaxTracks) {
						play_note_on(cmd.track, cmd.pitch, cmd.velocity, 0);
					}
					break;
				}
				case CmdType::PreviewNoteOff: {
					if (cmd.track >= 0 && cmd.track < kMaxTracks) {
						play_note_off(cmd.track, cmd.pitch, 0);
					}
					break;
				}
			}
		}

		// ---- Locate ----
		const uint64_t pending = pending_locate.exchange(NO_LOCATE, std::memory_order_acq_rel);
		if (pending != NO_LOCATE) {
			pos = pending;
			b0 = (double)pos * bps;
			last_beat = std::numeric_limits<uint64_t>::max();
			click_remaining = 0;
			for (int t = 0; t < kMaxTracks; ++t) {
				TrackPlay &tp = play[t];
				for (int p = 0; p < 128; ++p) {
					if (tp.sounding[p]) {
						tp.sounding[p] = false;
						play_note_off(t, p, 0);
					}
				}
				synth_all_off(t);
				if (tp.clip) {
					tp.start_beat = b0;
					tp.event_cursor = b0;
					tp.audio_pos = 0.0;
					tp.audio_finished = false;
				}
			}
		}
		const double b1 = b0 + (double)n * bps;

		// ---- Apply due launches/stops ----
		for (int t = 0; t < kMaxTracks; ++t) {
			TrackPlay &tp = play[t];
			if (tp.has_pending && tp.pending_at <= b0 + 1e-6) {
				apply_pending(t);
			}
			if (tp.clip && tp.audio_finished) {
				tp.clip = nullptr;
				tp.audio_finished = false;
			}
			if (tp.clip && tp.clip->type == ClipType::Midi && !tp.clip->loop) {
				if (b0 >= tp.start_beat + std::max(0.05, tp.clip->length) - 1e-9) {
					stop_clip_now(t);
				}
			}
		}

		const bool is_playing = playing.load(std::memory_order_relaxed);

		// ---- Live MIDI input (from hardware devices, armed tracks) ----
		{
			const int slots = std::min(kMaxMidiInputs, midi_slot_count.load(std::memory_order_acquire));
			for (int s = 0; s < slots; ++s) {
				MidiInputSlot *slot = midi_slots[s].get();
				if (!slot) {
					continue;
				}
				LiveMidiMsg msg;
				int drained = 0;
				while (drained < kMaxLiveMidiDrain && slot->ring.pop(msg)) {
					++drained;
					if (msg.size < 2) {
						continue;
					}
					const uint8_t status = msg.data[0] & 0xF0;
					const int pitch = msg.data[1] & 0x7F;
					const float vel = msg.size >= 3 ? (float)(msg.data[2] & 0x7F) / 127.0f : 0.8f;
					const bool note_on = (status == 0x90) && vel > 0.0f;
					const bool note_off = (status == 0x80) || (status == 0x90 && vel <= 0.0f);
					if (!note_on && !note_off) {
						continue;
					}
					midi_event_counter.fetch_add(1, std::memory_order_relaxed);
					for (int t = 0; t < kMaxTracks; ++t) {
						if (!track_armed[t].load(std::memory_order_relaxed)) {
							continue;
						}
						if (note_on) {
							play_note_on(t, pitch, vel, 0);
						} else {
							play_note_off(t, pitch, 0);
						}
					}
				}
			}
		}

		// ---- MIDI clip scheduling ----
		if (is_playing) {
			for (int t = 0; t < kMaxTracks; ++t) {
				schedule_clip_events(t, b0, bps, n);
			}
		}

		// Synth parameters snapshot for this chunk.
		int waves[kMaxTracks];
		float atk_step[kMaxTracks];
		float dec_step[kMaxTracks];
		float sus[kMaxTracks];
		for (int t = 0; t < kMaxTracks; ++t) {
			waves[t] = std::clamp(track_wave[t].load(std::memory_order_relaxed), 0, 4);
			const float a = std::max(0.001f, track_attack[t].load(std::memory_order_relaxed));
			const float d = std::max(0.001f, track_decay[t].load(std::memory_order_relaxed));
			sus[t] = std::clamp(track_sustain[t].load(std::memory_order_relaxed), 0.0f, 1.0f);
			atk_step[t] = 1.0f / (a * (float)sr);
			dec_step[t] = (1.0f - sus[t]) / (d * (float)sr * 4.0f);
		}

		// ---- Per-sample voice + audio clip rendering ----
		double b_now = b0;
		const double audio_step_base = 1.0 / sr;
		for (int i = 0; i < n; ++i) {
			for (int t = 0; t < kMaxTracks; ++t) {
				TrackPlay &tp = play[t];
				float sum = 0.0f;
				if (!track_instrument[t].load(std::memory_order_relaxed)) {
					for (int v = 0; v < kMaxVoices; ++v) {
						Voice &voice = tp.voices[v];
						if (!voice.active) {
							continue;
						}
						float s = 0.0f;
						switch (waves[t]) {
							case 0:
								s = (float)std::sin(kTwoPi * voice.phase);
								break;
							case 1:
								s = (float)(2.0 * voice.phase - 1.0);
								break;
							case 2:
								s = (voice.phase < 0.5) ? 1.0f : -1.0f;
								break;
							case 3:
								s = (float)(1.0 - 4.0 * std::abs(voice.phase - 0.5));
								break;
							default: {
								voice.rng ^= voice.rng << 13;
								voice.rng ^= voice.rng >> 17;
								voice.rng ^= voice.rng << 5;
								s = ((float)(voice.rng & 0xFFFFFFu) / 8388608.0f) - 1.0f;
								break;
							}
						}
						sum += s * voice.env * voice.velocity * 0.22f;

						voice.phase += voice.phase_inc;
						if (voice.phase >= 1.0) {
							voice.phase -= 1.0;
						}
						switch (voice.stage) {
							case 0:
								voice.env += atk_step[t];
								if (voice.env >= 1.0f) {
									voice.env = 1.0f;
									voice.stage = 1;
								}
								break;
							case 1:
								voice.env -= dec_step[t];
								if (voice.env <= sus[t]) {
									voice.env = sus[t];
									voice.stage = 2;
								}
								break;
							case 2:
								break;
							default:
								voice.env -= voice.release_dec;
								if (voice.env <= 0.0f) {
									voice.env = 0.0f;
									voice.active = false;
								}
								break;
						}
					}
				}
				float l = sum;
				float r = sum;

				if (is_playing && tp.clip && tp.clip->type == ClipType::Audio && !tp.clip->audio_l.empty()) {
					const ClipData *c = tp.clip;
					const bool in_range = b_now >= tp.start_beat - 1e-9 &&
							!(tp.has_pending && b_now >= tp.pending_at - 1e-9);
					if (in_range) {
						const size_t size = c->audio_l.size();
						if (tp.audio_pos < (double)size) {
							const size_t idx = (size_t)tp.audio_pos;
							l += c->audio_l[idx];
							r += c->audio_r[idx];
						}
						tp.audio_pos += c->audio_sr * audio_step_base;
						if (tp.audio_pos >= (double)size) {
							if (c->loop) {
								tp.audio_pos = std::fmod(tp.audio_pos, (double)size);
							} else {
								tp.audio_pos = (double)size;
								tp.audio_finished = true;
							}
						}
					}
				}
				track_l[t][i] = l;
				track_r[t][i] = r;
			}
			if (is_playing) {
				b_now += bps;
			}
		}

		// ---- Plugin processing (instrument + inserts) ----
		const double seconds0 = b0 * 60.0 / tempo;
		for (int t = 0; t < kMaxTracks; ++t) {
			PluginInstance *inst = track_instrument[t].load(std::memory_order_acquire);
			if (inst) {
				std::memset(track_l[t], 0, sizeof(float) * (size_t)n);
				std::memset(track_r[t], 0, sizeof(float) * (size_t)n);
				if (!inst->bypass_flag.load(std::memory_order_relaxed)) {
					inst->setTransport(is_playing, tempo, b0, seconds0);
					inst->process(track_l[t], track_r[t], n, midi_events[t], midi_event_count[t]);
				}
			}
			for (int s = 0; s < kMaxInserts; ++s) {
				PluginInstance *fx = track_inserts[t][s].load(std::memory_order_acquire);
				if (fx && !fx->bypass_flag.load(std::memory_order_relaxed)) {
					fx->setTransport(is_playing, tempo, b0, seconds0);
					fx->process(track_l[t], track_r[t], n, nullptr, 0);
				}
			}
		}

		// ---- Mixer ----
		bool any_solo = false;
		for (int t = 0; t < kMaxTracks; ++t) {
			if (track_solo[t].load(std::memory_order_relaxed)) {
				any_solo = true;
				break;
			}
		}
		std::memset(master_l, 0, sizeof(float) * (size_t)n);
		std::memset(master_r, 0, sizeof(float) * (size_t)n);
		for (int t = 0; t < kMaxTracks; ++t) {
			const float gain = std::clamp(track_gain[t].load(std::memory_order_relaxed), 0.0f, 2.0f);
			const float pan = std::clamp(track_pan[t].load(std::memory_order_relaxed), -1.0f, 1.0f);
			const bool mute = track_mute[t].load(std::memory_order_relaxed);
			const bool solo = track_solo[t].load(std::memory_order_relaxed);
			const float eff = (mute || (any_solo && !solo)) ? 0.0f : gain;
			const float angle = (pan + 1.0f) * 0.25f * (float)juce::MathConstants<double>::pi;
			const float gl = eff * std::cos(angle) * 1.41421356f;
			const float gr = eff * std::sin(angle) * 1.41421356f;
			float peak_l = 0.0f;
			float peak_r = 0.0f;
			float *tl = track_l[t];
			float *tr = track_r[t];
			for (int i = 0; i < n; ++i) {
				const float l = tl[i] * gl;
				const float r = tr[i] * gr;
				const float al = std::abs(l);
				const float ar = std::abs(r);
				if (al > peak_l) {
					peak_l = al;
				}
				if (ar > peak_r) {
					peak_r = ar;
				}
				master_l[i] += l;
				master_r[i] += r;
			}
			const float prev_l = meter_l[t].load(std::memory_order_relaxed) * 0.90f;
			const float prev_r = meter_r[t].load(std::memory_order_relaxed) * 0.90f;
			meter_l[t].store(std::max(peak_l, prev_l), std::memory_order_relaxed);
			meter_r[t].store(std::max(peak_r, prev_r), std::memory_order_relaxed);
		}

		const float mg = std::clamp(master_gain.load(std::memory_order_relaxed), 0.0f, 1.5f);
		const bool metro = metronome.load(std::memory_order_relaxed);
		const float metro_gain = metronome_gain.load(std::memory_order_relaxed);
		float mpeak_l = 0.0f;
		float mpeak_r = 0.0f;

		for (int i = 0; i < n; ++i) {
			float l = master_l[i] * mg;
			float r = master_r[i] * mg;
			if (is_playing && metro) {
				const double beat_pos = b0 + (double)i * bps;
				const uint64_t beat_index = (uint64_t)std::floor(std::max(0.0, beat_pos) + 1e-9);
				if (beat_index != last_beat) {
					last_beat = beat_index;
					trigger_click(beat_index, (int)sr);
				}
			}
			if (click_remaining > 0) {
				const float env = (float)click_remaining / (float)click_total;
				const float sample = (float)std::sin(click_phase) * env * env * click_amp * metro_gain;
				click_phase += kTwoPi * click_freq / sr;
				--click_remaining;
				l += sample;
				r += sample;
			}
			const float al = std::abs(l);
			const float ar = std::abs(r);
			if (al > mpeak_l) {
				mpeak_l = al;
			}
			if (ar > mpeak_r) {
				mpeak_r = ar;
			}
			if (outputs) {
				if (num_outputs == 1) {
					outputs[0][out_offset + i] = std::clamp((l + r) * 0.5f, -1.0f, 1.0f);
				} else {
					if (num_outputs > 0) {
						outputs[0][out_offset + i] = std::clamp(l, -1.0f, 1.0f);
					}
					if (num_outputs > 1) {
						outputs[1][out_offset + i] = std::clamp(r, -1.0f, 1.0f);
					}
				}
			}
		}

		const float prev_ml = master_peak_l.load(std::memory_order_relaxed) * 0.90f;
		const float prev_mr = master_peak_r.load(std::memory_order_relaxed) * 0.90f;
		master_peak_l.store(std::max(mpeak_l, prev_ml), std::memory_order_relaxed);
		master_peak_r.store(std::max(mpeak_r, prev_mr), std::memory_order_relaxed);

		// ---- Publish session telemetry ----
		for (int t = 0; t < kMaxTracks; ++t) {
			const TrackPlay &tp = play[t];
			playing_clip_id[t].store(tp.clip ? tp.clip->id : -1, std::memory_order_relaxed);
			pending_clip_id[t].store((tp.has_pending && tp.pending) ? tp.pending->id : -1, std::memory_order_relaxed);
			clip_phase[t].store(tp.clip ? (b1 - tp.start_beat) : 0.0, std::memory_order_relaxed);
		}

		if (is_playing) {
			pos += (uint64_t)n;
			position_samples.store(pos, std::memory_order_relaxed);
		}
	}

	void render_block(float *const *outputs, int num_outputs, int num_samples) {
		int offset = 0;
		while (offset < num_samples) {
			const int n = std::min(kMaxBlock, num_samples - offset);
			render_chunk(outputs, num_outputs, n, offset);
			offset += n;
		}
	}

	// juce::AudioIODeviceCallback
	void audioDeviceIOCallbackWithContext(const float *const *, int, float *const *output_channel_data,
			int num_output_channels, int num_samples, const juce::AudioIODeviceCallbackContext &) override {
		render_block(output_channel_data, num_output_channels, num_samples);
		callbacks.fetch_add(1, std::memory_order_relaxed);
	}

	void audioDeviceAboutToStart(juce::AudioIODevice *device) override {
		const double sr = device->getCurrentSampleRate();
		current_sample_rate.store(sr, std::memory_order_relaxed);
		audio_running.store(true, std::memory_order_release);
		last_beat = std::numeric_limits<uint64_t>::max();
		click_remaining = 0;
		// Re-prepare hosted plugins for the device sample rate. Safe here: the
		// audio callback has not started yet.
		if (sr > 0.0) {
			for (auto *lp : active_plugins_) {
				if (lp && lp->instance) {
					lp->instance->prepare(sr, kMaxBlock);
				}
			}
		}
	}

	void audioDeviceStopped() override {
		click_remaining = 0;
		audio_running.store(false, std::memory_order_release);
	}

	// ========================================================================
	// Plugin helpers (main thread)
	// ========================================================================
	LoadedPlugin *find_loaded(int id) {
		for (auto *lp : active_plugins_) {
			if (lp && lp->id == id) {
				return lp;
			}
		}
		return nullptr;
	}

	double current_rate() const {
		const double r = current_sample_rate.load(std::memory_order_relaxed);
		return r > 0.0 ? r : kFallbackSampleRate;
	}

	void merge_scan_results() {
		std::vector<AvailablePluginEntry> results;
		{
			std::lock_guard<std::mutex> lock(scan_mutex_);
			if (!scan_results_ready_) {
				return;
			}
			scan_results_ready_ = false;
			results.swap(scan_results_);
		}
		available_ = std::move(results);
		last_message_ = "Scan complete: " + std::to_string(available_.size()) + " plugin(s) found";
	}

	// ========================================================================
	// Session model helpers (main thread)
	// ========================================================================
	ClipData *find_clip(int clip_id) const {
		auto it = clips.find(clip_id);
		return it == clips.end() ? nullptr : it->second.get();
	}

	ClipData *clip_at(int track, int scene) const {
		for (const auto &kv : clips) {
			if (kv.second && kv.second->track == track && kv.second->scene == scene) {
				return kv.second.get();
			}
		}
		return nullptr;
	}

	void remove_clip(int clip_id) {
		auto it = clips.find(clip_id);
		if (it == clips.end()) {
			return;
		}
		ClipData *c = it->second.get();
		if (c->track >= 0 && c->track < kMaxTracks) {
			// The audio thread may still reference this clip; stop the track.
			push_command(CmdType::StopTrack, c->track, nullptr);
		}
		clips.erase(it);
		bump_clip_revision();
	}

	void unload_all_plugins_for_reset() {
		for (int t = 0; t < kMaxTracks; ++t) {
			tracks[t].instrument_plugin = -1;
			for (int s = 0; s < kMaxInserts; ++s) {
				tracks[t].inserts[s] = -1;
			}
			track_instrument[t].store(nullptr, std::memory_order_release);
			for (int s = 0; s < kMaxInserts; ++s) {
				track_inserts[t][s].store(nullptr, std::memory_order_release);
			}
			push_command(CmdType::ResetTrackSound, t, nullptr);
		}
		for (auto *lp : active_plugins_) {
			if (lp && lp->instance) {
				lp->instance->closeEditor();
			}
		}
		active_plugins_.clear();
		for (auto &up : all_plugins_) {
			if (up) {
				zombie_plugins_.push_back(std::move(up));
			}
		}
		all_plugins_.clear();
	}

	void clear_all() {
		playing.store(false, std::memory_order_relaxed);
		push_command(CmdType::StopAll);
		pending_locate.store(0, std::memory_order_release);
		sync_audio_thread();
		position_samples.store(0, std::memory_order_relaxed);
		clips.clear();
		unload_all_plugins_for_reset();
		reset_model();
		for (int t = 0; t < kMaxTracks; ++t) {
			meter_l[t].store(0.0f);
			meter_r[t].store(0.0f);
			playing_clip_id[t].store(-1);
			pending_clip_id[t].store(-1);
			clip_phase[t].store(0.0);
		}
		master_peak_l.store(0.0f);
		master_peak_r.store(0.0f);
		bump_clip_revision();
	}

	int create_clip_internal(int track, int scene, ClipType type, const char *name, double length_beats) {
		if (track < 0 || track >= kMaxTracks || scene < 0 || scene >= kMaxScenes) {
			return -1;
		}
		if (ClipData *old = clip_at(track, scene)) {
			remove_clip(old->id);
		}
		auto c = std::make_shared<ClipData>();
		c->id = next_clip_id_++;
		c->track = track;
		c->scene = scene;
		c->type = type;
		c->name = name ? name : "Clip";
		c->length = length_beats > 0.05 ? length_beats : 4.0;
		c->loop = true;
		ClipData *raw = c.get();
		clips[c->id] = c;
		clip_keepalive.push_back(c);
		bump_clip_revision();
		return raw->id;
	}

	bool load_audio_file(const std::string &path, std::vector<float> *l, std::vector<float> *r, double *sr_out) {
		juce::AudioFormatManager fm;
		fm.registerBasicFormats();
		juce::File file{ juce::String(path) };
		if (!file.existsAsFile()) {
			return false;
		}
		std::unique_ptr<juce::AudioFormatReader> reader(fm.createReaderFor(file));
		if (!reader || reader->lengthInSamples <= 0) {
			return false;
		}
		const juce::int64 total = std::min<juce::int64>(reader->lengthInSamples, (juce::int64)(48000.0 * 600.0));
		juce::AudioBuffer<float> buf(2, (int)total);
		buf.clear();
		reader->read(&buf, 0, (int)total, 0, true, true);
		l->assign((size_t)total, 0.0f);
		r->assign((size_t)total, 0.0f);
		const float *src_l = buf.getReadPointer(0);
		const float *src_r = buf.getNumChannels() > 1 ? buf.getReadPointer(1) : src_l;
		std::memcpy(l->data(), src_l, sizeof(float) * (size_t)total);
		std::memcpy(r->data(), src_r, sizeof(float) * (size_t)total);
		*sr_out = reader->sampleRate > 0.0 ? reader->sampleRate : 48000.0;
		return true;
	}

	// ========================================================================
	// Model setters (shared by the public Engine API, demo and project load)
	// ========================================================================
	void pause() {
		playing.store(false, std::memory_order_relaxed);
	}

	void locate_beats(double beats) {
		const double sr = current_rate();
		const double tempo = bpm.load(std::memory_order_relaxed);
		const double clamped = std::max(0.0, beats);
		pending_locate.store((uint64_t)std::llround(clamped * 60.0 / tempo * sr), std::memory_order_release);
	}

	void set_tempo(double value) {
		bpm.store(std::clamp(value, kMinBpm, kMaxBpm), std::memory_order_relaxed);
	}

	void set_metronome(bool enabled) {
		metronome.store(enabled, std::memory_order_relaxed);
	}

	void set_metronome_gain(float gain) {
		metronome_gain.store(std::clamp(gain, 0.0f, 1.0f), std::memory_order_relaxed);
	}

	void set_master_gain(float gain) {
		master_gain.store(std::clamp(gain, 0.0f, 1.5f), std::memory_order_relaxed);
	}

	void set_launch_quantize(int beats) {
		launch_quantize.store(std::clamp(beats, 0, 16), std::memory_order_relaxed);
	}

	void set_track_name(int track, const char *name) {
		if (track < 0 || track >= kMaxTracks) {
			return;
		}
		tracks[track].name = name ? name : "";
	}

	void set_track_gain(int track, float gain) {
		if (track < 0 || track >= kMaxTracks) {
			return;
		}
		gain = std::clamp(gain, 0.0f, 2.0f);
		tracks[track].gain = gain;
		track_gain[track].store(gain, std::memory_order_relaxed);
	}

	void set_track_pan(int track, float pan) {
		if (track < 0 || track >= kMaxTracks) {
			return;
		}
		pan = std::clamp(pan, -1.0f, 1.0f);
		tracks[track].pan = pan;
		track_pan[track].store(pan, std::memory_order_relaxed);
	}

	void set_track_mute(int track, bool mute) {
		if (track < 0 || track >= kMaxTracks) {
			return;
		}
		tracks[track].mute = mute;
		track_mute[track].store(mute, std::memory_order_relaxed);
	}

	void set_track_solo(int track, bool solo) {
		if (track < 0 || track >= kMaxTracks) {
			return;
		}
		tracks[track].solo = solo;
		track_solo[track].store(solo, std::memory_order_relaxed);
	}

	void set_track_armed(int track, bool armed) {
		if (track < 0 || track >= kMaxTracks) {
			return;
		}
		tracks[track].armed = armed;
		track_armed[track].store(armed, std::memory_order_relaxed);
	}

	void set_track_synth(int track, int wave, float attack, float decay, float sustain, float release) {
		if (track < 0 || track >= kMaxTracks) {
			return;
		}
		TrackModel &m = tracks[track];
		m.wave = std::clamp(wave, 0, 4);
		m.attack = std::clamp(attack, 0.001f, 5.0f);
		m.decay = std::clamp(decay, 0.001f, 5.0f);
		m.sustain = std::clamp(sustain, 0.0f, 1.0f);
		m.release = std::clamp(release, 0.005f, 8.0f);
		track_wave[track].store(m.wave, std::memory_order_relaxed);
		track_attack[track].store(m.attack, std::memory_order_relaxed);
		track_decay[track].store(m.decay, std::memory_order_relaxed);
		track_sustain[track].store(m.sustain, std::memory_order_relaxed);
		track_release[track].store(m.release, std::memory_order_relaxed);
	}

	int add_scene(const char *name) {
		if (scene_count_ >= kMaxScenes) {
			return -1;
		}
		const int s = scene_count_++;
		scene_names[s] = name ? name : ("Scene " + std::to_string(s + 1));
		return s;
	}

	int create_midi_clip(int track, int scene, const char *name, double length_beats) {
		return create_clip_internal(track, scene, ClipType::Midi, name, length_beats);
	}

	void add_midi_note(int clip_id, double start_beats, double length_beats, int pitch, float velocity) {
		ClipData *c = find_clip(clip_id);
		if (!c) {
			return;
		}
		MidiNoteData n;
		n.start = std::max(0.0, start_beats);
		n.length = std::max(0.02, length_beats);
		n.pitch = std::clamp(pitch, 0, 127);
		n.velocity = std::clamp(velocity, 0.01f, 1.0f);
		c->notes.push_back(n);
		bump_clip_revision();
	}

	int create_audio_clip(int track, int scene, const char *name, const char *path) {
		if (track < 0 || track >= kMaxTracks || scene < 0 || scene >= kMaxScenes) {
			return -1;
		}
		std::vector<float> l;
		std::vector<float> r;
		double sr = 48000.0;
		if (!path || !load_audio_file(path, &l, &r, &sr)) {
			last_message_ = std::string("Could not load audio file: ") + (path ? path : "(none)");
			return -1;
		}
		const int id = create_clip_internal(track, scene, ClipType::Audio, name, 4.0);
		if (ClipData *c = find_clip(id)) {
			c->audio_l = std::move(l);
			c->audio_r = std::move(r);
			c->audio_sr = sr;
			c->audio_path = path;
			const double seconds = (double)c->audio_l.size() / (sr > 0.0 ? sr : 48000.0);
			const double tempo = bpm.load(std::memory_order_relaxed);
			c->length = std::max(0.25, seconds * tempo / 60.0);
		}
		return id;
	}

	int load_plugin(const char *format, const char *path, const char *uid, const char *name) {
		if (!format || !path || !uid) {
			return -1;
		}
		std::string fmt = format;
		std::string err;
		std::unique_ptr<PluginInstance> instance;
		if (fmt == "VST3") {
			std::string xml;
			for (const auto &e : available_) {
				if (e.format == "VST3" && e.uid == uid) {
					xml = e.vst3_xml;
					break;
				}
			}
			if (xml.empty()) {
				last_message_ = "VST3 plugin is not in the scanned list (run SCAN first).";
				return -1;
			}
			juce::PluginDescription desc;
			if (auto parsed = juce::parseXML(xml)) {
				desc.loadFromXml(*parsed);
			}
			instance = createVst3Plugin(desc, current_rate(), kMaxBlock, &err);
		} else if (fmt == "CLAP") {
			instance = createClapPlugin(path, uid, current_rate(), kMaxBlock, &err);
		} else {
			last_message_ = "Unsupported plugin format: " + fmt;
			return -1;
		}
		if (!instance) {
			last_message_ = "Failed to load plugin: " + (err.empty() ? std::string(name ? name : "") : err);
			return -1;
		}
		auto lp = std::make_unique<LoadedPlugin>();
		lp->id = next_plugin_id_++;
		lp->name = instance->name().empty() ? (name ? name : "") : instance->name();
		lp->format = instance->format();
		lp->path = instance->path();
		lp->uid = instance->uid();
		lp->is_instrument = instance->isInstrument();
		lp->instance = std::move(instance);
		LoadedPlugin *raw = lp.get();
		all_plugins_.push_back(std::move(lp));
		active_plugins_.push_back(raw);
		last_message_ = "Loaded plugin: " + raw->name;
		return raw->id;
	}

	void assign_instrument(int track, int plugin_id) {
		if (track < 0 || track >= kMaxTracks) {
			return;
		}
		PluginInstance *inst = nullptr;
		if (plugin_id >= 0) {
			LoadedPlugin *lp = find_loaded(plugin_id);
			if (!lp) {
				return;
			}
			inst = lp->instance.get();
		}
		tracks[track].instrument_plugin = plugin_id;
		track_instrument[track].store(inst, std::memory_order_release);
		push_command(CmdType::ResetTrackSound, track, nullptr);
	}

	void assign_insert(int track, int slot, int plugin_id) {
		if (track < 0 || track >= kMaxTracks || slot < 0 || slot >= kMaxInserts) {
			return;
		}
		PluginInstance *inst = nullptr;
		if (plugin_id >= 0) {
			LoadedPlugin *lp = find_loaded(plugin_id);
			if (!lp) {
				return;
			}
			inst = lp->instance.get();
		}
		tracks[track].inserts[slot] = plugin_id;
		track_inserts[track][slot].store(inst, std::memory_order_release);
	}

	// ========================================================================
	// Demo project
	// ========================================================================
	void add_clip_notes(ClipData *c, const std::initializer_list<MidiNoteData> &list) {
		if (c) {
			for (const auto &n : list) {
				c->notes.push_back(n);
			}
		}
	}

	void new_demo_project() {
		clear_all();
		bpm.store(120.0, std::memory_order_relaxed);
		metronome.store(false, std::memory_order_relaxed);
		master_gain.store(0.8f, std::memory_order_relaxed);
		launch_quantize.store(4, std::memory_order_relaxed);
		position_samples.store(0, std::memory_order_relaxed);
		pending_locate.store(0, std::memory_order_relaxed);
		last_message_ = "Demo project loaded.";

		const char *scene_names_demo[kMaxScenes] = { "Intro", "Verse", "Build", "Drop", "Break", "Scene 6", "Scene 7", "Scene 8" };
		for (int s = 0; s < kMaxScenes; ++s) {
			scene_names[s] = scene_names_demo[s];
		}
		scene_count_ = kMaxScenes;

		const char *track_names[kMaxTracks] = { "Lead Synth", "Bass", "Pad", "Drums", "Arp", "Keys", "Vox", "Spare" };
		for (int t = 0; t < kMaxTracks; ++t) {
			tracks[t].name = track_names[t];
			tracks[t].kind = (t == 3) ? TrackKind::Audio : TrackKind::Instrument;
			tracks[t].gain = 0.8f;
			tracks[t].pan = 0.0f;
			track_gain[t].store(0.8f);
			track_pan[t].store(0.0f);
		}
		track_count_ = kMaxTracks;

		set_track_synth(0, (int)SynthWave::Saw, 0.005f, 0.15f, 0.5f, 0.22f);
		set_track_synth(1, (int)SynthWave::Square, 0.003f, 0.18f, 0.65f, 0.12f);
		set_track_synth(2, (int)SynthWave::Triangle, 0.35f, 0.2f, 0.8f, 0.9f);
		set_track_synth(4, (int)SynthWave::Sine, 0.002f, 0.08f, 0.35f, 0.12f);
		set_track_gain(0, 0.62f);
		set_track_gain(1, 0.78f);
		set_track_gain(2, 0.5f);
		set_track_gain(3, 0.82f);
		set_track_gain(4, 0.52f);
		set_track_pan(0, 0.18f);
		set_track_pan(2, -0.22f);
		set_track_pan(4, 0.3f);
		set_track_armed(0, true);

		// Lead
		ClipData *lead_a = find_clip(create_midi_clip(0, 0, "Lead A", 4.0));
		add_clip_notes(lead_a, {
			{ 0.0, 0.45, 72, 0.85f }, { 0.5, 0.45, 76, 0.78f }, { 1.0, 0.45, 79, 0.9f }, { 1.5, 0.45, 76, 0.74f },
			{ 2.0, 0.45, 81, 0.92f }, { 2.5, 0.45, 79, 0.8f }, { 3.0, 0.45, 76, 0.76f }, { 3.5, 0.45, 74, 0.72f },
		});
		ClipData *lead_b = find_clip(create_midi_clip(0, 1, "Lead B", 4.0));
		add_clip_notes(lead_b, {
			{ 0.0, 0.45, 76, 0.82f }, { 0.5, 0.45, 79, 0.86f }, { 1.0, 0.45, 83, 0.92f }, { 1.5, 0.45, 81, 0.8f },
			{ 2.0, 0.9, 79, 0.84f }, { 3.0, 0.45, 76, 0.76f }, { 3.5, 0.45, 74, 0.72f },
		});
		find_clip(create_midi_clip(0, 3, "Lead A", 4.0));
		// copy notes into drop clip
		if (ClipData *drop = clip_at(0, 3)) {
			drop->notes = lead_a ? lead_a->notes : std::vector<MidiNoteData>{};
		}

		// Bass
		ClipData *bass_a = find_clip(create_midi_clip(1, 1, "Bass A", 4.0));
		add_clip_notes(bass_a, {
			{ 0.0, 0.42, 36, 0.9f }, { 0.5, 0.42, 36, 0.7f }, { 1.0, 0.42, 48, 0.8f }, { 1.5, 0.42, 36, 0.7f },
			{ 2.0, 0.42, 36, 0.88f }, { 2.5, 0.42, 43, 0.78f }, { 3.0, 0.42, 48, 0.8f }, { 3.5, 0.42, 36, 0.72f },
		});
		ClipData *bass_b = find_clip(create_midi_clip(1, 2, "Bass B", 4.0));
		add_clip_notes(bass_b, {
			{ 0.0, 0.42, 36, 0.9f }, { 0.5, 0.42, 48, 0.78f }, { 1.0, 0.42, 36, 0.74f }, { 1.5, 0.42, 48, 0.78f },
			{ 2.0, 0.42, 41, 0.86f }, { 2.5, 0.42, 48, 0.78f }, { 3.0, 0.42, 43, 0.82f }, { 3.5, 0.42, 48, 0.78f },
		});
		if (ClipData *drop = clip_at(1, 3)) {
			// scene 3 bass clip created below
			(void)drop;
		}
		ClipData *bass_drop = find_clip(create_midi_clip(1, 3, "Bass A", 4.0));
		if (bass_drop && bass_a) {
			bass_drop->notes = bass_a->notes;
		}

		// Pad
		ClipData *pad_a = find_clip(create_midi_clip(2, 0, "Pad A", 4.0));
		add_clip_notes(pad_a, {
			{ 0.0, 3.9, 60, 0.7f }, { 0.0, 3.9, 64, 0.68f }, { 0.0, 3.9, 67, 0.68f },
		});
		ClipData *pad_b = find_clip(create_midi_clip(2, 2, "Pad B", 4.0));
		add_clip_notes(pad_b, {
			{ 0.0, 3.9, 57, 0.7f }, { 0.0, 3.9, 60, 0.68f }, { 0.0, 3.9, 64, 0.68f }, { 2.0, 1.9, 67, 0.62f },
		});

		// Arp
		ClipData *arp_a = find_clip(create_midi_clip(4, 0, "Arp A", 4.0));
		if (arp_a) {
			const int pitches[8] = { 60, 64, 67, 72, 76, 72, 67, 64 };
			for (int i = 0; i < 16; ++i) {
				arp_a->notes.push_back({ i * 0.25, 0.2, pitches[i % 8], (i % 4 == 0) ? 0.82f : 0.62f });
			}
		}
		ClipData *arp_b = find_clip(create_midi_clip(4, 2, "Arp B", 4.0));
		if (arp_b) {
			const int pitches[8] = { 57, 60, 64, 69, 72, 69, 64, 60 };
			for (int i = 0; i < 16; ++i) {
				arp_b->notes.push_back({ i * 0.25, 0.2, pitches[i % 8], (i % 4 == 0) ? 0.82f : 0.62f });
			}
		}
		ClipData *arp_drop = find_clip(create_midi_clip(4, 3, "Arp B", 4.0));
		if (arp_drop && arp_b) {
			arp_drop->notes = arp_b->notes;
		}

		// Drums (generated audio clips)
		for (int sc : { 0, 1, 3 }) {
			int id = create_clip_internal(3, sc, ClipType::Audio, "Drums Loop", 4.0);
			if (ClipData *d = find_clip(id)) {
				d->generated = "drums";
				generate_demo_audio(*d);
			}
		}

		clear_track_playing_commands();
	}

	void clear_track_playing_commands() {
		// Demo starts with nothing playing.
		playing.store(false, std::memory_order_relaxed);
		position_samples.store(0, std::memory_order_relaxed);
		pending_locate.store(0, std::memory_order_relaxed);
	}

	// ========================================================================
	// Project save / load
	// ========================================================================
	juce::var save_to_var() {
		auto *root = new juce::DynamicObject();
		root->setProperty("format", "stage-project");
		root->setProperty("version", 1);
		root->setProperty("tempo", bpm.load());
		root->setProperty("metronome", metronome.load());
		root->setProperty("metronome_gain", (double)metronome_gain.load());
		root->setProperty("master_gain", (double)master_gain.load());
		root->setProperty("quantize", launch_quantize.load());

		juce::Array<juce::var> track_arr;
		for (int t = 0; t < kMaxTracks; ++t) {
			const TrackModel &m = tracks[t];
			auto *o = new juce::DynamicObject();
			o->setProperty("name", juce::String(m.name));
			o->setProperty("kind", m.kind == TrackKind::Audio ? "audio" : "instrument");
			o->setProperty("gain", (double)m.gain);
			o->setProperty("pan", (double)m.pan);
			o->setProperty("mute", m.mute);
			o->setProperty("solo", m.solo);
			o->setProperty("armed", m.armed);
			o->setProperty("wave", m.wave);
			o->setProperty("attack", (double)m.attack);
			o->setProperty("decay", (double)m.decay);
			o->setProperty("sustain", (double)m.sustain);
			o->setProperty("release", (double)m.release);
			o->setProperty("instrument_plugin", m.instrument_plugin);
			juce::Array<juce::var> ins;
			for (int s = 0; s < kMaxInserts; ++s) {
				ins.add(m.inserts[s]);
			}
			o->setProperty("inserts", ins);
			track_arr.add(juce::var(o));
		}
		root->setProperty("tracks", track_arr);

		juce::Array<juce::var> scene_arr;
		for (int s = 0; s < kMaxScenes; ++s) {
			scene_arr.add(juce::String(scene_names[s]));
		}
		root->setProperty("scenes", scene_arr);

		juce::Array<juce::var> clip_arr;
		for (const auto &kv : clips) {
			const ClipData &c = *kv.second;
			auto *o = new juce::DynamicObject();
			o->setProperty("id", c.id);
			o->setProperty("track", c.track);
			o->setProperty("scene", c.scene);
			o->setProperty("type", c.type == ClipType::Audio ? "audio" : "midi");
			o->setProperty("name", juce::String(c.name));
			o->setProperty("length", c.length);
			o->setProperty("loop", c.loop);
			if (c.type == ClipType::Midi) {
				juce::Array<juce::var> notes;
				for (const MidiNoteData &nd : c.notes) {
					auto *no = new juce::DynamicObject();
					no->setProperty("start", nd.start);
					no->setProperty("length", nd.length);
					no->setProperty("pitch", nd.pitch);
					no->setProperty("velocity", (double)nd.velocity);
					notes.add(juce::var(no));
				}
				o->setProperty("notes", notes);
			} else {
				o->setProperty("audio_path", juce::String(c.audio_path));
				o->setProperty("generated", juce::String(c.generated));
			}
			clip_arr.add(juce::var(o));
		}
		root->setProperty("clips", clip_arr);

		juce::Array<juce::var> plugin_arr;
		for (auto *lp : active_plugins_) {
			if (!lp) {
				continue;
			}
			auto *o = new juce::DynamicObject();
			o->setProperty("id", lp->id);
			o->setProperty("format", juce::String(lp->format));
			o->setProperty("path", juce::String(lp->path));
			o->setProperty("uid", juce::String(lp->uid));
			o->setProperty("name", juce::String(lp->name));
			std::string state;
			if (lp->instance && lp->instance->getState(&state)) {
				o->setProperty("state", juce::Base64::toBase64(state.data(), state.size()));
			} else {
				o->setProperty("state", "");
			}
			plugin_arr.add(juce::var(o));
		}
		root->setProperty("plugins", plugin_arr);
		return juce::var(root);
	}

	bool load_from_var(const juce::var &root_var) {
		auto *root = root_var.getDynamicObject();
		if (!root || root->getProperty("format").toString() != "stage-project") {
			last_message_ = "Not a Stage project file.";
			return false;
		}
		auto prop_num = [](juce::DynamicObject *o, const char *k, double def) -> double {
			const juce::var v = o->getProperty(k);
			return v.isVoid() ? def : (double)v;
		};
		auto prop_bool = [](juce::DynamicObject *o, const char *k, bool def) -> bool {
			const juce::var v = o->getProperty(k);
			return v.isVoid() ? def : (bool)v;
		};
		clear_all();
		pause();
		locate_beats(0.0);

		std::unordered_map<int, int> plugin_id_map;
		if (auto *plugin_arr = root->getProperty("plugins").getArray()) {
			for (const auto &pv : *plugin_arr) {
				auto *po = pv.getDynamicObject();
				if (!po) {
					continue;
				}
				const int old_id = (int)po->getProperty("id");
				const juce::String format = po->getProperty("format").toString();
				const juce::String path = po->getProperty("path").toString();
				const juce::String uid = po->getProperty("uid").toString();
				const juce::String name = po->getProperty("name").toString();
				int new_id = load_plugin(format.toRawUTF8(), path.toRawUTF8(), uid.toRawUTF8(), name.toRawUTF8());
				if (new_id > 0) {
					plugin_id_map[old_id] = new_id;
					const juce::String state_b64 = po->getProperty("state").toString();
					if (state_b64.isNotEmpty()) {
						juce::MemoryOutputStream mos;
						if (juce::Base64::convertFromBase64(mos, state_b64) && mos.getDataSize() > 0) {
							if (LoadedPlugin *lp = find_loaded(new_id)) {
								std::string data((const char *)mos.getData(), mos.getDataSize());
								lp->instance->setState(data);
							}
						}
					}
				} else {
					last_message_ = "Plugin failed to load: " + name.toStdString();
				}
			}
		}

		auto map_plugin = [&plugin_id_map](int old_id) -> int {
			if (old_id < 0) {
				return -1;
			}
			auto it = plugin_id_map.find(old_id);
			return it == plugin_id_map.end() ? -1 : it->second;
		};

		if (auto *track_arr = root->getProperty("tracks").getArray()) {
			const int n = std::min(kMaxTracks, track_arr->size());
			for (int t = 0; t < n; ++t) {
				auto *to = (*track_arr)[t].getDynamicObject();
				if (!to) {
					continue;
				}
				set_track_name(t, to->getProperty("name").toString().toRawUTF8());
				tracks[t].kind = to->getProperty("kind").toString() == "audio" ? TrackKind::Audio : TrackKind::Instrument;
				set_track_gain(t, (float)(double)to->getProperty("gain"));
				set_track_pan(t, (float)(double)to->getProperty("pan"));
				set_track_mute(t, (bool)to->getProperty("mute"));
				set_track_solo(t, (bool)to->getProperty("solo"));
				set_track_armed(t, (bool)to->getProperty("armed"));
				set_track_synth(t, (int)to->getProperty("wave"), (float)(double)to->getProperty("attack"),
						(float)(double)to->getProperty("decay"), (float)(double)to->getProperty("sustain"),
						(float)(double)to->getProperty("release"));
				const int inst = map_plugin((int)to->getProperty("instrument_plugin"));
				if (inst > 0) {
					assign_instrument(t, inst);
				}
				if (auto *ins_arr = to->getProperty("inserts").getArray()) {
					for (int s = 0; s < kMaxInserts && s < ins_arr->size(); ++s) {
						const int pid = map_plugin((int)(*ins_arr)[s]);
						if (pid > 0) {
							assign_insert(t, s, pid);
						}
					}
				}
			}
			track_count_ = n;
		}

		if (auto *scene_arr = root->getProperty("scenes").getArray()) {
			const int n = std::min(kMaxScenes, scene_arr->size());
			for (int s = 0; s < n; ++s) {
				scene_names[s] = (*scene_arr)[s].toString().toStdString();
			}
			scene_count_ = n;
		}

		if (auto *clip_arr = root->getProperty("clips").getArray()) {
			for (const auto &cv : *clip_arr) {
				auto *co = cv.getDynamicObject();
				if (!co) {
					continue;
				}
				const int track = (int)co->getProperty("track");
				const int scene = (int)co->getProperty("scene");
				const juce::String type = co->getProperty("type").toString();
				const juce::String name = co->getProperty("name").toString();
				const double length = prop_num(co, "length", 4.0);
				if (type == "audio") {
					const juce::String gen = co->getProperty("generated").toString();
					const juce::String apath = co->getProperty("audio_path").toString();
					int id = -1;
					if (gen.isNotEmpty()) {
						id = create_clip_internal(track, scene, ClipType::Audio, name.toRawUTF8(), length);
						if (ClipData *c = find_clip(id)) {
							c->generated = gen.toStdString();
							generate_demo_audio(*c);
						}
					} else {
						id = create_audio_clip(track, scene, name.toRawUTF8(), apath.toRawUTF8());
					}
					if (ClipData *c = find_clip(id)) {
						c->length = length;
						c->loop = prop_bool(co, "loop", true);
					}
				} else {
					int id = create_midi_clip(track, scene, name.toRawUTF8(), length);
					ClipData *c = find_clip(id);
					if (c) {
						c->loop = prop_bool(co, "loop", true);
						if (auto *notes = co->getProperty("notes").getArray()) {
							for (const auto &nv : *notes) {
								auto *no = nv.getDynamicObject();
								if (!no) {
									continue;
								}
								add_midi_note(id, (double)no->getProperty("start"), (double)no->getProperty("length"),
										(int)no->getProperty("pitch"), (float)prop_num(no, "velocity", 0.8));
							}
						}
					}
				}
			}
		}

		set_tempo(prop_num(root, "tempo", 120.0));
		set_metronome(prop_bool(root, "metronome", false));
		set_metronome_gain((float)prop_num(root, "metronome_gain", 0.22));
		set_master_gain((float)prop_num(root, "master_gain", 0.8));
		set_launch_quantize((int)prop_num(root, "quantize", 4));
		last_message_ = "Project loaded.";
		return true;
	}
};

// ============================================================================
// Engine public API
// ============================================================================

Engine::Engine() : impl_(std::make_unique<Impl>()) {}

Engine::~Engine() {
	shutdown();
}

bool Engine::start() {
	return impl_ ? impl_->start() : false;
}

void Engine::shutdown() {
	if (impl_) {
		impl_->shutdown();
	}
}

void Engine::play() {
	if (impl_) {
		impl_->playing.store(true, std::memory_order_relaxed);
	}
}

void Engine::pause() {
	if (impl_) {
		impl_->playing.store(false, std::memory_order_relaxed);
	}
}

void Engine::toggle_play() {
	if (impl_) {
		impl_->playing.store(!impl_->playing.load(std::memory_order_relaxed), std::memory_order_relaxed);
	}
}

void Engine::locate_beats(double beats) {
	if (!impl_) {
		return;
	}
	const double sr = impl_->current_rate();
	const double tempo = impl_->bpm.load(std::memory_order_relaxed);
	const double clamped = std::max(0.0, beats);
	impl_->pending_locate.store((uint64_t)std::llround(clamped * 60.0 / tempo * sr), std::memory_order_release);
}

void Engine::set_tempo(double bpm) {
	if (impl_) {
		impl_->bpm.store(std::clamp(bpm, kMinBpm, kMaxBpm), std::memory_order_relaxed);
	}
}

void Engine::set_metronome(bool enabled) {
	if (impl_) {
		impl_->metronome.store(enabled, std::memory_order_relaxed);
	}
}

void Engine::set_metronome_gain(float gain) {
	if (impl_) {
		impl_->metronome_gain.store(std::clamp(gain, 0.0f, 1.0f), std::memory_order_relaxed);
	}
}

void Engine::set_master_gain(float gain) {
	if (impl_) {
		impl_->master_gain.store(std::clamp(gain, 0.0f, 1.5f), std::memory_order_relaxed);
	}
}

void Engine::set_launch_quantize(int beats) {
	if (impl_) {
		impl_->launch_quantize.store(std::clamp(beats, 0, 16), std::memory_order_relaxed);
	}
}

Telemetry Engine::telemetry() const {
	Telemetry t;
	if (!impl_) {
		return t;
	}
	Impl &im = *impl_;
	t.playing = im.playing.load(std::memory_order_relaxed);
	t.metronome = im.metronome.load(std::memory_order_relaxed);
	t.tempo_bpm = im.bpm.load(std::memory_order_relaxed);
	t.callbacks = im.callbacks.load(std::memory_order_relaxed);
	copy_str(t.last_error, sizeof(t.last_error), im.device_manager_error.c_str());

	double sr = kFallbackSampleRate;
	if (im.device_manager) {
		if (auto *device = im.device_manager->getCurrentAudioDevice()) {
			t.audio_active = device->isOpen() && device->isPlaying();
			sr = device->getCurrentSampleRate();
			t.sample_rate = sr;
			t.buffer_frames = device->getCurrentBufferSizeSamples();
			t.output_channels = device->getActiveOutputChannels().countNumberOfSetBits();
			t.xruns = im.device_manager->getXRunCount();
			t.cpu_load = im.device_manager->getCpuUsage();
			copy_str(t.device_name, sizeof(t.device_name), device->getName().toRawUTF8());
			copy_str(t.driver_name, sizeof(t.driver_name), device->getTypeName().toRawUTF8());
		}
	}

	const double tempo = t.tempo_bpm;
	const double seconds = (double)im.position_samples.load(std::memory_order_relaxed) / sr;
	t.transport_seconds = seconds;
	t.transport_beats = seconds * tempo / 60.0;

	t.track_count = im.track_count_;
	t.scene_count = im.scene_count_;
	t.master_gain = im.master_gain.load(std::memory_order_relaxed);
	t.master_peak_left = im.master_peak_l.load(std::memory_order_relaxed);
	t.master_peak_right = im.master_peak_r.load(std::memory_order_relaxed);
	t.launch_quantize_beats = im.launch_quantize.load(std::memory_order_relaxed);
	t.midi_events = im.midi_event_counter.load(std::memory_order_relaxed);
	t.midi_input_count = im.midi_input_count_;
	t.midi_inputs_enabled = im.midi_enabled_count.load(std::memory_order_relaxed);
	for (int i = 0; i < kMaxTracks; ++i) {
		t.tracks[i].peak_left = im.meter_l[i].load(std::memory_order_relaxed);
		t.tracks[i].peak_right = im.meter_r[i].load(std::memory_order_relaxed);
		t.tracks[i].playing_clip = im.playing_clip_id[i].load(std::memory_order_relaxed);
		t.tracks[i].pending_clip = im.pending_clip_id[i].load(std::memory_order_relaxed);
		t.tracks[i].clip_playing = t.tracks[i].playing_clip >= 0;
		t.tracks[i].clip_phase_beats = im.clip_phase[i].load(std::memory_order_relaxed);
	}
	return t;
}

// ---- Project / session model ----

void Engine::new_demo_project() {
	if (impl_) {
		impl_->new_demo_project();
	}
}

void Engine::clear_project() {
	if (impl_) {
		impl_->clear_all();
	}
}

int Engine::add_track(const char *name, TrackKind kind, int synth_wave) {
	if (!impl_ || impl_->track_count_ >= kMaxTracks) {
		return -1;
	}
	const int t = impl_->track_count_++;
	TrackModel &m = impl_->tracks[t];
	m = TrackModel{};
	m.name = name ? name : ("Track " + std::to_string(t + 1));
	m.kind = kind;
	m.wave = synth_wave;
	impl_->track_gain[t].store(m.gain);
	impl_->track_pan[t].store(m.pan);
	impl_->track_wave[t].store(m.wave);
	impl_->track_attack[t].store(m.attack);
	impl_->track_decay[t].store(m.decay);
	impl_->track_sustain[t].store(m.sustain);
	impl_->track_release[t].store(m.release);
	return t;
}

void Engine::set_track_name(int track, const char *name) {
	if (impl_) {
		impl_->set_track_name(track, name);
	}
}

void Engine::set_track_gain(int track, float gain) {
	if (impl_) {
		impl_->set_track_gain(track, gain);
	}
}

void Engine::set_track_pan(int track, float pan) {
	if (impl_) {
		impl_->set_track_pan(track, pan);
	}
}

void Engine::set_track_mute(int track, bool mute) {
	if (impl_) {
		impl_->set_track_mute(track, mute);
	}
}

void Engine::set_track_solo(int track, bool solo) {
	if (impl_) {
		impl_->set_track_solo(track, solo);
	}
}

void Engine::set_track_armed(int track, bool armed) {
	if (impl_) {
		impl_->set_track_armed(track, armed);
	}
}

void Engine::set_track_synth(int track, int wave, float attack, float decay, float sustain, float release) {
	if (impl_) {
		impl_->set_track_synth(track, wave, attack, decay, sustain, release);
	}
}

int Engine::add_scene(const char *name) {
	return impl_ ? impl_->add_scene(name) : -1;
}

int Engine::create_midi_clip(int track, int scene, const char *name, double length_beats) {
	return impl_ ? impl_->create_midi_clip(track, scene, name, length_beats) : -1;
}

void Engine::add_midi_note(int clip_id, double start_beats, double length_beats, int pitch, float velocity) {
	if (impl_) {
		impl_->add_midi_note(clip_id, start_beats, length_beats, pitch, velocity);
	}
}

int Engine::create_audio_clip(int track, int scene, const char *name, const char *path) {
	return impl_ ? impl_->create_audio_clip(track, scene, name, path) : -1;
}

void Engine::delete_clip(int clip_id) {
	if (impl_) {
		impl_->remove_clip(clip_id);
	}
}

int Engine::clip_id_at(int track, int scene) const {
	if (!impl_) {
		return -1;
	}
	ClipData *c = impl_->clip_at(track, scene);
	return c ? c->id : -1;
}

bool Engine::clip_info(int clip_id, ClipInfo *out) const {
	if (!impl_ || !out) {
		return false;
	}
	ClipData *c = impl_->find_clip(clip_id);
	if (!c) {
		return false;
	}
	*out = ClipInfo{};
	out->id = c->id;
	out->track = c->track;
	out->scene = c->scene;
	out->type = c->type;
	copy_str(out->name, sizeof(out->name), c->name.c_str());
	out->length_beats = c->length;
	out->loop = c->loop;
	out->note_count = (int)c->notes.size();
	copy_str(out->audio_path, sizeof(out->audio_path), c->audio_path.c_str());
	return true;
}

uint64_t Engine::clip_revision() const {
	return impl_ ? impl_->clip_revision_.load(std::memory_order_acquire) : 0;
}

int Engine::clip_notes(int clip_id, MidiNote *out_notes, int max_notes) const {
	if (!impl_) {
		return -1;
	}
	ClipData *c = impl_->find_clip(clip_id);
	if (!c || c->type != ClipType::Midi) {
		return -1;
	}
	const int total = (int)c->notes.size();
	if (out_notes && max_notes > 0) {
		const int n = std::min(total, max_notes);
		for (int i = 0; i < n; ++i) {
			out_notes[i].start_beats = c->notes[(size_t)i].start;
			out_notes[i].length_beats = c->notes[(size_t)i].length;
			out_notes[i].pitch = c->notes[(size_t)i].pitch;
			out_notes[i].velocity = c->notes[(size_t)i].velocity;
		}
	}
	return total;
}

bool Engine::replace_clip_notes(int clip_id, const MidiNote *notes, int count) {
	if (!impl_ || count < 0 || (count > 0 && !notes)) {
		return false;
	}
	Impl &im = *impl_;
	auto it = im.clips.find(clip_id);
	if (it == im.clips.end() || !it->second || it->second->type != ClipType::Midi) {
		return false;
	}
	// Copy-on-write: the audio thread keeps using the previous immutable
	// snapshot until it picks up the UpdateClip command; the old snapshot is
	// retained in clip_keepalive so it can never be freed under the audio thread.
	auto next = std::make_shared<ClipData>(*it->second);
	next->notes.clear();
	next->notes.reserve((size_t)count);
	for (int i = 0; i < count; ++i) {
		MidiNoteData n;
		n.start = std::max(0.0, notes[i].start_beats);
		n.length = std::clamp(notes[i].length_beats, 0.02, 64.0);
		n.pitch = std::clamp(notes[i].pitch, 0, 127);
		n.velocity = std::clamp(notes[i].velocity, 0.01f, 1.0f);
		next->notes.push_back(n);
	}
	it->second = next;
	im.clip_keepalive.push_back(next);
	im.push_command(CmdType::UpdateClip, 0, next.get());
	im.bump_clip_revision();
	return true;
}

int Engine::track_count() const {
	return impl_ ? impl_->track_count_ : 0;
}

bool Engine::track_info(int track, TrackInfo *out) const {
	if (!impl_ || !out || track < 0 || track >= kMaxTracks) {
		return false;
	}
	const TrackModel &m = impl_->tracks[track];
	*out = TrackInfo{};
	out->id = track;
	copy_str(out->name, sizeof(out->name), m.name.c_str());
	out->kind = m.kind;
	out->gain = m.gain;
	out->pan = m.pan;
	out->mute = m.mute;
	out->solo = m.solo;
	out->armed = m.armed;
	out->synth_wave = m.wave;
	out->synth_attack = m.attack;
	out->synth_decay = m.decay;
	out->synth_sustain = m.sustain;
	out->synth_release = m.release;
	out->instrument_plugin = m.instrument_plugin;
	for (int s = 0; s < kMaxInserts; ++s) {
		out->inserts[s] = m.inserts[s];
	}
	return true;
}

int Engine::scene_count() const {
	return impl_ ? impl_->scene_count_ : 0;
}

bool Engine::scene_info(int scene, SceneInfo *out) const {
	if (!impl_ || !out || scene < 0 || scene >= kMaxScenes) {
		return false;
	}
	*out = SceneInfo{};
	out->id = scene;
	copy_str(out->name, sizeof(out->name), impl_->scene_names[scene].c_str());
	return true;
}

void Engine::launch_clip(int track, int scene) {
	if (!impl_ || track < 0 || track >= kMaxTracks || scene < 0 || scene >= kMaxScenes) {
		return;
	}
	ClipData *c = impl_->clip_at(track, scene);
	impl_->push_command(CmdType::Launch, track, c);
}

void Engine::launch_scene(int scene) {
	if (!impl_ || scene < 0 || scene >= kMaxScenes) {
		return;
	}
	bool any = false;
	for (int t = 0; t < kMaxTracks; ++t) {
		ClipData *c = impl_->clip_at(t, scene);
		if (c) {
			any = true;
		}
		impl_->push_command(CmdType::Launch, t, c);
	}
	if (any && !impl_->playing.load(std::memory_order_relaxed)) {
		impl_->playing.store(true, std::memory_order_relaxed);
	}
}

void Engine::stop_track(int track) {
	if (impl_ && track >= 0 && track < kMaxTracks) {
		impl_->push_command(CmdType::StopTrack, track, nullptr);
	}
}

void Engine::stop_all_clips() {
	if (impl_) {
		impl_->push_command(CmdType::StopAll);
	}
}

// ---- Plugins ----

void Engine::scan_plugins() {
	if (!impl_ || impl_->scanning_.load()) {
		return;
	}
	if (impl_->scan_thread_.joinable()) {
		impl_->scan_thread_.join();
	}
	impl_->scan_cancel_.store(false);
	impl_->scanning_.store(true);
	impl_->last_message_ = "Scanning plugins...";
	Impl *im = impl_.get();
	impl_->scan_thread_ = std::thread([im]() {
		std::vector<AvailablePluginEntry> found;
		scanVst3Plugins(&found, &im->scan_cancel_);
		scanClapPlugins(&found, &im->scan_cancel_);
		{
			std::lock_guard<std::mutex> lock(im->scan_mutex_);
			im->scan_results_ = std::move(found);
			im->scan_results_ready_ = true;
		}
		im->scanning_.store(false);
	});
}

bool Engine::is_scanning_plugins() const {
	return impl_ && impl_->scanning_.load();
}

int Engine::available_plugin_count() const {
	return impl_ ? (int)impl_->available_.size() : 0;
}

bool Engine::available_plugin_info(int index, AvailablePlugin *out) const {
	if (!impl_ || !out || index < 0 || index >= (int)impl_->available_.size()) {
		return false;
	}
	const AvailablePluginEntry &e = impl_->available_[(size_t)index];
	*out = AvailablePlugin{};
	copy_str(out->name, sizeof(out->name), e.name.c_str());
	copy_str(out->vendor, sizeof(out->vendor), e.vendor.c_str());
	copy_str(out->format, sizeof(out->format), e.format.c_str());
	copy_str(out->path, sizeof(out->path), e.path.c_str());
	copy_str(out->uid, sizeof(out->uid), e.uid.c_str());
	out->is_instrument = e.is_instrument;
	return true;
}

int Engine::load_plugin(const char *format, const char *path, const char *uid, const char *name) {
	return impl_ ? impl_->load_plugin(format, path, uid, name) : -1;
}

void Engine::unload_plugin(int plugin_id) {
	if (!impl_) {
		return;
	}
	Impl &im = *impl_;
	for (int t = 0; t < kMaxTracks; ++t) {
		if (im.tracks[t].instrument_plugin == plugin_id) {
			im.assign_instrument(t, -1);
		}
		for (int s = 0; s < kMaxInserts; ++s) {
			if (im.tracks[t].inserts[s] == plugin_id) {
				im.assign_insert(t, s, -1);
			}
		}
	}
	for (auto it = im.active_plugins_.begin(); it != im.active_plugins_.end(); ++it) {
		if (*it && (*it)->id == plugin_id) {
			LoadedPlugin *lp = *it;
			im.active_plugins_.erase(it);
			if (lp->instance) {
				lp->instance->closeEditor();
			}
			// Keep the instance alive until engine destruction: the audio thread
			// may still be finishing a block that referenced it.
			for (auto ait = im.all_plugins_.begin(); ait != im.all_plugins_.end(); ++ait) {
				if (ait->get() == lp) {
					im.zombie_plugins_.push_back(std::move(*ait));
					im.all_plugins_.erase(ait);
					break;
				}
			}
			break;
		}
	}
}

int Engine::loaded_plugin_count() const {
	return impl_ ? (int)impl_->active_plugins_.size() : 0;
}

int Engine::loaded_plugin_id_at(int index) const {
	if (!impl_ || index < 0 || index >= (int)impl_->active_plugins_.size()) {
		return -1;
	}
	LoadedPlugin *lp = impl_->active_plugins_[(size_t)index];
	return lp ? lp->id : -1;
}

bool Engine::loaded_plugin_info(int plugin_id, PluginInfo *out) const {
	if (!impl_ || !out) {
		return false;
	}
	for (auto *lp : impl_->active_plugins_) {
		if (lp && lp->id == plugin_id) {
			*out = PluginInfo{};
			out->id = lp->id;
			copy_str(out->name, sizeof(out->name), lp->name.c_str());
			copy_str(out->format, sizeof(out->format), lp->format.c_str());
			copy_str(out->path, sizeof(out->path), lp->path.c_str());
			copy_str(out->uid, sizeof(out->uid), lp->uid.c_str());
			out->is_instrument = lp->is_instrument;
			out->param_count = lp->instance ? lp->instance->paramCount() : 0;
			out->bypass = lp->instance && lp->instance->bypass_flag.load(std::memory_order_relaxed);
			out->editor_open = lp->instance && lp->instance->isEditorOpen();
			return true;
		}
	}
	return false;
}

void Engine::poll_plugins() {
	if (!impl_) {
		return;
	}
	impl_->merge_scan_results();
	for (auto *lp : impl_->active_plugins_) {
		if (lp && lp->instance) {
			lp->instance->onMainThread();
		}
	}
}

void Engine::assign_instrument(int track, int plugin_id) {
	if (impl_) {
		impl_->assign_instrument(track, plugin_id);
	}
}

void Engine::assign_insert(int track, int slot, int plugin_id) {
	if (impl_) {
		impl_->assign_insert(track, slot, plugin_id);
	}
}

void Engine::set_plugin_bypass(int plugin_id, bool bypass) {
	if (!impl_) {
		return;
	}
	if (LoadedPlugin *lp = impl_->find_loaded(plugin_id)) {
		if (lp->instance) {
			lp->instance->bypass_flag.store(bypass, std::memory_order_relaxed);
		}
	}
}

bool Engine::open_plugin_editor(int plugin_id, void *owner_hwnd) {
	if (!impl_) {
		return false;
	}
	LoadedPlugin *lp = impl_->find_loaded(plugin_id);
	if (!lp || !lp->instance) {
		return false;
	}
	const bool ok = lp->instance->openEditor(owner_hwnd);
	if (!ok) {
		impl_->last_message_ = "Plugin has no openable editor: " + lp->name;
	}
	return ok;
}

void Engine::close_plugin_editor(int plugin_id) {
	if (!impl_) {
		return;
	}
	if (LoadedPlugin *lp = impl_->find_loaded(plugin_id)) {
		if (lp->instance) {
			lp->instance->closeEditor();
		}
	}
}

int Engine::plugin_param_count(int plugin_id) const {
	if (!impl_) {
		return 0;
	}
	LoadedPlugin *lp = impl_->find_loaded(plugin_id);
	return (lp && lp->instance) ? lp->instance->paramCount() : 0;
}

bool Engine::plugin_param_info(int plugin_id, int index, PluginParamInfo *out) const {
	if (!impl_ || !out) {
		return false;
	}
	LoadedPlugin *lp = impl_->find_loaded(plugin_id);
	if (!lp || !lp->instance) {
		return false;
	}
	PluginParam p;
	if (!lp->instance->paramInfo(index, &p)) {
		return false;
	}
	*out = PluginParamInfo{};
	out->index = index;
	copy_str(out->name, sizeof(out->name), p.name.c_str());
	out->value = p.value;
	out->min_value = p.min_value;
	out->max_value = p.max_value;
	copy_str(out->text, sizeof(out->text), p.text.c_str());
	return true;
}

void Engine::set_plugin_param(int plugin_id, int index, float value) {
	if (!impl_) {
		return;
	}
	LoadedPlugin *lp = impl_->find_loaded(plugin_id);
	if (lp && lp->instance) {
		lp->instance->setParam(index, value);
	}
}

// ---- MIDI input ----

void Engine::refresh_midi_inputs() {
	if (!impl_) {
		return;
	}
	Impl &im = *impl_;
	for (int i = 0; i < kMaxMidiInputs; ++i) {
		if (im.midi_slots[i]) {
			im.midi_slots[i]->input.reset();
			im.midi_slots[i]->enabled = false;
			im.midi_zombies_.push_back(std::move(im.midi_slots[i]));
		}
	}
	im.midi_slot_count.store(0, std::memory_order_release);
	im.midi_enabled_count.store(0, std::memory_order_relaxed);

	// Slot 0 is always the built-in virtual MIDI input. The computer keyboard
	// (musical typing in StageCanvas) feeds it through the same lock-free ring
	// the hardware MIDI callbacks use, so the whole live-input path is usable
	// even without a MIDI controller attached.
	{
		auto vslot = std::make_unique<MidiInputSlot>();
		vslot->identifier = "stage:virtual";
		vslot->name = "Virtual MIDI (Keyboard)";
		vslot->enabled = true;
		im.midi_slots[0] = std::move(vslot);
	}

	const juce::Array<juce::MidiDeviceInfo> devices = juce::MidiInput::getAvailableDevices();
	int count = 0;
	for (int i = 0; i < devices.size() && count + 1 < kMaxMidiInputs; ++i) {
		auto slot = std::make_unique<MidiInputSlot>();
		slot->identifier = devices[i].identifier.toStdString();
		slot->name = devices[i].name.toStdString();
		im.midi_slots[1 + count] = std::move(slot);
		++count;
	}
	im.midi_input_count_ = count + 1;
	im.midi_enabled_count.store(1, std::memory_order_relaxed);
	im.midi_slot_count.store(count + 1, std::memory_order_release);
}

int Engine::midi_input_count() const {
	return impl_ ? impl_->midi_input_count_ : 0;
}

bool Engine::midi_input_info(int index, MidiInputInfo *out) const {
	if (!impl_ || !out || index < 0 || index >= impl_->midi_input_count_ || index >= kMaxMidiInputs) {
		return false;
	}
	MidiInputSlot *slot = impl_->midi_slots[index].get();
	if (!slot) {
		return false;
	}
	*out = MidiInputInfo{};
	copy_str(out->name, sizeof(out->name), slot->name.c_str());
	out->enabled = slot->enabled;
	return true;
}

void Engine::set_midi_input_enabled(int index, bool enabled) {
	if (!impl_ || index < 0 || index >= kMaxMidiInputs) {
		return;
	}
	Impl &im = *impl_;
	MidiInputSlot *slot = im.midi_slots[index].get();
	if (!slot) {
		return;
	}
	if (slot->identifier == "stage:virtual") {
		if (enabled != slot->enabled) {
			slot->enabled = enabled;
			if (enabled) {
				im.midi_enabled_count.fetch_add(1, std::memory_order_relaxed);
			} else {
				im.midi_enabled_count.fetch_sub(1, std::memory_order_relaxed);
			}
		}
		return;
	}
	if (enabled && !slot->enabled) {
		auto in = juce::MidiInput::openDevice(juce::String(slot->identifier), slot);
		if (in) {
			slot->input = std::move(in);
			slot->input->start();
			slot->enabled = true;
			im.midi_enabled_count.fetch_add(1, std::memory_order_relaxed);
			im.last_message_ = "MIDI input enabled: " + slot->name;
		} else {
			im.last_message_ = "Could not open MIDI input: " + slot->name;
		}
	} else if (!enabled && slot->enabled) {
		slot->input.reset();
		slot->enabled = false;
		im.midi_enabled_count.fetch_sub(1, std::memory_order_relaxed);
	}
}

void Engine::send_virtual_midi(const uint8_t *data, int size) {
	if (!impl_ || !data || size < 2 || size > 3) {
		return;
	}
	Impl &im = *impl_;
	MidiInputSlot *slot = im.midi_slots[0].get();
	if (!slot || slot->identifier != "stage:virtual" || !slot->enabled) {
		return;
	}
	LiveMidiMsg msg;
	msg.size = (uint8_t)size;
	std::memcpy(msg.data, data, (size_t)size);
	slot->ring.push(msg);
}

void Engine::preview_note_on(int track, int pitch, float velocity) {
	if (!impl_ || track < 0 || track >= kMaxTracks) {
		return;
	}
	impl_->push_note_command(CmdType::PreviewNoteOn, track, std::clamp(pitch, 0, 127), std::clamp(velocity, 0.01f, 1.0f));
}

void Engine::preview_note_off(int track, int pitch) {
	if (!impl_ || track < 0 || track >= kMaxTracks) {
		return;
	}
	impl_->push_note_command(CmdType::PreviewNoteOff, track, std::clamp(pitch, 0, 127), 0.0f);
}

// ---- Project file ----

bool Engine::save_project(const char *path) {
	if (!impl_ || !path || !*path) {
		return false;
	}
	Impl &im = *impl_;
	const juce::var root = im.save_to_var();
	const juce::String json = juce::JSON::toString(root, true);
	juce::File file{ utf8_string(path) };
	file.getParentDirectory().createDirectory();
	const bool ok = file.replaceWithText(json);
	im.last_message_ = ok ? (std::string("Saved: ") + path) : (std::string("Save failed: ") + path);
	return ok;
}

bool Engine::load_project(const char *path) {
	if (!impl_ || !path || !*path) {
		return false;
	}
	Impl &im = *impl_;
	juce::File file{ utf8_string(path) };
	if (!file.existsAsFile()) {
		im.last_message_ = std::string("Project file not found: ") + path;
		return false;
	}
	const juce::var root = juce::JSON::parse(file.loadFileAsString());
	if (!im.load_from_var(root)) {
		return false;
	}
	im.last_message_ = std::string("Loaded: ") + path;
	return true;
}

const char *Engine::last_message() const {
	return impl_ ? impl_->last_message_.c_str() : "";
}

} // namespace stage
