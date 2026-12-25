// stage_core plugin hosting: VST3 (via JUCE) and CLAP (native host).
// AGPL-3.0-or-later.
#include "plugin_host.h"

#include <clap/clap.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace stage {

// ============================================================================
// Shared native editor window host
// ============================================================================
namespace {

const wchar_t *kEditorWindowClassName = L"StagePluginEditorWindow";

struct EditorWindowRecord {
	HWND hwnd = nullptr;
	EditorWindowHost *host = nullptr;
	bool closing = false;
};

std::mutex &editorMapMutex() {
	static std::mutex m;
	return m;
}

std::unordered_map<HWND, EditorWindowRecord *> &editorMap() {
	static std::unordered_map<HWND, EditorWindowRecord *> m;
	return m;
}

EditorWindowRecord *findEditorRecord(HWND hwnd) {
	std::lock_guard<std::mutex> lock(editorMapMutex());
	auto it = editorMap().find(hwnd);
	return it == editorMap().end() ? nullptr : it->second;
}

LRESULT CALLBACK editorWindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
	switch (msg) {
		case WM_SIZE: {
			EditorWindowRecord *rec = findEditorRecord(hwnd);
			if (rec && rec->host && !rec->closing) {
				rec->host->onEditorWindowResized((int)LOWORD(lParam), (int)HIWORD(lParam));
			}
			return 0;
		}
		case WM_CLOSE: {
			EditorWindowRecord *rec = findEditorRecord(hwnd);
			if (rec && rec->host && !rec->closing) {
				rec->closing = true;
				rec->host->onEditorWindowClosed();
				if (findEditorRecord(hwnd)) {
					DestroyWindow(hwnd);
				}
			} else {
				DestroyWindow(hwnd);
			}
			return 0;
		}
		case WM_NCDESTROY: {
			EditorWindowRecord *rec = nullptr;
			{
				std::lock_guard<std::mutex> lock(editorMapMutex());
				auto it = editorMap().find(hwnd);
				if (it != editorMap().end()) {
					rec = it->second;
					editorMap().erase(it);
				}
			}
			if (rec) {
				EditorWindowHost *host = rec->host;
				bool closing = rec->closing;
				delete rec;
				if (host && !closing) {
					host->onEditorWindowClosed();
				}
			}
			return 0;
		}
		default:
			break;
	}
	return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void ensureEditorWindowClass() {
	static bool registered = false;
	if (registered) {
		return;
	}
	WNDCLASSEXW wc{};
	wc.cbSize = sizeof(wc);
	wc.style = CS_DBLCLKS;
	wc.lpfnWndProc = editorWindowProc;
	wc.hInstance = GetModuleHandleW(nullptr);
	wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); // IDC_ARROW
	wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
	wc.lpszClassName = kEditorWindowClassName;
	RegisterClassExW(&wc);
	registered = true;
}

} // namespace

