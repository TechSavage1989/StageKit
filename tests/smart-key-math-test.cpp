// SPDX-License-Identifier: GPL-2.0-or-later
#include "../src/key/smart-key-math.hpp"
#include "../src/key/person-net.hpp"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <random>
#include <vector>

namespace {
using namespace stagekit::smart_key;

unsigned checks = 0, failures = 0;

void check(bool result, const char *description)
{
	++checks;
	if (!result) {
		++failures;
		std::fprintf(stderr, "FAIL: %s\n", description);
	}
}

bool near(float a, float b, float tolerance = 0.00001f)
{
	return std::abs(a - b) <= tolerance;
}

float rgb_distance(Rgb a, Rgb b)
{
	return std::max({std::abs(a.r - b.r), std::abs(a.g - b.g), std::abs(a.b - b.b)});
}

Rgb blend(Rgb foreground, Rgb background, float coverage)
{
	return {background.r + coverage * (foreground.r - background.r),
		background.g + coverage * (foreground.g - background.g),
		background.b + coverage * (foreground.b - background.b)};
}

struct Image {
	static constexpr uint32_t width = 96, height = 54;
	size_t stride = (size_t)width * 4 + 28;
	std::vector<uint8_t> data = std::vector<uint8_t>(stride * height, 0xee);

	void pixel(uint32_t x, uint32_t y, Rgb rgb, float opacity = 1.0f)
	{
		uint8_t *out = data.data() + (size_t)y * stride + (size_t)x * 4;
		out[0] = (uint8_t)std::lround(saturate(rgb.r * opacity) * 255.0f);
		out[1] = (uint8_t)std::lround(saturate(rgb.g * opacity) * 255.0f);
		out[2] = (uint8_t)std::lround(saturate(rgb.b * opacity) * 255.0f);
		out[3] = (uint8_t)std::lround(saturate(opacity) * 255.0f);
	}

	void fill(Rgb rgb, float opacity = 1.0f)
	{
		for (uint32_t y = 0; y < height; ++y)
			for (uint32_t x = 0; x < width; ++x)
				pixel(x, y, rgb, opacity);
	}

