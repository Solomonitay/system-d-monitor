// SPDX-License-Identifier: MIT
// sdm-tui: the SYSTEM-D dashboard in a terminal. The numbers come from the same endpoints as the
// touchscreen, through the firmware's own parser and derive code (src/metrics, src/ui), so the two
// cannot disagree. Read-only.
#include <algorithm>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <thread>

#include "canvas.h"
#include "config.h"
#include "gfx/theme.h"
#include "pages.h"
#include "palette.h"
#include "source.h"
#include "term.h"

namespace {

using namespace tui;

const char VERSION[] = "sdm-tui 0.1.0";

const char EXAMPLE_CONFIG[] =
#include "config_example.inc"
    ;

const char USAGE[] =
    "sdm-tui: the SYSTEM-D dashboard in a terminal (read-only)\n"
    "\n"
    "  sdm-tui                     start, with ~/.config/sdm-tui/config.toml\n"
    "  sdm-tui --init              write a commented example config there (mode 0600), then edit it\n"
    "  sdm-tui --host H[:PORT]     start without a config file: one server, no GPU health, no agents\n"
    "\n"
    "  --config PATH     another config file\n"
    "  --page NAME       dash, streams, graphs, health, agents, models (or 1-6)\n"
    "  --theme NAME      auto (follow Omarchy), or a theme name; --list-themes prints them\n"
    "  --color MODE      auto, truecolor, 256, none\n"
    "  --icons MODE      auto, nerd, unicode\n"
    "  --once            print one frame and exit: --size COLSxROWS, --wait SECONDS (poll that long first),\n"
    "                    --plain (text only, no escape codes)\n"
    "  --version, --help\n"
    "\n"
    "Keys: 1-6 pages, h/l or arrows or Tab, j/k move, f filter, t theme, r refresh, ? help, q quit.\n";

std::string env(const char* name) {
  const char* v = getenv(name);
  return v ? v : "";
}

std::string lower(std::string s) {
  for (char& c : s) c = (char)tolower((unsigned char)c);
  return s;
}

// "9:14:05 PM", the time part of the screen's header clock.
std::string clockText() {
  const time_t t = time(nullptr);
  tm lt;
  localtime_r(&t, &lt);
  char buf[24];
  snprintf(buf, sizeof buf, "%d:%02d:%02d %s", lt.tm_hour % 12 == 0 ? 12 : lt.tm_hour % 12, lt.tm_min, lt.tm_sec, lt.tm_hour < 12 ? "AM" : "PM");
  return buf;
}

// The picker's list: "auto", then the firmware's sections in the Settings menu's order (Original, btop).
struct Themes {
  std::vector<std::string> names;  // [0] = auto
  std::vector<int> firmware;       // firmware index of names[i]; -1 for auto
  Themes() {
    names.push_back("auto: follow Omarchy");
    firmware.push_back(-1);
    for (int s = 0; s < theme::sectionCount(); s++) {
      const theme::Section& sec = theme::section(s);
      for (int i = 0; i < sec.count; i++) {
        names.push_back(theme::get(sec.first + i).name);
        firmware.push_back(sec.first + i);
      }
    }
  }
  int find(const std::string& name) const {  // -1 if unknown
    const std::string want = lower(name);
    if (want == "auto" || want == "omarchy") return 0;
    for (size_t i = 1; i < names.size(); i++)
      if (lower(names[i]) == want) return (int)i;
    return -1;
  }
};

struct ThemeState {
  Palette palette;
  bool omarchy = false;   // the palette came from an Omarchy theme
  std::string stamp;      // Omarchy's, when following it
};

ThemeState resolveTheme(const Themes& themes, int index) {
  ThemeState t;
  if (themes.firmware[(size_t)index] >= 0) {
    t.palette = fromFirmware(themes.firmware[(size_t)index]);
    return t;
  }
  const OmarchyTheme o = loadOmarchy(env("HOME"), env("XDG_STATE_HOME"));
  t.stamp = omarchyStamp(env("HOME"), env("XDG_STATE_HOME"));
  if (o.found) {
    t.palette = o.palette;
    t.omarchy = true;
  } else {
    t.palette = fromFirmware(theme::find(theme::DEFAULT_NAME));  // no Omarchy here: the screen's default
  }
  return t;
}

bool parseHostPort(const std::string& s, std::string& host, int& port) {
  const size_t c = s.rfind(':');
  if (c == std::string::npos || s.find(':') != c) {  // no port, or a bare IPv6 address
    host = s;
    return !host.empty();
  }
  host = s.substr(0, c);
  port = atoi(s.c_str() + c + 1);
  return !host.empty() && port > 0 && port < 65536;
}

int parsePage(const std::string& s) {
  if (s.size() == 1 && s[0] >= '1' && s[0] < '1' + P_COUNT) return s[0] - '1';
  for (int i = 0; i < P_COUNT; i++)
    if (lower(s) == pageName(i) || (i == 0 && lower(s) == "dashboard")) return i;
  return -1;
}

bool parseColor(const std::string& s, ColorMode& out) {
  if (s == "truecolor") out = ColorMode::TRUECOLOR;
  else if (s == "256") out = ColorMode::C256;
  else if (s == "none") out = ColorMode::NONE;
  else return false;
  return true;
}

Frame frameOf(Source& src, const Ui& ui, double poll_s) {
  Frame f;
  f.nservers = src.servers();
  f.server = src.server(std::min(ui.server, f.nservers - 1));
  markOverdue(f.server, nowMs(), (uint32_t)(poll_s * 1000));
  f.bridge = src.bridge();
  f.clock = clockText();
  f.now_ms = nowMs();
  return f;
}

}  // namespace

