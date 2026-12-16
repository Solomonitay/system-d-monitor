// Copyright (c) 2026 Dickson Chow (https://github.com/dicksondickson)
// SPDX-License-Identifier: MIT

// The terminal mirror (tools/mirror): the firmware's Grid as text through
// ansiGrid(), and the whole poll -> Deriver -> View pipeline through
// MirrorPoller with fixtures served from an injected Getter.

#include <unity.h>

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "ansi.h"
#include "fetch.h"
#include "gfx/grid.h"
#include "gfx/theme.h"
#include "mirror_config.h"
#include "poll.h"
#include "ui/demo_view.h"
#include "ui/pages.h"

// --- helpers ---------------------------------------------------------------

// Fixture bodies, relative to the working directory or this source file.
static std::string readFixtureIn(const char* dir, const char* name) {
  std::string rel = std::string("test/fixtures/") + dir + "/" + name;
  FILE* f = fopen(rel.c_str(), "rb");
  if (!f) {
    std::string here = __FILE__;
    rel = here.substr(0, here.rfind('/')) + "/../fixtures/" + dir + "/" + name;
    f = fopen(rel.c_str(), "rb");
  }
  TEST_ASSERT_NOT_NULL_MESSAGE(f, name);
  std::string s;
  char buf[4096];
  size_t n;
  while ((n = fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, n);
  fclose(f);
  return s;
}
static std::string readVllm(const char* name) { return readFixtureIn("vllm-0.33.0rc1-idle", name); }

// Removes ANSI CSI escapes (ESC [ ... final letter 0x40-0x7E).
static std::string stripAnsi(const std::string& s) {
  std::string out;
  for (size_t i = 0; i < s.size();) {
    if (s[i] == 0x1b && i + 1 < s.size() && s[i + 1] == '[') {
      i += 2;
      while (i < s.size() && !(s[i] >= 0x40 && s[i] <= 0x7E)) i++;  // parameters
      i++;                                                          // the final letter
    } else {
      out += s[i++];
    }
  }
  return out;
}

// Splits a string into lines on '\n' (trailing newline produces no empty line).
static std::vector<std::string> splitLines(const std::string& s) {
  std::vector<std::string> lines;
  size_t pos = 0;
  while (pos < s.size()) {
    size_t nl = s.find('\n', pos);
    if (nl == std::string::npos) {
      lines.push_back(s.substr(pos));
      break;
    }
    lines.push_back(s.substr(pos, nl - pos));
    pos = nl + 1;
  }
  return lines;
}

// Display width of a UTF-8 line: fullwidth forms (U+FF01-FF5E, U+3000) count 2.
// Decodes UTF-8 by hand (no utf8Next dependency here).
static int displayCols(const std::string& line) {
  int cols = 0;
  const unsigned char* p = (const unsigned char*)line.c_str();
  while (*p) {
    uint32_t c;
    int extra;
    if (*p < 0x80) { c = *p; extra = 0; }
    else if (*p < 0xE0) { c = *p & 0x1F; extra = 1; }
    else if (*p < 0xF0) { c = *p & 0x0F; extra = 2; }
    else { c = *p & 0x07; extra = 3; }
    for (int i = 1; i <= extra; i++) c = (c << 6) | (p[i] & 0x3F);
    cols += (c >= 0xFF01 && c <= 0xFF5E) || c == 0x3000 ? 2 : 1;
    p += 1 + extra;
  }
  return cols;
}

static std::string lower(std::string s) {
  for (auto& c : s) c = (char)tolower((unsigned char)c);
  return s;
}

// Draws page p from view v into a fresh Grid and returns the ANSI output.
static std::string ansiFor(pages::Page p, const View& v, bool colour = true) {
  Grid g;
  pages::draw(p, g, v);
  return ansiGrid(g, theme::get(theme::find("SYSTEM-D")), colour);
}

// Asserts the stripped text is exactly GRID_ROWS lines, each GRID_COLS display columns wide.
static void expect48x20(const std::string& stripped) {
  auto lines = splitLines(stripped);
  TEST_ASSERT_EQUAL_INT_MESSAGE(GRID_ROWS, (int)lines.size(), stripped.c_str());
  for (const auto& line : lines)
    TEST_ASSERT_EQUAL_INT_MESSAGE(GRID_COLS, displayCols(line), line.c_str());
}

// --- tests -----------------------------------------------------------------

void setUp() {}
void tearDown() {}

// Both pages from the demo view render as a clean 20 x 48 grid.
static void test_ansi_overview_and_graphs_are_48x20() {
  for (auto p : {pages::Page::OVERVIEW, pages::Page::GRAPHS}) {
    std::string coloured = ansiFor(p, demoView(), true);
    std::string stripped = stripAnsi(coloured);

    // 24-bit SGR present in the raw coloured output.
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(coloured.c_str(), "\x1b[38;2;"), p == pages::Page::OVERVIEW ? "overview" : "graphs");

    // Exactly 20 lines, each 48 display columns wide.
    expect48x20(stripped);

    // No NaN or Inf leaked into the rendered text.
    std::string low = lower(stripped);
    TEST_ASSERT_TRUE_MESSAGE(low.find("nan") == std::string::npos, stripped.c_str());
    TEST_ASSERT_TRUE_MESSAGE(low.find("inf") == std::string::npos, stripped.c_str());
  }
}

