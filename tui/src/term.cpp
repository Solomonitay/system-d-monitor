// SPDX-License-Identifier: MIT
#include "term.h"

#include <sys/poll.h>  // not <poll.h>: tools/mirror/poll.h is on the include path
#include <signal.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>

namespace tui {

int decodeKey(const std::string& b, size_t& used, bool final) {
  used = 0;
  if (b.empty()) return K_NONE;
  const unsigned char c = (unsigned char)b[0];
  if (c != 0x1b) {
    used = 1;
    if (c == '\n') return K_ENTER;
    if (c >= 0x80) {  // a multi-byte character: not a key we bind; take all of it
      while (used < b.size() && ((unsigned char)b[used] & 0xC0) == 0x80) used++;
      return K_NONE;
    }
    return c;
  }
  if (b.size() == 1) {
    if (final) used = 1;
    return final ? (int)K_ESC : (int)K_NONE;
  }
  if (b[1] != '[' && b[1] != 'O') {  // Alt+key, or Esc followed by a key: the Esc alone
    used = 1;
    return K_ESC;
  }
  // CSI / SS3: parameters, then one final byte in @..~
  size_t i = 2;
  while (i < b.size() && !(b[i] >= 0x40 && b[i] <= 0x7E)) i++;
  if (i >= b.size()) {
    if (final) used = b.size();
    return K_NONE;
  }
  used = i + 1;
  const std::string params = b.substr(2, i - 2);
  switch (b[i]) {
    case 'A': return K_UP;
    case 'B': return K_DOWN;
    case 'C': return K_RIGHT;
    case 'D': return K_LEFT;
    case 'H': return K_HOME;
    case 'F': return K_END;
    case 'Z': return K_BACKTAB;
    case '~':
      if (params == "5") return K_PGUP;
      if (params == "6") return K_PGDN;
      if (params == "1" || params == "7") return K_HOME;
      if (params == "4" || params == "8") return K_END;
      return K_NONE;
    default: return K_NONE;
  }
}

ColorMode detectColor(const std::string& no_color, const std::string& colorterm, const std::string& t) {
  if (!no_color.empty()) return ColorMode::NONE;
  if (t == "dumb") return ColorMode::NONE;
  if (colorterm == "truecolor" || colorterm == "24bit") return ColorMode::TRUECOLOR;
  // Terminals that are 24-bit whatever COLORTERM says (ssh and sudo often drop it).
  for (const char* name : {"kitty", "ghostty", "alacritty", "foot", "wezterm", "-direct"})
    if (t.find(name) != std::string::npos) return ColorMode::TRUECOLOR;
  if (t.find("256color") != std::string::npos) return ColorMode::C256;
  if (t.empty() || t == "linux" || t == "vt100" || t == "vt220") return ColorMode::NONE;
  return ColorMode::C256;
}

namespace term {

namespace {

termios g_saved;
volatile sig_atomic_t g_active = 0, g_quit = 0, g_resumed = 0;
std::string g_pending;  // bytes read and not yet decoded

const char ENTER_SEQ[] = "\x1b[?1049h\x1b[?25l\x1b[?7l\x1b[2J";
const char LEAVE_SEQ[] = "\x1b[0m\x1b[?7h\x1b[?25h\x1b[?1049l";

void rawOn() {
  termios raw = g_saved;
  raw.c_lflag &= ~(tcflag_t)(ICANON | ECHO | IEXTEN);  // ISIG stays: Ctrl-C, Ctrl-Z and Ctrl-\ are signals
  raw.c_iflag &= ~(tcflag_t)(IXON | ICRNL | INLCR);
  raw.c_cc[VMIN] = 0;
  raw.c_cc[VTIME] = 0;
  tcsetattr(STDIN_FILENO, TCSANOW, &raw);
  (void)!::write(STDOUT_FILENO, ENTER_SEQ, sizeof ENTER_SEQ - 1);
}

// Only async-signal-safe calls: write and tcsetattr.
void restore() {
  if (!g_active) return;
  g_active = 0;
  (void)!::write(STDOUT_FILENO, LEAVE_SEQ, sizeof LEAVE_SEQ - 1);
  tcsetattr(STDIN_FILENO, TCSANOW, &g_saved);
}

void onQuit(int) { g_quit = 1; }

void onCrash(int sig) {
  restore();
  signal(sig, SIG_DFL);
  raise(sig);
}

void onStop(int) {
  const int saved_errno = errno;
  restore();
  signal(SIGTSTP, SIG_DFL);
  raise(SIGTSTP);  // delivered when this handler returns; execution continues here after SIGCONT
  errno = saved_errno;
}

void onCont(int) {
  const int saved_errno = errno;
  signal(SIGTSTP, onStop);
  g_active = 1;
  rawOn();
  g_resumed = 1;
  errno = saved_errno;
}

}  // namespace

bool enter() {
  if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) return false;
  if (tcgetattr(STDIN_FILENO, &g_saved) != 0) return false;
  g_active = 1;
  atexit(leave);
  struct sigaction sa;
  memset(&sa, 0, sizeof sa);
  sigemptyset(&sa.sa_mask);
  sa.sa_handler = onQuit;
  for (int s : {SIGINT, SIGTERM, SIGHUP, SIGQUIT}) sigaction(s, &sa, nullptr);
  sa.sa_handler = onCrash;
  sa.sa_flags = (int)SA_RESETHAND;
  for (int s : {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT}) sigaction(s, &sa, nullptr);
  sa.sa_flags = 0;
  sa.sa_handler = onStop;
  sigaction(SIGTSTP, &sa, nullptr);
  sa.sa_handler = onCont;
  sigaction(SIGCONT, &sa, nullptr);
  signal(SIGPIPE, SIG_IGN);
  rawOn();
  return true;
}

void leave() { restore(); }
bool quitRequested() { return g_quit != 0; }
void requestQuit() { g_quit = 1; }

bool resumed() {
  if (!g_resumed) return false;
  g_resumed = 0;
  return true;
}

void size(int& cols, int& rows) {
  winsize ws{};
  if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
    cols = ws.ws_col;
    rows = ws.ws_row;
  } else {
    cols = 80;
    rows = 24;
  }
}

