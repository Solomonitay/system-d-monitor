// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

namespace backlight {

// LEDC PWM on GPIO38 at 1 kHz, starts off. Call after panel::begin().
void begin();
void set(uint8_t level);      // 0 = off … 255 = full, at once (cancels a fade)

// Smooth wake / sleep / brightness changes: fadeTo() starts a linear ramp of the PWM duty over
// `ms` and tick() (call every loop) steps it. set() or another fadeTo() replaces it.
constexpr uint32_t FADE_MS = 250;
void fadeTo(uint8_t level, uint32_t ms = FADE_MS);
void tick(uint32_t now_ms);

// The duty `elapsed` ms into a ramp from `from` to `to` that takes `dur` ms (pure; host-testable).
constexpr uint8_t rampLevel(uint8_t from, uint8_t to, uint32_t elapsed, uint32_t dur) {
  return elapsed >= dur ? to : (uint8_t)((int32_t)from + ((int32_t)to - (int32_t)from) * (int32_t)elapsed / (int32_t)dur);
}

}  // namespace backlight
