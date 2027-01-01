// SPDX-License-Identifier: MIT
// Tests for what is new in tui/: palettes, the config file, keys, the canvas, the pages and the signed
// bridge fetch. The parsing and derivation these pages show is the firmware's and is tested there
// (test/test_metrics, test/test_mirror); here it is only driven, through the same MirrorPoller.
//   usage: sdm-tui-tests REPO_ROOT
#include <sys/stat.h>
#include <algorithm>
#include <unistd.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "canvas.h"
#include "config.h"
#include "gfx/theme.h"
#include "pages.h"
#include "palette.h"
#include "poll.h"
#include "source.h"
#include "term.h"
#include "ui/sign.h"

using namespace tui;

namespace {

int g_checks = 0, g_failed = 0;
const char* g_test = "";

#define CHECK(cond)                                                                   \
  do {                                                                                \
    g_checks++;                                                                       \
    if (!(cond)) {                                                                    \
      g_failed++;                                                                     \
      printf("FAIL %s (%s:%d): %s\n", g_test, __FILE__, __LINE__, #cond);             \
    }                                                                                 \
  } while (0)
#define CHECK_EQ(a, b)                                                                \
  do {                                                                                \
    g_checks++;                                                                       \
    const auto va = (a);                                                              \
    const auto vb = (b);                                                              \
    if (!(va == vb)) {                                                                \
      g_failed++;                                                                     \
      std::ostringstream o;                                                           \
      o << va << " != " << vb;                                                        \
      printf("FAIL %s (%s:%d): %s == %s: %s\n", g_test, __FILE__, __LINE__, #a, #b, o.str().c_str()); \
    }                                                                                 \
  } while (0)

std::string g_root;

std::string slurp(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

void spit(const std::string& path, const std::string& text, mode_t mode = 0644) {
  std::ofstream(path, std::ios::binary) << text;
  chmod(path.c_str(), mode);
}

std::string tempDir() {
  char tmpl[] = "/tmp/sdm-tui-test-XXXXXX";
  const char* d = mkdtemp(tmpl);
  return d ? d : "";
}

void mkdirs(const std::string& path) {
  for (size_t i = 1; i <= path.size(); i++)
    if (i == path.size() || path[i] == '/') mkdir(path.substr(0, i).c_str(), 0700);
}

bool has(const std::string& hay, const std::string& needle) { return hay.find(needle) != std::string::npos; }

uint16_t to565(Rgb c) { return (uint16_t)(((c.r & 0xF8) << 8) | ((c.g & 0xFC) << 3) | (c.b >> 3)); }

// --- palettes ---------------------------------------------------------------------------------------

void testBtopPortMatchesTheImporter() {
  g_test = "btop port matches tools/themes/import_btop.py";
  // Every btop theme in the repository, resolved here, must give the very values the importer wrote into
  // src/gfx/themes_btop.h: an Omarchy btop.theme is then mapped exactly as the screen would map it.
  const KeyVals defaults = parseBtopDefaults(slurp(g_root + "/third_party/btop/default_theme.txt"));
  CHECK(defaults.size() > 40);
  CHECK(defaults == btopDefaults());  // the copy compiled into the program is that file
  const std::string dir = g_root + "/third_party/btop/themes";
  DIR* d = opendir(dir.c_str());
  CHECK(d != nullptr);
  int themes = 0;
  for (dirent* e; d && (e = readdir(d));) {
    const std::string file = e->d_name;
    if (file.size() < 7 || file.substr(file.size() - 6) != ".theme") continue;
    const std::string name = file.substr(0, file.size() - 6);
    const int idx = theme::find(name.c_str());
    CHECK_EQ(std::string(theme::get(idx).name), name);
    const Palette p = fromBtop(parseBtopTheme(slurp(dir + "/" + file)), defaults, name);
    for (int r = 0; r < theme::ROLE_COUNT; r++) {
      g_checks++;
      if (to565(p.c[r]) != theme::get(idx).rgb565[r]) {
        g_failed++;
        printf("FAIL %s: %s role %d: %04X != %04X\n", g_test, name.c_str(), r, to565(p.c[r]), theme::get(idx).rgb565[r]);
      }
    }
    themes++;
  }
  if (d) closedir(d);
  CHECK(themes >= 40);
  // The built-in default palette is the screen's SYSTEM-D theme.
  const Palette sys = fromBtop({}, defaults, "SYSTEM-D");
  const theme::Theme& t = theme::get(theme::find("SYSTEM-D"));
  for (int r = 0; r < theme::ROLE_COUNT; r++) CHECK_EQ(to565(sys.c[r]), t.rgb565[r]);
}

void testFirmwareThemes() {
  g_test = "firmware themes";
  CHECK_EQ(theme::count(), 48);  // 6 original + SYSTEM-D + 41 btop
  for (const char* name : {"dark-cockpit", "cyanotype", "bench-scope", "drafting-film", "night-watch", "okabe-ito", "SYSTEM-D", "nord"}) {
    const int i = theme::find(name);
    CHECK_EQ(std::string(theme::get(i).name), std::string(name));
    const Palette p = fromFirmware(i);
    CHECK_EQ(p.name, std::string(name));
    for (int r = 0; r < theme::ROLE_COUNT; r++) CHECK_EQ(to565(p.c[r]), theme::get(i).rgb565[r]);  // widening loses nothing
    CHECK(contrast(p.c[ACCENT], p.c[theme::BG]) >= 3.0);
    CHECK(!(p.c[SEL_BG] == p.c[theme::BG]));
  }
  // Every theme: text is readable on the background and on the selection.
  for (int i = 0; i < theme::count(); i++) {
    const Palette p = fromFirmware(i);
    CHECK(contrast(p.c[theme::VALUE], p.c[theme::BG]) >= 3.5);  // flat-remix-light is the faintest, by its own design
    CHECK(contrast(p.c[theme::VALUE], p.c[SEL_BG]) >= 3.0);
    CHECK(contrast(p.c[ACCENT], p.c[theme::BG]) >= 3.0);
  }
}

void testColourMaths() {
  g_test = "colour maths";
  Rgb c;
  CHECK(parseHex("#1a1b26", c) && c == (Rgb{0x1a, 0x1b, 0x26}));
  CHECK(parseHex("FFffFF", c) && c == (Rgb{255, 255, 255}));
  CHECK(parseHex("#40", c) && c == (Rgb{0x40, 0x40, 0x40}));
  CHECK(!parseHex("", c));
  CHECK(!parseHex("#12345", c));
  CHECK(!parseHex("#gggggg", c));
  CHECK(std::fabs(contrast({0, 0, 0}, {255, 255, 255}) - 21.0) < 0.01);
  CHECK(std::fabs(contrast({10, 10, 10}, {10, 10, 10}) - 1.0) < 1e-9);
  const Rgb lifted = lift({0x40, 0x40, 0x40}, {0xcc, 0xcc, 0xcc}, {0, 0, 0}, 4.5);
  CHECK(contrast(lifted, {0, 0, 0}) >= 4.5);
  CHECK(contrast(lifted, {0, 0, 0}) < 4.7);  // just enough, no more
  CHECK_EQ(xterm256({0, 0, 0}), 16);
  CHECK_EQ(xterm256({255, 255, 255}), 231);
  CHECK_EQ(xterm256({255, 0, 0}), 196);
  CHECK_EQ(xterm256({0x80, 0x80, 0x80}), 244);
  CHECK_EQ(xterm256({0x5f, 0x87, 0xaf}), 67);
}

const char* const TOKYO =
    "mode = \"dark\"\n\naccent = \"#7aa2f7\"\nselection = \"#292e42\"\nmuted = \"#414868\"\n"
    "background = \"#1a1b26\"\nforeground = \"#a9b1d6\"\ndark_foreground = \"#565f89\"\nlight_foreground = \"#b4bee6\"\n"
    "bright_foreground = \"#c0caf5\"\nred = \"#f7768e\"\nyellow = \"#e0af68\"\norange = \"#eb927b\"\ngreen = \"#9ece6a\"\n"
    "cyan = \"#449dab\"\nblue = \"#7aa2f7\"\nmagenta = \"#ad8ee6\"\n";

void testOmarchy() {
  g_test = "omarchy theme";
  const std::string home = tempDir();
  CHECK(!home.empty());
  // No Omarchy at all: quietly nothing.
  CHECK(!loadOmarchy(home, "").found);
  CHECK(omarchyStamp(home, "").empty());
  CHECK(!loadOmarchy("", "").found);

  // Omarchy 4: a generated directory under ~/.local/state, with colors.toml and theme.name beside it.
  const std::string cur = home + "/.local/state/omarchy/current";
  mkdirs(cur + "/theme");
  spit(cur + "/theme/colors.toml", TOKYO);
  spit(cur + "/theme.name", "tokyo-night\n");
  OmarchyTheme t = loadOmarchy(home, "");
  CHECK(t.found);
  CHECK_EQ(t.source, std::string("colors.toml"));
  CHECK_EQ(t.palette.name, std::string("omarchy: tokyo-night"));
  CHECK(t.palette.c[theme::BG] == (Rgb{0x1a, 0x1b, 0x26}));
  CHECK(t.palette.c[theme::VALUE] == (Rgb{0xa9, 0xb1, 0xd6}));
  CHECK(t.palette.c[theme::GOOD] == (Rgb{0x9e, 0xce, 0x6a}));
  CHECK(t.palette.c[theme::BAD] == (Rgb{0xf7, 0x76, 0x8e}));
  CHECK(t.palette.c[ACCENT] == (Rgb{0x7a, 0xa2, 0xf7}));
  CHECK(t.palette.c[SEL_BG] == (Rgb{0x29, 0x2e, 0x42}));
  // Secondary text is lifted to readable contrast; frames stay calm but visible.
  CHECK(contrast(t.palette.c[theme::DIM], t.palette.c[theme::BG]) >= 3.5);
  CHECK(contrast(t.palette.c[theme::LABEL], t.palette.c[theme::BG]) >= 4.5);
  CHECK(contrast(t.palette.c[theme::BORDER], t.palette.c[theme::BG]) >= 2.4);
  // State colours are the screen's fixed ones, as filled badges with dark ink.
  CHECK(t.palette.c[theme::BADGE_BAD_BG] == (Rgb{0xFF, 0x3B, 0x30}));
  CHECK(t.palette.c[theme::BADGE_WAIT_BG] == (Rgb{0xFF, 0x95, 0x00}));
  CHECK(t.palette.c[theme::ALERT_CRIT_BG] == (Rgb{0xFF, 0x3B, 0x30}));
  CHECK(contrast(t.palette.c[theme::BADGE_WAIT_FG], t.palette.c[theme::BADGE_WAIT_BG]) >= 4.5);
  CHECK(contrast(t.palette.c[theme::BADGE_BAD_FG], t.palette.c[theme::BADGE_BAD_BG]) >= 4.5);

  // A theme switch replaces the files: the stamp changes, and the next load reads the new colours.
  const std::string before = omarchyStamp(home, "");
  CHECK(!before.empty());
  CHECK_EQ(before, t.stamp);
  spit(cur + "/theme/colors.toml", "background = \"#fbf1c7\"\nforeground = \"#3c3836\"\nmode = \"light\"\n");
  spit(cur + "/theme.name", "gruvbox-light\n");
  CHECK(omarchyStamp(home, "") != before);
  t = loadOmarchy(home, "");
  CHECK(t.found);
  CHECK_EQ(t.palette.name, std::string("omarchy: gruvbox-light"));
  CHECK(t.palette.c[theme::BG] == (Rgb{0xfb, 0xf1, 0xc7}));
  // A light theme: still dark ink on the state colours, and readable text everywhere.
  CHECK(contrast(t.palette.c[theme::BADGE_WAIT_FG], t.palette.c[theme::BADGE_WAIT_BG]) >= 4.5);
  CHECK(contrast(t.palette.c[theme::VALUE], t.palette.c[theme::BG]) >= 4.5);
  CHECK(contrast(t.palette.c[theme::DIM], t.palette.c[theme::BG]) >= 3.5);
  CHECK(contrast(t.palette.c[theme::GOOD], t.palette.c[theme::BG]) >= 3.0);

  // A colors.toml that is not one falls back to the btop.theme beside it; with neither, nothing.
  spit(cur + "/theme/colors.toml", "this is not toml at all\n");
  CHECK(!loadOmarchy(home, "").found);
  spit(cur + "/theme/btop.theme", "theme[main_bg]=\"#101010\"\ntheme[main_fg]=\"#eeeeee\"\ntheme[hi_fg]=\"#ff00ff\"\n");
  t = loadOmarchy(home, "");
  CHECK(t.found);
  CHECK_EQ(t.source, std::string("btop.theme"));
  CHECK(t.palette.c[theme::BG] == (Rgb{0x10, 0x10, 0x10}));
  CHECK(t.palette.c[ACCENT] == (Rgb{0xff, 0x00, 0xff}));
  CHECK(t.palette.c[theme::BADGE_BAD_BG] == (Rgb{0xFF, 0x3B, 0x30}));

  // Omarchy 2 and 3: ~/.config/omarchy/current/theme is a symlink into themes/, holding a btop.theme.
  const std::string old_home = tempDir();
  mkdirs(old_home + "/.config/omarchy/themes/kanagawa");
  mkdirs(old_home + "/.config/omarchy/current");
  spit(old_home + "/.config/omarchy/themes/kanagawa/btop.theme", "theme[main_bg]=\"#1f1f28\"\ntheme[main_fg]=\"#dcd7ba\"\n");
  CHECK(symlink((old_home + "/.config/omarchy/themes/kanagawa").c_str(), (old_home + "/.config/omarchy/current/theme").c_str()) == 0);
  t = loadOmarchy(old_home, "");
  CHECK(t.found);
  CHECK_EQ(t.palette.name, std::string("omarchy: kanagawa"));
  CHECK(t.palette.c[theme::BG] == (Rgb{0x1f, 0x1f, 0x28}));
  CHECK_EQ(t.dir, old_home + "/.config/omarchy/current/theme");
  // The newer location wins when both exist.
  const std::vector<std::string> dirs = omarchyThemeDirs("/home/u", "/custom/state");
  CHECK_EQ(dirs.size(), (size_t)3);
  CHECK_EQ(dirs[0], std::string("/home/u/.local/state/omarchy/current/theme"));
  CHECK_EQ(dirs[2], std::string("/home/u/.config/omarchy/current/theme"));
}

// --- config -----------------------------------------------------------------------------------------

void testConfig() {
  g_test = "config";
  Config c;
  std::string err;
  // The shipped example is itself a valid config.
  CHECK(parseConfig(slurp(g_root + "/tui/config.example.toml"), c, err));
  CHECK_EQ(err, std::string(""));
  CHECK_EQ(c.servers.size(), (size_t)1);
  CHECK_EQ(c.servers[0].name, std::string("spark"));
  CHECK_EQ(c.servers[0].port, 30002);
  CHECK(!c.hasSecrets());  // and it holds no token
  CHECK_EQ(c.theme, std::string("auto"));

  const char* full =
      "poll_s = 5   # comment\nstuck_after_s = 0\ntheme = 'nord'\ncolor = \"256\"\n"
      "[[server]]\nhost = \"gpu-box.lan\"\nport = 8000\napi_token = \"abc\"\n"
      "[[server]]\nname = \"spark\"\nhost = \"10.0.0.2\"\nhealth_host = \"10.0.0.2\"\nhealth_port = 9101\nhealth_token = \"t0k\"\n"
      "[agents]\nport = 30003\ntoken = \"key#with\\\"quote\"\n"
      "[health]\ntemp_warn_c = 80\nstuck_s = 0\n";
  CHECK(parseConfig(full, c, err));
  CHECK_EQ(c.poll_s, 5.0);
  CHECK_EQ(c.stuck_after_s, 0);
  CHECK_EQ(c.theme, std::string("nord"));
  CHECK_EQ(c.servers.size(), (size_t)2);
  CHECK_EQ(c.servers[0].displayName(), std::string("gpu-box"));
  CHECK_EQ(c.servers[0].api_token, std::string("abc"));
  CHECK_EQ(c.servers[1].displayName(), std::string("spark"));
  CHECK_EQ(c.servers[1].health_token, std::string("t0k"));
  CHECK_EQ(c.agents.token, std::string("key#with\"quote"));
  CHECK_EQ(c.thresh.temp_warn_c, 80.0f);
  CHECK_EQ(c.thresh.temp_crit_c, 95.0f);  // untouched default
  CHECK_EQ((int)c.thresh.stuck_s, 0);
  CHECK(c.hasSecrets());
  ServerCfg ip;
  ip.host = "10.0.0.2";
  CHECK_EQ(ip.displayName(), std::string("10.0.0.2"));

  const std::pair<const char*, const char*> bad[] = {
      {"", "no [[server]]"},
      {"[[server]]\nname = \"x\"\n", "no host"},
      {"[[server]]\nhost = \"a\"\nprot = 1\n", "line 3: unknown key 'prot' in [[server]]"},
      {"[[server]]\nhost = \"a\"\nport = 70000\n", "line 3: port"},
      {"[[server]]\nhost = \"a\"\nport = \"80\"\n", "expected a number"},
      {"[[server]]\nhost = a\n", "line 2"},
      {"[[server]]\nhost = \"a b\"\n", "host: value not allowed"},
      {"[[server]]\nhost = \"a\"\n[agents]\ntoken = \"has space\"\n", "token: value not allowed"},
      {"[[server]]\nhost = \"a\"\n[agents]\ntoken = \"line\\nbreak\n", "line 4"},
      {"[[server]]\nhost = \"a\"\n[nope]\n", "unknown section [nope]"},
      {"poll_s = 0.5\n[[server]]\nhost = \"a\"\n", "poll_s"},
      {"theme = \"x\" trailing\n[[server]]\nhost = \"a\"\n", "unexpected text"},
      {"[[server]]\nhost = \"a\"\nicons = \"x\"\n", "unknown key 'icons'"},
      {"icons = \"emoji\"\n[[server]]\nhost = \"a\"\n", "icons: value not allowed"},
  };
  for (const auto& b : bad) {
    Config untouched;
    untouched.theme = "kept";
    err.clear();
    CHECK(!parseConfig(b.first, untouched, err));
    if (!has(err, b.second)) printf("  got: %s (wanted: %s)\n", err.c_str(), b.second);
    CHECK(has(err, b.second));
    CHECK_EQ(untouched.theme, std::string("kept"));  // a failed parse changes nothing
  }

  CHECK_EQ(defaultConfigPath("", "/home/u"), std::string("/home/u/.config/sdm-tui/config.toml"));
  CHECK_EQ(defaultConfigPath("/x/cfg", "/home/u"), std::string("/x/cfg/sdm-tui/config.toml"));
  CHECK_EQ(defaultConfigPath("relative", "/home/u"), std::string("/home/u/.config/sdm-tui/config.toml"));
  CHECK_EQ(defaultConfigPath("", ""), std::string(""));
}

void testConfigSecrecy() {
  g_test = "config secrecy";
  CHECK(secretFileOk(0100600, 1000, 1000));
  CHECK(secretFileOk(0100400, 1000, 1000));
  CHECK(!secretFileOk(0100640, 1000, 1000));
  CHECK(!secretFileOk(0100604, 1000, 1000));
  CHECK(!secretFileOk(0100600, 0, 1000));  // someone else's file

  const std::string dir = tempDir();
  const std::string with_token = "[[server]]\nhost = \"a\"\n[agents]\ntoken = \"sekrit-value-123\"\n";
  const std::string path = dir + "/config.toml";
  Config c;
  std::string err;
  spit(path, with_token, 0644);
  CHECK(!loadConfig(path, c, err));
  CHECK(has(err, "chmod 600 " + path));
  CHECK(!has(err, "sekrit"));  // the refusal never repeats the token
  chmod(path.c_str(), 0640);
  CHECK(!loadConfig(path, c, err));
  chmod(path.c_str(), 0600);
  CHECK(loadConfig(path, c, err));
  CHECK_EQ(c.agents.token, std::string("sekrit-value-123"));
  // No token inside: any mode will do.
  spit(path, "[[server]]\nhost = \"a\"\n", 0644);
  CHECK(loadConfig(path, c, err));
  CHECK(!loadConfig(dir + "/absent.toml", c, err));
  CHECK(!loadConfig(dir, c, err));  // a directory
  // A parse error names the file and line, never the value.
  spit(path, "[[server]]\nhost = \"a\"\n[agents]\ntoken = \"sekrit value\"\n", 0600);
  CHECK(!loadConfig(path, c, err));
  CHECK(has(err, "line 4") && !has(err, "sekrit"));

  // --init: a new 0600 file in a new 0700 directory, never an overwrite.
  const std::string fresh = dir + "/new/sub/config.toml";
  CHECK(writePrivateFile(fresh, "x = 1\n", err));
  struct stat st;
  CHECK(stat(fresh.c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);
  CHECK(stat((dir + "/new/sub").c_str(), &st) == 0 && (st.st_mode & 0777) == 0700);
  CHECK(!writePrivateFile(fresh, "y = 2\n", err));
  CHECK(has(err, "already exists"));
  CHECK_EQ(slurp(fresh), std::string("x = 1\n"));
}

// --- keys and colour depth --------------------------------------------------------------------------

void testKeys() {
  g_test = "keys";
  size_t used = 0;
  CHECK_EQ(decodeKey("q", used, false), (int)'q');
  CHECK_EQ(used, (size_t)1);
  CHECK_EQ(decodeKey("\x1b[A", used, false), (int)K_UP);
  CHECK_EQ(used, (size_t)3);
  CHECK_EQ(decodeKey("\x1b[B", used, false), (int)K_DOWN);
  CHECK_EQ(decodeKey("\x1b[C", used, false), (int)K_RIGHT);
  CHECK_EQ(decodeKey("\x1b[D", used, false), (int)K_LEFT);
  CHECK_EQ(decodeKey("\x1bOA", used, false), (int)K_UP);  // application cursor keys
  CHECK_EQ(decodeKey("\x1b[5~", used, false), (int)K_PGUP);
  CHECK_EQ(decodeKey("\x1b[6~", used, false), (int)K_PGDN);
  CHECK_EQ(decodeKey("\x1b[H", used, false), (int)K_HOME);
  CHECK_EQ(decodeKey("\x1b[F", used, false), (int)K_END);
  CHECK_EQ(decodeKey("\x1b[Z", used, false), (int)K_BACKTAB);
  CHECK_EQ(decodeKey("\x1b[1;5C", used, false), (int)K_RIGHT);  // with a modifier
  CHECK_EQ(used, (size_t)6);
  CHECK_EQ(decodeKey("\r", used, false), (int)K_ENTER);
  CHECK_EQ(decodeKey("\n", used, false), (int)K_ENTER);
  // An escape sequence still arriving is not a key yet; once nothing more comes, a lone ESC is Esc.
  CHECK_EQ(decodeKey("\x1b", used, false), (int)K_NONE);
  CHECK_EQ(used, (size_t)0);
  CHECK_EQ(decodeKey("\x1b[", used, false), (int)K_NONE);
  CHECK_EQ(used, (size_t)0);
  CHECK_EQ(decodeKey("\x1b", used, true), (int)K_ESC);
  CHECK_EQ(used, (size_t)1);
  CHECK_EQ(decodeKey("\x1b[", used, true), (int)K_NONE);
  CHECK_EQ(used, (size_t)2);  // dropped
  // Unknown sequences and multi-byte characters are consumed whole, so they cannot turn into keys.
  CHECK_EQ(decodeKey("\x1b[200~q", used, false), (int)K_NONE);
  CHECK_EQ(used, (size_t)6);
  CHECK_EQ(decodeKey("\xC3\xA9q", used, false), (int)K_NONE);
  CHECK_EQ(used, (size_t)2);
  CHECK_EQ(decodeKey("\x1bq", used, false), (int)K_ESC);  // Alt-q is not q
  CHECK_EQ(used, (size_t)1);
  CHECK_EQ(decodeKey("", used, true), (int)K_NONE);

  g_test = "colour depth";
  CHECK(detectColor("", "truecolor", "xterm-256color") == ColorMode::TRUECOLOR);
  CHECK(detectColor("", "24bit", "xterm") == ColorMode::TRUECOLOR);
  CHECK(detectColor("", "", "xterm-256color") == ColorMode::C256);
  CHECK(detectColor("", "", "tmux-256color") == ColorMode::C256);
  CHECK(detectColor("", "", "xterm-ghostty") == ColorMode::TRUECOLOR);
  CHECK(detectColor("", "", "alacritty") == ColorMode::TRUECOLOR);
  CHECK(detectColor("", "", "xterm-kitty") == ColorMode::TRUECOLOR);
  CHECK(detectColor("", "", "linux") == ColorMode::NONE);
  CHECK(detectColor("", "", "dumb") == ColorMode::NONE);
  CHECK(detectColor("", "", "") == ColorMode::NONE);
  CHECK(detectColor("1", "truecolor", "xterm-kitty") == ColorMode::NONE);  // NO_COLOR wins
}

// --- canvas -----------------------------------------------------------------------------------------

void testCanvas() {
  g_test = "canvas";
  Canvas c(10, 3);
  CHECK_EQ(c.text(0, 0, "hello", theme::VALUE), 5);
  CHECK_EQ(c.plain(), std::string("hello\n\n\n"));
  // Cut with an ellipsis, never past the limit or the edge.
  c.text(0, 1, "abcdefghijklmnop", theme::VALUE);
  CHECK_EQ(c.plain(), std::string("hello\nabcdefghi\xE2\x80\xA6\n\n"));
  c.text(0, 2, "abcdef", theme::VALUE, 0, 4);
  CHECK(has(c.plain(), "abc\xE2\x80\xA6\n"));
  // Out of range writes are ignored.
  c.put(-1, 0, U'x', theme::VALUE);
  c.put(10, 0, U'x', theme::VALUE);
  c.put(0, 3, U'x', theme::VALUE);
  c.text(20, 0, "nope", theme::VALUE);
  // One codepoint is one column: wide characters become '?', controls spaces, combining marks vanish.
  CHECK_EQ(columns("a\xE6\x97\xA5" "b"), 3);
  CHECK_EQ(columns("e\xCC\x81"), 1);
  CHECK_EQ(columns("\xF0\x9F\x98\x80"), 1);
  CHECK_EQ(columns("a\tb\x1b[31m"), 8);  // the escape byte is a space: it cannot reach the terminal
  Canvas w(8, 1);
  w.text(0, 0, "\xE6\x97\xA5\x1b[2J\xFF", theme::VALUE);
  CHECK_EQ(w.plain(), std::string("? [2J?\n"));
  const std::string wr = render(w, fromFirmware(0), ColorMode::TRUECOLOR, false);
  CHECK(!has(wr, "\x1b[2J"));

  Canvas r(6, 1);
  r.textRight(6, 0, "ab", theme::VALUE);
  CHECK_EQ(r.plain(), std::string("    ab\n"));
  Canvas b(8, 1);
  b.bar(0, 0, 8, 50, theme::GOOD);
  CHECK_EQ(b.plain(), std::string("\xE2\x96\x88\xE2\x96\x88\xE2\x96\x88\xE2\x96\x88\xE2\x96\x91\xE2\x96\x91\xE2\x96\x91\xE2\x96\x91\n"));
  b.bar(0, 0, 8, 150, theme::GOOD);  // clamped
  CHECK_EQ(b.at(7, 0).ch, (char32_t)0x2588);
  b.bar(0, 0, 8, NAN, theme::GOOD);
  CHECK_EQ(b.at(0, 0).ch, (char32_t)0xB7);
  b.bar(0, 0, 8, 6.25, theme::GOOD);  // half a cell
  CHECK_EQ(b.at(0, 0).ch, (char32_t)0x258C);

  const float d[4] = {0, 5, NAN, 10};
  Canvas s(4, 1);
  s.spark(0, 0, 4, 1, d, 4, 10, theme::DECODE);
  CHECK_EQ(s.at(0, 0).ch, (char32_t)0x2581);  // zero is a reading
  CHECK_EQ(s.at(1, 0).ch, (char32_t)0x2584);
  CHECK_EQ(s.at(2, 0).ch, (char32_t)' ');     // a gap
  CHECK_EQ(s.at(3, 0).ch, (char32_t)0x2588);
  Canvas g(2, 1);
  g.braille(0, 0, 2, 1, d, 4, 10, theme::DECODE);
  CHECK_EQ(g.at(0, 0).ch, (char32_t)(0x2800 + 0x40 + 0x80 + 0x20));  // 1 dot, then 2 dots
  CHECK_EQ(g.at(1, 0).ch, (char32_t)(0x2800 + 0x80 + 0x20 + 0x10 + 0x08));

  Canvas x(20, 3);
  x.box(0, 0, 20, 3, theme::BORDER, "Title", theme::TITLE, "r");
  CHECK_EQ(x.plain(), std::string("\xE2\x95\xAD\xE2\x94\x80 Title \xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80 r \xE2\x94\x80\xE2\x95\xAE\n"
                                 "\xE2\x94\x82                  \xE2\x94\x82\n"
                                 "\xE2\x95\xB0\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80"
                                 "\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x95\xAF\n"));
}

void testRender() {
  g_test = "render";
  const Palette p = fromFirmware(theme::find("dark-cockpit"));
  Canvas c(6, 2);
  c.text(0, 0, "ok", theme::GOOD, A_BOLD);
  c.text(0, 1, "STUCK", theme::BADGE_WAIT_FG, A_BOLD);
  c.shade(0, 1, 5, theme::BADGE_WAIT_BG);
  const std::string tc = render(c, p, ColorMode::TRUECOLOR, true);
  CHECK(has(tc, "\x1b[1;1H"));
  CHECK(has(tc, "\x1b[2;1H"));
  CHECK(has(tc, ";38;2;"));
  const Rgb orange = p.c[theme::BADGE_WAIT_BG];
  CHECK(orange.r == 255 && orange.g > 140 && orange.g < 156 && orange.b == 0);  // the screen's state orange, from RGB565
  CHECK(has(tc, ";48;2;255;" + std::to_string(orange.g) + ";0m"));           // behind STUCK
  CHECK(!has(tc, "\n"));
  const std::string c256 = render(c, p, ColorMode::C256, false);
  CHECK(has(c256, ";38;5;") && has(c256, ";48;5;"));
  CHECK(!has(c256, ";38;2;") && !has(c256, "\x1b[1;1H"));
  CHECK_EQ((int)std::count(c256.begin(), c256.end(), '\n'), 2);
  // No colour: not one colour code, and the filled badge is still filled (reverse video).
  const std::string mono = render(c, p, ColorMode::NONE, false);
  CHECK(!has(mono, "38;") && !has(mono, "48;"));
  CHECK(has(mono, "\x1b[0;1;7mSTUCK"));
  CHECK(has(mono, "\x1b[0;1mok"));
  // Every row ends reset, so nothing leaks past the frame.
  CHECK(has(tc, "\x1b[0m"));
  CHECK_EQ(tc.substr(tc.size() - 4), std::string("\x1b[0m"));
}

// --- pages ------------------------------------------------------------------------------------------

struct FakeEngine {
  // A TensorFold-shaped server whose counters the test moves by hand.
  bool up = true;
  int running = 0;
  double gen = 1000, kv = 0.12;
  std::string metrics() const {
    char buf[1024];
    snprintf(buf, sizeof buf,
             "tensorfold:num_requests_running %d\ntensorfold:num_requests_waiting 0\ntensorfold:prompt_tokens_total 5000\n"
             "tensorfold:generation_tokens_total 1000\ntensorfold:generation_tokens_running %.0f\n"
             "tensorfold:time_to_first_token_seconds_sum 4.2\ntensorfold:time_to_first_token_seconds_count 10\n"
             "tensorfold:stream_state{stream=\"0\",state=\"%s\"} 1\ntensorfold:stream_generation_tokens{stream=\"0\"} %.0f\n"
             "tensorfold:stream_ttft_seconds{stream=\"0\"} 0.31\ntensorfold:stream_request_start_seconds{stream=\"0\"} 1700000000\n"
             "tensorfold:kv_cache_usage_perc{stream=\"0\"} %.3f\n"
             "tensorfold:stream_state{stream=\"1\",state=\"idle\"} 1\ntensorfold:kv_cache_usage_perc{stream=\"1\"} 0\n",
             running, gen - 1000, running ? "decoding" : "idle", gen - 1000, kv);
    return buf;
  }
  Reply get(const std::string& path) const {
    Reply r;
    if (!up) {
      r.curl_rc = 7;  // connection refused
      return r;
    }
    r.curl_rc = 0;
    r.status = 200;
    r.server = "TensorFold";
    if (path == "/health") r.body = "{\"status\": \"ok\", \"version\": \"1.1.8\", \"max_batch_size\": 4}";
    else if (path == "/v1/models") r.body = "{\"data\": [{\"id\": \"demo-flash-27b\", \"context_length\": 262144}]}";
    else if (path == "/metrics") r.body = metrics();
    else r.status = 404;
    return r;
  }
};

// nv-monitor's reply, from the firmware's fixture. That was recorded with the hottest thermal zone at
// 86 C, past the warning threshold; `hot` keeps it, otherwise the zone reads 71 C.
bool g_hot = false;
Reply nvMonitor(const std::string&) {
  Reply r;
  r.curl_rc = 0;
  r.status = 200;
  r.body = slurp(g_root + "/test/fixtures/nv-monitor-dgx-spark/metrics.txt");
  const size_t at = r.body.find("\nnv_cpu_temperature_celsius");
  const size_t eol = at == std::string::npos ? at : r.body.find('\n', at + 1);
  if (!g_hot && eol != std::string::npos) r.body.replace(r.body.rfind(' ', eol) + 1, eol - r.body.rfind(' ', eol) - 1, "71");
  return r;
}

Agent agent(const char* key, char state, const char* name, const char* text, uint32_t age = 60) {
  Agent a{};
  snprintf(a.key, sizeof a.key, "%s", key);
  a.state = state;
  snprintf(a.type, sizeof a.type, "claude");
  snprintf(a.name, sizeof a.name, "%s", name);
  snprintf(a.task, sizeof a.task, "the task of %s", name);
  snprintf(a.text, sizeof a.text, "%s", text);
  a.age_s = age;
  return a;
}

BridgeSnap demoBridge() {
  BridgeSnap b;
  b.configured = b.agents_ok = b.agents_ever = b.models_ok = b.models_ever = true;
  b.agents = {agent("k1", 'D', "finished-one", "all done"), agent("k2", 'W', "worker-one", "compiling the thing"),
              agent("k3", 'B', "needs-approval", "wants to run: rm -rf build"), agent("k4", 'Q', "has-a-question", "which branch?"),
              agent("k5", 'W', "worker-two", "running tests")};
  b.need = 2;
  parseModelsPage("#M1|id=0badcafe|state=serving Demo Flash\n1|Demo Flash|serving||chat\n2|Demo Coder|ready|C|chat\n3|Demo Giant|ready||no room\n", b.models);
  return b;
}

std::string page(const Frame& f, Ui ui, int cols = 80, int rows = 24) {
  Canvas c(cols, rows);
  draw(c, f, ui);
  return c.plain();
}

void checkPageBounds(const std::string& text, int cols, int rows) {
  CHECK_EQ((int)std::count(text.begin(), text.end(), '\n'), rows);
  std::istringstream in(text);
  for (std::string line; std::getline(in, line);) CHECK(columns(line) <= cols);
}

// Drives a MirrorPoller (the firmware's poll sequence and Deriver) and returns what the pages get.
struct Rig {
  FakeEngine engine;
  MirrorPoller poller;
  uint32_t t = 100000;
  explicit Rig(bool health = true, uint32_t stuck_after_s = 10)
      : poller([this](const std::string& path) { return engine.get(path); }, health ? MirrorPoller::Getter(nvMonitor) : MirrorPoller::Getter(), HealthThresholds()) {
    poller.setStuckAfterS(stuck_after_s);
  }
  void poll(int n = 1, uint32_t step_ms = 2000) {
    for (int i = 0; i < n; i++) {
      t += step_ms;
      poller.poll(t);
    }
  }
  Frame frame(uint32_t later_ms = 100) {
    Frame f;
    poller.snapshot(f.server.view, t + later_ms, 2000);
    snprintf(f.server.view.server, sizeof f.server.view.server, "demo-box");
    f.server.name = "demo-box";
    f.server.host = "10.1.2.3";
    f.server.port = 30002;
    f.server.polled = true;
    f.bridge = demoBridge();
    f.clock = "9:14:05 PM";
    f.now_ms = t + later_ms;
    return f;
  }
};

void testEveryPageEverySize() {
  g_test = "every page at every size";
  Rig rig;
  rig.engine.running = 1;
  for (int i = 0; i < 8; i++) {
    rig.engine.gen += 180;
    rig.poll();
  }
  const Frame f = rig.frame();
  CHECK(f.server.view.state == ServerState::BUSY);
  CHECK(f.server.view.health.enabled && f.server.view.health.ok);
  const int sizes[][2] = {{80, 24}, {60, 16}, {100, 30}, {132, 43}, {200, 60}, {61, 17}, {79, 23}, {81, 25}, {59, 24}, {80, 15}, {20, 5}, {1, 1}};
  for (const auto& sz : sizes) {
    for (int p = 0; p < P_COUNT; p++) {
      for (int overlay = 0; overlay < 3; overlay++) {
        Ui ui;
        ui.page = p;
        ui.help = overlay == 1;
        ui.picker = overlay == 2;
        ui.theme_names = {"auto", "nord", "dracula"};
        ui.nerd = (p + overlay) % 2;
        Canvas c(sz[0], sz[1]);
        draw(c, f, ui);
        const std::string text = c.plain();
        CHECK_EQ((int)std::count(text.begin(), text.end(), '\n'), sz[1]);
        // No line is ever wider than the window.
        std::istringstream in(text);
        for (std::string line; std::getline(in, line);) CHECK(columns(line) <= sz[0]);
        for (ColorMode m : {ColorMode::TRUECOLOR, ColorMode::C256, ColorMode::NONE}) CHECK(!render(c, fromFirmware(p), m, true).empty());
      }
    }
  }
  // At the smallest supported size every page still shows the server, the model and the state.
  for (int p = 0; p < P_COUNT; p++) {
    Ui ui;
    ui.page = p;
    const std::string text = page(f, ui, MIN_COLS, MIN_ROWS);
    CHECK(has(text, "demo-box"));
    CHECK(has(text, "demo-flash-27b"));
    CHECK(has(text, "OK BUSY"));
    CHECK(has(text, std::string(pageName(p))));
  }
  // Too small for a page: the state is still the first thing said.
  Ui ui;
  const std::string tiny = page(f, ui, 40, 6);
  CHECK(has(tiny, "OK BUSY  demo-box"));
  CHECK(has(tiny, "window too small: 40x6, need 60x16"));
}

void testLargeWindows() {
  g_test = "large windows";
  Rig rig;
  rig.engine.running = 1;
  for (int i = 0; i < 8; i++) {
    rig.engine.gen += 180;
    rig.poll();
  }
  Frame f = rig.frame();
  f.server.view.pp_per_request = false;
  for (int i = 0; i < RING_LEN; i++) f.server.view.pp_hist[i] = 80;
  Ui ui;
  const std::string large = page(f, ui, 176, 95);
  for (const char* title : {"Activity", "GPU", "Streams", "KV %", "Averages", "Machine", "Agents", "Models"}) CHECK(has(large, title));
  CHECK(has(large, "PP live tok/s") || has(large, "PP per request tok/s"));
  CHECK(has(large, "peak"));
  checkPageBounds(large, 176, 95);

  // Below either threshold the compact dashboard is used; the large-only panels stay absent.
  for (const auto& sz : {std::pair<int, int>{119, 50}, {120, 49}, {80, 24}}) {
    const std::string text = page(f, ui, sz.first, sz.second);
    checkPageBounds(text, sz.first, sz.second);
    CHECK(has(text, "Activity") && has(text, "Streams") && has(text, "Agents"));
    CHECK(!has(text, "PP live tok/s") && !has(text, "KV %") && !has(text, "Machine") && !has(text, "Models"));
  }

  // No health endpoint and no agent grid: both sources say so without inventing values.
  Rig bare(false);
  bare.poll(3);
  Frame b = bare.frame();
  b.bridge = BridgeSnap();
  b.bridge.agents_status = b.bridge.models_status = "not configured";
  for (const auto& sz : {std::pair<int, int>{176, 95}, {80, 24}}) {
    const std::string text = page(b, ui, sz.first, sz.second);
    checkPageBounds(text, sz.first, sz.second);
    CHECK(has(text, "no health endpoint configured"));
    CHECK(has(text, "agent grid not configured"));
  }

  Frame zero = rig.frame();
  zero.bridge.agents.clear();
  zero.bridge.need = 0;
  zero.bridge.agents_ok = zero.bridge.agents_ever = true;
  CHECK(has(page(zero, ui, 176, 95), "no agents running"));
  ui.page = P_AGENTS;
  CHECK(has(page(zero, ui, 176, 95), "no agents running"));
  checkPageBounds(page(zero, ui, 176, 95), 176, 95);

  Frame many = rig.frame();
  many.bridge.agents.clear();
  many.bridge.need = 0;
  many.bridge.agents_ok = many.bridge.agents_ever = true;
  for (int i = 0; i < 30; i++) {
    char key[12], name[20];
    snprintf(key, sizeof key, "k%02d", i);
    snprintf(name, sizeof name, "agent-%02d", i);
    many.bridge.agents.push_back(agent(key, 'W', name, "invented status text"));
  }
  ui.page = P_DASH;
  const std::string crowded = page(many, ui, 120, 50);
  checkPageBounds(crowded, 120, 50);
  CHECK(has(crowded, "30 in all"));
  ui.page = P_AGENTS;
  checkPageBounds(page(many, ui, 176, 95), 176, 95);
}

void testReviewLargeWindows() {
  g_test = "large window review";
  Rig rig;
  rig.engine.running = 1;
  rig.poll(8);
  Frame base = rig.frame();
  base.server.view.pp_per_request = false;
  for (int i = 0; i < RING_LEN; i++) base.server.view.pp_hist[i] = 80;
  Ui ui;

  const auto crowded = [&](int count) {
    Frame f = base;
    f.bridge.agents.clear();
    f.bridge.need = 0;
    for (int i = 0; i < count; i++) {
      char key[12], name[20];
      snprintf(key, sizeof key, "k%02d", i);
      snprintf(name, sizeof name, "agent-%02d", i);
      const char state = i % 4 == 0 ? 'B' : i % 4 == 1 ? 'Q' : i % 4 == 2 ? 'W' : 'D';
      Agent a = agent(key, state, name, "working");
      if (i == 0) a.text[0] = '\0';
      snprintf(a.task, sizeof a.task, "You are working inside Orca... Your task ID is");
      snprintf(a.use, sizeof a.use, "ctx 99%%");
      f.bridge.agents.push_back(a);
      f.bridge.need += state == 'B' || state == 'Q';
    }
    std::string body = "#M1|id=0badcafe|state=serving Demo Model 00\n";
    const char* states[] = {"serving", "loaded", "ready", "idle", "absent"};
    for (int i = 0; i < 40; i++) {
      char line[160];
      snprintf(line, sizeof line, "%d|Demo Model %02d|%s||chat\n", i + 1, i, states[std::min(i, 4)]);
      body += line;
    }
    CHECK(parseModelsPage(body.c_str(), f.bridge.models));
    snprintf(f.server.view.model, sizeof f.server.view.model, "Demo Model 00");
    return f;
  };
  const auto check_titles = [&](const std::string& text) {
    for (const char* title : {"Activity", "GPU", "Streams", "KV %", "Averages", "Machine", "Agents", "Models"})
      CHECK(has(text, title));
    CHECK(has(text, "PP live tok/s") || has(text, "PP per request tok/s"));
  };

  Frame fourteen = crowded(14);
  const std::string dash = page(fourteen, ui, 176, 95);
  check_titles(dash);
  checkPageBounds(dash, 176, 95);
  CHECK(has(dash, "Models (40)"));
  CHECK(has(dash, "+32 more, press 6"));
  CHECK(has(dash, "Demo Model 07"));
  CHECK(!has(dash, "Demo Model 08"));
  CHECK(has(dash, "engine TensorFold \xC2\xB7 Demo Model 00"));
  CHECK(!has(dash, "You are working inside"));
  CHECK(has(dash, "RAM") && dash.find("RAM") == dash.rfind("RAM"));
  const size_t models_at = dash.find("Models (40)");
  if (models_at != std::string::npos) {
    const size_t serving = dash.find("Demo Model 00", models_at);
    const size_t loaded = dash.find("Demo Model 01", models_at);
    const size_t ready = dash.find("Demo Model 02", models_at);
    const size_t idle = dash.find("Demo Model 03", models_at);
    CHECK(serving != std::string::npos && loaded != std::string::npos && ready != std::string::npos && idle != std::string::npos);
    CHECK(serving < loaded && loaded < ready && ready < idle);
  }

  Frame thirty = crowded(30);
  const std::string dash30 = page(thirty, ui, 176, 95);
  check_titles(dash30);
  checkPageBounds(dash30, 176, 95);
  CHECK(has(dash30, "Models (40)"));
  const std::string dash80 = page(thirty, ui, 176, 80);
  check_titles(dash80);
  checkPageBounds(dash80, 176, 80);
  CHECK(has(dash80, "more, press 5"));

  for (const auto& sz : {std::pair<int, int>{119, 50}, {120, 49}, {80, 24}}) {
    const std::string text = page(fourteen, ui, sz.first, sz.second);
    checkPageBounds(text, sz.first, sz.second);
    CHECK(!has(text, "Models (40)"));
    CHECK(!has(text, "Machine"));
  }

  Frame kv = base;
  for (int i = 0; i < RING_LEN; i++) {
    kv.server.view.pp_hist[i] = NAN;
    kv.server.view.kv_hist[i] = 13.8f;
  }
  kv.server.view.kv_pct = 13.8f;
  Canvas c(176, 95);
  draw(c, kv, ui);
  int kv_top = -1, y = 0;
  std::istringstream in(c.plain());
  for (std::string line; std::getline(in, line); y++)
    if (has(line, "KV %")) {
      kv_top = y;
      break;
    }
  CHECK(kv_top >= 0);
  if (kv_top >= 0) {
    int bottom = -1;
    for (y = kv_top + 1; y < c.h(); y++)
      if (c.at(0, y).ch == U'╰') {
        bottom = y;
        break;
      }
    CHECK(bottom > kv_top);
    if (bottom > kv_top) {
      int filled_rows = 0;
      for (y = kv_top + 1; y < bottom; y++) {
        bool dots = false;
        for (int x = 0; x < c.w(); x++) {
          const char32_t ch = c.at(x, y).ch;
          dots |= ch >= 0x2800 && ch <= 0x28ff;
        }
        filled_rows += dots;
      }
      CHECK(filled_rows > 0);
      CHECK(filled_rows * 4 < bottom - kv_top - 1);
    }
  }
  CHECK(has(c.plain(), "peak 13.8%"));
}

void testGraphPeaks() {
  g_test = "graph peaks";
  Frame f;
  View& v = f.server.view;
  v.state = ServerState::IDLE;
  v.running = 0;
  Ui ui;
  const auto clear = [&] {
    for (int i = 0; i < RING_LEN; i++) v.tg_hist[i] = NAN;
  };
  for (int at : {0, RING_LEN - 1}) {
    clear();
    v.tg_hist[at] = 240;
    ui.page = P_DASH;
    const std::string dash = page(f, ui, 176, 95);
    CHECK(has(dash, "peak") && has(dash, "240"));
    checkPageBounds(dash, 176, 95);
    ui.page = P_GRAPHS;
    CHECK(has(page(f, ui, 176, 95), "peak"));
  }
  clear();
  for (int i = 0; i < RING_LEN; i++) v.tg_hist[i] = 50;
  ui.page = P_DASH;
  CHECK(has(page(f, ui, 176, 95), "peak"));
  clear();
  for (int i = 0; i < RING_LEN; i++) v.tg_hist[i] = 0;
  CHECK(has(page(f, ui, 176, 95), "peak"));
  clear();
  const std::string empty = page(f, ui, 176, 95);
  CHECK(has(empty, "no data"));
  CHECK(!has(empty, "peak "));

  // An events-only series with no completed request is not a prompt-speed history.
  v.pp_per_request = true;
  for (int i = 0; i < RING_LEN; i++) v.pp_hist[i] = 0;
  const std::string no_pp = page(f, ui, 176, 95);
  CHECK(!has(no_pp, "PP per request tok/s"));

  // A spike in a compressed ring must survive as the maximum of its column.
  clear();
  v.tg_hist[0] = 100;
  v.tg_hist[1] = 1;
  Canvas compressed(10, 4);
  compressed.braille(0, 0, 10, 4, v.tg_hist, RING_LEN, 100, theme::DECODE);
  bool spike = false;
  for (int y = 0; y < 4; y++) spike |= compressed.at(0, y).ch >= 0x2800 && compressed.at(0, y).ch <= 0x28ff;
  CHECK(spike);
}

void testPagesShowTheSameNumbers() {
  g_test = "page contents";
  Rig rig;
  rig.engine.running = 1;
  for (int i = 0; i < 8; i++) {
    rig.engine.gen += 180;  // 90 tok/s at 2 s polls
    rig.poll();
  }
  const Frame f = rig.frame();
  const View& v = f.server.view;
  CHECK(std::fabs(v.tg_live - 90.0f) < 0.5f);
  Ui ui;
  const std::string dash = page(f, ui);
  CHECK(has(dash, "SYSTEM-D  demo-box"));
  CHECK(has(dash, "TensorFold \xC2\xB7 demo-flash-27b"));
  CHECK(has(dash, "GENERATING"));
  CHECK(has(dash, "TG 90.0 tok/s"));
  CHECK(has(dash, "run 1/4"));
  CHECK(has(dash, "#0  decoding"));
  CHECK(has(dash, "GPU \xC2\xB7 NVIDIA GB10"));
  CHECK(has(dash, "Temp  72\xC2\xB0" "C"));
  CHECK(has(dash, "Power 48.5W"));
  CHECK(has(dash, "Agents \xC2\xB7 2 working \xC2\xB7 2 need you"));
  CHECK(has(dash, "2 need you"));
  // Most urgent first, whatever order the bridge listed them in.
  CHECK(dash.find("needs-approval") < dash.find("has-a-question"));
  CHECK(dash.find("has-a-question") < dash.find("worker-one"));
  CHECK(dash.find("worker-two") < dash.find("finished-one"));
  CHECK(has(dash, "APPROVE?"));
  CHECK(!has(dash, "HOT") && !has(dash, "WARN"));
  CHECK(has(dash, "OK \xC2\xB7 warn 85"));

  ui.page = P_STREAMS;
  const std::string streams = page(f, ui);
  CHECK(has(streams, "Streams (2)"));
  CHECK(has(streams, "TG  live 90.0/s"));
  CHECK(has(streams, "TTFT   420ms"));
  ui.page = P_GRAPHS;
  const std::string graphs = page(f, ui);
  CHECK(has(graphs, "TG live tok/s") && has(graphs, "120s") && has(graphs, "KV %"));
  CHECK(has(graphs, "now") && has(graphs, "90.0"));
  CHECK(has(graphs, "\xE2\xA3\xBF") || has(graphs, "\xE2\xA3\x80") || has(graphs, "\xE2\xA3\xA4"));  // braille dots
  ui.page = P_HEALTH;
  const std::string health = page(f, ui);
  CHECK(has(health, "Temp   72\xC2\xB0" "C"));
  CHECK(has(health, "Power  48.5 W"));
  CHECK(has(health, "Machine"));
  CHECK(has(health, "RAM    94.2G/128G 73.6%"));
  CHECK(has(health, "Zone   71\xC2\xB0" "C"));
  ui.page = P_AGENTS;
  const std::string agents = page(f, ui);
  CHECK(has(agents, "f filter: all (5)"));
  CHECK(has(agents, "wants to run: rm -rf build"));
  CHECK(has(agents, "answer it on the touchscreen: this view is read-only"));
  ui.filter = AGENTS_WORK;
  CHECK(has(page(f, ui), "f filter: work (2)"));
  CHECK(!has(page(f, ui), "needs-approval"));
  ui.filter = AGENTS_NEED;
  CHECK(has(page(f, ui), "f filter: need (2)"));
  ui.filter = AGENTS_ALL;
  ui.page = P_MODELS;
  const std::string models = page(f, ui);
  CHECK(has(models, "engine TensorFold \xC2\xB7 demo-flash-27b \xC2\xB7 context 262K"));
  CHECK(has(models, "hub    serving Demo Flash"));
  CHECK(has(models, "Models (3) \xC2\xB7 1 loaded"));
  CHECK(has(models, "SERVING"));
  CHECK(has(models, "read-only here"));

  // No health endpoint and no agent grid configured: said plainly, not shown as a fault.
  Rig bare(false);
  bare.poll(3);
  Frame b = bare.frame();
  b.bridge = BridgeSnap();
  b.bridge.agents_status = b.bridge.models_status = "not configured";
  ui = Ui();
  CHECK(has(page(b, ui), "no health endpoint configured"));
  CHECK(has(page(b, ui), "agent grid not configured"));
  CHECK(has(page(b, ui), "OK IDLE"));
  ui.page = P_HEALTH;
  CHECK(has(page(b, ui), "no health endpoint configured"));
  ui.page = P_AGENTS;
  CHECK(has(page(b, ui), "agent grid not configured"));
  ui.page = P_MODELS;
  CHECK(has(page(b, ui), "agent grid not configured"));

  // A bridge that stopped answering keeps its last list, marked stale with the reason.
  Frame s = rig.frame();
  s.bridge.agents_ok = false;
  s.bridge.agents_status = "bridge unreachable";
  s.bridge.agents_ok_ms = s.now_ms - 45000;
  ui = Ui();
  ui.page = P_AGENTS;
  const std::string stale = page(s, ui);
  CHECK(has(stale, "~ STALE") && has(stale, "bridge unreachable") && has(stale, "last answer 45s ago"));
  CHECK(has(stale, "needs-approval"));
  // One that never answered shows only why.
  s.bridge.agents_ever = false;
  s.bridge.agents.clear();
  s.bridge.agents_status = "bridge: wrong token";
  CHECK(has(page(s, ui), "bridge: wrong token"));
  CHECK(!has(page(s, ui), "needs-approval"));
}

// Whether `needle` is drawn in reverse video and bold in a no-colour rendering of the frame.
bool reversedInMono(const Frame& f, Ui ui, const std::string& needle) {
  Canvas c(80, 24);
  draw(c, f, ui);
  const std::string mono = render(c, fromFirmware(0), ColorMode::NONE, false);
  if (has(mono, "38;") || has(mono, "48;")) return false;  // not colourless
  const size_t at = mono.find(needle);
  if (at == std::string::npos) return false;
  const size_t sgr = mono.rfind("\x1b[", at);
  return sgr != std::string::npos && mono.compare(sgr, 8, "\x1b[0;1;7m") == 0;
}

void testDoneStreamRendering() {
  g_test = "done stream rendering";
  Frame f;
  View& v = f.server.view;
  v.state = ServerState::IDLE;
  v.running = 0;
  v.max_batch = 4;
  v.n_streams = 1;
  v.streams[0] = {0, StreamState::DONE, 25.0f, 65536.0f, 0.61f, 50.0f};
  Ui ui;
  ui.page = P_STREAMS;
  Canvas c(80, 24);
  draw(c, f, ui);
  int row = -1, n = 0;
  std::istringstream in(c.plain());
  for (std::string line; std::getline(in, line); n++) {
    if (line.find("done") != std::string::npos) {
      row = n;
      break;
    }
  }
  CHECK(row >= 0);
  if (row < 0) return;
  CHECK_EQ((int)c.at(6, row).fg, (int)theme::DIM);
  CHECK_EQ((int)c.at(22, row).fg, (int)theme::DIM);
  CHECK_EQ((int)c.at(31, row).fg, (int)theme::DIM);
  CHECK_EQ((int)c.at(39, row).fg, (int)theme::DIM);
  CHECK_EQ((int)c.at(50, row).fg, (int)theme::DIM);
  CHECK_EQ((int)c.at(53, row).fg, (int)theme::DIM);
}

void testStuckStaleDown() {
  g_test = "stuck";
  Ui ui;
  Rig rig(true, 10);
  rig.engine.running = 1;
  for (int i = 0; i < 4; i++) {
    rig.engine.gen += 180;
    rig.poll();
  }
  CHECK(rig.frame().server.view.state == ServerState::BUSY);
  CHECK(!has(page(rig.frame(), ui), "STUCK"));
  rig.poll(7);  // a request still running, and not one token in 14 s (the limit here is 10)
  Frame f = rig.frame();
  CHECK(f.server.view.state == ServerState::STUCK);
  for (int p = 0; p < P_COUNT; p++) {  // on every page
    ui.page = p;
    const std::string text = page(f, ui);
    CHECK(has(text, " ! REQUEST STUCK 14s"));
    CHECK(has(text, "demo-box") && has(text, "demo-flash-27b"));  // and still which server and model
    CHECK(reversedInMono(f, ui, " ! REQUEST STUCK"));
  }
  ui.page = P_DASH;
  CHECK(has(page(f, ui), "! STUCK 14s"));
  CHECK(has(page(f, ui), "no token progress"));
  CHECK(reversedInMono(f, ui, "! STUCK 14s"));
  // In colour the band is the theme's alert roles; in the original themes that is a filled band.
  {
    Canvas c(80, 24);
    draw(c, f, ui);
    CHECK_EQ((int)c.at(5, 0).bg, (int)theme::ALERT_WARN_BG);
    CHECK_EQ((int)c.at(79, 0).bg, (int)theme::ALERT_WARN_BG);  // the whole row
    CHECK_EQ((int)c.at(5, 0).fg, (int)theme::ALERT_WARN_FG);
  }
  // Tokens flow again: the alert goes.
  rig.engine.gen += 180;
  rig.poll();
  CHECK(!has(page(rig.frame(), ui), "STUCK"));

  g_test = "stale and down";
  Rig r2;
  r2.poll(4);
  CHECK(has(page(r2.frame(), ui), "OK IDLE"));
  r2.engine.up = false;
  r2.poll(2);  // failing, and the last good poll is more than three intervals old: the numbers are stale
  f = r2.frame(3000);
  CHECK(f.server.view.state == ServerState::STALE);
  CHECK(has(page(f, ui), " ! DATA STALE ! "));
  CHECK(has(page(f, ui), "stale"));
  CHECK(has(page(f, ui), "~ STALE"));
  CHECK(reversedInMono(f, ui, " ! DATA STALE"));
  r2.poll(1);  // three failures in a row: down
  f = r2.frame();
  CHECK(f.server.view.state == ServerState::DOWN);
  for (int p = 0; p < P_COUNT; p++) {
    ui.page = p;
    CHECK(has(page(f, ui), " !! SERVER DOWN !! "));
    CHECK(has(page(f, ui), "refused"));  // and why
    CHECK(reversedInMono(f, ui, " !! SERVER DOWN"));
  }
  ui.page = P_DASH;
  CHECK(has(page(f, ui), "!! DOWN"));
  {
    Canvas c(80, 24);
    draw(c, f, ui);
    CHECK_EQ((int)c.at(5, 0).bg, (int)theme::ALERT_CRIT_BG);
  }
  CHECK(has(page(f, ui, 40, 6), "!! DOWN  demo-box"));  // even in a window too small for a page
  // What it last read stays up, but cannot pass for live: labelled, and nothing in a live colour or bold.
  for (int p : {(int)P_DASH, (int)P_STREAMS, (int)P_GRAPHS}) {
    ui.page = p;
    Canvas c(100, 30);
    draw(c, f, ui);
    CHECK(has(c.plain(), "last values"));
    int live = 0;
    // On the dashboard the GPU panel (right) and the agents (below) are other sources, still answering.
    const int x1 = p == P_DASH ? 40 : 100, y1 = p == P_DASH ? 12 : 29;
    for (int y = 2; y < y1; y++) {
      for (int x = 0; x < x1; x++) {
        const tui::Cell& k = c.at(x, y);
        if (k.ch == U' ' || k.bg != theme::BG) continue;
        if (k.fg == theme::STATE_BAD || k.fg == theme::STATE_WAIT) continue;
        if (k.fg != theme::DIM || (k.attr & A_BOLD)) live++;
      }
    }
    CHECK_EQ(live, 0);
  }
  ui.page = P_DASH;
  r2.engine.up = true;
  r2.poll(1);
  CHECK(!has(page(r2.frame(), ui), "DOWN"));
  CHECK(!has(page(r2.frame(), ui), "last values"));

  // The GPU health source going quiet is marked on its own, without touching the engine's state.
  g_test = "health stale";
  Frame h = rig.frame();
  h.server.view.health.ok = false;
  h.server.view.health.stale = true;
  h.server.view.health.age_s = 12;
  snprintf(h.server.view.health.error, sizeof h.server.view.health.error, "timeout");
  ui.page = P_HEALTH;
  CHECK(has(page(h, ui), "~ STALE") && has(page(h, ui), "health stale 12s") && has(page(h, ui), "timeout"));
  CHECK(has(page(h, ui), "Temp   72"));  // the last values stay, labelled as old
  CHECK(reversedInMono(h, ui, "~ STALE"));
  ui.page = P_DASH;
  CHECK(has(page(h, ui), "GPU stale"));

  g_test = "state words";
  CHECK_EQ(std::string(stateWord(ServerState::DOWN).text), std::string("!! DOWN"));
  CHECK_EQ(std::string(stateWord(ServerState::STUCK).text), std::string("! STUCK"));
  CHECK_EQ(std::string(stateWord(ServerState::STALE).text), std::string("~ STALE"));
  CHECK_EQ(std::string(stateWord(ServerState::BUSY).text), std::string("OK BUSY"));
  CHECK_EQ((int)stateWord(ServerState::DOWN).role, (int)theme::STATE_BAD);
  CHECK_EQ((int)stateWord(ServerState::STUCK).role, (int)theme::STATE_WAIT);
}

void testAlertKeepsTheState() {
  g_test = "an alert keeps the state";
  // A hot thermal zone raises the firmware's alert band. It must not hide whether the model is busy.
  g_hot = true;
  Rig rig;
  rig.engine.running = 1;
  for (int i = 0; i < 4; i++) {
    rig.engine.gen += 180;
    rig.poll();
  }
  g_hot = false;
  const Frame f = rig.frame();
  Ui ui;
  for (int cols : {60, 80, 132}) {
    const std::string text = page(f, ui, cols, 24);
    CHECK(has(text, " ! ZONE HOT 86C ! "));
    CHECK(has(text, "OK BUSY"));
    CHECK(has(text, "demo-flash-27b"));
    CHECK(cols < 80 || has(text, "demo-box"));  // at 60 columns the model outranks the server's name
  }
  CHECK(has(page(f, ui), "! WARN") && has(page(f, ui), "Zone 86"));
  CHECK(reversedInMono(f, ui, " ! ZONE HOT"));
  CHECK(reversedInMono(f, ui, "OK BUSY"));

  g_test = "overdue poll";
  // A poll that never finishes leaves an old view behind: it is marked stale before it is drawn.
  ServerSnap s = f.server;
  s.at_ms = 50000;
  markOverdue(s, 50000 + 6999, 2000);
  CHECK(s.view.state == ServerState::BUSY);  // three intervals and a second of grace
  markOverdue(s, 50000 + 9000, 2000);
  CHECK(s.view.state == ServerState::STALE);
  CHECK_EQ(std::string(s.view.status), std::string("stale 9s \xC2\xB7 no poll finished"));
  Frame late = f;
  late.server = s;
  late.server.view.health = HealthView();  // without the hot zone: the stale band is then the alert
  CHECK(has(page(late, ui), " ! DATA STALE ! "));
  CHECK(has(page(late, ui), "no poll finished"));
  ServerSnap down = f.server;
  down.view.state = ServerState::DOWN;
  down.at_ms = 0;
  markOverdue(down, 900000, 2000);
  CHECK(down.view.state == ServerState::DOWN);  // down stays down
  ServerSnap never;
  never.view.state = ServerState::CONNECTING;
  markOverdue(never, 900000, 2000);
  CHECK(never.view.state == ServerState::CONNECTING);
}

void testKeyHandling() {
  g_test = "key handling";
  Rig rig;
  rig.poll(2);
  Frame f = rig.frame();
  f.nservers = 2;
  Ui ui;
  ui.theme_names = {"auto", "a", "b", "c"};
  for (int k = '1'; k <= '6'; k++) {
    CHECK(handleKey(k, ui, f) == Action::NONE);
    CHECK_EQ(ui.page, k - '1');
  }
  CHECK((handleKey('l', ui, f), ui.page) == P_DASH);  // wraps
  CHECK((handleKey('h', ui, f), ui.page) == P_MODELS);
  CHECK((handleKey(K_RIGHT, ui, f), ui.page) == P_DASH);
  CHECK((handleKey(K_TAB, ui, f), ui.page) == P_STREAMS);
  CHECK((handleKey(K_BACKTAB, ui, f), ui.page) == P_DASH);
  CHECK((handleKey(K_LEFT, ui, f), ui.page) == P_MODELS);
  CHECK(handleKey('q', ui, f) == Action::QUIT);
  CHECK(handleKey(3, ui, f) == Action::QUIT);  // Ctrl-C arriving as a byte
  CHECK(handleKey('r', ui, f) == Action::REFRESH);
  CHECK(handleKey(K_NONE, ui, f) == Action::NONE);
  CHECK((handleKey('s', ui, f), ui.server) == 1);
  CHECK((handleKey('s', ui, f), ui.server) == 0);

  // Selection on the agents page: clamped to the list, vim keys and arrows.
  ui.page = P_AGENTS;
  CHECK((handleKey('j', ui, f), ui.agent_sel) == 1);
  CHECK((handleKey(K_DOWN, ui, f), ui.agent_sel) == 2);
  CHECK((handleKey('G', ui, f), ui.agent_sel) == 4);
  CHECK((handleKey('j', ui, f), ui.agent_sel) == 4);
  CHECK((handleKey('k', ui, f), ui.agent_sel) == 3);
  CHECK((handleKey('g', ui, f), ui.agent_sel) == 0);
  CHECK((handleKey('k', ui, f), ui.agent_sel) == 0);
  CHECK((handleKey(4, ui, f), ui.agent_sel) == 4);   // Ctrl-d
  CHECK((handleKey(21, ui, f), ui.agent_sel) == 0);  // Ctrl-u
  CHECK((handleKey('f', ui, f), ui.filter) == AGENTS_NEED);
  CHECK((handleKey('G', ui, f), ui.agent_sel) == 1);  // two need the user
  CHECK((handleKey('f', ui, f), ui.filter) == AGENTS_WORK);
  CHECK_EQ(ui.agent_sel, 0);  // a new filter starts at the top
  handleKey('f', ui, f);
  CHECK((handleKey('f', ui, f), ui.filter) == AGENTS_ALL);
  // The selected row is the one drawn selected, and the detail pane is about it.
  handleKey('j', ui, f);
  const std::string text = page(f, ui);
  CHECK(has(text, "\xE2\x96\xB6 WAITING   has-a-question"));
  CHECK(has(text, "\xE2\x94\x80 has-a-question \xE2\x94\x80"));
  ui.page = P_MODELS;
  CHECK((handleKey('G', ui, f), ui.model_sel) == 2);
  ui.page = P_DASH;
  CHECK((handleKey('j', ui, f), ui.agent_sel) == 1);  // nothing to move on the dashboard

  // A selection beyond a list that shrank is pulled back when drawn.
  ui.page = P_AGENTS;
  ui.agent_sel = 99;
  Canvas c(80, 24);
  draw(c, f, ui);
  CHECK_EQ(ui.agent_sel, 4);

  // Help: any key closes it, and that key does nothing else (except quit).
  ui.page = P_DASH;
  handleKey('?', ui, f);
  CHECK(ui.help);
  CHECK(has(page(f, ui), "Read-only: nothing here approves an agent"));
  CHECK(handleKey('3', ui, f) == Action::NONE);
  CHECK(!ui.help);
  CHECK_EQ(ui.page, (int)P_DASH);
  handleKey('?', ui, f);
  CHECK(handleKey('q', ui, f) == Action::QUIT);
  ui.help = false;

  // Theme picker: moving previews, Enter keeps, Esc goes back to where it started.
  ui.theme_index = 1;
  handleKey('t', ui, f);
  CHECK(ui.picker && ui.picker_sel == 1);
  CHECK(has(page(f, ui), "Theme"));
  CHECK(handleKey('j', ui, f) == Action::THEME);
  CHECK_EQ(ui.picker_sel, 2);
  CHECK(handleKey('1', ui, f) == Action::NONE);  // page keys are not live under the picker
  CHECK_EQ(ui.page, (int)P_DASH);
  ui.theme_index = ui.picker_sel;  // what main does on THEME
  CHECK(handleKey(K_ESC, ui, f) == Action::THEME);
  CHECK(!ui.picker);
  CHECK_EQ(ui.picker_sel, 1);  // back to the theme it was opened on, not the one being previewed
  ui.theme_index = ui.picker_sel;
  handleKey('t', ui, f);
  handleKey('G', ui, f);
  CHECK_EQ(ui.picker_sel, 3);
  CHECK(handleKey('j', ui, f) == Action::NONE);  // already at the end
  CHECK(handleKey(K_ENTER, ui, f) == Action::NONE);
  CHECK(!ui.picker);
  ui.theme_index = 3;
  CHECK(handleKey('T', ui, f) == Action::THEME);
  CHECK_EQ(ui.picker_sel, 0);  // wraps to auto
}

void testWrapAndOrder() {
  g_test = "wrap";
  std::vector<std::string> w = wrap("the quick brown fox jumps over the lazy dog", 10, 9);
  CHECK_EQ(w.size(), (size_t)5);
  CHECK_EQ(w[0], std::string("the quick"));
  CHECK_EQ(w[4], std::string("dog"));
  w = wrap("the quick brown fox jumps over the lazy dog", 10, 2);
  CHECK_EQ(w.size(), (size_t)2);
  CHECK_EQ(w[1], std::string("brown fox\xE2\x80\xA6"));
  w = wrap("averyveryverylongwordindeed", 10, 2);
  CHECK_EQ(w[0], std::string("averyveryv"));
  CHECK_EQ(w[1], std::string("erylongwo\xE2\x80\xA6"));
  for (const std::string& line : wrap("some text that is cut at ten columns per line no matter what", 10, 3)) CHECK(columns(line) <= 10);
  CHECK(wrap("", 10, 3).empty());
  CHECK(wrap("text", 2, 3).empty());

  g_test = "agent order";
  const BridgeSnap b = demoBridge();
  const std::vector<Agent> all = agentsFor(b, AGENTS_ALL);
  CHECK_EQ(all.size(), (size_t)5);
  CHECK_EQ(std::string(all[0].name), std::string("needs-approval"));
  CHECK_EQ(std::string(all[1].name), std::string("has-a-question"));
  CHECK_EQ(std::string(all[2].name), std::string("worker-one"));  // the bridge's order within a state
  CHECK_EQ(std::string(all[3].name), std::string("worker-two"));
  CHECK_EQ(std::string(all[4].name), std::string("finished-one"));
  CHECK_EQ(agentsFor(b, AGENTS_NEED).size(), (size_t)2);
  CHECK_EQ(agentsFor(b, AGENTS_WORK).size(), (size_t)2);
  CHECK_EQ(agentsFor(b, AGENTS_DONE).size(), (size_t)1);
}

// --- the signed bridge fetch ------------------------------------------------------------------------

const char* const KEY = "test-signing-key";

struct FakeBridge {
  int total = 20;        // agents it has
  int status = 200;      // what it answers with
  bool sign = true;      // whether it signs its reply
  bool tamper = false;   // whether the body is changed after signing
  std::string body403;
  std::vector<std::string> paths;  // what was asked
} g_bridge;

std::string hex16(const std::string& a, const std::string& b) {
  uint8_t mac[32];
  sign::hmacSha256(KEY, (const uint8_t*)a.data(), a.size(), (const uint8_t*)b.data(), b.size(), mac);
  char out[33];
  for (int i = 0; i < 16; i++) snprintf(out + 2 * i, 3, "%02x", mac[i]);
  return out;
}

Reply fakeBridgeGet(const std::string& url, int, const std::string& token) {
  Reply r;
  r.curl_rc = 0;
  const std::string path = url.substr(url.find('/', 7));
  g_bridge.paths.push_back(path);
  if (!token.empty()) g_bridge.paths.push_back("TOKEN SENT AS A HEADER");  // the key must never travel
  const size_t s = path.rfind("&s=");
  const std::string signed_part = path.substr(0, s), sig = path.substr(s + 3);
  if (hex16(signed_part, "") != sig) {
    r.status = 403;
    r.body = "bad signature";
    return r;
  }
  r.status = g_bridge.status;
  if (r.status == 200) {
    const int offset = atoi(path.c_str() + path.find("o=") + 2);
    char line[160];
    snprintf(line, sizeof line, "#3|total=%d|need=1|health=orca 1.2: fine\n", g_bridge.total);
    r.body = line;
    for (int i = offset; i < g_bridge.total && i < offset + 16; i++) {
      snprintf(line, sizeof line, "key%05d|%c|claude|agent-%d|C|%d|||task %d|text %d\n", i, i == 3 ? 'B' : 'W', i, i * 10, i, i);
      r.body += line;
    }
  } else {
    r.body = g_bridge.body403;
  }
  if (g_bridge.sign) r.mac = hex16(sig + "\n" + std::to_string(r.status) + "\n", r.body);
  if (g_bridge.tamper) r.body += "evil0001|B|claude|injected|C|1|||t|x\n";
  return r;
}

void testBridge() {
  g_test = "signed bridge fetch";
  std::vector<Agent> agents;
  int need = 0;
  std::string health, why;
  g_bridge = FakeBridge();
  CHECK(fetchAgents("10.0.0.9", 30003, KEY, 1800000000u, agents, need, health, why, fakeBridgeGet));
  CHECK_EQ(agents.size(), (size_t)20);  // both pages
  CHECK_EQ(g_bridge.paths.size(), (size_t)2);
  CHECK(has(g_bridge.paths[0], "/agents?o=0&f=all&ts=1800000000&s="));
  CHECK(has(g_bridge.paths[1], "/agents?o=16&f=all&ts=1800000000&s="));
  for (const std::string& p : g_bridge.paths) CHECK(!has(p, KEY) && !has(p, "TOKEN"));  // only ever a signature
  CHECK_EQ(std::string(agents[19].name), std::string("agent-19"));
  CHECK_EQ(agents[3].state, 'B');
  CHECK_EQ(need, 1);
  CHECK_EQ(health, std::string("orca 1.2: fine"));

  // Exactly one page: no second request.
  g_bridge = FakeBridge();
  g_bridge.total = 16;
  CHECK(fetchAgents("h", 1, KEY, 1800000000u, agents, need, health, why, fakeBridgeGet));
  CHECK_EQ(agents.size(), (size_t)16);
  CHECK_EQ(g_bridge.paths.size(), (size_t)1);
  // More agents than the page cap: stops, does not loop for ever.
  g_bridge = FakeBridge();
  g_bridge.total = 100000;
  CHECK(fetchAgents("h", 1, KEY, 1800000000u, agents, need, health, why, fakeBridgeGet));
  CHECK_EQ(agents.size(), (size_t)128);

  // A reply whose body does not match its MAC is not believed, and nothing from it is kept.
  g_bridge = FakeBridge();
  g_bridge.tamper = true;
  CHECK(!fetchAgents("h", 1, KEY, 1800000000u, agents, need, health, why, fakeBridgeGet));
  CHECK_EQ(why, std::string("bad reply"));
  CHECK(agents.empty());
  // Nor is an unsigned 200.
  g_bridge = FakeBridge();
  g_bridge.sign = false;
  CHECK(!fetchAgents("h", 1, KEY, 1800000000u, agents, need, health, why, fakeBridgeGet));
  CHECK_EQ(why, std::string("bad reply"));
  // The wrong key: the bridge answers an unsigned 403, whose body is never shown.
  g_bridge = FakeBridge();
  CHECK(!fetchAgents("h", 1, "some-other-key", 1800000000u, agents, need, health, why, fakeBridgeGet));
  CHECK_EQ(why, std::string("bridge: wrong token"));
  // A signed "clock off" says by how much this machine's clock differs.
  g_bridge = FakeBridge();
  g_bridge.status = 403;
  g_bridge.body403 = "clock off 1800000042";
  CHECK(!fetchAgents("h", 1, KEY, 1800000000u, agents, need, health, why, fakeBridgeGet));
  CHECK_EQ(why, std::string("bridge: clock off -42s"));
  g_bridge.status = 503;
  g_bridge.body403 = "orca down";
  CHECK(!fetchAgents("h", 1, KEY, 1800000000u, agents, need, health, why, fakeBridgeGet));
  CHECK_EQ(why, std::string("bridge: orca down"));
  // No answer at all.
  Reply r;
  CHECK(!bridgeGet("h", 1, KEY, "/models", 1800000000u, r, why, [](const std::string&, int, const std::string&) { return Reply(); }));
  CHECK(has(why, "curl not found") || has(why, "bridge unreachable"));
}

void testSourceDefaults() {
  g_test = "source";
  Config cfg;
  ServerCfg s;
  s.host = "192.0.2.1";  // never contacted: no thread is started
  cfg.servers.push_back(s);
  {
    Source src(cfg);
    CHECK_EQ(src.servers(), 1);
    CHECK(!src.bridge().configured);  // no token: no bridge thread, no requests
    CHECK(src.server(0).view.state == ServerState::CONNECTING);
    CHECK_EQ(src.server(0).name, std::string("192.0.2.1"));
  }
  cfg.agents.token = "k";
  Source src(cfg);
  CHECK(src.bridge().configured);
  CHECK_EQ(src.bridge().host, std::string("192.0.2.1"));  // defaults to the first server
  CHECK_EQ(src.bridge().port, 30003);
  CHECK(nowMs() >= 10000);
}

}  // namespace

int main(int argc, char** argv) {
  g_root = argc > 1 ? argv[1] : "..";
  if (slurp(g_root + "/third_party/btop/default_theme.txt").empty()) {
    fprintf(stderr, "usage: %s REPO_ROOT (could not read %s/third_party/btop/default_theme.txt)\n", argv[0], g_root.c_str());
    return 2;
  }
  testColourMaths();
  testFirmwareThemes();
  testBtopPortMatchesTheImporter();
  testOmarchy();
  testConfig();
  testConfigSecrecy();
  testKeys();
  testCanvas();
  testRender();
  testEveryPageEverySize();
  testLargeWindows();
  testReviewLargeWindows();
  testGraphPeaks();
  testPagesShowTheSameNumbers();
  testDoneStreamRendering();
  testStuckStaleDown();
  testAlertKeepsTheState();
  testKeyHandling();
  testWrapAndOrder();
  testBridge();
  testSourceDefaults();
  printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
