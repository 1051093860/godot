#include "stage_canvas.h"

#include "core/input/input_event.h"
#include "scene/resources/font.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {

const Color kBg(0.055f, 0.063f, 0.086f);
const Color kPanel(0.078f, 0.091f, 0.122f);
const Color kPanelBorder(0.133f, 0.157f, 0.2f);
const Color kGrid(0.13f, 0.155f, 0.2f);
const Color kGridBar(0.24f, 0.29f, 0.38f);
const Color kText(0.9f, 0.92f, 0.95f);
const Color kDim(0.52f, 0.57f, 0.65f);
const Color kAccent(0.16f, 0.78f, 0.67f);
const Color kPlaying(0.24f, 0.86f, 0.59f);
const Color kPaused(0.95f, 0.72f, 0.29f);
const Color kPlayhead(1.0f, 0.36f, 0.45f);
const Color kDark(0.05f, 0.06f, 0.08f);
const Color kTimelineBg(0.043f, 0.051f, 0.071f);

constexpr float kHeaderHeight = 96.0f;
constexpr float kFooterHeight = 86.0f;
constexpr int kBeatsPerBar = 4;
constexpr int kBarsPerPage = 4;
constexpr int kBeatsPerPage = kBeatsPerBar * kBarsPerPage;

} // namespace

// Default constructor is required by ClassDB::register_class.
StageCanvas::StageCanvas() :
		engine(nullptr) {
	set_process(true);
	set_focus_mode(FOCUS_ALL);
	set_mouse_filter(MOUSE_FILTER_STOP);
}

StageCanvas::StageCanvas(stage::Engine *p_engine) :
		engine(p_engine) {
	set_process(true);
	set_focus_mode(FOCUS_ALL);
	set_mouse_filter(MOUSE_FILTER_STOP);
}

String StageCanvas::_format_time(double p_seconds, int p_decimals) {
	const double seconds = std::max(0.0, p_seconds);
	const int minutes = (int)(seconds / 60.0);
	const double rest = seconds - minutes * 60.0;
	char buf[64];
	if (p_decimals <= 0) {
		std::snprintf(buf, sizeof(buf), "%02d:%04.0f", minutes, rest);
	} else {
		std::snprintf(buf, sizeof(buf), "%02d:%04.1f", minutes, rest);
	}
	return String::utf8(buf);
}

String StageCanvas::_format_number(double p_value, int p_decimals) {
	char buf[64];
	std::snprintf(buf, sizeof(buf), "%.*f", p_decimals, p_value);
	return String::utf8(buf);
}

String StageCanvas::_clip_text(const Ref<Font> &p_font, const String &p_text, int p_font_size, float p_max_width) {
	if (p_font.is_null() || p_max_width <= 0.0f) {
		return String();
	}
	if (p_font->get_string_size(p_text, HORIZONTAL_ALIGNMENT_LEFT, -1, p_font_size).x <= p_max_width) {
		return p_text;
	}
	String out = p_text;
	while (out.length() > 0) {
		String candidate = out + "...";
		if (p_font->get_string_size(candidate, HORIZONTAL_ALIGNMENT_LEFT, -1, p_font_size).x <= p_max_width) {
			return candidate;
		}
		out = out.substr(0, out.length() - 1);
	}
	return String("...");
}

void StageCanvas::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_READY: {
			set_process(true);
			set_focus_mode(FOCUS_ALL);
			grab_focus();
		} break;

		case NOTIFICATION_PROCESS: {
			if (engine) {
				telemetry = engine->telemetry();
			}
			queue_redraw();
		} break;

		case NOTIFICATION_RESIZED: {
			queue_redraw();
		} break;

		case NOTIFICATION_DRAW: {
			_draw_ui();
		} break;

		default:
			break;
	}
}

