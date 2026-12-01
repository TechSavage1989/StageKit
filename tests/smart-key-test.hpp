// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "../src/key/smart-key-math.hpp"

#include <obs-module.h>
#include <graphics/vec4.h>
#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QImage>
#include <QPainter>
#include <QStringList>
#include <QThread>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <utility>
#include <vector>

namespace smart_key_test {

namespace math = stagekit::smart_key;
inline constexpr uint32_t kWidth = 160, kHeight = 96;
inline constexpr uint32_t kGreen = 0xff1fcc1au, kBlue = 0xffe6391au, kMagenta = 0xffcc1accu;

using Frame = std::vector<uint8_t>;

inline math::Rgb rgb(uint32_t color)
{
	return {float(color & 255u) / 255.0f, float((color >> 8) & 255u) / 255.0f,
		float((color >> 16) & 255u) / 255.0f};
}

inline uint8_t byte(float value)
{
	return uint8_t(std::lround(math::saturate(value) * 255.0f));
}

// Fictional raw camera input. The screen's exposure varies while its chroma
// stays fixed. The centre contains gray, skin-colored and spilled-gray patches,
// a soft photographic edge, and existing source alpha that keying must retain.
// An unevenly lit screen for Even out uneven lighting: its hue drifts from a
// yellow green on the left to a teal green on the right. The key colour is the
// middle's, and the two sides are well outside the default similarity of it.
inline constexpr math::Rgb kUnevenLeft{0.55f, 0.80f, 0.05f}, kUnevenRight{0.02f, 0.72f, 0.55f};
inline constexpr uint32_t kUnevenMiddle = 0xff4dc249u; // (0.285, 0.76, 0.30)

// A dark, backlit subject on a violet screen, as from a phone camera: the
// subject's brightness-normalized hue is close to the screen's, so only its
// darkness tells it apart. It has a soft 6 px edge (hair), a 2x2 speck of grey
// on the screen and a 2x2 hole of screen colour inside the subject.
inline constexpr uint32_t kViolet = 0xfa4d5cu | 0xff000000u; // (0.36, 0.30, 0.98)
inline constexpr math::Rgb kDarkSubject{0.03f, 0.02f, 0.10f};

inline Frame dark_picture()
{
	Frame pixels(size_t(kWidth) * kHeight * 4);
	const auto key = rgb(kViolet);
	for (uint32_t y = 0; y < kHeight; ++y) {
		for (uint32_t x = 0; x < kWidth; ++x) {
			const float exposure = 0.85f + 0.15f * float(y) / float(kHeight - 1);
			math::Rgb value{key.r * exposure, key.g * exposure, key.b * exposure};
			const float distance = std::min({float(x) - 50.0f, 110.0f - float(x), float(y) - 20.0f});
			const float cover = math::saturate(distance / 6.0f);
			value = {value.r * (1.0f - cover) + kDarkSubject.r * cover,
				 value.g * (1.0f - cover) + kDarkSubject.g * cover,
				 value.b * (1.0f - cover) + kDarkSubject.b * cover};
			if (x >= 14 && x < 16 && y >= 60 && y < 62)
				value = {0.5f, 0.5f, 0.5f};
			if (x >= 80 && x < 82 && y >= 60 && y < 62)
				value = {key.r * exposure, key.g * exposure, key.b * exposure};
			const size_t at = (size_t(y) * kWidth + x) * 4;
			pixels[at] = byte(value.r);
			pixels[at + 1] = byte(value.g);
			pixels[at + 2] = byte(value.b);
			pixels[at + 3] = 255;
		}
	}
	return pixels;
}

// No screen at all: an olive painted wall lit unevenly, clutter at both sides,
// a dark chair and a subject with a face, dark hair and a black shirt (the
// reported room, made generic). Its colour is a weak key.
inline constexpr math::Rgb kRoomFace{0.55f, 0.41f, 0.32f};

inline math::Rgb room_pixel(uint32_t x, uint32_t y)
{
	const float u = (float(x) + 0.5f) / float(kWidth), v = (float(y) + 0.5f) / float(kHeight);
	const float du = u - 0.45f, dv = v - 0.05f;
	const float lit = 0.40f + 0.75f * std::exp(-(du * du * 6.0f + dv * dv * 4.0f));
	math::Rgb value{0.36f * lit, 0.33f * lit, 0.15f * lit};
	if (u < 0.16f && v > 0.40f)
		value = ((x / 3 + y / 2) % 3 == 0) ? math::Rgb{0.80f, 0.78f, 0.72f} : math::Rgb{0.25f, 0.20f, 0.16f};
	if (u > 0.86f && v > 0.50f)
		value = ((x / 2 + y / 3) % 2 == 0) ? math::Rgb{0.45f, 0.06f, 0.08f} : math::Rgb{0.10f, 0.08f, 0.07f};
	if (u > 0.40f && u < 0.70f && v > 0.30f)
		value = {0.06f, 0.06f, 0.07f};
	const float fu = (u - 0.52f) / 0.10f, fv = (v - 0.42f) / 0.20f;
	if (fu * fu + fv * fv < 1.0f)
		value = kRoomFace;
	else if (fu * fu + (fv + 0.35f) * (fv + 0.35f) < 1.35f && v < 0.42f)
		value = {0.12f, 0.08f, 0.06f};
	if (v > 0.66f && u > 0.33f && u < 0.75f)
		value = {0.07f, 0.07f, 0.06f};
	return value;
}

inline Frame room_picture()
{
	Frame pixels(size_t(kWidth) * kHeight * 4);
	for (uint32_t y = 0; y < kHeight; ++y)
		for (uint32_t x = 0; x < kWidth; ++x) {
			const math::Rgb value = room_pixel(x, y);
			const size_t at = (size_t(y) * kWidth + x) * 4;
			pixels[at] = byte(value.r);
			pixels[at + 1] = byte(value.g);
			pixels[at + 2] = byte(value.b);
			pixels[at + 3] = 255;
		}
	return pixels;
}

inline Frame picture(uint32_t color, bool solid = false, bool uneven = false, bool dark = false, bool room = false)
{
	if (room)
		return room_picture();
	if (dark)
		return dark_picture();
	Frame pixels(size_t(kWidth) * kHeight * 4);
	const auto key = rgb(color);
	for (uint32_t y = 0; y < kHeight; ++y) {
		for (uint32_t x = 0; x < kWidth; ++x) {
			const float exposure = 0.65f + 0.35f * float(y) / float(kHeight - 1);
			math::Rgb value{key.r * exposure, key.g * exposure, key.b * exposure};
			if (uneven) {
				const float t = float(x) / float(kWidth - 1);
				const float lit = 0.85f + 0.15f * float(y) / float(kHeight - 1);
				value = {(kUnevenLeft.r + (kUnevenRight.r - kUnevenLeft.r) * t) * lit,
					 (kUnevenLeft.g + (kUnevenRight.g - kUnevenLeft.g) * t) * lit,
					 (kUnevenLeft.b + (kUnevenRight.b - kUnevenLeft.b) * t) * lit};
			}
			float alpha = 1.0f;
			if (solid) {
				value = key;
			} else {
				const float distance = std::min(
					{float(x) - 31.5f, 127.5f - float(x), float(y) - 17.5f, 81.5f - float(y)});
				const float cover = math::saturate(distance / 8.0f);
				value = {value.r * (1.0f - cover) + 0.46f * cover,
					 value.g * (1.0f - cover) + 0.46f * cover,
					 value.b * (1.0f - cover) + 0.46f * cover};
				if (x >= 52 && x < 68 && y >= 32 && y < 46)
					value = {0.65f, 0.43f, 0.32f};
				if (x >= 94 && x < 113 && y >= 51 && y < 69)
					value = {0.345f + 0.25f * key.r, 0.345f + 0.25f * key.g,
						 0.345f + 0.25f * key.b};
				if (x >= 72 && x < 81 && y >= 42 && y < 54)
					alpha = 0.5f;
				if (x >= 84 && x < 90 && y >= 42 && y < 54)
					alpha = 0.0f;
			}
			const size_t at = (size_t(y) * kWidth + x) * 4;
			pixels[at] = byte(value.r);
			pixels[at + 1] = byte(value.g);
			pixels[at + 2] = byte(value.b);
			pixels[at + 3] = byte(alpha);
		}
	}
	return pixels;
}

struct Picture {
	std::atomic<uint32_t> color{kGreen};
	bool solid = false, uneven = false, dark = false, room = false;
	gs_texture_t *texture = nullptr;
	uint32_t drawn_color = 0;
};

inline void register_picture()
{
	static bool registered = false;
	if (std::exchange(registered, true))
		return;
	obs_source_info info{};
	info.id = "stagekit_test_smart_key_picture";
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW | OBS_SOURCE_SRGB;
	info.get_name = [](void *) {
		return "Smart Key synthetic camera";
	};
	info.create = [](obs_data_t *settings, obs_source_t *source) -> void * {
		auto *state = new Picture;
		state->color = uint32_t(obs_data_get_int(settings, "screen_color"));
		state->solid = obs_data_get_bool(settings, "solid");
		state->uneven = obs_data_get_bool(settings, "uneven");
		state->dark = obs_data_get_bool(settings, "dark");
		state->room = obs_data_get_bool(settings, "room");
		// A direct fixture control allows two distinct input draws in one
		// video frame without waiting for OBS's deferred settings update.
		proc_handler_add(
			obs_source_get_proc_handler(source), "void smart_key_fixture_color(in int color)",
			[](void *data, calldata_t *call) {
				static_cast<Picture *>(data)->color = uint32_t(calldata_int(call, "color"));
			},
			state);
		return state;
	};
	info.destroy = [](void *data) {
		auto *state = static_cast<Picture *>(data);
		obs_enter_graphics();
		gs_texture_destroy(state->texture);
		obs_leave_graphics();
		delete state;
	};
	info.get_width = [](void *) -> uint32_t {
		return kWidth;
	};
	info.get_height = [](void *) -> uint32_t {
		return kHeight;
	};
	info.video_render = [](void *data, gs_effect_t *) {
		auto *state = static_cast<Picture *>(data);
		const uint32_t color = state->color.load();
		if (!state->texture || state->drawn_color != color) {
			const Frame pixels = picture(color, state->solid, state->uneven, state->dark, state->room);
			const uint8_t *planes[] = {pixels.data()};
			gs_texture_destroy(state->texture);
			state->texture = gs_texture_create(kWidth, kHeight, GS_RGBA, 1, planes, 0);
			state->drawn_color = color;
		}
		if (!state->texture)
			return;
		auto *effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
		auto *image = gs_effect_get_param_by_name(effect, "image");
		const bool linear = gs_get_linear_srgb(), previous = gs_framebuffer_srgb_enabled();
		gs_enable_framebuffer_srgb(linear);
		if (linear)
			gs_effect_set_texture_srgb(image, state->texture);
		else
			gs_effect_set_texture(image, state->texture);
		while (gs_effect_loop(effect, "Draw"))
			gs_draw_sprite(state->texture, 0, kWidth, kHeight);
		gs_enable_framebuffer_srgb(previous);
	};
	obs_register_source(&info);
}

// A photograph for Key by: Person (tests/data/person.ppm, 256 x 256), drawn
// stretched to the fixture's size; the filter's 256 x 256 copy of it is then
// the photograph's own shape again.
struct Photo {
	QImage image;
	gs_texture_t *texture = nullptr;
};

inline QString test_data(const char *name)
{
#ifdef STAGEKIT_SOURCE_DIR
	return QString::fromUtf8(STAGEKIT_SOURCE_DIR) + "/tests/data/" + name;
#else
	return QString::fromUtf8(name);
#endif
}

inline void register_photo()
{
	static bool registered = false;
	if (std::exchange(registered, true))
		return;
	obs_source_info info{};
	info.id = "stagekit_test_smart_key_photo";
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW | OBS_SOURCE_SRGB;
	info.get_name = [](void *) {
		return "Smart Key photograph";
	};
	info.create = [](obs_data_t *, obs_source_t *) -> void * {
		auto *state = new Photo;
		state->image = QImage(test_data("person.ppm")).convertToFormat(QImage::Format_RGBA8888);
		return state;
	};
	info.destroy = [](void *data) {
		auto *state = static_cast<Photo *>(data);
		obs_enter_graphics();
		gs_texture_destroy(state->texture);
		obs_leave_graphics();
		delete state;
	};
	info.get_width = [](void *) -> uint32_t {
		return kWidth;
	};
	info.get_height = [](void *) -> uint32_t {
		return kHeight;
	};
	info.video_render = [](void *data, gs_effect_t *) {
		auto *state = static_cast<Photo *>(data);
		if (state->image.isNull())
			return;
		if (!state->texture) {
			const uint8_t *planes[] = {state->image.constBits()};
			state->texture = gs_texture_create(uint32_t(state->image.width()),
							   uint32_t(state->image.height()), GS_RGBA, 1, planes, 0);
		}
		if (!state->texture)
			return;
		auto *effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
		auto *image = gs_effect_get_param_by_name(effect, "image");
		const bool linear = gs_get_linear_srgb(), previous = gs_framebuffer_srgb_enabled();
		gs_enable_framebuffer_srgb(linear);
		if (linear)
			gs_effect_set_texture_srgb(image, state->texture);
		else
			gs_effect_set_texture(image, state->texture);
		while (gs_effect_loop(effect, "Draw"))
			gs_draw_sprite(state->texture, 0, kWidth, kHeight);
		gs_enable_framebuffer_srgb(previous);
	};
	obs_register_source(&info);
}

inline void graphics(std::function<void()> operation)
{
	obs_queue_task(
		OBS_TASK_GRAPHICS,
		[](void *data) {
			obs_enter_graphics();
			(*static_cast<const std::function<void()> *>(data))();
			obs_leave_graphics();
		},
		&operation, true);
}

// Test readbacks may block: they verify pixels, not render performance. The
// production auto sampler is independently checked through its progress probe.
inline Frame draw(obs_source_t *source, bool wide = false)
{
	Frame pixels(size_t(kWidth) * kHeight * 4);
	auto *output = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
	auto *linear = wide ? gs_texrender_create(GS_RGBA16F, GS_ZS_NONE) : nullptr;
	auto *stage = gs_stagesurface_create(kWidth, kHeight, GS_RGBA);
	if (!output || !stage || (wide && !linear)) {
		gs_stagesurface_destroy(stage);
		gs_texrender_destroy(linear);
		gs_texrender_destroy(output);
		return {};
	}
	const bool previous_linear = gs_set_linear_srgb(wide);
	const bool previous_srgb = gs_framebuffer_srgb_enabled();
	auto *target = wide ? linear : output;
	const bool begun = wide ? gs_texrender_begin_with_color_space(target, kWidth, kHeight, GS_CS_SRGB_16F)
				: gs_texrender_begin(target, kWidth, kHeight);
	if (begun) {
		vec4 clear;
		vec4_zero(&clear);
		gs_clear(GS_CLEAR_COLOR, &clear, 0.0f, 0);
		gs_ortho(0.0f, float(kWidth), 0.0f, float(kHeight), -100.0f, 100.0f);
		gs_blend_state_push();
		gs_blend_function(GS_BLEND_ONE, GS_BLEND_ZERO);
		gs_enable_framebuffer_srgb(false);
		obs_source_video_render(source);
		gs_blend_state_pop();
		gs_texrender_end(target);
	}
	bool converted = !wide;
	if (wide && begun && gs_texrender_begin(output, kWidth, kHeight)) {
		gs_ortho(0.0f, float(kWidth), 0.0f, float(kHeight), -100.0f, 100.0f);
		gs_blend_state_push();
		gs_blend_function(GS_BLEND_ONE, GS_BLEND_ZERO);
		gs_enable_framebuffer_srgb(true);
		auto *effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
		auto *texture = gs_texrender_get_texture(linear);
		gs_effect_set_texture(gs_effect_get_param_by_name(effect, "image"), texture);
		while (gs_effect_loop(effect, "Draw"))
			gs_draw_sprite(texture, 0, kWidth, kHeight);
		gs_blend_state_pop();
		gs_texrender_end(output);
		converted = true;
	}
	gs_enable_framebuffer_srgb(previous_srgb);
	gs_set_linear_srgb(previous_linear);
	bool read = false;
	if (begun && converted) {
		gs_stage_texture(stage, gs_texrender_get_texture(output));
		uint8_t *data = nullptr;
		uint32_t stride = 0;
		if (gs_stagesurface_map(stage, &data, &stride)) {
			for (uint32_t y = 0; y < kHeight; ++y)
				memcpy(pixels.data() + size_t(y) * kWidth * 4, data + size_t(y) * stride,
				       size_t(kWidth) * 4);
			gs_stagesurface_unmap(stage);
			read = true;
		}
	}
	gs_stagesurface_destroy(stage);
	gs_texrender_destroy(linear);
	gs_texrender_destroy(output);
	return read ? pixels : Frame{};
}

inline Frame capture(obs_source_t *source, bool wide = false)
{
	Frame frame;
	graphics([&] { frame = draw(source, wide); });
	return frame;
}

struct Probe {
	bool available = false, ready = false, detected = false;
	double confidence = 0.0;
	uint32_t key_color = 0;
	long long issued = 0, completed = 0, pending = 0, skipped = 0, rejected = 0, plates = 0;
	bool tuned = false;
	double similarity = 0.0, luma_tolerance = 0.0, luma_softness = 0.0;
	long long status = -1, tune_status = -1;
};

inline Probe probe(obs_source_t *filter)
{
	Probe result;
	graphics([&] {
		calldata_t call{};
		result.available = proc_handler_call(obs_source_get_proc_handler(filter), "smart_key_probe", &call);
		result.ready = calldata_bool(&call, "ready");
		result.detected = calldata_bool(&call, "detected");
		result.confidence = calldata_float(&call, "confidence");
		result.key_color = uint32_t(calldata_int(&call, "key_color"));
		result.issued = calldata_int(&call, "issued");
		result.completed = calldata_int(&call, "completed");
		result.pending = calldata_int(&call, "pending");
		result.skipped = calldata_int(&call, "skipped");
		result.rejected = calldata_int(&call, "rejected");
		result.plates = calldata_int(&call, "plates");
		result.tuned = calldata_bool(&call, "tuned");
		result.similarity = calldata_float(&call, "similarity");
		result.luma_tolerance = calldata_float(&call, "luma_tolerance");
		result.luma_softness = calldata_float(&call, "luma_softness");
		result.status = calldata_int(&call, "status");
		result.tune_status = calldata_int(&call, "tune_status");
		calldata_free(&call);
	});
	return result;
}

inline void settle()
{
	QElapsedTimer timer;
	timer.start();
	uint64_t frame = obs_get_video_frame_time();
	int frames = 0;
	while (frames < 4 && timer.elapsed() < 1600) {
		QCoreApplication::processEvents();
		QThread::msleep(12);
		const uint64_t next = obs_get_video_frame_time();
		if (next != frame) {
			frame = next;
			++frames;
		}
	}
}

inline void configure(obs_source_t *filter, const std::function<void(obs_data_t *)> &change)
{
	obs_data_t *settings = obs_source_get_settings(filter);
	change(settings);
	obs_source_update(filter, settings);
	obs_data_release(settings);
	settle();
}

inline std::array<int, 4> pixel(const Frame &frame, uint32_t x, uint32_t y)
{
	const size_t at = (size_t(y) * kWidth + x) * 4;
	if (at + 3 >= frame.size())
		return {};
	return {frame[at], frame[at + 1], frame[at + 2], frame[at + 3]};
}

inline double alpha_sum(const Frame &frame)
{
	double total = 0.0;
	for (size_t i = 3; i < frame.size(); i += 4)
		total += double(frame[i]) / 255.0;
	return total;
}

inline bool same_alpha(const Frame &a, const Frame &b, int tolerance = 1)
{
	if (a.empty() || a.size() != b.size())
		return false;
	for (size_t i = 3; i < a.size(); i += 4)
		if (std::abs(int(a[i]) - int(b[i])) > tolerance)
			return false;
	return true;
}

inline bool close_rgb(std::array<int, 4> actual, math::Rgb expected, int tolerance = 3)
{
	return std::abs(actual[0] - int(byte(expected.r))) <= tolerance &&
	       std::abs(actual[1] - int(byte(expected.g))) <= tolerance &&
	       std::abs(actual[2] - int(byte(expected.b))) <= tolerance;
}

inline void expect(QStringList &issues, bool passed, const char *label)
{
	printf("%s Smart Key: %s\n", passed ? "PASS" : "FAIL", label);
	if (!passed)
		issues.append(QString("Smart Key: ") + QString::fromUtf8(label));
}

struct Fixture {
	obs_source_t *source = nullptr, *filter = nullptr;
	bool attached = false;

