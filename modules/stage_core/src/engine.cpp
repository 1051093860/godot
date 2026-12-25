// stage_core - JUCE-based implementation of the Stage audio engine.
// AGPL-3.0-or-later.
#include "stage_core/engine.h"

#include <juce_audio_devices/juce_audio_devices.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <thread>

namespace stage {

namespace {

constexpr uint64_t NO_LOCATE = std::numeric_limits<uint64_t>::max();
constexpr double kMinBpm = 20.0;
constexpr double kMaxBpm = 300.0;
constexpr double kFallbackSampleRate = 48000.0;
constexpr int kFallbackBlock = 480;

void copy_string(char *dst, size_t dst_size, const juce::String &src) {
	if (dst_size == 0) {
		return;
	}
	const juce::CharPointer_UTF8 utf8(src.toRawUTF8());
	const size_t len = std::min<size_t>(utf8.sizeInBytes() > 0 ? (size_t)(utf8.sizeInBytes() - 1) : 0, dst_size - 1);
	std::memcpy(dst, src.toRawUTF8(), len);
	dst[len] = '\0';
}

} // namespace

struct Engine::Impl final : public juce::AudioIODeviceCallback {
	// JUCE GUI/message initialiser must outlive the device manager.
	juce::ScopedJuceInitialiser_GUI juce_init;
	std::unique_ptr<juce::AudioDeviceManager> device_manager;
	std::string device_manager_error;

	std::atomic<bool> playing{ false };
	std::atomic<double> bpm{ 120.0 };
	std::atomic<bool> metronome{ true };
	std::atomic<float> metronome_gain{ 0.22f };
	std::atomic<uint64_t> position_samples{ 0 };
	std::atomic<uint64_t> pending_locate{ NO_LOCATE };
	std::atomic<uint64_t> callbacks{ 0 };
	std::atomic<double> current_sample_rate{ 0.0 };

	// Audio-thread-only state.
	uint64_t last_beat = std::numeric_limits<uint64_t>::max();
	int click_remaining = 0;
	int click_total = 0;
	double click_phase = 0.0;
	double click_freq = 880.0;
	float click_amp = 0.0f;

	// Silent fallback clock used when no audio device exists.
	std::thread fallback_thread;
	std::atomic<bool> fallback_running{ false };

	~Impl() override {
		stop_fallback();
		if (device_manager) {
			device_manager->removeAudioCallback(this);
			device_manager->closeAudioDevice();
			device_manager.reset();
		}
	}

	void stop_fallback() {
		fallback_running.store(false);
		if (fallback_thread.joinable()) {
			fallback_thread.join();
		}
	}

	void trigger_click(uint64_t beat_index, int sample_rate) {
		click_total = std::max(1, (int)(sample_rate * 0.035));
		click_remaining = click_total;
		click_phase = 0.0;
		const bool accent = (beat_index % 4) == 0;
		click_freq = accent ? 1320.0 : 880.0;
		click_amp = accent ? 1.0f : 0.8f;
	}

	// Core transport + metronome renderer. Shared by the real audio callback
	// and the silent fallback clock. Never allocates, locks or touches Godot.
	void render_block(float *const *outputs, int num_outputs, int num_samples) {
		const uint64_t pending = pending_locate.exchange(NO_LOCATE, std::memory_order_acq_rel);
		if (pending != NO_LOCATE) {
			position_samples.store(pending, std::memory_order_relaxed);
			last_beat = std::numeric_limits<uint64_t>::max();
		}

		const bool is_playing = playing.load(std::memory_order_relaxed);
		const double sr = current_sample_rate.load(std::memory_order_relaxed) > 0.0
				? current_sample_rate.load(std::memory_order_relaxed)
				: kFallbackSampleRate;
		const double tempo = bpm.load(std::memory_order_relaxed);
		const bool metro = metronome.load(std::memory_order_relaxed);
		const float gain = metronome_gain.load(std::memory_order_relaxed);
		const double samples_per_beat = sr * 60.0 / tempo;

		uint64_t pos = position_samples.load(std::memory_order_relaxed);

		if (!is_playing) {
			// Pause: silent, and restarting play retriggers the click on the current beat.
			last_beat = std::numeric_limits<uint64_t>::max();
			click_remaining = 0;
			for (int ch = 0; ch < num_outputs; ++ch) {
				if (outputs[ch]) {
					std::memset(outputs[ch], 0, sizeof(float) * (size_t)num_samples);
				}
			}
			callbacks.fetch_add(1, std::memory_order_relaxed);
			return;
		}

		for (int i = 0; i < num_samples; ++i) {
			const uint64_t beat_index = (uint64_t)std::floor((double)pos / samples_per_beat);
			if (beat_index != last_beat) {
				last_beat = beat_index;
				if (metro) {
					trigger_click(beat_index, (int)sr);
				}
			}
			float sample = 0.0f;
			if (click_remaining > 0) {
				const float env = (float)click_remaining / (float)click_total;
				sample = (float)std::sin(click_phase) * env * env * click_amp * gain;
				click_phase += juce::MathConstants<double>::twoPi * click_freq / sr;
				--click_remaining;
			}
			for (int ch = 0; ch < num_outputs; ++ch) {
				if (outputs[ch]) {
					outputs[ch][i] = sample;
				}
			}
			++pos;
		}
		position_samples.store(pos, std::memory_order_relaxed);
		callbacks.fetch_add(1, std::memory_order_relaxed);
	}

