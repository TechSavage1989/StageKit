/*
StageKit - quality-of-life tools for OBS Studio
Copyright (C) 2026 StageKit contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include "smart-key-math.hpp"
#include <graphics/graphics.h>

namespace stagekit::smart_key {

struct MatteFrame {
	gs_texture_t *image = nullptr; // sRGB-encoded linear-premultiplied RGBA; bind with texture_srgb
	uint32_t width = 0, height = 0;
	KeySettings key;
};

// The keyer owns alpha generation separately from edge cleanup/composition.
// A future optional segmenter can implement this contract without putting a
// model/runtime dependency into the phase-one filter. Calls and destruction
// require the OBS graphics context. The returned R channel is coverage in [0,1],
// before source alpha, crop and edge controls; it remains valid until next draw.
class MatteProvider {
public:
	virtual ~MatteProvider() = default;
	virtual gs_texture_t *render(const MatteFrame &frame) = 0;
};

} // namespace stagekit::smart_key
