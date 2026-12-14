// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT

#include "alerts.h"

#include <string.h>

namespace alerts {

Alert top(const View& v) {
  Alert a = {0, ""};

  // Rule 1: the server on screen is DOWN (SPEC.md §8): 3 consecutive failed
  // polls, no data getting through.
  if (v.state == ServerState::DOWN) {
    a.level = CRIT;
    strcpy(a.text, "SERVER DOWN");
    return a;
  }

  // Rule 2 (later): request stuck — a request that has been in prefill for
  // far longer than normal (View::prefilling_s). Placeholder: return the
  // most important alert so far once such a rule is implemented.

  // Rule 3 (later): GPU too hot — the engine's GPU temperature above a
  // threshold (the engine has to export it first). Placeholder as rule 2.

  return a;
}

}  // namespace alerts