void StageCanvas::gui_input(const Ref<InputEvent> &p_event) {
	if (!engine) {
		return;
	}
	Ref<InputEventKey> key = p_event;
	if (key.is_null() || !key->is_pressed()) {
		return;
	}

	const bool echo = key->is_echo();
	const double beats = engine->telemetry().transport_beats;
	const int bar_index = (int)std::floor(beats / (double)kBeatsPerBar);

	switch (key->get_keycode()) {
		case Key::SPACE: {
			if (!echo) {
				engine->toggle_play();
			}
			accept_event();
		} break;

		case Key::R: {
			if (!echo) {
				engine->locate_beats(0.0);
			}
			accept_event();
		} break;

		case Key::M: {
			if (!echo) {
				engine->set_metronome(!engine->telemetry().metronome);
			}
			accept_event();
		} break;

		case Key::UP: {
			engine->set_tempo(engine->telemetry().tempo_bpm + 1.0);
			accept_event();
		} break;

		case Key::DOWN: {
			engine->set_tempo(engine->telemetry().tempo_bpm - 1.0);
			accept_event();
		} break;

		case Key::LEFT: {
			const int target_bar = std::max(0, bar_index - 1);
			engine->locate_beats((double)target_bar * kBeatsPerBar);
			accept_event();
		} break;

		case Key::RIGHT: {
			engine->locate_beats((double)(bar_index + 1) * kBeatsPerBar);
			accept_event();
		} break;

		default:
			break;
	}
}

void StageCanvas::_draw_ui() {
	const Size2 size = get_size();
	if (size.x <= 1.0f || size.y <= 1.0f) {
		return;
	}

	draw_rect(Rect2(Vector2(), size), kBg);

	Ref<Font> font = get_theme_default_font();
	if (font.is_null()) {
		return;
	}

	_draw_header(font);
	_draw_timeline(font);
	_draw_footer(font);
}

void StageCanvas::_draw_header(const Ref<Font> &p_font) {
	const float w = get_size().x;

	draw_rect(Rect2(0.0f, 0.0f, w, kHeaderHeight), kPanel);
	draw_line(Vector2(0.0f, kHeaderHeight), Vector2(w, kHeaderHeight), kPanelBorder, 1.0f);

	// Brand.
	draw_string(p_font, Vector2(28.0f, 46.0f), "STAGE", HORIZONTAL_ALIGNMENT_LEFT, -1, 28, kText);
	draw_string(p_font, Vector2(28.0f, 68.0f), "M0  |  audio engine bring-up", HORIZONTAL_ALIGNMENT_LEFT, -1, 12, kDim);

	// Transport state badge.
	const bool playing = telemetry.playing;
	const Color badge_color = playing ? kPlaying : kPaused;
	const Rect2 badge_rect(200.0f, 33.0f, 96.0f, 30.0f);
	draw_rect(badge_rect, badge_color);
	draw_string(p_font, Vector2(badge_rect.position.x, badge_rect.position.y + 20.0f), playing ? "PLAYING" : "PAUSED", HORIZONTAL_ALIGNMENT_CENTER, badge_rect.size.x, 13, kDark);

	// Tempo.
	draw_string(p_font, Vector2(330.0f, 34.0f), "TEMPO", HORIZONTAL_ALIGNMENT_LEFT, -1, 11, kDim);
	const String bpm_text = _format_number(telemetry.tempo_bpm, 1);
	draw_string(p_font, Vector2(330.0f, 66.0f), bpm_text, HORIZONTAL_ALIGNMENT_LEFT, -1, 28, kText);
	const float bpm_width = p_font->get_string_size(bpm_text, HORIZONTAL_ALIGNMENT_LEFT, -1, 28).x;
	draw_string(p_font, Vector2(330.0f + bpm_width + 8.0f, 66.0f), "BPM", HORIZONTAL_ALIGNMENT_LEFT, -1, 12, kDim);

	// Musical position. The tiny epsilon absorbs sample rounding from locate_beats()
	// so landing exactly on a bar line reads as the next bar's beat 1.
	const double beats = std::max(0.0, telemetry.transport_beats) + 1e-6;
	int total_beats = (int)std::floor(beats);
	const int beat_in_bar = total_beats % kBeatsPerBar + 1;
	const int bar = total_beats / kBeatsPerBar + 1;
	draw_string(p_font, Vector2(530.0f, 34.0f), "POSITION", HORIZONTAL_ALIGNMENT_LEFT, -1, 11, kDim);
	char pos_buf[64];
	std::snprintf(pos_buf, sizeof(pos_buf), "BAR %03d  |  BEAT %d / 4", bar, beat_in_bar);
	draw_string(p_font, Vector2(530.0f, 64.0f), String::utf8(pos_buf), HORIZONTAL_ALIGNMENT_LEFT, -1, 18, kText);

	// Elapsed time.
	draw_string(p_font, Vector2(780.0f, 34.0f), "TIME", HORIZONTAL_ALIGNMENT_LEFT, -1, 11, kDim);
	draw_string(p_font, Vector2(780.0f, 64.0f), _format_time(telemetry.transport_seconds), HORIZONTAL_ALIGNMENT_LEFT, -1, 18, kText);

	// Metronome status, right aligned.
	const float metro_x = std::max(910.0f, w - 200.0f);
	draw_string(p_font, Vector2(metro_x, 34.0f), "METRONOME", HORIZONTAL_ALIGNMENT_LEFT, -1, 11, kDim);
	draw_string(p_font, Vector2(metro_x, 64.0f), telemetry.metronome ? "ON" : "OFF", HORIZONTAL_ALIGNMENT_LEFT, -1, 18, telemetry.metronome ? kAccent : kDim);
}

