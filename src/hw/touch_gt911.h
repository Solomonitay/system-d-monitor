// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>
#include <stdlib.h>

// Minimal polled GT911 driver: INT/RST aren't wired on this board, so we
// probe both I²C addresses and read the first touch point on demand.
namespace touch {

struct Point {
  bool fresh;  // the GT911 had a new report (false: nothing new, keep last state)
  bool down;   // finger on the panel (only meaningful when fresh)
  uint16_t x, y;
};

struct Info {
  uint8_t addr;          // 0x5D or 0x14, 0 if not found
  char product[5];       // "911" on a healthy chip
  uint16_t max_x, max_y; // resolution from the GT911 config block
};

// Gesture thresholds and classification (touch → UI action, Arduino-free).
constexpr int TAP_MAX_MOVE = 24;
constexpr uint32_t TAP_MAX_MS = 500;
constexpr int SWIPE_MIN_PX = 60;
constexpr uint32_t SWIPE_MAX_MS = 600;

enum class Gesture : uint8_t { NONE, TAP, SWIPE_LEFT, SWIPE_RIGHT };

// dx/dy: finger displacement, dt_ms: press duration. A tap is a short, still
// press; a swipe is a long horizontal move (dominant over vertical).
inline Gesture classify(int dx, int dy, uint32_t dt_ms) {
  int adx = abs(dx), ady = abs(dy);
  if (adx + ady < TAP_MAX_MOVE && dt_ms <= TAP_MAX_MS) return Gesture::TAP;
  if (adx >= SWIPE_MIN_PX && 2 * adx >= 3 * ady && dt_ms <= SWIPE_MAX_MS)
    return dx < 0 ? Gesture::SWIPE_LEFT : Gesture::SWIPE_RIGHT;
  return Gesture::NONE;
}

bool begin(Info* info);  // false if no GT911 answers
Point read();            // call at ~30 Hz

}  // namespace touch