// Plain mode emits no escape bytes at all.
static void test_plain_has_no_escapes() {
  std::string plain = ansiFor(pages::Page::OVERVIEW, demoView(), false);
  TEST_ASSERT_NULL(strchr(plain.c_str(), 0x1b));
  auto lines = splitLines(stripAnsi(plain));  // strip is a no-op but keeps the check honest
  TEST_ASSERT_EQUAL_INT_MESSAGE(GRID_ROWS, (int)lines.size(), plain.c_str());
  for (const auto& line : lines)
    TEST_ASSERT_EQUAL_INT_MESSAGE(GRID_COLS, displayCols(line), line.c_str());
}

// Full poll pipeline against the vLLM fixture: engine identified, view derived,
// rendered at 20 x 48 with no NaN.
static void test_poller_fixture_vllm() {
  std::string metrics = readVllm("metrics.txt");
  std::string version = readVllm("version.json");
  std::string models  = readVllm("v1_models.json");
  std::string health  = readVllm("health.txt");

  MirrorPoller poller([&](const std::string& path) -> Reply {
    Reply r;
    r.curl_rc = 0;
    r.status = 200;
    if (path == "/metrics")      r.body = metrics;
    else if (path == "/version") r.body = version;
    else if (path == "/v1/models") r.body = models;
    else if (path == "/health")  { r.body = health; }
    else { r.curl_rc = 0; r.status = 404; r.body = ""; }
    return r;
  });

  poller.poll(10000);
  poller.poll(12000);
  View v;
  poller.snapshot(v, 12500, 2000);
  strcpy(v.server, "spark");

  std::string coloured = ansiFor(pages::Page::OVERVIEW, v, true);
  std::string stripped = stripAnsi(coloured);
  expect48x20(stripped);

  std::string low = lower(stripped);
  TEST_ASSERT_TRUE_MESSAGE(low.find("nan") == std::string::npos, stripped.c_str());
  TEST_ASSERT_TRUE_MESSAGE(stripped.find("vLLM") != std::string::npos, stripped.c_str());
}

// Server down: four consecutive curl failures produce ServerState::DOWN.
static void test_poller_down() {
  MirrorPoller poller([](const std::string&) -> Reply {
    Reply r;
    r.curl_rc = 7;
    r.status = 0;
    return r;
  });

  poller.poll(10000);
  poller.poll(12000);
  poller.poll(14000);
  poller.poll(16000);
  View v;
  poller.snapshot(v, 16500, 2000);

  TEST_ASSERT_EQUAL_INT((int)ServerState::DOWN, (int)v.state);

  std::string stripped = stripAnsi(ansiFor(pages::Page::OVERVIEW, v, true));
  TEST_ASSERT_TRUE_MESSAGE(stripped.find("DOWN") != std::string::npos, stripped.c_str());
}

