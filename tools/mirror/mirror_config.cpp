// SPDX-License-Identifier: MIT
#include "mirror_config.h"

#include <cctype>
#include <cstdlib>
#include <fstream>

namespace {

// Strips a trailing "//" comment (outside quotes) from one line; returns the position after it.
size_t stripComment(std::string& line, size_t from) {
  bool inQuote = false;
  for (size_t i = from; i < line.size(); ++i) {
    if (line[i] == '"') inQuote = !inQuote;
    else if (!inQuote && line[i] == '/' && i + 1 < line.size() && line[i + 1] == '/') {
      line.erase(i);
      break;
    }
  }
  return line.size();
}

// Skips whitespace; returns the position of the next non-space character or npos.
size_t skipSpace(const std::string& s, size_t p) {
  while (p < s.size() && (s[p] == ' ' || s[p] == '\t')) ++p;
  return p < s.size() ? p : std::string::npos;
}

// Reads one comma-separated member of a braced entry: "string", a number or nullptr. A leading ","
// (the separator between members) is skipped. Returns false when the value is not one of those (the
// entry is then skipped entirely).
bool parseMember(const std::string& s, size_t& p, std::string& str, int& num, bool& isNull) {
  str.clear();
  num = 0;
  isNull = false;
  p = skipSpace(s, p);
  if (p == std::string::npos) return false;
  if (s[p] == ',') {
    p = skipSpace(s, p + 1);
    if (p == std::string::npos) return false;
  }
  if (s.compare(p, 7, "nullptr") == 0) {
    isNull = true;
    p += 7;
    return true;
  }
  if (s[p] == '"') {
    size_t end = s.find('"', p + 1);
    if (end == std::string::npos) return false;
    str = s.substr(p + 1, end - p - 1);
    p = end + 1;
    return true;
  }
  size_t start = p;
  while (p < s.size() && (std::isdigit(static_cast<unsigned char>(s[p])) || s[p] == '-')) ++p;
  if (p == start) return false;
  num = static_cast<int>(std::strtol(s.c_str() + start, nullptr, 10));
  return true;
}

}  // namespace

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

// Reads the SERVERS macro from path (see the header). The define's value is collected across its
// backslash continuations first (a continuation line is appended verbatim, even when it is a comment
// line, as in the firmware's config), then "//" and "/* */" comments are stripped and the braced
// entries parsed.
bool readMirrorServers(const char* path, MirrorServerCfg& out) {
  std::ifstream in(path);
  if (!in) return false;

  // 1. Collect the SERVERS define's value across backslash continuations.
  std::string line, value;
  bool collecting = false;
  bool done = false;
  while (!done && std::getline(in, line)) {
    if (!collecting) {
      size_t p = line.find_first_not_of(" \t");
      if (p == std::string::npos) continue;
      if (line.compare(p, 2, "//") == 0) continue;
      if (line.compare(p, 7, "#define") != 0) continue;
      p += 7;
      if (p < line.size() && !std::isspace(static_cast<unsigned char>(line[p]))) continue;
      p = skipSpace(line, p);
      if (p == std::string::npos) continue;
      if (line.compare(p, 7, "SERVERS") != 0) continue;
      p += 7;
      p = skipSpace(line, p);
      if (p == std::string::npos) continue;
      value = line.substr(p);
      collecting = true;
    } else {
      value += " " + line;  // a continuation line, comment or not
    }
    // A trailing backslash continues the define on the next line.
    size_t end = value.find_last_not_of(" \t");
    if (end == std::string::npos) continue;
    if (value[end] == '\\') {
      value.erase(end);
      continue;
    }
    done = true;
  }
  if (!done || value.empty()) return true;  // no SERVERS define: nothing found, out stays empty

  // 2. Strip "//" comments (outside quotes), then "/* */" comments (outside quotes).
  {
    std::string clean;
    clean.reserve(value.size());
    bool inQuote = false;
    for (size_t i = 0; i < value.size();) {
      char c = value[i];
      if (c == '"') {
        inQuote = !inQuote;
        clean += c;
        ++i;
      } else if (!inQuote && c == '/' && i + 1 < value.size() && value[i + 1] == '/') {
        while (i < value.size() && value[i] != '\n') ++i;
      } else if (!inQuote && c == '/' && i + 1 < value.size() && value[i + 1] == '*') {
        i += 2;
        while (i + 1 < value.size() && !(value[i] == '*' && value[i + 1] == '/')) ++i;
        i += 2;  // past the "*/" (or to the end)
      } else {
        clean += c;
        ++i;
      }
    }
    value = clean;
  }

  // 3. Parse the braced entries: { {a, b, c}, {d, e, f, g, h, i}, }
  size_t p = skipSpace(value, 0);
  if (p == std::string::npos || value[p] != '{') return false;
  ++p;
  bool have = false;
  for (;;) {
    p = skipSpace(value, p);
    if (p == std::string::npos) break;
    if (value[p] == '}') break;
    if (value[p] != '{') {  // not an entry: skip to the next brace or end
      while (p < value.size() && value[p] != '{' && value[p] != '}') ++p;
      continue;
    }
    ++p;
    MirrorServerCfg s;
    std::string str;
    int num;
    bool isNull;
    size_t q;
    // name: a string or nullptr. host: a string. port: a number.
    if (!parseMember(value, p, str, num, isNull)) break;
    s.name = isNull ? "" : str;
    q = p;
    if (!parseMember(value, q, str, num, isNull) || isNull) break;
    s.host = str;
    if (!parseMember(value, q, str, num, isNull) || isNull) break;
    s.port = num;
    p = q;
    // Optional health members: health_host, health_port, health_token.
    for (int member = 0; member < 3; ++member) {
      q = p;
      if (!parseMember(value, q, str, num, isNull)) break;  // no more members
      if (member == 0) s.health_host = isNull ? "" : str;
      else if (member == 1) s.health_port = isNull ? 0 : num;
      else s.health_token = isNull ? "" : str;
      p = q;
      q = skipSpace(value, p);
      if (q == std::string::npos) break;
      if (value[q] == ',') { p = q + 1; continue; }
      break;
    }
    // Skip to the entry's closing brace.
    while (p < value.size() && value[p] != '}') ++p;
    if (p < value.size()) ++p;
    if (!s.host.empty() && s.hasHealth() && !have) {
      out = s;
      have = true;
    }
  }
  return true;
}