	Fixture()
	{
		obs_data_t *settings = obs_data_create();
		obs_data_set_int(settings, "screen_color", kGreen);
		source = obs_source_create("stagekit_test_smart_key_picture", "Smart Key test camera", settings,
					   nullptr);
		obs_data_release(settings);
		settings = obs_data_create();
		obs_data_set_int(settings, "color_mode", 1);
		obs_data_set_int(settings, "key_color", kGreen);
		obs_data_set_double(settings, "feather", 0.0);
		obs_data_set_bool(settings, "auto_tune", false);
		obs_data_set_double(settings, "clean", 0.0);
		obs_data_set_bool(settings, "auto_tune", false);
		obs_data_set_double(settings, "clean", 0.0);
		obs_data_set_double(settings, "spill_strength", 0.0);
		filter = obs_source_create_private("stagekit_smart_key", "Smart Key test filter", settings);
		obs_data_release(settings);
		if (source && filter) {
			obs_source_inc_showing(source);
			obs_source_filter_add(source, filter);
			attached = true;
			settle();
		}
	}

	~Fixture()
	{
		if (attached) {
			obs_source_filter_remove(source, filter);
			obs_source_dec_showing(source);
		}
		obs_source_release(filter);
		obs_source_release(source);
	}

	void color(uint32_t value)
	{
		graphics([&] {
			calldata_t call{};
			calldata_set_int(&call, "color", value);
			proc_handler_call(obs_source_get_proc_handler(source), "smart_key_fixture_color", &call);
			calldata_free(&call);
		});
	}