// Health endpoint (nv-monitor /metrics on the health host): the same Deriver path as the board, so
// the overview badge and the health page render from the fixture's values.
static void test_poller_health_fixture() {
  std::string metrics = readVllm("metrics.txt");
  std::string version = readVllm("version.json");
  std::string models  = readVllm("v1_models.json");
  std::string health  = readVllm("health.txt");
  std::string nv = readFixtureIn("nv-monitor-dgx-spark", "metrics.txt");

  MirrorPoller poller(
      [&](const std::string& path) -> Reply {
        Reply r;
        r.curl_rc = 0;
        r.status = 200;
        if (path == "/metrics")      r.body = metrics;
        else if (path == "/version") r.body = version;
        else if (path == "/v1/models") r.body = models;
        else if (path == "/health")  { r.body = health; }
        else { r.curl_rc = 0; r.status = 404; r.body = ""; }
        return r;
      },
      [&](const std::string& path) -> Reply {
        Reply r;
        r.curl_rc = 0;
        r.status = path == "/metrics" ? 200 : 404;
        r.body = path == "/metrics" ? nv : "";
        return r;
      });

  poller.poll(10000);
  poller.poll(12000);
  View v;
  poller.snapshot(v, 12500, 2000);
  strcpy(v.server, "spark");

  TEST_ASSERT_TRUE(v.health.enabled);
  TEST_ASSERT_TRUE(v.health.ok);
  TEST_ASSERT_EQUAL_STRING("NVIDIA GB10", v.health.gpu_name);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 72.0f, v.health.gpu_temp_c);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 48.5f, v.health.gpu_power_w);
  TEST_ASSERT_FLOAT_WITHIN(0.01f, 84.0f, v.health.gpu_util_pct);

  std::string stripped = stripAnsi(ansiFor(pages::Page::OVERVIEW, v, true));
  expect48x20(stripped);
  // The badge on the Engine box's top edge: the fixture's CPU zone (86°C) is past the 85°C warn
  // threshold and hotter than the GPU (72°C), so the board's zone-hotspot badge shows instead:
  // "ZONE 86°C · 48W".
  TEST_ASSERT_TRUE_MESSAGE(stripped.find("ZONE 86\xC2\xB0" "C \xC2\xB7 48W") != std::string::npos,
                           stripped.c_str());
  std::string low = lower(stripped);
  TEST_ASSERT_TRUE_MESSAGE(low.find("nan") == std::string::npos, stripped.c_str());

  // The health page renders from the same view.
  std::string hstripped = stripAnsi(ansiFor(pages::Page::HEALTH, v, true));
  expect48x20(hstripped);
  TEST_ASSERT_TRUE_MESSAGE(hstripped.find("NVIDIA GB10") != std::string::npos, hstripped.c_str());
}

// Health endpoint down: the badge says offline (error text), and after 3 failures the next attempt
// backs off 10 s (as src/net/poller.cpp's task does) instead of hammering the dead endpoint.
static void test_poller_health_down_backoff() {
  std::string metrics = readVllm("metrics.txt");
  std::string version = readVllm("version.json");
  std::string models  = readVllm("v1_models.json");
  std::string health  = readVllm("health.txt");

  int health_calls = 0;
  MirrorPoller poller(
      [&](const std::string& path) -> Reply {
        Reply r;
        r.curl_rc = 0;
        r.status = 200;
        if (path == "/metrics")      r.body = metrics;
        else if (path == "/version") r.body = version;
        else if (path == "/v1/models") r.body = models;
        else if (path == "/health")  { r.body = health; }
        else { r.curl_rc = 0; r.status = 404; r.body = ""; }
        return r;
      },
      [&](const std::string&) -> Reply {
        health_calls++;
        Reply r;
        r.curl_rc = 7;  // connection refused
        r.status = 0;
        return r;
      });

  poller.poll(10000);
  TEST_ASSERT_EQUAL_INT(1, health_calls);
  poller.poll(12000);
  TEST_ASSERT_EQUAL_INT(2, health_calls);
  poller.poll(14000);
  TEST_ASSERT_EQUAL_INT(3, health_calls);  // third failure: back off from here
  poller.poll(16000);
  TEST_ASSERT_EQUAL_INT(3, health_calls);  // backed off: no attempt
  poller.poll(24500);
  TEST_ASSERT_EQUAL_INT(4, health_calls);  // backoff elapsed: retried

  View v;
  poller.snapshot(v, 25000, 2000);
  TEST_ASSERT_TRUE(v.health.enabled);
  TEST_ASSERT_FALSE(v.health.ok);
  TEST_ASSERT_TRUE_MESSAGE(v.health.error[0] != '\0', "error text for the badge");
  std::string stripped = stripAnsi(ansiFor(pages::Page::OVERVIEW, v, true));
  TEST_ASSERT_TRUE_MESSAGE(stripped.find("GPU offline") != std::string::npos, stripped.c_str());
}

// A health reply that parses to nothing (not nv-monitor) counts as a failure, like the board's.
static void test_poller_health_not_nv_monitor() {
  std::string metrics = readVllm("metrics.txt");
  std::string version = readVllm("version.json");
  std::string models  = readVllm("v1_models.json");
  std::string health  = readVllm("health.txt");

  MirrorPoller poller(
      [&](const std::string& path) -> Reply {
        Reply r;
        r.curl_rc = 0;
        r.status = 200;
        if (path == "/metrics")      r.body = metrics;
        else if (path == "/version") r.body = version;
        else if (path == "/v1/models") r.body = models;
        else if (path == "/health")  { r.body = health; }
        else { r.curl_rc = 0; r.status = 404; r.body = ""; }
        return r;
      },
      [](const std::string&) -> Reply {
        Reply r;
        r.curl_rc = 0;
        r.status = 200;
        r.body = "# engine metrics, no nv_ lines\nengine_tokens 42\n";
        return r;
      });

  poller.poll(10000);
  View v;
  poller.snapshot(v, 10500, 2000);
  TEST_ASSERT_TRUE(v.health.enabled);
  TEST_ASSERT_FALSE(v.health.ok);
  TEST_ASSERT_EQUAL_STRING("not nv-monitor", v.health.error);
}

