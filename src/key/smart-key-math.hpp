// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace stagekit::smart_key {

struct Rgb {
	float r = 0.0f, g = 0.0f, b = 0.0f;
};

struct Chroma {
	float cb = 0.0f, cr = 0.0f;
};

struct KeySettings {
	Rgb key{0.0f, 1.0f, 0.0f};
	float similarity = 0.10f;
	float smoothness = 0.08f;
	float luma_tolerance = 1.0f;
	// The ramp from the luma tolerance to fully kept. Automatic tuning widens
	// it so a dark subject's edges (hair) get soft partial coverage; by hand it
	// is the smoothness, as it always was.
	float luma_softness = 0.08f;
	float spill = 0.65f;
	// Spill colour to remove: the key itself unless a custom one is chosen.
	Rgb spill_key{0.0f, 1.0f, 0.0f};
	bool custom_spill = false;
	// What the removed spill becomes: neutral (nothing added) or this hue, at
	// the same strength the spill had.
	Rgb replace{0.5f, 0.5f, 0.5f};
	bool replace_spill = false;
	float gamma = 1.0f;
	float contrast = 1.0f;
};

inline float saturate(float v)
{
	return std::clamp(v, 0.0f, 1.0f);
}

inline float smooth_step(float low, float high, float value)
{
	const float t = saturate((value - low) / std::max(high - low, 0.00001f));
	return t * t * (3.0f - 2.0f * t);
}

inline float luminance(Rgb c)
{
	// Rec.709 Y'CbCr operates on non-linear, straight RGB, not linear light.
	return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b;
}

inline Chroma raw_chroma(Rgb c)
{
	const float y = luminance(c);
	return {(c.b - y) / 1.8556f, (c.r - y) / 1.5748f};
}

inline Chroma chroma(Rgb c)
{
	const Chroma cc = raw_chroma(c);
	// Exposure scales Y', Cb and Cr together. Dividing CbCr by the RGB sum
	// keeps a shadow on a coloured screen close to its lit colour without
	// treating a neutral subject as that screen. The floor bounds black noise.
	const float scale = std::max(c.r + c.g + c.b, 0.06f);
	return {cc.cb / scale, cc.cr / scale};
}

inline float chroma_distance(Chroma a, Chroma b)
{
	const float cb = a.cb - b.cb, cr = a.cr - b.cr;
	return std::sqrt(cb * cb + cr * cr);
}

inline float chroma_distance(Rgb a, Rgb b)
{
	return chroma_distance(chroma(a), chroma(b));
}

inline float alpha(Rgb color, const KeySettings &s)
{
	const float width = std::max(s.smoothness, 0.0001f);
	const float colour_alpha = smooth_step(s.similarity, s.similarity + width, chroma_distance(color, s.key));
	// Luma is an independent foreground protection, not part of colour distance.
	// At the default tolerance of one it is off, so dim screen patches key out.
	const float luma_alpha = smooth_step(s.luma_tolerance, s.luma_tolerance + std::max(s.luma_softness, 0.0001f),
					     std::abs(luminance(color) - luminance(s.key)));
	return std::max(colour_alpha, luma_alpha);
}

inline float shape_alpha(float value, const KeySettings &s)
{
	const float curved = std::pow(saturate(value), 1.0f / std::max(s.gamma, 0.01f));
	return saturate((curved - 0.5f) * std::max(s.contrast, 0.0f) + 0.5f);
}

struct SpillResult {
	Rgb color;
	float amount = 0.0f;
};

// The RGB change that moves a colour along a unit CbCr direction with Y' fixed.
inline Rgb balance(float cb_axis, float cr_axis)
{
	return {1.5748f * cr_axis, -0.187324273f * cb_axis - 0.468124273f * cr_axis, 1.8556f * cb_axis};
}