	Detection detect(Crop crop = {}) const { return detect_key_rgba(data.data(), width, height, stride, crop); }
};

void matte_tests()
{
	const KeySettings s;
	check(near(alpha({0.0f, 1.0f, 0.0f}, s), 0.0f), "green screen is transparent");
	check(near(alpha({0.45f, 0.45f, 0.45f}, s), 1.0f), "gray subject remains opaque");
	check(near(alpha({0.04f, 0.04f, 0.04f}, s), 1.0f), "dark gray subject remains opaque");
	check(near(alpha({0.0f, 0.0f, 0.0f}, s), 1.0f), "black is not guessed to be screen colour");
	check(near(alpha({0.65f, 0.43f, 0.32f}, s), 1.0f), "skin remains opaque against green");
	check(near(alpha({0.12f, 0.09f, 0.07f}, s), 1.0f), "dark skin remains opaque against green");
	bool shadows = true;
	for (int level = 6; level <= 100; ++level)
		shadows = shadows && alpha({0.0f, (float)level / 100.0f, 0.0f}, s) < 0.00001f;
	check(shadows, "screen stays transparent across a 16:1 exposure range");
	bool edge_monotonic = true;
	unsigned partial = 0;
	float previous = 0.0f;
	for (int step = 0; step <= 100; ++step) {
		const float a = alpha(blend({0.45f, 0.45f, 0.45f}, s.key, (float)step / 100.0f), s);
		edge_monotonic = edge_monotonic && a + 0.00001f >= previous && a >= 0.0f && a <= 1.0f;
		partial += a > 0.001f && a < 0.999f ? 1u : 0u;
		previous = a;
	}
	check(edge_monotonic, "soft green-to-gray edge increases monotonically without invalid alpha");
	check(partial >= 8, "soft edge retains intermediate alpha samples");
	KeySettings strict = s;
	strict.luma_tolerance = 0.10f;
	check(alpha({0.0f, 0.15f, 0.0f}, strict) > 0.99f, "luma tolerance protects a distinct dark foreground");
	check(alpha(s.key, strict) < 0.00001f, "luma protection does not restore the key colour");
	KeySettings hard = s;
	hard.smoothness = 0.0f;
	check(std::isfinite(alpha(s.key, hard)), "zero smoothing has no division by zero");
	const std::array<Rgb, 5> keys{{{0.0f, 0.0f, 1.0f},
				       {1.0f, 0.0f, 0.0f},
				       {1.0f, 0.1f, 0.8f},
				       {0.05f, 0.9f, 0.8f},
				       {0.85f, 0.75f, 0.05f}}};
	bool arbitrary = true;
	for (Rgb key : keys) {
		KeySettings colored = s;
		colored.key = key;
		arbitrary = arbitrary && alpha(key, colored) < 0.00001f &&
			    alpha({key.r * 0.2f, key.g * 0.2f, key.b * 0.2f}, colored) < 0.00001f &&
			    alpha({0.45f, 0.45f, 0.45f}, colored) > 0.99f;
	}
	check(arbitrary, "blue, red, magenta, cyan and yellow keys support shadows and gray subjects");
	KeySettings neutral = s;
	neutral.key = {0.8f, 0.8f, 0.8f};
	neutral.luma_tolerance = 0.05f;
	check(alpha(neutral.key, neutral) < 0.00001f && alpha({0.3f, 0.3f, 0.3f}, neutral) > 0.99f,
	      "manual neutral keys can use independent luma tolerance");
	check(near(shape_alpha(0.37f, s), 0.37f), "default gamma and contrast preserve the matte");
	KeySettings cleanup = s;
	cleanup.gamma = 2.0f;
	check(near(shape_alpha(0.25f, cleanup), 0.5f), "matte gamma changes mid alpha predictably");
	cleanup.gamma = 1.0f;
	cleanup.contrast = 2.0f;
	check(near(shape_alpha(0.2f, cleanup), 0.0f) && near(shape_alpha(0.8f, cleanup), 1.0f),
	      "matte contrast cleans residual haze while clamping endpoints");
	check(near(shape_alpha(-1.0f, s), 0.0f) && near(shape_alpha(2.0f, s), 1.0f),
	      "cleanup clamps alpha to the valid range");
}

void spill_tests()
{
	KeySettings s;
	s.spill = 1.0f;
	const Rgb gray{0.45f, 0.45f, 0.45f};
	check(rgb_distance(suppress_spill(gray, s).color, gray) < 0.00001f,
	      "neutral gray is not desaturated or darkened");
	const Rgb green_spill{0.4f, 0.58f, 0.4f};
	const auto corrected = suppress_spill(green_spill, s);
	check(corrected.amount > 0.05f && std::abs(corrected.color.g - corrected.color.r) < 0.001f &&
		      std::abs(corrected.color.g - corrected.color.b) < 0.001f,
	      "green spill on gray is neutralized");
	check(near(luminance(corrected.color), luminance(green_spill)),
	      "spill correction preserves subject brightness");
	const Rgb skin{0.65f, 0.43f, 0.32f};
	check(rgb_distance(suppress_spill(skin, s).color, skin) < 0.00001f,
	      "green suppression preserves unspilled warm skin exactly");
	const Rgb red{0.80f, 0.20f, 0.15f};
	check(rgb_distance(suppress_spill(red, s).color, red) < 0.00001f,
	      "opposing red chroma is not removed by green suppression");
	s.spill = 0.0f;
	check(rgb_distance(suppress_spill(green_spill, s).color, green_spill) < 0.00001f,
	      "zero spill strength leaves input colour unchanged");
	s.spill = 0.5f;
	const auto half = suppress_spill(green_spill, s);
	check(half.color.g < green_spill.g && half.color.g > corrected.color.g,
	      "spill strength interpolates the correction");
	s.spill = 1.0f;
	s.key = {0.0f, 0.0f, 1.0f};
	const Rgb blue_spill{0.42f, 0.42f, 0.60f};
	const auto blue = suppress_spill(blue_spill, s);
	check(blue.amount > 0.05f && rgb_distance(blue.color, {luminance(blue_spill), luminance(blue_spill),
							       luminance(blue_spill)}) < 0.001f,
	      "blue spill is also neutralized");
	s.key = {1.0f, 0.0f, 1.0f};
	const Rgb magenta_spill{0.58f, 0.40f, 0.58f};
	const auto magenta = suppress_spill(magenta_spill, s);
	check(magenta.amount > 0.04f && chroma_distance(magenta.color, gray) < 0.001f,
	      "arbitrary magenta spill is removed without a green/blue special case");
	s.key = {1.0f, 1.0f, 0.0f};
	const auto warm = suppress_spill(skin, s);
	check(rgb_distance(warm.color, skin) < 0.015f, "warm skin is protected even with a yellow key");
	s.key = gray;
	check(rgb_distance(suppress_spill(green_spill, s).color, green_spill) < 0.00001f,
	      "neutral manual key cannot introduce an undefined spill direction");
	std::mt19937 random(61927);
	std::uniform_real_distribution<float> unit(0.0f, 1.0f);
	bool bounded = true, luma_kept = true;
	for (unsigned i = 0; i < 10000; ++i) {
		s.key = {unit(random), unit(random), unit(random)};
		const Rgb input{unit(random), unit(random), unit(random)};
		const auto out = suppress_spill(input, s);
		bounded = bounded && out.color.r >= 0.0f && out.color.r <= 1.0f && out.color.g >= 0.0f &&
			  out.color.g <= 1.0f && out.color.b >= 0.0f && out.color.b <= 1.0f &&
			  std::isfinite(out.amount);
		luma_kept = luma_kept && near(luminance(out.color), luminance(input));
	}
	check(bounded, "10000 arbitrary input/key pairs stay finite and inside the RGB gamut");
	check(luma_kept, "gamut limiting preserves luminance for 10000 arbitrary input/key pairs");
}

void synthetic_frame_tests()
{
	Image frame;
	KeySettings s;
	s.key = {0.04f, 0.85f, 0.06f};
	const Rgb subject{0.44f, 0.44f, 0.44f};
	unsigned subject_pixels = 0, screen_pixels = 0, soft_pixels = 0;
	bool subject_opaque = true, screen_clear = true, neutral_spill = true;
	for (uint32_t y = 0; y < Image::height; ++y) {
		for (uint32_t x = 0; x < Image::width; ++x) {
			const float dx = ((float)x - 47.5f) / 24.0f, dy = ((float)y - 26.5f) / 20.0f;
			const float radius = std::sqrt(dx * dx + dy * dy);
			const float coverage = 1.0f - smooth_step(0.80f, 1.0f, radius);
			const float light = 0.25f + 0.75f * ((float)x / (float)(Image::width - 1));
			const Rgb background{s.key.r * light, s.key.g * light, s.key.b * light};
			const Rgb color = blend(subject, background, coverage);
			frame.pixel(x, y, color);
			const float a = alpha(color, s);
			if (coverage == 1.0f) {
				++subject_pixels;
				subject_opaque = subject_opaque && a >= 0.999f;
				neutral_spill = neutral_spill &&
						rgb_distance(suppress_spill(color, s).color, color) < 0.00001f;
			} else if (coverage == 0.0f) {
				++screen_pixels;
				screen_clear = screen_clear && a <= 0.001f;
			} else if (a > 0.001f && a < 0.999f) {
				++soft_pixels;
			}
		}
	}
	check(subject_pixels > 500 && subject_opaque, "synthetic gray subject retains its solid interior");
	check(screen_pixels > 2000 && screen_clear, "synthetic unevenly lit green frame is fully keyed");
	check(soft_pixels > 20, "synthetic soft subject edge retains fractional coverage");
	check(neutral_spill, "synthetic gray subject is unchanged by spill suppression");
	const Detection detected = frame.detect();
	check(detected.valid && detected.confidence > 0.9f, "border histogram finds the synthetic screen confidently");
	check(chroma_distance(detected.color, s.key) < 0.005f, "detected screen hue survives the lighting gradient");
	const Crop crop{0.10f, 0.20f, 0.15f, 0.25f};
	check(crop_contains(crop, 0.50f, 0.50f) && !crop_contains(crop, 0.05f, 0.50f) &&
		      !crop_contains(crop, 0.85f, 0.50f) && !crop_contains(crop, 0.50f, 0.10f) &&
		      !crop_contains(crop, 0.50f, 0.80f),
	      "garbage matte excludes all four cropped sides without moving the subject");
}

void detection_tests()
{
	Image frame;
	frame.fill({0.0f, 1.0f, 0.0f});
	const Detection green = frame.detect();
	check(green.valid && green.confidence > 0.99f && rgb_distance(green.color, {0.0f, 1.0f, 0.0f}) < 0.001f,
	      "padded RGBA stride is respected when detecting pure green");
	const std::array<Rgb, 5> keys{{{0.02f, 0.06f, 0.9f},
				       {0.95f, 0.05f, 0.06f},
				       {0.90f, 0.08f, 0.80f},
				       {0.05f, 0.85f, 0.75f},
				       {0.90f, 0.85f, 0.05f}}};
	bool arbitrary = true;
	for (Rgb key : keys) {
		frame.fill(key);
		const auto detection = frame.detect();
		arbitrary = arbitrary && detection.valid && chroma_distance(detection.color, key) < 0.005f;
	}
	check(arbitrary, "histogram detects blue, red, magenta, cyan and yellow backgrounds");
	std::mt19937 random(2219);
	std::uniform_real_distribution<float> noise(-0.012f, 0.012f);
	const Rgb lit_key{0.04f, 0.82f, 0.05f};
	for (uint32_t y = 0; y < Image::height; ++y)
		for (uint32_t x = 0; x < Image::width; ++x)
			frame.pixel(x, y,
				    {lit_key.r + noise(random), lit_key.g + noise(random), lit_key.b + noise(random)});
	const Detection noisy = frame.detect();
	check(noisy.valid && noisy.confidence > 0.99f && chroma_distance(noisy.color, lit_key) < 0.005f,
	      "neighbouring histogram bins retain a noisy screen as one confident colour");
	frame.fill({0.4f, 0.4f, 0.4f});
	check(!frame.detect().valid, "auto detection rejects a neutral frame");
	frame.fill({0.005f, 0.02f, 0.005f});
	check(!frame.detect().valid, "auto detection rejects black-noise frames");
	frame.fill({0.0f, 1.0f, 0.0f}, 0.0f);
	check(!frame.detect().valid, "auto detection rejects transparent content");
	frame.fill({0.0f, 0.0f, 1.0f});
	for (uint32_t y = 0; y < Image::height; ++y)
		for (uint32_t x = 0; x < Image::width / 2; ++x)
			frame.pixel(x, y, {0.0f, 1.0f, 0.0f});
	check(!frame.detect().valid, "equally strong opposing backgrounds do not produce an arbitrary key");
	frame.fill({0.0f, 1.0f, 0.0f});
	for (uint32_t y = 9; y < Image::height - 9; ++y)
		for (uint32_t x = 17; x < Image::width - 17; ++x)
			frame.pixel(x, y, {1.0f, 0.0f, 0.0f});
	const Detection bordered = frame.detect();
	check(bordered.valid && bordered.color.g > 0.99f,
	      "border weighting wins over a large coloured central subject");
	frame.fill({0.4f, 0.4f, 0.4f});
	for (uint32_t y = 4; y < Image::height - 4; ++y)
		for (uint32_t x = 0; x < 6; ++x)
			frame.pixel(x, y, {0.0f, 1.0f, 0.0f});
	check(!frame.detect().valid, "one coloured border strip is insufficient evidence of a screen");
	frame.fill({0.0f, 0.0f, 1.0f});
	for (uint32_t y = 11; y < 43; ++y)
		for (uint32_t x = 20; x < 76; ++x)
			frame.pixel(x, y, {0.0f, 1.0f, 0.0f});
	const Detection cropped = frame.detect({0.22f, 0.22f, 0.22f, 0.22f});
	check(cropped.valid && cropped.color.g > 0.99f,
	      "detection samples the kept rectangle, excluding cropped clutter");
	check(!frame.detect({0.6f, 0.6f, 0.0f, 0.0f}).valid, "fully cropped image has no auto key");
	check(!detect_key_rgba(nullptr, 96, 54, 384).valid && !detect_key_rgba(frame.data.data(), 96, 54, 383).valid &&
		      !detect_key_rgba(frame.data.data(), 0, 54, frame.stride).valid &&
		      !detect_key_rgba(frame.data.data(), 96, 54, std::numeric_limits<size_t>::max()).valid,
	      "invalid thumbnails are rejected before reading memory");
	frame.fill({0.0f, 0.8f, 0.0f}, 0.95f);
	const Detection translucent = frame.detect();
	check(translucent.valid && std::abs(translucent.color.g - 0.8f) < 0.01f,
	      "almost opaque premultiplied samples are unpremultiplied before detection");
}

void temporal_tests()
{
	TemporalKey key;
	const Detection first{{0.02f, 0.80f, 0.03f}, 0.98f, true};
	check(key.observe(first) && rgb_distance(key.color(), first.color) < 0.00001f,
	      "initial detection initializes the key without fading from an unrelated colour");
	const Detection drift{{0.03f, 0.72f, 0.04f}, 0.95f, true};
	check(key.observe(drift), "continuous mode accepts slow illumination changes");
	const Rgb before = key.color(), after = key.advance(1.0f / 60.0f);
	check(rgb_distance(before, after) > 0.0f && rgb_distance(before, after) < 0.001f,
	      "one frame advances the EMA by a small amount without a sampling jump");
	bool monotonic = true;
	float previous = after.g;
	for (unsigned i = 0; i < 600; ++i) {
		const Rgb current = key.advance(1.0f / 60.0f);
		monotonic = monotonic && current.g <= previous && current.g >= drift.color.g;
		previous = current.g;
	}
	check(monotonic && rgb_distance(key.color(), drift.color) < 0.0002f,
	      "EMA converges monotonically without overshoot or flicker");
	check(!key.observe({{0.0f, 0.0f, 0.9f}, 0.99f, true}), "continuous mode rejects a sudden different screen hue");
	const Rgb stable = key.color();
	check(!key.observe({{0.0f, 0.9f, 0.0f}, 0.20f, true}) && !key.observe({}) &&
		      rgb_distance(key.color(), stable) < 0.00001f,
	      "uncertain observations preserve the previous key");
	check(key.observe({{0.0f, 0.0f, 0.9f}, 0.99f, true}, true) && key.color().b > 0.89f,
	      "explicit Auto-detect can replace the key with a different hue");
	TemporalKey at30, at60;
	at30.observe(first);
	at60.observe(first);
	at30.observe(drift);
	at60.observe(drift);
	for (unsigned i = 0; i < 30; ++i)
		at30.advance(1.0f / 30.0f);
	for (unsigned i = 0; i < 60; ++i)
		at60.advance(1.0f / 60.0f);
	check(rgb_distance(at30.color(), at60.color()) < 0.00001f, "EMA time constant is independent of frame rate");
	const Rgb held = at60.color();
	at60.advance(-1.0f);
	at60.advance(std::numeric_limits<float>::quiet_NaN());
	check(rgb_distance(at60.color(), held) < 0.00001f, "invalid frame intervals cannot poison temporal state");
	check(!at60.observe({{std::numeric_limits<float>::quiet_NaN(), 0.5f, 0.0f}, 1.0f, true}, true),
	      "invalid detection colours are rejected");
	check(!at60.observe({{0.0f, 0.9f, 0.0f}, std::numeric_limits<float>::quiet_NaN(), true}, true),
	      "invalid detection confidence is rejected");
	TemporalKey paused;
	paused.observe(first);
	paused.observe(drift);
	check(rgb_distance(paused.advance(20.0f), drift.color) > 0.06f,
	      "resuming a hidden source cannot jump straight to a stale target");
	key.reset({0.4f, 0.4f, 0.4f});
	check(!key.detected() && near(key.color().r, 0.4f),
	      "reset clears detection state for a new source or manual colour");
}
} // namespace

