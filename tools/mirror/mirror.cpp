// SPDX-License-Identifier: MIT
// Terminal mirror of the SYSTEM-D screen: the firmware's own parser, derive code and page drawing,
// shown as 24-bit ANSI text. Read-only: it only ever GETs /metrics, /health, /version, /v1/models,
// /agents and /keys, and the nv-monitor /metrics health endpoint from the config's SERVERS; it never
// sends a tap or an action.
//   build: pio run -e mirror        run: .pio/build/mirror/program [--host H[:P]] [--page 1-5] [--once]
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <termios.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <thread>

#include "ansi.h"
#include "fetch.h"
#include "gfx/grid.h"
#include "gfx/theme.h"
#include "metrics/derive.h"
#include "mirror_config.h"
#include "poll.h"
#include "ui/agents.h"
#include "ui/keys.h"
#include "ui/pages.h"
#include "ui/sign.h"
#include "ui/view.h"

namespace {

constexpr int NPAGES = 5;
const char* const kPageName[NPAGES] = {"overview", "graphs", "health", "agents", "keys"};
constexpr int NEED_COLS = GRID_COLS, NEED_ROWS = GRID_ROWS + 1;  // the grid and a hint line

std::atomic<bool> g_quit{false};
std::atomic<int> g_page{0};

uint32_t nowMs() {
  using namespace std::chrono;
  return 10000 + (uint32_t)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// "11-02-26 2:47:33 PM", as net::clock() writes it.
void clockText(char* out, size_t len) {
  const time_t t = time(nullptr);
  tm lt;
  localtime_r(&t, &lt);
  const int h = lt.tm_hour % 12 == 0 ? 12 : lt.tm_hour % 12;
  snprintf(out, len, "%02d-%02d-%02d %d:%02d:%02d %s", lt.tm_mon + 1, lt.tm_mday, lt.tm_year % 100, h, lt.tm_min,
           lt.tm_sec, lt.tm_hour < 12 ? "AM" : "PM");
}

struct Options {
  std::string host = "100.88.219.66";  // the Spark's Tailscale address; also reachable as "spark" at home
  int port = 30002;
  std::string name = "spark";
  std::string bridge;  // "host[:port]"; default: the metrics host with the config's AGENTS_PORT
  std::string config = "include/config.h";
  std::string theme = theme::DEFAULT_NAME;
  double poll_s = 2;
  int page = 0;
  bool once = false;
};

// State shared between the fetch thread and the screen.
struct Shared {
  std::mutex m;
  View view;
  AgentsView agents;
  KeysView keys;
  bool have_view = false;
  uint32_t version = 0;
};

struct Bridge {
  bool configured = false;  // a host and a key
  std::string host;
  int port = 0;
  BridgeCfg cfg;  // holds the signing key: only handed to sign::, never printed
};

// The nv-monitor health endpoint from the config's SERVERS (first server with a health_host). The
// health token is a bearer secret: only handed to httpGet as an Authorization header, never printed.
struct Health {
  bool configured = false;
  std::string host;
  int port = 0;
  std::string token;
};

// The health thresholds the board would use, from the config's HEALTH_* defines (defaults when
// unset), so the badge colours match the firmware.
HealthThresholds healthThresholds() {
  HealthThresholds t;
#ifndef HEALTH_TEMP_WARN_C
#define HEALTH_TEMP_WARN_C 85
#endif
#ifndef HEALTH_TEMP_CRIT_C
#define HEALTH_TEMP_CRIT_C 95
#endif
#ifndef HEALTH_POWER_WARN_W
#define HEALTH_POWER_WARN_W 90
#endif
#ifndef HEALTH_POWER_CRIT_W
#define HEALTH_POWER_CRIT_W 115
#endif
#ifndef HEALTH_MEM_WARN_PCT
#define HEALTH_MEM_WARN_PCT 80
#endif
#ifndef HEALTH_MEM_CRIT_PCT
#define HEALTH_MEM_CRIT_PCT 92
#endif
#ifndef HEALTH_CPU_WARN_PCT
#define HEALTH_CPU_WARN_PCT 85
#endif
#ifndef HEALTH_CPU_CRIT_PCT
#define HEALTH_CPU_CRIT_PCT 95
#endif
#ifndef HEALTH_DISK_WARN_PCT
#define HEALTH_DISK_WARN_PCT 80
#endif
#ifndef HEALTH_DISK_CRIT_PCT
#define HEALTH_DISK_CRIT_PCT 90
#endif
#ifndef HEALTH_STUCK_UTIL_PCT
#define HEALTH_STUCK_UTIL_PCT 80
#endif
#ifndef HEALTH_STUCK_POWER_W
#define HEALTH_STUCK_POWER_W 30
#endif
#ifndef HEALTH_STUCK_S
#define HEALTH_STUCK_S 15
#endif
  t.temp_warn_c = (float)HEALTH_TEMP_WARN_C;
  t.temp_crit_c = (float)HEALTH_TEMP_CRIT_C;
  t.power_warn_w = (float)HEALTH_POWER_WARN_W;
  t.power_crit_w = (float)HEALTH_POWER_CRIT_W;
  t.mem_warn_pct = (float)HEALTH_MEM_WARN_PCT;
  t.mem_crit_pct = (float)HEALTH_MEM_CRIT_PCT;
  t.cpu_warn_pct = (float)HEALTH_CPU_WARN_PCT;
  t.cpu_crit_pct = (float)HEALTH_CPU_CRIT_PCT;
  t.disk_warn_pct = (float)HEALTH_DISK_WARN_PCT;
  t.disk_crit_pct = (float)HEALTH_DISK_CRIT_PCT;
  t.stuck_util_pct = (float)HEALTH_STUCK_UTIL_PCT;
  t.stuck_power_w = (float)HEALTH_STUCK_POWER_W;
  t.stuck_s = (uint16_t)HEALTH_STUCK_S;
  return t;
}

// One signed GET to the bridge, with the board's own checks (clock, MAC). Returns the reply, status
// text in `why` when it is unusable.
bool bridgeGet(const Bridge& b, const char* path, Reply& r, const char** why) {
  char signed_path[400];
  if (!sign::request(b.cfg.token.c_str(), path, (uint32_t)time(nullptr), signed_path, sizeof signed_path)) {
    *why = "bridge unreachable";
    return false;
  }
  r = httpGet("http://" + b.host + ":" + std::to_string(b.port) + signed_path, 4);
  if (r.curl_rc != 0 || r.status == 0) {
    *why = "bridge unreachable";
    return false;
  }
  const char* sig = signed_path + strlen(signed_path) - 32;
  if (!sign::replyTrusted(b.cfg.token.c_str(), sig, r.status, r.body.c_str(), r.body.size(), r.body.size(), r.mac.c_str())) {
    *why = "bad reply";
    return false;
  }
  if (r.status == 200) return true;
  *why = r.status == 403 ? (r.body.compare(0, 5, "clock") == 0 ? "bridge: clock off" : "bridge: wrong token")
         : r.status == 503 ? "bridge: orca down"
                           : "bridge unreachable";
  return false;
}

void worker(const Options& o, const Bridge& b, const Health& h, Shared& sh) {
  MirrorPoller::Getter health;
  if (h.configured)
    health = [&](const std::string& path) {
      return httpGet("http://" + h.host + ":" + std::to_string(h.port) + path, 3, h.token);
    };
  MirrorPoller poller(
      [&](const std::string& path) {
        return httpGet("http://" + o.host + ":" + std::to_string(o.port) + path, 3);
      },
      std::move(health), healthThresholds());
  char hostname[24];
  snprintf(hostname, sizeof hostname, "%.23s", o.name.c_str());
  const auto period = std::chrono::milliseconds((int)(o.poll_s * 1000));
  while (!g_quit) {
    const auto started = std::chrono::steady_clock::now();
    poller.poll(nowMs());
    View v;
    poller.snapshot(v, nowMs(), (uint32_t)(o.poll_s * 1000));
    snprintf(v.server, sizeof v.server, "%s", hostname);
    snprintf(v.server_ip, sizeof v.server_ip, "%.15s", o.host.c_str());
    v.wifi_bars = 4;  // the mirror's link is whatever the Mac has; show it as up
    v.server_count = 1;

    AgentsView av;
    KeysView kv;
    const int page = g_page;
    if (b.configured && page == 3) {
      Reply r;
      const char* why = "";
      if (bridgeGet(b, "/agents?o=0&f=all", r, &why)) {
        parseAgents(r.body.c_str(), av);
        snprintf(av.status, sizeof av.status, "%s", "");
      } else {
        snprintf(av.status, sizeof av.status, "%s", why);
      }
    }
    if (b.configured && page == 4) {
      Reply r;
      const char* why = "";
      if (!(bridgeGet(b, "/keys", r, &why) && parseKeys(r.body.c_str(), kv))) {
        char msg[sizeof kv.msg];
        keysError(r.status, r.status == 200 ? "" : r.body.c_str(), msg, sizeof msg);
        keysClear(kv, r.status ? msg : why);
      }
    }
    {
      std::lock_guard<std::mutex> lock(sh.m);
      sh.view = v;
      sh.have_view = true;
      if (b.configured && page == 3) sh.agents = av;
      if (b.configured && page == 4) sh.keys = kv;
      sh.version++;
    }
    for (auto left = period - (std::chrono::steady_clock::now() - started);
         left > std::chrono::milliseconds(0) && !g_quit && g_page == page;
         left -= std::chrono::milliseconds(50))
      std::this_thread::sleep_for(std::chrono::milliseconds(50));  // a page change polls the bridge at once
  }
}

void drawNeedsKey(Grid& g, const char* title) {
  g.clear();
  g.text(2, 1, title, theme::TITLE);
  g.text(2, 3, "needs bridge key", theme::WARN);
  g.text(2, 5, "set AGENTS_HOST / AGENTS_TOKEN in include/config.h", theme::DIM, ATTR_NONE, GRID_COLS - 1);
  g.text(2, 6, "or pass --config PATH", theme::DIM);
}

void drawPage(Grid& g, int page, const Bridge& b, Shared& sh, const char* clock) {
  std::lock_guard<std::mutex> lock(sh.m);
  if (page < 2 || page == 2) {
    View v = sh.view;
    if (!sh.have_view) snprintf(v.status, sizeof v.status, "connecting");
    snprintf(v.clock, sizeof v.clock, "%s", clock);
    pages::draw(page == 0 ? pages::Page::OVERVIEW : page == 1 ? pages::Page::GRAPHS
                                                              : pages::Page::HEALTH,
                g, v);
  } else if (!b.configured) {
    drawNeedsKey(g, page == 3 ? "AGENTS" : "KEYS");
  } else if (page == 3) {
    pages::agents(g, sh.agents, clock, -1, (int)(time(nullptr) % 2));
  } else {
    pages::keys(g, sh.keys, clock);
  }
}

// --- terminal ---------------------------------------------------------------------------------

termios g_saved;
bool g_raw = false;

void restoreTerminal() {
  if (!g_raw) return;
  g_raw = false;
  tcsetattr(STDIN_FILENO, TCSANOW, &g_saved);
  fputs("\x1b[0m\x1b[?25h\x1b[?1049l", stdout);  // colours, cursor, main screen
  fflush(stdout);
}

void onSignal(int) { g_quit = true; }

void enterTerminal() {
  if (tcgetattr(STDIN_FILENO, &g_saved) != 0) return;
  termios raw = g_saved;
  raw.c_lflag &= ~(ICANON | ECHO);  // keep ISIG: Ctrl-C raises SIGINT, handled below
  raw.c_cc[VMIN] = 0;
  raw.c_cc[VTIME] = 0;
  tcsetattr(STDIN_FILENO, TCSANOW, &raw);
  g_raw = true;
  atexit(restoreTerminal);
  fputs("\x1b[?1049h\x1b[?25l\x1b[2J", stdout);  // alternate screen, hide cursor
  fflush(stdout);
}

// -1: nothing; else a page index delta marker or 'q'. Arrow keys come as ESC [ C / ESC [ D.
int readKey() {
  fd_set fds;
  FD_ZERO(&fds);
  FD_SET(STDIN_FILENO, &fds);
  timeval tv{0, 100000};
  if (select(STDIN_FILENO + 1, &fds, nullptr, nullptr, &tv) <= 0) return -1;
  unsigned char c;
  if (read(STDIN_FILENO, &c, 1) != 1) return -1;
  if (c != 0x1b) return c;
  unsigned char seq[2];
  if (read(STDIN_FILENO, &seq[0], 1) != 1 || read(STDIN_FILENO, &seq[1], 1) != 1) return -1;
  if (seq[0] == '[' && seq[1] == 'C') return 0x100;  // right
  if (seq[0] == '[' && seq[1] == 'D') return 0x101;  // left
  return -1;
}

void paint(const Grid& g, const theme::Theme& th, const char* host, int page, const Bridge& b) {
  winsize ws{};
  ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws);
  const int cols = ws.ws_col, rows = ws.ws_row;
  std::string out = "\x1b[0m\x1b[2J";
  if (cols < NEED_COLS || rows < NEED_ROWS) {
    char msg[96];
    snprintf(msg, sizeof msg, "terminal too small: need %dx%d, have %dx%d", NEED_COLS, NEED_ROWS, cols, rows);
    out += "\x1b[1;1H";
    out.append(msg, std::min<size_t>(strlen(msg), cols > 0 ? (size_t)cols : 0));
    fputs(out.c_str(), stdout);
    fflush(stdout);
    return;
  }
  const int left = (cols - NEED_COLS) / 2 + 1;
  const std::string frame = ansiGrid(g, th, true);
  int row = 1;
  for (size_t pos = 0; pos < frame.size() && row <= GRID_ROWS; row++) {
    const size_t nl = frame.find('\n', pos);
    out += "\x1b[" + std::to_string(row) + ";" + std::to_string(left) + "H" + frame.substr(pos, nl - pos);
    pos = nl + 1;
  }
  char hint[128];
  snprintf(hint, sizeof hint, " 1-4 / \xe2\x86\x90\xe2\x86\x92 page (%s)  q quit  %s%s", kPageName[page], host,
           b.configured || page < 2 ? "" : "  [no bridge key]");
  out += "\x1b[" + std::to_string(NEED_ROWS) + ";" + std::to_string(left) + "H\x1b[2m" +
         std::string(hint).substr(0, NEED_COLS + 4) + "\x1b[0m";
  fputs(out.c_str(), stdout);
  fflush(stdout);
}

bool parseHostPort(const std::string& s, std::string& host, int& port) {
  const size_t c = s.rfind(':');
  if (c == std::string::npos) {
    host = s;
    return !host.empty();
  }
  host = s.substr(0, c);
  port = atoi(s.c_str() + c + 1);
  return !host.empty() && port > 0 && port < 65536;
}

}  // namespace

