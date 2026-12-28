// SPDX-License-Identifier: MIT
#include "palette.h"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace tui {

namespace {

const char* const BTOP_DEFAULT_TEXT =
#include "btop_default.inc"
    ;

const Rgb BRAND_RED{0xFF, 0x3B, 0x30}, STATE_GREEN{0x34, 0xC7, 0x59}, STATE_ORANGE{0xFF, 0x95, 0x00}, STATE_BLUE{0x28, 0x7C, 0xFF};

double luminance(Rgb c) {
  const auto lin = [](double x) {
    x /= 255;
    return x <= 0.03928 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4);
  };
  return 0.2126 * lin(c.r) + 0.7152 * lin(c.g) + 0.0722 * lin(c.b);
}

double dist(Rgb a, Rgb b) {
  const double r = a.r - b.r, g = a.g - b.g, bl = a.b - b.b;
  return std::sqrt(r * r + g * g + bl * bl);
}

// Python's round(): halves go to the even neighbour.
uint8_t roundEven(double v) { return (uint8_t)std::nearbyint(v); }

Rgb mix(Rgb a, Rgb b, double t) {
  return {roundEven(a.r + (b.r - a.r) * t), roundEven(a.g + (b.g - a.g) * t), roundEven(a.b + (b.b - a.b) * t)};
}

std::string trim(const std::string& s) {
  const size_t a = s.find_first_not_of(" \t\r\n");
  if (a == std::string::npos) return "";
  return s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}

std::string readFile(const std::string& path, size_t cap = 1 << 20) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return "";
  std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  if (s.size() > cap) s.resize(cap);
  return s;
}

// The fixed paused colour and the TUI's own two roles, derived from the others.
void finish(Palette& p, Rgb accent) {
  p.c[theme::STATE_PAUSED] = STATE_BLUE;
  p.c[ACCENT] = accent;
  p.c[SEL_BG] = mix(p.c[theme::BG], p.c[theme::VALUE], 0.16);
}

std::string stampOf(const std::string& path) {
  struct stat st;
  if (stat(path.c_str(), &st) != 0) return "";
  char buf[96];
  snprintf(buf, sizeof buf, "%lld.%ld.%lld", (long long)st.st_mtim.tv_sec, (long)st.st_mtim.tv_nsec, (long long)st.st_size);
  return buf;
}

}  // namespace

bool parseHex(const std::string& value, Rgb& out) {
  std::string v = trim(value);
  if (!v.empty() && v[0] == '#') v.erase(0, 1);
  for (char ch : v)
    if (!isxdigit((unsigned char)ch)) return false;
  if (v.size() == 2) {
    const uint8_t g = (uint8_t)strtol(v.c_str(), nullptr, 16);
    out = {g, g, g};
    return true;
  }
  if (v.size() != 6) return false;
  const long n = strtol(v.c_str(), nullptr, 16);
  out = {(uint8_t)(n >> 16), (uint8_t)(n >> 8), (uint8_t)n};
  return true;
}

double contrast(Rgb a, Rgb b) {
  double hi = luminance(a), lo = luminance(b);
  if (hi < lo) std::swap(hi, lo);
  return (hi + 0.05) / (lo + 0.05);
}

Rgb lift(Rgb c, Rgb towards, Rgb bg, double target) {
  if (contrast(c, bg) >= target) return c;
  double lo = 0, hi = 1;
  for (int i = 0; i < 20; i++) {
    const double mid = (lo + hi) / 2;
    if (contrast(mix(c, towards, mid), bg) >= target) hi = mid;
    else lo = mid;
  }
  return mix(c, towards, hi);
}

Palette fromFirmware(int index) {
  const theme::Theme& t = theme::get(index);
  Palette p;
  p.name = t.name;
  for (int i = 0; i < theme::ROLE_COUNT; i++) {
    const uint16_t v = t.rgb565[i];
    const uint8_t r = (v >> 11) & 0x1F, g = (v >> 5) & 0x3F, b = v & 0x1F;
    p.c[i] = {(uint8_t)((r << 3) | (r >> 2)), (uint8_t)((g << 2) | (g >> 4)), (uint8_t)((b << 3) | (b >> 2))};
  }
  // The screen has no accent role. The live-throughput colour is the one each theme makes stand out; a
  // theme where it is close to the plain text colour uses the fourth box colour instead.
  Rgb accent = p.c[theme::DECODE];
  if (dist(accent, p.c[theme::VALUE]) < 60 || contrast(accent, p.c[theme::BG]) < 3) accent = p.c[theme::BOX4];
  if (contrast(accent, p.c[theme::BG]) < 3) accent = p.c[theme::TITLE];
  finish(p, accent);
  return p;
}

