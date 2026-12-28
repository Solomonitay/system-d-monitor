// SPDX-License-Identifier: MIT
#include "fetch.h"

#include <pthread.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

bool validUrl(const std::string& url) {
  if (url.size() < 7 || url.compare(0, 7, "http://") != 0) return false;
  for (unsigned char c : url) {
    if (c <= ' ') return false;
  }
  return true;
}

std::string trim(const std::string& s) {
  size_t a = s.find_first_not_of(" \t\r");
  if (a == std::string::npos) return "";
  size_t b = s.find_last_not_of(" \t\r");
  return s.substr(a, b - a + 1);
}

std::string lower(const std::string& s) {
  std::string out = s;
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

void parseHeaders(const std::string& headers, Reply& r) {
  size_t pos = 0;
  bool first = true;
  while (pos <= headers.size()) {
    size_t nl = headers.find('\n', pos);
    std::string line = headers.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (first) {
      first = false;
      if (line.compare(0, 5, "HTTP/") == 0) {
        size_t sp = line.find(' ');
        if (sp != std::string::npos) {
          r.status = static_cast<int>(std::strtol(line.c_str() + sp + 1, nullptr, 10));
        }
      }
    } else {
      size_t colon = line.find(':');
      if (colon == std::string::npos) continue;
      const std::string name = lower(trim(line.substr(0, colon)));
      const std::string value = trim(line.substr(colon + 1));
      if (name == "server") r.server = value;
      else if (name == "x-mac") r.mac = value;
      else if (name == "x-sdm-paused") r.paused = value;
    }
    if (nl == std::string::npos) break;
    pos = nl + 1;
  }
}

}  // namespace

Reply httpGet(const std::string& url, int timeout_s, const std::string& token) {
  Reply r;  // curl_rc = -1
  if (!validUrl(url)) return r;
  // A Bearer token must be printable ASCII with no space (a CR or LF would let it add headers).
  for (unsigned char c : token)
    if (c <= ' ' || c >= 0x7f) return r;

  int fds[2];
  if (pipe(fds) != 0) return r;
  // The token goes to curl on its standard input ("-H @-"), not in argv, where any local user could
  // read it from the process list.
  int in[2] = {-1, -1};
  if (!token.empty() && pipe(in) != 0) {
    close(fds[0]);
    close(fds[1]);
    return r;
  }

  pid_t pid = fork();
  if (pid < 0) {
    close(fds[0]);
    close(fds[1]);
    if (in[0] >= 0) close(in[0]), close(in[1]);
    return r;
  }
  if (pid == 0) {
    close(fds[0]);
    dup2(fds[1], STDOUT_FILENO);
    close(fds[1]);
    if (in[0] >= 0) {
      close(in[1]);
      dup2(in[0], STDIN_FILENO);
      close(in[0]);
    }
    const std::string timeout = std::to_string(timeout_s);
    // argv is built as a list so an empty token adds no element (a nullptr in the middle would end it).
    std::vector<const char*> args = {
        "curl",
        "-q",  // first: no curlrc
        "-s",
        "-i",
        "-m",
        timeout.c_str(),
        "--connect-timeout",
        timeout.c_str(),
        "--noproxy",
        "*"};
    if (!token.empty()) {
      args.push_back("-H");
      args.push_back("@-");
    }
    args.push_back(url.c_str());
    args.push_back(nullptr);
    execvp("curl", const_cast<char**>(args.data()));
    _exit(127);  // exec failed
  }

  close(fds[1]);
  if (in[0] >= 0) {
    close(in[0]);
    const std::string auth = "Authorization: Bearer " + token + "\n";
    // Far smaller than a pipe buffer, so this cannot block; a curl that died early gives EPIPE (ignored).
    // SIGPIPE must not kill us for it: held back in this thread for the write and discarded.
    sigset_t pipe_set, old_set;
    sigemptyset(&pipe_set);
    sigaddset(&pipe_set, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &pipe_set, &old_set);
    const bool was_pending = [&] {
      sigset_t p;
      sigpending(&p);
      return sigismember(&p, SIGPIPE) == 1;
    }();
    if (write(in[1], auth.data(), auth.size()) < 0 && errno == EPIPE && !was_pending) {
      int sig = 0;
      sigwait(&pipe_set, &sig);
    }
    pthread_sigmask(SIG_SETMASK, &old_set, nullptr);
    close(in[1]);
  }
  char buf[4096];
  std::string raw;
  ssize_t n;
  while ((n = read(fds[0], buf, sizeof buf)) > 0) raw.append(buf, static_cast<size_t>(n));
  close(fds[0]);

  int wstatus = 0;
  if (waitpid(pid, &wstatus, 0) < 0 || !WIFEXITED(wstatus)) {
    r.curl_rc = -1;
  } else {
    r.curl_rc = WEXITSTATUS(wstatus);
  }
  if (r.curl_rc != 0) return r;  // leave status 0

  // Split header block (up to the first blank line CRLF CRLF) from the body.
  const size_t hdrEnd = raw.find("\r\n\r\n");
  if (hdrEnd == std::string::npos) {
    parseHeaders(raw, r);
  } else {
    parseHeaders(raw.substr(0, hdrEnd), r);
    r.body = raw.substr(hdrEnd + 4);
  }
  return r;
}

std::string describeReply(const Reply& r) {
  if (r.curl_rc == 0) {
    if (r.status == 200) return "";
    return "http " + std::to_string(r.status);
  }
  switch (r.curl_rc) {
    case 6:
      return "dns";
    case 7:
      return "refused";
    case 28:
      return "timeout";
    default:
      return "no reply";
  }
}