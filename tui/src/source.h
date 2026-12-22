// SPDX-License-Identifier: MIT
// Where the numbers come from: one thread per server running the firmware's own poll sequence
// (tools/mirror/poll.cpp over src/metrics), and one for the agent grid bridge with signed, read-only
// requests. Nothing here ever sends an action: every request is a GET of a listing.
#pragma once
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "config.h"
#include "fetch.h"
#include "ui/agents.h"
#include "ui/models.h"
#include "ui/view.h"

namespace tui {

struct ServerSnap {
  std::string name, host;
  int port = 0;
  bool polled = false;  // at least one poll has finished
  uint32_t at_ms = 0;   // nowMs() when `view` was derived
  View view;
};

// A view is derived when a poll finishes, so a poll that hangs (every endpoint timing out can take many
// seconds) would leave old numbers on screen looking current. Called before drawing: if no poll has
// finished for more than three intervals and a second, the server reads STALE with how long, as the
// screen would show it. A server already DOWN or still CONNECTING is left as it is.
void markOverdue(ServerSnap& s, uint32_t now_ms, uint32_t poll_ms);

struct BridgeSnap {
  bool configured = false;  // a host and a token
  std::string host;
  int port = 0;
  // Agents: every page of the bridge's unfiltered list.
  bool agents_ok = false;      // the last /agents poll succeeded
  bool agents_ever = false;    // one ever did: `agents` is then the last good list
  std::string agents_status;   // why not, as the screen words it ("bridge: wrong token"); "" when ok
  uint32_t agents_ok_ms = 0;   // when the last good list arrived
  std::vector<Agent> agents;
  int need = 0;                // waiting on the user (B or Q)
  std::string health;          // the bridge's own complaint; "" = fine
  // Models: the bridge's /models list and /swap progress.
  bool models_ok = false, models_ever = false;
  std::string models_status;
  uint32_t models_ok_ms = 0;
  ModelsView models;
};

uint32_t nowMs();  // monotonic milliseconds, never 0 at start-up (the deriver treats 0 as "never")

// The firmware's signed-request rules for one GET to the bridge: signs with the current time, checks the
// reply's MAC, and words a failure as the screen does. True for a trusted 200.
using HttpGet = Reply (*)(const std::string& url, int timeout_s, const std::string& token);
bool bridgeGet(const std::string& host, int port, const std::string& key, const char* path, uint32_t unix_now,
               Reply& r, std::string& why, HttpGet get = httpGet);

// Every agent the bridge lists (all of its pages), with its meta line. False with `why` on failure.
bool fetchAgents(const std::string& host, int port, const std::string& key, uint32_t unix_now, std::vector<Agent>& out,
                 int& need, std::string& health, std::string& why, HttpGet get = httpGet);

class Source {
 public:
  explicit Source(const Config& cfg);
  ~Source();
  void start();
  void stop();
  int servers() const { return (int)servers_.size(); }
  ServerSnap server(int i);
  BridgeSnap bridge();
  uint32_t version() const { return version_; }  // bumps whenever any snapshot changes
  void refreshNow() { kick_++; }                 // poll again without waiting out the interval

 private:
  struct Slot {
    std::mutex m;
    ServerSnap snap;
  };
  void serverLoop(int i);
  void bridgeLoop();
  bool sleepFor(double seconds, uint32_t kick_seen);

  Config cfg_;
  std::vector<std::unique_ptr<Slot>> servers_;
  std::mutex bridge_m_;
  BridgeSnap bridge_;
  std::vector<std::thread> threads_;
  std::atomic<bool> quit_{false};
  std::atomic<uint32_t> version_{0}, kick_{0};
};

}  // namespace tui