KeyVals parseBtopTheme(const std::string& text) {
  KeyVals out;
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    const size_t a = line.find("theme[");
    if (a == std::string::npos || line.find('#') < a) continue;
    const size_t b = line.find(']', a), q1 = line.find('"', b == std::string::npos ? a : b);
    if (b == std::string::npos || q1 == std::string::npos) continue;
    const size_t q2 = line.find('"', q1 + 1);
    if (q2 == std::string::npos) continue;
    out[line.substr(a + 6, b - a - 6)] = trim(line.substr(q1 + 1, q2 - q1 - 1));
  }
  return out;
}

KeyVals parseBtopDefaults(const std::string& text) {
  // Lines like:  { "main_bg", "#00" },
  KeyVals out;
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    const size_t q1 = line.find('"');
    if (q1 == std::string::npos) continue;
    const size_t q2 = line.find('"', q1 + 1), q3 = line.find('"', q2 == std::string::npos ? q1 : q2 + 1);
    if (q2 == std::string::npos || q3 == std::string::npos) continue;
    const size_t q4 = line.find('"', q3 + 1);
    if (q4 == std::string::npos) continue;
    out[line.substr(q1 + 1, q2 - q1 - 1)] = trim(line.substr(q3 + 1, q4 - q3 - 1));
  }
  return out;
}

const KeyVals& btopDefaults() {
  static const KeyVals d = parseBtopDefaults(BTOP_DEFAULT_TEXT);
  return d;
}

Palette fromBtop(const KeyVals& th, const KeyVals& defaults, const std::string& name) {
  const auto get = [&](const char* key) {
    Rgb c{};
    const auto it = th.find(key);
    if (it != th.end() && parseHex(it->second, c)) return c;
    const auto d = defaults.find(key);
    if (d != defaults.end()) parseHex(d->second, c);
    return c;
  };
  Palette p;
  p.name = name;
  p.c[theme::BG] = get("main_bg");
  p.c[theme::BORDER] = get("cpu_box");
  p.c[theme::TITLE] = get("title");
  p.c[theme::LABEL] = get("graph_text");
  p.c[theme::VALUE] = get("main_fg");
  p.c[theme::DIM] = get("inactive_fg");
  p.c[theme::GOOD] = get("cpu_start");
  p.c[theme::WARN] = get("cpu_mid");
  p.c[theme::BAD] = get("cpu_end");
  p.c[theme::DECODE] = get("proc_misc");
  p.c[theme::PREFILL] = get("temp_mid");
  p.c[theme::BOX2] = get("mem_box");
  p.c[theme::BOX3] = get("net_box");
  p.c[theme::BOX4] = get("proc_box");
  p.c[theme::BRAND] = p.c[theme::STATE_BAD] = BRAND_RED;
  p.c[theme::STATE_OK] = STATE_GREEN;
  p.c[theme::STATE_WAIT] = STATE_ORANGE;
  Rgb unused;
  const auto bg = th.find("main_bg");
  if (bg == th.end() || !parseHex(bg->second, unused)) p.c[theme::BG] = {0, 0, 0};  // btop: empty = the terminal's
  // dict order in the importer: DIM is lifted first, then LABEL.
  p.c[theme::DIM] = lift(p.c[theme::DIM], p.c[theme::VALUE], p.c[theme::BG], 4.5);
  p.c[theme::LABEL] = lift(p.c[theme::LABEL], p.c[theme::VALUE], p.c[theme::BG], 3.5);
  p.c[theme::FRAME_BUSY] = p.c[theme::FRAME_WAIT] = p.c[theme::FRAME_BAD] = p.c[theme::BORDER];
  p.c[theme::BADGE_OK_FG] = p.c[theme::STATE_OK];
  p.c[theme::BADGE_WAIT_FG] = p.c[theme::STATE_WAIT];
  p.c[theme::BADGE_BAD_FG] = p.c[theme::STATE_BAD];
  p.c[theme::BADGE_OK_BG] = p.c[theme::BADGE_WAIT_BG] = p.c[theme::BADGE_BAD_BG] = p.c[theme::BG];
  p.c[theme::ALERT_WARN_FG] = p.c[theme::WARN];
  p.c[theme::ALERT_CRIT_FG] = p.c[theme::BAD];
  p.c[theme::ALERT_WARN_BG] = p.c[theme::ALERT_CRIT_BG] = p.c[theme::FILL_INK] = p.c[theme::BG];
  if (dist(p.c[theme::PREFILL], p.c[theme::DECODE]) < 80) {
    // The candidate most distinct from both DECODE and the background; the first of equals, as max() picks.
    Rgb best = p.c[theme::PREFILL];
    double best_d = std::min(dist(best, p.c[theme::DECODE]), dist(best, p.c[theme::BG]));
    for (const char* k : {"temp_end", "upload_end", "hi_fg", "download_end", "cpu_end"}) {
      const Rgb c = get(k);
      const double d = std::min(dist(c, p.c[theme::DECODE]), dist(c, p.c[theme::BG]));
      if (d > best_d) best = c, best_d = d;
    }
    p.c[theme::PREFILL] = best;
  }
  Rgb accent = get("hi_fg");
  if (contrast(accent, p.c[theme::BG]) < 3) accent = p.c[theme::TITLE];
  finish(p, accent);
  return p;
}