inline SpillResult suppress_spill(Rgb color, const KeySettings &s)
{
	const Chroma key = raw_chroma(s.custom_spill ? s.spill_key : s.key);
	const float key_length = std::sqrt(key.cb * key.cb + key.cr * key.cr);
	if (key_length <= 0.0001f || s.spill <= 0.0f)
		return {color, 0.0f};
	const Chroma cc = raw_chroma(color);
	const float cb_axis = key.cb / key_length, cr_axis = key.cr / key_length;
	const float projection = std::max(cc.cb * cb_axis + cc.cr * cr_axis, 0.0f);
	const float magnitude = std::sqrt(cc.cb * cc.cb + cc.cr * cc.cr);
	const float alignment = smooth_step(0.15f, 0.85f, projection / std::max(magnitude, 0.0001f));
	const Chroma normalized = chroma(color);
	// A soft warm-hue guard protects plausible skin chroma, independent of
	// brightness. It is deliberately not a person/skin classifier: a subject
	// wearing the exact screen colour still cannot be recovered by a keyer.
	const float skin =
		smooth_step(0.01f, 0.055f, normalized.cr) * (1.0f - smooth_step(0.16f, 0.22f, normalized.cr)) *
		smooth_step(-0.20f, -0.12f, normalized.cb) * (1.0f - smooth_step(-0.015f, 0.02f, normalized.cb));
	float amount = saturate(s.spill) * projection * alignment * (1.0f - 0.90f * skin);
	// Removing only positive key-axis chroma supports every screen hue. This
	// balance vector has zero Y': preserve brightness rather than darkening an
	// edge by subtracting a green or blue channel. Bound the change to the RGB
	// gamut before applying it, avoiding clipping that would change brightness.
	const Rgb change = balance(cb_axis, cr_axis);
	const auto room = [](float value, float direction) {
		return direction > 0.00001f ? value / direction
					    : (direction < -0.00001f ? (1.0f - value) / -direction
								     : std::numeric_limits<float>::max());
	};
	amount = std::max(
		0.0f, std::min({amount, room(color.r, change.r), room(color.g, change.g), room(color.b, change.b)}));
	Rgb add{};
	if (s.replace_spill) {
		// The spill's strength turned to the chosen hue: a warm or neutral
		// tint in place of the screen's cast, with brightness kept.
		const Chroma r = raw_chroma(s.replace);
		const float r_length = std::sqrt(r.cb * r.cb + r.cr * r.cr);
		if (r_length > 0.0001f) {
			const Rgb to = balance(r.cb / r_length, r.cr / r_length);
			add = {amount * to.r, amount * to.g, amount * to.b};
		}
	}
	return {{saturate(color.r - amount * change.r + add.r), saturate(color.g - amount * change.g + add.g),
		 saturate(color.b - amount * change.b + add.b)},
		amount};
}

struct Crop {
	float left = 0.0f, right = 0.0f, top = 0.0f, bottom = 0.0f;
};

inline bool crop_contains(Crop crop, float x, float y)
{
	return x >= crop.left && x < 1.0f - crop.right && y >= crop.top && y < 1.0f - crop.bottom;
}

// How far a key colour lies from the colours a subject is made of: grey
// (shirts, hair, shadows) and skin. Measured in the keyer's own normalized
// chroma. A green or blue screen is far from both (about 0.3 to 0.4); a painted
// wall (olive, beige) can be closer to skin than skin is to grey. The keyer can
// only remove colours nearer the key than this without eating the subject.
inline float key_reach(Rgb key)
{
	const Chroma k = chroma(key);
	float reach = std::sqrt(k.cb * k.cb + k.cr * k.cr);
	for (const Rgb skin : {Rgb{0.87f, 0.70f, 0.60f}, Rgb{0.78f, 0.59f, 0.47f}, Rgb{0.45f, 0.30f, 0.22f}})
		reach = std::min(reach, chroma_distance(k, chroma(skin)));
	return reach;
}

// Under this reach a backdrop is a weak key: the thresholds are held back so the
// subject stays solid, and the window says why the wall is not removed cleanly.
inline constexpr float kWeakReach = 0.12f;

struct Detection {
	Rgb color{0.0f, 1.0f, 0.0f};
	float confidence = 0.0f;
	bool valid = false;
};

