// SPDX-License-Identifier: MIT
#pragma once
#include <string>

#include "gfx/grid.h"
#include "gfx/theme.h"

// Terminal mirror: the firmware's Grid as text, one terminal column per grid column.
// Same glyph rules as Grid::dump() (2x text -> fullwidth form in its top-left cell, nothing in its
// top-right cell, a space in the bottom two; pixel bars -> the block element for the tallest bar;
// sprites -> U+2588 in the sprite colour). Returns GRID_ROWS lines, each ending "\n".
// colour=true: 24-bit SGR codes (only emitted when fg/bg change; each line ends with "\x1b[0m");
// colour=false: plain text, no escape bytes at all.
std::string ansiGrid(const Grid& g, const theme::Theme& t, bool colour);
