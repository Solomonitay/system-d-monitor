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

// One entry of the firmware's SERVERS macro, exactly as src/app_config.h's ServerCfg: the mirror only
// ever uses health_host / health_port / health_token (the nv-monitor endpoint). The health token is a
// bearer secret: only handed to httpGet as an Authorization header, never printed or logged.
struct MirrorServerCfg {
  std::string name;         // "" = derive from host up to the first dot, as the board does
  std::string host;
  int port = 0;
  std::string health_host;  // "" = no health endpoint for this server
  int health_port = 0;      // 0 = default 9101 when health_host is set
  std::string health_token;
  bool hasHealth() const { return !health_host.empty(); }
  int healthPort() const { return health_port ? health_port : 9101; }
};

// Reads the SERVERS macro from the file at path: a #define whose value is a braced list of braced
// entries {name, host, port [, health_host, health_port, health_token]}, string or nullptr members,
// possibly spanning several lines with backslash continuations. Only the first server with a
// health_host is kept (the board polls every server; the mirror shows one). Returns false if the file
// cannot be opened; a file without SERVERS leaves out empty.
bool readMirrorServers(const char* path, MirrorServerCfg& out);