// The thumbnail comes from the filter's premultiplied RGBA8 input. No OBS or
// graphics types live here: these bounded sums can run on the sampling worker.
inline Detection detect_key_rgba(const uint8_t *data, uint32_t width, uint32_t height, size_t stride, Crop crop = {})
{
	if (!data || width < 4 || height < 4 || width > 1024 || height > 1024 || stride < (size_t)width * 4 ||
	    stride > std::numeric_limits<size_t>::max() / height)
		return {};
	const auto fraction = [](float value) {
		return std::isfinite(value) ? saturate(value) : 0.0f;
	};
	crop = {fraction(crop.left), fraction(crop.right), fraction(crop.top), fraction(crop.bottom)};
	const float kept_width = 1.0f - crop.left - crop.right, kept_height = 1.0f - crop.top - crop.bottom;
	if (kept_width * (float)width < 4.0f || kept_height * (float)height < 4.0f)
		return {};
	constexpr int bins = 32;
	std::array<float, bins * bins> histogram{};
	unsigned visible = 0, border_visible = 0;
	std::array<unsigned, 4> sides_visible{};
	const auto sample = [&](uint32_t x, uint32_t y, Rgb &rgb, Chroma &cc, std::array<bool, 4> &sides) {
		const float u = ((float)x + 0.5f) / (float)width, v = ((float)y + 0.5f) / (float)height;
		if (!crop_contains(crop, u, v))
			return false;
		const uint8_t *pixel = data + (size_t)y * stride + (size_t)x * 4;
		if (pixel[3] < 224)
			return false;
		const float scale = 1.0f / (float)pixel[3];
		rgb = {saturate((float)pixel[0] * scale), saturate((float)pixel[1] * scale),
		       saturate((float)pixel[2] * scale)};
		cc = chroma(rgb);
		sides = {u < crop.left + kept_width * 0.18f, u >= 1.0f - crop.right - kept_width * 0.18f,
			 v < crop.top + kept_height * 0.18f, v >= 1.0f - crop.bottom - kept_height * 0.18f};
		return true;
	};
	const auto suitable = [](Rgb rgb, Chroma cc) {
		return luminance(rgb) >= 0.025f && cc.cb * cc.cb + cc.cr * cc.cr >= 0.055f * 0.055f;
	};
	const auto bin = [](float value) {
		return std::clamp((int)((value + 0.5f) * (float)bins), 0, bins - 1);
	};
	for (uint32_t y = 0; y < height; ++y) {
		for (uint32_t x = 0; x < width; ++x) {
			Rgb rgb;
			Chroma cc;
			std::array<bool, 4> sides{};
			if (!sample(x, y, rgb, cc, sides))
				continue;
			++visible;
			const bool border = sides[0] || sides[1] || sides[2] || sides[3];
			border_visible += border ? 1u : 0u;
			for (size_t side = 0; side < sides.size(); ++side)
				sides_visible[side] += sides[side] ? 1u : 0u;
			if (suitable(rgb, cc))
				histogram[(size_t)bin(cc.cr) * bins + (size_t)bin(cc.cb)] += border ? 5.0f : 1.0f;
		}
	}
	if (visible < 32 || border_visible < 24)
		return {};
	const auto votes = [&](int x, int y) {
		float count = 0.0f;
		for (int dy = -1; dy <= 1; ++dy)
			for (int dx = -1; dx <= 1; ++dx)
				if (x + dx >= 0 && x + dx < bins && y + dy >= 0 && y + dy < bins)
					count += histogram[(size_t)(y + dy) * bins + (size_t)(x + dx)];
		return count;
	};
	int best_x = 0, best_y = 0;
	float best = 0.0f, second = 0.0f;
	for (int y = 0; y < bins; ++y)
		for (int x = 0; x < bins; ++x)
			if (const float count = votes(x, y);
			    count > best ||
			    (count == best && histogram[(size_t)y * bins + (size_t)x] >
						      histogram[(size_t)best_y * bins + (size_t)best_x])) {
				best = count;
				best_x = x;
				best_y = y;
			}
	for (int y = 0; y < bins; ++y)
		for (int x = 0; x < bins; ++x)
			if (std::abs(x - best_x) > 3 || std::abs(y - best_y) > 3)
				second = std::max(second, votes(x, y));
	if (best < 24.0f || best < second * 1.25f)
		return {};
	const Chroma center{((float)best_x + 0.5f) / (float)bins - 0.5f, ((float)best_y + 0.5f) / (float)bins - 0.5f};
	Rgb sum{};
	float total = 0.0f;
	unsigned matching_border = 0;
	std::array<unsigned, 4> matching_sides{};
	for (uint32_t y = 0; y < height; ++y) {
		for (uint32_t x = 0; x < width; ++x) {
			Rgb rgb;
			Chroma cc;
			std::array<bool, 4> sides{};
			if (!sample(x, y, rgb, cc, sides) || !suitable(rgb, cc) || chroma_distance(cc, center) > 0.065f)
				continue;
			const bool border = sides[0] || sides[1] || sides[2] || sides[3];
			const float weight = border ? 5.0f : 1.0f;
			sum.r += rgb.r * weight;
			sum.g += rgb.g * weight;
			sum.b += rgb.b * weight;
			total += weight;
			matching_border += border ? 1u : 0u;
			for (size_t side = 0; side < sides.size(); ++side)
				matching_sides[side] += sides[side] ? 1u : 0u;
		}
	}
	unsigned supported_sides = 0;
	for (size_t side = 0; side < matching_sides.size(); ++side)
		if (sides_visible[side] >= 4 && (float)matching_sides[side] >= (float)sides_visible[side] * 0.25f)
			++supported_sides;
	const float coverage = (float)matching_border / (float)border_visible;
	if (supported_sides < 2 || coverage < 0.40f || total < 24.0f)
		return {};
	const float separation = 1.0f - second / std::max(best, 1.0f);
	const float confidence = coverage * (0.75f + 0.25f * separation);
	return confidence >= 0.40f ? Detection{{sum.r / total, sum.g / total, sum.b / total}, confidence, true}
				   : Detection{};
}