int main(int argc, char** argv) {
  std::string config_path, host_arg, theme_arg, color_arg, icons_arg, size_arg;
  int page = 0;
  double wait_s = 0;
  bool once = false, plain = false, init = false;
  for (int i = 1; i < argc; i++) {
    const std::string a = argv[i];
    const auto value = [&]() -> std::string {
      if (i + 1 >= argc) {
        fprintf(stderr, "sdm-tui: %s needs a value\n", a.c_str());
        exit(2);
      }
      return argv[++i];
    };
    if (a == "--config") config_path = value();
    else if (a == "--host") host_arg = value();
    else if (a == "--theme") theme_arg = value();
    else if (a == "--color") color_arg = value();
    else if (a == "--icons") icons_arg = value();
    else if (a == "--size") size_arg = value();
    else if (a == "--wait") wait_s = atof(value().c_str());
    else if (a == "--page") {
      if ((page = parsePage(value())) < 0) return fprintf(stderr, "sdm-tui: unknown page\n"), 2;
    } else if (a == "--once") once = true;
    else if (a == "--plain") plain = true;
    else if (a == "--init") init = true;
    else if (a == "--version") return puts(VERSION), 0;
    else if (a == "--help" || a == "-h") return fputs(USAGE, stdout), 0;
    else if (a == "--list-themes") {
      const Themes themes;
      puts("auto");
      for (size_t t = 1; t < themes.names.size(); t++) puts(themes.names[t].c_str());
      return 0;
    } else {
      fprintf(stderr, "sdm-tui: unknown option %s\n\n%s", a.c_str(), USAGE);
      return 2;
    }
  }

  if (config_path.empty()) config_path = defaultConfigPath(env("XDG_CONFIG_HOME"), env("HOME"));
  if (init) {
    std::string err;
    if (config_path.empty()) return fprintf(stderr, "sdm-tui: no HOME to put a config file in; use --config PATH\n"), 1;
    if (!writePrivateFile(config_path, EXAMPLE_CONFIG, err)) return fprintf(stderr, "sdm-tui: %s\n", err.c_str()), 1;
    printf("Wrote %s (mode 0600). Edit it: set the server host, and the tokens if you use them.\n", config_path.c_str());
    return 0;
  }

  Config cfg;
  if (!host_arg.empty()) {
    ServerCfg s;
    if (!parseHostPort(host_arg, s.host, s.port)) return fprintf(stderr, "sdm-tui: bad --host\n"), 2;
    cfg.servers.push_back(s);
  } else {
    std::string err;
    if (config_path.empty() || access(config_path.c_str(), F_OK) != 0) {
      fprintf(stderr,
              "sdm-tui: no config file at %s\n"
              "  sdm-tui --init             writes a commented example there\n"
              "  sdm-tui --host H[:PORT]    starts without one\n",
              config_path.empty() ? "~/.config/sdm-tui/config.toml" : config_path.c_str());
      return 1;
    }
    if (!loadConfig(config_path, cfg, err)) return fprintf(stderr, "sdm-tui: %s\n", err.c_str()), 1;
  }
  if (!theme_arg.empty()) cfg.theme = theme_arg;
  if (!color_arg.empty()) cfg.color = color_arg;
  if (!icons_arg.empty()) cfg.icons = icons_arg;

  const Themes themes;
  Ui ui;
  ui.page = page;
  ui.theme_names = themes.names;
  ui.theme_index = themes.find(cfg.theme);
  if (ui.theme_index < 0) {
    fprintf(stderr, "sdm-tui: unknown theme '%s' (--list-themes prints the names)\n", cfg.theme.c_str());
    return 2;
  }
  ColorMode color = detectColor(env("NO_COLOR"), env("COLORTERM"), env("TERM"));
  if (cfg.color != "auto" && !parseColor(cfg.color, color)) return fprintf(stderr, "sdm-tui: --color takes auto, truecolor, 256 or none\n"), 2;
  if (cfg.icons != "auto" && cfg.icons != "nerd" && cfg.icons != "unicode") return fprintf(stderr, "sdm-tui: --icons takes auto, nerd or unicode\n"), 2;

  ThemeState th = resolveTheme(themes, ui.theme_index);
  const auto applyTheme = [&]() {
    ui.theme_label = th.palette.name;
    // Omarchy ships a Nerd Font in every terminal; elsewhere only use its icons when asked.
    ui.nerd = cfg.icons == "nerd" || (cfg.icons == "auto" && !omarchyStamp(env("HOME"), env("XDG_STATE_HOME")).empty());
  };
  applyTheme();

  Source src(cfg);
  src.start();

  if (once) {
    int cols = 80, rows = 24;
    if (!size_arg.empty()) {
      if (sscanf(size_arg.c_str(), "%dx%d", &cols, &rows) != 2 || cols < 20 || rows < 5 || cols > 400 || rows > 200)
        return fprintf(stderr, "sdm-tui: --size takes COLSxROWS\n"), 2;
    } else if (isatty(STDOUT_FILENO)) {
      term::size(cols, rows);
    }
    // Two polls give the rates something to difference; the bridge gets a few seconds to answer.
    const auto started = std::chrono::steady_clock::now();
    const auto elapsed = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count(); };
    const double least = std::max(wait_s, cfg.poll_s + 1.5);
    while (elapsed() < least || (elapsed() < least + 6 && src.bridge().configured && !src.bridge().agents_ever && src.bridge().agents_status == "connecting"))
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const Frame f = frameOf(src, ui, cfg.poll_s);
    Canvas c(cols, rows);
    draw(c, f, ui);
    const std::string out = plain ? c.plain() : render(c, th.palette, color, false);
    fwrite(out.data(), 1, out.size(), stdout);
    src.stop();
    return 0;
  }

  if (!term::enter()) {
    fprintf(stderr, "sdm-tui: needs a terminal (use --once for a single frame)\n");
    src.stop();
    return 2;
  }
  std::string last;
  int cols = 0, rows = 0;
  uint32_t seen = 0;
  auto last_draw = std::chrono::steady_clock::now() - std::chrono::seconds(10);
  auto last_theme_check = last_draw;
  bool dirty = true;
  while (!term::quitRequested()) {
    const int key = term::readKey(100);
    const auto now = std::chrono::steady_clock::now();
    Frame f = frameOf(src, ui, cfg.poll_s);
    switch (handleKey(key, ui, f)) {
      case Action::QUIT: term::requestQuit(); continue;
      case Action::REFRESH: src.refreshNow(); break;
      case Action::THEME:
        ui.theme_index = ui.picker_sel;
        th = resolveTheme(themes, ui.theme_index);
        applyTheme();
        break;
      case Action::NONE: break;
    }
    if (key != K_NONE) dirty = true;
    // Following Omarchy: a theme switch there changes the files; pick it up within a couple of seconds.
    if (themes.firmware[(size_t)ui.theme_index] < 0 && now - last_theme_check >= std::chrono::seconds(2)) {
      last_theme_check = now;
      if (omarchyStamp(env("HOME"), env("XDG_STATE_HOME")) != th.stamp) {
        th = resolveTheme(themes, ui.theme_index);
        applyTheme();
        dirty = true;
      }
    }
    int c2 = 0, r2 = 0;
    term::size(c2, r2);
    c2 = std::min(c2, 400), r2 = std::min(r2, 200);
    const bool resized = c2 != cols || r2 != rows || term::resumed();
    if (resized) cols = c2, rows = r2, last.clear(), dirty = true;
    if (src.version() != seen) seen = src.version(), dirty = true;
    if (now - last_draw >= std::chrono::milliseconds(250)) dirty = true;  // the clock, ages and the activity pulse
    if (!dirty) continue;
    dirty = false;
    last_draw = now;
    if (key != K_NONE) f = frameOf(src, ui, cfg.poll_s);
    Canvas c(cols, rows);
    draw(c, f, ui);
    const std::string out = render(c, th.palette, color, true);
    if (out == last) continue;
    last = out;
    // One synchronised update (terminals without it ignore the markers); a resize clears first.
    term::write(std::string("\x1b[?2026h") + (resized ? "\x1b[0m\x1b[2J" : "") + out + "\x1b[?2026l");
  }
  term::leave();
  src.stop();
  return 0;
}
