// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT

#include "theme.h"

#include <string.h>

#include "themes_btop.h"
#include "themes_original.h"

namespace theme {

// Index order: the btop themes (SYSTEM-D first), then the original themes.
int count() { return BTOP_COUNT + ORIGINAL_COUNT; }

const Theme& get(int index) {
  index %= count();
  if (index < 0) index += count();
  if (index < BTOP_COUNT) return BTOP_THEMES[index];
  return ORIGINAL_THEMES[index - BTOP_COUNT];
}

// The Settings menu's sections, in menu order. A new original theme only
// needs a line in tools/themes/original_themes.py: it lands in "Original".
namespace {
const Section SECTIONS[] = {
    {"Original", BTOP_COUNT, ORIGINAL_COUNT},  // this fork's own themes
    {"btop", 0, BTOP_COUNT},                   // SYSTEM-D (btop's Default) + btop's bundled themes
};
constexpr int SECTION_COUNT = sizeof SECTIONS / sizeof SECTIONS[0];
}  // namespace

int sectionCount() { return SECTION_COUNT; }
const Section& section(int s) { return SECTIONS[s < 0 ? 0 : s >= SECTION_COUNT ? SECTION_COUNT - 1 : s]; }
int sectionOf(int index) {
  for (int s = 0; s < SECTION_COUNT; s++)
    if (index >= SECTIONS[s].first && index < SECTIONS[s].first + SECTIONS[s].count) return s;
  return 0;
}

int find(const char* name) {
  for (int i = 0; i < count(); i++)
    if (name && strcmp(get(i).name, name) == 0) return i;
  // Unknown name (first boot, or a theme that no longer exists): default.
  for (int i = 0; i < count(); i++)
    if (strcmp(get(i).name, DEFAULT_NAME) == 0) return i;
  return 0;
}

}  // namespace theme
