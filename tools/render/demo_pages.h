// SPDX-License-Identifier: MIT
// Demo data for the host renderers (tools/render/render_screen.cpp, tools/tile/render_tile.cpp): the
// same agents, models, prompts and keypads on the classic and the tiled screens.
#pragma once
#include <cstdio>
#include <cstring>

#include "ui/agents.h"
#include "ui/ask.h"
#include "ui/keys.h"
#include "ui/models.h"
#include "ui/view.h"

namespace demo {

// The view as the Deriver leaves it during a planned stop: no live numbers, the history ends in a gap.
inline View pausedView(const View& was) {
  View v;
  std::memcpy(v.clock, was.clock, sizeof v.clock);
  std::memcpy(v.server, was.server, sizeof v.server);
  std::memcpy(v.server_ip, was.server_ip, sizeof v.server_ip);
  std::memcpy(v.engine, was.engine, sizeof v.engine);
  std::memcpy(v.model, was.model, sizeof v.model);
  v.wifi_bars = was.wifi_bars;
  v.server_index = was.server_index;
  v.server_count = was.server_count;
  v.pp_per_request = was.pp_per_request;
  v.health = was.health;  // nv-monitor keeps answering: the job's GPU shows
  for (int i = 0; i < RING_LEN; i++) {
    const bool gap = i >= RING_LEN - 20;
    v.tg_hist[i] = gap ? NAN : was.tg_hist[i];
    v.pp_hist[i] = gap ? NAN : was.pp_hist[i];
    v.kv_hist[i] = gap ? NAN : was.kv_hist[i];
  }
  v.state = ServerState::PAUSED;
  std::snprintf(v.status, sizeof v.status, "hold \xC2\xB7 retry 9s");
  return v;
}

// A /text-format answer of the "Summarize" prompt: the meta line parseAskResult
// wants (page 0 of 2), then 9 marker lines of plausible summary text.
inline const char* ASK_ANSWER_BODY =
    "#|pages=2|p=0|w=46|h=11\n"
    " Short note, three key points below.\n"
    "\n"
    "- The model read the whole prompt\n"
    "- It picked out the main idea\n"
    "- Three bullets, nothing missed\n"
    "\n"
    "That is the summary of your prompt.\n";

inline AgentsView demoAgents() {
  AgentsView v;
  parseAgents(
      "#3|total=6|need=2|health=\n"
      "aaaa1111|B|claude|spark-ops|X|185|||Clean build cache before deploy|rm -rf /srv/vllm/cache && systemctl restart vllm\n"
      "bbbb2222|Q|pi|eval-run||45|Run full;Smoke only;Cancel||ctx 28% 41 turns|Eval suite ready for Qwen4-35B-A3B. Which tier should run?\n"
      "cccc3333|W|codex|router-fix||240||ctx 41% 62 turns 18k out|Fix SSE streaming|Patching token flush loop in proxy.py\n"
      "dddd4444|W|hermes|bench-gpu|P|95||ctx 19% 14 turns|Run TG/PP sweep|Sweeping batch sizes 1..4 on Spark\n"
      "eeee5555|D|opencode|docs-sync||1800|||Update API notes|Updated README and changelog\n"
      "ffff6666|D|cursor|lint-pass|P|3600|||Run clang-tidy|All checks passed\n",
      v);
  v.status[0] = '\0';
  v.quiet = true;
  return v;
}

inline ModelsView demoModels(int page = 0, bool armed = false, const char* swap = nullptr, const char* state = nullptr) {
  ModelsView v;
  parseModelsPage(
      "#M1|id=0123abcd|state=serving Qwen4-35B-A3B\n"
      "1|Qwen4-35B-A3B|serving||chat - 4 streams, 1M ctx\n"
      "2|Qwen3.8-27B|ready|CF|chat - stops Qwen4-35B-A3B\n"
      "3|Nemotron 3.5 Bolt|ready|CF|chat - stops Qwen4-35B-A3B\n"
      "4|Qwen3.8-Flash-Next 176B|absent||chat - not downloaded\n"
      "5|gpt-oss:20b|idle|C|ollama 13 GB\n"
      "6|gemma4:27b|loaded|C|ollama 17 GB - tap: unload\n"
      "7|bge-m3|off||embed\n",
      v);
  const AgentsView av = demoAgents();
  modelsSetAgents(v, av, true);
  v.page = page;
  if (swap) parseSwap(swap, v.swap);
  if (state) snprintf(v.state, sizeof v.state, "%s", state);
  if (armed) {
    v.armed = 1;
    v.prompt = true;
    snprintf(v.status, sizeof v.status, "FORCE: agents working - tap again");
  }
  return v;
}

// The quick prompts page in one of its modes: "list", "wait", "failed", "answer".
inline void demoAsk(AskView& v, const char* mode) {
  parseKeys("#K1|app=QUICK PROMPTS|id=0123abcd|info=\n1|Summarize|\n2|Explain|\n3|Fix text|C\n"
            "4|Translate|\n5|Shorten|\n",
            v.list);
  if (!strcmp(mode, "wait")) {
    v.mode = AskView::WAIT;
    snprintf(v.label, sizeof v.label, "Summarize");
  } else if (!strcmp(mode, "failed")) {
    v.mode = AskView::FAILED;
    snprintf(v.label, sizeof v.label, "Summarize");
    snprintf(v.err, sizeof v.err, "model loading");
  } else if (!strcmp(mode, "answer")) {
    v.mode = AskView::ANSWER;
    snprintf(v.label, sizeof v.label, "Summarize");
    parseAskResult(ASK_ANSWER_BODY, 0, v.ans);
  }
}

// A keypad: "keys" (an editor), "keys-agent" (the bridge's NEEDS YOU page), "keys-model" (MODEL LOADING).
inline void demoKeys(KeysView& v, const char* which) {
  static const char* const BODY[] = {
      "#K1|app=Visual Studio Code|id=00000001|info=\n1|Palette|\n2|Open File|\n3|Terminal|\n4|Sidebar|\n5|Find All|\n6|Git|\n"
      "7|Go Def|\n8|Rename|\n9|Comment|\n10|Format|\n11|Save All|C\n12|Close Tab|C\n",
      "#K1|app=!NEEDS YOU|id=00000002|info=2 agents waiting\n1|Orca|\n2|Terminal|\n3|Mute|\n",
      "#K1|app=!MODEL LOADING|id=00000003|info=qwen4\n1|Orca|\n2|Terminal|\n3|Mute|\n"};
  parseKeys(BODY[!strcmp(which, "keys-agent") ? 1 : !strcmp(which, "keys-model") ? 2 : 0], v);
}

// The models page for a classic scenario name (models, models-armed, models-p2, swap-loading, swap-ready, swap-failed).
inline ModelsView demoModelsFor(const char* name) {
  if (!strcmp(name, "models-armed")) return demoModels(0, true);
  if (!strcmp(name, "models-p2")) return demoModels(1, false);
  if (!strcmp(name, "swap-loading"))
    return demoModels(0, false, "#W1|phase=loading|label=Qwen3.8-27B|min=3|ttft=|tps=|why=\n", "switching Qwen3.8-27B 3m loading-weights");
  if (!strcmp(name, "swap-ready"))
    return demoModels(0, false, "#W1|phase=ready|label=Qwen3.8-27B|min=4|ttft=420|tps=412|why=\n", "serving Qwen3.8-27B");
  if (!strcmp(name, "swap-failed"))
    return demoModels(0, false, "#W1|phase=failed|label=Qwen3.8-27B|min=1|ttft=|tps=|why=spark-qwen: could not start 27b\n",
                      "failed: could not start 27b");
  return demoModels(0, false);
}

}  // namespace demo
