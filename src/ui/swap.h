// Model swap progress (local addition, not upstream): where a swap of the Spark's model stands, from the bridge's
// GET /swap. Arduino-free so the host tests cover it. Used by the MODELS page (models.h, page_models.cpp).
#pragma once
#include <stddef.h>
#include <stdint.h>

enum class SwapPhase : uint8_t { IDLE, STOPPING, LOADING, WARMING, READY, FAILED };

struct SwapView {
  SwapPhase phase = SwapPhase::IDLE;
  char label[31] = "";   // the model being loaded; empty for a swap started from a terminal
  uint16_t minutes = 0;  // how long it has run
  uint16_t ttft_ms = 0;  // time to first token of the new model, 0 = not measured
  uint16_t tps10 = 0;    // tokens per second x 10 of its first reply, 0 = not measured
  char why[39] = "";     // FAILED: the bridge's reason
};

// "#W1|phase=P|label=TEXT|min=N|ttft=MS|tps=TENTHS|why=TEXT" (one line, an LF or CR LF may follow):
// P is idle, stopping, loading, warming, ready or failed; TEXT 0-30 (label) and 0-38 (why) printable characters
// without a bar; N 1-3 digits; MS 0-5 digits (empty = not measured); TENTHS 0-4 digits (empty = not measured).
// False, with v untouched, for anything else (also a number over 65535 or a field out of order).
bool parseSwap(const char* body, SwapView& v);

bool swapRunning(const SwapView& v);  // STOPPING, LOADING or WARMING: a second swap is refused while true

// Which poll to add after /models: true on entering the page (a result may be waiting), while the bridge's
// /models state says "switching ..." and while the last /swap said a swap runs (so the end, ready or failed, is seen).
bool swapWanted(const char* models_state, const SwapView& last, bool page_entry);

// The ladder "stopping old·loading weights·warming up·ready" as four steps: step[i] is 0 done, 1 current,
// 2 to come, for this view. Only STOPPING, LOADING, WARMING and READY have a ladder (READY: all four done); false otherwise.
bool swapLadder(const SwapView& v, uint8_t step[4]);
// Text for the detail row: running "3m  Qwen3.8 27B" (no label: "3m"); READY "41.2 tok/s  first token 0.42 s" (a part
// that was not measured reads "not measured"); FAILED the reason, or "failed". Always NUL-terminated, cut to len.
void swapDetail(const SwapView& v, char* out, size_t len);