void *createEditorWindow(void *owner_hwnd, const std::string &title, int width, int height, bool resizable, EditorWindowHost *host) {
	ensureEditorWindowClass();
	width = std::max(160, width);
	height = std::max(80, height);

	DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
	if (!resizable) {
		style &= ~(DWORD)(WS_THICKFRAME | WS_MAXIMIZEBOX);
	}
	RECT rc{ 0, 0, width, height };
	AdjustWindowRectEx(&rc, style, FALSE, 0);
	const int winW = rc.right - rc.left;
	const int winH = rc.bottom - rc.top;

	int x = CW_USEDEFAULT;
	int y = CW_USEDEFAULT;
	if (owner_hwnd) {
		RECT orc{};
		if (GetWindowRect((HWND)owner_hwnd, &orc)) {
			x = orc.left + ((orc.right - orc.left) - winW) / 2;
			y = orc.top + ((orc.bottom - orc.top) - winH) / 2;
			if (x < 0) {
				x = 0;
			}
			if (y < 0) {
				y = 0;
			}
		}
	}

	const std::wstring wtitle = juce::String(title).toWideCharPointer();
	HWND hwnd = CreateWindowExW(WS_EX_APPWINDOW, kEditorWindowClassName, wtitle.c_str(), style, x, y, winW, winH,
			(HWND)owner_hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
	if (!hwnd) {
		return nullptr;
	}

	EditorWindowRecord *rec = new EditorWindowRecord{ hwnd, host, false };
	{
		std::lock_guard<std::mutex> lock(editorMapMutex());
		editorMap()[hwnd] = rec;
	}
	ShowWindow(hwnd, SW_SHOW);
	UpdateWindow(hwnd);
	return hwnd;
}

void destroyEditorWindow(void *hwnd_ptr) {
	HWND hwnd = (HWND)hwnd_ptr;
	if (!hwnd) {
		return;
	}
	EditorWindowRecord *rec = nullptr;
	{
		std::lock_guard<std::mutex> lock(editorMapMutex());
		auto it = editorMap().find(hwnd);
		if (it != editorMap().end()) {
			rec = it->second;
			editorMap().erase(it);
		}
	}
	delete rec;
	if (IsWindow(hwnd)) {
		DestroyWindow(hwnd);
	}
}

void resizeEditorWindowClient(void *hwnd_ptr, int width, int height) {
	HWND hwnd = (HWND)hwnd_ptr;
	if (!hwnd || !IsWindow(hwnd)) {
		return;
	}
	width = std::max(80, width);
	height = std::max(40, height);
	RECT rc{ 0, 0, width, height };
	const DWORD style = (DWORD)GetWindowLongPtrW(hwnd, GWL_STYLE);
	const DWORD exStyle = (DWORD)GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
	AdjustWindowRectEx(&rc, style, FALSE, exStyle);
	SetWindowPos(hwnd, nullptr, 0, 0, rc.right - rc.left, rc.bottom - rc.top,
			SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// ============================================================================
// VST3 via JUCE
// ============================================================================
namespace {

class JucePluginInstance final : public PluginInstance, public EditorWindowHost {
public:
	JucePluginInstance(juce::PluginDescription d, std::unique_ptr<juce::AudioPluginInstance> p, double sample_rate, int max_block) :
			desc(std::move(d)), plugin(std::move(p)) {
		name_ = desc.name.toStdString();
		format_ = "VST3";
		path_ = desc.fileOrIdentifier.toStdString();
		uid_ = desc.createIdentifierString().toStdString();
		instrument_ = desc.isInstrument;
		buffer.setSize(2, std::max(1, max_block), false, true, true);
		midi_buffer.ensureSize(4096);
		plugin->disableNonMainBuses();
		plugin->prepareToPlay(sample_rate, std::max(1, max_block));
	}

	~JucePluginInstance() override {
		closeEditor();
		plugin.reset();
	}

	const std::string &name() const override { return name_; }
	const std::string &format() const override { return format_; }
	const std::string &path() const override { return path_; }
	const std::string &uid() const override { return uid_; }
	bool isInstrument() const override { return instrument_; }

	int paramCount() const override {
		return plugin ? plugin->getParameters().size() : 0;
	}

	bool paramInfo(int index, PluginParam *out) const override {
		if (!plugin || !out) {
			return false;
		}
		const auto &params = plugin->getParameters();
		if (index < 0 || index >= params.size()) {
			return false;
		}
		juce::AudioProcessorParameter *p = params[index];
		if (!p) {
			return false;
		}
		out->name = p->getName(96).toStdString();
		out->value = p->getValue();
		out->min_value = 0.0f;
		out->max_value = 1.0f;
		out->text = p->getCurrentValueAsText().toStdString();
		out->stepped = p->getNumSteps() > 0 && p->getNumSteps() < 1000;
		out->read_only = false;
		return true;
	}

	void setParam(int index, float value) override {
		if (!plugin) {
			return;
		}
		const auto &params = plugin->getParameters();
		if (index < 0 || index >= params.size() || !params[index]) {
			return;
		}
		params[index]->setValueNotifyingHost(std::clamp(value, 0.0f, 1.0f));
	}

	bool getState(std::string *out) const override {
		if (!plugin || !out) {
			return false;
		}
		juce::MemoryBlock block;
		plugin->getStateInformation(block);
		out->assign((const char *)block.getData(), block.getSize());
		return true;
	}

	bool setState(const std::string &data) override {
		if (!plugin) {
			return false;
		}
		plugin->setStateInformation(data.data(), (int)data.size());
		return true;
	}

	void prepare(double sample_rate, int max_block) override {
		if (!plugin) {
			return;
		}
		const int block = std::max(1, max_block);
		if (buffer.getNumSamples() < block) {
			buffer.setSize(2, block, false, true, true);
		}
		plugin->prepareToPlay(sample_rate, block);
	}

	void process(float *left, float *right, int num_samples, const PluginMidiEvent *midi, int midi_count) override {
		if (!plugin || num_samples <= 0) {
			return;
		}
		if (num_samples > buffer.getNumSamples()) {
			num_samples = buffer.getNumSamples();
		}
		juce::ScopedNoDenormals no_denormals;
		float *channels[2] = { buffer.getWritePointer(0), buffer.getWritePointer(1) };
		std::memcpy(channels[0], left, sizeof(float) * (size_t)num_samples);
		std::memcpy(channels[1], right, sizeof(float) * (size_t)num_samples);

		midi_buffer.clear();
		for (int i = 0; i < midi_count; ++i) {
			if (midi[i].size > 0) {
				midi_buffer.addEvent(juce::MidiMessage(midi[i].data, midi[i].size), midi[i].sample_offset);
			}
		}

		juce::AudioBuffer<float> block(channels, 2, num_samples);
		plugin->processBlock(block, midi_buffer);

		std::memcpy(left, channels[0], sizeof(float) * (size_t)num_samples);
		std::memcpy(right, channels[1], sizeof(float) * (size_t)num_samples);
	}

	void reset() override {
		if (plugin) {
			plugin->reset();
		}
	}

	bool openEditor(void *owner_hwnd) override {
		if (editor) {
			return true;
		}
		if (!plugin) {
			return false;
		}
		editor.reset(plugin->createEditorIfNeeded());
		if (!editor) {
			return false;
		}
		const int w = std::max(200, editor->getWidth());
		const int h = std::max(120, editor->getHeight());
		editor_hwnd = createEditorWindow(owner_hwnd, name_, w, h, editor->isResizable(), this);
		if (!editor_hwnd) {
			plugin->editorBeingDeleted(editor.get());
			editor.reset();
			return false;
		}
		editor->addToDesktop(0, editor_hwnd);
		RECT rc{};
		GetClientRect((HWND)editor_hwnd, &rc);
		editor->setBounds(0, 0, std::max(1, (int)(rc.right - rc.left)), std::max(1, (int)(rc.bottom - rc.top)));
		editor->setVisible(true);
		return true;
	}

	void closeEditor() override {
		if (editor) {
			editor->setVisible(false);
			editor->removeFromDesktop();
			if (plugin) {
				plugin->editorBeingDeleted(editor.get());
			}
			editor.reset();
		}
		if (editor_hwnd) {
			void *h = editor_hwnd;
			editor_hwnd = nullptr;
			destroyEditorWindow(h);
		}
	}

	bool isEditorOpen() const override {
		return editor != nullptr;
	}

	void onEditorWindowResized(int width, int height) override {
		if (editor && width > 0 && height > 0) {
			editor->setBounds(0, 0, width, height);
		}
	}

	void onEditorWindowClosed() override {
		closeEditor();
	}

private:
	juce::PluginDescription desc;
	std::unique_ptr<juce::AudioPluginInstance> plugin;
	std::unique_ptr<juce::AudioProcessorEditor> editor;
	void *editor_hwnd = nullptr;
	std::string name_;
	std::string format_;
	std::string path_;
	std::string uid_;
	bool instrument_ = false;
	juce::AudioBuffer<float> buffer;
	juce::MidiBuffer midi_buffer;
};

} // namespace

std::unique_ptr<PluginInstance> createVst3Plugin(const juce::PluginDescription &desc, double sample_rate, int max_block, std::string *error) {
	juce::AudioPluginFormatManager manager;
	manager.addFormat(std::make_unique<juce::VST3PluginFormat>());
	juce::String err;
	std::unique_ptr<juce::AudioPluginInstance> instance = manager.createPluginInstance(desc, sample_rate, max_block, err);
	if (!instance) {
		if (error) {
			*error = err.toStdString();
		}
		return nullptr;
	}
	return std::make_unique<JucePluginInstance>(desc, std::move(instance), sample_rate, max_block);
}

void scanVst3Plugins(std::vector<AvailablePluginEntry> *out, std::atomic<bool> *cancel) {
	if (!out) {
		return;
	}
	juce::FileSearchPath search_path;
	auto add_dir = [&search_path](const juce::String &p) {
		juce::File d(p);
		if (d.isDirectory()) {
			search_path.add(d);
		}
	};
	add_dir("C:\\Program Files\\Common Files\\VST3");
	add_dir("C:\\Program Files (x86)\\Common Files\\VST3");
	if (const char *local = std::getenv("LOCALAPPDATA")) {
		add_dir(juce::String(local) + "\\Programs\\Common\\VST3");
	}
	if (const char *vst3_path = std::getenv("VST3_PATH")) {
		juce::StringArray parts;
		parts.addTokens(vst3_path, ";", "");
		for (const auto &p : parts) {
			add_dir(p);
		}
	}
	if (search_path.getNumPaths() == 0) {
		return;
	}

	juce::VST3PluginFormat format;
	juce::KnownPluginList list;
	juce::File dead = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("stage_vst3_deadmanspedal.txt");
	juce::PluginDirectoryScanner scanner(list, format, search_path, true, dead, false);
	juce::String scanned_name;
	while (!(cancel && cancel->load()) && scanner.scanNextFile(false, scanned_name)) {
	}
	for (const juce::PluginDescription &d : list.getTypes()) {
		AvailablePluginEntry e;
		e.name = d.name.toStdString();
		e.vendor = d.manufacturerName.toStdString();
		e.format = "VST3";
		e.path = d.fileOrIdentifier.toStdString();
		e.uid = d.createIdentifierString().toStdString();
		e.is_instrument = d.isInstrument;
		if (auto xml = d.createXml()) {
			e.vst3_xml = xml->toString().toStdString();
		}
		out->push_back(std::move(e));
	}
}

// ============================================================================
// CLAP native host
// ============================================================================
namespace {

constexpr int kClapMaxBlock = 2048;
constexpr int kClapMaxParams = 128;
constexpr int kClapMaxEvents = 512;
constexpr int kClapMaxPorts = 4;
constexpr int kClapMaxChannels = 16;

union ClapEventStorage {
	clap_event_header_t header;
	clap_event_note_t note;
	clap_event_param_value_t param;
	clap_event_midi_t midi;
};

struct ClapStreamCtx {
	const std::string *str = nullptr;
	size_t pos = 0;
};

int64_t CLAP_ABI clapOStreamWrite(const clap_ostream_t *stream, const void *buffer, uint64_t size) {
	auto *out = (std::string *)stream->ctx;
	out->append((const char *)buffer, (size_t)size);
	return (int64_t)size;
}

int64_t CLAP_ABI clapIStreamRead(const clap_istream_t *stream, void *buffer, uint64_t size) {
	auto *ctx = (ClapStreamCtx *)stream->ctx;
	if (!ctx || !ctx->str || ctx->pos >= ctx->str->size()) {
		return 0;
	}
	const size_t remaining = ctx->str->size() - ctx->pos;
	const size_t n = std::min<size_t>(remaining, (size_t)size);
	std::memcpy(buffer, ctx->str->data() + ctx->pos, n);
	ctx->pos += n;
	return (int64_t)n;
}

class ClapPluginInstance final : public PluginInstance, public EditorWindowHost {
public:
	ClapPluginInstance() = default;
	~ClapPluginInstance() override { shutdown(); }

	bool initInstance(const std::string &path, const std::string &plugin_id, double sample_rate, int max_block, std::string *error) {
		path_ = path;
		uid_ = plugin_id;
		format_ = "CLAP";

		module_ = LoadLibraryW(juce::String(path).toWideCharPointer());
		if (!module_) {
			if (error) {
				*error = "LoadLibrary failed for " + path;
			}
			return false;
		}
		entry_ = (const clap_plugin_entry_t *)GetProcAddress(module_, "clap_entry");
		if (!entry_) {
			if (error) {
				*error = "clap_entry symbol not found";
			}
			shutdown();
			return false;
		}
		if (!clap_version_is_compatible(entry_->clap_version)) {
			if (error) {
				*error = "incompatible CLAP version";
			}
			shutdown();
			return false;
		}
		if (!entry_->init(path.c_str())) {
			if (error) {
				*error = "clap_entry.init failed";
			}
			shutdown();
			return false;
		}
		entry_initialized_ = true;
		factory_ = (const clap_plugin_factory_t *)entry_->get_factory(CLAP_PLUGIN_FACTORY_ID);
		if (!factory_) {
			if (error) {
				*error = "CLAP plugin factory not found";
			}
			shutdown();
			return false;
		}

		main_thread_id_ = std::this_thread::get_id();
		host_.clap_version = CLAP_VERSION;
		host_.host_data = this;
		host_.name = "Stage";
		host_.vendor = "Stage";
		host_.url = "https://github.com/1051093860/godot";
		host_.version = "0.1.0";
		host_.get_extension = hostGetExtension;
		host_.request_restart = hostRequestRestart;
		host_.request_process = hostRequestProcess;
		host_.request_callback = hostRequestCallback;

		host_thread_check_.is_main_thread = hostIsMainThread;
		host_thread_check_.is_audio_thread = hostIsAudioThread;

		host_params_.rescan = hostParamsRescan;
		host_params_.clear = hostParamsClear;
		host_params_.request_flush = hostParamsRequestFlush;

		host_gui_.resize_hints_changed = hostGuiResizeHintsChanged;
		host_gui_.request_resize = hostGuiRequestResize;
		host_gui_.request_show = hostGuiRequestShow;
		host_gui_.request_hide = hostGuiRequestHide;
		host_gui_.closed = hostGuiClosed;

		host_state_.mark_dirty = hostStateMarkDirty;
		host_latency_.changed = hostLatencyChanged;
		host_note_ports_.supported_dialects = hostNotePortsSupportedDialects;
		host_note_ports_.rescan = hostNotePortsRescan;

		plugin_ = factory_->create_plugin(factory_, &host_, plugin_id.c_str());
		if (!plugin_) {
			if (error) {
				*error = "create_plugin failed for " + plugin_id;
			}
			shutdown();
			return false;
		}
		if (!plugin_->init(plugin_)) {
			if (error) {
				*error = "plugin init failed";
			}
			plugin_->destroy(plugin_);
			plugin_ = nullptr;
			shutdown();
			return false;
		}

		name_ = (plugin_->desc && plugin_->desc->name) ? plugin_->desc->name : plugin_id;

		params_ = (const clap_plugin_params_t *)plugin_->get_extension(plugin_, CLAP_EXT_PARAMS);
		state_ = (const clap_plugin_state_t *)plugin_->get_extension(plugin_, CLAP_EXT_STATE);
		gui_ = (const clap_plugin_gui_t *)plugin_->get_extension(plugin_, CLAP_EXT_GUI);
		audio_ports_ = (const clap_plugin_audio_ports_t *)plugin_->get_extension(plugin_, CLAP_EXT_AUDIO_PORTS);
		note_ports_ = (const clap_plugin_note_ports_t *)plugin_->get_extension(plugin_, CLAP_EXT_NOTE_PORTS);

		bool feature_instrument = false;
		if (plugin_->desc && plugin_->desc->features) {
			for (const char *const *f = plugin_->desc->features; *f; ++f) {
				if (std::strcmp(*f, CLAP_PLUGIN_FEATURE_INSTRUMENT) == 0 ||
						std::strcmp(*f, CLAP_PLUGIN_FEATURE_SYNTHESIZER) == 0 ||
						std::strcmp(*f, CLAP_PLUGIN_FEATURE_SAMPLER) == 0 ||
						std::strcmp(*f, CLAP_PLUGIN_FEATURE_DRUM) == 0 ||
						std::strcmp(*f, CLAP_PLUGIN_FEATURE_DRUM_MACHINE) == 0) {
					feature_instrument = true;
				}
			}
		}

		in_port_count_ = 0;
		out_port_count_ = 0;
		if (audio_ports_) {
			in_port_count_ = std::min<int>(kClapMaxPorts, (int)audio_ports_->count(plugin_, true));
			out_port_count_ = std::min<int>(kClapMaxPorts, (int)audio_ports_->count(plugin_, false));
			for (int p = 0; p < in_port_count_; ++p) {
				clap_audio_port_info_t info{};
				in_port_channels_[p] = audio_ports_->get(plugin_, (uint32_t)p, true, &info)
						? std::min<uint32_t>(info.channel_count, kClapMaxChannels)
						: 0;
			}
			for (int p = 0; p < out_port_count_; ++p) {
				clap_audio_port_info_t info{};
				out_port_channels_[p] = audio_ports_->get(plugin_, (uint32_t)p, false, &info)
						? std::min<uint32_t>(info.channel_count, kClapMaxChannels)
						: 0;
			}
		} else {
			in_port_count_ = 1;
			in_port_channels_[0] = 2;
			out_port_count_ = 1;
			out_port_channels_[0] = 2;
		}
		const bool has_note_in = note_ports_ && note_ports_->count(plugin_, true) > 0;
		instrument_ = feature_instrument || (in_port_count_ == 0 && has_note_in);

		param_count_ = 0;
		if (params_) {
			const uint32_t n = params_->count(plugin_);
			param_count_ = (int)std::min<uint32_t>(n, kClapMaxParams);
			for (int i = 0; i < param_count_; ++i) {
				clap_param_info_t info{};
				if (params_->get_info(plugin_, (uint32_t)i, &info)) {
					param_infos_[i] = info;
					pending_values_[i].store(info.default_value);
				} else {
					param_infos_[i] = {};
					param_infos_[i].id = CLAP_INVALID_ID;
					pending_values_[i].store(0.0);
				}
				pending_dirty_[i].store(false);
			}
		}

		prepare(sample_rate, max_block);
		return true;
	}

	void shutdown() {
		closeEditor();
		if (plugin_) {
			if (active_) {
				plugin_->deactivate(plugin_);
				active_ = false;
			}
			plugin_->destroy(plugin_);
			plugin_ = nullptr;
		}
		if (entry_ && entry_initialized_) {
			entry_->deinit();
			entry_initialized_ = false;
		}
		if (module_) {
			FreeLibrary(module_);
			module_ = nullptr;
		}
		entry_ = nullptr;
		factory_ = nullptr;
	}

	const std::string &name() const override { return name_; }
	const std::string &format() const override { return format_; }
	const std::string &path() const override { return path_; }
	const std::string &uid() const override { return uid_; }
	bool isInstrument() const override { return instrument_; }

	int paramCount() const override { return param_count_; }

	bool paramInfo(int index, PluginParam *out) const override {
		if (!params_ || !plugin_ || !out || index < 0 || index >= param_count_) {
			return false;
		}
		const clap_param_info_t &info = param_infos_[index];
		if (info.id == CLAP_INVALID_ID) {
			return false;
		}
		double value = pending_values_[index].load();
		if (!pending_dirty_[index].load()) {
			double live = value;
			if (params_->get_value(plugin_, info.id, &live)) {
				value = live;
			}
		}
		out->name = info.name;
		out->value = (float)value;
		out->min_value = (float)info.min_value;
		out->max_value = (float)info.max_value;
		out->stepped = (info.flags & CLAP_PARAM_IS_STEPPED) != 0;
		out->read_only = (info.flags & CLAP_PARAM_IS_READONLY) != 0;
		char text[128] = {};
		if (params_->value_to_text(plugin_, info.id, value, text, sizeof(text))) {
			out->text = text;
		} else {
			out->text.clear();
		}
		return true;
	}

	void setParam(int index, float value) override {
		if (index < 0 || index >= param_count_) {
			return;
		}
		const clap_param_info_t &info = param_infos_[index];
		if (info.id == CLAP_INVALID_ID || (info.flags & CLAP_PARAM_IS_READONLY)) {
			return;
		}
		const double clamped = std::clamp((double)value, info.min_value, info.max_value);
		pending_values_[index].store(clamped);
		pending_dirty_[index].store(true);
	}

	bool getState(std::string *out) const override {
		if (!state_ || !plugin_ || !out) {
			return false;
		}
		std::string data;
		clap_ostream_t stream{ &data, clapOStreamWrite };
		if (!state_->save(plugin_, &stream)) {
			return false;
		}
		*out = std::move(data);
		return true;
	}

	bool setState(const std::string &data) override {
		if (!state_ || !plugin_) {
			return false;
		}
		ClapStreamCtx ctx{ &data, 0 };
		clap_istream_t stream{ &ctx, clapIStreamRead };
		return state_->load(plugin_, &stream);
	}

	void prepare(double sample_rate, int max_block) override {
		if (!plugin_) {
			return;
		}
		sample_rate_ = sample_rate;
		max_frames_ = (uint32_t)std::clamp(max_block, 1, kClapMaxBlock);
		if (active_) {
			plugin_->deactivate(plugin_);
			active_ = false;
		}
		processing_ = false;
		if (plugin_->activate(plugin_, sample_rate_, 1, max_frames_)) {
			active_ = true;
			needs_start_ = true;
		}
		steady_time_ = 0;
	}

	void process(float *left, float *right, int num_samples, const PluginMidiEvent *midi, int midi_count) override {
		if (!plugin_ || !active_ || num_samples <= 0) {
			return;
		}
		if (num_samples > kClapMaxBlock) {
			num_samples = kClapMaxBlock;
		}
		audio_thread_id_.store(std::this_thread::get_id());
		if (needs_start_) {
			if (plugin_->start_processing(plugin_)) {
				processing_ = true;
			}
			needs_start_ = false;
		}

		const size_t bytes = sizeof(float) * (size_t)num_samples;
		std::memset(dummy_in_[0], 0, bytes);
		std::memset(dummy_in_[1], 0, bytes);
		std::memset(dummy_out_[0], 0, bytes);
		std::memset(dummy_out_[1], 0, bytes);

		for (int p = 0; p < in_port_count_; ++p) {
			clap_audio_buffer_t &b = in_bufs_[p];
			b.data32 = in_ptrs_[p];
			b.data64 = nullptr;
			b.channel_count = in_port_channels_[p];
			b.latency = 0;
			b.constant_mask = 0;
			for (uint32_t c = 0; c < b.channel_count; ++c) {
				if (p == 0 && c == 0) {
					in_ptrs_[p][c] = left;
				} else if (p == 0 && c == 1) {
					in_ptrs_[p][c] = right;
				} else {
					in_ptrs_[p][c] = dummy_in_[c & 1];
				}
			}
		}
		for (int p = 0; p < out_port_count_; ++p) {
			clap_audio_buffer_t &b = out_bufs_[p];
			b.data32 = out_ptrs_[p];
			b.data64 = nullptr;
			b.channel_count = out_port_channels_[p];
			b.latency = 0;
			b.constant_mask = 0;
			for (uint32_t c = 0; c < b.channel_count; ++c) {
				if (p == 0 && c == 0) {
					out_ptrs_[p][c] = out_scratch_[0];
				} else if (p == 0 && c == 1) {
					out_ptrs_[p][c] = out_scratch_[1];
				} else {
					out_ptrs_[p][c] = dummy_out_[c & 1];
				}
			}
		}

		event_count_ = 0;
		for (int i = 0; i < param_count_; ++i) {
			if (pending_dirty_[i].exchange(false, std::memory_order_acq_rel)) {
				if (event_count_ < kClapMaxEvents) {
					clap_event_param_value_t &ev = events_[event_count_++].param;
					std::memset(&ev, 0, sizeof(ev));
					ev.header.size = sizeof(clap_event_param_value_t);
					ev.header.time = 0;
					ev.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
					ev.header.type = CLAP_EVENT_PARAM_VALUE;
					ev.header.flags = 0;
					ev.param_id = param_infos_[i].id;
					ev.cookie = param_infos_[i].cookie;
					ev.note_id = -1;
					ev.port_index = -1;
					ev.channel = -1;
					ev.key = -1;
					ev.value = pending_values_[i].load(std::memory_order_relaxed);
				}
			}
		}
		for (int i = 0; i < midi_count && event_count_ < kClapMaxEvents; ++i) {
			const PluginMidiEvent &m = midi[i];
			if (m.size < 2) {
				continue;
			}
			const uint8_t status = m.data[0] & 0xF0;
			const uint32_t time = (uint32_t)std::clamp(m.sample_offset, 0, num_samples - 1);
			if (status == 0x90 || status == 0x80) {
				const bool on = (status == 0x90) && (m.size >= 3) && (m.data[2] > 0);
				clap_event_note_t &ev = events_[event_count_++].note;
				std::memset(&ev, 0, sizeof(ev));
				ev.header.size = sizeof(clap_event_note_t);
				ev.header.time = time;
				ev.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
				ev.header.type = on ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF;
				ev.header.flags = 0;
				ev.note_id = -1;
				ev.port_index = 0;
				ev.channel = (int16_t)(m.data[0] & 0x0F);
				ev.key = (int16_t)(m.data[1] & 0x7F);
				ev.velocity = on ? (double)m.data[2] / 127.0 : 0.0;
			} else {
				clap_event_midi_t &ev = events_[event_count_++].midi;
				std::memset(&ev, 0, sizeof(ev));
				ev.header.size = sizeof(clap_event_midi_t);
				ev.header.time = time;
				ev.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
				ev.header.type = CLAP_EVENT_MIDI;
				ev.header.flags = 0;
				ev.port_index = 0;
				ev.data[0] = m.data[0];
				ev.data[1] = m.data[1];
				ev.data[2] = m.size > 2 ? m.data[2] : 0;
			}
		}

		in_events_.ctx = this;
		in_events_.size = inEventsSize;
		in_events_.get = inEventsGet;
		out_events_.ctx = this;
		out_events_.try_push = outEventsTryPush;

		clap_process_t proc{};
		proc.steady_time = steady_time_;
		proc.frames_count = (uint32_t)num_samples;
		proc.transport = transport_valid_ ? &transport_ : nullptr;
		proc.audio_inputs = in_port_count_ > 0 ? in_bufs_ : nullptr;
		proc.audio_inputs_count = (uint32_t)in_port_count_;
		proc.audio_outputs = out_port_count_ > 0 ? out_bufs_ : nullptr;
		proc.audio_outputs_count = (uint32_t)out_port_count_;
		proc.in_events = &in_events_;
		proc.out_events = &out_events_;

		plugin_->process(plugin_, &proc);
		steady_time_ += num_samples;

		if (bypassed_.load(std::memory_order_relaxed)) {
			if (in_port_count_ > 0 && in_port_channels_[0] > 0) {
				std::memcpy(out_scratch_[0], left, bytes);
				if (out_port_channels_[0] > 1) {
					std::memcpy(out_scratch_[1], right, bytes);
				}
			} else {
				std::memset(out_scratch_[0], 0, bytes);
				std::memset(out_scratch_[1], 0, bytes);
			}
		}

		if (out_port_count_ > 0) {
			if (out_port_channels_[0] >= 2) {
				std::memcpy(left, out_scratch_[0], bytes);
				std::memcpy(right, out_scratch_[1], bytes);
			} else if (out_port_channels_[0] == 1) {
				std::memcpy(left, out_scratch_[0], bytes);
				std::memcpy(right, out_scratch_[0], bytes);
			} else {
				std::memset(left, 0, bytes);
				std::memset(right, 0, bytes);
			}
		} else if (in_port_count_ == 0) {
			std::memset(left, 0, bytes);
			std::memset(right, 0, bytes);
		}
	}

	void reset() override {
		if (plugin_ && active_) {
			plugin_->reset(plugin_);
		}
	}

	void setTransport(bool playing, double tempo_bpm, double beats, double seconds) override {
		transport_valid_ = true;
		std::memset(&transport_, 0, sizeof(transport_));
		transport_.header.size = sizeof(clap_event_transport_t);
		transport_.header.type = CLAP_EVENT_TRANSPORT;
		transport_.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
		transport_.flags = CLAP_TRANSPORT_HAS_TEMPO | CLAP_TRANSPORT_HAS_BEATS_TIMELINE |
				CLAP_TRANSPORT_HAS_TIME_SIGNATURE | (playing ? CLAP_TRANSPORT_IS_PLAYING : 0);
		transport_.song_pos_beats = (int64_t)std::llround(beats * (double)CLAP_BEATTIME_FACTOR);
		transport_.song_pos_seconds = (int64_t)std::llround(seconds * (double)CLAP_SECTIME_FACTOR);
		transport_.tempo = tempo_bpm;
		transport_.tempo_inc = 0.0;
		transport_.tsig_num = 4;
		transport_.tsig_denom = 4;
		const double bar = std::floor(beats / 4.0);
		transport_.bar_start = (int64_t)std::llround(bar * 4.0 * (double)CLAP_BEATTIME_FACTOR);
		transport_.bar_number = (int32_t)bar;
	}

	void setBypass(bool bypass) { bypassed_.store(bypass, std::memory_order_relaxed); }

	bool openEditor(void *owner_hwnd) override {
		if (editor_hwnd_) {
			return true;
		}
		if (!gui_ || !plugin_) {
			return false;
		}
		if (!gui_->is_api_supported(plugin_, CLAP_WINDOW_API_WIN32, false)) {
			return false;
		}
		if (!gui_->create(plugin_, CLAP_WINDOW_API_WIN32, false)) {
			return false;
		}
		gui_created_ = true;
		uint32_t w = 0;
		uint32_t h = 0;
		if (!gui_->get_size(plugin_, &w, &h) || w == 0 || h == 0) {
			w = 640;
			h = 480;
		}
		const bool resizable = gui_->can_resize(plugin_);
		editor_hwnd_ = createEditorWindow(owner_hwnd, name_, (int)w, (int)h, resizable, this);
		if (!editor_hwnd_) {
			gui_->destroy(plugin_);
			gui_created_ = false;
			return false;
		}
		clap_window_t window{};
		window.api = CLAP_WINDOW_API_WIN32;
		window.win32 = editor_hwnd_;
		if (!gui_->set_parent(plugin_, &window)) {
			gui_->destroy(plugin_);
			gui_created_ = false;
			void *hptr = editor_hwnd_;
			editor_hwnd_ = nullptr;
			destroyEditorWindow(hptr);
			return false;
		}
		gui_->show(plugin_);
		return true;
	}

	void closeEditor() override {
		if (gui_ && plugin_ && gui_created_) {
			gui_->hide(plugin_);
			gui_->destroy(plugin_);
			gui_created_ = false;
		}
		if (editor_hwnd_) {
			void *hptr = editor_hwnd_;
			editor_hwnd_ = nullptr;
			destroyEditorWindow(hptr);
		}
	}

	bool isEditorOpen() const override { return editor_hwnd_ != nullptr; }

	void onEditorWindowResized(int width, int height) override {
		if (gui_ && plugin_ && gui_created_ && width > 0 && height > 0 && gui_->can_resize(plugin_)) {
			gui_->set_size(plugin_, (uint32_t)width, (uint32_t)height);
		}
	}

	void onEditorWindowClosed() override {
		closeEditor();
	}

	void onMainThread() override {
		if (callback_requested_.exchange(false, std::memory_order_acq_rel) && plugin_) {
			plugin_->on_main_thread(plugin_);
		}
		if (gui_closed_.exchange(false, std::memory_order_acq_rel) && editor_hwnd_) {
			closeEditor();
		}
	}

private:
	static ClapPluginInstance *self(const clap_host_t *host) {
		return (ClapPluginInstance *)host->host_data;
	}

	static const void *CLAP_ABI hostGetExtension(const clap_host_t *host, const char *id) {
		ClapPluginInstance *s = self(host);
		if (std::strcmp(id, CLAP_EXT_THREAD_CHECK) == 0) {
			return &s->host_thread_check_;
		}
		if (std::strcmp(id, CLAP_EXT_PARAMS) == 0) {
			return &s->host_params_;
		}
		if (std::strcmp(id, CLAP_EXT_GUI) == 0) {
			return &s->host_gui_;
		}
		if (std::strcmp(id, CLAP_EXT_STATE) == 0) {
			return &s->host_state_;
		}
		if (std::strcmp(id, CLAP_EXT_LATENCY) == 0) {
			return &s->host_latency_;
		}
		if (std::strcmp(id, CLAP_EXT_NOTE_PORTS) == 0) {
			return &s->host_note_ports_;
		}
		return nullptr;
	}

	static void CLAP_ABI hostRequestRestart(const clap_host_t *) {}
	static void CLAP_ABI hostRequestProcess(const clap_host_t *) {}
	static void CLAP_ABI hostRequestCallback(const clap_host_t *host) {
		self(host)->callback_requested_.store(true, std::memory_order_release);
	}

	static bool CLAP_ABI hostIsMainThread(const clap_host_t *host) {
		return std::this_thread::get_id() == self(host)->main_thread_id_;
	}
	static bool CLAP_ABI hostIsAudioThread(const clap_host_t *host) {
		return std::this_thread::get_id() == self(host)->audio_thread_id_.load(std::memory_order_relaxed);
	}

	static void CLAP_ABI hostParamsRescan(const clap_host_t *, clap_param_rescan_flags) {}
	static void CLAP_ABI hostParamsClear(const clap_host_t *, clap_id, clap_param_clear_flags) {}
	static void CLAP_ABI hostParamsRequestFlush(const clap_host_t *) {}

	static void CLAP_ABI hostGuiResizeHintsChanged(const clap_host_t *) {}
	static bool CLAP_ABI hostGuiRequestResize(const clap_host_t *host, uint32_t width, uint32_t height) {
		ClapPluginInstance *s = self(host);
		if (!s->editor_hwnd_) {
			return false;
		}
		resizeEditorWindowClient(s->editor_hwnd_, (int)width, (int)height);
		return true;
	}
	static bool CLAP_ABI hostGuiRequestShow(const clap_host_t *host) {
		ClapPluginInstance *s = self(host);
		if (!s->editor_hwnd_) {
			return false;
		}
		ShowWindow((HWND)s->editor_hwnd_, SW_SHOW);
		return true;
	}
	static bool CLAP_ABI hostGuiRequestHide(const clap_host_t *host) {
		ClapPluginInstance *s = self(host);
		if (!s->editor_hwnd_) {
			return false;
		}
		ShowWindow((HWND)s->editor_hwnd_, SW_HIDE);
		return true;
	}
	static void CLAP_ABI hostGuiClosed(const clap_host_t *host, bool) {
		self(host)->gui_closed_.store(true, std::memory_order_release);
	}

	static void CLAP_ABI hostStateMarkDirty(const clap_host_t *) {}
	static void CLAP_ABI hostLatencyChanged(const clap_host_t *) {}
	static uint32_t CLAP_ABI hostNotePortsSupportedDialects(const clap_host_t *) {
		return CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
	}
	static void CLAP_ABI hostNotePortsRescan(const clap_host_t *, uint32_t) {}

	static uint32_t CLAP_ABI inEventsSize(const clap_input_events_t *list) {
		return ((ClapPluginInstance *)list->ctx)->event_count_;
	}
	static const clap_event_header_t *CLAP_ABI inEventsGet(const clap_input_events_t *list, uint32_t index) {
		ClapPluginInstance *s = (ClapPluginInstance *)list->ctx;
		if (index >= s->event_count_) {
			return nullptr;
		}
		return &s->events_[index].header;
	}
	static bool CLAP_ABI outEventsTryPush(const clap_output_events_t *list, const clap_event_header_t *event) {
		ClapPluginInstance *s = (ClapPluginInstance *)list->ctx;
		if (event->space_id == CLAP_CORE_EVENT_SPACE_ID && event->type == CLAP_EVENT_PARAM_VALUE) {
			const auto *ev = (const clap_event_param_value_t *)event;
			for (int i = 0; i < s->param_count_; ++i) {
				if (s->param_infos_[i].id == ev->param_id) {
					s->pending_values_[i].store(ev->value, std::memory_order_relaxed);
					s->pending_dirty_[i].store(false, std::memory_order_relaxed);
					break;
				}
			}
		}
		return true;
	}

	HMODULE module_ = nullptr;
	const clap_plugin_entry_t *entry_ = nullptr;
	const clap_plugin_factory_t *factory_ = nullptr;
	const clap_plugin_t *plugin_ = nullptr;
	bool entry_initialized_ = false;

	clap_host_t host_{};
	clap_host_thread_check_t host_thread_check_{};
	clap_host_params_t host_params_{};
	clap_host_gui_t host_gui_{};
	clap_host_state_t host_state_{};
	clap_host_latency_t host_latency_{};
	clap_host_note_ports_t host_note_ports_{};

	const clap_plugin_params_t *params_ = nullptr;
	const clap_plugin_state_t *state_ = nullptr;
	const clap_plugin_gui_t *gui_ = nullptr;
	const clap_plugin_audio_ports_t *audio_ports_ = nullptr;
	const clap_plugin_note_ports_t *note_ports_ = nullptr;

	std::string name_;
	std::string format_;
	std::string path_;
	std::string uid_;
	bool instrument_ = false;

	bool active_ = false;
	bool processing_ = false;
	bool needs_start_ = false;
	double sample_rate_ = 48000.0;
	uint32_t max_frames_ = 512;
	int64_t steady_time_ = 0;

	int in_port_count_ = 0;
	int out_port_count_ = 0;
	uint32_t in_port_channels_[kClapMaxPorts] = {};
	uint32_t out_port_channels_[kClapMaxPorts] = {};
	clap_audio_buffer_t in_bufs_[kClapMaxPorts] = {};
	clap_audio_buffer_t out_bufs_[kClapMaxPorts] = {};
	float *in_ptrs_[kClapMaxPorts][kClapMaxChannels] = {};
	float *out_ptrs_[kClapMaxPorts][kClapMaxChannels] = {};
	float out_scratch_[2][kClapMaxBlock] = {};
	float dummy_in_[2][kClapMaxBlock] = {};
	float dummy_out_[2][kClapMaxBlock] = {};

	int param_count_ = 0;
	clap_param_info_t param_infos_[kClapMaxParams] = {};
	std::atomic<double> pending_values_[kClapMaxParams];
	std::atomic<bool> pending_dirty_[kClapMaxParams];

	ClapEventStorage events_[kClapMaxEvents] = {};
	uint32_t event_count_ = 0;
	clap_input_events_t in_events_{};
	clap_output_events_t out_events_{};

	clap_event_transport_t transport_{};
	bool transport_valid_ = false;
	std::atomic<bool> bypassed_{ false };

	std::thread::id main_thread_id_{};
	std::atomic<std::thread::id> audio_thread_id_{};
	std::atomic<bool> callback_requested_{ false };

	void *editor_hwnd_ = nullptr;
	bool gui_created_ = false;
	std::atomic<bool> gui_closed_{ false };
};

} // namespace

std::unique_ptr<PluginInstance> createClapPlugin(const std::string &path, const std::string &plugin_id, double sample_rate, int max_block, std::string *error) {
	auto instance = std::make_unique<ClapPluginInstance>();
	if (!instance->initInstance(path, plugin_id, sample_rate, max_block, error)) {
		return nullptr;
	}
	return instance;
}

void scanClapPlugins(std::vector<AvailablePluginEntry> *out, std::atomic<bool> *cancel) {
	if (!out) {
		return;
	}
	std::vector<std::string> dirs;
	auto add_dir = [&dirs](const std::string &d) {
		if (!d.empty() && juce::File(d).isDirectory()) {
			dirs.push_back(d);
		}
	};
	add_dir("C:\\Program Files\\Common Files\\CLAP");
	add_dir("C:\\Program Files (x86)\\Common Files\\CLAP");
	if (const char *local = std::getenv("LOCALAPPDATA")) {
		add_dir(std::string(local) + "\\Programs\\Common\\CLAP");
	}
	if (const char *clap_path = std::getenv("CLAP_PATH")) {
		juce::StringArray parts;
		parts.addTokens(clap_path, ";", "");
		for (const auto &p : parts) {
			add_dir(p.toStdString());
		}
	}

	for (const std::string &dir : dirs) {
		juce::Array<juce::File> files;
		juce::File(dir).findChildFiles(files, juce::File::findFiles, true, "*.clap");
		for (const juce::File &file : files) {
			if (cancel && cancel->load()) {
				return;
			}
			const juce::String full = file.getFullPathName();
			HMODULE module = LoadLibraryW(full.toWideCharPointer());
			if (!module) {
				continue;
			}
			const clap_plugin_entry_t *entry = (const clap_plugin_entry_t *)GetProcAddress(module, "clap_entry");
			if (entry && clap_version_is_compatible(entry->clap_version) && entry->init(full.toRawUTF8())) {
				const clap_plugin_factory_t *factory = (const clap_plugin_factory_t *)entry->get_factory(CLAP_PLUGIN_FACTORY_ID);
				if (factory) {
					const uint32_t count = factory->get_plugin_count(factory);
					for (uint32_t i = 0; i < count; ++i) {
						const clap_plugin_descriptor_t *d = factory->get_plugin_descriptor(factory, i);
						if (!d || !d->id || !d->name) {
							continue;
						}
						AvailablePluginEntry e;
						e.name = d->name;
						e.vendor = d->vendor ? d->vendor : "";
						e.format = "CLAP";
						e.path = full.toStdString();
						e.uid = d->id;
						bool inst = false;
						if (d->features) {
							for (const char *const *f = d->features; *f; ++f) {
								if (std::strcmp(*f, CLAP_PLUGIN_FEATURE_INSTRUMENT) == 0 ||
										std::strcmp(*f, CLAP_PLUGIN_FEATURE_SYNTHESIZER) == 0 ||
										std::strcmp(*f, CLAP_PLUGIN_FEATURE_SAMPLER) == 0 ||
										std::strcmp(*f, CLAP_PLUGIN_FEATURE_DRUM) == 0 ||
										std::strcmp(*f, CLAP_PLUGIN_FEATURE_DRUM_MACHINE) == 0) {
									inst = true;
								}
							}
						}
						e.is_instrument = inst;
						out->push_back(std::move(e));
					}
				}
				entry->deinit();
			}
			FreeLibrary(module);
		}
	}
}

} // namespace stage