// A backlit, nearly black subject in front of a bright blue-violet screen: the
// owner's real camera, reduced. Its brightness-normalized colour looks like the
// screen's, so only brightness can tell them apart.
void tuning_tests()
{
	const Rgb screen{0.36f, 0.30f, 0.98f}, subject{0.03f, 0.02f, 0.10f};
	Image image;
	for (uint32_t y = 0; y < Image::height; ++y)
		for (uint32_t x = 0; x < Image::width; ++x) {
			const float exposure = 0.85f + 0.15f * (float)y / (float)(Image::height - 1);
			const bool inside = x >= 30 && x < 66 && y >= 12;
			image.pixel(x, y,
				    inside ? subject
					   : Rgb{screen.r * exposure, screen.g * exposure, screen.b * exposure});
		}
	KeySettings by_hand;
	by_hand.key = screen;
	check(alpha(subject, by_hand) < 0.01f,
	      "by hand, the dark subject keys out like the screen (the reported fault)");
	const Tuning t = tune_rgba(image.data.data(), Image::width, Image::height, image.stride, screen);
	check(t.valid, "tuning finds the screen");
	KeySettings tuned = by_hand;
	tuned.similarity = t.similarity;
	tuned.smoothness = t.smoothness;
	tuned.luma_tolerance = t.luma_tolerance;
	tuned.luma_softness = t.luma_softness;
	check(alpha(subject, tuned) > 0.99f, "tuned, the dark subject is opaque");
	bool screen_clear = true;
	for (int level = 85; level <= 100; ++level) {
		const float e = (float)level / 100.0f;
		screen_clear = screen_clear && alpha({screen.r * e, screen.g * e, screen.b * e}, tuned) < 0.001f;
	}
	check(screen_clear, "tuned, the whole lit range of the screen stays transparent");
	const float half = alpha(blend(subject, screen, 0.5f), tuned),
		    quarter = alpha(blend(subject, screen, 0.25f), tuned);
	check(half > 0.15f && half < 0.95f && quarter < half, "tuned, a half-covered hair pixel is partly kept");
	check(t.luma_tolerance < 0.25f && t.similarity <= 0.20f, "tuning stays within its bounds");
	Image empty;
	empty.fill({0.5f, 0.5f, 0.5f});
	check(!tune_rgba(empty.data.data(), Image::width, Image::height, empty.stride, screen).valid,
	      "no screen in view: no tuning");
}

