/*
StageKit - quality-of-life tools for OBS Studio
Copyright (C) 2026 StageKit contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

// Smart Key's Key by: Person. A worker thread of its own reads the model once
// and runs it on 256 x 256 pictures handed to it from the graphics thread,
// one at a time, as the Detector does: submit and take never wait, the worker
// calls nothing of OBS's but os_fopen and never takes the graphics lock.

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace stagekit::person {

constexpr uint32_t kSize = 256;
constexpr size_t kPixels = size_t(kSize) * kSize;

class Segmenter {
public:
	enum class State { Loading, Ready, Failed };

	// path: the model file (UTF-8). Throws std::system_error when no thread.
	explicit Segmenter(std::string path);
	~Segmenter();
	Segmenter(const Segmenter &) = delete;
	Segmenter &operator=(const Segmenter &) = delete;

	State state() const { return state_; }
	const std::string &error() const { return error_; } // once Failed
	double last_ms() const { return last_ms_; }
	long long runs() const { return runs_; }

	// rgba: kSize x kSize pixels of non-linear, premultiplied RGBA8.
	// A new generation forgets the masks before it (no smoothing across).
	bool submit(const uint8_t *rgba, uint32_t stride, uint64_t generation);
	// The newest mask, coverage 0..255, kSize x kSize. False when none is new.
	bool take(std::array<uint8_t, kPixels> &mask, uint64_t &generation);

private:
	void run();

	std::string path_;
	std::atomic<State> state_{State::Loading};
	std::string error_;
	std::atomic<double> last_ms_{0.0};
	std::atomic<long long> runs_{0};
	std::mutex mutex_;
	std::condition_variable wake_;
	bool stopping_ = false, queued_ = false, result_ready_ = false;
	std::vector<uint8_t> job_;
	uint64_t job_generation_ = 0, result_generation_ = 0;
	std::array<uint8_t, kPixels> result_{};
	std::thread worker_;
};

} // namespace stagekit::person
