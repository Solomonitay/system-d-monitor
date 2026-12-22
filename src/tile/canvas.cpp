// SPDX-License-Identifier: MIT
#include "tile/canvas.h"

#include <math.h>

#include "gfx/grid.h"      // utf8Next
#include "gfx/platform.h"  // FAST_CODE
#include "tile/assets.h"

namespace tile {

Rect intersect(const Rect& a, const Rect& b) {
  const int x0 = a.x > b.x ? a.x : b.x, y0 = a.y > b.y ? a.y : b.y;
  const int x1 = a.right() < b.right() ? a.right() : b.right();
  const int y1 = a.bottom() < b.bottom() ? a.bottom() : b.bottom();
  if (x1 <= x0 || y1 <= y0) return Rect{};
  return Rect{(int16_t)x0, (int16_t)y0, (int16_t)(x1 - x0), (int16_t)(y1 - y0)};
}

Rect unite(const Rect& a, const Rect& b) {
  if (a.empty()) return b;
  if (b.empty()) return a;
  const int x0 = a.x < b.x ? a.x : b.x, y0 = a.y < b.y ? a.y : b.y;
  const int x1 = a.right() > b.right() ? a.right() : b.right();
  const int y1 = a.bottom() > b.bottom() ? a.bottom() : b.bottom();
  return Rect{(int16_t)x0, (int16_t)y0, (int16_t)(x1 - x0), (int16_t)(y1 - y0)};
}

Rect inset(const Rect& r, int d) {
  return Rect{(int16_t)(r.x + d), (int16_t)(r.y + d), (int16_t)(r.w - 2 * d), (int16_t)(r.h - 2 * d)};
}

FAST_CODE uint16_t blend(uint16_t bg, uint16_t fg, unsigned a32) {
  if (a32 >= 32) return fg;
  if (a32 == 0) return bg;
  // Spread 565 so the three fields have room to multiply: g to bits 21-26, r/b stay.
  uint32_t b = bg, f = fg;
  b = (b | (b << 16)) & 0x07E0F81Fu;
  f = (f | (f << 16)) & 0x07E0F81Fu;
  const uint32_t r = ((f * a32 + b * (32 - a32)) >> 5) & 0x07E0F81Fu;
  return (uint16_t)(r | (r >> 16));
}

namespace {

inline uint16_t* pix(Surface& s, int x, int y) { return s.px + (y - s.area.y) * s.stride + (x - s.area.x); }

inline float clamp01(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }

// Coverage (0..1) of pixel (px, py) by the rounded rectangle r with radius rad, from the signed
// distance of the pixel centre to its outline.
FAST_CODE float cover(const Rect& r, int rad, int px, int py) {
  const float cx = px + 0.5f, cy = py + 0.5f;
  const float qx = cx < r.x + rad ? r.x + rad - cx : cx > r.right() - rad ? cx - (r.right() - rad) : 0.0f;
  const float qy = cy < r.y + rad ? r.y + rad - cy : cy > r.bottom() - rad ? cy - (r.bottom() - rad) : 0.0f;
  float d;
  if (qx > 0.0f && qy > 0.0f) {
    d = sqrtf(qx * qx + qy * qy) - rad;
  } else {
    d = r.x - cx;
    if (cx - r.right() > d) d = cx - r.right();
    if (r.y - cy > d) d = r.y - cy;
    if (cy - r.bottom() > d) d = cy - r.bottom();
  }
  return clamp01(0.5f - d);
}

FAST_CODE void span(Surface& s, int x0, int x1, int y, uint16_t c, unsigned a32) {
  uint16_t* p = pix(s, x0, y);
  if (a32 >= 32)
    for (int x = x0; x < x1; x++) *p++ = c;
  else
    for (int x = x0; x < x1; x++, p++) *p = blend(*p, c, a32);
}

// 4x4 Bayer thresholds, 0..15.
const uint8_t BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

inline unsigned a32Of(float cov, unsigned a32) { return (unsigned)(cov * a32 + 0.5f); }

// atan2 in degrees, max error ~0.3°: plenty for the arc's sweep test (its ends are round caps).
inline float fastAtan2Deg(float y, float x) {
  const float ax = fabsf(x), ay = fabsf(y);
  const float mn = ax < ay ? ax : ay, mx = ax < ay ? ay : ax;
  if (mx == 0.0f) return 0.0f;
  const float a = mn / mx, s = a * a;
  float r = ((-0.0464964749f * s + 0.15931422f) * s - 0.327622764f) * s * a + a;
  if (ay > ax) r = 1.57079637f - r;
  if (x < 0) r = 3.14159274f - r;
  if (y < 0) r = -r;
  return r * 57.2957795f;
}

}  // namespace

FAST_CODE void fill(Surface& s, const Rect& r, uint16_t c) {
  const Rect k = intersect(r, s.area);
  for (int y = k.y; y < k.bottom(); y++) span(s, k.x, k.right(), y, c, 32);
}

FAST_CODE void shade(Surface& s, const Rect& r, uint16_t c, unsigned a32) {
  const Rect k = intersect(r, s.area);
  for (int y = k.y; y < k.bottom(); y++) span(s, k.x, k.right(), y, c, a32);
}

FAST_CODE void roundRect(Surface& s, const Rect& r, int rad, uint16_t c, unsigned a32) {
  const Rect k = intersect(r, s.area);
  if (k.empty()) return;
  if (rad * 2 > r.w) rad = r.w / 2;
  if (rad * 2 > r.h) rad = r.h / 2;
  for (int y = k.y; y < k.bottom(); y++) {
    if (y >= r.y + rad && y < r.bottom() - rad) {
      span(s, k.x, k.right(), y, c, a32);
      continue;
    }
    const int in0 = r.x + rad, in1 = r.right() - rad;  // straight part of this row
    for (int x = k.x; x < k.right(); x++) {
      if (x >= in0 && x < in1) {
        const int e = in1 < k.right() ? in1 : k.right();
        span(s, x, e, y, c, a32);
        x = e - 1;
        continue;
      }
      const unsigned a = a32Of(cover(r, rad, x, y), a32);
      if (a) *pix(s, x, y) = blend(*pix(s, x, y), c, a);
    }
  }
}

FAST_CODE void roundFrame(Surface& s, const Rect& r, int rad, int t, uint16_t c) {
  const Rect k = intersect(r, s.area);
  if (k.empty() || t <= 0) return;
  if (rad < t) rad = t;
  const Rect in = inset(r, t);
  const int irad = rad - t;
  for (int y = k.y; y < k.bottom(); y++) {
    const bool top = y < r.y + rad, bottom = y >= r.bottom() - rad;
    if (!top && !bottom) {  // straight left and right edges
      const Rect l = intersect(Rect{r.x, (int16_t)y, (int16_t)t, 1}, k);
      const Rect rr = intersect(Rect{(int16_t)(r.right() - t), (int16_t)y, (int16_t)t, 1}, k);
      if (!l.empty()) span(s, l.x, l.right(), y, c, 32);
      if (!rr.empty()) span(s, rr.x, rr.right(), y, c, 32);
      continue;
    }
    const bool edge = top ? y < r.y + t : y >= r.bottom() - t;  // in the straight top / bottom band
    for (int x = k.x; x < k.right(); x++) {
      if (x >= r.x + rad && x < r.right() - rad) {
        const int e = r.right() - rad < k.right() ? r.right() - rad : k.right();
        if (edge) span(s, x, e, y, c, 32);
        x = e - 1;
        continue;
      }
      const float cov = cover(r, rad, x, y) - (in.empty() ? 0.0f : cover(in, irad, x, y));
      const unsigned a = a32Of(clamp01(cov), 32);
      if (a) *pix(s, x, y) = blend(*pix(s, x, y), c, a);
    }
  }
}

FAST_CODE void gradient(Surface& s, const Rect& r, int rad, uint16_t c0, uint16_t c1) {
  const Rect k = intersect(r, s.area);
  if (k.empty()) return;
  if (rad * 2 > r.w) rad = r.w / 2;
  if (rad * 2 > r.h) rad = r.h / 2;
  // Channels in 1/16 steps of their 565 value, interpolated per row; the Bayer threshold picks
  // which of the two nearest 565 values each pixel gets.
  const int r0 = (c0 >> 11) << 4, g0 = ((c0 >> 5) & 63) << 4, b0 = (c0 & 31) << 4;
  const int r1 = (c1 >> 11) << 4, g1 = ((c1 >> 5) & 63) << 4, b1 = (c1 & 31) << 4;
  const int den = r.h > 1 ? r.h - 1 : 1;
  for (int y = k.y; y < k.bottom(); y++) {
    const int t = y - r.y;
    const int rr = r0 + (r1 - r0) * t / den, gg = g0 + (g1 - g0) * t / den, bb = b0 + (b1 - b0) * t / den;
    // The dither repeats every 4 px: four colours per row, then a pattern fill.
    uint16_t pat[4];
    for (int i = 0; i < 4; i++) {
      const int d = BAYER[y & 3][i];
      int R = (rr + d) >> 4, G = (gg + d) >> 4, B = (bb + d) >> 4;
      if (R > 31) R = 31;
      if (G > 63) G = 63;
      if (B > 31) B = 31;
      pat[i] = (uint16_t)(R << 11 | G << 5 | B);
    }
    const bool straight = y >= r.y + rad && y < r.bottom() - rad;
    const int in0 = straight ? k.x : (r.x + rad > k.x ? r.x + rad : k.x);
    const int in1 = straight ? k.right() : (r.right() - rad < k.right() ? r.right() - rad : k.right());
    uint16_t* row = pix(s, k.x, y) - k.x;  // indexed by screen x
    for (int x = in0; x < in1; x++) row[x] = pat[x & 3];
    for (int x = k.x; x < k.right(); x++) {  // the rounded corners, anti-aliased
      if (x == in0 && in1 > in0) x = in1;
      if (x >= k.right()) break;
      const unsigned a = a32Of(cover(r, rad, x, y), 32);
      if (a) row[x] = blend(row[x], pat[x & 3], a);
    }
  }
}

FAST_CODE int text(Surface& s, const Font& f, int x, int y, const char* utf8, uint16_t c, int max_w) {
  const int limit = x + max_w;
  const Rect& a = s.area;
  for (const char* p = utf8;;) {
    const uint32_t cp = utf8Next(p);
    if (!cp) break;
    if (x + f.adv > limit) break;
    const Glyph* g = glyph(f, cp);
    if (g && g->w) {
      const int gx = x + g->x, gy = y + g->y;
      if (gx < a.right() && gx + g->w > a.x && gy < a.bottom() && gy + g->h > a.y) {
        const int row_bytes = (g->w + 1) / 2;
        const uint8_t* rows = f.data + g->off;
        for (int j = 0; j < g->h; j++) {
          const int py = gy + j;
          if (py < a.y || py >= a.bottom()) continue;
          const uint8_t* row = rows + j * row_bytes;
          for (int i = 0; i < g->w; i++) {
            const int px = gx + i;
            if (px < a.x || px >= a.right()) continue;
            const unsigned v = (row[i >> 1] >> ((i & 1) ? 0 : 4)) & 15;
            if (!v) continue;
            uint16_t* d = pix(s, px, py);
            *d = v == 15 ? c : blend(*d, c, (v * 32 + 7) / 15);
          }
        }
      }
    }
    x += f.adv;
  }
  return x;
}

FAST_CODE void icon(Surface& s, int id, int size, int x, int y, uint16_t c) {
  const uint8_t* base = size >= 22 ? assets::ICONS_22 : assets::ICONS_16;
  size = size >= 22 ? 22 : 16;
  const int row_bytes = (size + 1) / 2;
  const uint8_t* rows = base + id * row_bytes * size;
  const Rect k = intersect(Rect{(int16_t)x, (int16_t)y, (int16_t)size, (int16_t)size}, s.area);
  for (int py = k.y; py < k.bottom(); py++) {
    const uint8_t* row = rows + (py - y) * row_bytes;
    for (int px = k.x; px < k.right(); px++) {
      const int i = px - x;
      const unsigned v = (row[i >> 1] >> ((i & 1) ? 0 : 4)) & 15;
      if (!v) continue;
      uint16_t* d = pix(s, px, py);
      *d = v == 15 ? c : blend(*d, c, (v * 32 + 7) / 15);
    }
  }
}

// Not in IRAM, like area(): drawn only when its value changes.
void arc(Surface& s, int cx, int cy, int ro, int t, float a0, float a1, uint16_t c) {
  const Rect k = intersect(Rect{(int16_t)(cx - ro), (int16_t)(cy - ro), (int16_t)(2 * ro), (int16_t)(2 * ro)}, s.area);
  if (k.empty() || a1 <= a0) return;
  const float ri = (float)(ro - t), rm = ro - t * 0.5f, half = t * 0.5f;
  const float k0 = a0 * 0.01745329f, k1 = a1 * 0.01745329f;
  const float e0x = cx + rm * sinf(k0), e0y = cy - rm * cosf(k0);  // round end centres
  const float e1x = cx + rm * sinf(k1), e1y = cy - rm * cosf(k1);
  for (int y = k.y; y < k.bottom(); y++) {
    for (int x = k.x; x < k.right(); x++) {
      const float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
      const float d2 = dx * dx + dy * dy;
      if (d2 > (ro + 1.0f) * (ro + 1.0f) || d2 < (ri - 1.0f) * (ri - 1.0f)) continue;
      const float d = sqrtf(d2);
      float radial = d - ri < ro - d ? d - ri : ro - d;
      radial = clamp01(radial + 0.5f);
      float ang = fastAtan2Deg(dx, -dy);  // clockwise from 12 o'clock
      while (ang < a0) ang += 360.0f;
      float cov = ang <= a1 ? radial : 0.0f;
      const float c0x = x + 0.5f - e0x, c0y = y + 0.5f - e0y, c1x = x + 0.5f - e1x, c1y = y + 0.5f - e1y;
      const float cap0 = clamp01(half - sqrtf(c0x * c0x + c0y * c0y) + 0.5f);
      const float cap1 = clamp01(half - sqrtf(c1x * c1x + c1y * c1y) + 0.5f);
      if (cap0 > cov) cov = cap0;
      if (cap1 > cov) cov = cap1;
      const unsigned a = a32Of(cov, 32);
      if (a) *pix(s, x, y) = blend(*pix(s, x, y), c, a);
    }
  }
}

void area(Surface& s, const Rect& r, const float* v, int n, float vmax, uint16_t line, uint16_t fillc,
                    unsigned a32_top) {
  const Rect k = intersect(r, s.area);
  if (k.empty() || n < 2 || !(vmax > 0.0f)) return;
  const float top = r.y + 1.0f, h = r.h - 2.0f;
  // Line height at a position u (0..n-1) along the samples; NaN in a gap.
  auto at = [&](float u) -> float {
    if (u < 0) u = 0;
    if (u > n - 1) u = (float)(n - 1);
    const int i = (int)u;
    const float f = u - i;
    const float a = v[i], b = i + 1 < n ? v[i + 1] : v[i];
    if (isnan(a) || isnan(b)) return NAN;
    float val = a + (b - a) * f;
    val = val < 0 ? 0 : val > vmax ? vmax : val;
    return top + h * (1.0f - val / vmax);
  };
  const float scale = r.w > 1 ? (float)(n - 1) / (r.w - 1) : 0.0f;
  for (int x = k.x; x < k.right(); x++) {
    const float u = (x - r.x) * scale;
    const float ya = at(u - 0.5f * scale), yb = at(u + 0.5f * scale), ym = at(u);
    if (isnan(ym)) continue;
    float lo = ya < yb ? ya : yb, hi = ya < yb ? yb : ya;
    if (isnan(lo)) lo = hi = ym;
    lo -= 1.0f;
    hi += 1.0f;
    const float span_h = r.bottom() - ym;
    for (int y = k.y; y < k.bottom(); y++) {
      uint16_t* d = pix(s, x, y);
      const float py = (float)y;
      if (py + 1.0f > ym && span_h > 0.0f) {  // under the line: the fading fill, its alpha dithered
        const float f = (r.bottom() - (py + 0.5f)) / span_h;
        const unsigned a = (unsigned)(clamp01(f) * a32_top * 16.0f + BAYER[y & 3][x & 3]) >> 4;
        if (a) *d = blend(*d, fillc, a);
      }
      const float ov = (py + 1.0f < hi ? py + 1.0f : hi) - (py > lo ? py : lo);  // overlap with the line
      if (ov > 0.0f) *d = blend(*d, line, a32Of(clamp01(ov), 32));
    }
  }
}

// ---- fonts ----------------------------------------------------------------------------------

const Glyph* glyph(const Font& f, uint32_t cp) {
  int lo = 0, hi = f.count - 1;
  while (lo <= hi) {
    const int mid = (lo + hi) / 2;
    if (f.glyphs[mid].cp == cp) return &f.glyphs[mid];
    if (f.glyphs[mid].cp < cp) lo = mid + 1;
    else hi = mid - 1;
  }
  return cp == '?' ? nullptr : glyph(f, '?');
}

int textWidth(const Font& f, const char* utf8) { return utf8Columns(utf8) * f.adv; }

void bits(Surface& s, const uint16_t* rows, int w, int h, int x, int y, int scale, uint16_t c) {
  for (int r = 0; r < h; r++)
    for (int k = 0; k < w;) {
      if (!((rows[r] >> (w - 1 - k)) & 1)) {
        k++;
        continue;
      }
      int run = 1;  // a run of set pixels is one fill
      while (k + run < w && ((rows[r] >> (w - 1 - k - run)) & 1)) run++;
      fill(s, Rect{(int16_t)(x + k * scale), (int16_t)(y + r * scale), (int16_t)(run * scale), (int16_t)scale}, c);
      k += run;
    }
}

}  // namespace tile
