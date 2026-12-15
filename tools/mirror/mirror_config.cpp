// SPDX-License-Identifier: MIT
#include "mirror_config.h"

#include <cctype>
#include <cstdlib>
#include <fstream>

// Reads `#define AGENTS_HOST "..."`, `#define AGENTS_PORT n` and `#define AGENTS_TOKEN "..."` from path.
bool readBridgeConfig(const char* path, BridgeCfg& out) {
  std::ifstream in(path);
  if (!in) return false;

  std::string line;
  while (std::getline(in, line)) {
    // Skip comment lines: first non-space characters are "//".
    size_t p = line.find_first_not_of(" \t");
    if (p == std::string::npos) continue;
    if (line.compare(p, 2, "//") == 0) continue;

    // Strip a trailing "//" comment (outside quotes).
    bool inQuote = false;
    size_t cut = std::string::npos;
    for (size_t i = p; i < line.size(); ++i) {
      if (line[i] == '"') inQuote = !inQuote;
      else if (!inQuote && line[i] == '/' && i + 1 < line.size() && line[i + 1] == '/') {
        cut = i;
        break;
      }
    }
    if (cut != std::string::npos) line.erase(cut);

    // Must start with "#define".
    if (line.compare(p, 7, "#define") != 0) continue;
    p += 7;
    if (p < line.size() && !std::isspace(static_cast<unsigned char>(line[p]))) continue;
    p = line.find_first_not_of(" \t", p);
    if (p == std::string::npos) continue;

    size_t nameStart = p;
    while (p < line.size() &&
           (std::isalnum(static_cast<unsigned char>(line[p])) || line[p] == '_')) {
      ++p;
    }
    const std::string name = line.substr(nameStart, p - nameStart);
    p = line.find_first_not_of(" \t", p);
    if (p == std::string::npos) continue;

    if (name == "AGENTS_HOST" || name == "AGENTS_TOKEN") {
      if (line[p] != '"') continue;
      size_t end = line.find('"', p + 1);
      if (end == std::string::npos) continue;
      const std::string value = line.substr(p + 1, end - p - 1);
      if (name == "AGENTS_HOST") out.host = value;
      else out.token = value;
    } else if (name == "AGENTS_PORT") {
      out.port = static_cast<int>(std::strtol(line.c_str() + p, nullptr, 10));
    }
  }
  return true;
}