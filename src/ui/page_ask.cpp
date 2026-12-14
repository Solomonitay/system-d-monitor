// Quick prompts page (local addition, not upstream). See ask.h.
#include "ask.h"

#include <stdio.h>
#include <string.h>

namespace {
// Same layout as an agent's detail page: text rows 2-12, pager 13-14, status 17, BACK 18-19.
constexpr int TEXT_ROW = 2, PAGER_ROW = 13, STATUS_ROW = 17, BACK_ROW = 18, THIRD = GRID_COLS / 3;
}  // namespace

AskRes parseAskResult(const char* body, int page, AgentText& t) {
  if (strcmp(body, "#|wait\n") == 0 || strcmp(body, "#|wait") == 0) return AskRes::WAIT;
  return parseText(body, page, t) ? AskRes::TEXT : AskRes::BAD;
}

bool askTimedOut(uint32_t started_ms, uint32_t now_ms) { return now_ms - started_ms > ASK_WAIT_MS; }

AskHit askHit(int x, int y, const AskView& v) {
  if (v.mode == AskView::LIST) {
    const KeysHit h = keysHit(x, y, v.list);
    return {h.kind == KeysHit::NAV ? AskHit::NAV : h.kind == KeysHit::KEY ? AskHit::KEY : AskHit::NONE, h.index};
  }
  const int row = y / 24, col = x / 10;
  if (row >= BACK_ROW) return {AskHit::BACK, -1};
  if (v.mode == AskView::ANSWER && v.ans.pages > 1 && row >= PAGER_ROW && row < PAGER_ROW + 2 && col / THIRD != 1)
    return {AskHit::PAGE, col / THIRD - 1};
  return {AskHit::NONE, -1};
}

void pages::ask(Grid& g, const AskView& v, const char* clock) {
  if (v.mode == AskView::LIST) return pages::keys(g, v.list, clock);
  g.clear();
  g.text(1, 0, v.label, theme::TITLE, ATTR_BOLD, GRID_COLS - 22);
  g.textRight(GRID_COLS - 1, 0, clock, theme::DIM);
  if (v.mode == AskView::WAIT) {
    g.text(1, TEXT_ROW, "thinking...", theme::DIM);
  } else if (v.mode == AskView::FAILED) {
    g.text(1, TEXT_ROW, v.err, theme::STATE_BAD, ATTR_BOLD);
  } else {
    for (int i = 0; i < v.ans.n; i++) g.text(1, TEXT_ROW + i, v.ans.line[i], theme::VALUE);
    if (v.ans.pages > 1) {
      char label[32];
      snprintf(label, sizeof label, "page %d/%d", v.ans.page + 1, v.ans.pages);
      g.big(THIRD / 2 - 1, PAGER_ROW, "<", v.ans.page > 0 ? theme::TITLE : theme::DIM);
      g.text(GRID_COLS / 2 - (int)strlen(label) / 2, PAGER_ROW, label, theme::TITLE, ATTR_BOLD);
      g.big(GRID_COLS - THIRD / 2 - 1, PAGER_ROW, ">", v.ans.page + 1 < v.ans.pages ? theme::TITLE : theme::DIM);
    }
  }
  g.text(1, STATUS_ROW, v.list.status, theme::DIM, ATTR_NONE, GRID_COLS - 1);
  g.text(GRID_COLS / 2 - 3, BACK_ROW + 1, "< BACK", theme::BG, ATTR_BOLD);
  for (int r = BACK_ROW; r < GRID_ROWS; r++) g.shade(1, r, GRID_COLS - 2, theme::DIM);
}
