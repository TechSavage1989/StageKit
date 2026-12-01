/*
StageKit - quality-of-life tools for OBS Studio
Copyright (C) 2026 StageKit contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "person-segmenter.hpp"
#include "person-net.hpp"

#include <util/platform.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace stagekit::person {

namespace {

bool read_file(const std::string &path, std::vector<uint8_t> &bytes)
{
	FILE *file = os_fopen(path.c_str(), "rb");
	if (!file)
		return false;
	uint8_t chunk[65536];
	size_t got = 0;
	while ((got = fread(chunk, 1, sizeof(chunk), file)) > 0) {
		bytes.insert(bytes.end(), chunk, chunk + got);
		if (bytes.size() > (size_t(16) << 20))
			break;
	}
	fclose(file);
	return !bytes.empty() && bytes.size() <= (size_t(16) << 20);
}

} // namespace

Segmenter::Segmenter(std::string path) : path_(std::move(path)), job_(kPixels * 4, 0)
{
	worker_ = std::thread([this] { run(); });
}

Segmenter::~Segmenter()
{
	{
		std::lock_guard lock(mutex_);
		stopping_ = true;
	}
	wake_.notify_one();
	worker_.join();
}

bool Segmenter::submit(const uint8_t *rgba, uint32_t stride, uint64_t generation)
{
	if (state_ != State::Ready)
		return false;
	std::unique_lock lock(mutex_, std::try_to_lock);
	if (!lock || queued_)
		return false;
	for (uint32_t y = 0; y < kSize; ++y)
		std::memcpy(job_.data() + size_t(y) * kSize * 4, rgba + size_t(y) * stride, size_t(kSize) * 4);
	job_generation_ = generation;
	queued_ = true;
	wake_.notify_one();
	return true;
}

bool Segmenter::take(std::array<uint8_t, kPixels> &mask, uint64_t &generation)
{
	std::unique_lock lock(mutex_, std::try_to_lock);
	if (!lock || !result_ready_)
		return false;
	mask = result_;
	generation = result_generation_;
	result_ready_ = false;
	return true;
}

void Segmenter::run()
{
	Net net;
	{
		std::vector<uint8_t> bytes;
		std::string why;
		if (!read_file(path_, bytes))
			why = "cannot read " + path_;
		else if (!net.load(bytes.data(), bytes.size(), why))
			why += " in " + path_;
		else if (net.width() != kSize || net.height() != kSize)
			why = "the model is not 256 x 256";
		if (!why.empty()) {
			error_ = why;
			state_ = State::Failed;
			return;
		}
	}
	state_ = State::Ready;
	std::vector<uint8_t> pixels(kPixels * 4);
	std::vector<float> rgb(kPixels * 3), coverage(kPixels), smooth(kPixels, 0.0f);
	uint64_t smoothed_for = UINT64_MAX;
	std::array<uint8_t, kPixels> out{};
	for (;;) {
		uint64_t generation = 0;
		{
			std::unique_lock lock(mutex_);
			wake_.wait(lock, [this] { return stopping_ || queued_; });
			if (stopping_)
				return;
			pixels.swap(job_);
			generation = job_generation_;
			queued_ = false;
		}
		// The thumbnail is premultiplied; the model wants the colour itself.
		for (size_t i = 0; i < kPixels; ++i) {
			const uint8_t *p = pixels.data() + i * 4;
			const float a = float(p[3]) / 255.0f;
			const float scale = a > 0.004f ? 1.0f / (255.0f * a) : 0.0f;
			for (int k = 0; k < 3; ++k)
				rgb[i * 3 + size_t(k)] = std::min(float(p[k]) * scale, 1.0f);
		}
		const auto start = std::chrono::steady_clock::now();
		net.run(rgb.data(), coverage.data());
		last_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
		++runs_;
		// Steady where little changes (the model's flicker on still edges),
		// at once where much does (someone moving).
		const bool fresh = smoothed_for != generation;
		smoothed_for = generation;
		for (size_t i = 0; i < kPixels; ++i) {
			const float now = std::isfinite(coverage[i]) ? std::clamp(coverage[i], 0.0f, 1.0f) : 0.0f;
			if (fresh) {
				smooth[i] = now;
			} else {
				const float d = now - smooth[i];
				smooth[i] += d * std::clamp(std::abs(d) * 3.0f, 0.4f, 1.0f);
			}
			out[i] = uint8_t(std::lround(smooth[i] * 255.0f));
		}
		std::lock_guard lock(mutex_);
		result_ = out;
		result_generation_ = generation;
		result_ready_ = true;
	}
}

} // namespace stagekit::person
