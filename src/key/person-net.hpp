/*
StageKit - quality-of-life tools for OBS Studio
Copyright (C) 2026 StageKit contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

// A small CPU engine for one kind of network: StageKit's person segmenter
// (data/models/person-segmenter.skm, written by scripts/make-person-model.py
// from MediaPipe's selfie segmenter). It knows the operations that network
// uses and nothing else, calls no OBS API and allocates nothing while it runs,
// so the tests can run it without OBS and a worker thread can run it beside
// OBS's own threads.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace stagekit::person {

class Net {
public:
	// Reads a .skm file's bytes. On failure says why and stays unloaded.
	bool load(const uint8_t *bytes, size_t size, std::string &error);
	bool loaded() const { return !ops_.empty(); }
	uint32_t width() const { return in_w_; }
	uint32_t height() const { return in_h_; }

	// rgb: width() x height() pixels, three floats each in 0..1, rows from the
	// top. coverage: width() x height() floats, 1 where a person is.
	void run(const float *rgb, float *coverage);

	// Operations, for the tests: how many, and how many multiply-adds a run.
	size_t operations() const { return ops_.size(); }
	uint64_t multiply_adds() const { return macs_; }

private:
	struct Shape {
		uint32_t h = 0, w = 0, c = 0;
		size_t size() const { return size_t(h) * w * c; }
	};
	struct Op {
		uint32_t type = 0, act = 0;
		std::vector<uint32_t> ins;
		uint32_t out = 0;
		uint32_t stride = 1, kh = 1, kw = 1, pad_top = 0, pad_left = 0;
		std::vector<float> weights, bias;
		std::vector<uint32_t> release; // buffers no later operation reads
	};

	void conv(const Op &op);
	void depthwise(const Op &op);
	void mean(const Op &op);
	void add(const Op &op);
	void mul(const Op &op);
	void upsample(const Op &op);
	void deconv(const Op &op);
	void activate(const Op &op);

	uint32_t in_h_ = 0, in_w_ = 0, in_c_ = 0, input_ = 0, output_ = 0;
	uint64_t macs_ = 0;
	std::vector<Shape> shapes_;
	std::vector<Op> ops_;
	std::vector<int> slot_of_;                // tensor -> buffer, chosen at load
	std::vector<std::vector<float>> buffers_; // reused between tensors that do not live together
	std::vector<float> acc_;
	std::vector<float *> data_; // tensor -> its buffer for this run
};

} // namespace stagekit::person