// Thresholds worked out from the screen itself, for Automatic tuning. Only the
// pixels near the key's colour and near the screen's usual brightness count, so
// a dark subject lit by the screen (whose brightness-normalized colour can look
// like the screen's) does not widen the screen's own spread.
struct Tuning {
	float similarity = 0.10f, smoothness = 0.08f, luma_tolerance = 1.0f, luma_softness = 0.08f;
	bool valid = false;
	// The screen's own spread reached past what the key colour allows (see
	// key_reach): the thresholds were held back to keep the subject.
	bool held_back = false;
};

inline Tuning tune_rgba(const uint8_t *data, uint32_t width, uint32_t height, size_t stride, Rgb key, Crop crop = {})
{
	if (!data || width < 4 || height < 4 || width > 1024 || height > 1024 || stride < (size_t)width * 4 ||
	    stride > std::numeric_limits<size_t>::max() / height)
		return {};
	struct Seen {
		float distance, luma, weight;
	};
	const Chroma target = chroma(key);
	const float key_luma = luminance(key);
	// At most about 96 by 54 samples, whatever the thumbnail's size.
	const uint32_t step_x = std::max(1u, width / 96), step_y = std::max(1u, height / 54);
	std::vector<Seen> kept;
	kept.reserve(size_t(width / step_x + 1) * (height / step_y + 1));
	unsigned visible = 0;
	for (uint32_t y = 0; y < height; y += step_y) {
		for (uint32_t x = 0; x < width; x += step_x) {
			const float u = ((float)x + 0.5f) / (float)width, v = ((float)y + 0.5f) / (float)height;
			if (!crop_contains(crop, u, v))
				continue;
			const uint8_t *pixel = data + (size_t)y * stride + (size_t)x * 4;
			if (pixel[3] < 224)
				continue;
			++visible;
			const float scale = 1.0f / (float)pixel[3];
			const Rgb rgb{saturate((float)pixel[0] * scale), saturate((float)pixel[1] * scale),
				      saturate((float)pixel[2] * scale)};
			const float distance = chroma_distance(chroma(rgb), target);
			if (distance > 0.20f)
				continue;
			const bool border = u < 0.18f || u > 0.82f || v < 0.18f || v > 0.82f;
			kept.push_back({distance, luminance(rgb), border ? 3.0f : 1.0f});
		}
	}
	if (visible < 32 || key_luma < 0.02f)
		return {};
	// Screen pixels are those near the key's brightness. The usual screen
	// brightness is the key's own; dark subject pixels fall far below it.
	const auto percentile = [&](auto value, float share) {
		std::vector<std::pair<float, float>> order;
		order.reserve(kept.size());
		float total = 0.0f;
		for (const Seen &seen : kept)
			if (seen.luma >= key_luma * 0.45f && seen.luma <= key_luma * 1.8f) {
				order.emplace_back(value(seen), seen.weight);
				total += seen.weight;
			}
		const size_t n = order.size();
		if (n == 0)
			return std::make_pair(0.0f, 0.0f);
		std::sort(order.begin(), order.end());
		float seen = 0.0f;
		for (size_t i = 0; i < n; ++i) {
			seen += order[i].second;
			if (seen >= total * share)
				return std::make_pair(order[i].first, total);
		}
		return std::make_pair(order[n - 1].first, total);
	};
	const auto [spread, screen] = percentile([](const Seen &s) { return s.distance; }, 0.90f);
	if (screen < 24.0f || screen < (float)visible * 0.12f)
		return {};
	const float darkest = percentile([](const Seen &s) { return s.luma; }, 0.03f).first;
	const float brightest = percentile([](const Seen &s) { return s.luma; }, 0.97f).first;
	Tuning t;
	t.similarity = std::clamp(spread * 1.2f + 0.015f, 0.04f, 0.20f);
	t.smoothness = std::clamp(t.similarity * 0.6f + 0.02f, 0.04f, 0.12f);
	// Never reach as far as grey or skin: on a weak backdrop (a painted wall)
	// the screen's spread alone would take the subject with it.
	const float limit = key_reach(key) * 0.75f;
	if (t.similarity + t.smoothness > limit) {
		t.similarity = std::max(0.012f, limit * 0.55f);
		t.smoothness = std::max(0.008f, limit - t.similarity);
		t.held_back = true;
	}
	const float deviation = std::max({key_luma - darkest, brightest - key_luma, 0.0f});
	t.luma_tolerance = std::clamp(deviation * 1.25f + 0.03f, 0.05f, 1.0f);
	// Held back, chroma alone cannot tell a dark subject (a black shirt, hair:
	// their normalized chroma is mostly noise) from the screen's dim corners,
	// so darkness protects them: the deepest shadows on the wall are given up.
	if (t.held_back)
		t.luma_tolerance = std::min(t.luma_tolerance, std::max(key_luma * 0.65f, 0.05f));
	// From the tolerance up to most of the way to black: a pixel half subject,
	// half screen (a hair strand) is kept in part rather than all or nothing.
	t.luma_softness = std::clamp((key_luma - t.luma_tolerance) * 0.7f, t.smoothness, 0.35f);
	t.valid = true;
	return t;
}

