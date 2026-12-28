// SPDX-License-Identifier: MIT
// The dashboard's own configuration file: ~/.config/sdm-tui/config.toml (see tui/config.example.toml).
// It is the only place a token is ever read from: never include/config.h, never the environment.
#pragma once
#include <string>
#include <vector>

#include "ui/view.h"

namespace tui {

struct ServerCfg {
  std::string name;  // "" = the host up to its first dot, as the screen does
  std::string host;
  int port = 30002;
  std::string api_token;  // optional bearer token for the engine's own endpoints
  std::string health_host;  // "" = no nv-monitor endpoint: the health page says so
  int health_port = 9101;
  std::string health_token;
  std::string displayName() const;
};

struct AgentsCfg {
  std::string host;  // "" = the first server's host
  int port = 30003;
  std::string token;  // "" = no agent grid: the agents and models pages say so
};

struct Config {
  std::vector<ServerCfg> servers;
  AgentsCfg agents;
  double poll_s = 2;         // 1-30
  int stuck_after_s = 60;    // 0 = off
  std::string theme = "auto";   // "auto": follow Omarchy, else SYSTEM-D; or a theme name
  std::string icons = "auto";   // "auto", "nerd", "unicode"
  std::string color = "auto";   // "auto", "truecolor", "256", "none"
  HealthThresholds thresh;
  bool hasSecrets() const;
};

// The path used when --config is not given: $XDG_CONFIG_HOME/sdm-tui/config.toml, else
// $HOME/.config/sdm-tui/config.toml ("" for an unset variable).
std::string defaultConfigPath(const std::string& xdg_config, const std::string& home);

// Parses the file's text. False with a one-line reason ("line 12: unknown key 'prot' in [[server]]").
bool parseConfig(const std::string& text, Config& out, std::string& err);

// Reads and parses the file at path. A file that holds a token must be the user's own and closed to
// everyone else (mode 0600 or tighter); anything looser is refused with the chmod that fixes it.
bool loadConfig(const std::string& path, Config& out, std::string& err);

// The mode check on its own: true if a file with this st_mode and owner may hold a token for user `uid`.
bool secretFileOk(unsigned mode, unsigned owner, unsigned uid);

// Writes text to path, creating its directory (0700), as a new file of mode 0600. False if the file is
// already there (it is never overwritten) or cannot be written.
bool writePrivateFile(const std::string& path, const std::string& text, std::string& err);

}  // namespace tui
