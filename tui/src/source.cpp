// SPDX-License-Identifier: MIT
#include "source.h"

#include <cstdio>
#include <chrono>
#include <cstring>
#include <ctime>

#include "poll.h"
#include "ui/keys.h"
#include "ui/sign.h"
#include "ui/swap.h"

namespace tui {

namespace {

constexpr double AGENTS_EVERY_S = 3, MODELS_EVERY_S = 10;
constexpr int MAX_AGENT_PAGES = 8;  // 8 x 16 agents

std::string url(const std::string& host, int port, const std::string& path) {
  // A bare IPv6 address needs brackets in a URL.
  const bool v6 = host.find(':') != std::string::npos && host[0] != '[';
  return "http://" + (v6 ? "[" + host + "]" : host) + ":" + std::to_string(port) + path;
}

}  // namespace

uint32_t nowMs() {
  using namespace std::chrono;
  return 10000 + (uint32_t)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

void markOverdue(ServerSnap& s, uint32_t now_ms, uint32_t poll_ms) {
  if (!s.polled || now_ms - s.at_ms <= 3 * poll_ms + 1000) return;
  View& v = s.view;
  if (v.state == ServerState::DOWN || v.state == ServerState::CONNECTING || v.state == ServerState::STALE ||
      v.state == ServerState::PAUSED)
    return;
  v.state = ServerState::STALE;
  v.activity = Activity::NO_DATA;
  snprintf(v.status, sizeof v.status, "stale %us \xC2\xB7 no poll finished", (unsigned)((now_ms - s.at_ms) / 1000));
}

bool bridgeGet(const std::string& host, int port, const std::string& key, const char* path, uint32_t unix_now,
               Reply& r, std::string& why, HttpGet get) {
  char signed_path[400];
  if (!sign::request(key.c_str(), path, unix_now, signed_path, sizeof signed_path)) {
    why = "bridge unreachable";
    return false;
  }
  r = get(url(host, port, signed_path), 4, "");
  if (r.curl_rc != 0 || r.status == 0) {
    why = r.curl_rc == -1 || r.curl_rc == 127 ? "curl not found" : "bridge unreachable";
    return false;
  }
  const char* sig = signed_path + strlen(signed_path) - 32;
  if (!sign::replyTrusted(key.c_str(), sig, r.status, r.body.c_str(), r.body.size(), r.body.size(), r.mac.c_str())) {
    why = "bad reply";
    return false;
  }
  if (r.status == 200) return true;
  const bool verified = !r.mac.empty();
  if (r.status == 403) {
    // An unsigned 403 never shows its body: it is "wrong token". A verified one may be "clock off <time>".
    char text[48];
    int32_t offset = 0;
    if (verified && agentsClockOff(r.body.c_str(), true, unix_now, text, sizeof text, &offset)) why = std::string("bridge: ") + text;
    else why = "bridge: wrong token";
  } else if (r.status == 503) {
    why = "bridge: orca down";
  } else {
    why = "bridge: http " + std::to_string(r.status);
  }
  return false;
}

bool fetchAgents(const std::string& host, int port, const std::string& key, uint32_t unix_now, std::vector<Agent>& out,
                 int& need, std::string& health, std::string& why, HttpGet get) {
  out.clear();
  need = 0;
  health.clear();
  for (int page = 0; page < MAX_AGENT_PAGES; page++) {
    char path[48];
    snprintf(path, sizeof path, "/agents?o=%d&f=all", page * AGENT_TILES);
    Reply r;
    if (!bridgeGet(host, port, key, path, unix_now, r, why, get)) return false;
    static AgentsView v;  // 5 KB: off the stack; only the bridge thread (or a test) is ever here
    const int n = parseAgents(r.body.c_str(), v);
    if (page == 0) {
      need = v.need > 0 ? v.need : 0;
      health = v.health;
    }
    for (int i = 0; i < n; i++) out.push_back(v.a[i]);
    if (n < AGENT_TILES || (int)out.size() >= v.total) break;
  }
  return true;
}

Source::Source(const Config& cfg) : cfg_(cfg) {
  for (const ServerCfg& s : cfg_.servers) {
    auto slot = std::make_unique<Slot>();
    slot->snap.name = s.displayName();
    slot->snap.host = s.host;
    slot->snap.port = s.port;
    snprintf(slot->snap.view.status, sizeof slot->snap.view.status, "connecting\xE2\x80\xA6");
    slot->snap.view.state = ServerState::CONNECTING;
    servers_.push_back(std::move(slot));
  }
  bridge_.host = cfg_.agents.host.empty() && !cfg_.servers.empty() ? cfg_.servers[0].host : cfg_.agents.host;
  bridge_.port = cfg_.agents.port;
  bridge_.configured = !cfg_.agents.token.empty() && !bridge_.host.empty();
  bridge_.agents_status = bridge_.models_status = bridge_.configured ? "connecting" : "not configured";
}

Source::~Source() { stop(); }

void Source::start() {
  for (int i = 0; i < (int)servers_.size(); i++) threads_.emplace_back(&Source::serverLoop, this, i);
  if (bridge_.configured) threads_.emplace_back(&Source::bridgeLoop, this);
}

void Source::stop() {
  quit_ = true;
  for (std::thread& t : threads_)
    if (t.joinable()) t.join();
  threads_.clear();
}

ServerSnap Source::server(int i) {
  Slot& s = *servers_[(size_t)i];
  std::lock_guard<std::mutex> lock(s.m);
  return s.snap;
}

BridgeSnap Source::bridge() {
  std::lock_guard<std::mutex> lock(bridge_m_);
  return bridge_;
}

// Sleeps up to `seconds`; returns early (true) on quit or when refreshNow() was called since kick_seen.
bool Source::sleepFor(double seconds, uint32_t kick_seen) {
  const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds((long)(seconds * 1000));
  while (std::chrono::steady_clock::now() < until) {
    if (quit_ || kick_ != kick_seen) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
  }
  return quit_;
}

void Source::serverLoop(int i) {
  const ServerCfg& sc = cfg_.servers[(size_t)i];
  Slot& slot = *servers_[(size_t)i];
  MirrorPoller::Getter health;
  if (!sc.health_host.empty())
    health = [&](const std::string& path) { return httpGet(url(sc.health_host, sc.health_port, path), 3, sc.health_token); };
  MirrorPoller poller([&](const std::string& path) { return httpGet(url(sc.host, sc.port, path), 3, sc.api_token); },
                      std::move(health), cfg_.thresh);
  poller.setStuckAfterS((uint32_t)cfg_.stuck_after_s);
  const uint32_t poll_ms = (uint32_t)(cfg_.poll_s * 1000);
  while (!quit_) {
    const uint32_t kick = kick_;
    const auto started = std::chrono::steady_clock::now();
    poller.poll(nowMs());
    View v;
    poller.snapshot(v, nowMs(), poll_ms);
    snprintf(v.server, sizeof v.server, "%.23s", slot.snap.name.c_str());
    snprintf(v.server_ip, sizeof v.server_ip, "%.15s", sc.host.c_str());
    v.wifi_bars = 4;
    v.server_index = (uint8_t)i;
    v.server_count = (uint8_t)servers_.size();
    {
      std::lock_guard<std::mutex> lock(slot.m);
      slot.snap.view = v;
      slot.snap.polled = true;
      slot.snap.at_ms = nowMs();
    }
    version_++;
    const std::chrono::duration<double> took = std::chrono::steady_clock::now() - started;
    sleepFor(cfg_.poll_s - took.count(), kick);
  }
}

void Source::bridgeLoop() {
  const std::string host = bridge_.host, key = cfg_.agents.token;
  const int port = bridge_.port;
  double models_due = 0;
  SwapView swap;
  bool first = true;
  while (!quit_) {
    const uint32_t kick = kick_;
    std::vector<Agent> agents;
    int need = 0;
    std::string health, why;
    const bool ok = fetchAgents(host, port, key, (uint32_t)time(nullptr), agents, need, health, why);
    {
      std::lock_guard<std::mutex> lock(bridge_m_);
      bridge_.agents_ok = ok;
      bridge_.agents_status = ok ? "" : why;
      if (ok) {
        bridge_.agents = agents;
        bridge_.need = need;
        bridge_.health = health;
        bridge_.agents_ever = true;
        bridge_.agents_ok_ms = nowMs();
      }
    }
    version_++;

    models_due -= AGENTS_EVERY_S;
    if (models_due <= 0 && !quit_) {
      models_due = MODELS_EVERY_S;
      Reply r;
      static ModelsView mv;  // large: off the stack; this thread only
      mv = ModelsView();
      const bool got = bridgeGet(host, port, key, "/models", (uint32_t)time(nullptr), r, why) && parseModelsPage(r.body.c_str(), mv);
      std::string status;
      if (!got) {
        char msg[48];
        keysError(r.status, r.status == 200 ? "" : r.body.c_str(), msg, sizeof msg, "models unavailable", !r.mac.empty());
        status = r.status ? msg : why;
      } else if (swapWanted(mv.state, swap, first)) {
        // The swap ladder, while one runs (and once on start, in case a result is waiting). A bridge
        // without /swap answers 404: there is then simply no ladder.
        Reply sr;
        std::string swhy;
        SwapView sv;
        if (bridgeGet(host, port, key, "/swap", (uint32_t)time(nullptr), sr, swhy) && parseSwap(sr.body.c_str(), sv)) swap = sv;
        else swap = SwapView();
        if (swapRunning(swap)) models_due = AGENTS_EVERY_S;  // follow a running swap closely
      }
      first = false;
      std::lock_guard<std::mutex> lock(bridge_m_);
      bridge_.models_ok = got;
      bridge_.models_status = status;
      if (got) {
        bridge_.models = mv;
        bridge_.models.swap = swap;
        bridge_.models_ever = true;
        bridge_.models_ok_ms = nowMs();
      }
    }
    version_++;
    if (sleepFor(AGENTS_EVERY_S, kick) && !quit_) models_due = 0;  // a manual refresh re-reads the models too
  }
}

}  // namespace tui