	// juce::AudioIODeviceCallback
	void audioDeviceIOCallbackWithContext(const float *const *, int, float *const *output_channel_data,
			int num_output_channels, int num_samples, const juce::AudioIODeviceCallbackContext &) override {
		render_block(output_channel_data, num_output_channels, num_samples);
	}

	void audioDeviceAboutToStart(juce::AudioIODevice *device) override {
		current_sample_rate.store(device->getCurrentSampleRate(), std::memory_order_relaxed);
		last_beat = std::numeric_limits<uint64_t>::max();
		click_remaining = 0;
	}

	void audioDeviceStopped() override {
		click_remaining = 0;
	}
};

Engine::Engine() : impl_(std::make_unique<Impl>()) {}

Engine::~Engine() {
	shutdown();
}

bool Engine::start() {
	if (!impl_) {
		return false;
	}
	if (impl_->device_manager) {
		return true;
	}

	auto manager = std::make_unique<juce::AudioDeviceManager>();
	const juce::String error = manager->initialiseWithDefaultDevices(0, 2);
	if (error.isNotEmpty()) {
		impl_->device_manager_error = error.toStdString();
		// No usable device: run the transport on a silent clock so the UI works.
		impl_->stop_fallback();
		impl_->current_sample_rate.store(0.0, std::memory_order_relaxed);
		impl_->fallback_running.store(true);
		Impl *impl = impl_.get();
		impl->fallback_thread = std::thread([impl]() {
			using clock = std::chrono::steady_clock;
			auto next = clock::now();
			while (impl->fallback_running.load(std::memory_order_relaxed)) {
				impl->render_block(nullptr, 0, kFallbackBlock);
				next += std::chrono::microseconds((long long)(kFallbackBlock * 1e6 / kFallbackSampleRate));
				std::this_thread::sleep_until(next);
			}
		});
		return false;
	}

	impl_->device_manager_error.clear();
	manager->addAudioCallback(impl_.get());
	impl_->device_manager = std::move(manager);
	return true;
}

void Engine::shutdown() {
	if (!impl_) {
		return;
	}
	impl_->stop_fallback();
	if (impl_->device_manager) {
		impl_->device_manager->removeAudioCallback(impl_.get());
		impl_->device_manager->closeAudioDevice();
		impl_->device_manager.reset();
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
	const double sr = impl_->current_sample_rate.load(std::memory_order_relaxed) > 0.0
			? impl_->current_sample_rate.load(std::memory_order_relaxed)
			: kFallbackSampleRate;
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

Telemetry Engine::telemetry() const {
	Telemetry t;
	if (!impl_) {
		return t;
	}
	t.playing = impl_->playing.load(std::memory_order_relaxed);
	t.metronome = impl_->metronome.load(std::memory_order_relaxed);
	t.tempo_bpm = impl_->bpm.load(std::memory_order_relaxed);
	t.callbacks = impl_->callbacks.load(std::memory_order_relaxed);
	copy_string(t.last_error, sizeof(t.last_error), juce::String(impl_->device_manager_error));

	double sr = kFallbackSampleRate;
	if (impl_->device_manager) {
		if (auto *device = impl_->device_manager->getCurrentAudioDevice()) {
			t.audio_active = device->isOpen() && device->isPlaying();
			sr = device->getCurrentSampleRate();
			t.sample_rate = sr;
			t.buffer_frames = device->getCurrentBufferSizeSamples();
			t.output_channels = device->getActiveOutputChannels().countNumberOfSetBits();
			t.xruns = impl_->device_manager->getXRunCount();
			t.cpu_load = impl_->device_manager->getCpuUsage();
			copy_string(t.device_name, sizeof(t.device_name), device->getName());
			copy_string(t.driver_name, sizeof(t.driver_name), device->getTypeName());
		}
	}

	const double seconds = (double)impl_->position_samples.load(std::memory_order_relaxed) / sr;
	t.transport_seconds = seconds;
	t.transport_beats = seconds * t.tempo_bpm / 60.0;
	return t;
}

} // namespace stage