int readKey(int timeout_ms) {
  for (;;) {
    size_t used = 0;
    int k = decodeKey(g_pending, used, false);
    if (used) {
      g_pending.erase(0, used);
      if (k != K_NONE) return k;
      continue;  // dropped a sequence we do not bind: decode what follows it
    }
    // Nothing to decode: no bytes, or an escape sequence that has not finished arriving.
    pollfd pfd{STDIN_FILENO, POLLIN, 0};
    const int r = poll(&pfd, 1, g_pending.empty() ? timeout_ms : 25);
    if (r < 0 && errno == EINTR) return K_NONE;  // a signal: let the loop look at its flags
    if (r <= 0) {
      if (g_pending.empty()) return K_NONE;
      k = decodeKey(g_pending, used, true);  // nothing more came: a lone ESC is the Esc key
      g_pending.erase(0, used ? used : g_pending.size());
      return k;
    }
    char buf[64];
    const ssize_t n = read(STDIN_FILENO, buf, sizeof buf);
    if (n > 0) {
      g_pending.append(buf, (size_t)n);
    } else if (n == 0 || (errno != EINTR && errno != EAGAIN)) {
      g_quit = 1;  // the terminal went away
      return K_NONE;
    }
  }
}

void write(const std::string& s) {
  size_t off = 0;
  while (off < s.size()) {
    const ssize_t n = ::write(STDOUT_FILENO, s.data() + off, s.size() - off);
    if (n < 0) {
      if (errno == EINTR) continue;
      if (errno == EAGAIN) {
        pollfd pfd{STDOUT_FILENO, POLLOUT, 0};
        poll(&pfd, 1, 100);
        continue;
      }
      g_quit = 1;
      return;
    }
    off += (size_t)n;
  }
}

}  // namespace term
}  // namespace tui
