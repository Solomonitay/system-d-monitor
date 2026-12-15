// SPDX-License-Identifier: MIT
#include "ansi.h"

namespace {

void appendUtf8(std::string& out, uint32_t c) {
  if (c < 0x80) {
    out += (char)c;
  } else if (c < 0x800) {
    out += (char)(0xC0 | (c >> 6));
    out += (char)(0x80 | (c & 0x3F));
  } else {
    out += (char)(0xE0 | (c >> 12));
    out += (char)(0x80 | ((c >> 6) & 0x3F));
    out += (char)(0x80 | (c & 0x3F));
  }
}

// RGB565 -> 888 by bit replication.
void rgb565To888(uint16_t p, uint8_t& r, uint8_t& g, uint8_t& b) {
  r = (uint8_t)((p >> 11) << 3 | (p >> 13));
  g = (uint8_t)(((p >> 5) & 63) << 2 | ((p >> 9) & 3));
  b = (uint8_t)((p & 31) << 3 | ((p & 31) >> 2));
}

}  // namespace

std::string ansiGrid(const Grid& g, const theme::Theme& t, bool colour) {
  std::string out;
  for (int r = 0; r < GRID_ROWS; r++) {
    uint32_t last = 0;  // fg<<16 | bg as RGB565; valid only once `have` (each line starts after an SGR 0)
    bool have = false;
    for (int c = 0; c < GRID_COLS; c++) {
      const Cell& cell = g.at(c, r);
      if (colour) {
        const uint16_t fg = (cell.attr & ATTR_SPRITE) ? theme::SPRITE_RGB[cell.fg % theme::SPRITE_COLOURS] : t.rgb565[cell.fg];
        const uint16_t bg = t.rgb565[cell.bg];
        if (!have || last != ((uint32_t)fg << 16 | bg)) {
          uint8_t fr, fgr, fb, br, bgr, bb;
          rgb565To888(fg, fr, fgr, fb);
          rgb565To888(bg, br, bgr, bb);
          out += "\x1b[38;2;" + std::to_string(fr) + ';' + std::to_string(fgr) + ';' + std::to_string(fb) + "m\x1b[48;2;" +
                 std::to_string(br) + ';' + std::to_string(bgr) + ';' + std::to_string(bb) + 'm';
          last = (uint32_t)fg << 16 | bg;
          have = true;
        }
      }
      if (cell.attr & ATTR_BIG) {
        const uint8_t q = bigQuadrant(cell.attr);
        if (q == 0) appendUtf8(out, cell.ch == ' ' ? 0x3000 : cell.ch + 0xFEE0);
        else if (q >= 2) out += ' ';
      } else if (cell.attr & ATTR_PIXBARS) {
        int h = 0;
        for (int i = 0; i < PIXBARS_PER_CELL; i++) h = pixBar(cell.ch, i) > h ? pixBar(cell.ch, i) : h;
        appendUtf8(out, h == 0 ? ' ' : 0x2580 + (h * 8 + 23) / 24);
      } else if (cell.attr & ATTR_SPRITE) {
        if (cell.ch) appendUtf8(out, 0x2588);
        else out += ' ';
      } else {
        // Text comes from the server and the bridge: never pass a control code to the terminal.
        const bool ctl = cell.ch < 0x20 || (cell.ch >= 0x7F && cell.ch <= 0x9F);
        appendUtf8(out, ctl ? '?' : cell.ch);
      }
    }
    out += colour ? "\x1b[0m\n" : "\n";
  }
  return out;
}
