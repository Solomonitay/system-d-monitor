// SPDX-License-Identifier: MIT
#include "config.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>

namespace tui {

namespace {

std::string trim(const std::string& s) {
  const size_t a = s.find_first_not_of(" \t\r");
  if (a == std::string::npos) return "";
  return s.substr(a, s.find_last_not_of(" \t\r") - a + 1);
}

struct Value {
  bool is_string = false;
  std::string s;
  double n = 0;
};

// One value: "text" (with \" and \\), 'text', a number, true or false. A trailing # comment is allowed.
bool parseValue(const std::string& raw, Value& v, std::string& why) {
  const std::string t = trim(raw);
  if (t.empty()) return why = "missing value", false;
  size_t end;
  if (t[0] == '"') {
    v.is_string = true;
    for (end = 1; end < t.size() && t[end] != '"'; end++) {
      if (t[end] == '\\' && end + 1 < t.size() && (t[end + 1] == '"' || t[end + 1] == '\\')) end++;
      v.s += t[end];
    }
    if (end >= t.size()) return why = "unterminated string", false;
    end++;
  } else if (t[0] == '\'') {
    v.is_string = true;
    end = t.find('\'', 1);
    if (end == std::string::npos) return why = "unterminated string", false;
    v.s = t.substr(1, end - 1);
    end++;
  } else {
    end = t.find_first_of(" \t#");
    const std::string word = t.substr(0, end);
    if (end == std::string::npos) end = t.size();
    if (word == "true" || word == "false") {
      v.n = word == "true";
    } else {
      char* stop = nullptr;
      v.n = strtod(word.c_str(), &stop);
      if (stop == word.c_str() || *stop) return why = "not a number or a quoted string: " + word, false;
    }
  }
  const std::string rest = trim(t.substr(end));
  if (!rest.empty() && rest[0] != '#') return why = "unexpected text after the value", false;
  return true;
}

// A token goes into an HTTP header or an HMAC: printable ASCII with no space, as the firmware requires.
bool tokenOk(const std::string& t) {
  for (unsigned char c : t)
    if (c <= ' ' || c >= 0x7F) return false;
  return true;
}

bool hostOk(const std::string& h) {
  if (h.empty() || h.size() > 253) return false;
  for (unsigned char c : h)
    if (!(isalnum(c) || c == '.' || c == '-' || c == ':' || c == '_')) return false;
  return h[0] != '-';
}

}  // namespace

std::string ServerCfg::displayName() const {
  if (!name.empty()) return name;
  const bool ip = host.find_first_not_of("0123456789.") == std::string::npos;
  return ip ? host : host.substr(0, host.find('.'));
}

bool Config::hasSecrets() const {
  if (!agents.token.empty()) return true;
  for (const ServerCfg& s : servers)
    if (!s.api_token.empty() || !s.health_token.empty()) return true;
  return false;
}

std::string defaultConfigPath(const std::string& xdg_config, const std::string& home) {
  if (!xdg_config.empty() && xdg_config[0] == '/') return xdg_config + "/sdm-tui/config.toml";
  if (!home.empty()) return home + "/.config/sdm-tui/config.toml";
  return "";
}

bool parseConfig(const std::string& text, Config& out, std::string& err) {
  Config c;
  enum { TOP, SERVER, AGENTS, HEALTH } section = TOP;
  const char* const section_name[] = {"the top of the file", "[[server]]", "[agents]", "[health]"};
  std::istringstream in(text);
  std::string line;
  int lineno = 0;
  const auto fail = [&](const std::string& why) {
    err = "line " + std::to_string(lineno) + ": " + why;
    return false;
  };
  while (std::getline(in, line)) {
    lineno++;
    line = trim(line);
    if (line.empty() || line[0] == '#') continue;
    if (line[0] == '[') {
      const std::string head = trim(line.substr(0, line.find('#')));
      if (head == "[[server]]") section = SERVER, c.servers.emplace_back();
      else if (head == "[agents]") section = AGENTS;
      else if (head == "[health]") section = HEALTH;
      else return fail("unknown section " + head + " (expected [[server]], [agents] or [health])");
      continue;
    }
    const size_t eq = line.find('=');
    if (eq == std::string::npos) return fail("expected key = value");
    const std::string key = trim(line.substr(0, eq));
    Value v;
    std::string why;
    if (!parseValue(line.substr(eq + 1), v, why)) return fail(key + ": " + why);

    bool known = true, type_ok = true, range_ok = true;
    const auto str = [&](std::string& dst) { type_ok = v.is_string, dst = v.s; };
    const auto host = [&](std::string& dst) { type_ok = v.is_string, range_ok = v.s.empty() || hostOk(v.s), dst = v.s; };
    const auto token = [&](std::string& dst) { type_ok = v.is_string, range_ok = tokenOk(v.s), dst = v.s; };
    const auto port = [&](int& dst) { type_ok = !v.is_string, range_ok = v.n >= 1 && v.n <= 65535 && v.n == (int)v.n, dst = (int)v.n; };
    const auto num = [&](float& dst, double lo, double hi) { type_ok = !v.is_string, range_ok = v.n >= lo && v.n <= hi, dst = (float)v.n; };
    const auto oneOf = [&](std::string& dst, std::initializer_list<const char*> allowed) {
      type_ok = v.is_string, range_ok = false;
      for (const char* a : allowed) range_ok |= v.s == a;
      dst = v.s;
    };
    switch (section) {
      case TOP:
        if (key == "poll_s") type_ok = !v.is_string, range_ok = v.n >= 1 && v.n <= 30, c.poll_s = v.n;
        else if (key == "stuck_after_s") type_ok = !v.is_string, range_ok = v.n >= 0 && v.n <= 3600, c.stuck_after_s = (int)v.n;
        else if (key == "theme") str(c.theme);
        else if (key == "icons") oneOf(c.icons, {"auto", "nerd", "unicode"});
        else if (key == "color") oneOf(c.color, {"auto", "truecolor", "256", "none"});
        else known = false;
        break;
      case SERVER: {
        ServerCfg& s = c.servers.back();
        if (key == "name") str(s.name), range_ok = s.name.size() <= 23;
        else if (key == "host") host(s.host);
        else if (key == "port") port(s.port);
        else if (key == "api_token") token(s.api_token);
        else if (key == "health_host") host(s.health_host);
        else if (key == "health_port") port(s.health_port);
        else if (key == "health_token") token(s.health_token);
        else known = false;
        break;
      }
      case AGENTS:
        if (key == "host") host(c.agents.host);
        else if (key == "port") port(c.agents.port);
        else if (key == "token") token(c.agents.token);
        else known = false;
        break;
      case HEALTH: {
        HealthThresholds& t = c.thresh;
        float stuck_s = t.stuck_s;
        if (key == "temp_warn_c") num(t.temp_warn_c, 0, 200);
        else if (key == "temp_crit_c") num(t.temp_crit_c, 0, 200);
        else if (key == "power_warn_w") num(t.power_warn_w, 0, 5000);
        else if (key == "power_crit_w") num(t.power_crit_w, 0, 5000);
        else if (key == "mem_warn_pct") num(t.mem_warn_pct, 0, 100);
        else if (key == "mem_crit_pct") num(t.mem_crit_pct, 0, 100);
        else if (key == "cpu_warn_pct") num(t.cpu_warn_pct, 0, 100);
        else if (key == "cpu_crit_pct") num(t.cpu_crit_pct, 0, 100);
        else if (key == "disk_warn_pct") num(t.disk_warn_pct, 0, 100);
        else if (key == "disk_crit_pct") num(t.disk_crit_pct, 0, 100);
        else if (key == "stuck_util_pct") num(t.stuck_util_pct, 0, 100);
        else if (key == "stuck_power_w") num(t.stuck_power_w, 0, 5000);
        else if (key == "stuck_s") num(stuck_s, 0, 3600), t.stuck_s = (uint16_t)stuck_s;
        else known = false;
        break;
      }
    }
    if (!known) return fail("unknown key '" + key + "' in " + section_name[section]);
    if (!type_ok) return fail(key + ": expected " + (v.is_string ? "a number" : "a quoted string"));
    if (!range_ok) return fail(key + ": value not allowed");
  }
  lineno = 0;
  if (c.servers.empty()) return err = "no [[server]] section: add one with a host", false;
  if (c.servers.size() > 8) return err = "at most 8 [[server]] sections", false;
  for (const ServerCfg& s : c.servers)
    if (s.host.empty()) return err = "a [[server]] section has no host", false;
  out = c;
  return true;
}

bool secretFileOk(unsigned mode, unsigned owner, unsigned uid) { return owner == uid && (mode & 077) == 0; }

bool loadConfig(const std::string& path, Config& out, std::string& err) {
  const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) return err = path + ": " + strerror(errno), false;
  struct stat st;
  std::string text;
  char buf[4096];
  ssize_t n;
  const bool statted = fstat(fd, &st) == 0;  // the open file itself, not whatever the path names a moment later
  while ((n = read(fd, buf, sizeof buf)) > 0 && text.size() < (1 << 20)) text.append(buf, (size_t)n);
  close(fd);
  if (!statted || !S_ISREG(st.st_mode)) return err = path + ": not a regular file", false;
  Config c;
  if (!parseConfig(text, c, err)) return err = path + ": " + err, false;
  if (c.hasSecrets() && !secretFileOk(st.st_mode, st.st_uid, getuid())) {
    err = path + " holds a token but others can read it (or it is not yours). Fix it with:  chmod 600 " + path;
    return false;
  }
  out = c;
  return true;
}

bool writePrivateFile(const std::string& path, const std::string& text, std::string& err) {
  const size_t slash = path.rfind('/');
  if (slash != std::string::npos && slash > 0) {
    const std::string dir = path.substr(0, slash);
    for (size_t i = 1; i <= dir.size(); i++)
      if (i == dir.size() || dir[i] == '/') mkdir(dir.substr(0, i).c_str(), 0700);  // existing ones are left as they are
  }
  const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
  if (fd < 0) {
    err = path + ": " + (errno == EEXIST ? "already exists; it was left untouched" : strerror(errno));
    return false;
  }
  size_t off = 0;
  while (off < text.size()) {
    const ssize_t n = write(fd, text.data() + off, text.size() - off);
    if (n <= 0) {
      err = path + ": " + strerror(errno);
      close(fd);
      return false;
    }
    off += (size_t)n;
  }
  fchmod(fd, 0600);  // whatever the umask was
  close(fd);
  return true;
}

}  // namespace tui
