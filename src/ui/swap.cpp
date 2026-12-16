// Model swap progress (local addition, not upstream). See swap.h.
#include "swap.h"

#include <stdio.h>
#include <string.h>

namespace {

bool printable(const char* s, size_t n) {
  for (size_t i = 0; i < n; i++)
    if (s[i] < ' ' || s[i] > '~' || s[i] == '|') return false;
  return true;
}

// Reads "KEY=" at *p, then the field up to the next bar (or the end of the line for the last one). Moves *p past
// the bar. False when the key is not there. *len is the field's length.
bool field(const char** p, const char* key, bool last, const char** val, size_t* len) {
  const size_t kl = strlen(key);
  if (strncmp(*p, key, kl) != 0) return false;
  const char* s = *p + kl;
  const char* e = s;
  while (*e && *e != '|' && *e != '\n' && *e != '\r') e++;
  if (last ? *e == '|' : *e != '|') return false;
  *val = s;
  *len = (size_t)(e - s);
  *p = last ? e : e + 1;
  return true;
}

// Digits only, 0..maxlen of them, value up to 65535. empty_ok: an empty field is 0.
bool number(const char* s, size_t n, size_t maxlen, bool empty_ok, uint16_t* out) {
  if (n > maxlen || (n == 0 && !empty_ok)) return false;
  uint32_t v = 0;
  for (size_t i = 0; i < n; i++) {
    if (s[i] < '0' || s[i] > '9') return false;
    v = v * 10 + (uint32_t)(s[i] - '0');
    if (v > 65535) return false;
  }
  *out = (uint16_t)v;
  return true;
}

}  // namespace

bool parseSwap(const char* body, SwapView& v) {
  static const struct { const char* word; SwapPhase phase; } PHASES[] = {
      {"idle", SwapPhase::IDLE},   {"stopping", SwapPhase::STOPPING}, {"loading", SwapPhase::LOADING},
      {"warming", SwapPhase::WARMING}, {"ready", SwapPhase::READY},   {"failed", SwapPhase::FAILED}};
  if (strncmp(body, "#W1|", 4) != 0) return false;
  const char* p = body + 4;
  const char *ph, *lb, *mn, *tt, *tp, *wy;
  size_t phl, lbl, mnl, ttl, tpl, wyl;
  if (!field(&p, "phase=", false, &ph, &phl) || !field(&p, "label=", false, &lb, &lbl) || !field(&p, "min=", false, &mn, &mnl) ||
      !field(&p, "ttft=", false, &tt, &ttl) || !field(&p, "tps=", false, &tp, &tpl) || !field(&p, "why=", true, &wy, &wyl))
    return false;
  if (!(*p == '\0' || (*p == '\n' && !p[1]) || (*p == '\r' && p[1] == '\n' && !p[2]))) return false;  // one line, an LF or CR LF
  SwapView t;
  bool found = false;
  for (const auto& e : PHASES)
    if (strlen(e.word) == phl && strncmp(e.word, ph, phl) == 0) {
      t.phase = e.phase;
      found = true;
    }
  if (!found || lbl > sizeof t.label - 1 || wyl > sizeof t.why - 1 || !printable(lb, lbl) || !printable(wy, wyl) ||
      !number(mn, mnl, 3, false, &t.minutes) || !number(tt, ttl, 5, true, &t.ttft_ms) || !number(tp, tpl, 4, true, &t.tps10))
    return false;
  memcpy(t.label, lb, lbl);
  t.label[lbl] = '\0';
  memcpy(t.why, wy, wyl);
  t.why[wyl] = '\0';
  v = t;
  return true;
}

bool swapRunning(const SwapView& v) {
  return v.phase == SwapPhase::STOPPING || v.phase == SwapPhase::LOADING || v.phase == SwapPhase::WARMING;
}

bool swapWanted(const char* models_state, const SwapView& last, bool page_entry) {
  return page_entry || (models_state && strncmp(models_state, "switching", 9) == 0) || swapRunning(last);
}

bool swapLadder(const SwapView& v, uint8_t step[4]) {
  int cur;
  switch (v.phase) {
    case SwapPhase::STOPPING: cur = 0; break;
    case SwapPhase::LOADING: cur = 1; break;
    case SwapPhase::WARMING: cur = 2; break;
    case SwapPhase::READY: cur = 4; break;  // all done
    default: return false;
  }
  for (int i = 0; i < 4; i++) step[i] = i < cur ? 0 : i == cur ? 1 : 2;
  return true;
}

void swapDetail(const SwapView& v, char* out, size_t len) {
  if (!len) return;
  out[0] = '\0';
  if (swapRunning(v)) {
    if (v.label[0]) snprintf(out, len, "%um  %s", (unsigned)v.minutes, v.label);
    else snprintf(out, len, "%um", (unsigned)v.minutes);
  } else if (v.phase == SwapPhase::READY) {
    char a[24], b[28];
    if (v.tps10) snprintf(a, sizeof a, "%u.%u tok/s", (unsigned)(v.tps10 / 10), (unsigned)(v.tps10 % 10));
    else snprintf(a, sizeof a, "not measured");
    if (v.ttft_ms) snprintf(b, sizeof b, "first token %u.%02u s", (unsigned)(v.ttft_ms / 1000), (unsigned)(v.ttft_ms % 1000 / 10));
    else snprintf(b, sizeof b, "first token not measured");
    snprintf(out, len, "%s  %s", a, b);
  } else if (v.phase == SwapPhase::FAILED) {
    snprintf(out, len, "%s", v.why[0] ? v.why : "failed");
  }
}
