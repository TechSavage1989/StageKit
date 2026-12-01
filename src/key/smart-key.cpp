/*
StageKit - quality-of-life tools for OBS Studio
Copyright (C) 2026 StageKit contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

// Smart Key: a chroma key that finds the screen's colour by itself, follows
// it as the lighting changes, keys an unevenly lit screen evenly, and cleans
// the screen's colour off the edges and the subject. The owner: "an
// intelligent and very effective chroma key/green screen/color key plugin
// that can dynamically remove the background and add it as a source filter".
//
// Every frame, on the graphics card: the screen's colour map (the plate,
// kPlateW x kPlateH cells) is made from the pixels that are clearly screen,
// filled in under the subject and followed over time; each pixel is judged
// against the plate where it is; the matte is shrunk or grown and softened;
// the screen's share is taken out of part-kept pixels and its colour cast off
// what is kept. All in data/effects/stagekit-key.effect.
//
// Finding the screen's colour reads a 64 x 36 copy of the picture back, at
// most a few times a second and never in the frame it was drawn in: it is
// staged in one frame and read two frames later, so the graphics card never
// has to finish its work early for it.

#include "smart-key.hpp"

#include "../common/filter-input.hpp"
#include "../common/timing.hpp"
#include "../common/tooltip.hpp"

#include <obs-module.h>
#include <graphics/vec4.h>
#include <plugin-support.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <mutex>
#include <string>
#include <utility>

namespace stagekit {

namespace {

constexpr uint32_t kPlateW = 32, kPlateH = 18;
constexpr uint32_t kLookW = 64, kLookH = 36;
constexpr int kFillPasses = 4;
// Looked again this many frames after it was staged.
constexpr int kReadAfterFrames = 2;

struct Settings {
	KeyMode mode = KeyMode::Automatic;
	std::array<float, 3> chosen{0.0f, 1.0f, 0.0f};
	KeyFollow follow = KeyFollow::Normal;
	bool even = true;
	float similarity = 0.4f;
	float smoothness = 0.2f;
	float spill = 0.6f;
	bool unmix = true;
	float choke = 0.0f;   // pixels; above 0 shrinks
	float feather = 0.5f; // pixels
	int view = 0;
};

// Seconds between looks at the picture while following, and the time the key
// takes to follow a change (to about two thirds).
double look_every(KeyFollow f)
{
	switch (f) {
	case KeyFollow::Slow:
		return 2.0;
	case KeyFollow::Fast:
		return 0.25;
	case KeyFollow::Normal:
		return 0.5;
	case KeyFollow::Off:
		break;
	}
	return 0.0;
}

double follow_seconds(KeyFollow f)
{
	switch (f) {
	case KeyFollow::Slow:
		return 3.0;
	case KeyFollow::Fast:
		return 0.3;
	case KeyFollow::Normal:
	case KeyFollow::Off:
		break;
	}
	return 1.0;
}

std::array<float, 3> rgb_of(long long abgr)
{
	return {(float)(abgr & 0xFF) / 255.0f, (float)((abgr >> 8) & 0xFF) / 255.0f,
		(float)((abgr >> 16) & 0xFF) / 255.0f};
}

std::string hex_of(const std::array<float, 3> &c)
{
	char text[8];
	snprintf(text, sizeof(text), "#%02X%02X%02X", (int)std::lround(std::clamp(c[0], 0.0f, 1.0f) * 255.0f),
		 (int)std::lround(std::clamp(c[1], 0.0f, 1.0f) * 255.0f),
		 (int)std::lround(std::clamp(c[2], 0.0f, 1.0f) * 255.0f));
	return text;
}

class SmartKey {
public:
	SmartKey(obs_data_t *settings, obs_source_t *source) : source_(source)
	{
		char *path = obs_module_file("effects/stagekit-key.effect");
		obs_enter_graphics();
		char *errors = nullptr;
		effect_ = path ? gs_effect_create_from_file(path, &errors) : nullptr;
		if (!effect_)
			obs_log(LOG_ERROR, "Smart Key: failed to load effect: %s", errors ? errors : "not found");
		bfree(errors);
		if (effect_) {
			for (auto &[param, name] :
			     std::initializer_list<std::pair<gs_eparam_t **, const char *>>{{&p_image_, "image"},
											    {&p_plate_, "plate"},
											    {&p_matte_, "matte"},
											    {&p_key_, "key_rgb"},
											    {&p_lo_, "key_lo"},
											    {&p_hi_, "key_hi"},
											    {&p_spill_, "spill"},
											    {&p_unmix_, "unmix"},
											    {&p_plate_on_, "plate_on"},
											    {&p_texel_, "texel"},
											    {&p_cell_, "cell"},
											    {&p_radius_, "radius"},
											    {&p_erode_, "erode"},
											    {&p_mix_, "mix_rate"},
											    {&p_view_, "view"},
											    {&p_linear_, "linear_out"}})
				*param = gs_effect_get_param_by_name(effect_, name);
		}
		tr_input_ = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
		tr_matte_ = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
		tr_choke_ = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
		tr_look_ = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
		for (auto &t : tr_fill_)
			t = gs_texrender_create(GS_RGBA16F, GS_ZS_NONE);
		for (auto &t : tr_plate_)
			t = gs_texrender_create(GS_RGBA16F, GS_ZS_NONE);
		stage_ = gs_stagesurface_create(kLookW, kLookH, GS_RGBA);
		obs_leave_graphics();
		bfree(path);

		// For the tests and anything else that wants to know: the colour
		// the key goes by now, and whether one was found in the picture.
		proc_handler_add(
			obs_source_get_proc_handler(source_),
			"void get_key(out int r, out int g, out int b, out bool found, out int looks)",
			[](void *data, calldata_t *cd) {
				auto *self = static_cast<SmartKey *>(data);
				std::lock_guard lock(self->key_mutex_);
				calldata_set_int(cd, "r", std::lround(self->key_[0] * 255.0f));
				calldata_set_int(cd, "g", std::lround(self->key_[1] * 255.0f));
				calldata_set_int(cd, "b", std::lround(self->key_[2] * 255.0f));
				calldata_set_bool(cd, "found", self->found_);
				calldata_set_int(cd, "looks", self->looks_);
			},
			this);
		update(settings);
	}

	~SmartKey()
	{
		obs_enter_graphics();
		gs_effect_destroy(effect_);
		gs_texrender_destroy(tr_input_);
		gs_texrender_destroy(tr_matte_);
		gs_texrender_destroy(tr_choke_);
		gs_texrender_destroy(tr_look_);
		for (auto *t : tr_fill_)
			gs_texrender_destroy(t);
		for (auto *t : tr_plate_)
			gs_texrender_destroy(t);
		gs_stagesurface_destroy(stage_);
		obs_leave_graphics();
	}

	void update(obs_data_t *settings)
	{
		Settings s;
		s.mode = static_cast<KeyMode>(std::clamp((int)obs_data_get_int(settings, "key_mode"), 0, 3));
		s.chosen = rgb_of(obs_data_get_int(settings, "key_color"));
		s.follow = static_cast<KeyFollow>(std::clamp((int)obs_data_get_int(settings, "key_follow"), 0, 3));
		s.even = obs_data_get_bool(settings, "even_light");
		s.similarity = (float)std::clamp(obs_data_get_double(settings, "similarity") / 100.0, 0.0, 1.0);
		s.smoothness = (float)std::clamp(obs_data_get_double(settings, "smoothness") / 100.0, 0.0, 1.0);
		s.spill = (float)std::clamp(obs_data_get_double(settings, "spill") / 100.0, 0.0, 1.0);
		s.unmix = obs_data_get_bool(settings, "unmix");
		s.choke = (float)std::clamp(obs_data_get_double(settings, "choke"), -10.0, 10.0);
		s.feather = (float)std::clamp(obs_data_get_double(settings, "feather"), 0.0, 10.0);
		s.view = std::clamp((int)obs_data_get_int(settings, "view"), 0, 2);
		{
			std::lock_guard lock(mutex_);
			const bool new_mode = s.mode != settings_.mode;
			settings_ = s;
			if (new_mode || first_)
				look_asked_ = true;
		}
		std::lock_guard lock(key_mutex_);
		if (s.mode == KeyMode::Chosen) {
			if (key_ != s.chosen)
				plate_reset_ = true;
			key_ = s.chosen;
			target_ = s.chosen;
			found_ = true;
		} else if (first_ || (s.mode == KeyMode::Blue) != blue_now_) {
			// A good first guess until the picture has been looked at.
			key_ = s.mode == KeyMode::Blue ? std::array<float, 3>{0.1f, 0.2f, 0.9f}
						       : std::array<float, 3>{0.1f, 0.75f, 0.25f};
			target_ = key_;
			found_ = false;
			snap_ = true;
			plate_reset_ = true;
		}
		blue_now_ = s.mode == KeyMode::Blue;
		first_ = false;
	}

	void look_now()
	{
		{
			std::lock_guard lock(mutex_);
			look_asked_ = true;
		}
		std::lock_guard lock(key_mutex_);
		snap_ = true;
	}

	void tick(float seconds)
	{
		std::lock_guard lock(mutex_);
		since_look_ += seconds;
	}

	void render()
	{
		Settings s;
		bool want_look = false;
		{
			std::lock_guard lock(mutex_);
			s = settings_;
			if (s.mode != KeyMode::Chosen && !staged_) {
				const double every = look_every(s.follow);
				const bool searching = !found_now();
				if (look_asked_ || (searching && since_look_ >= 0.2) ||
				    (every > 0.0 && since_look_ >= every)) {
					want_look = true;
					look_asked_ = false;
					since_look_ = 0.0;
				}
			}
		}

		obs_source_t *target = obs_filter_get_target(source_);
		const uint32_t w = target ? obs_source_get_base_width(target) : 0;
		const uint32_t h = target ? obs_source_get_base_height(target) : 0;
		if (!effect_ || !w || !h || !obs_filter_get_parent(source_)) {
			skip_filter_input(source_);
			return;
		}
		// (Afresh at each drawing: see filter-input.hpp.)
		if (!draw_filter_input(source_, tr_input_, w, h))
			return;
		gs_texture_t *input = gs_texrender_get_texture(tr_input_);
		if (!input)
			return;

		// Once a frame, however often the source is drawn: the look at the
		// picture, the key colour's glide and the plate.
		const uint64_t frame = obs_get_video_frame_time();
		const bool new_frame = frame != last_frame_;
		double dt = 0.0;
		if (new_frame) {
			dt = last_frame_ ? std::clamp((double)(frame - last_frame_) / 1e9, 0.0, 0.5) : 0.0;
			last_frame_ = frame;
			frames_++;
			read_look(s.mode);
			if (want_look)
				stage_look(input);
			glide_key(dt, s.follow);
		}

		std::array<float, 3> key;
		{
			std::lock_guard lock(key_mutex_);
			key = key_;
		}
		u_.key = key;
		// Similarity: how far from the screen's own colour still counts as
		// screen. Smoothness: how wide the part-kept band below that is.
		const float hi = std::clamp(1.0f - s.similarity, 0.02f, 1.5f);
		const float lo = hi - std::max(s.smoothness, 0.01f);
		u_.lo = lo;
		u_.hi = hi;
		u_.spill = s.spill;
		u_.unmix = s.unmix ? 1.0f : 0.0f;
		u_.mix = 1.0f;
		u_.erode = 1.0f;
		u_.view = (float)s.view;
		u_.linear = 0.0f;
		u_.plate_on = 0.0f;

		gs_blend_state_push();
		gs_blend_function(GS_BLEND_ONE, GS_BLEND_ZERO);
		const bool srgb_was = gs_framebuffer_srgb_enabled();
		gs_enable_framebuffer_srgb(false);

		// The plate is only made while it is used: to judge by, or shown.
		if ((s.even || s.view == 2) && (new_frame || !plate_valid_))
			make_plate(input, w, h, dt, s.follow);
		if (!s.even && s.view != 2)
			plate_valid_ = false;
		gs_texture_t *plate = plate_valid_ ? gs_texrender_get_texture(tr_plate_[plate_cur_]) : nullptr;
		u_.plate_on = s.even && plate ? 1.0f : 0.0f;

		// The matte, and shrunk or grown.
		gs_texture_t *matte = nullptr;
		if (pass(tr_matte_, w, h, "Key", input, plate, nullptr, 0.0f, 1.0f / w, 1.0f / h))
			matte = gs_texrender_get_texture(tr_matte_);
		if (matte && std::fabs(s.choke) >= 0.25f) {
			u_.erode = s.choke > 0.0f ? 1.0f : 0.0f;
			if (pass(tr_choke_, w, h, "Choke", input, plate, matte, std::fabs(s.choke), 1.0f / w, 1.0f / h))
				matte = gs_texrender_get_texture(tr_choke_);
		}
		gs_enable_framebuffer_srgb(srgb_was);
		gs_blend_state_pop();
		if (!matte)
			return;

		// The result, into what OBS draws the filter into.
		const bool linear = gs_get_linear_srgb();
		const bool previous = gs_framebuffer_srgb_enabled();
		gs_enable_framebuffer_srgb(linear);
		u_.linear = linear ? 1.0f : 0.0f;
		set_scalars();
		set_textures(input, plate, matte);
		gs_effect_set_float(p_radius_, s.feather);
		vec2 texel;
		vec2_set(&texel, 1.0f / w, 1.0f / h);
		gs_effect_set_vec2(p_texel_, &texel);
		set_cell();
		while (gs_effect_loop(effect_, "Composite"))
			gs_draw_sprite(input, 0, w, h);
		gs_enable_framebuffer_srgb(previous);
	}

private:
	bool found_now()
	{
		std::lock_guard lock(key_mutex_);
		return found_;
	}

	// OBS clears an effect's values after each technique it runs, so every
	// value is set again before each pass.
	void set_scalars()
	{
		vec3 key3;
		vec3_set(&key3, u_.key[0], u_.key[1], u_.key[2]);
		gs_effect_set_vec3(p_key_, &key3);
		gs_effect_set_float(p_lo_, u_.lo);
		gs_effect_set_float(p_hi_, u_.hi);
		gs_effect_set_float(p_spill_, u_.spill);
		gs_effect_set_float(p_unmix_, u_.unmix);
		gs_effect_set_float(p_plate_on_, u_.plate_on);
		gs_effect_set_float(p_mix_, u_.mix);
		gs_effect_set_float(p_erode_, u_.erode);
		gs_effect_set_float(p_view_, u_.view);
		gs_effect_set_float(p_linear_, u_.linear);
	}

	void set_cell()
	{
		vec2 cell;
		vec2_set(&cell, 1.0f / kPlateW, 1.0f / kPlateH);
		gs_effect_set_vec2(p_cell_, &cell);
	}

	// Every texture parameter is given a value at every run: Direct3D draws
	// nothing while one has none.
	void set_textures(gs_texture_t *image, gs_texture_t *plate, gs_texture_t *matte)
	{
		gs_effect_set_texture(p_image_, image);
		gs_effect_set_texture(p_plate_, plate ? plate : image);
		gs_effect_set_texture(p_matte_, matte ? matte : image);
	}

	// One full-texture pass of `technique` into `into`.
	bool pass(gs_texrender_t *into, uint32_t w, uint32_t h, const char *technique, gs_texture_t *image,
		  gs_texture_t *plate, gs_texture_t *matte, float radius, float tx, float ty)
	{
		gs_texrender_reset(into);
		if (!gs_texrender_begin(into, w, h))
			return false;
		vec4 clear;
		vec4_zero(&clear);
		gs_clear(GS_CLEAR_COLOR, &clear, 0.0f, 0);
		gs_ortho(0.0f, (float)w, 0.0f, (float)h, -100.0f, 100.0f);
		set_scalars();
		set_textures(image, plate, matte);
		gs_effect_set_float(p_radius_, radius);
		vec2 texel;
		vec2_set(&texel, tx, ty);
		gs_effect_set_vec2(p_texel_, &texel);
		set_cell();
		while (gs_effect_loop(effect_, technique))
			gs_draw_sprite(nullptr, 0, w, h);
		gs_texrender_end(into);
		return true;
	}

	// The screen's colour map: gathered, filled in, followed.
	void make_plate(gs_texture_t *input, uint32_t, uint32_t, double dt, KeyFollow follow)
	{
		{
			std::lock_guard lock(key_mutex_);
			if (plate_reset_)
				plate_valid_ = false;
			plate_reset_ = false;
		}
		gs_texture_t *earlier = plate_valid_ ? gs_texrender_get_texture(tr_plate_[plate_cur_]) : nullptr;
		const float plate_on = u_.plate_on;
		u_.plate_on = earlier ? 1.0f : 0.0f;
		const bool gathered = pass(tr_fill_[0], kPlateW, kPlateH, "Gather", input, earlier, nullptr, 0.0f,
					   1.0f / kPlateW, 1.0f / kPlateH);
		u_.plate_on = plate_on;
		if (!gathered)
			return;
		int cur = 0;
		float step = 1.0f;
		for (int i = 0; i < kFillPasses; i++, step *= 2.0f) {
			gs_texture_t *from = gs_texrender_get_texture(tr_fill_[cur]);
			if (!pass(tr_fill_[cur ^ 1], kPlateW, kPlateH, "Fill", from, nullptr, nullptr, step,
				  1.0f / kPlateW, 1.0f / kPlateH))
				return;
			cur ^= 1;
		}
		gs_texture_t *fresh = gs_texrender_get_texture(tr_fill_[cur]);
		const double tau = follow_seconds(follow);
		const float rate = plate_valid_ && dt > 0.0 ? (float)(1.0 - std::exp(-dt / tau)) : 1.0f;
		gs_texture_t *before = plate_valid_ ? gs_texrender_get_texture(tr_plate_[plate_cur_]) : fresh;
		u_.mix = rate;
		if (!pass(tr_plate_[plate_cur_ ^ 1], kPlateW, kPlateH, "Follow", fresh, before, nullptr, 0.0f,
			  1.0f / kPlateW, 1.0f / kPlateH))
			return;
		u_.mix = 1.0f;
		plate_cur_ ^= 1;
		plate_valid_ = true;
	}

	// A small copy of the picture, staged to be read a few frames later.
	void stage_look(gs_texture_t *input)
	{
		gs_texrender_reset(tr_look_);
		if (!gs_texrender_begin(tr_look_, kLookW, kLookH))
			return;
		vec4 clear;
		vec4_zero(&clear);
		gs_clear(GS_CLEAR_COLOR, &clear, 0.0f, 0);
		gs_ortho(0.0f, (float)gs_texture_get_width(input), 0.0f, (float)gs_texture_get_height(input), -100.0f,
			 100.0f);
		gs_blend_state_push();
		gs_blend_function(GS_BLEND_ONE, GS_BLEND_ZERO);
		const bool srgb_was = gs_framebuffer_srgb_enabled();
		gs_enable_framebuffer_srgb(false);
		gs_effect_t *def = obs_get_base_effect(OBS_EFFECT_DEFAULT);
		gs_effect_set_texture(gs_effect_get_param_by_name(def, "image"), input);
		while (gs_effect_loop(def, "Draw"))
			gs_draw_sprite(input, 0, 0, 0);
		gs_enable_framebuffer_srgb(srgb_was);
		gs_blend_state_pop();
		gs_texrender_end(tr_look_);
		gs_stage_texture(stage_, gs_texrender_get_texture(tr_look_));
		std::lock_guard lock(mutex_);
		staged_ = true;
		staged_frame_ = frames_;
	}

	void read_look(KeyMode mode)
	{
		{
			std::lock_guard lock(mutex_);
			if (!staged_ || frames_ - staged_frame_ < kReadAfterFrames)
				return;
			staged_ = false;
		}
		uint8_t *data = nullptr;
		uint32_t stride = 0;
		if (!gs_stagesurface_map(stage_, &data, &stride))
			return;
		float rgb[3];
		const bool found = mode != KeyMode::Chosen && find_key_colour(data, kLookW, kLookH, stride, mode, rgb);
		gs_stagesurface_unmap(stage_);
		std::lock_guard lock(key_mutex_);
		looks_++;
		if (!found || mode == KeyMode::Chosen)
			return;
		const std::array<float, 3> seen{rgb[0], rgb[1], rgb[2]};
		// A screen of quite another colour (another screen, the light
		// switched) is taken at once, and the plate learnt afresh.
		float jump = 0.0f;
		for (int i = 0; i < 3; i++)
			jump = std::max(jump, std::fabs(seen[i] - key_[i]));
		const bool first = !found_ || snap_ || jump > 0.2f;
		target_ = seen;
		if (first) {
			plate_reset_ = true;
			key_ = seen;
			snap_ = false;
		}
		found_ = true;
		const std::string now = hex_of(seen);
		if (first || now != said_) {
			bool far = first;
			for (int i = 0; i < 3; i++)
				far = far || std::fabs(seen[i] - said_rgb_[i]) > 0.06f;
			if (far) {
				const char *name = obs_source_get_name(source_);
				obs_log(LOG_INFO, "Smart Key '%s': the screen's colour is %s", name ? name : "",
					now.c_str());
				said_ = now;
				said_rgb_ = seen;
			}
		}
	}

	void glide_key(double dt, KeyFollow follow)
	{
		std::lock_guard lock(key_mutex_);
		if (dt <= 0.0)
			return;
		const float rate = (float)(1.0 - std::exp(-dt / follow_seconds(follow)));
		for (int i = 0; i < 3; i++)
			key_[i] += (target_[i] - key_[i]) * rate;
	}

	obs_source_t *source_;
	gs_effect_t *effect_ = nullptr;
	gs_eparam_t *p_image_ = nullptr, *p_plate_ = nullptr, *p_matte_ = nullptr, *p_key_ = nullptr, *p_lo_ = nullptr,
		    *p_hi_ = nullptr, *p_spill_ = nullptr, *p_unmix_ = nullptr, *p_plate_on_ = nullptr,
		    *p_texel_ = nullptr, *p_cell_ = nullptr, *p_radius_ = nullptr, *p_erode_ = nullptr,
		    *p_mix_ = nullptr, *p_view_ = nullptr, *p_linear_ = nullptr;
	gs_texrender_t *tr_input_ = nullptr, *tr_matte_ = nullptr, *tr_choke_ = nullptr, *tr_look_ = nullptr;
	std::array<gs_texrender_t *, 2> tr_fill_{};
	std::array<gs_texrender_t *, 2> tr_plate_{};
	struct Uniforms {
		std::array<float, 3> key{0.0f, 1.0f, 0.0f};
		float lo = 0.4f, hi = 0.6f, spill = 0.0f, unmix = 0.0f, plate_on = 0.0f, mix = 1.0f, erode = 1.0f,
		      view = 0.0f, linear = 0.0f;
	} u_; // only touched while drawing
	int plate_cur_ = 0;
	bool plate_valid_ = false;
	gs_stagesurf_t *stage_ = nullptr;

	std::mutex mutex_; // settings and the looks' timing
	Settings settings_;
	bool first_ = true;
	bool look_asked_ = true;
	double since_look_ = 0.0;
	bool staged_ = false;
	uint64_t staged_frame_ = 0;
	uint64_t frames_ = 0;
	uint64_t last_frame_ = 0;

	std::mutex key_mutex_; // the key colour
	std::array<float, 3> key_{0.1f, 0.75f, 0.25f};
	std::array<float, 3> target_{0.1f, 0.75f, 0.25f};
	bool found_ = false;
	bool snap_ = true;
	bool plate_reset_ = true;
	bool blue_now_ = false;
	int looks_ = 0;
	std::string said_;
	std::array<float, 3> said_rgb_{-1.0f, -1.0f, -1.0f};
};

bool mode_modified(obs_properties_t *props, obs_property_t *, obs_data_t *settings)
{
	const bool chosen = obs_data_get_int(settings, "key_mode") == (int)KeyMode::Chosen;
	obs_property_set_visible(obs_properties_get(props, "key_color"), chosen);
	obs_property_set_visible(obs_properties_get(props, "key_follow"), !chosen);
	obs_property_set_visible(obs_properties_get(props, "find_now"), !chosen);
	return true;
}

obs_properties_t *get_properties(void *data)
{
	obs_properties_t *props = obs_properties_create();

	obs_properties_t *screen = obs_properties_create();
	obs_property_t *mode = obs_properties_add_list(screen, "key_mode", obs_module_text("SmartKey.Mode"),
						       OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(mode, obs_module_text("SmartKey.Mode.Automatic"), (int)KeyMode::Automatic);
	obs_property_list_add_int(mode, obs_module_text("SmartKey.Mode.Green"), (int)KeyMode::Green);
	obs_property_list_add_int(mode, obs_module_text("SmartKey.Mode.Blue"), (int)KeyMode::Blue);
	obs_property_list_add_int(mode, obs_module_text("SmartKey.Mode.Chosen"), (int)KeyMode::Chosen);
	obs_property_set_modified_callback(mode, mode_modified);
	obs_properties_add_color(screen, "key_color", obs_module_text("SmartKey.Color"));
	obs_property_t *follow = obs_properties_add_list(screen, "key_follow", obs_module_text("SmartKey.Follow"),
							 OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(follow, obs_module_text("SmartKey.Follow.Off"), (int)KeyFollow::Off);
	obs_property_list_add_int(follow, obs_module_text("SmartKey.Follow.Slow"), (int)KeyFollow::Slow);
	obs_property_list_add_int(follow, obs_module_text("SmartKey.Follow.Normal"), (int)KeyFollow::Normal);
	obs_property_list_add_int(follow, obs_module_text("SmartKey.Follow.Fast"), (int)KeyFollow::Fast);
	obs_properties_add_bool(screen, "even_light", obs_module_text("SmartKey.Even"));
	obs_properties_add_button2(
		screen, "find_now", obs_module_text("SmartKey.FindNow"),
		[](obs_properties_t *, obs_property_t *, void *self) {
			if (self)
				static_cast<SmartKey *>(self)->look_now();
			return false;
		},
		data);
	obs_properties_add_group(props, "g_screen", obs_module_text("SmartKey.Screen"), OBS_GROUP_NORMAL, screen);

	obs_properties_t *matte = obs_properties_create();
	obs_property_t *p = obs_properties_add_float_slider(matte, "similarity", obs_module_text("SmartKey.Similarity"),
							    0.0, 100.0, 1.0);
	obs_property_float_set_suffix(p, "%");
	p = obs_properties_add_float_slider(matte, "smoothness", obs_module_text("SmartKey.Smoothness"), 0.0, 100.0,
					    1.0);
	obs_property_float_set_suffix(p, "%");
	p = obs_properties_add_float_slider(matte, "choke", obs_module_text("SmartKey.Choke"), -10.0, 10.0, 0.25);
	obs_property_float_set_suffix(p, " px");
	p = obs_properties_add_float_slider(matte, "feather", obs_module_text("SmartKey.Feather"), 0.0, 10.0, 0.25);
	obs_property_float_set_suffix(p, " px");
	obs_properties_add_group(props, "g_matte", obs_module_text("SmartKey.Edges"), OBS_GROUP_NORMAL, matte);

	obs_properties_t *colour = obs_properties_create();
	p = obs_properties_add_float_slider(colour, "spill", obs_module_text("SmartKey.Spill"), 0.0, 100.0, 1.0);
	obs_property_float_set_suffix(p, "%");
	obs_properties_add_bool(colour, "unmix", obs_module_text("SmartKey.Unmix"));
	obs_properties_add_group(props, "g_colour", obs_module_text("SmartKey.Colour"), OBS_GROUP_NORMAL, colour);

	obs_property_t *view = obs_properties_add_list(props, "view", obs_module_text("SmartKey.View"),
						       OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(view, obs_module_text("SmartKey.View.Result"), 0);
	obs_property_list_add_int(view, obs_module_text("SmartKey.View.Matte"), 1);
	obs_property_list_add_int(view, obs_module_text("SmartKey.View.Plate"), 2);

	for (const auto &[name, key] :
	     std::initializer_list<std::pair<const char *, const char *>>{{"key_mode", "SmartKey.Mode.Tip"},
									  {"key_color", "SmartKey.Color.Tip"},
									  {"key_follow", "SmartKey.Follow.Tip"},
									  {"even_light", "SmartKey.Even.Tip"},
									  {"find_now", "SmartKey.FindNow.Tip"},
									  {"similarity", "SmartKey.Similarity.Tip"},
									  {"smoothness", "SmartKey.Smoothness.Tip"},
									  {"choke", "SmartKey.Choke.Tip"},
									  {"feather", "SmartKey.Feather.Tip"},
									  {"spill", "SmartKey.Spill.Tip"},
									  {"unmix", "SmartKey.Unmix.Tip"},
									  {"view", "SmartKey.View.Tip"}})
		if (obs_property_t *one = obs_properties_get(props, name))
			set_tip(one, obs_module_text(key));
	add_help_line(props, obs_module_text("SmartKey.Help"));
	return props;
}

void get_defaults(obs_data_t *settings)
{
	obs_data_set_default_int(settings, "key_mode", (int)KeyMode::Automatic);
	obs_data_set_default_int(settings, "key_color", 0xFF00FF00); // green, as OBS keeps colours (ABGR)
	obs_data_set_default_int(settings, "key_follow", (int)KeyFollow::Normal);
	obs_data_set_default_bool(settings, "even_light", true);
	obs_data_set_default_double(settings, "similarity", 40.0);
	obs_data_set_default_double(settings, "smoothness", 35.0);
	obs_data_set_default_double(settings, "choke", 0.0);
	obs_data_set_default_double(settings, "feather", 0.5);
	obs_data_set_default_double(settings, "spill", 80.0);
	obs_data_set_default_bool(settings, "unmix", true);
	obs_data_set_default_int(settings, "view", 0);
}

} // namespace

bool find_key_colour(const uint8_t *rgba, uint32_t w, uint32_t h, uint32_t stride, KeyMode mode, float out_rgb[3])
{
	constexpr int kBins = 36;
	constexpr double kPi = 3.14159265358979323846;
	struct Bin {
		double weight = 0.0;
		double r = 0.0, g = 0.0, b = 0.0;
	};
	std::array<Bin, kBins> bins{};
	// The hue a green or blue screen is near, in the Cb/Cr plane.
	auto hue_of = [](double r, double g, double b) {
		const double y = 0.2126 * r + 0.7152 * g + 0.0722 * b;
		return std::atan2((r - y) / 1.5748, (b - y) / 1.8556);
	};
	const double green = hue_of(0.0, 1.0, 0.0), blue = hue_of(0.0, 0.0, 1.0);
	double total = 0.0;
	for (uint32_t y = 0; y < h; y++) {
		for (uint32_t x = 0; x < w; x++) {
			const uint8_t *p = rgba + (size_t)y * stride + (size_t)x * 4;
			if (p[3] < 128)
				continue;
			const double a = p[3] / 255.0;
			const double r = p[0] / 255.0 / a, g = p[1] / 255.0 / a, b = p[2] / 255.0 / a;
			const double yy = 0.2126 * r + 0.7152 * g + 0.0722 * b;
			const double cb = (b - yy) / 1.8556, cr = (r - yy) / 1.5748;
			const double sat = std::sqrt(cb * cb + cr * cr);
			// The edges count three times as much as the middle.
			const double ex = std::min(x, w - 1 - x) / (double)w, ey = std::min(y, h - 1 - y) / (double)h;
			const double place = 1.0 + 2.0 * (1.0 - std::clamp(std::min(ex, ey) / 0.2, 0.0, 1.0));
			total += place;
			if (sat < 0.08 || yy < 0.06)
				continue;
			const double hue = std::atan2(cr, cb);
			if (mode == KeyMode::Green || mode == KeyMode::Blue) {
				double off = std::fabs(hue - (mode == KeyMode::Green ? green : blue));
				off = std::min(off, 2.0 * kPi - off);
				if (off > 50.0 * kPi / 180.0)
					continue;
			}
			int at = (int)std::floor((hue + kPi) / (2.0 * kPi) * kBins);
			at = std::clamp(at, 0, kBins - 1);
			const double weight = place * std::min(sat / 0.2, 1.0);
			Bin &bin = bins[at];
			bin.weight += weight;
			bin.r += r * weight;
			bin.g += g * weight;
			bin.b += b * weight;
		}
	}
	int best = -1;
	double best_weight = 0.0;
	for (int i = 0; i < kBins; i++) {
		const double around =
			bins[i].weight + 0.5 * (bins[(i + 1) % kBins].weight + bins[(i + kBins - 1) % kBins].weight);
		if (around > best_weight) {
			best_weight = around;
			best = i;
		}
	}
	// A screen is a good part of the picture: one hue spread thinly over it
	// is no screen.
	if (best < 0 || total <= 0.0 || best_weight < 0.12 * total)
		return false;
	double r = 0.0, g = 0.0, b = 0.0, weight = 0.0;
	for (int d = -1; d <= 1; d++) {
		const Bin &bin = bins[(best + d + kBins) % kBins];
		r += bin.r;
		g += bin.g;
		b += bin.b;
		weight += bin.weight;
	}
	if (weight <= 0.0)
		return false;
	out_rgb[0] = (float)(r / weight);
	out_rgb[1] = (float)(g / weight);
	out_rgb[2] = (float)(b / weight);
	return true;
}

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
	info.get_defaults = get_defaults;
	info.get_properties = get_properties;
	info.video_tick = [](void *data, float seconds) {
		static_cast<SmartKey *>(data)->tick(seconds);
	};
	info.video_render = [](void *data, gs_effect_t *) {
		static_cast<SmartKey *>(data)->render();
	};
	register_timed(&info);
}

} // namespace stagekit
