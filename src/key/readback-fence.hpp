/*
StageKit - quality-of-life tools for OBS Studio
Copyright (C) 2026 StageKit contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include <memory>

namespace stagekit::smart_key {

// libobs' staging map can wait for the GPU. Insert one fence immediately after
// gs_stage_texture, and map that surface only after poll returns Ready. Every
// method, including construction and destruction, needs the OBS graphics context.
class ReadbackFence final {
public:
	enum class State { Pending, Ready, Failed };

	ReadbackFence();
	~ReadbackFence();
	ReadbackFence(const ReadbackFence &) = delete;
	ReadbackFence &operator=(const ReadbackFence &) = delete;

	// Submits the completion token without waiting. Do not overwrite a pending
	// sample: reset it first if its result is deliberately being discarded.
	bool insert();
	// One nonblocking query. Failed also means no token has been inserted.
	State poll();
	// Discards the token, even if pending. It never makes a failed backend usable.
	void reset();
	bool supported() const;

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};

} // namespace stagekit::smart_key