int main(int argc, char** argv) {
  Options o;
  if (const char* e = getenv("SDM_HOST")) {
    if (!parseHostPort(e, o.host, o.port)) o = Options();
  }
  if (const char* e = getenv("SDM_CONFIG")) o.config = e;
  for (int i = 1; i < argc; i++) {
    const std::string a = argv[i];
    auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
    if (a == "--host") {
      if (!parseHostPort(next(), o.host, o.port)) return fprintf(stderr, "bad --host\n"), 2;
    } else if (a == "--name") o.name = next();
    else if (a == "--bridge") o.bridge = next();
    else if (a == "--config") o.config = next();
    else if (a == "--theme") o.theme = next();
    else if (a == "--poll") o.poll_s = atof(next());
    else if (a == "--page") o.page = atoi(next()) - 1;
    else if (a == "--once") o.once = true;
    else {
      fprintf(stderr,
              "usage: %s [--host H[:PORT]] [--name N] [--bridge H[:PORT]] [--config PATH] [--theme NAME]\n"
              "          [--poll SECONDS] [--page 1-5] [--once]\n"
              "  default host 100.88.219.66:30002 (env SDM_HOST); --once prints one plain-text frame and exits\n",
              argv[0]);
      return 2;
    }
  }
  if (o.poll_s < 1 || o.poll_s > 30 || o.page < 0 || o.page >= NPAGES) return fprintf(stderr, "bad option value\n"), 2;
  g_page = o.page;
  const theme::Theme& th = theme::get(theme::find(o.theme.c_str()));

  Bridge b;
  if (readBridgeConfig(o.config.c_str(), b.cfg) && b.cfg.hasKey()) {
    b.host = o.host;
    b.port = b.cfg.port;
    if (!o.bridge.empty() && !parseHostPort(o.bridge, b.host, b.port)) return fprintf(stderr, "bad --bridge\n"), 2;
    b.configured = !b.host.empty();
  }

  Health h;
  MirrorServerCfg sc;
  if (readMirrorServers(o.config.c_str(), sc) && sc.hasHealth()) {
    h.host = sc.health_host;
    h.port = sc.healthPort();
    h.token = sc.health_token;
    h.configured = true;
  }

  Shared sh;
  std::thread t(worker, std::cref(o), std::cref(b), std::cref(h), std::ref(sh));
  int rc = 0;
  if (o.once) {  // two polls give the rates something to difference; the second is poll_s later
    uint32_t seen = 0;
    for (int n = 0; n < 2; n++) {
      for (int w = 0; w < 600; w++) {
        { std::lock_guard<std::mutex> lock(sh.m); if (sh.version > seen) { seen = sh.version; break; } }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
      }
    }
    Grid g;
    char clock[24];
    clockText(clock, sizeof clock);
    drawPage(g, o.page, b, sh, clock);
    fputs(ansiGrid(g, th, false).c_str(), stdout);
  } else {
    signal(SIGINT, onSignal);
    signal(SIGTERM, onSignal);
    signal(SIGHUP, onSignal);
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
      fprintf(stderr, "needs a terminal (use --once for a plain frame)\n");
      g_quit = true;
      rc = 2;
    } else {
      enterTerminal();
    }
    uint32_t drawn = 0;
    auto last = std::chrono::steady_clock::now() - std::chrono::seconds(10);
    winsize prev{};
    while (!g_quit) {
      const int k = readKey();
      bool redraw = false;
      if (k == 'q' || k == 'Q') break;
      if (k >= '1' && k < '1' + NPAGES) g_page = k - '1', redraw = true;
      if (k == 0x100) g_page = (g_page + 1) % NPAGES, redraw = true;
      if (k == 0x101) g_page = (g_page + NPAGES - 1) % NPAGES, redraw = true;
      winsize ws{};
      ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws);
      if (ws.ws_col != prev.ws_col || ws.ws_row != prev.ws_row) redraw = true;
      prev = ws;
      { std::lock_guard<std::mutex> lock(sh.m); if (sh.version != drawn) { drawn = sh.version; redraw = true; } }
      const auto now = std::chrono::steady_clock::now();
      if (now - last >= std::chrono::milliseconds(500)) redraw = true;  // the clock
      if (!redraw) continue;
      last = now;
      Grid g;
      char clock[24];
      clockText(clock, sizeof clock);
      drawPage(g, g_page, b, sh, clock);
      paint(g, th, o.host.c_str(), g_page, b);
    }
    g_quit = true;
  }
  g_quit = true;
  t.join();
  restoreTerminal();
  return rc;
}
