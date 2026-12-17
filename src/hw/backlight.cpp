// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT

#include "backlight.h"

#include <Arduino.h>

#include "board_pins.h"

namespace backlight {

namespace {
// 1 kHz: at 20 kHz the LEDC channel never starts on this board (duty and
// frequency read back 0) and the screen stays black; 1 kHz and 200 Hz
// work (display diag round 4, 2026-11-01).
constexpr uint32_t PWM_HZ = 1000;
constexpr uint8_t PWM_BITS = 8;
uint8_t g_level = 0;  // what the PWM holds now
uint8_t g_from = 0, g_to = 0;
uint32_t g_t0 = 0, g_ms = 0;
bool g_ramping = false;
}  // namespace

void begin() {
  ledcAttach(pins::BACKLIGHT, PWM_HZ, PWM_BITS);
  ledcWrite(pins::BACKLIGHT, g_level = 0);
}

void set(uint8_t level) {
  g_ramping = false;
  if (level == g_level) return;
  ledcWrite(pins::BACKLIGHT, g_level = level);
}

void fadeTo(uint8_t level, uint32_t ms) {
  if (ms == 0 || level == g_level) return set(level);
  g_from = g_level;
  g_to = level;
  g_t0 = millis();
  g_ms = ms;
  g_ramping = true;
}

void tick(uint32_t now_ms) {
  if (!g_ramping) return;
  const uint8_t v = rampLevel(g_from, g_to, now_ms - g_t0, g_ms);
  if (v == g_to) g_ramping = false;
  if (v != g_level) ledcWrite(pins::BACKLIGHT, g_level = v);
}

}  // namespace backlight
