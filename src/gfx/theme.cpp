// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT

#include "theme.h"

#include <string.h>

#include "themes_btop.h"
#include "themes_original.h"

namespace theme {

// List order: SYSTEM-D (btop's Default), the original themes, then the
// other btop themes.
int count() { return BTOP_COUNT + ORIGINAL_COUNT; }

const Theme& get(int index) {
  index %= count();
  if (index < 0) index += count();
  if (index == 0) return BTOP_THEMES[0];
  if (index <= ORIGINAL_COUNT) return ORIGINAL_THEMES[index - 1];
  return BTOP_THEMES[index - ORIGINAL_COUNT];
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