class TemporalKey {
public:
	explicit TemporalKey(Rgb color = {0.0f, 1.0f, 0.0f}) : value_(color), target_(color) {}

	void reset(Rgb color)
	{
		value_ = target_ = color;
		have_observation_ = false;
	}

	bool observe(const Detection &detection, bool immediate = false)
	{
		if (!detection.valid || !std::isfinite(detection.confidence) || detection.confidence < 0.40f ||
		    !std::isfinite(detection.color.r) || !std::isfinite(detection.color.g) ||
		    !std::isfinite(detection.color.b))
			return false;
		// Continuous mode follows lighting, not a new coloured object crossing
		// the border. An explicit Auto-detect is allowed to choose a new hue.
		if (have_observation_ && !immediate && chroma_distance(detection.color, target_) > 0.08f)
			return false;
		target_ = {saturate(detection.color.r), saturate(detection.color.g), saturate(detection.color.b)};
		if (!have_observation_ || immediate)
			value_ = target_;
		have_observation_ = true;
		return true;
	}

	Rgb advance(float seconds)
	{
		if (!std::isfinite(seconds) || seconds <= 0.0f)
			return value_;
		// Smooth every rendered frame, not only when a thumbnail completes.
		// Cap a single step after a hidden source resumes; ordinary frame rates
		// share the same 1.5-second exponential time constant.
		const float weight = -std::expm1(-std::min(seconds, 0.25f) / 1.5f);
		value_.r += (target_.r - value_.r) * weight;
		value_.g += (target_.g - value_.g) * weight;
		value_.b += (target_.b - value_.b) * weight;
		return value_;
	}

	Rgb color() const { return value_; }
	bool detected() const { return have_observation_; }

private:
	Rgb value_, target_;
	bool have_observation_ = false;
};

} // namespace stagekit::smart_key