void StageCanvas::_draw_timeline(const Ref<Font> &p_font) {
	const float w = get_size().x;
	const float h = get_size().y;

	const Rect2 area(28.0f, kHeaderHeight + 22.0f, w - 56.0f, std::max(120.0f, h - kHeaderHeight - kFooterHeight - 44.0f));
	if (area.size.x <= 16.0f) {
		return;
	}

	draw_rect(area, kTimelineBg);
	draw_rect(area, kPanelBorder, false, 1.0f);

	const double beats = std::max(0.0, telemetry.transport_beats) + 1e-6;
	const int page = (int)std::floor(beats / (double)kBeatsPerPage);
	const int first_beat = page * kBeatsPerPage;
	const float px_per_beat = area.size.x / (float)kBeatsPerPage;
	const float beat_top = area.position.y;

	// Alternating bar backgrounds.
	for (int b = 0; b < kBeatsPerPage; b += kBeatsPerBar) {
		const int bar_abs = (first_beat + b) / kBeatsPerBar;
		if (bar_abs % 2 == 0) {
			draw_rect(Rect2(area.position.x + b * px_per_beat, area.position.y, px_per_beat * kBeatsPerBar, area.size.y), Color(1.0f, 1.0f, 1.0f, 0.018f));
		}
	}

	// Grid lines and ruler numbers.
	for (int b = 0; b <= kBeatsPerPage; ++b) {
		const float x = area.position.x + (float)b * px_per_beat;
		const bool is_bar = (b % kBeatsPerBar) == 0;
		draw_line(Vector2(x, beat_top + (is_bar ? 0.0f : 28.0f)), Vector2(x, area.position.y + area.size.y), is_bar ? kGridBar : kGrid, is_bar ? 2.0f : 1.0f);
		if (b < kBeatsPerPage) {
			if (is_bar) {
				char bar_buf[32];
				std::snprintf(bar_buf, sizeof(bar_buf), "Bar %d", (first_beat + b) / kBeatsPerBar + 1);
				draw_string(p_font, Vector2(x + 10.0f, beat_top + 20.0f), String::utf8(bar_buf), HORIZONTAL_ALIGNMENT_LEFT, -1, 12, kDim);
			} else {
				char beat_buf[8];
				std::snprintf(beat_buf, sizeof(beat_buf), "%d", (b % kBeatsPerBar) + 1);
				draw_string(p_font, Vector2(x + 8.0f, beat_top + 20.0f), String::utf8(beat_buf), HORIZONTAL_ALIGNMENT_LEFT, -1, 11, kGridBar);
			}
		}
	}

	// Page label, bottom right inside the timeline (kept clear of the ruler numbers).
	char page_buf[48];
	std::snprintf(page_buf, sizeof(page_buf), "BARS %d - %d", first_beat / kBeatsPerBar + 1, first_beat / kBeatsPerBar + kBarsPerPage);
	draw_string(p_font, Vector2(area.position.x, area.position.y + area.size.y - 12.0f), String::utf8(page_buf), HORIZONTAL_ALIGNMENT_RIGHT, area.size.x - 12.0f, 12, kDim);

	// Playhead.
	const float local_beat = (float)(beats - (double)first_beat);
	const float head_x = area.position.x + std::clamp(local_beat, 0.0f, (float)kBeatsPerPage) * px_per_beat;
	draw_rect(Rect2(area.position.x, area.position.y, head_x - area.position.x, area.size.y), Color(kPlayhead.r, kPlayhead.g, kPlayhead.b, 0.055f));
	draw_line(Vector2(head_x, area.position.y), Vector2(head_x, area.position.y + area.size.y), kPlayhead, 2.0f, true);
	draw_circle(Vector2(head_x, area.position.y + 6.0f), 4.5f, kPlayhead);
}