KeyVals parseColorsToml(const std::string& text) {
  KeyVals out;
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    line = trim(line);
    if (line.empty() || line[0] == '#' || line[0] == '[') continue;
    const size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    std::string v = trim(line.substr(eq + 1));
    if (v.size() < 2 || (v[0] != '"' && v[0] != '\'')) continue;
    const size_t end = v.find(v[0], 1);
    if (end == std::string::npos) continue;
    out[trim(line.substr(0, eq))] = v.substr(1, end - 1);
  }
  return out;
}

void emphasise(Palette& p) {
  // Dark ink on the state colours, whichever of the theme's two ends is darker.
  const Rgb ink = luminance(p.c[theme::BG]) <= luminance(p.c[theme::VALUE]) ? p.c[theme::BG] : p.c[theme::VALUE];
  const Rgb dark = contrast(ink, STATE_ORANGE) >= 4.5 ? ink : Rgb{0x10, 0x10, 0x14};
  p.c[theme::FRAME_BUSY] = p.c[theme::DECODE];
  p.c[theme::FRAME_WAIT] = STATE_ORANGE;
  p.c[theme::FRAME_BAD] = BRAND_RED;
  p.c[theme::BADGE_OK_FG] = p.c[theme::BADGE_WAIT_FG] = p.c[theme::BADGE_BAD_FG] = dark;
  p.c[theme::BADGE_OK_BG] = STATE_GREEN;
  p.c[theme::BADGE_WAIT_BG] = STATE_ORANGE;
  p.c[theme::BADGE_BAD_BG] = BRAND_RED;
  p.c[theme::ALERT_WARN_FG] = p.c[theme::ALERT_CRIT_FG] = dark;
  p.c[theme::ALERT_WARN_BG] = STATE_ORANGE;
  p.c[theme::ALERT_CRIT_BG] = BRAND_RED;
  p.c[theme::FILL_INK] = dark;
}