// A room with no screen: an olive painted wall, lit unevenly (bright above the
// subject, dim in the corners), clutter at both sides and a dark chair. The
// reported fault: tuned from such a wall, the key removed the subject's face,
// hair and shirt with it, as the wall's colour lies close to skin and grey.
Rgb room_pixel(uint32_t x, uint32_t y, uint32_t width, uint32_t height)
{
	const float u = ((float)x + 0.5f) / (float)width, v = ((float)y + 0.5f) / (float)height;
	const float du = u - 0.45f, dv = v - 0.05f;
	const float lit = 0.40f + 0.75f * std::exp(-(du * du * 6.0f + dv * dv * 4.0f));
	Rgb value{0.36f * lit, 0.33f * lit, 0.15f * lit};
	// Clutter on both sides below the wall's top: papers, a red bag, a towel.
	if (u < 0.16f && v > 0.40f)
		value = ((x / 3 + y / 2) % 3 == 0) ? Rgb{0.80f, 0.78f, 0.72f} : Rgb{0.25f, 0.20f, 0.16f};
	if (u > 0.86f && v > 0.50f)
		value = ((x / 2 + y / 3) % 2 == 0) ? Rgb{0.45f, 0.06f, 0.08f} : Rgb{0.10f, 0.08f, 0.07f};
	// A dark chair behind the subject, then the subject: hair, face, shirt.
	if (u > 0.40f && u < 0.70f && v > 0.30f)
		value = {0.06f, 0.06f, 0.07f};
	const float fu = (u - 0.52f) / 0.10f, fv = (v - 0.42f) / 0.20f;
	if (fu * fu + fv * fv < 1.0f)
		value = {0.55f, 0.41f, 0.32f};
	else if (fu * fu + (fv + 0.35f) * (fv + 0.35f) < 1.35f && v < 0.42f)
		value = {0.12f, 0.08f, 0.06f};
	if (v > 0.66f && u > 0.33f && u < 0.75f)
		value = {0.07f, 0.07f, 0.06f};
	return value;
}

