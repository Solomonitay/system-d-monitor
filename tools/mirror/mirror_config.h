// SPDX-License-Identifier: MIT
#pragma once
#include <string>

// The bridge (agent_grid.py) settings from the owner's include/config.h: AGENTS_HOST, AGENTS_PORT and
// AGENTS_TOKEN. The token is a signing key: it is only ever passed to sign::request / sign::replyTrusted,
// never printed, logged or copied anywhere.
struct BridgeCfg {
  std::string host;  // "" if absent
  int port = 30003;
  std::string token;  // "" if absent
  bool hasKey() const { return !token.empty(); }
};

// Reads `#define AGENTS_HOST "..."`, `#define AGENTS_PORT n` and `#define AGENTS_TOKEN "..."` from the
// file at path (ignoring lines that are comments). Returns false if the file cannot be opened; missing
// defines leave the field at its default.
bool readBridgeConfig(const char* path, BridgeCfg& out);
