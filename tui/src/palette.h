// SPDX-License-Identifier: MIT
// Palettes for the terminal dashboard: the firmware's own themes (the six original ones and the btop
// ones, straight from src/gfx), any btop .theme file mapped with the firmware's rules, and the active
// Omarchy theme.
#pragma once
#include <map>
#include <string>
#include <vector>

#include "canvas.h"

namespace tui {

using KeyVals = std::map<std::string, std::string>;

// "#rrggbb", "rrggbb", or btop's "#gg" grey shorthand. False for anything else.
bool parseHex(const std::string& v, Rgb& out);

// WCAG contrast ratio of two colours, 1 to 21.
double contrast(Rgb a, Rgb b);
// c mixed towards `towards` just enough to reach `target` contrast on bg (tools/themes/import_btop.py's lift).
Rgb lift(Rgb c, Rgb towards, Rgb bg, double target);

// One of the firmware's themes (theme::get(index)), its RGB565 values widened to 24 bits.
Palette fromFirmware(int index);

// `theme[key]="value"` pairs of a btop .theme file.
KeyVals parseBtopTheme(const std::string& text);
// btop's built-in defaults, in the list format of third_party/btop/default_theme.txt.
KeyVals parseBtopDefaults(const std::string& text);
// The defaults compiled into this program (that same file).
const KeyVals& btopDefaults();
// A btop theme as the firmware's roles: a port of resolve() in tools/themes/import_btop.py, so a theme
// read here looks as it would after being imported for the screen. Keys the theme lacks come from
// `defaults`.
Palette fromBtop(const KeyVals& theme, const KeyVals& defaults, const std::string& name);

// `key = "value"` pairs of an Omarchy colors.toml.
KeyVals parseColorsToml(const std::string& text);
// An Omarchy palette (colors.toml) as roles. False if it lacks a background or a foreground.
bool fromOmarchyColors(const KeyVals& colors, const std::string& name, Palette& out);

// Filled state badges and alert bands (state colour behind dark ink) and a lit header while busy,
// waiting or failing: what the firmware's original themes do. Applied to palettes read from Omarchy.
void emphasise(Palette& p);

struct OmarchyTheme {
  bool found = false;
  std::string dir;     // the current-theme directory that was read
  std::string source;  // "colors.toml" or "btop.theme"
  std::string stamp;   // changes when the theme does (name, file size and time)
  Palette palette;
};
// Where Omarchy keeps the current theme, newest layout first, given $HOME and $XDG_STATE_HOME ("" if unset).
std::vector<std::string> omarchyThemeDirs(const std::string& home, const std::string& xdg_state);
// What changes when the current theme does; "" when no Omarchy theme is there. Cheap: stat only.
std::string omarchyStamp(const std::string& home, const std::string& xdg_state);
// The active Omarchy theme. found == false, silently, when there is none or it cannot be read.
OmarchyTheme loadOmarchy(const std::string& home, const std::string& xdg_state);

}  // namespace tui
