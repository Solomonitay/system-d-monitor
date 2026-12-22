// SPDX-License-Identifier: MIT
#pragma once
#include "tile/canvas.h"
#include "ui/agents.h"
#include "ui/ask.h"
#include "ui/keys.h"
#include "ui/models.h"
#include "ui/pages.h"

// Touch → action on the tiled pages. Each returns the same result as the classic page's hit test
// (ui/agents.h, keys.h, ask.h, models.h, pages.h), so main.cpp's two-tap confirmation, guards and
// network calls serve both interfaces unchanged. Taps on the status bar or the launcher never get
// here (Ui::tap handles them). The tiled pages have no NAV zone: pages change by swipe, the launcher
// or the home button. Arduino-free.
namespace tile {

AgentsHit agentsHit(int x, int y, const AgentsView& v, int sel);
AgentsHit agentsPresetHit(int x, int y, const AgentsView& v);
KeysHit keysHit(int x, int y, const KeysView& v);
AskHit askHit(int x, int y, const AskView& v);
ModelsHit modelsHit(int x, int y, const ModelsView& v);
pages::SettingsHit settingsHit(int x, int y, const pages::Settings& s);

// Layout shared by drawing and hit-testing (exposed for the tests).
constexpr int AGENT_COLS = 4, AGENT_ROWS = 4;
static_assert(AGENT_COLS * AGENT_ROWS == AGENT_TILES, "one tile per agent the bridge sends a page of");
Rect agentTile(int i);
constexpr Rect AGENT_BACK{8, 40, 56, 52};  // the detail and preset pages: ‹ back, top-left

}  // namespace tile