bool fromOmarchyColors(const KeyVals& colors, const std::string& name, Palette& p) {
  const auto get = [&](std::initializer_list<const char*> keys, Rgb fallback) {
    Rgb c;
    for (const char* k : keys) {
      const auto it = colors.find(k);
      if (it != colors.end() && parseHex(it->second, c)) return c;
    }
    return fallback;
  };
  Rgb bg, fg;
  const auto b = colors.find("background"), f = colors.find("foreground");
  if (b == colors.end() || f == colors.end() || !parseHex(b->second, bg) || !parseHex(f->second, fg)) return false;
  p.name = name;
  const Rgb accent = get({"accent", "blue"}, fg);
  const Rgb muted = get({"muted", "dark_foreground"}, mix(bg, fg, 0.4));
  p.c[theme::BG] = bg;
  p.c[theme::VALUE] = fg;
  p.c[theme::TITLE] = get({"bright_foreground", "light_foreground"}, fg);
  p.c[theme::LABEL] = lift(get({"dark_foreground", "muted"}, muted), fg, bg, 4.5);
  p.c[theme::DIM] = lift(muted, fg, bg, 3.5);
  // Calm frames, one colour for every box, so the only frame that changes colour is the header's.
  const Rgb frame = lift(muted, fg, bg, 2.4);
  p.c[theme::BORDER] = p.c[theme::BOX2] = p.c[theme::BOX3] = p.c[theme::BOX4] = frame;
  p.c[theme::GOOD] = get({"green"}, STATE_GREEN);
  p.c[theme::WARN] = get({"yellow", "orange"}, STATE_ORANGE);
  p.c[theme::BAD] = get({"red"}, BRAND_RED);
  p.c[theme::DECODE] = get({"cyan", "bright_cyan", "blue"}, accent);
  p.c[theme::PREFILL] = get({"magenta", "bright_magenta"}, accent);
  if (dist(p.c[theme::PREFILL], p.c[theme::DECODE]) < 80) p.c[theme::PREFILL] = get({"yellow", "orange"}, accent);
  for (int r : {theme::GOOD, theme::WARN, theme::BAD, theme::DECODE, theme::PREFILL})
    p.c[r] = lift(p.c[r], fg, bg, 3.0);
  p.c[theme::BRAND] = p.c[theme::STATE_BAD] = BRAND_RED;
  p.c[theme::STATE_OK] = STATE_GREEN;
  p.c[theme::STATE_WAIT] = STATE_ORANGE;
  emphasise(p);
  finish(p, lift(accent, fg, bg, 3.0));
  if (const auto s = colors.find("selection"); s != colors.end()) {
    Rgb sel;
    if (parseHex(s->second, sel) && contrast(sel, fg) >= 3) p.c[SEL_BG] = sel;
  }
  return true;
}

std::vector<std::string> omarchyThemeDirs(const std::string& home, const std::string& xdg_state) {
  std::vector<std::string> dirs;
  if (home.empty()) return dirs;
  // Omarchy 4 keeps it under ~/.local/state (its scripts use that path whatever XDG_STATE_HOME says);
  // Omarchy 2 and 3 under ~/.config, as a symlink into themes/ (2.x to 3.2) or a generated directory.
  dirs.push_back(home + "/.local/state/omarchy/current/theme");
  if (!xdg_state.empty() && xdg_state != home + "/.local/state") dirs.push_back(xdg_state + "/omarchy/current/theme");
  dirs.push_back(home + "/.config/omarchy/current/theme");
  return dirs;
}

std::string omarchyStamp(const std::string& home, const std::string& xdg_state) {
  for (const std::string& dir : omarchyThemeDirs(home, xdg_state)) {
    const std::string a = stampOf(dir + "/colors.toml"), b = stampOf(dir + "/btop.theme");
    if (a.empty() && b.empty()) continue;
    char link[512] = "";
    const ssize_t n = readlink(dir.c_str(), link, sizeof link - 1);  // the old layout: the theme is the link's target
    return dir + "|" + a + "|" + b + "|" + (n > 0 ? std::string(link, (size_t)n) : "") + "|" + stampOf(dir + "/../theme.name");
  }
  return "";
}

OmarchyTheme loadOmarchy(const std::string& home, const std::string& xdg_state) {
  OmarchyTheme t;
  for (const std::string& dir : omarchyThemeDirs(home, xdg_state)) {
    std::string name = trim(readFile(dir + "/../theme.name", 256));
    if (name.empty()) {
      char link[512] = "";
      const ssize_t n = readlink(dir.c_str(), link, sizeof link - 1);
      if (n > 0) {
        name.assign(link, (size_t)n);
        while (!name.empty() && name.back() == '/') name.pop_back();
        name = name.substr(name.rfind('/') + 1);
      }
    }
    if (name.size() > 40 || name.find_first_of("\n\r\t") != std::string::npos) name.clear();
    const std::string label = name.empty() ? "omarchy" : "omarchy: " + name;
    const std::string colors = readFile(dir + "/colors.toml");
    if (!colors.empty() && fromOmarchyColors(parseColorsToml(colors), label, t.palette)) {
      t.source = "colors.toml";
    } else {
      const std::string btop = readFile(dir + "/btop.theme");
      const KeyVals kv = parseBtopTheme(btop);
      if (kv.empty()) continue;
      t.palette = fromBtop(kv, btopDefaults(), label);
      emphasise(t.palette);
      t.source = "btop.theme";
    }
    t.found = true;
    t.dir = dir;
    t.stamp = omarchyStamp(home, xdg_state);
    return t;
  }
  return t;
}

}  // namespace tui
