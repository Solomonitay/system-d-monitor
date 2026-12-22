// SPDX-License-Identifier: MIT
#pragma once
#include <math.h>
#include <stddef.h>
#include <stdint.h>

#include "tile/assets.h"
#include "tile/ui.h"
#include "ui/alerts.h"

// The tiled interface's building blocks (internal to src/tile): the drawing context, cards, pills,
// meters and buttons, shared by the dashboard (ui.cpp) and the other pages (page_*.cpp).
namespace tile {
namespace kit {

using namespace assets;

// Copies at most `cols` codepoints of s into out, with … in the last column when cut.
void fit(char* out, size_t n, const char* s, int cols);
inline bool inside(const Rect& r, int x, int y) { return x >= r.x && x < r.right() && y >= r.y && y < r.bottom(); }

// The server state as the interface shows it.
struct StateLook {
  const char* word;  // status bar pill
  const char* hero;  // XL word in the activity pane when there is no number to show (nullptr: number)
  Loud loud;
};
StateLook look(const View& v);
bool frozen(const View& v);  // the numbers on screen are not live
int levelOf(float x, float warn, float crit);  // 0 fine, 1 warn, 2 crit
const char* clockTime(const View& v);         // "12:47:33 PM" from the view's clock

struct Ctx {
  Scene& s;
  const Model& m;
  const View& v;
  Palette p;
  StateLook st;
  bool frozen;
  alerts::Alert alert;
  int px = -1, py = -1;  // finger down here (pressed look), -1 = none
  // Fades a data colour toward the pane when the numbers aren't live.
  uint16_t data(uint16_t c) const { return frozen ? mix(p.pane1, c, 45) : c; }
  uint16_t stateFill(Loud l) const {
    return l == Loud::FAIL ? p.fail : l == Loud::WAIT ? p.wait : l == Loud::PAUSED ? p.paused : p.ok;
  }
  uint16_t stateInk(Loud l) const {
    return l == Loud::FAIL ? p.fail_ink : l == Loud::WAIT ? p.wait_ink : l == Loud::PAUSED ? p.paused_ink : p.ok_ink;
  }
  bool down(const Rect& r) const { return px >= 0 && inside(r, px, py); }
  // How loud the status bar is: the server's state or an alert band (alerts.h), whichever is louder.
  Loud barLoud() const {
    if (st.loud == Loud::FAIL || alert.level == alerts::CRIT) return Loud::FAIL;
    if (st.loud == Loud::WAIT || alert.level != alerts::NONE) return Loud::WAIT;
    return st.loud;
  }
};

// Card: a dithered gradient, a frame, and a title row with an icon. Returns the content top.
int card(Ctx& c, const Rect& r, int icon_id, const char* title, const char* meta, uint16_t frame, int frame_t,
         uint16_t tint = 0, int tint_pct = 0);
// A plain card body without a title row.
void panel(Ctx& c, const Rect& r, uint16_t frame, int frame_t, uint16_t tint = 0, int tint_pct = 0);
// A filled pill with text, right-aligned at `right`; returns its left x.
int pill(Ctx& c, int right, int y, uint8_t font, const char* text, uint16_t fillc, uint16_t ink, int h = 22);
int pillLeft(Ctx& c, int x, int y, uint8_t font, const char* text, uint16_t fillc, uint16_t ink, int h = 22);  // returns its right x
// Horizontal meter: track and a rounded fill of frac (0..1).
void meter(Ctx& c, const Rect& r, float frac, uint16_t col);

// A touch button: filled `fillc` with `ink` text (centred, cut to fit), the accent while the finger is on it.
// outline: a frame in fillc on the card colour instead of a fill (secondary buttons).
enum class Look : uint8_t { FILL, OUTLINE, QUIET };
void button(Ctx& c, const Rect& r, const char* label, uint16_t fillc, uint16_t ink, Look look = Look::FILL,
            uint8_t font = F_MB, int icon_id = -1);
// Letters of `font` that fit a button of width w (the label inset by 12 px each side).
int buttonCols(int w, uint8_t font);

// A ‹ value › stepper (left half steps down, right half up) with a caption above the value.
void stepper(Ctx& c, const Rect& r, const char* caption, const char* value, bool can_prev, bool can_next);

// A status line at the bottom of a page: a tap result, a confirmation prompt (filled, accent) or an
// error (filled, fail). Empty text draws nothing.
enum class Tone : uint8_t { DIM, INFO, PROMPT, WAIT, FAIL };
void statusLine(Ctx& c, const Rect& r, const char* text, Tone tone);

// Word-wrapped text in `cols` columns of `font`, at most `rows` lines; the last line ends in … when cut.
// Returns the lines used.
int wrap(Ctx& c, int x, int y, int cols, int rows, uint8_t font, int line_h, const char* s, uint16_t col);

// "‹  page 2/5  ›" pager: arrows at the outer thirds of r (dim at the ends).
void pager(Ctx& c, const Rect& r, int page, int pages);
// Which arrow of a pager r was tapped: -1, +1, or 0 (the middle, or outside).
int pagerHit(const Rect& r, int x, int y);

// Pages (page_*.cpp). Each draws the content area (below the status bar).
void graphsPage(Ctx& c);
void healthPage(Ctx& c);
void agentsPage(Ctx& c);
void keysPage(Ctx& c, const KeysView& v, const char* title, int icon_id);
void askPage(Ctx& c);
void modelsPage(Ctx& c);
void settingsPage(Ctx& c);

// The page's name and icon for the status bar and the launcher.
const char* pageTitle(pages::Page p);
int pageIcon(pages::Page p);

}  // namespace kit
}  // namespace tile