void StageCanvas::_draw_footer(const Ref<Font> &p_font) {
	const float w = get_size().x;
	const float h = get_size().y;
	const float y0 = h - kFooterHeight;

	draw_rect(Rect2(0.0f, y0, w, kFooterHeight), kPanel);
	draw_line(Vector2(0.0f, y0), Vector2(w, y0), kPanelBorder, 1.0f);

	const bool live = telemetry.audio_active;
	const Color dot_color = live ? kPlaying : kPaused;

	// Status dot with a soft halo.
	draw_circle(Vector2(40.0f, y0 + 30.0f), 9.0f, Color(dot_color.r, dot_color.g, dot_color.b, 0.18f));
	draw_circle(Vector2(40.0f, y0 + 30.0f), 5.0f, dot_color);

	char line1[320];
	char line2[320];
	if (live) {
		std::snprintf(line1, sizeof(line1), "%s  |  %s  |  %.0f Hz  |  %d frames  |  %d ch",
				telemetry.driver_name, telemetry.device_name, telemetry.sample_rate, telemetry.buffer_frames, telemetry.output_channels);
		std::snprintf(line2, sizeof(line2), "CPU %.1f%%  |  xruns %d  |  callbacks %lld", telemetry.cpu_load * 100.0, telemetry.xruns, (long long)telemetry.callbacks);
	} else {
		std::snprintf(line1, sizeof(line1), "SILENT FALLBACK CLOCK  |  no audio device (transport still runs)");
		if (telemetry.last_error[0] != '\0') {
			std::snprintf(line2, sizeof(line2), "device error: %s", telemetry.last_error);
		} else {
			std::snprintf(line2, sizeof(line2), "callbacks %lld", (long long)telemetry.callbacks);
		}
	}

	const String hints = "SPACE play/pause   |   R restart   |   Left/Right seek 1 bar   |   Up/Down tempo   |   M metronome";
	const float hints_width = p_font->get_string_size(hints, HORIZONTAL_ALIGNMENT_LEFT, -1, 12).x;
	const float left_max = std::max(120.0f, w - 80.0f - hints_width - 24.0f);

	const String text1 = _clip_text(p_font, String::utf8(line1), 14, left_max);
	const String text2 = _clip_text(p_font, String::utf8(line2), 12, left_max);

	draw_string(p_font, Vector2(62.0f, y0 + 35.0f), text1, HORIZONTAL_ALIGNMENT_LEFT, -1, 14, kText);
	draw_string(p_font, Vector2(62.0f, y0 + 59.0f), text2, HORIZONTAL_ALIGNMENT_LEFT, -1, 12, live ? kDim : kPaused);

	if (w >= 1150.0f) {
		draw_string(p_font, Vector2(w - 28.0f - hints_width, y0 + 59.0f), hints, HORIZONTAL_ALIGNMENT_LEFT, -1, 12, kDim);
	}
}