void room_tests()
{
	Image image;
	for (uint32_t y = 0; y < Image::height; ++y)
		for (uint32_t x = 0; x < Image::width; ++x)
			image.pixel(x, y, room_pixel(x, y, Image::width, Image::height));
	const Detection found = image.detect();
	check(found.valid && found.color.r > found.color.b && found.color.g > found.color.b,
	      "room: the olive wall is found as the backdrop");
	check(key_reach(found.color) < kWeakReach, "room: an olive wall is a weak key colour");
	check(key_reach({0.12f, 0.80f, 0.10f}) > 0.3f && key_reach({0.10f, 0.22f, 0.90f}) > 0.25f &&
		      key_reach({0.36f, 0.30f, 0.98f}) > kWeakReach,
	      "green, blue and violet screens are not weak");
	const Tuning t = tune_rgba(image.data.data(), Image::width, Image::height, image.stride, found.color);
	check(t.valid && t.held_back, "room: tuning is held back on the weak backdrop");
	KeySettings s;
	s.key = found.color;
	s.similarity = t.similarity;
	s.smoothness = t.smoothness;
	s.luma_tolerance = t.luma_tolerance;
	s.luma_softness = t.luma_softness;
	const Rgb face{0.55f, 0.41f, 0.32f}, light_face{0.78f, 0.59f, 0.47f}, hair{0.12f, 0.08f, 0.06f},
		shirt{0.07f, 0.07f, 0.06f};
	check(alpha(face, s) > 0.99f && alpha(light_face, s) > 0.99f, "room: the face stays solid");
	check(alpha(hair, s) > 0.99f && alpha(shirt, s) > 0.99f, "room: dark hair and a black shirt stay solid");
	unsigned wall = 0, cleared = 0;
	for (uint32_t y = 0; y < Image::height; ++y)
		for (uint32_t x = 0; x < Image::width; ++x) {
			const float u = ((float)x + 0.5f) / (float)Image::width;
			const float v = ((float)y + 0.5f) / (float)Image::height;
			if (u < 0.16f || u > 0.86f || v > 0.30f)
				continue;
			const Rgb at = room_pixel(x, y, Image::width, Image::height);
			const float lit = luminance(at) / luminance(found.color);
			if (lit < 0.7f || lit > 1.3f)
				continue;
			++wall;
			cleared += alpha(at, s) < 0.05f ? 1u : 0u;
		}
	check(wall > 100 && (float)cleared > (float)wall * 0.9f, "room: the wall at the key's brightness is removed");
	KeySettings eager = s;
	eager.similarity = 0.10f;
	eager.smoothness = 0.08f;
	eager.luma_tolerance = 0.30f;
	check(alpha(face, eager) < 0.5f, "room fixture: thresholds not held back would take the face (beta267)");
}

