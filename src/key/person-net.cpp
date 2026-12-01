/*
StageKit - quality-of-life tools for OBS Studio
Copyright (C) 2026 StageKit contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "person-net.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace stagekit::person {

namespace {

// Operation and activation numbers of the .skm layout (scripts/make-person-model.py).
enum : uint32_t { kConv = 1, kDepthwise = 2, kMean = 3, kAdd = 4, kMul = 5, kUpsample = 6, kDeconv = 7 };
enum : uint32_t { kNone = 0, kRelu = 1, kHardSwish = 2, kSigmoid = 3 };

class Reader {
public:
	Reader(const uint8_t *bytes, size_t size) : p_(bytes), end_(bytes + size) {}
	bool u32(uint32_t &value)
	{
		if (size_t(end_ - p_) < 4)
			return false;
		value = uint32_t(p_[0]) | (uint32_t(p_[1]) << 8) | (uint32_t(p_[2]) << 16) | (uint32_t(p_[3]) << 24);
		p_ += 4;
		return true;
	}
	bool floats(std::vector<float> &out)
	{
		uint32_t count = 0;
		if (!u32(count) || size_t(end_ - p_) / 4 < count)
			return false;
		out.resize(count);
		for (uint32_t i = 0; i < count; ++i) {
			uint32_t bits = 0;
			u32(bits);
			std::memcpy(&out[i], &bits, 4);
			if (!std::isfinite(out[i]))
				return false;
		}
		return true;
	}
	bool done() const { return p_ == end_; }

private:
	const uint8_t *p_, *end_;
};

inline float hard_swish(float x)
{
	return x * std::min(std::max(x + 3.0f, 0.0f), 6.0f) * (1.0f / 6.0f);
}

inline float sigmoid(float x)
{
	return 1.0f / (1.0f + std::exp(-std::min(std::max(x, -30.0f), 30.0f)));
}

} // namespace

bool Net::load(const uint8_t *bytes, size_t size, std::string &error)
{
	*this = Net();
	if (size < 4 || std::memcmp(bytes, "SKNN", 4) != 0) {
		error = "not a StageKit network";
		return false;
	}
	Reader body(bytes + 4, size - 4);
	uint32_t version = 0, tensors = 0, count = 0;
	if (!body.u32(version) || version != 1 || !body.u32(in_h_) || !body.u32(in_w_) || !body.u32(in_c_) ||
	    !body.u32(tensors) || !body.u32(count) || !body.u32(input_) || !body.u32(output_) || in_c_ != 3 || !in_h_ ||
	    !in_w_ || in_h_ > 1024 || in_w_ > 1024 || !tensors || tensors > 4096 || !count || count > 4096 ||
	    input_ >= tensors || output_ >= tensors) {
		error = "unreadable header";
		*this = Net();
		return false;
	}
	shapes_.resize(tensors);
	for (auto &s : shapes_)
		if (!body.u32(s.h) || !body.u32(s.w) || !body.u32(s.c) || !s.h || !s.w || !s.c || s.h > 4096 ||
		    s.w > 4096 || s.c > 4096 || s.size() > (size_t(1) << 26)) {
			error = "unreadable tensor";
			*this = Net();
			return false;
		}
	const auto bad = [&](const char *why) {
		error = why;
		*this = Net();
		return false;
	};
	if (shapes_[input_].h != in_h_ || shapes_[input_].w != in_w_ || shapes_[input_].c != 3 ||
	    shapes_[output_].h != in_h_ || shapes_[output_].w != in_w_ || shapes_[output_].c != 1)
		return bad("input or output of the wrong size");
	std::vector<bool> made(tensors, false);
	made[input_] = true;
	for (uint32_t i = 0; i < count; ++i) {
		Op op;
		uint32_t n = 0;
		if (!body.u32(op.type) || !body.u32(op.act) || !body.u32(n) || n < 1 || n > 2)
			return bad("unreadable operation");
		op.ins.resize(n);
		for (auto &t : op.ins)
			if (!body.u32(t) || t >= tensors || !made[t])
				return bad("operation reads a tensor not made yet");
		uint32_t extra = 0;
		if (!body.u32(op.out) || op.out >= tensors || made[op.out] || !body.u32(op.stride) ||
		    !body.u32(op.kh) || !body.u32(op.kw) || !body.u32(op.pad_top) || !body.u32(op.pad_left) ||
		    !body.u32(extra) || !body.floats(op.weights) || !body.floats(op.bias) || op.act > kSigmoid)
			return bad("unreadable operation");
		made[op.out] = true;
		const Shape &a = shapes_[op.ins[0]], &o = shapes_[op.out];
		const Shape *b = n > 1 ? &shapes_[op.ins[1]] : nullptr;
		switch (op.type) {
		case kConv:
		case kDepthwise: {
			if (n != 1 || !op.stride || op.stride > 4 || !op.kh || !op.kw || op.kh > 7 || op.kw > 7 ||
			    op.pad_top >= op.kh || op.pad_left >= op.kw || op.bias.size() != o.c)
				return bad("bad convolution");
			if ((o.h - 1) * op.stride + op.kh < a.h + op.pad_top ||
			    (o.w - 1) * op.stride + op.kw < a.w + op.pad_left)
				return bad("bad convolution size");
			const size_t want = op.type == kConv ? size_t(o.c) * op.kh * op.kw * a.c
							     : size_t(op.kh) * op.kw * a.c;
			if (op.weights.size() != want || (op.type == kDepthwise && a.c != o.c))
				return bad("bad convolution weights");
			macs_ += uint64_t(want) * o.h * o.w;
			break;
		}
		case kMean:
			if (n != 1 || o.h != 1 || o.w != 1 || o.c != a.c)
				return bad("bad mean");
			break;
		case kAdd:
			if (n != 2 || a.h != b->h || a.w != b->w || a.c != b->c || o.h != a.h || o.w != a.w ||
			    o.c != a.c)
				return bad("bad add");
			break;
		case kMul:
			if (n != 2 || b->c != a.c || !((b->h == 1 && b->w == 1) || (b->h == a.h && b->w == a.w)) ||
			    o.h != a.h || o.w != a.w || o.c != a.c)
				return bad("bad multiply");
			break;
		case kUpsample:
			if (n != 1 || o.h != a.h * 2 || o.w != a.w * 2 || o.c != a.c)
				return bad("bad upsample");
			break;
		case kDeconv:
			if (n != 1 || o.h != a.h * 2 || o.w != a.w * 2 || op.weights.size() != size_t(o.c) * 4 * a.c ||
			    op.bias.size() != o.c)
				return bad("bad transposed convolution");
			macs_ += uint64_t(op.weights.size()) * a.h * a.w;
			break;
		default:
			return bad("unknown operation");
		}
		if (op.type == kConv && op.weights.size() != size_t(o.c) * op.kh * op.kw * a.c)
			return bad("bad convolution weights");
		// Weights as the inner loops read them: by input channel, then output.
		if (op.type == kConv || op.type == kDeconv) {
			const uint32_t taps = op.type == kConv ? op.kh * op.kw : 4;
			std::vector<float> t(op.weights.size());
			for (uint32_t oc = 0; oc < o.c; ++oc)
				for (uint32_t k = 0; k < taps; ++k)
					for (uint32_t ic = 0; ic < a.c; ++ic)
						t[(size_t(k) * a.c + ic) * o.c + oc] =
							op.weights[(size_t(oc) * taps + k) * a.c + ic];
			op.weights.swap(t);
		}
		ops_.push_back(std::move(op));
	}
	if (!body.done() || !made[output_])
		return bad("trailing or missing data");

	// Buffers: a tensor lives from the operation that makes it to the last
	// that reads it; tensors that do not live together share a buffer.
	std::vector<int> last(tensors, -1);
	for (size_t i = 0; i < ops_.size(); ++i)
		for (uint32_t t : ops_[i].ins)
			last[t] = int(i);
	last[output_] = int(ops_.size());
	slot_of_.assign(tensors, -1);
	std::vector<size_t> capacity;
	std::vector<bool> busy;
	const auto take = [&](uint32_t t) {
		const size_t need = shapes_[t].size();
		// The smallest free buffer large enough, else the largest free one
		// (it grows), else a new one.
		int best = -1;
		for (size_t s = 0; s < capacity.size(); ++s) {
			if (busy[s])
				continue;
			if (best < 0) {
				best = int(s);
				continue;
			}
			const bool fits = capacity[s] >= need, best_fits = capacity[best] >= need;
			if ((fits && !best_fits) || (fits && best_fits && capacity[s] < capacity[best]) ||
			    (!fits && !best_fits && capacity[s] > capacity[best]))
				best = int(s);
		}
		if (best < 0) {
			best = int(capacity.size());
			capacity.push_back(0);
			busy.push_back(false);
		}
		capacity[best] = std::max(capacity[best], need);
		busy[best] = true;
		slot_of_[t] = best;
	};
	take(input_);
	for (size_t i = 0; i < ops_.size(); ++i) {
		take(ops_[i].out);
		for (uint32_t t : ops_[i].ins)
			if (last[t] == int(i) && t != output_) {
				busy[slot_of_[t]] = false;
				// Same tensor read twice: free once.
				last[t] = -2;
			}
		if (last[ops_[i].out] < 0)
			busy[slot_of_[ops_[i].out]] = false;
	}
	buffers_.resize(capacity.size());
	for (size_t s = 0; s < capacity.size(); ++s)
		buffers_[s].assign(capacity[s], 0.0f);
	data_.resize(tensors);
	for (uint32_t t = 0; t < tensors; ++t)
		data_[t] = slot_of_[t] >= 0 ? buffers_[slot_of_[t]].data() : nullptr;
	uint32_t widest = 1;
	for (const auto &s : shapes_)
		widest = std::max(widest, s.c);
	acc_.assign(widest, 0.0f);
	error.clear();
	return true;
}

void Net::run(const float *rgb, float *coverage)
{
	if (!loaded())
		return;
	std::memcpy(data_[input_], rgb, sizeof(float) * shapes_[input_].size());
	for (const Op &op : ops_) {
		switch (op.type) {
		case kConv:
			conv(op);
			break;
		case kDepthwise:
			depthwise(op);
			break;
		case kMean:
			mean(op);
			break;
		case kAdd:
			add(op);
			break;
		case kMul:
			mul(op);
			break;
		case kUpsample:
			upsample(op);
			break;
		case kDeconv:
			deconv(op);
			break;
		}
		activate(op);
	}
	std::memcpy(coverage, data_[output_], sizeof(float) * shapes_[output_].size());
}

void Net::conv(const Op &op)
{
	const Shape &a = shapes_[op.ins[0]], &o = shapes_[op.out];
	const float *x = data_[op.ins[0]];
	float *y = data_[op.out];
	const uint32_t ic = a.c, oc = o.c;
	float *acc = acc_.data();
	if (op.kh == 1 && op.kw == 1 && op.stride == 1) {
		const size_t pixels = size_t(o.h) * o.w;
		for (size_t p = 0; p < pixels; ++p) {
			const float *in = x + p * ic;
			std::memcpy(acc, op.bias.data(), sizeof(float) * oc);
			for (uint32_t i = 0; i < ic; ++i) {
				const float v = in[i];
				const float *w = op.weights.data() + size_t(i) * oc;
				for (uint32_t k = 0; k < oc; ++k)
					acc[k] += v * w[k];
			}
			std::memcpy(y + p * oc, acc, sizeof(float) * oc);
		}
		return;
	}
	for (uint32_t oy = 0; oy < o.h; ++oy)
		for (uint32_t ox = 0; ox < o.w; ++ox) {
			std::memcpy(acc, op.bias.data(), sizeof(float) * oc);
			for (uint32_t ky = 0; ky < op.kh; ++ky) {
				const int sy = int(oy * op.stride + ky) - int(op.pad_top);
				if (sy < 0 || sy >= int(a.h))
					continue;
				for (uint32_t kx = 0; kx < op.kw; ++kx) {
					const int sx = int(ox * op.stride + kx) - int(op.pad_left);
					if (sx < 0 || sx >= int(a.w))
						continue;
					const float *in = x + (size_t(sy) * a.w + size_t(sx)) * ic;
					const float *w = op.weights.data() + size_t(ky * op.kw + kx) * ic * oc;
					for (uint32_t i = 0; i < ic; ++i) {
						const float v = in[i];
						const float *wi = w + size_t(i) * oc;
						for (uint32_t k = 0; k < oc; ++k)
							acc[k] += v * wi[k];
					}
				}
			}
			std::memcpy(y + (size_t(oy) * o.w + ox) * oc, acc, sizeof(float) * oc);
		}
}

void Net::depthwise(const Op &op)
{
	const Shape &a = shapes_[op.ins[0]], &o = shapes_[op.out];
	const float *x = data_[op.ins[0]];
	float *y = data_[op.out];
	const uint32_t c = o.c;
	for (uint32_t oy = 0; oy < o.h; ++oy)
		for (uint32_t ox = 0; ox < o.w; ++ox) {
			float *out = y + (size_t(oy) * o.w + ox) * c;
			std::memcpy(out, op.bias.data(), sizeof(float) * c);
			for (uint32_t ky = 0; ky < op.kh; ++ky) {
				const int sy = int(oy * op.stride + ky) - int(op.pad_top);
				if (sy < 0 || sy >= int(a.h))
					continue;
				for (uint32_t kx = 0; kx < op.kw; ++kx) {
					const int sx = int(ox * op.stride + kx) - int(op.pad_left);
					if (sx < 0 || sx >= int(a.w))
						continue;
					const float *in = x + (size_t(sy) * a.w + size_t(sx)) * c;
					const float *w = op.weights.data() + size_t(ky * op.kw + kx) * c;
					for (uint32_t k = 0; k < c; ++k)
						out[k] += in[k] * w[k];
				}
			}
		}
}

void Net::mean(const Op &op)
{
	const Shape &a = shapes_[op.ins[0]];
	const float *x = data_[op.ins[0]];
	float *y = data_[op.out];
	std::vector<double> sum(a.c, 0.0);
	const size_t pixels = size_t(a.h) * a.w;
	for (size_t p = 0; p < pixels; ++p)
		for (uint32_t k = 0; k < a.c; ++k)
			sum[k] += x[p * a.c + k];
	for (uint32_t k = 0; k < a.c; ++k)
		y[k] = float(sum[k] / double(pixels));
}

void Net::add(const Op &op)
{
	const size_t n = shapes_[op.out].size();
	const float *a = data_[op.ins[0]], *b = data_[op.ins[1]];
	float *y = data_[op.out];
	for (size_t i = 0; i < n; ++i)
		y[i] = a[i] + b[i];
}

void Net::mul(const Op &op)
{
	const Shape &o = shapes_[op.out], &bs = shapes_[op.ins[1]];
	const float *a = data_[op.ins[0]], *b = data_[op.ins[1]];
	float *y = data_[op.out];
	if (bs.h == 1 && bs.w == 1) {
		const size_t pixels = size_t(o.h) * o.w;
		for (size_t p = 0; p < pixels; ++p)
			for (uint32_t k = 0; k < o.c; ++k)
				y[p * o.c + k] = a[p * o.c + k] * b[k];
	} else {
		for (size_t i = 0; i < o.size(); ++i)
			y[i] = a[i] * b[i];
	}
}

// Doubling, with half-pixel centres (TensorFlow's half_pixel_centers).
void Net::upsample(const Op &op)
{
	const Shape &a = shapes_[op.ins[0]], &o = shapes_[op.out];
	const float *x = data_[op.ins[0]];
	float *y = data_[op.out];
	const auto source = [](uint32_t d, uint32_t n, uint32_t &i0, uint32_t &i1, float &f) {
		const float s = std::max((float(d) + 0.5f) * 0.5f - 0.5f, 0.0f);
		i0 = uint32_t(s);
		i1 = std::min(i0 + 1, n - 1);
		f = s - float(i0);
	};
	for (uint32_t oy = 0; oy < o.h; ++oy) {
		uint32_t y0, y1;
		float fy;
		source(oy, a.h, y0, y1, fy);
		for (uint32_t ox = 0; ox < o.w; ++ox) {
			uint32_t x0, x1;
			float fx;
			source(ox, a.w, x0, x1, fx);
			const float *p00 = x + (size_t(y0) * a.w + x0) * a.c, *p01 = x + (size_t(y0) * a.w + x1) * a.c;
			const float *p10 = x + (size_t(y1) * a.w + x0) * a.c, *p11 = x + (size_t(y1) * a.w + x1) * a.c;
			float *out = y + (size_t(oy) * o.w + ox) * o.c;
			for (uint32_t k = 0; k < o.c; ++k) {
				const float top = p00[k] + (p01[k] - p00[k]) * fx;
				const float bottom = p10[k] + (p11[k] - p10[k]) * fx;
				out[k] = top + (bottom - top) * fy;
			}
		}
	}
}

// A 2 x 2 transposed convolution with stride 2: each input pixel makes the
// 2 x 2 block of output pixels over it.
void Net::deconv(const Op &op)
{
	const Shape &a = shapes_[op.ins[0]], &o = shapes_[op.out];
	const float *x = data_[op.ins[0]];
	float *y = data_[op.out];
	const uint32_t ic = a.c, oc = o.c;
	float *acc = acc_.data();
	for (uint32_t iy = 0; iy < a.h; ++iy)
		for (uint32_t ix = 0; ix < a.w; ++ix) {
			const float *in = x + (size_t(iy) * a.w + ix) * ic;
			for (uint32_t k = 0; k < 4; ++k) {
				std::memcpy(acc, op.bias.data(), sizeof(float) * oc);
				const float *w = op.weights.data() + size_t(k) * ic * oc;
				for (uint32_t i = 0; i < ic; ++i) {
					const float v = in[i];
					for (uint32_t m = 0; m < oc; ++m)
						acc[m] += v * w[size_t(i) * oc + m];
				}
				const uint32_t oy = iy * 2 + k / 2, ox = ix * 2 + k % 2;
				std::memcpy(y + (size_t(oy) * o.w + ox) * oc, acc, sizeof(float) * oc);
			}
		}
}

void Net::activate(const Op &op)
{
	if (op.act == kNone)
		return;
	float *y = data_[op.out];
	const size_t n = shapes_[op.out].size();
	switch (op.act) {
	case kRelu:
		for (size_t i = 0; i < n; ++i)
			y[i] = std::max(y[i], 0.0f);
		break;
	case kHardSwish:
		for (size_t i = 0; i < n; ++i)
			y[i] = hard_swish(y[i]);
		break;
	case kSigmoid:
		for (size_t i = 0; i < n; ++i)
			y[i] = sigmoid(y[i]);
		break;
	}
}

} // namespace stagekit::person
