// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

#include "view.h"

// Alert band (SPEC.md §7.1): when something is wrong, the header's status
// row shows the most important active alert across the full width in the
// theme's warning (WARN) or bad (BAD) colour. Arduino-free, no heap.
namespace alerts {

// Priority order: CRIT wins over WARN; among equal levels the first rule in
// alerts.cpp wins.
enum Level : uint8_t { NONE = 0, WARN = 1, CRIT = 2 };

struct Alert {
  uint8_t level;        // Level
  char text[40];        // shown across the header's status row
};

// Returns the most important active alert for the current view, or NONE.
// Rules are listed in alerts.cpp.
Alert top(const View& v);

// The alert drawn for a synthetic rule the test picks (n <= 0 never
// applies), so the band's colour mapping can be checked for levels no
// current rule produces.
Alert alertForTest(int n, const View& v);

}  // namespace alerts