void spill_colour_tests()
{
	KeySettings s;
	s.key = {0.0f, 1.0f, 0.0f};
	s.spill = 1.0f;
	const Rgb spilled{0.40f, 0.60f, 0.40f};
	const SpillResult green = suppress_spill(spilled, s);
	s.custom_spill = true;
	s.spill_key = {1.0f, 0.0f, 1.0f};
	const SpillResult magenta = suppress_spill(spilled, s);
	check(green.amount > 0.01f && magenta.amount < 0.0001f && rgb_distance(magenta.color, spilled) < 0.0001f,
	      "a custom spill colour removes that colour's cast, not the key's");
	s.spill_key = {0.0f, 0.9f, 0.1f};
	s.replace_spill = true;
	s.replace = {1.0f, 0.6f, 0.3f};
	const SpillResult warm = suppress_spill(spilled, s);
	check(warm.color.r > green.color.r + 0.02f && std::abs(luminance(warm.color) - luminance(spilled)) < 0.02f,
	      "spill replaced with a warm colour tints warm and keeps brightness");
}

// Key by: Person. The engine runs the shipped model on a photograph (NASA's
// public-domain astronaut portrait, as scikit-image ships it) and is held to
// the mask MediaPipe's own runtime made of the same picture.
std::vector<uint8_t> read_all(const std::string &path)
{
	std::ifstream file(path, std::ios::binary);
	return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

// The pixels of a binary PPM or PGM whose header has no comments.
bool netpbm(const std::vector<uint8_t> &bytes, size_t pixels, size_t channels, const uint8_t *&data)
{
	const size_t want = pixels * channels;
	if (bytes.size() < want + 10)
		return false;
	data = bytes.data() + bytes.size() - want;
	return true;
}

void person_tests()
{
	const std::string root = STAGEKIT_SOURCE_DIR;
	const auto model = read_all(root + "/data/models/person-segmenter.skm");
	stagekit::person::Net net;
	std::string error;
	check(net.load(model.data(), model.size(), error), "the person model loads");
	if (!net.loaded()) {
		std::fprintf(stderr, "  %s\n", error.c_str());
		return;
	}
	check(net.width() == 256 && net.height() == 256, "the person model takes 256 x 256");

	// Damaged files are refused, never half-loaded.
	stagekit::person::Net broken;
	std::vector<uint8_t> cut(model.begin(), model.begin() + std::ptrdiff_t(model.size() / 2));
	check(!broken.load(cut.data(), cut.size(), error) && !broken.loaded(), "a cut model file is refused");
	std::vector<uint8_t> wrong = model;
	wrong[0] = 'X';
	check(!broken.load(wrong.data(), wrong.size(), error), "a file that is no model is refused");
	std::vector<uint8_t> longer = model;
	longer.push_back(0);
	check(!broken.load(longer.data(), longer.size(), error), "a model with bytes after it is refused");

	const auto photo = read_all(root + "/tests/data/person.ppm");
	const auto reference = read_all(root + "/tests/data/person-mediapipe-mask.pgm");
	const uint8_t *pixels = nullptr, *expected = nullptr;
	if (!netpbm(photo, 256 * 256, 3, pixels) || !netpbm(reference, 64 * 64, 1, expected)) {
		check(false, "the person test pictures are there");
		return;
	}
	std::vector<float> rgb(256 * 256 * 3), mask(256 * 256);
	for (size_t i = 0; i < rgb.size(); ++i)
		rgb[i] = float(pixels[i]) / 255.0f;
	double best_ms = 1e9;
	for (int run = 0; run < 3; ++run) {
		const auto start = std::chrono::steady_clock::now();
		net.run(rgb.data(), mask.data());
		best_ms = std::min(
			best_ms,
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
	}
	double total = 0.0, worst = 0.0;
	for (int y = 0; y < 64; ++y)
		for (int x = 0; x < 64; ++x) {
			double sum = 0.0;
			for (int j = 0; j < 4; ++j)
				for (int i = 0; i < 4; ++i)
					sum += mask[size_t(y * 4 + j) * 256 + size_t(x * 4 + i)];
			const double d = std::abs(sum / 16.0 - expected[y * 64 + x] / 255.0);
			total += d;
			worst = std::max(worst, d);
		}
	const double mean = total / 4096.0;
	std::printf("person model: %zu operations, %.1f M multiply-adds, %.1f ms a run here; against MediaPipe "
		    "mean %.4f, worst cell %.3f\n",
		    net.operations(), double(net.multiply_adds()) / 1e6, best_ms, mean, worst);
	check(mean < 0.03, "the person mask matches MediaPipe's own (mean difference under 3%)");
	const auto at = [&](int x, int y) {
		return mask[size_t(y) * 256 + size_t(x)];
	};
	check(at(115, 50) > 0.95f && at(120, 160) > 0.95f, "the face and the chest are the person");
	check(at(10, 10) < 0.05f && at(240, 60) < 0.05f, "the room behind is not");

	// An empty room, an olive wall lit unevenly with a shelf: no person.
	for (int y = 0; y < 256; ++y)
		for (int x = 0; x < 256; ++x) {
			const float light = 0.55f + 0.35f * float(x) / 255.0f - 0.2f * float(y) / 255.0f;
			Rgb c{0.42f * light, 0.40f * light, 0.20f * light};
			if (y > 150 && y < 160 && x > 30 && x < 120)
				c = {0.30f, 0.20f, 0.12f};
			float *p = &rgb[(size_t(y) * 256 + size_t(x)) * 3];
			p[0] = c.r;
			p[1] = c.g;
			p[2] = c.b;
		}
	net.run(rgb.data(), mask.data());
	double empty = 0.0;
	for (float v : mask)
		empty += v;
	empty /= double(mask.size());
	std::printf("person model: an empty olive room reads %.4f person\n", empty);
	check(empty < 0.05, "an empty room has no person in it");
}

int main()
{
	matte_tests();
	spill_tests();
	synthetic_frame_tests();
	detection_tests();
	temporal_tests();
	tuning_tests();
	spill_colour_tests();
	room_tests();
	person_tests();
	if (failures) {
		std::fprintf(stderr, "%u of %u Smart Key math checks failed\n", failures, checks);
		return 1;
	}
	std::printf("ALL PASSED: %u Smart Key math checks, synthetic frames and 10000 colour pairs\n", checks);
	return 0;
}
