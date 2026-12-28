// SPDX-License-Identifier: MIT
// The terminal: raw mode on the alternate screen, keys, size, and getting all of it back on any exit.
#pragma once
#include <string>

#include "canvas.h"

namespace tui {

enum Key : int {
  K_NONE = -1,
  K_ESC = 27,
  K_ENTER = '\r',
  K_TAB = '\t',
  K_UP = 0x100,
  K_DOWN,
  K_LEFT,
  K_RIGHT,
  K_PGUP,
  K_PGDN,
  K_HOME,
  K_END,
  K_BACKTAB,
};

// Decodes one key from the bytes read so far. Returns the key and sets `used` to the bytes it took;
// K_NONE with used == 0 means "an escape sequence that is not complete yet"; K_NONE with used > 0 is a
// sequence to drop. `final`: nothing more is coming, so a lone ESC is the Esc key.
int decodeKey(const std::string& buf, size_t& used, bool final);

// What the environment says the terminal can show (NO_COLOR, COLORTERM, TERM); "" for an unset variable.
ColorMode detectColor(const std::string& no_color, const std::string& colorterm, const std::string& term);

namespace term {

// Raw mode, alternate screen, hidden cursor, no line wrap. False if stdin or stdout is not a terminal.
// Also installs the handlers: INT, TERM, HUP and QUIT ask the loop to stop; a crash (SEGV, BUS, FPE, ILL,
// ABRT) restores the terminal and then dies as it would have; TSTP and CONT suspend and resume cleanly.
bool enter();
// Undoes enter(). Safe to call twice, from atexit and from a signal handler.
void leave();
bool quitRequested();
void requestQuit();
// True once after each suspend/resume: the screen must be redrawn from nothing.
bool resumed();
void size(int& cols, int& rows);
// The next key, waiting at most timeout_ms. K_NONE on timeout.
int readKey(int timeout_ms);
void write(const std::string& s);

}  // namespace term
}  // namespace tui
