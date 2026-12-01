/*
StageKit - quality-of-life tools for OBS Studio
Copyright (C) 2026 StageKit contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "smart-key.hpp"
#include "matte-provider.hpp"
#include "person-segmenter.hpp"
#include "readback-fence.hpp"
#include "../common/filter-input.hpp"
#include "../common/timing.hpp"
#include "../common/tooltip.hpp"

#include <obs-module.h>
#include <graphics/vec2.h>
#include <graphics/vec3.h>
#include <graphics/vec4.h>
#include <plugin-support.h>
#include <util/bmem.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace stagekit {
namespace {

namespace key = smart_key;

constexpr uint32_t kSampleWidth = 96, kSampleHeight = 54;
constexpr size_t kSampleBytes = size_t(kSampleWidth) * kSampleHeight * 4;
constexpr size_t kReadbackSlots = 3;
// The screen colour map for Even out uneven lighting: one cell per 1/32 of the
// width and 1/18 of the height, small enough to cost nothing next to the matte.
constexpr uint32_t kPlateWidth = 32, kPlateHeight = 18;
// How quickly the map follows a change of light, in seconds (most of the way).
constexpr float kPlateFollowSeconds = 0.3f;

// Saved enum values: append only.
enum class ColorMode { Automatic = 0, Manual = 1 };
enum class KeyBy { Colour = 0, Person = 1 };
enum class ViewMode { Final = 0, Matte = 1, Spill = 2, Plate = 3 };
enum class SpillColor { Key = 0, Custom = 1 };
enum class SpillReplace { Neutral = 0, Custom = 1 };
enum class Status { Waiting, NoScreen, Weak, Ready, Manual, NoSampling, Unavailable };
enum class TuneStatus { Off, Waiting, NotFound, HeldBack, Ready };
enum class PersonStatus { Off, Loading, Waiting, Ready, Failed };

const char *person_text(PersonStatus status)
{
	switch (status) {
	case PersonStatus::Loading:
	case PersonStatus::Waiting:
		return "SmartKey.Person.Waiting";
	case PersonStatus::Ready:
		return "SmartKey.Person.Ready";
	case PersonStatus::Failed:
		return "SmartKey.Person.Failed";
	case PersonStatus::Off:
		break;
	}
	return "SmartKey.Person.Waiting";
}

const char *status_text(Status status)
{
	switch (status) {
	case Status::NoScreen:
		return "SmartKey.Status.NoScreen";
	case Status::Weak:
		return "SmartKey.Status.Weak";
	case Status::Ready:
		return "SmartKey.Status.Ready";
	case Status::Manual:
		return "SmartKey.Status.Manual";
	case Status::NoSampling:
		return "SmartKey.Status.NoSampling";
	case Status::Unavailable:
		return "SmartKey.Status.Unavailable";
	case Status::Waiting:
		break;
	}
	return "SmartKey.Status.Waiting";
}

const char *tune_text(TuneStatus status)
{
	switch (status) {
	case TuneStatus::Off:
		return "SmartKey.Tune.Off";
	case TuneStatus::NotFound:
		return "SmartKey.Tune.NotFound";
	case TuneStatus::HeldBack:
		return "SmartKey.Tune.HeldBack";
	case TuneStatus::Ready:
		return "SmartKey.Tune.Ready";
	case TuneStatus::Waiting:
		break;
	}
	return "SmartKey.Tune.Waiting";
}
// How quickly tuned thresholds follow a new measurement, in seconds.
constexpr float kTuneFollowSeconds = 1.5f;

float number(obs_data_t *data, const char *name, float fallback, float low, float high)
{
	const double value = obs_data_get_double(data, name);
	return std::isfinite(value) ? float(std::clamp(value, double(low), double(high))) : fallback;
}

key::Rgb unpack(uint32_t color)
{
	return {float(color & 255u) / 255.0f, float((color >> 8) & 255u) / 255.0f,
		float((color >> 16) & 255u) / 255.0f};
}

uint32_t pack(key::Rgb color)
{
	return 0xff000000u | uint32_t(std::lround(key::saturate(color.r) * 255.0f)) |
	       (uint32_t(std::lround(key::saturate(color.g) * 255.0f)) << 8) |
	       (uint32_t(std::lround(key::saturate(color.b) * 255.0f)) << 16);
}

struct Settings {
	key::KeySettings math;
	key::Crop crop;
	ColorMode mode = ColorMode::Automatic;
	KeyBy by = KeyBy::Colour;
	float person_rate = 15.0f, edge_detail = 0.5f;
	ViewMode view = ViewMode::Final;
	bool continuous = false, even_light = false, auto_tune = true, invert = false;
	float choke = 0.0f, feather = 1.0f, wrap = 0.0f, clean = 4.0f;
	int sample_every = 12;
	uint32_t manual_color = 0xff00ff00u;
	uint64_t revision = 0;
	std::string background;
};

// OBS clears per-technique values between effect loops. Set every value a pass
// reads, even if an earlier pass used the same one; D3D does not forgive omissions.
struct Effect {
	gs_effect_t *effect = nullptr;
	gs_eparam_t *image = nullptr, *matte = nullptr, *background = nullptr, *key_rgb = nullptr;
	gs_eparam_t *thresholds = nullptr, *texel = nullptr, *axis = nullptr, *choke = nullptr;
	gs_eparam_t *feather = nullptr, *curve = nullptr, *crop = nullptr, *wrap = nullptr;
	gs_eparam_t *view = nullptr, *output_linear = nullptr;
	gs_eparam_t *plate = nullptr, *plate_on = nullptr, *cell = nullptr, *mix_rate = nullptr;
	gs_eparam_t *luma_soft = nullptr, *spill_rgb = nullptr, *spill_custom = nullptr, *replace_rgb = nullptr;
	gs_eparam_t *replace_on = nullptr, *invert = nullptr, *clean = nullptr;
	// The screen colour map every pass that judges a pixel reads. Without one
	// (Even out uneven lighting off) a texture of its own stands in and plate_on
	// is 0, so each pixel is judged against the one key colour exactly as before.
	// Never the input itself: on OpenGL, sRGB decoding is a state of the texture,
	// and the same texture bound raw here would read the input undecoded too.
	gs_texture_t *plate_texture = nullptr, *stand_in = nullptr;
	bool plate_enabled = false;

	bool load()
	{
		char *path = obs_module_file("effects/stagekit-smart-key.effect");
		char *errors = nullptr;
		effect = path ? gs_effect_create_from_file(path, &errors) : nullptr;
		if (!effect)
			obs_log(LOG_ERROR, "Smart Key: failed to load effect: %s", errors ? errors : "not found");
		bfree(errors);
		bfree(path);
		if (!effect)
			return false;
		image = gs_effect_get_param_by_name(effect, "image");
		matte = gs_effect_get_param_by_name(effect, "matte_image");
		background = gs_effect_get_param_by_name(effect, "background_image");
		key_rgb = gs_effect_get_param_by_name(effect, "key_rgb");
		thresholds = gs_effect_get_param_by_name(effect, "thresholds");
		texel = gs_effect_get_param_by_name(effect, "texel");
		axis = gs_effect_get_param_by_name(effect, "axis");
		choke = gs_effect_get_param_by_name(effect, "choke");
		feather = gs_effect_get_param_by_name(effect, "feather");
		curve = gs_effect_get_param_by_name(effect, "matte_curve");
		crop = gs_effect_get_param_by_name(effect, "crop");
		wrap = gs_effect_get_param_by_name(effect, "light_wrap");
		view = gs_effect_get_param_by_name(effect, "view_mode");
		output_linear = gs_effect_get_param_by_name(effect, "output_linear");
		plate = gs_effect_get_param_by_name(effect, "plate_image");
		plate_on = gs_effect_get_param_by_name(effect, "plate_on");
		cell = gs_effect_get_param_by_name(effect, "cell");
		mix_rate = gs_effect_get_param_by_name(effect, "mix_rate");
		luma_soft = gs_effect_get_param_by_name(effect, "luma_soft");
		spill_rgb = gs_effect_get_param_by_name(effect, "spill_rgb");
		spill_custom = gs_effect_get_param_by_name(effect, "spill_custom");
		replace_rgb = gs_effect_get_param_by_name(effect, "replace_rgb");
		replace_on = gs_effect_get_param_by_name(effect, "replace_on");
		invert = gs_effect_get_param_by_name(effect, "invert_matte");
		clean = gs_effect_get_param_by_name(effect, "clean");
		for (const char *name :
		     {"Matte", "Clean", "Morphology", "Feather", "Final", "Sample", "Gather", "Fill", "Follow"})
			if (!gs_effect_get_technique(effect, name))
				return false;
		return image && matte && background && key_rgb && thresholds && texel && axis && choke && feather &&
		       curve && crop && wrap && view && output_linear && plate && plate_on && cell && mix_rate &&
		       luma_soft && spill_rgb && spill_custom && replace_rgb && replace_on && invert && clean;
	}

	void color(const key::KeySettings &s)
	{
		vec3 rgb;
		vec3_set(&rgb, s.key.r, s.key.g, s.key.b);
		vec4 values;
		vec4_set(&values, s.similarity, s.smoothness, s.luma_tolerance, s.spill);
		gs_effect_set_vec3(key_rgb, &rgb);
		gs_effect_set_vec4(thresholds, &values);
		gs_effect_set_texture(plate, plate_texture ? plate_texture : stand_in);
		gs_effect_set_float(plate_on, plate_enabled && plate_texture ? 1.0f : 0.0f);
		gs_effect_set_float(luma_soft, s.luma_softness);
		vec3 spill, replace;
		vec3_set(&spill, s.spill_key.r, s.spill_key.g, s.spill_key.b);
		vec3_set(&replace, s.replace.r, s.replace.g, s.replace.b);
		gs_effect_set_vec3(spill_rgb, &spill);
		gs_effect_set_float(spill_custom, s.custom_spill ? 1.0f : 0.0f);
		gs_effect_set_vec3(replace_rgb, &replace);
		gs_effect_set_float(replace_on, s.replace_spill ? 1.0f : 0.0f);
	}

	void direction(uint32_t w, uint32_t h, float x, float y)
	{
		vec2 pixel, dir;
		vec2_set(&pixel, 1.0f / float(w), 1.0f / float(h));
		vec2_set(&dir, x, y);
		gs_effect_set_vec2(texel, &pixel);
		gs_effect_set_vec2(axis, &dir);
	}
};

bool begin_pass(gs_texrender_t *into, uint32_t w, uint32_t h)
{
	if (!into)
		return false;
	gs_texrender_reset(into);
	if (!gs_texrender_begin(into, w, h))
		return false;
	gs_ortho(0.0f, float(w), 0.0f, float(h), -100.0f, 100.0f);
	gs_blend_state_push();
	gs_blend_function(GS_BLEND_ONE, GS_BLEND_ZERO);
	return true;
}

gs_texture_t *end_pass(gs_texrender_t *into, Effect &effect, gs_texture_t *input, uint32_t w, uint32_t h,
		       const char *technique)
{
	while (gs_effect_loop(effect.effect, technique))
		gs_draw_sprite(input, 0, w, h);
	gs_blend_state_pop();
	gs_texrender_end(into);
	return gs_texrender_get_texture(into);
}

class ChromaMatte final : public key::MatteProvider {
public:
	explicit ChromaMatte(Effect &effect) : effect_(effect), output_(gs_texrender_create(GS_R16F, GS_ZS_NONE)) {}
	~ChromaMatte() override { gs_texrender_destroy(output_); }
	gs_texture_t *render(const key::MatteFrame &frame) override
	{
		if (!frame.image || !begin_pass(output_, frame.width, frame.height))
			return nullptr;
		gs_effect_set_texture_srgb(effect_.image, frame.image);
		effect_.color(frame.key);
		return end_pass(output_, effect_, frame.image, frame.width, frame.height, "Matte");
	}

private:
	Effect &effect_;
	gs_texrender_t *output_ = nullptr;
};

// Key by: Person's upsampling (data/effects/stagekit-person.effect), loaded the
// first time a filter keys by person. Every value is set at each run.
struct PersonEffect {
	gs_effect_t *effect = nullptr;
	gs_eparam_t *image = nullptr, *mask = nullptr, *guide = nullptr, *texel = nullptr, *detail = nullptr;

	bool load()
	{
		char *path = obs_module_file("effects/stagekit-person.effect");
		char *errors = nullptr;
		effect = path ? gs_effect_create_from_file(path, &errors) : nullptr;
		if (!effect)
			obs_log(LOG_ERROR, "Smart Key: failed to load the person effect: %s",
				errors ? errors : "not found");
		bfree(errors);
		bfree(path);
		if (!effect)
			return false;
		image = gs_effect_get_param_by_name(effect, "image");
		mask = gs_effect_get_param_by_name(effect, "person_mask");
		guide = gs_effect_get_param_by_name(effect, "person_guide");
		texel = gs_effect_get_param_by_name(effect, "person_texel");
		detail = gs_effect_get_param_by_name(effect, "edge_detail");
		return image && mask && guide && texel && detail && gs_effect_get_technique(effect, "Person");
	}
};

struct RawDrawing {
	bool srgb = gs_framebuffer_srgb_enabled();
	bool linear = gs_set_linear_srgb(false);
	RawDrawing() { gs_enable_framebuffer_srgb(false); }
	~RawDrawing()
	{
		gs_set_linear_srgb(linear);
		gs_enable_framebuffer_srgb(srgb);
	}
};

struct SourceDrawing {
	bool srgb = gs_framebuffer_srgb_enabled();
	bool linear = gs_set_linear_srgb(true);
	SourceDrawing() { gs_enable_framebuffer_srgb(true); }
	~SourceDrawing()
	{
		gs_set_linear_srgb(linear);
		gs_enable_framebuffer_srgb(srgb);
	}
};

// A fixed single-job mailbox. Render uses try_lock, never waits for histogram
// work, and maps only a GPU-completed staging resource. The worker calls no OBS
// API and never takes the graphics lock. New generations discard stale results.
class Detector {
public:
	struct Job {
		std::array<uint8_t, kSampleBytes> pixels{};
		key::Crop crop;
		key::Rgb key;
		uint64_t generation = 0;
		bool detect = true, tune = false;
	};
	struct Result {
		key::Detection detection;
		key::Tuning tuning;
		uint64_t generation = 0;
		bool detecting = true;
	};

	Detector() : worker_([this] { run(); }) {}
	~Detector()
	{
		{
			std::lock_guard lock(mutex_);
			stopping_ = true;
		}
		wake_.notify_one();
		worker_.join();
	}

	bool submit(const uint8_t *pixels, uint32_t stride, key::Crop crop, uint64_t generation, key::Rgb color,
		    bool detect, bool tune)
	{
		std::unique_lock lock(mutex_, std::try_to_lock);
		if (!lock || queued_)
			return false;
		for (uint32_t y = 0; y < kSampleHeight; ++y)
			memcpy(job_.pixels.data() + size_t(y) * kSampleWidth * 4, pixels + size_t(y) * stride,
			       size_t(kSampleWidth) * 4);
		job_.crop = crop;
		job_.generation = generation;
		job_.key = color;
		job_.detect = detect;
		job_.tune = tune;
		queued_ = true;
		wake_.notify_one();
		return true;
	}

	bool take(Result &result)
	{
		std::unique_lock lock(mutex_, std::try_to_lock);
		if (!lock || !result_ready_)
			return false;
		result = result_;
		result_ready_ = false;
		return true;
	}

private:
	void run()
	{
		for (;;) {
			Job next;
			{
				std::unique_lock lock(mutex_);
				wake_.wait(lock, [this] { return stopping_ || queued_; });
				if (stopping_)
					return;
				next = job_;
				queued_ = false;
			}
			Result result;
			result.generation = next.generation;
			result.detecting = next.detect;
			key::Rgb tune_for = next.key;
			if (next.detect) {
				result.detection = key::detect_key_rgba(next.pixels.data(), kSampleWidth, kSampleHeight,
									size_t(kSampleWidth) * 4, next.crop);
				tune_for = result.detection.color;
			}
			// Thresholds are measured against the colour that will be keyed:
			// the one just found, or the one in use when nothing is detected.
			if (next.tune && (!next.detect || result.detection.valid))
				result.tuning = key::tune_rgba(next.pixels.data(), kSampleWidth, kSampleHeight,
							       size_t(kSampleWidth) * 4, tune_for, next.crop);
			std::lock_guard lock(mutex_);
			result_ = result;
			result_ready_ = true;
		}
	}

	std::mutex mutex_;
	std::condition_variable wake_;
	bool stopping_ = false, queued_ = false, result_ready_ = false;
	Job job_;
	Result result_;
	std::thread worker_;
};

struct Readback {
	gs_stagesurf_t *stage = nullptr;
	std::unique_ptr<key::ReadbackFence> fence;
	key::Crop crop;
	key::Rgb key;
	uint64_t generation = 0, frame = 0;
	bool pending = false, detect = true, tune = false;
};

class SmartKey {
public:
	SmartKey(obs_data_t *settings, obs_source_t *source) : source_(source)
	{
		update(settings);
		obs_enter_graphics();
		ready_ = effect_.load();
		const uint8_t blank[4] = {0, 0, 0, 0};
		const uint8_t *planes[] = {blank};
		effect_.stand_in = gs_texture_create(1, 1, GS_RGBA, 1, planes, 0);
		input_ = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
		thumbnail_ = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
		background_ = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
		for (auto &texture : scratch_)
			texture = gs_texrender_create(GS_R16F, GS_ZS_NONE);
		for (auto &texture : plates_)
			texture = gs_texrender_create(GS_RGBA16F, GS_ZS_NONE);
		for (auto &texture : plate_work_)
			texture = gs_texrender_create(GS_RGBA16F, GS_ZS_NONE);
		if (ready_)
			matte_ = std::make_unique<ChromaMatte>(effect_);
		for (auto &slot : readbacks_) {
			slot.stage = gs_stagesurface_create(kSampleWidth, kSampleHeight, GS_RGBA);
			slot.fence = std::make_unique<key::ReadbackFence>();
			if (slot.stage && slot.fence->supported())
				auto_available_ = true;
		}
		ready_ = ready_ && effect_.stand_in && input_ && thumbnail_ && background_ && scratch_[0] &&
			 scratch_[1] && plates_[0] && plates_[1] && plate_work_[0] && plate_work_[1];
		obs_leave_graphics();
		try {
			detector_ = std::make_unique<Detector>();
		} catch (const std::system_error &error) {
			auto_available_ = false;
			obs_log(LOG_WARNING, "Smart Key: automatic detection unavailable: %s", error.what());
		}
		if (!auto_available_)
			obs_log(LOG_WARNING, "Smart Key: asynchronous sampling unavailable; use the manual key colour");
		phase_ = stagger_phase(source_, 12);
		proc_handler_add(
			obs_source_get_proc_handler(source_), "void smart_key_detect()",
			[](void *data, calldata_t *) { static_cast<SmartKey *>(data)->request_detection(); }, this);
		proc_handler_add(
			obs_source_get_proc_handler(source_),
			"void smart_key_probe(out bool ready, out bool detected, out float confidence, out int key_color, "
			"out int issued, out int completed, out int pending, out int skipped, out int rejected, out int plates, "
			"out bool tuned, out float similarity, out float luma_tolerance, out float luma_softness, out int status, "
			"out int tune_status)",
			[](void *data, calldata_t *call) { static_cast<SmartKey *>(data)->probe(call); }, this);
		proc_handler_add(
			obs_source_get_proc_handler(source_),
			"void smart_key_person_probe(out int status, out int runs, out float ms, out int masks)",
			[](void *data, calldata_t *call) {
				auto *self = static_cast<SmartKey *>(data);
				calldata_set_int(call, "status", int(self->person_status_.load()));
				calldata_set_int(call, "runs", self->person_runs_.load());
				calldata_set_float(call, "ms", self->person_ms_.load());
				calldata_set_int(call, "masks", self->person_masks_.load());
			},
			this);
	}

	~SmartKey()
	{
		detector_.reset();
		segmenter_.reset();
		set_background(nullptr);
		obs_enter_graphics();
		for (auto &slot : readbacks_) {
			slot.fence.reset();
			gs_stagesurface_destroy(slot.stage);
		}
		matte_.reset();
		for (auto &slot : person_reads_) {
			slot.fence.reset();
			gs_stagesurface_destroy(slot.stage);
		}
		gs_texture_destroy(person_mask_);
		gs_texrender_destroy(person_guide_);
		gs_texrender_destroy(person_out_);
		gs_effect_destroy(person_effect_.effect);
		for (auto *texture : scratch_)
			gs_texrender_destroy(texture);
		for (auto *texture : plates_)
			gs_texrender_destroy(texture);
		for (auto *texture : plate_work_)
			gs_texrender_destroy(texture);
		gs_texrender_destroy(background_);
		gs_texrender_destroy(thumbnail_);
		gs_texrender_destroy(input_);
		gs_texture_destroy(effect_.stand_in);
		gs_effect_destroy(effect_.effect);
		obs_leave_graphics();
	}

	void update(obs_data_t *settings)
	{
		auto s = std::make_shared<Settings>();
		s->mode = obs_data_get_int(settings, "color_mode") == 1 ? ColorMode::Manual : ColorMode::Automatic;
		s->by = obs_data_get_int(settings, "key_by") == int(KeyBy::Person) ? KeyBy::Person : KeyBy::Colour;
		s->person_rate = number(settings, "person_rate", 15.0f, 2.0f, 30.0f);
		s->edge_detail = number(settings, "edge_detail", 50.0f, 0.0f, 100.0f) * 0.01f;
		s->manual_color = uint32_t(obs_data_get_int(settings, "key_color")) | 0xff000000u;
		s->math.key = unpack(s->manual_color);
		s->math.similarity = number(settings, "similarity", 10.0f, 0.0f, 100.0f) * 0.01f;
		s->math.smoothness = number(settings, "smoothness", 8.0f, 0.0f, 100.0f) * 0.01f;
		s->math.luma_tolerance = number(settings, "luma_tolerance", 100.0f, 0.0f, 100.0f) * 0.01f;
		s->math.luma_softness = s->math.smoothness;
		s->math.custom_spill = obs_data_get_int(settings, "spill_color_mode") == int(SpillColor::Custom);
		s->math.spill_key = unpack(uint32_t(obs_data_get_int(settings, "spill_color")));
		s->math.replace_spill = obs_data_get_int(settings, "spill_replace") == int(SpillReplace::Custom);
		s->math.replace = unpack(uint32_t(obs_data_get_int(settings, "spill_replace_color")));
		s->auto_tune = obs_data_get_bool(settings, "auto_tune");
		s->invert = obs_data_get_bool(settings, "invert_matte");
		s->clean = number(settings, "clean", 4.0f, 0.0f, 20.0f);
		s->math.spill = number(settings, "spill_strength", 65.0f, 0.0f, 100.0f) * 0.01f;
		s->math.gamma = number(settings, "matte_gamma", 1.0f, 0.1f, 4.0f);
		s->math.contrast = number(settings, "matte_contrast", 1.0f, 0.1f, 4.0f);
		s->crop = {number(settings, "crop_left", 0.0f, 0.0f, 100.0f) * 0.01f,
			   number(settings, "crop_right", 0.0f, 0.0f, 100.0f) * 0.01f,
			   number(settings, "crop_top", 0.0f, 0.0f, 100.0f) * 0.01f,
			   number(settings, "crop_bottom", 0.0f, 0.0f, 100.0f) * 0.01f};
		s->continuous = obs_data_get_bool(settings, "continuous");
		s->even_light = obs_data_get_bool(settings, "even_light");
		s->choke = number(settings, "choke", 0.0f, -4.0f, 4.0f);
		s->feather = number(settings, "feather", 1.0f, 0.0f, 4.0f);
		s->wrap = number(settings, "light_wrap", 0.0f, 0.0f, 100.0f) * 0.01f;
		s->sample_every = int(std::clamp(obs_data_get_int(settings, "sample_every"), 6LL, 120LL));
		s->view = ViewMode(std::clamp(obs_data_get_int(settings, "view_mode"), 0LL, 3LL));
		s->background = obs_data_get_string(settings, "background_source");
		const auto previous = config();
		// Tuning switched off from anywhere (the window, a key, a script):
		// the sliders start from what was tuned, so the matte does not jump.
		if (previous && previous->auto_tune && !s->auto_tune &&
		    obs_data_has_user_value(settings, "tuned_similarity")) {
			s->math.similarity = number(settings, "tuned_similarity", 0.10f, 0.0f, 1.0f);
			s->math.smoothness = number(settings, "tuned_smoothness", 0.08f, 0.0f, 1.0f);
			s->math.luma_tolerance = number(settings, "tuned_luma", 1.0f, 0.0f, 1.0f);
			s->math.luma_softness = s->math.smoothness;
			obs_data_set_double(settings, "similarity", double(s->math.similarity) * 100.0);
			obs_data_set_double(settings, "smoothness", double(s->math.smoothness) * 100.0);
			obs_data_set_double(settings, "luma_tolerance", double(s->math.luma_tolerance) * 100.0);
			obs_data_set_bool(settings, "auto_tune_was", false);
		}
		const bool changed = !previous || s->mode != previous->mode || s->auto_tune != previous->auto_tune ||
				     s->manual_color != previous->manual_color || s->crop.left != previous->crop.left ||
				     s->crop.right != previous->crop.right || s->crop.top != previous->crop.top ||
				     s->crop.bottom != previous->crop.bottom;
		s->revision = changed ? ++config_revision_ : previous->revision;
		// Resume with the last confident auto colour, then reacquire from live input.
		if (!previous && s->mode == ColorMode::Automatic && obs_data_has_user_value(settings, "detected_color"))
			s->math.key = unpack(uint32_t(obs_data_get_int(settings, "detected_color")));
		// Resume with the last tuning too, so a reload does not flash the
		// untuned key while the first sample is on its way.
		if (!previous && obs_data_has_user_value(settings, "tuned_similarity")) {
			key::Tuning saved;
			saved.similarity = number(settings, "tuned_similarity", 0.10f, 0.0f, 1.0f);
			saved.smoothness = number(settings, "tuned_smoothness", 0.08f, 0.0f, 1.0f);
			saved.luma_tolerance = number(settings, "tuned_luma", 1.0f, 0.0f, 1.0f);
			saved.luma_softness = number(settings, "tuned_luma_soft", 0.08f, 0.0f, 1.0f);
			saved.valid = true;
			tuning_ = tuning_target_ = saved;
		}
		std::atomic_store(&settings_, std::shared_ptr<const Settings>(std::move(s)));
	}

	void tick(float seconds)
	{
		++frame_;
		tick_seconds_ = seconds;
		const auto s = config();
		synchronize(*s);
		Detector::Result result;
		if (detector_ && detector_->take(result)) {
			if (result.generation == generation_) {
				++looked_;
				if (result.detecting && !result.detection.valid)
					++no_screen_;
				if (!result.tuning.valid && (!result.detecting || result.detection.valid))
					++tune_missed_;
			}
			const bool locked = !forced_ && temporal_.detected() &&
					    (s->mode == ColorMode::Manual || !s->continuous);
			bool used = false;
			if (result.generation != generation_) {
				++rejected_;
			} else if (!result.detecting) {
				used = true;
			} else if (locked || !temporal_.observe(result.detection, forced_)) {
				++rejected_;
			} else {
				used = true;
				++completed_;
				confidence_ = result.detection.confidence;
				detected_ = true;
				weak_ = key::key_reach(result.detection.color) < key::kWeakReach;
				const bool manual_request = forced_ && s->mode == ColorMode::Manual;
				forced_ = false;
				obs_data_t *saved = obs_source_get_settings(source_);
				obs_data_set_int(saved, "detected_color", pack(result.detection.color));
				if (manual_request) {
					manual_commit_color_ = pack(result.detection.color);
					obs_data_set_int(saved, "key_color", manual_commit_color_);
					obs_source_update(source_, saved);
				}
				obs_data_release(saved);
				if (!s->continuous || manual_request)
					obs_source_update_properties(source_);
			}
			if (used && result.tuning.valid && s->auto_tune)
				take_tuning(result.tuning);
		}
		advance_tuning(seconds);
		person_tick(*s, seconds);
		active_color_ = pack(temporal_.advance(seconds));
		report(*s, seconds);
		const bool use_background = s->wrap > 0.0f && s->view == ViewMode::Final &&
					    obs_source_enabled(source_) && !s->background.empty();
		if (use_background) {
			if (background_id_ != s->background || --background_countdown_ <= 0) {
				background_countdown_ = 30;
				background_id_ = s->background;
				obs_source_t *candidate = obs_get_source_by_uuid(s->background.c_str());
				set_background(safe_background(candidate) ? candidate : nullptr);
				obs_source_release(candidate);
			}
		} else {
			set_background(nullptr);
			background_id_.clear();
		}
		obs_source_t *parent = obs_filter_get_parent(source_);
		background_activity(use_background && parent && obs_source_showing(parent),
				    use_background && parent && obs_source_active(parent));
	}

	void request_detection() { ++requests_; }
	obs_source_t *source() const { return source_; }
	bool ready() const { return ready_; }
	bool detected() const { return detected_; }
	bool auto_available() const { return auto_available_; }
	bool tuned() const { return tuned_; }
	bool automatic() const { return config()->mode == ColorMode::Automatic; }

	void render()
	{
		// A background reference can change while its scene is being edited.
		// The tree check below is primary; this prevents last-moment reentry too.
		if (drawing_)
			return;
		obs_source_t *target = obs_filter_get_target(source_);
		const uint32_t w = target ? obs_source_get_base_width(target) : 0;
		const uint32_t h = target ? obs_source_get_base_height(target) : 0;
		if (!ready_ || !w || !h || !obs_filter_get_parent(source_)) {
			skip_filter_input(source_);
			return;
		}
		struct Drawing {
			bool &value;
			explicit Drawing(bool &flag) : value(flag) { value = true; }
			~Drawing() { value = false; }
		} drawing(drawing_);
		const auto s = config();
		synchronize(*s);
		if (width_ != w || height_ != h) {
			// The thumbnail is the whole picture whatever its size, so a
			// sample in flight stays good. A source whose size changes now and
			// then (a filter before this one gliding, a capture changing mode)
			// must not throw every sample away: only the screen map restarts.
			width_ = w;
			height_ = h;
			plate_valid_ = false;
			++person_generation_;
		}
		// Never cache this across draws: Standby/Morph may supply a different
		// image through the very same filter twice within one OBS video frame.
		key::KeySettings math = s->math;
		math.key = temporal_.color();
		// A person has no key colour: nothing to take out of the edges.
		if (s->by == KeyBy::Person)
			math.spill = 0.0f;
		if (s->auto_tune && tuning_.valid) {
			math.similarity = tuning_.similarity;
			math.smoothness = tuning_.smoothness;
			math.luma_tolerance = tuning_.luma_tolerance;
			math.luma_softness = tuning_.luma_softness;
		}
		gs_texture_t *input = nullptr, *alpha = nullptr, *background = nullptr;
		{
			RawDrawing raw;
			{
				// Scenes switch to linear drawing per item. Use that same contract
				// for every source and decode/unpremultiply in the effect before
				// computing non-linear chroma; encoded RGB / alpha is incorrect.
				SourceDrawing capture;
				if (draw_filter_input(source_, input_, w, h))
					input = gs_texrender_get_texture(input_);
			}
			if (input && s->by == KeyBy::Person) {
				alpha = person_matte(input, w, h, *s);
			} else if (input) {
				sample(input, *s);
				gs_texture_t *plate = s->even_light ? update_plate(input, *s, math) : nullptr;
				if (!s->even_light)
					plate_valid_ = false;
				effect_.plate_texture = plate;
				effect_.plate_enabled = plate != nullptr;
				alpha = matte_->render({input, w, h, math});
			}
			// Each pass writes the scratch texture the one before did not.
			int into = 0;
			const auto pass = [&](float x, float y, const char *technique) {
				if (alpha) {
					alpha = edge_pass(scratch_[into], alpha, w, h, *s, x, y, technique);
					into ^= 1;
				}
			};
			if (s->clean > 0.0001f)
				pass(0.0f, 0.0f, "Clean");
			if (std::abs(s->choke) > 0.0001f) {
				pass(1.0f, 0.0f, "Morphology");
				pass(0.0f, 1.0f, "Morphology");
			}
			if (s->feather > 0.0001f)
				pass(1.0f, 0.0f, "Feather");
			if (alpha && s->wrap > 0.0f && s->view == ViewMode::Final)
				background = draw_background();
		}
		if (!alpha) {
			skip_filter_input(source_);
			return;
		}
		compose(input, alpha, background, w, h, *s, math);
	}

private:
	std::shared_ptr<const Settings> config() const { return std::atomic_load(&settings_); }

	void synchronize(const Settings &s)
	{
		if (seen_revision_ != s.revision) {
			const bool own_manual = manual_commit_color_ && s.mode == ColorMode::Manual &&
						s.manual_color == manual_commit_color_;
			const bool keep_auto = seen_revision_ && previous_mode_ == ColorMode::Automatic &&
					       s.mode == ColorMode::Automatic && previous_color_ == s.manual_color;
			const key::Rgb fallback = keep_auto ? temporal_.color() : s.math.key;
			seen_revision_ = s.revision;
			previous_mode_ = s.mode;
			previous_color_ = s.manual_color;
			manual_commit_color_ = 0;
			++generation_;
			temporal_.reset(fallback);
			if (own_manual)
				temporal_.observe({fallback, confidence_.load(), true}, true);
			detected_ = own_manual;
			if (!own_manual)
				confidence_ = 0.0f;
			forced_ = false;
			tuned_ = false;
			reset_report();
			active_color_ = pack(fallback);
		}
		const uint64_t request = requests_.load();
		if (seen_request_ != request) {
			seen_request_ = request;
			++generation_;
			forced_ = true;
			detected_ = false;
			tuned_ = false;
			reset_report();
		}
	}

	void take_tuning(const key::Tuning &t)
	{
		const bool first = !tuned_;
		tuning_target_ = t;
		if (first || !tuning_.valid)
			tuning_ = t;
		tuned_ = true;
		held_back_ = t.held_back;
		obs_data_t *saved = obs_source_get_settings(source_);
		obs_data_set_double(saved, "tuned_similarity", t.similarity);
		obs_data_set_double(saved, "tuned_smoothness", t.smoothness);
		obs_data_set_double(saved, "tuned_luma", t.luma_tolerance);
		obs_data_set_double(saved, "tuned_luma_soft", t.luma_softness);
		obs_data_release(saved);
		if (first)
			obs_source_update_properties(source_);
	}

	void advance_tuning(float seconds)
	{
		if (!tuning_target_.valid || !tuning_.valid || !std::isfinite(seconds) || seconds <= 0.0f)
			return;
		const float weight = -std::expm1(-std::min(seconds, 0.25f) / kTuneFollowSeconds);
		const auto follow = [weight](float &value, float target) {
			value += (target - value) * weight;
		};
		follow(tuning_.similarity, tuning_target_.similarity);
		follow(tuning_.smoothness, tuning_target_.smoothness);
		follow(tuning_.luma_tolerance, tuning_target_.luma_tolerance);
		follow(tuning_.luma_softness, tuning_target_.luma_softness);
	}

	void reset_report()
	{
		looked_ = 0;
		no_screen_ = 0;
		tune_missed_ = 0;
		weak_ = false;
		held_back_ = false;
		waited_ = 0.0f;
		said_waiting_ = false;
	}

	// The window's two status lines follow what the filter finds, and when no
	// screen colour has been found for a while the log says why, once.
	void report(const Settings &s, float seconds)
	{
		const Status status = current_status(s);
		const TuneStatus tune = current_tune_status(s);
		since_refresh_ += std::isfinite(seconds) ? std::max(seconds, 0.0f) : 0.0f;
		const PersonStatus person = person_status_;
		if ((status != status_.load() || tune != tune_status_.load() || person != person_shown_) &&
		    since_refresh_ >= 0.5f) {
			status_ = status;
			tune_status_ = tune;
			person_shown_ = person;
			since_refresh_ = 0.0f;
			obs_source_update_properties(source_);
		}
		const bool waiting = s.by == KeyBy::Colour && s.mode == ColorMode::Automatic && !detected_ &&
				     issued_ > 0;
		waited_ = waiting ? waited_ + std::max(seconds, 0.0f) : 0.0f;
		if (waiting && waited_ >= 10.0f && !said_waiting_) {
			said_waiting_ = true;
			obs_log(LOG_INFO,
				"Smart Key '%s': no screen colour found after %.0f s (samples taken %lld, looked at %lld, "
				"no single colour round the edges %lld, discarded %lld, skipped %lld, in flight %lld)",
				obs_source_get_name(source_), double(waited_), issued_.load(), looked_.load(),
				no_screen_.load(), rejected_.load(), skipped_.load(), pending_.load());
		}
	}

	Status current_status(const Settings &s) const
	{
		if (!ready_)
			return Status::Unavailable;
		if (!auto_available_)
			return Status::NoSampling;
		if (detected_)
			return weak_ ? Status::Weak : Status::Ready;
		if (s.mode == ColorMode::Manual && !forced_)
			return Status::Manual;
		return no_screen_ >= 2 ? Status::NoScreen : Status::Waiting;
	}

	TuneStatus current_tune_status(const Settings &s) const
	{
		if (!s.auto_tune)
			return TuneStatus::Off;
		if (tuned_)
			return held_back_ ? TuneStatus::HeldBack : TuneStatus::Ready;
		return tune_missed_ >= 2 ? TuneStatus::NotFound : TuneStatus::Waiting;
	}

public:
	Status status() const { return status_; }
	PersonStatus person_status() const { return person_status_; }
	TuneStatus tune_status() const { return tune_status_; }

private:
	// Key by: Person. The worker is made when a filter first keys by person
	// and let go of when it no longer does; the model loads on its thread.
	void person_tick(const Settings &s, float seconds)
	{
		if (s.by != KeyBy::Person) {
			if (segmenter_) {
				segmenter_.reset();
				person_has_mask_ = false;
			}
			person_failed_ = false;
			person_status_ = PersonStatus::Off;
			return;
		}
		if (std::isfinite(seconds) && seconds > 0.0f)
			person_clock_ = std::min(person_clock_ + seconds, 1.0f);
		if (!segmenter_ && !person_failed_) {
			char *path = obs_module_file("models/person-segmenter.skm");
			if (!path) {
				person_failed_ = true;
				obs_log(LOG_WARNING, "Smart Key '%s': the person model is missing",
					obs_source_get_name(source_));
			} else {
				try {
					segmenter_ = std::make_unique<person::Segmenter>(path);
					++person_generation_;
				} catch (const std::system_error &error) {
					person_failed_ = true;
					obs_log(LOG_WARNING, "Smart Key '%s': cannot key by person: %s",
						obs_source_get_name(source_), error.what());
				}
			}
			bfree(path);
		}
		if (segmenter_ && segmenter_->state() == person::Segmenter::State::Failed && !person_failed_) {
			person_failed_ = true;
			obs_log(LOG_WARNING, "Smart Key '%s': cannot key by person: %s", obs_source_get_name(source_),
				segmenter_->error().c_str());
		}
		if (segmenter_) {
			person_runs_ = segmenter_->runs();
			person_ms_ = float(segmenter_->last_ms());
		}
		PersonStatus status = PersonStatus::Waiting;
		if (person_failed_ || person_effect_failed_)
			status = PersonStatus::Failed;
		else if (!segmenter_ || segmenter_->state() == person::Segmenter::State::Loading)
			status = PersonStatus::Loading;
		else if (person_has_mask_)
			status = PersonStatus::Ready;
		person_status_ = status;
	}

	bool person_resources()
	{
		if (person_effect_.effect)
			return true;
		if (person_effect_failed_)
			return false;
		person_effect_failed_ = !person_effect_.load();
		person_guide_ = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
		person_out_ = gs_texrender_create(GS_R16F, GS_ZS_NONE);
		std::vector<uint8_t> solid(person::kPixels, 255);
		const uint8_t *planes[] = {solid.data()};
		person_mask_ = gs_texture_create(person::kSize, person::kSize, GS_R8, 1, planes, GS_DYNAMIC);
		for (auto &slot : person_reads_) {
			slot.stage = gs_stagesurface_create(person::kSize, person::kSize, GS_RGBA);
			slot.fence = std::make_unique<key::ReadbackFence>();
		}
		if (!person_guide_ || !person_out_ || !person_mask_)
			person_effect_failed_ = true;
		if (person_effect_failed_) {
			gs_effect_destroy(person_effect_.effect);
			person_effect_.effect = nullptr;
		}
		return !person_effect_failed_;
	}

	// The 256 x 256 picture the model looks at is made at every draw (it also
	// guides the mask's edges); a copy goes to the worker as often as asked,
	// read back without waiting, as the colour samples are.
	gs_texture_t *person_matte(gs_texture_t *input, uint32_t w, uint32_t h, const Settings &s)
	{
		if (!person_resources())
			return nullptr;
		if (!begin_pass(person_guide_, person::kSize, person::kSize))
			return nullptr;
		gs_effect_set_texture_srgb(effect_.image, input);
		effect_.direction(person::kSize, person::kSize, 0.0f, 0.0f);
		gs_texture_t *guide = end_pass(person_guide_, effect_, input, person::kSize, person::kSize, "Sample");
		if (!guide)
			return nullptr;
		person_poll();
		if (segmenter_ && segmenter_->state() == person::Segmenter::State::Ready &&
		    person_clock_ >= 1.0f / s.person_rate && person_submitted_ != frame_) {
			for (auto &slot : person_reads_) {
				if (slot.pending || !slot.stage || !slot.fence || !slot.fence->supported())
					continue;
				gs_stage_texture(slot.stage, guide);
				if (slot.fence->insert()) {
					slot.pending = true;
					slot.generation = person_generation_;
					slot.frame = frame_;
					person_clock_ = 0.0f;
					person_submitted_ = frame_;
				}
				break;
			}
		}
		if (!person_has_mask_ || !begin_pass(person_out_, w, h))
			return nullptr;
		gs_effect_set_texture_srgb(person_effect_.image, input);
		gs_effect_set_texture(person_effect_.mask, person_mask_);
		gs_effect_set_texture(person_effect_.guide, guide);
		vec2 texel;
		vec2_set(&texel, 1.0f / float(person::kSize), 1.0f / float(person::kSize));
		gs_effect_set_vec2(person_effect_.texel, &texel);
		gs_effect_set_float(person_effect_.detail, s.edge_detail);
		while (gs_effect_loop(person_effect_.effect, "Person"))
			gs_draw_sprite(input, 0, w, h);
		gs_blend_state_pop();
		gs_texrender_end(person_out_);
		return gs_texrender_get_texture(person_out_);
	}

	void person_poll()
	{
		if (person_polled_ == frame_)
			return;
		person_polled_ = frame_;
		for (auto &slot : person_reads_) {
			if (!slot.pending)
				continue;
			const auto state = slot.fence->poll();
			if (state == key::ReadbackFence::State::Pending || slot.frame == frame_)
				continue;
			if (state == key::ReadbackFence::State::Ready && slot.generation == person_generation_ &&
			    segmenter_) {
				uint8_t *data = nullptr;
				uint32_t stride = 0;
				if (gs_stagesurface_map(slot.stage, &data, &stride)) {
					if (data && stride >= person::kSize * 4)
						segmenter_->submit(data, stride, slot.generation);
					gs_stagesurface_unmap(slot.stage);
				}
			}
			slot.fence->reset();
			slot.pending = false;
		}
		uint64_t generation = 0;
		if (segmenter_ && segmenter_->take(person_result_, generation) && generation == person_generation_) {
			gs_texture_set_image(person_mask_, person_result_.data(), person::kSize, false);
			person_has_mask_ = true;
			++person_masks_;
		}
	}

	void poll_readbacks()
	{
		if (last_polled_ == frame_)
			return;
		last_polled_ = frame_;
		long long pending = 0;
		for (auto &slot : readbacks_) {
			if (!slot.pending)
				continue;
			const auto state = slot.fence->poll();
			// Always separate submission from mapping by at least one tick.
			if (state == key::ReadbackFence::State::Pending || slot.frame == frame_) {
				++pending;
				continue;
			}
			if (state == key::ReadbackFence::State::Ready && slot.generation == generation_) {
				uint8_t *data = nullptr;
				uint32_t stride = 0;
				if (gs_stagesurface_map(slot.stage, &data, &stride)) {
					if (!data || stride < kSampleWidth * 4 || !detector_ ||
					    !detector_->submit(data, stride, slot.crop, slot.generation, slot.key,
							       slot.detect, slot.tune))
						++skipped_;
					gs_stagesurface_unmap(slot.stage);
				} else {
					++rejected_;
				}
			} else {
				++rejected_;
			}
			slot.fence->reset();
			slot.pending = false;
		}
		pending_ = pending;
	}

	void sample(gs_texture_t *input, const Settings &s)
	{
		poll_readbacks();
		const bool wants_detection =
			forced_ || (s.mode == ColorMode::Automatic && (!temporal_.detected() || s.continuous));
		// Tuning wants one measurement per key colour, then follows the screen
		// as often as the colour does.
		const bool wants_tuning = s.auto_tune && (!tuned_ || (s.mode == ColorMode::Automatic && s.continuous));
		const bool wants_sample = wants_detection || wants_tuning;
		if (!wants_sample || !detector_ || last_submitted_ == frame_)
			return;
		// A source need not draw on every OBS tick. An exact modulo slot can
		// be missed forever when its render cadence aliases the sample period.
		// Stagger the first sample, then accept the first draw after N ticks.
		if (last_submitted_ == UINT64_MAX ? frame_ < uint64_t(phase_)
						  : frame_ - last_submitted_ < uint64_t(s.sample_every))
			return;
		last_submitted_ = frame_;
		Readback *available = nullptr;
		for (auto &slot : readbacks_)
			if (!slot.pending && slot.stage && slot.fence->supported()) {
				available = &slot;
				break;
			}
		if (!available) {
			const bool supported =
				std::any_of(readbacks_.begin(), readbacks_.end(),
					    [](const Readback &slot) { return slot.stage && slot.fence->supported(); });
			auto_available_ = supported;
		}
		if (!available || !begin_pass(thumbnail_, kSampleWidth, kSampleHeight)) {
			++skipped_;
			return;
		}
		gs_effect_set_texture_srgb(effect_.image, input);
		effect_.direction(kSampleWidth, kSampleHeight, 0.0f, 0.0f);
		gs_texture_t *thumbnail = end_pass(thumbnail_, effect_, input, kSampleWidth, kSampleHeight, "Sample");
		if (!thumbnail)
			return;
		gs_stage_texture(available->stage, thumbnail);
		if (!available->fence->insert()) {
			++rejected_;
			return;
		}
		available->pending = true;
		available->generation = generation_;
		available->frame = frame_;
		available->crop = s.crop;
		available->key = temporal_.color();
		available->detect = wants_detection;
		available->tune = s.auto_tune;
		++pending_;
		++issued_;
	}

	// The screen colour map, made once per OBS frame (Standby and Morph can draw
	// one filter twice a frame; both draws use the same map). Gathered from the
	// pixels that are clearly screen, judged against the map before so a screen
	// whose colour drifts across it is learnt outward, filled in under the
	// subject from round it, then followed over time. Made afresh when the key
	// colour, the size or the settings change.
	gs_texture_t *update_plate(gs_texture_t *input, const Settings &s, const key::KeySettings &math)
	{
		if (plate_frame_ == frame_ && plate_valid_)
			return gs_texrender_get_texture(plates_[plate_current_]);
		const float moved = std::abs(math.key.r - plate_key_.r) + std::abs(math.key.g - plate_key_.g) +
				    std::abs(math.key.b - plate_key_.b);
		if (plate_generation_ != generation_ || plate_revision_ != s.revision || moved > 0.15f)
			plate_valid_ = false;
		gs_texture_t *before = plate_valid_ ? gs_texrender_get_texture(plates_[plate_current_]) : nullptr;
		vec2 cell;
		vec2_set(&cell, 1.0f / float(kPlateWidth), 1.0f / float(kPlateHeight));

		if (!begin_pass(plate_work_[0], kPlateWidth, kPlateHeight))
			return nullptr;
		gs_effect_set_texture_srgb(effect_.image, input);
		effect_.plate_texture = before;
		effect_.plate_enabled = before != nullptr;
		effect_.color(math);
		gs_effect_set_vec2(effect_.cell, &cell);
		gs_texture_t *plate = end_pass(plate_work_[0], effect_, input, kPlateWidth, kPlateHeight, "Gather");

		effect_.plate_enabled = false;
		int into = 1;
		for (float step : {1.0f, 2.0f, 4.0f, 8.0f}) {
			if (!plate || !begin_pass(plate_work_[into], kPlateWidth, kPlateHeight))
				return nullptr;
			gs_effect_set_texture(effect_.image, plate);
			effect_.plate_texture = plate;
			effect_.color(math);
			effect_.direction(kPlateWidth, kPlateHeight, 0.0f, 0.0f);
			gs_effect_set_float(effect_.choke, step);
			plate = end_pass(plate_work_[into], effect_, plate, kPlateWidth, kPlateHeight, "Fill");
			into ^= 1;
		}

		const int next = plate_current_ ^ 1;
		if (!plate || !begin_pass(plates_[next], kPlateWidth, kPlateHeight))
			return nullptr;
		const float seconds = std::clamp(tick_seconds_, 0.0f, 0.25f);
		const float rate = before ? 1.0f - std::exp(-seconds / kPlateFollowSeconds) : 1.0f;
		gs_effect_set_texture(effect_.image, plate);
		effect_.plate_texture = before ? before : plate;
		effect_.color(math);
		gs_effect_set_float(effect_.mix_rate, rate);
		gs_texture_t *followed = end_pass(plates_[next], effect_, plate, kPlateWidth, kPlateHeight, "Follow");
		if (!followed)
			return nullptr;
		plate_current_ = next;
		plate_frame_ = frame_;
		plate_generation_ = generation_;
		plate_revision_ = s.revision;
		plate_key_ = math.key;
		plate_valid_ = true;
		++plates_made_;
		return followed;
	}

	gs_texture_t *edge_pass(gs_texrender_t *into, gs_texture_t *input, uint32_t w, uint32_t h, const Settings &s,
				float x, float y, const char *technique)
	{
		if (!begin_pass(into, w, h))
			return nullptr;
		gs_effect_set_texture(effect_.image, input);
		effect_.direction(w, h, x, y);
		gs_effect_set_float(effect_.choke, s.choke);
		gs_effect_set_float(effect_.feather, s.feather);
		gs_effect_set_float(effect_.clean, s.clean);
		return end_pass(into, effect_, input, w, h, technique);
	}

	bool safe_background(obs_source_t *candidate) const
	{
		obs_source_t *parent = obs_filter_get_parent(source_);
		if (!candidate || candidate == source_ || candidate == parent || obs_source_removed(candidate) ||
		    has_smart_key(candidate))
			return false;
		struct Check {
			obs_source_t *filter;
			obs_source_t *parent;
			bool recursive = false;
		} check{source_, parent};
		obs_source_enum_full_tree(
			candidate,
			[](obs_source_t *, obs_source_t *child, void *data) {
				auto &c = *static_cast<Check *>(data);
				if (child == c.parent || child == c.filter || has_smart_key(child))
					c.recursive = true;
			},
			&check);
		return !check.recursive;
	}

	static bool has_smart_key(obs_source_t *source)
	{
		bool found = false;
		obs_source_enum_filters(
			source,
			[](obs_source_t *, obs_source_t *filter, void *data) {
				if (std::strcmp(obs_source_get_id(filter), kSmartKeyId) == 0)
					*static_cast<bool *>(data) = true;
			},
			&found);
		return found;
	}

	void set_background(obs_source_t *candidate)
	{
		if (obs_weak_source_references_source(background_source_, candidate))
			return;
		background_activity(false, false);
		obs_weak_source_release(background_source_);
		background_source_ = nullptr;
		if (safe_background(candidate))
			background_source_ = obs_source_get_weak_source(candidate);
	}

	void background_activity(bool showing, bool active)
	{
		// A filter's show_refs is zero even when its parent is displayed, so
		// add_active_child alone cannot keep a hidden video/media source running.
		// Balance our own auxiliary/main-view references; keep only weak ownership.
		obs_source_t *source = obs_weak_source_get_source(background_source_);
		if (source) {
			if (showing && !background_showing_)
				obs_source_inc_showing(source);
			if (active && !background_active_)
				obs_source_inc_active(source);
			if (!active && background_active_)
				obs_source_dec_active(source);
			if (!showing && background_showing_)
				obs_source_dec_showing(source);
			obs_source_release(source);
		}
		background_showing_ = source && showing;
		background_active_ = source && active;
	}

	gs_texture_t *draw_background()
	{
		SourceDrawing capture;
		obs_source_t *source = obs_weak_source_get_source(background_source_);
		if (!safe_background(source)) {
			obs_source_release(source);
			return nullptr;
		}
		const uint32_t w = obs_source_get_width(source), h = obs_source_get_height(source);
		gs_texture_t *result = nullptr;
		// A tiny background capture provides the low-frequency edge colour.
		// Its normalized coordinates intentionally match the filtered source.
		if (w && h && begin_pass(background_, kSampleWidth, kSampleHeight)) {
			vec4 clear;
			vec4_zero(&clear);
			gs_clear(GS_CLEAR_COLOR, &clear, 0.0f, 0);
			gs_ortho(0.0f, float(w), 0.0f, float(h), -100.0f, 100.0f);
			gs_blend_function_separate(GS_BLEND_SRCALPHA, GS_BLEND_INVSRCALPHA, GS_BLEND_ONE,
						   GS_BLEND_INVSRCALPHA);
			obs_source_video_render(source);
			gs_blend_state_pop();
			gs_texrender_end(background_);
			result = gs_texrender_get_texture(background_);
		}
		obs_source_release(source);
		return result;
	}

	void compose(gs_texture_t *input, gs_texture_t *alpha, gs_texture_t *background, uint32_t w, uint32_t h,
		     const Settings &s, const key::KeySettings &math)
	{
		const bool linear = gs_get_linear_srgb(), previous = gs_framebuffer_srgb_enabled();
		gs_enable_framebuffer_srgb(linear);
		gs_blend_state_push();
		gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
		gs_effect_set_texture_srgb(effect_.image, input);
		gs_effect_set_texture(effect_.matte, alpha);
		gs_effect_set_texture_srgb(effect_.background, background ? background : input);
		effect_.color(math);
		effect_.direction(w, h, 0.0f, 1.0f);
		gs_effect_set_float(effect_.feather, s.feather);
		vec2 curve;
		vec2_set(&curve, math.gamma, math.contrast);
		gs_effect_set_vec2(effect_.curve, &curve);
		vec4 crop;
		vec4_set(&crop, s.crop.left, s.crop.top, s.crop.right, s.crop.bottom);
		gs_effect_set_vec4(effect_.crop, &crop);
		gs_effect_set_float(effect_.wrap, background ? s.wrap : 0.0f);
		gs_effect_set_int(effect_.view, int(s.view));
		gs_effect_set_float(effect_.invert, s.invert ? 1.0f : 0.0f);
		gs_effect_set_bool(effect_.output_linear, linear);
		while (gs_effect_loop(effect_.effect, "Final"))
			gs_draw_sprite(input, 0, w, h);
		gs_blend_state_pop();
		gs_enable_framebuffer_srgb(previous);
	}

	void probe(calldata_t *call) const
	{
		calldata_set_bool(call, "ready", ready_);
		calldata_set_bool(call, "detected", detected_);
		calldata_set_float(call, "confidence", confidence_);
		calldata_set_int(call, "key_color", active_color_);
		calldata_set_int(call, "issued", issued_);
		calldata_set_int(call, "completed", completed_);
		calldata_set_int(call, "pending", pending_);
		calldata_set_int(call, "skipped", skipped_);
		calldata_set_int(call, "rejected", rejected_);
		calldata_set_int(call, "plates", plates_made_);
		calldata_set_bool(call, "tuned", tuned_);
		calldata_set_float(call, "similarity", tuning_.similarity);
		calldata_set_float(call, "luma_tolerance", tuning_.luma_tolerance);
		calldata_set_float(call, "luma_softness", tuning_.luma_softness);
		calldata_set_int(call, "status", int(status_.load()));
		calldata_set_int(call, "tune_status", int(tune_status_.load()));
	}

	obs_source_t *source_;
	std::shared_ptr<const Settings> settings_;
	std::atomic<uint64_t> config_revision_{0}, requests_{0};
	std::atomic<bool> ready_{false}, detected_{false}, auto_available_{false};
	std::atomic<float> confidence_{0.0f};
	std::atomic<uint32_t> active_color_{0xff00ff00u};
	std::atomic<long long> issued_{0}, completed_{0}, pending_{0}, skipped_{0}, rejected_{0}, plates_made_{0};
	std::atomic<long long> looked_{0}, no_screen_{0}, tune_missed_{0};
	std::atomic<bool> weak_{false}, held_back_{false};
	std::atomic<Status> status_{Status::Waiting};
	std::atomic<TuneStatus> tune_status_{TuneStatus::Waiting};
	float since_refresh_ = 0.0f, waited_ = 0.0f;
	bool said_waiting_ = false;
	Effect effect_;
	std::unique_ptr<key::MatteProvider> matte_;
	std::unique_ptr<Detector> detector_;
	gs_texrender_t *input_ = nullptr, *thumbnail_ = nullptr, *background_ = nullptr;
	std::array<gs_texrender_t *, 2> scratch_{}, plates_{}, plate_work_{};
	std::array<Readback, kReadbackSlots> readbacks_;
	key::TemporalKey temporal_;
	key::Tuning tuning_, tuning_target_;
	std::atomic<bool> tuned_{false};
	uint64_t seen_revision_ = 0, seen_request_ = 0, generation_ = 0, frame_ = 0;
	uint64_t last_polled_ = UINT64_MAX, last_submitted_ = UINT64_MAX;
	uint32_t width_ = 0, height_ = 0;
	uint32_t manual_commit_color_ = 0, previous_color_ = 0xff00ff00u;
	ColorMode previous_mode_ = ColorMode::Automatic;
	int phase_ = 0, background_countdown_ = 0, plate_current_ = 0;
	uint64_t plate_frame_ = UINT64_MAX, plate_generation_ = UINT64_MAX, plate_revision_ = UINT64_MAX;
	key::Rgb plate_key_{};
	float tick_seconds_ = 1.0f / 60.0f;
	bool plate_valid_ = false;
	bool forced_ = false, drawing_ = false;
	bool background_showing_ = false, background_active_ = false;
	obs_weak_source_t *background_source_ = nullptr;
	std::string background_id_;
	// Key by: Person.
	std::unique_ptr<person::Segmenter> segmenter_;
	PersonEffect person_effect_;
	gs_texrender_t *person_guide_ = nullptr, *person_out_ = nullptr;
	gs_texture_t *person_mask_ = nullptr;
	std::array<Readback, 2> person_reads_;
	std::array<uint8_t, person::kPixels> person_result_{};
	uint64_t person_generation_ = 0, person_polled_ = UINT64_MAX, person_submitted_ = UINT64_MAX;
	float person_clock_ = 1.0f;
	bool person_has_mask_ = false, person_failed_ = false, person_effect_failed_ = false;
	std::atomic<PersonStatus> person_status_{PersonStatus::Off};
	PersonStatus person_shown_ = PersonStatus::Off;
	std::atomic<long long> person_runs_{0}, person_masks_{0};
	std::atomic<float> person_ms_{0.0f};
};

void slider(obs_properties_t *props, const char *name, const char *label, double low, double high, double step,
	    const char *suffix = nullptr)
{
	auto *p = obs_properties_add_float_slider(props, name, obs_module_text(label), low, high, step);
	if (suffix)
		obs_property_float_set_suffix(p, suffix);
	set_tip(p, obs_module_text((std::string(label) + ".Tip").c_str()));
}

// What shows depends on two lists at once, so every callback that changes
// one of them lays the whole window out again.
void show_for(obs_properties_t *props, obs_data_t *settings)
{
	const bool person = obs_data_get_int(settings, "key_by") == int(KeyBy::Person);
	const bool automatic = obs_data_get_bool(settings, "auto_tune");
	const auto show = [props](const char *name, bool visible) {
		if (obs_property_t *p = obs_properties_get(props, name))
			obs_property_set_visible(p, visible);
	};
	show("key_group", !person);
	show("person_group", person);
	for (const char *name : {"auto_tune", "even_light"})
		show(name, !person);
	for (const char *name : {"similarity", "smoothness", "luma_tolerance"})
		show(name, !person && !automatic);
	show("tune_status", !person && automatic);
	for (const char *name : {"spill_strength", "spill_color_mode", "spill_replace"})
		show(name, !person);
	show("spill_color", !person && obs_data_get_int(settings, "spill_color_mode") == int(SpillColor::Custom));
	show("spill_replace_color",
	     !person && obs_data_get_int(settings, "spill_replace") == int(SpillReplace::Custom));
}

bool key_by_changed(obs_properties_t *props, obs_property_t *, obs_data_t *settings)
{
	show_for(props, settings);
	return true;
}

bool tune_changed(obs_properties_t *props, obs_property_t *, obs_data_t *settings)
{
	const bool automatic = obs_data_get_bool(settings, "auto_tune");
	// Switched off: start the sliders from what was tuned, so nothing jumps.
	if (!automatic && obs_data_get_bool(settings, "auto_tune_was") &&
	    obs_data_has_user_value(settings, "tuned_similarity")) {
		obs_data_set_double(settings, "similarity", obs_data_get_double(settings, "tuned_similarity") * 100.0);
		obs_data_set_double(settings, "smoothness", obs_data_get_double(settings, "tuned_smoothness") * 100.0);
		obs_data_set_double(settings, "luma_tolerance", obs_data_get_double(settings, "tuned_luma") * 100.0);
	}
	obs_data_set_bool(settings, "auto_tune_was", automatic);
	show_for(props, settings);
	return true;
}

bool spill_changed(obs_properties_t *props, obs_property_t *, obs_data_t *settings)
{
	show_for(props, settings);
	return true;
}

bool mode_changed(obs_properties_t *props, obs_property_t *, obs_data_t *settings)
{
	const bool automatic = obs_data_get_int(settings, "color_mode") != 1;
	obs_property_set_enabled(obs_properties_get(props, "key_color"), !automatic);
	obs_property_set_enabled(obs_properties_get(props, "continuous"), automatic);
	return true;
}

obs_properties_t *get_properties(void *data)
{
	auto *self = static_cast<SmartKey *>(data);
	auto *props = obs_properties_create();
	auto *by = obs_properties_add_list(props, "key_by", obs_module_text("SmartKey.KeyBy"), OBS_COMBO_TYPE_LIST,
					   OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(by, obs_module_text("SmartKey.KeyBy.Colour"), int(KeyBy::Colour));
	obs_property_list_add_int(by, obs_module_text("SmartKey.KeyBy.Person"), int(KeyBy::Person));
	set_tip(by, obs_module_text("SmartKey.KeyBy.Tip"));
	obs_property_set_modified_callback(by, key_by_changed);

	auto *person = obs_properties_create();
	auto *person_info = obs_properties_add_text(
		person, "person_status",
		obs_module_text(person_text(self ? self->person_status() : PersonStatus::Waiting)), OBS_TEXT_INFO);
	obs_property_text_set_info_word_wrap(person_info, true);
	slider(person, "person_rate", "SmartKey.PersonRate", 2, 30, 1);
	slider(person, "edge_detail", "SmartKey.EdgeDetail", 0, 100, 1, "%");
	obs_properties_add_group(props, "person_group", obs_module_text("SmartKey.PersonGroup"), OBS_GROUP_NORMAL,
				 person);

	auto *color = obs_properties_create();
	auto *mode = obs_properties_add_list(color, "color_mode", obs_module_text("SmartKey.ColorMode"),
					     OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(mode, obs_module_text("SmartKey.ColorMode.Auto"), int(ColorMode::Automatic));
	obs_property_list_add_int(mode, obs_module_text("SmartKey.ColorMode.Manual"), int(ColorMode::Manual));
	set_tip(mode, obs_module_text("SmartKey.ColorMode.Tip"));
	obs_property_set_modified_callback(mode, mode_changed);
	set_tip(obs_properties_add_color(color, "key_color", obs_module_text("SmartKey.Color")),
		obs_module_text("SmartKey.Color.Tip"));
	set_tip(obs_properties_add_bool(color, "continuous", obs_module_text("SmartKey.Continuous")),
		obs_module_text("SmartKey.Continuous.Tip"));
	auto *interval = obs_properties_add_int_slider(color, "sample_every", obs_module_text("SmartKey.SampleEvery"),
						       6, 120, 1);
	set_tip(interval, obs_module_text("SmartKey.SampleEvery.Tip"));
	const char *status = status_text(self ? self->status() : Status::Waiting);
	auto *info = obs_properties_add_text(color, "detection_status", obs_module_text(status), OBS_TEXT_INFO);
	obs_property_text_set_info_word_wrap(info, true);
	auto *detect = obs_properties_add_button2(
		color, "auto_detect", obs_module_text("SmartKey.Detect"),
		[](obs_properties_t *, obs_property_t *, void *private_data) {
			if (auto *filter = static_cast<SmartKey *>(private_data))
				filter->request_detection();
			return false;
		},
		self);
	set_tip(detect, obs_module_text("SmartKey.Detect.Tip"));
	obs_properties_add_group(props, "key_group", obs_module_text("SmartKey.KeyGroup"), OBS_GROUP_NORMAL, color);

	auto *matte = obs_properties_create();
	auto *tune = obs_properties_add_bool(matte, "auto_tune", obs_module_text("SmartKey.AutoTune"));
	set_tip(tune, obs_module_text("SmartKey.AutoTune.Tip"));
	obs_property_set_modified_callback(tune, tune_changed);
	auto *tune_info = obs_properties_add_text(
		matte, "tune_status", obs_module_text(tune_text(self ? self->tune_status() : TuneStatus::Waiting)),
		OBS_TEXT_INFO);
	obs_property_text_set_info_word_wrap(tune_info, true);
	slider(matte, "similarity", "SmartKey.Similarity", 0, 100, 0.1, "%");
	slider(matte, "smoothness", "SmartKey.Smoothness", 0, 100, 0.1, "%");
	slider(matte, "luma_tolerance", "SmartKey.LumaTolerance", 0, 100, 1, "%");
	set_tip(obs_properties_add_bool(matte, "even_light", obs_module_text("SmartKey.EvenLight")),
		obs_module_text("SmartKey.EvenLight.Tip"));
	slider(matte, "clean", "SmartKey.Clean", 0, 20, 0.5, " px");
	set_tip(obs_properties_add_bool(matte, "invert_matte", obs_module_text("SmartKey.Invert")),
		obs_module_text("SmartKey.Invert.Tip"));
	slider(matte, "matte_gamma", "SmartKey.Gamma", 0.1, 4, 0.01);
	slider(matte, "matte_contrast", "SmartKey.Contrast", 0.1, 4, 0.01);
	obs_properties_add_group(props, "matte_group", obs_module_text("SmartKey.MatteGroup"), OBS_GROUP_NORMAL, matte);

	auto *edges = obs_properties_create();
	slider(edges, "spill_strength", "SmartKey.Spill", 0, 100, 1, "%");
	auto *spill_mode = obs_properties_add_list(edges, "spill_color_mode", obs_module_text("SmartKey.SpillColor"),
						   OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(spill_mode, obs_module_text("SmartKey.SpillColor.Key"), int(SpillColor::Key));
	obs_property_list_add_int(spill_mode, obs_module_text("SmartKey.SpillColor.Custom"), int(SpillColor::Custom));
	set_tip(spill_mode, obs_module_text("SmartKey.SpillColor.Tip"));
	obs_property_set_modified_callback(spill_mode, spill_changed);
	set_tip(obs_properties_add_color(edges, "spill_color", obs_module_text("SmartKey.SpillColorPick")),
		obs_module_text("SmartKey.SpillColorPick.Tip"));
	auto *replace = obs_properties_add_list(edges, "spill_replace", obs_module_text("SmartKey.SpillReplace"),
						OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(replace, obs_module_text("SmartKey.SpillReplace.Neutral"),
				  int(SpillReplace::Neutral));
	obs_property_list_add_int(replace, obs_module_text("SmartKey.SpillReplace.Custom"), int(SpillReplace::Custom));
	set_tip(replace, obs_module_text("SmartKey.SpillReplace.Tip"));
	obs_property_set_modified_callback(replace, spill_changed);
	set_tip(obs_properties_add_color(edges, "spill_replace_color", obs_module_text("SmartKey.SpillReplaceColor")),
		obs_module_text("SmartKey.SpillReplaceColor.Tip"));
	slider(edges, "choke", "SmartKey.Choke", -4, 4, 0.1, " px");
	slider(edges, "feather", "SmartKey.Feather", 0, 4, 0.1, " px");
	slider(edges, "light_wrap", "SmartKey.LightWrap", 0, 100, 1, "%");
	auto *background = obs_properties_add_list(edges, "background_source", obs_module_text("SmartKey.Background"),
						   OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(background, obs_module_text("SmartKey.Background.None"), "");
	struct List {
		obs_property_t *property;
		obs_source_t *parent;
	} list{background, self ? obs_filter_get_parent(self->source()) : nullptr};
	const auto add = [](void *private_data, obs_source_t *source) {
		auto &into = *static_cast<List *>(private_data);
		if (source != into.parent && (obs_source_get_output_flags(source) & OBS_SOURCE_VIDEO) &&
		    !obs_source_removed(source))
			obs_property_list_add_string(into.property, obs_source_get_name(source),
						     obs_source_get_uuid(source));
		return true;
	};
	obs_enum_sources(add, &list);
	obs_enum_scenes(add, &list);
	set_tip(background, obs_module_text("SmartKey.Background.Tip"));
	obs_properties_add_group(props, "edges_group", obs_module_text("SmartKey.EdgesGroup"), OBS_GROUP_NORMAL, edges);

	auto *crop = obs_properties_create();
	slider(crop, "crop_left", "SmartKey.CropLeft", 0, 100, 0.1, "%");
	slider(crop, "crop_right", "SmartKey.CropRight", 0, 100, 0.1, "%");
	slider(crop, "crop_top", "SmartKey.CropTop", 0, 100, 0.1, "%");
	slider(crop, "crop_bottom", "SmartKey.CropBottom", 0, 100, 0.1, "%");
	obs_properties_add_group(props, "crop_group", obs_module_text("SmartKey.CropGroup"), OBS_GROUP_NORMAL, crop);
	auto *view = obs_properties_add_list(props, "view_mode", obs_module_text("SmartKey.View"), OBS_COMBO_TYPE_LIST,
					     OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(view, obs_module_text("SmartKey.View.Final"), int(ViewMode::Final));
	obs_property_list_add_int(view, obs_module_text("SmartKey.View.Matte"), int(ViewMode::Matte));
	obs_property_list_add_int(view, obs_module_text("SmartKey.View.Spill"), int(ViewMode::Spill));
	obs_property_list_add_int(view, obs_module_text("SmartKey.View.Plate"), int(ViewMode::Plate));
	set_tip(view, obs_module_text("SmartKey.View.Tip"));
	add_help_line(props, obs_module_text("SmartKey.Help"));
	return props;
}

void get_defaults(obs_data_t *settings)
{
	obs_data_set_default_int(settings, "key_by", int(KeyBy::Colour));
	obs_data_set_default_double(settings, "person_rate", 15.0);
	obs_data_set_default_double(settings, "edge_detail", 50.0);
	obs_data_set_default_int(settings, "color_mode", int(ColorMode::Automatic));
	obs_data_set_default_int(settings, "key_color", 0xff00ff00u);
	obs_data_set_default_bool(settings, "continuous", false);
	obs_data_set_default_bool(settings, "even_light", false);
	obs_data_set_default_bool(settings, "auto_tune", true);
	obs_data_set_default_bool(settings, "auto_tune_was", true);
	obs_data_set_default_double(settings, "clean", 4.0);
	obs_data_set_default_bool(settings, "invert_matte", false);
	obs_data_set_default_int(settings, "spill_color_mode", int(SpillColor::Key));
	obs_data_set_default_int(settings, "spill_color", 0xff00ff00u);
	obs_data_set_default_int(settings, "spill_replace", int(SpillReplace::Neutral));
	obs_data_set_default_int(settings, "spill_replace_color", 0xff4d99ffu);
	obs_data_set_default_int(settings, "sample_every", 12);
	obs_data_set_default_double(settings, "similarity", 10.0);
	obs_data_set_default_double(settings, "smoothness", 8.0);
	obs_data_set_default_double(settings, "luma_tolerance", 100.0);
	obs_data_set_default_double(settings, "spill_strength", 65.0);
	obs_data_set_default_double(settings, "choke", 0.0);
	obs_data_set_default_double(settings, "feather", 1.0);
	obs_data_set_default_double(settings, "light_wrap", 0.0);
	obs_data_set_default_double(settings, "matte_gamma", 1.0);
	obs_data_set_default_double(settings, "matte_contrast", 1.0);
	for (const char *side : {"crop_left", "crop_right", "crop_top", "crop_bottom"})
		obs_data_set_default_double(settings, side, 0.0);
	obs_data_set_default_string(settings, "background_source", "");
	obs_data_set_default_int(settings, "view_mode", int(ViewMode::Final));
}

} // namespace

void register_smart_key()
{
	obs_source_info info = {};
	info.id = kSmartKeyId;
	info.type = OBS_SOURCE_TYPE_FILTER;
	info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_SRGB;
	info.get_name = [](void *) {
		return obs_module_text("SmartKey.Name");
	};
	info.create = [](obs_data_t *settings, obs_source_t *source) -> void * {
		return new SmartKey(settings, source);
	};
	info.destroy = [](void *data) {
		delete static_cast<SmartKey *>(data);
	};
	info.update = [](void *data, obs_data_t *settings) {
		static_cast<SmartKey *>(data)->update(settings);
	};
	info.video_tick = [](void *data, float seconds) {
		static_cast<SmartKey *>(data)->tick(seconds);
	};
	info.video_render = [](void *data, gs_effect_t *) {
		static_cast<SmartKey *>(data)->render();
	};
	info.get_properties = get_properties;
	info.get_defaults = get_defaults;
	register_timed(&info);
}

} // namespace stagekit