// readMirrorServers: the SERVERS macro from a config file, with the health fields the mirror needs.
static void test_read_mirror_servers() {
  const char* path = "/tmp/sdm_test_mirror_servers.h";
  FILE* f = fopen(path, "w");
  TEST_ASSERT_NOT_NULL(f);
  fputs("// comment line\n"
        "#define SERVERS {                                            \\\n"
        "    {nullptr, \"gpu-box.lan\", 8000},     /* e.g. vLLM */     \\\n"
        "    /* {\"spark\", \"dgx.lan\", 40000, \"dgx.lan\", 9101, \"tok\"}, */  \\\n"
        "    {\"spark\", \"10.0.0.232\", 30002, \"10.0.0.232\", 9101, \"abc123\"},  /* live */ \\\n"
        "}\n"
        "#define AGENTS_HOST \"10.0.0.232\"\n",
        f);
  fclose(f);

  MirrorServerCfg s;
  TEST_ASSERT_TRUE(readMirrorServers(path, s));
  TEST_ASSERT_EQUAL_STRING("spark", s.name.c_str());
  TEST_ASSERT_EQUAL_STRING("10.0.0.232", s.host.c_str());
  TEST_ASSERT_EQUAL_INT(30002, s.port);
  TEST_ASSERT_TRUE(s.hasHealth());
  TEST_ASSERT_EQUAL_STRING("10.0.0.232", s.health_host.c_str());
  TEST_ASSERT_EQUAL_INT(9101, s.healthPort());
  TEST_ASSERT_EQUAL_STRING("abc123", s.health_token.c_str());
  remove(path);

  // A config without SERVERS: nothing found, no health.
  f = fopen(path, "w");
  TEST_ASSERT_NOT_NULL(f);
  fputs("#define AGENTS_HOST \"x\"\n", f);
  fclose(f);
  MirrorServerCfg s2;
  TEST_ASSERT_TRUE(readMirrorServers(path, s2));
  TEST_ASSERT_FALSE(s2.hasHealth());
  remove(path);

  // health_port 0 defaults to 9101; nullptr health fields stay empty.
  f = fopen(path, "w");
  TEST_ASSERT_NOT_NULL(f);
  fputs("#define SERVERS { {\"spark\", \"10.0.0.232\", 30002, \"10.0.0.232\", 0, nullptr} }\n", f);
  fclose(f);
  MirrorServerCfg s3;
  TEST_ASSERT_TRUE(readMirrorServers(path, s3));
  TEST_ASSERT_TRUE(s3.hasHealth());
  TEST_ASSERT_EQUAL_INT(9101, s3.healthPort());
  TEST_ASSERT_TRUE(s3.health_token.empty());
  remove(path);
}

// Control codes in server text (a model name with ESC) never reach the terminal.
static void test_control_codes_are_neutralised() {
  Grid g;
  g.put(0, 0, 0x1b, theme::VALUE);
  g.put(1, 0, 0x9b, theme::VALUE);
  g.put(2, 0, 0x07, theme::VALUE);
  const std::string plain = ansiGrid(g, theme::get(theme::find("SYSTEM-D")), false);
  TEST_ASSERT_NULL(strchr(plain.c_str(), 0x1b));
  TEST_ASSERT_NULL(strchr(plain.c_str(), 0x07));
  TEST_ASSERT_EQUAL_INT('?', plain[0]);
  const std::string col = ansiGrid(g, theme::get(theme::find("SYSTEM-D")), true);
  TEST_ASSERT_NULL(strstr(col.c_str(), "\x1b?"));  // only our own SGR escapes: each is followed by '['
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_ansi_overview_and_graphs_are_48x20);
  RUN_TEST(test_plain_has_no_escapes);
  RUN_TEST(test_poller_fixture_vllm);
  RUN_TEST(test_poller_down);
  RUN_TEST(test_poller_health_fixture);
  RUN_TEST(test_poller_health_down_backoff);
  RUN_TEST(test_poller_health_not_nv_monitor);
  RUN_TEST(test_read_mirror_servers);
  RUN_TEST(test_control_codes_are_neutralised);
  return UNITY_END();
}