	template<typename Predicate> bool until(Predicate predicate, int timeout_ms = 6000)
	{
		QElapsedTimer timer;
		timer.start();
		do {
			capture(source);
			if (predicate())
				return true;
			QCoreApplication::processEvents();
			QThread::msleep(20);
		} while (timer.elapsed() < timeout_ms);
		return predicate();
	}
};

inline bool save_sheet(const QString &path, const std::vector<std::pair<QString, Frame>> &frames)
{
	if (path.isEmpty())
		return true;
	constexpr int columns = 3, scale = 2, title = 30, gap = 12;
	const int cell_width = int(kWidth) * scale, cell_height = int(kHeight) * scale + title;
	const int rows = (int(frames.size()) + columns - 1) / columns;
	QImage sheet(columns * (cell_width + gap) + gap, rows * (cell_height + gap) + gap, QImage::Format_RGB32);
	sheet.fill(QColor(26, 29, 34));
	QPainter painter(&sheet);
	painter.setPen(Qt::white);
	for (size_t i = 0; i < frames.size(); ++i) {
		const auto &entry = frames[i];
		const int left = gap + int(i % columns) * (cell_width + gap);
		const int top = gap + int(i / columns) * (cell_height + gap);
		painter.drawText(QRect(left, top, cell_width, title), Qt::AlignVCenter, entry.first);
		for (int y = 0; y < int(kHeight) * scale; y += 16)
			for (int x = 0; x < cell_width; x += 16)
				painter.fillRect(left + x, top + title + y, 16, 16,
						 QColor(((x + y) / 16) % 2 ? 78 : 102, ((x + y) / 16) % 2 ? 78 : 102,
							((x + y) / 16) % 2 ? 78 : 102));
		if (entry.second.size() == size_t(kWidth) * kHeight * 4) {
			// The unfiltered synthetic source emits straight RGBA. Smart Key
			// emits premultiplied RGBA, just as OBS expects when compositing.
			const auto format = i == 0 ? QImage::Format_RGBA8888 : QImage::Format_RGBA8888_Premultiplied;
			const QImage frame(entry.second.data(), int(kWidth), int(kHeight), int(kWidth) * 4, format);
			painter.drawImage(QRect(left, top + title, cell_width, int(kHeight) * scale), frame);
		}
	}
	painter.end();
	QDir().mkpath(QFileInfo(path).absolutePath());
	return sheet.save(path);
}

inline bool half_gray(const Frame &frame, bool linear)
{
	const auto value = pixel(frame, 76, 47);
	if (value[3] < 126 || value[3] > 130)
		return false;
	const auto decode = [](float color) {
		return color <= 0.04045f ? color / 12.92f : std::pow((color + 0.055f) / 1.055f, 2.4f);
	};
	const float alpha = float(value[3]) / 255.0f;
	const float expected = linear ? decode(0.46f) : 0.46f;
	for (size_t channel = 0; channel < 3; ++channel) {
		const float encoded = float(value[channel]) / 255.0f;
		const float straight = (linear ? decode(encoded) : encoded) / alpha;
		if (std::abs(straight - expected) > 0.015f)
			return false;
	}
	return true;
}

inline void check_scene_input(QStringList &issues)
{
	// A scene explicitly enables linear rendering for its children. Testing a
	// direct texture source alone would miss capture-state assumptions that fail
	// when the very same half-alpha source is reached through a scene.
	obs_data_t *settings = obs_data_create();
	obs_data_set_int(settings, "screen_color", kGreen);
	auto *camera = obs_source_create_private("stagekit_test_smart_key_picture", "Smart Key scene camera", settings);
	obs_data_release(settings);
	auto *scene = obs_scene_create_private("Smart Key input scene");
	if (!camera || !scene) {
		expect(issues, false, "scene-input fixture can be created");
		obs_source_release(camera);
		obs_scene_release(scene);
		return;
	}
	auto *source = obs_scene_get_source(scene);
	auto *item = obs_scene_add(scene, camera);
	settings = obs_source_get_settings(source);
	obs_data_set_bool(settings, "custom_size", true);
	obs_data_set_int(settings, "cx", kWidth);
	obs_data_set_int(settings, "cy", kHeight);
	obs_source_update(source, settings);
	obs_data_release(settings);
	settings = obs_data_create();
	obs_data_set_int(settings, "color_mode", 1);
	obs_data_set_int(settings, "key_color", kGreen);
	obs_data_set_double(settings, "feather", 0.0);
	obs_data_set_bool(settings, "auto_tune", false);
	obs_data_set_double(settings, "clean", 0.0);
	obs_data_set_double(settings, "spill_strength", 0.0);
	auto *filter = obs_source_create_private("stagekit_smart_key", "Smart Key scene filter", settings);
	obs_data_release(settings);
	if (item && filter) {
		obs_source_filter_add(source, filter);
		obs_source_inc_showing(source);
		settle();
		const Frame normal = capture(source), linear = capture(source, true);
		expect(issues, half_gray(normal, false) && half_gray(linear, true),
		       "scene input retains half-alpha gray color in normal and float-linear output");
		expect(issues,
		       pixel(normal, 12, 12)[3] <= 1 && pixel(normal, 80, 66)[3] >= 254 &&
			       close_rgb(pixel(normal, 80, 66), {0.46f, 0.46f, 0.46f}),
		       "scene input keys the screen while retaining the opaque gray subject");
		obs_source_dec_showing(source);
		obs_source_filter_remove(source, filter);
	} else {
		expect(issues, false, "Smart Key attaches to scene input");
	}
	obs_source_release(filter);
	obs_scene_release(scene);
	obs_source_release(camera);
}

inline void check_background_cycles(QStringList &issues, Fixture &fixture)
{
	obs_data_t *settings = obs_data_create();
	obs_data_set_int(settings, "screen_color", kBlue);
	auto *other =
		obs_source_create("stagekit_test_smart_key_picture", "Smart Key second camera", settings, nullptr);
	obs_data_release(settings);
	settings = obs_data_create();
	obs_data_set_int(settings, "color_mode", 1);
	obs_data_set_int(settings, "key_color", kBlue);
	obs_data_set_double(settings, "feather", 0.0);
	obs_data_set_bool(settings, "auto_tune", false);
	obs_data_set_double(settings, "clean", 0.0);
	obs_data_set_double(settings, "spill_strength", 100.0);
	obs_data_set_double(settings, "light_wrap", 100.0);
	auto *filter = obs_source_create_private("stagekit_smart_key", "Smart Key second filter", settings);
	obs_data_release(settings);
	if (!other || !filter) {
		expect(issues, false, "mutual-background fixture can be created");
		obs_source_release(filter);
		obs_source_release(other);
		return;
	}
	obs_source_filter_add(other, filter);
	settle();
	const Frame first = capture(fixture.source), second = capture(other);
	configure(filter, [&](obs_data_t *d) {
		obs_data_set_string(d, "background_source", obs_source_get_uuid(fixture.source));
	});
	configure(fixture.filter,
		  [&](obs_data_t *d) { obs_data_set_string(d, "background_source", obs_source_get_uuid(other)); });
	expect(issues, !obs_source_showing(other) && capture(fixture.source) == first && capture(other) == second,
	       "mutually referenced Smart Key cameras do not wrap or activate one another");
	auto *container = obs_scene_create("Smart Key background containing a keyed camera");
	if (container) {
		obs_scene_add(container, other);
		configure(fixture.filter, [&](obs_data_t *d) {
			obs_data_set_string(d, "background_source",
					    obs_source_get_uuid(obs_scene_get_source(container)));
		});
		expect(issues,
		       !obs_source_showing(other) && !obs_source_showing(obs_scene_get_source(container)) &&
			       capture(fixture.source) == first,
		       "a background scene containing another Smart Key camera is rejected before activation");
		configure(fixture.filter, [&](obs_data_t *d) {
			obs_data_set_string(d, "background_source", obs_source_get_uuid(other));
		});
		obs_source_remove(obs_scene_get_source(container));
		obs_scene_release(container);
	}
	obs_source_inc_showing(other);
	settle();
	obs_source_dec_showing(fixture.source);
	obs_source_dec_showing(other);
	settle();
	expect(issues, !obs_source_showing(fixture.source) && !obs_source_showing(other),
	       "mutual background references cannot keep either hidden camera showing");
	obs_source_inc_showing(fixture.source);
	configure(fixture.filter, [](obs_data_t *d) { obs_data_set_string(d, "background_source", ""); });
	configure(filter, [](obs_data_t *d) { obs_data_set_string(d, "background_source", ""); });
	obs_source_filter_remove(other, filter);
	obs_source_release(filter);
	obs_source_release(other);
}

// Automatic quality on a dark, backlit subject: tuned from the screen the
// subject stays solid and soft at its edge, specks and holes are cleaned, the
// matte inverts, and the spill colours can be chosen.
inline void check_automatic_quality(QStringList &issues, std::vector<std::pair<QString, Frame>> &sheets)
{
	obs_data_t *settings = obs_data_create();
	obs_data_set_bool(settings, "dark", true);
	auto *camera = obs_source_create_private("stagekit_test_smart_key_picture", "Smart Key dark subject", settings);
	obs_data_release(settings);
	settings = obs_data_create();
	obs_data_set_int(settings, "color_mode", 1);
	obs_data_set_int(settings, "key_color", kViolet);
	obs_data_set_double(settings, "feather", 0.0);
	obs_data_set_double(settings, "spill_strength", 0.0);
	obs_data_set_bool(settings, "auto_tune", false);
	obs_data_set_double(settings, "clean", 0.0);
	auto *filter = obs_source_create_private("stagekit_smart_key", "Smart Key automatic filter", settings);
	obs_data_release(settings);
	if (!camera || !filter) {
		expect(issues, false, "dark subject fixture can be created");
		obs_source_release(filter);
		obs_source_release(camera);
		return;
	}
	obs_source_inc_showing(camera);
	obs_source_filter_add(camera, filter);
	settle();
	const auto alpha_at = [](const Frame &frame, uint32_t x, uint32_t y) {
		return pixel(frame, x, y)[3];
	};
	const Frame by_hand = capture(camera);
	sheets.emplace_back("Dark subject, tuned by hand", by_hand);
	expect(issues, alpha_at(by_hand, 80, 70) < 128,
	       "dark fixture: the default thresholds key out a dark subject on a violet screen");

	configure(filter, [](obs_data_t *d) { obs_data_set_bool(d, "auto_tune", true); });
	QElapsedTimer timer;
	timer.start();
	Probe tuned;
	do {
		capture(camera);
		tuned = probe(filter);
		QCoreApplication::processEvents();
		QThread::msleep(20);
	} while (!tuned.tuned && timer.elapsed() < 6000);
	settle();
	const Frame automatic = capture(camera);
	sheets.emplace_back("Tuned from the screen", automatic);
	printf("Smart Key tuning: similarity=%.3f luma tolerance=%.3f luma softness=%.3f\n", tuned.similarity,
	       tuned.luma_tolerance, tuned.luma_softness);
	expect(issues, tuned.tuned && tuned.luma_tolerance < 0.9,
	       "the screen is measured and luma protection is tuned");
	expect(issues, alpha_at(automatic, 80, 70) >= 250 && alpha_at(automatic, 60, 85) >= 250,
	       "tuned from the screen the dark subject is opaque");
	expect(issues, alpha_at(automatic, 30, 30) <= 4 && alpha_at(automatic, 140, 8) <= 4,
	       "tuned from the screen the screen stays transparent");
	const int edge = alpha_at(automatic, 53, 60);
	expect(issues, edge > 10 && edge < 245, "a half-covered edge pixel is kept partly");
	expect(issues, alpha_at(automatic, 14, 60) >= 128 && alpha_at(automatic, 80, 60) <= 128,
	       "fixture: with Remove specks off the speck and the hole are in the matte");
	obs_data_t *saved = obs_source_get_settings(filter);
	expect(issues, obs_data_has_user_value(saved, "tuned_luma"), "the tuning is saved with the filter");
	obs_data_release(saved);

	configure(filter, [](obs_data_t *d) { obs_data_set_double(d, "clean", 4.0); });
	const Frame cleaned = capture(camera);
	sheets.emplace_back("Remove specks 4 px", cleaned);
	expect(issues, alpha_at(cleaned, 14, 60) <= 8 && alpha_at(cleaned, 80, 60) >= 247,
	       "Remove specks takes out the speck and fills the hole");
	expect(issues, alpha_at(cleaned, 80, 70) >= 250 && alpha_at(cleaned, 30, 30) <= 4,
	       "Remove specks leaves the subject and the screen as they were");

	configure(filter, [](obs_data_t *d) { obs_data_set_bool(d, "invert_matte", true); });
	const Frame inverted = capture(camera);
	sheets.emplace_back("Invert matte", inverted);
	expect(issues, alpha_at(inverted, 80, 70) <= 5 && alpha_at(inverted, 30, 30) >= 250,
	       "Invert matte keeps the screen and removes the subject");
	configure(filter, [](obs_data_t *d) { obs_data_set_bool(d, "invert_matte", false); });

	configure(filter, [](obs_data_t *d) {
		obs_data_set_bool(d, "auto_tune", false);
		obs_data_set_double(d, "clean", 0.0);
	});
	obs_data_t *off = obs_source_get_settings(filter);
	expect(issues, obs_data_get_double(off, "luma_tolerance") < 90.0,
	       "switching tuning off starts the sliders from the tuned values");
	obs_data_release(off);
	const Frame kept = capture(camera);
	expect(issues, alpha_at(kept, 80, 70) >= 250, "the subject stays solid once tuning is switched off");

	obs_source_filter_remove(camera, filter);
	obs_source_dec_showing(camera);
	obs_source_release(filter);
	obs_source_release(camera);
}

// A room with no screen, in Automatic as a new filter comes: the wall is found
// and said to be weak, tuning is held back, the subject stays solid and the
// wall at the key's brightness is removed. Up to beta267 the face, hair and
// shirt went with the wall.
inline void check_room(QStringList &issues, std::vector<std::pair<QString, Frame>> &sheets)
{
	obs_data_t *settings = obs_data_create();
	obs_data_set_bool(settings, "room", true);
	auto *camera = obs_source_create_private("stagekit_test_smart_key_picture", "Smart Key room", settings);
	obs_data_release(settings);
	settings = obs_data_create();
	obs_data_set_double(settings, "feather", 0.0);
	obs_data_set_double(settings, "clean", 0.0);
	obs_data_set_double(settings, "spill_strength", 0.0);
	auto *filter = obs_source_create_private("stagekit_smart_key", "Smart Key room filter", settings);
	obs_data_release(settings);
	if (!camera || !filter) {
		expect(issues, false, "room fixture can be created");
		obs_source_release(filter);
		obs_source_release(camera);
		return;
	}
	obs_source_inc_showing(camera);
	obs_source_filter_add(camera, filter);
	QElapsedTimer timer;
	timer.start();
	Probe found;
	do {
		capture(camera);
		found = probe(filter);
		QCoreApplication::processEvents();
		QThread::msleep(20);
	} while ((!found.detected || !found.tuned || found.status != 2 || found.tune_status != 3) &&
		 timer.elapsed() < 8000);
	settle();
	const Frame keyed = capture(camera);
	sheets.emplace_back("Olive wall, held back", keyed);
	const auto key = rgb(found.key_color);
	printf("Smart Key room: key=(%.3f, %.3f, %.3f) similarity=%.3f luma tolerance=%.3f status=%lld tune=%lld\n",
	       key.r, key.g, key.b, found.similarity, found.luma_tolerance, found.status, found.tune_status);
	expect(issues, found.detected && key.r > key.b && key.g > key.b, "room: the olive wall is found in Automatic");
	expect(issues, found.status == 2, "room: the window says the backdrop is a weak key colour");
	expect(issues, found.tuned && found.tune_status == 3, "room: tuning is held back and the window says so");
	const auto alpha_at = [&](float u, float v) {
		return pixel(keyed, uint32_t(u * float(kWidth)), uint32_t(v * float(kHeight)))[3];
	};
	expect(issues, alpha_at(0.52f, 0.42f) >= 250 && alpha_at(0.48f, 0.45f) >= 250, "room: the face stays solid");
	expect(issues, alpha_at(0.52f, 0.25f) >= 250, "room: dark hair stays solid");
	expect(issues, alpha_at(0.40f, 0.85f) >= 250 && alpha_at(0.65f, 0.80f) >= 250,
	       "room: the black shirt stays solid");
	unsigned wall = 0, cleared = 0;
	for (uint32_t y = 0; y < kHeight; ++y)
		for (uint32_t x = 0; x < kWidth; ++x) {
			const float u = (float(x) + 0.5f) / float(kWidth), v = (float(y) + 0.5f) / float(kHeight);
			if (u < 0.18f || u > 0.84f || v > 0.28f || (u > 0.38f && u < 0.66f && v > 0.12f))
				continue;
			const float lit = math::luminance(room_pixel(x, y)) / std::max(math::luminance(key), 0.01f);
			if (lit < 0.7f || lit > 1.3f)
				continue;
			++wall;
			cleared += pixel(keyed, x, y)[3] <= 12 ? 1u : 0u;
		}
	printf("Smart Key room: %u of %u wall pixels at the key's brightness removed\n", cleared, wall);
	expect(issues, wall > 200 && float(cleared) > float(wall) * 0.85f,
	       "room: the wall at the key's brightness is removed");
	obs_source_filter_remove(camera, filter);
	obs_source_dec_showing(camera);
	obs_source_release(filter);
	obs_source_release(camera);
}

struct PersonProbe {
	long long status = 0, runs = 0, masks = 0;
	double ms = 0.0;
};

inline PersonProbe person_probe(obs_source_t *filter)
{
	PersonProbe result;
	calldata_t call;
	calldata_init(&call);
	if (proc_handler_call(obs_source_get_proc_handler(filter), "smart_key_person_probe", &call)) {
		result.status = calldata_int(&call, "status");
		result.runs = calldata_int(&call, "runs");
		result.masks = calldata_int(&call, "masks");
		result.ms = calldata_float(&call, "ms");
	}
	calldata_free(&call);
	return result;
}

// Key by: Person, on a photograph with no screen: the person is kept, the room
// removed, and the matte agrees with the mask MediaPipe's own runtime made of
// the same picture (tests/data/person-mediapipe-mask.pgm, 64 x 64).
inline void check_person(QStringList &issues, std::vector<std::pair<QString, Frame>> &sheets)
{
	register_photo();
	const QImage reference =
		QImage(test_data("person-mediapipe-mask.pgm")).convertToFormat(QImage::Format_Grayscale8);
	expect(issues, !reference.isNull(), "person: the reference mask is there");
	auto *camera = obs_source_create_private("stagekit_test_smart_key_photo", "Smart Key photograph", nullptr);
	obs_data_t *settings = obs_data_create();
	obs_data_set_int(settings, "key_by", 1);
	obs_data_set_double(settings, "feather", 0.0);
	obs_data_set_double(settings, "clean", 0.0);
	auto *filter = obs_source_create_private("stagekit_smart_key", "Smart Key person filter", settings);
	obs_data_release(settings);
	if (!camera || !filter) {
		expect(issues, false, "person fixture can be created");
		obs_source_release(filter);
		obs_source_release(camera);
		return;
	}
	obs_source_inc_showing(camera);
	obs_source_filter_add(camera, filter);
	QElapsedTimer timer;
	timer.start();
	PersonProbe found;
	do {
		capture(camera);
		found = person_probe(filter);
		QCoreApplication::processEvents();
		QThread::msleep(20);
	} while ((found.status != 3 || found.masks < 3) && timer.elapsed() < 10000);
	settle();
	const Frame keyed = capture(camera);
	sheets.emplace_back("Key by: Person (AI)", keyed);
	printf("Smart Key person: status=%lld runs=%lld masks=%lld last run %.1f ms\n", found.status, found.runs,
	       found.masks, found.ms);
	expect(issues, found.status == 3 && found.masks >= 3, "person: the person finder runs and its masks are used");
	const auto alpha_at = [&](float u, float v) {
		return pixel(keyed, uint32_t(u * float(kWidth)), uint32_t(v * float(kHeight)))[3];
	};
	expect(issues, alpha_at(0.449f, 0.195f) >= 240 && alpha_at(0.469f, 0.625f) >= 240,
	       "person: the face and the chest are kept");
	expect(issues, alpha_at(0.04f, 0.04f) <= 15 && alpha_at(0.9375f, 0.234f) <= 15,
	       "person: the room behind is removed");
	unsigned agree = 0, total = 0;
	if (!reference.isNull())
		for (uint32_t y = 0; y < kHeight; ++y)
			for (uint32_t x = 0; x < kWidth; ++x) {
				const int rx = int((float(x) + 0.5f) / float(kWidth) * 64.0f);
				const int ry = int((float(y) + 0.5f) / float(kHeight) * 64.0f);
				const int want = reference.constScanLine(ry)[rx];
				if (want > 64 && want < 192)
					continue; // MediaPipe's own soft edge
				++total;
				agree += (pixel(keyed, x, y)[3] >= 128) == (want >= 128) ? 1u : 0u;
			}
	printf("Smart Key person: %u of %u pixels agree with MediaPipe's mask\n", agree, total);
	expect(issues, total > 10000 && float(agree) > float(total) * 0.96f,
	       "person: the matte agrees with MediaPipe's own mask");
	configure(filter, [](obs_data_t *d) { obs_data_set_int(d, "view_mode", 1); });
	sheets.emplace_back("Person: Matte view", capture(camera));
	configure(filter, [](obs_data_t *d) {
		obs_data_set_int(d, "view_mode", 0);
		obs_data_set_int(d, "key_by", 0);
	});
	settle();
	expect(issues, person_probe(filter).status == 0, "person: keying by colour again lets the person finder go");
	obs_source_filter_remove(camera, filter);
	obs_source_dec_showing(camera);
	obs_source_release(filter);
	obs_source_release(camera);
}

// Custom spill: a chosen spill colour is removed instead of the key colour,
// and the removed amount can be turned into a chosen colour.
inline void check_spill_colours(QStringList &issues, Fixture &fixture, std::vector<std::pair<QString, Frame>> &sheets)
{
	fixture.color(kGreen);
	configure(fixture.filter, [](obs_data_t *d) {
		obs_data_set_int(d, "color_mode", 1);
		obs_data_set_int(d, "key_color", kGreen);
		obs_data_set_string(d, "background_source", "");
		obs_data_set_double(d, "spill_strength", 100.0);
	});
	const Frame neutral = capture(fixture.source);
	const auto spilled = pixel(neutral, 102, 60);
	configure(fixture.filter, [](obs_data_t *d) {
		obs_data_set_int(d, "spill_color_mode", 1);
		obs_data_set_int(d, "spill_color", kMagenta);
	});
	const Frame other = capture(fixture.source);
	const auto left = pixel(other, 102, 60);
	expect(issues, left[1] > spilled[1] + 4, "a custom spill colour leaves the key colour's spill alone");
	configure(fixture.filter, [](obs_data_t *d) {
		obs_data_set_int(d, "spill_color_mode", 0);
		obs_data_set_int(d, "spill_replace", 1);
		obs_data_set_int(d, "spill_replace_color", 0xff4d99ffu);
	});
	const Frame warm = capture(fixture.source);
	sheets.emplace_back("Spill replaced with a warm colour", warm);
	const auto warmed = pixel(warm, 102, 60);
	expect(issues, warmed[0] > spilled[0] + 4 && warmed[2] < spilled[2],
	       "replaced spill turns the removed cast warm");
	expect(issues, pixel(warm, 60, 38) == pixel(neutral, 60, 38),
	       "replacing spill leaves skin without spill as it was");
	configure(fixture.filter, [](obs_data_t *d) {
		obs_data_set_int(d, "spill_replace", 0);
		obs_data_set_double(d, "spill_strength", 0.0);
	});
}

// Even out uneven lighting: a screen whose hue drifts across it keys evenly
// against the screen colour map, the subject stays, and off is as before.
inline void check_even_light(QStringList &issues, const QString &capture_path)
{
	std::vector<std::pair<QString, Frame>> sheets;
	obs_data_t *settings = obs_data_create();
	obs_data_set_bool(settings, "uneven", true);
	auto *camera =
		obs_source_create_private("stagekit_test_smart_key_picture", "Smart Key uneven screen", settings);
	obs_data_release(settings);
	settings = obs_data_create();
	obs_data_set_int(settings, "color_mode", 1);
	obs_data_set_int(settings, "key_color", kUnevenMiddle);
	obs_data_set_double(settings, "feather", 0.0);
	obs_data_set_bool(settings, "auto_tune", false);
	obs_data_set_double(settings, "clean", 0.0);
	auto *filter = obs_source_create_private("stagekit_smart_key", "Smart Key even light filter", settings);
	obs_data_release(settings);
	if (!camera || !filter) {
		expect(issues, false, "uneven screen fixture can be created");
		obs_source_release(filter);
		obs_source_release(camera);
		return;
	}
	obs_source_inc_showing(camera);
	obs_source_filter_add(camera, filter);
	obs_source_set_enabled(filter, false);
	settle();
	sheets.emplace_back("Unevenly lit screen", capture(camera));
	obs_source_set_enabled(filter, true);
	settle();
	const auto screen_alpha = [](const Frame &frame) {
		int most = 0;
		for (uint32_t y = 4; y < kHeight - 4; y += 6)
			for (uint32_t x : {3u, 8u, 13u, 146u, 151u, 156u})
				most = std::max(most, pixel(frame, x, y)[3]);
		return most;
	};
	const Frame plain = capture(camera);
	sheets.emplace_back("Uneven screen, one key colour", plain);
	expect(issues, screen_alpha(plain) > 80 && pixel(plain, 80, 10)[3] <= 1,
	       "uneven fixture: one key colour leaves the drifted sides of the screen");
	expect(issues, probe(filter).plates == 0, "no screen map is made while Even out uneven lighting is off");

	configure(filter, [](obs_data_t *d) { obs_data_set_bool(d, "even_light", true); });
	QElapsedTimer timer;
	timer.start();
	Frame even;
	do {
		even = capture(camera);
		QCoreApplication::processEvents();
		QThread::msleep(20);
	} while (screen_alpha(even) > 6 && timer.elapsed() < 6000);
	sheets.emplace_back("Even out uneven lighting", even);
	printf("Smart Key even light: sides' most alpha %d before, %d after %lld ms\n", screen_alpha(plain),
	       screen_alpha(even), (long long)timer.elapsed());
	expect(issues, screen_alpha(even) <= 6, "Even out uneven lighting removes the drifted sides of the screen");
	expect(issues, pixel(even, 80, 66)[3] >= 254 && pixel(even, 58, 38)[3] >= 254,
	       "the neutral and skin-coloured subject stays opaque with the screen map");
	bool interior = true;
	for (uint32_t y = 26; y < 74; y += 4)
		for (uint32_t x = 40; x < 120; x += 4)
			if (!(x >= 72 && x < 90 && y >= 42 && y < 54))
				interior = interior && pixel(even, x, y)[3] >= 250;
	expect(issues, interior, "the subject's whole interior stays opaque with the screen map");
	expect(issues, probe(filter).plates > 0, "the screen map is made while the option is on");

	configure(filter, [](obs_data_t *d) { obs_data_set_int(d, "view_mode", 3); });
	const Frame map = capture(camera);
	sheets.emplace_back("Screen map view", map);
	const auto left = pixel(map, 4, 48), right = pixel(map, 155, 48);
	expect(issues, left[0] > right[0] + 40 && right[2] > left[2] + 40,
	       "the screen map follows the screen's colour from one side to the other");
	const auto middle = pixel(map, 80, 48);
	expect(issues, middle[1] > middle[0] + 60 && middle[1] > middle[2] + 60,
	       "the screen map is filled in behind the subject with the screen's colour");

	configure(filter, [](obs_data_t *d) {
		obs_data_set_int(d, "view_mode", 0);
		obs_data_set_bool(d, "even_light", false);
	});
	expect(issues, same_alpha(capture(camera), plain, 0), "switched off, the key is exactly as before");
	if (!capture_path.isEmpty())
		expect(issues, save_sheet(QFileInfo(capture_path).dir().filePath("smart-key-even.png"), sheets),
		       "even light contact sheet is saved");

	obs_source_filter_remove(camera, filter);
	obs_source_dec_showing(camera);
	obs_source_release(filter);
	obs_source_release(camera);
}

inline void check(QStringList &issues, const QString &capture_path = {})
{
	register_picture();
	Fixture fixture;
	expect(issues, fixture.attached, "filter registers and attaches to a video source");
	if (!fixture.attached)
		return;
	std::vector<std::pair<QString, Frame>> sheets;
	obs_source_set_enabled(fixture.filter, false);
	settle();
	const Frame input = capture(fixture.source);
	sheets.emplace_back("Synthetic camera input", input);
	obs_source_set_enabled(fixture.filter, true);
	settle();
	Frame manual = capture(fixture.source);
	const Probe loaded = probe(fixture.filter);
	expect(issues, loaded.available && loaded.ready, "effect compiles and the rendering pipeline is ready");
	if (!loaded.available || !loaded.ready)
		return;
	expect(issues, (obs_source_get_output_flags(fixture.filter) & OBS_SOURCE_SRGB) != 0,
	       "filter advertises color-aware drawing");
	expect(issues, !manual.empty() && pixel(manual, 12, 12)[3] <= 1 && pixel(manual, 146, 85)[3] <= 1,
	       "manual chroma key removes both shaded and lit screen");
	expect(issues, pixel(manual, 80, 66)[3] >= 254 && close_rgb(pixel(manual, 80, 66), rgb(0xff757575u)),
	       "neutral subject stays opaque with unchanged brightness");
	expect(issues, std::abs(pixel(manual, 76, 47)[3] - 128) <= 2 && pixel(manual, 87, 47)[3] == 0,
	       "existing fractional and zero source alpha are preserved");
	expect(issues, close_rgb(pixel(manual, 76, 47), {0.23f, 0.23f, 0.23f}),
	       "half-alpha gray retains its non-linear premultiplied color");
	bool fractional = false;
	for (uint32_t x = 31; x < 43; ++x) {
		const int alpha = pixel(manual, x, 60)[3];
		fractional = fractional || (alpha > 4 && alpha < 251);
	}
	expect(issues, fractional, "photographic soft edge retains fractional coverage");
	math::KeySettings settings;
	settings.key = rgb(kGreen);
	settings.spill = 0.0f;
	const Frame raw = picture(kGreen);
	bool alpha_matches = true;
	for (uint32_t x = 30; x < 48; ++x) {
		const auto in = pixel(raw, x, 60);
		const math::Rgb color{float(in[0]) / 255.0f, float(in[1]) / 255.0f, float(in[2]) / 255.0f};
		alpha_matches = alpha_matches &&
				std::abs(pixel(manual, x, 60)[3] - int(byte(math::alpha(color, settings)))) <= 3;
	}
	expect(issues, alpha_matches, "GPU matte agrees with scalar chroma math across a soft edge");
	configure(fixture.filter, [](obs_data_t *d) { obs_data_set_double(d, "spill_strength", 100.0); });
	const Frame despilled = capture(fixture.source);
	sheets.emplace_back("Smart Key / spill suppression", despilled);
	settings.spill = 1.0f;
	const auto spill_input = pixel(raw, 102, 60);
	const auto reference = math::suppress_spill({float(spill_input[0]) / 255.0f, float(spill_input[1]) / 255.0f,
						     float(spill_input[2]) / 255.0f},
						    settings);
	expect(issues,
	       same_alpha(manual, despilled) && close_rgb(pixel(despilled, 102, 60), reference.color) &&
		       pixel(despilled, 102, 60)[1] < spill_input[1] - 4,
	       "spill suppression follows scalar color balance without changing alpha");
	expect(issues,
	       close_rgb(pixel(despilled, 58, 38), {0.65f, 0.43f, 0.32f}) &&
		       close_rgb(pixel(despilled, 80, 66), {0.46f, 0.46f, 0.46f}),
	       "spill suppression preserves warm skin and neutral gray");
	const Frame shown = capture(fixture.source, true);
	bool same_space = same_alpha(despilled, shown, 2);
	for (const auto &point : {std::pair<uint32_t, uint32_t>{80, 66}, {58, 38}, {102, 60}}) {
		const auto a = pixel(despilled, point.first, point.second), b = pixel(shown, point.first, point.second);
		for (int channel = 0; channel < 3; ++channel)
			same_space = same_space && std::abs(a[size_t(channel)] - b[size_t(channel)]) <= 3;
	}
	expect(issues, same_space, "scene and float linear Filters-window draws agree");
	const auto half = pixel(shown, 76, 47);
	const auto decode = [](float value) {
		return value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
	};
	// The presentation conversion encodes premultiplied linear values. Undo
	// that encoding before removing alpha; dividing the encoded value by alpha
	// would itself create the bright transparent fringes this test catches.
	const float expected_linear = decode(0.46f);
	bool half_color = half[3] >= 126 && half[3] <= 130;
	for (size_t channel = 0; channel < 3; ++channel)
		half_color = half_color && std::abs(decode(float(half[channel]) / 255.0f) / (float(half[3]) / 255.0f) -
						    expected_linear) < 0.01f;
	expect(issues, half_color, "half-alpha subject color is preserved in linear Filters-window drawing");
	configure(fixture.filter, [](obs_data_t *d) { obs_data_set_int(d, "view_mode", 1); });
	const Frame matte = capture(fixture.source);
	sheets.emplace_back("Alpha matte", matte);
	expect(issues,
	       pixel(matte, 12, 12)[0] <= 1 && pixel(matte, 80, 66)[0] >= 254 && pixel(matte, 12, 12)[3] >= 254 &&
		       pixel(matte, 80, 66)[3] >= 254,
	       "matte view displays opaque black screen and white subject");
	configure(fixture.filter, [](obs_data_t *d) { obs_data_set_int(d, "view_mode", 2); });
	const Frame spill_view = capture(fixture.source);
	sheets.emplace_back("Spill-only diagnostic", spill_view);
	const auto sv_spill = pixel(spill_view, 102, 60), sv_gray = pixel(spill_view, 80, 66);
	expect(issues, sv_spill != sv_gray, "spill-only view distinguishes removed spill from neutral subject");
	configure(fixture.filter, [](obs_data_t *d) {
		obs_data_set_int(d, "view_mode", 0);
		obs_data_set_double(d, "choke", 2.0);
	});
	const Frame choked = capture(fixture.source);
	configure(fixture.filter, [](obs_data_t *d) { obs_data_set_double(d, "choke", -2.0); });
	const Frame expanded = capture(fixture.source);
	expect(issues,
	       alpha_sum(choked) + 40.0 < alpha_sum(despilled) && alpha_sum(expanded) > alpha_sum(despilled) + 40.0,
	       "positive choke shrinks the matte and negative choke expands it");
	configure(fixture.filter, [](obs_data_t *d) {
		obs_data_set_double(d, "choke", 0.0);
		obs_data_set_double(d, "feather", 2.0);
	});
	const Frame feathered = capture(fixture.source);
	sheets.emplace_back("Two-pixel alpha feather", feathered);
	expect(issues, feathered != despilled && pixel(feathered, 12, 12)[3] == 0 && pixel(feathered, 80, 66)[3] >= 254,
	       "separable feather changes the edge and preserves screen and interior");
	configure(fixture.filter, [](obs_data_t *d) {
		obs_data_set_double(d, "feather", 0.0);
		obs_data_set_double(d, "matte_gamma", 1.7);
		obs_data_set_double(d, "matte_contrast", 1.3);
	});
	const Frame shaped = capture(fixture.source);
	settings.gamma = 1.7f;
	settings.contrast = 1.3f;
	bool shaped_matches = true;
	for (uint32_t x = 31; x < 43; ++x) {
		const auto in = pixel(raw, x, 60);
		const math::Rgb color{float(in[0]) / 255.0f, float(in[1]) / 255.0f, float(in[2]) / 255.0f};
		const int expected = byte(math::shape_alpha(math::alpha(color, settings), settings));
		shaped_matches = shaped_matches && std::abs(pixel(shaped, x, 60)[3] - expected) <= 3;
	}
	expect(issues, shaped_matches && shaped != despilled, "matte gamma and contrast match scalar edge shaping");
	configure(fixture.filter, [](obs_data_t *d) {
		obs_data_set_double(d, "matte_gamma", 1.0);
		obs_data_set_double(d, "matte_contrast", 1.0);
		obs_data_set_double(d, "crop_left", 50.0);
	});
	const Frame cropped = capture(fixture.source);
	expect(issues, pixel(cropped, 58, 38)[3] == 0 && pixel(cropped, 102, 60)[3] >= 254,
	       "garbage crop removes the selected side without shifting the subject");
	configure(fixture.filter, [](obs_data_t *d) {
		obs_data_set_double(d, "crop_left", 75.0);
		obs_data_set_double(d, "crop_right", 75.0);
	});
	expect(issues, alpha_sum(capture(fixture.source)) == 0.0, "overlapping crop edges produce an empty matte");
	configure(fixture.filter, [](obs_data_t *d) {
		obs_data_set_double(d, "crop_left", 0.0);
		obs_data_set_double(d, "crop_right", 0.0);
	});
	// Fresh draws matter: the source can be rendered differently by Standby
	// twice in one video frame, and an input cache must not erase the second.
	Frame first, second;
	graphics([&] {
		first = draw(fixture.source);
		calldata_t call{};
		calldata_set_int(&call, "color", kMagenta);
		proc_handler_call(obs_source_get_proc_handler(fixture.source), "smart_key_fixture_color", &call);
		second = draw(fixture.source);
		calldata_set_int(&call, "color", kGreen);
		proc_handler_call(obs_source_get_proc_handler(fixture.source), "smart_key_fixture_color", &call);
		calldata_free(&call);
	});
	expect(issues, pixel(first, 12, 12)[3] == 0 && pixel(second, 12, 12)[3] >= 254,
	       "two different input draws in one video frame remain distinct");
	for (uint32_t color : {kBlue, kMagenta}) {
		fixture.color(color);
		configure(fixture.filter, [color](obs_data_t *d) { obs_data_set_int(d, "key_color", color); });
		const Frame keyed = capture(fixture.source);
		expect(issues, pixel(keyed, 12, 12)[3] <= 1 && pixel(keyed, 80, 66)[3] >= 254,
		       color == kBlue ? "blue screen keys without removing the neutral subject"
				      : "magenta screen keys without a green or blue special case");
		if (color == kBlue)
			sheets.emplace_back("Blue screen / same settings", keyed);
	}
	fixture.color(kGreen);
	configure(fixture.filter, [](obs_data_t *d) {
		obs_data_set_int(d, "key_color", kMagenta);
		obs_data_set_int(d, "color_mode", 0);
		obs_data_set_bool(d, "continuous", false);
	});
	const bool detected = fixture.until([&] {
		const Probe now = probe(fixture.filter);
		return now.detected && now.completed > 0 &&
		       math::chroma_distance(rgb(now.key_color), rgb(kGreen)) < 0.025f;
	});
	const Probe automatic = probe(fixture.filter);
	expect(issues, detected && automatic.confidence > 0.0 && automatic.issued >= automatic.completed,
	       "delayed thumbnail readback detects the border screen from a wrong initial color");
	expect(issues, detected && pixel(capture(fixture.source), 12, 12)[3] <= 2,
	       "detected color is applied to the actual GPU matte");
	configure(fixture.filter, [](obs_data_t *d) {
		obs_data_set_int(d, "color_mode", 1);
		obs_data_set_int(d, "key_color", kBlue);
	});
	fixture.until([&] { return probe(fixture.filter).pending == 0; }, 1500);
	expect(issues,
	       math::chroma_distance(rgb(probe(fixture.filter).key_color), rgb(kBlue)) < 0.002f &&
		       pixel(capture(fixture.source), 12, 12)[3] >= 254,
	       "switching to manual discards old automatic work and holds the chosen color");
	const long long before_request = probe(fixture.filter).completed;
	obs_properties_t *properties = obs_source_properties(fixture.filter);
	obs_data_t *property_settings = obs_source_get_settings(fixture.filter);
	obs_properties_apply_settings(properties, property_settings);
	expect(issues,
	       obs_property_enabled(obs_properties_get(properties, "key_color")) &&
		       !obs_property_enabled(obs_properties_get(properties, "continuous")),
	       "manual controls enable the color picker and disable continuous detection");
	obs_property_t *button = obs_properties_get(properties, "auto_detect");
	const bool requested = button && obs_property_get_type(button) == OBS_PROPERTY_BUTTON;
	if (requested)
		obs_property_button_clicked(button, fixture.filter);
	obs_data_release(property_settings);
	obs_properties_destroy(properties);
	const bool requested_detected = fixture.until([&] {
		const Probe now = probe(fixture.filter);
		return now.detected && now.completed > before_request &&
		       math::chroma_distance(rgb(now.key_color), rgb(kGreen)) < 0.025f;
	});
	expect(issues, requested && requested_detected,
	       "Auto-detect button samples and applies a color while in manual mode");
	settle();
	obs_data_t *persisted = obs_source_get_settings(fixture.filter);
	expect(issues,
	       probe(fixture.filter).detected && obs_data_get_int(persisted, "color_mode") == 1 &&
		       math::chroma_distance(rgb(uint32_t(obs_data_get_int(persisted, "key_color"))), rgb(kGreen)) <
			       0.025f,
	       "one-shot detection remains ready and persists its color without changing manual mode");
	obs_data_release(persisted);
	configure(fixture.filter, [](obs_data_t *d) {
		obs_data_set_int(d, "color_mode", 0);
		obs_data_set_bool(d, "continuous", true);
	});
	const long long continuous_before = probe(fixture.filter).completed;
	expect(issues, fixture.until([&] { return probe(fixture.filter).completed >= continuous_before + 2; }),
	       "continuous mode accepts more than one delayed sample");
	configure(fixture.filter, [](obs_data_t *d) {
		obs_data_set_int(d, "color_mode", 1);
		obs_data_set_int(d, "key_color", kGreen);
		obs_data_set_bool(d, "continuous", false);
		obs_data_set_double(d, "light_wrap", 100.0);
		obs_data_set_string(d, "background_source", "");
	});
	const Frame no_background = capture(fixture.source);
	configure(fixture.filter, [&](obs_data_t *d) {
		obs_data_set_string(d, "background_source", obs_source_get_uuid(fixture.source));
	});
	expect(issues, capture(fixture.source) == no_background,
	       "selecting the filtered source as its background is safely ignored");
	auto *scene = obs_scene_create("Smart Key recursive background fixture");
	if (scene) {
		obs_scene_add(scene, fixture.source);
		configure(fixture.filter, [&](obs_data_t *d) {
			obs_data_set_string(d, "background_source", obs_source_get_uuid(obs_scene_get_source(scene)));
		});
		expect(issues, capture(fixture.source) == no_background,
		       "a background scene containing the filtered camera is safely ignored");
		configure(fixture.filter, [](obs_data_t *d) { obs_data_set_string(d, "background_source", ""); });
		obs_source_remove(obs_scene_get_source(scene));
		obs_scene_release(scene);
	}
	obs_data_t *back_settings = obs_data_create();
	obs_data_set_int(back_settings, "screen_color", kBlue);
	obs_data_set_bool(back_settings, "solid", true);
	auto *background = obs_source_create("stagekit_test_smart_key_picture", "Smart Key blue background",
					     back_settings, nullptr);
	obs_data_release(back_settings);
	if (background) {
		configure(fixture.filter, [&](obs_data_t *d) {
			obs_data_set_string(d, "background_source", obs_source_get_uuid(background));
		});
		const Frame wrapped = capture(fixture.source);
		expect(issues, obs_source_showing(background),
		       "selected background is kept showing while the filtered camera needs it");
		expect(issues,
		       wrapped != no_background && same_alpha(wrapped, no_background) &&
			       pixel(wrapped, 80, 66) == pixel(no_background, 80, 66),
		       "light wrap changes edge color from the chosen background without changing alpha or the interior");
		expect(issues, pixel(wrapped, 76, 47) == pixel(no_background, 76, 47),
		       "pre-existing source translucency does not turn an opaque key interior into a wrap edge");
		obs_source_set_enabled(fixture.filter, false);
		settle();
		expect(issues, !obs_source_showing(background), "disabled key filter releases the background capture");
		obs_source_set_enabled(fixture.filter, true);
		settle();
		expect(issues, obs_source_showing(background), "re-enabled key filter resumes the background capture");
		obs_source_dec_showing(fixture.source);
		settle();
		expect(issues, !obs_source_showing(background),
		       "hidden camera does not keep a background capture running");
		obs_source_inc_showing(fixture.source);
		settle();
		configure(fixture.filter, [](obs_data_t *d) { obs_data_set_string(d, "background_source", ""); });
		expect(issues, !obs_source_showing(background),
		       "clearing the background releases its showing reference");
		obs_source_release(background);
	} else {
		expect(issues, false, "light-wrap background can be created");
	}
	check_background_cycles(issues, fixture);
	check_scene_input(issues);
	check_even_light(issues, capture_path);
	check_spill_colours(issues, fixture, sheets);
	check_automatic_quality(issues, sheets);
	check_room(issues, sheets);
	check_person(issues, sheets);
	expect(issues, save_sheet(capture_path, sheets), "genuine rendered contact sheet is saved");
	const Probe final = probe(fixture.filter);
	printf("Smart Key sample counts: issued=%lld completed=%lld pending=%lld skipped=%lld rejected=%lld\n",
	       final.issued, final.completed, final.pending, final.skipped, final.rejected);
}

} // namespace smart_key_test
