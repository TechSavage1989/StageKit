/*
StageKit - quality-of-life tools for OBS Studio
Copyright (C) 2026 StageKit contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include <cstdint>

namespace stagekit {

inline constexpr const char *kSmartKeyId = "stagekit_smart_key";

// What the key colour is taken from (saved by number, append-only).
enum class KeyMode : int { Automatic = 0, Green = 1, Blue = 2, Chosen = 3 };

// How quickly the key follows a change of lighting (saved by number,
// append-only).
enum class KeyFollow : int { Off = 0, Slow = 1, Normal = 2, Fast = 3 };

// Finds the screen's colour in a small picture (RGBA, premultiplied, rows
// `stride` bytes apart): the most common strong hue, the edges of the
// picture counting more (the screen is round the subject). With Green or
// Blue only hues near that one count. False when no screen is found.
bool find_key_colour(const uint8_t *rgba, uint32_t w, uint32_t h, uint32_t stride, KeyMode mode, float out_rgb[3]);

void register_smart_key();

} // namespace stagekit
