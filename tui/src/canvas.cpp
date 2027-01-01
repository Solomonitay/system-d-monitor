// SPDX-License-Identifier: MIT
#include "canvas.h"

#include <algorithm>
#include <cmath>

namespace tui {

namespace {

bool isWide(char32_t c) {
  return (c >= 0x1100 && c <= 0x115F) || (c >= 0x2E80 && c <= 0xA4CF) || (c >= 0xAC00 && c <= 0xD7A3) ||
         (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFE30 && c <= 0xFE4F) || (c >= 0xFF00 && c <= 0xFF60) ||
         (c >= 0xFFE0 && c <= 0xFFE6) || (c >= 0x1F000 && c <= 0x3FFFF);
}

bool isZeroWidth(char32_t c) {
  return (c >= 0x0300 && c <= 0x036F) || (c >= 0x200B && c <= 0x200F) || (c >= 0xFE00 && c <= 0xFE0F) || c == 0xFEFF;
}

}  // namespace

void appendUtf8(std::string& out, char32_t cp) {
  if (cp < 0x80) {
    out += (char)cp;
  } else if (cp < 0x800) {
    out += (char)(0xC0 | (cp >> 6));
    out += (char)(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    out += (char)(0xE0 | (cp >> 12));
    out += (char)(0x80 | ((cp >> 6) & 0x3F));
    out += (char)(0x80 | (cp & 0x3F));
  } else {
    out += (char)(0xF0 | (cp >> 18));
    out += (char)(0x80 | ((cp >> 12) & 0x3F));
    out += (char)(0x80 | ((cp >> 6) & 0x3F));
    out += (char)(0x80 | (cp & 0x3F));
  }
}

char32_t nextGlyph(std::string_view s, size_t& i) {
  const unsigned char b = (unsigned char)s[i++];
  char32_t cp;
  int more;
  if (b < 0x80) cp = b, more = 0;
  else if ((b & 0xE0) == 0xC0) cp = b & 0x1F, more = 1;
  else if ((b & 0xF0) == 0xE0) cp = b & 0x0F, more = 2;
  else if ((b & 0xF8) == 0xF0) cp = b & 0x07, more = 3;
  else return U'?';
  for (; more > 0; more--) {
    if (i >= s.size() || ((unsigned char)s[i] & 0xC0) != 0x80) return U'?';
    cp = (cp << 6) | ((unsigned char)s[i++] & 0x3F);
  }
  if (cp < 0x20 || (cp >= 0x7F && cp < 0xA0)) return U' ';
  if (isZeroWidth(cp)) return 0;
  if (isWide(cp) || cp > 0x10FFFF) return U'?';
  return cp;
}

int columns(std::string_view s) {
  int n = 0;
  for (size_t i = 0; i < s.size();)
    if (nextGlyph(s, i)) n++;
  return n;
}

Canvas::Canvas(int w, int h) : w_(w < 1 ? 1 : w), h_(h < 1 ? 1 : h), cells_((size_t)w_ * h_) {}

void Canvas::put(int x, int y, char32_t ch, uint8_t fg, uint8_t attr) {
  if (x < 0 || y < 0 || x >= w_ || y >= h_) return;
  Cell& c = cells_[(size_t)y * w_ + x];
  c.ch = ch;
  c.fg = fg;
  c.attr = attr;
}

int Canvas::text(int x, int y, std::string_view s, uint8_t fg, uint8_t attr, int maxw) {
  int room = w_ - x;
  if (maxw >= 0 && maxw < room) room = maxw;
  if (room <= 0) return x;
  const bool cut = columns(s) > room;
  int n = 0;
  for (size_t i = 0; i < s.size() && n < room;) {
    const char32_t cp = nextGlyph(s, i);
    if (!cp) continue;
    put(x + n, y, cut && n == room - 1 ? U'…' : cp, fg, attr);
    n++;
  }
  return x + n;
}

int Canvas::textRight(int xend, int y, std::string_view s, uint8_t fg, uint8_t attr) {
  const int start = xend - columns(s);
  text(start < 0 ? 0 : start, y, s, fg, attr, xend - (start < 0 ? 0 : start));
  return start;
}

void Canvas::fill(int x, int y, int w, char32_t ch, uint8_t fg) {
  for (int i = 0; i < w; i++) put(x + i, y, ch, fg);
}

void Canvas::shade(int x, int y, int w, uint8_t bg, int fg, int attr) {
  for (int i = x; i < x + w; i++) {
    if (i < 0 || y < 0 || i >= w_ || y >= h_) continue;
    Cell& c = cells_[(size_t)y * w_ + i];
    c.bg = bg;
    if (fg >= 0) c.fg = (uint8_t)fg;
    if (attr >= 0) c.attr = (uint8_t)attr;
  }
}

void Canvas::fade(int x, int y, int w, int h, uint8_t keep1, uint8_t keep2) {
  for (int j = std::max(0, y); j < std::min(h_, y + h); j++) {
    for (int i = std::max(0, x); i < std::min(w_, x + w); i++) {
      Cell& c = cells_[(size_t)j * w_ + i];
      if (c.bg != theme::BG || c.fg == keep1 || c.fg == keep2) continue;
      c.fg = theme::DIM;
      c.attr &= (uint8_t)~A_BOLD;
    }
  }
}

void Canvas::box(int x, int y, int w, int h, uint8_t role, std::string_view title, uint8_t title_role,
                 std::string_view right, uint8_t right_role, uint8_t right_attr) {
  if (w < 2 || h < 2) return;
  for (int i = 1; i < w - 1; i++) {
    put(x + i, y, U'─', role);
    put(x + i, y + h - 1, U'─', role);
  }
  for (int j = 1; j < h - 1; j++) {
    put(x, y + j, U'│', role);
    put(x + w - 1, y + j, U'│', role);
  }
  put(x, y, U'╭', role);
  put(x + w - 1, y, U'╮', role);
  put(x, y + h - 1, U'╰', role);
  put(x + w - 1, y + h - 1, U'╯', role);
  int used = 2;  // columns taken at the left of the top edge
  if (!title.empty() && w > 6) {
    const int end = text(x + 3, y, title, title_role, A_BOLD, w - 6);
    put(x + 2, y, U' ', role);
    put(end, y, U' ', role);
    used = end + 1 - x;
  }
  const int rw = columns(right);
  if (rw > 0 && used + rw + 4 <= w) {
    const int start = x + w - 3 - rw;
    put(start - 1, y, U' ', role);
    text(start, y, right, right_role, right_attr);
    put(start + rw, y, U' ', role);
  }
}

void Canvas::bar(int x, int y, int w, float pct, uint8_t role) {
  if (w <= 0) return;
  const bool none = std::isnan(pct);
  const float f = none ? 0 : pct < 0 ? 0 : pct > 100 ? 100 : pct;
  const int eighths = (int)std::lround(f / 100.0f * (float)(w * 8));
  for (int i = 0; i < w; i++) {
    const int e = eighths - i * 8;
    if (e >= 8) put(x + i, y, U'█', role);
    else if (e > 0) put(x + i, y, (char32_t)(0x2590 - e), role);  // U+258F (1/8) .. U+2589 (7/8)
    else put(x + i, y, none ? U'·' : U'░', theme::DIM);
  }
}

namespace {

// The sample drawn in column i of `cols`: the series is right-aligned at one sample per column when it
// fits, and stretched over the width when there are more columns than samples.
float sampleAt(const float* d, int n, int i, int cols) {
  if (cols <= n) return d[n - cols + i];
  return d[(int)((long)i * n / cols)];
}

}  // namespace

void Canvas::spark(int x, int y, int w, int h, const float* d, int n, float vmax, uint8_t role) {
  if (w <= 0 || h <= 0 || n <= 0) return;
  for (int i = 0; i < w; i++) {
    const float v = sampleAt(d, n, i, w);
    if (std::isnan(v)) continue;
    int level = vmax > 0 ? (int)std::lround(v / vmax * (float)(h * 8)) : 0;
    if (level < 1) level = 1;  // a reading of zero is still a reading: the lowest bar, not a gap
    if (level > h * 8) level = h * 8;
    for (int r = 0; r < h; r++) {
      const int e = level - r * 8;
      if (e <= 0) break;
      put(x + i, y + h - 1 - r, (char32_t)(0x2580 + (e >= 8 ? 8 : e)), role);
    }
  }
}

void Canvas::braille(int x, int y, int w, int h, const float* d, int n, float vmax, uint8_t role) {
  if (w <= 0 || h <= 0 || n <= 0) return;
  static const uint8_t DOT[2][4] = {{0x40, 0x04, 0x02, 0x01}, {0x80, 0x20, 0x10, 0x08}};  // [column][from the bottom]
  const int cols = w * 2, rows = h * 4;
  std::vector<uint8_t> bits((size_t)w * h, 0);
  for (int i = 0; i < cols; i++) {
    float v = NAN;
    if (cols < n) {
      // Compress the whole ring into the available columns. A column represents a range of
      // samples, so a short peak must win over the other samples in that range.
      const int first = (int)((long)i * n / cols), last = (int)((long)(i + 1) * n / cols);
      for (int k = first; k < last; k++)
        if (!std::isnan(d[k]) && (std::isnan(v) || d[k] > v)) v = d[k];
    } else {
      v = sampleAt(d, n, i, cols);
    }
    if (std::isnan(v)) continue;
    int level = vmax > 0 ? (int)std::lround(v / vmax * (float)rows) : 0;
    if (level < 1) level = 1;
    if (level > rows) level = rows;
    for (int k = 0; k < level; k++) bits[(size_t)(h - 1 - k / 4) * w + i / 2] |= DOT[i % 2][k % 4];
  }
  for (int r = 0; r < h; r++)
    for (int c = 0; c < w; c++)
      if (bits[(size_t)r * w + c]) put(x + c, y + r, (char32_t)(0x2800 + bits[(size_t)r * w + c]), role);
}

std::string Canvas::plain() const {
  std::string out;
  for (int y = 0; y < h_; y++) {
    std::string line;
    for (int x = 0; x < w_; x++) appendUtf8(line, at(x, y).ch);
    while (!line.empty() && line.back() == ' ') line.pop_back();
    out += line;
    out += '\n';
  }
  return out;
}

int xterm256(Rgb c) {
  static const int LEVEL[6] = {0, 95, 135, 175, 215, 255};
  const auto nearest = [](int v) {
    int best = 0;
    for (int i = 1; i < 6; i++)
      if (std::abs(LEVEL[i] - v) < std::abs(LEVEL[best] - v)) best = i;
    return best;
  };
  const int r = nearest(c.r), g = nearest(c.g), b = nearest(c.b);
  const auto dist = [&](int R, int G, int B) {
    return (R - c.r) * (R - c.r) + (G - c.g) * (G - c.g) + (B - c.b) * (B - c.b);
  };
  const int cube = dist(LEVEL[r], LEVEL[g], LEVEL[b]);
  int grey = ((int)c.r + c.g + c.b) / 3;
  int gi = (grey - 8 + 5) / 10;
  gi = gi < 0 ? 0 : gi > 23 ? 23 : gi;
  grey = 8 + 10 * gi;
  if (dist(grey, grey, grey) < cube) return 232 + gi;
  return 16 + 36 * r + 6 * g + b;
}

std::string render(const Canvas& c, const Palette& p, ColorMode mode, bool absolute, int row0, int col0) {
  std::string out;
  out.reserve((size_t)c.w() * c.h() * 4);
  for (int y = 0; y < c.h(); y++) {
    if (absolute) out += "\x1b[" + std::to_string(row0 + y) + ";" + std::to_string(col0) + "H";
    int fg = -1, bg = -1, attr = -1;
    for (int x = 0; x < c.w(); x++) {
      const Cell& cell = c.at(x, y);
      uint8_t a = cell.attr;
      if (mode == ColorMode::NONE && cell.bg != theme::BG) a |= A_REV;
      // A space shows only its background, so its foreground never forces a colour change.
      int want_fg = cell.ch == U' ' && !(a & (A_REV | A_UL)) && fg >= 0 ? fg : cell.fg, want_bg = cell.bg;
      if (mode == ColorMode::NONE) want_fg = want_bg = 0;  // roles are not written: only attributes change the output
      if (want_fg != fg || want_bg != bg || a != attr) {
        fg = want_fg, bg = want_bg, attr = a;
        out += "\x1b[0";
        if (a & A_BOLD) out += ";1";
        if (a & A_UL) out += ";4";
        if (a & A_REV) out += ";7";
        if (mode == ColorMode::TRUECOLOR) {
          const Rgb f = p.c[fg], b = p.c[bg];
          out += ";38;2;" + std::to_string(f.r) + ";" + std::to_string(f.g) + ";" + std::to_string(f.b);
          out += ";48;2;" + std::to_string(b.r) + ";" + std::to_string(b.g) + ";" + std::to_string(b.b);
        } else if (mode == ColorMode::C256) {
          out += ";38;5;" + std::to_string(xterm256(p.c[fg])) + ";48;5;" + std::to_string(xterm256(p.c[bg]));
        }
        out += "m";
      }
      appendUtf8(out, cell.ch);
    }
    out += "\x1b[0m";
    if (!absolute) out += "\n";
  }
  return out;
}

}  // namespace tui
