// Agent grid networking (local addition, not upstream): polls agent_grid.py
// (often while the agents page is shown, slowly otherwise) and relays taps to it.
#pragma once
#include <stdint.h>

#include "ui/agents.h"

namespace agents {

bool enabled();  // AGENTS_HOST is set in config.h
void begin(uint32_t connect_ms, uint32_t read_ms);
void setActive(bool on);                        // the page is visible: poll at the fast rate
void setPaused(bool on);                        // display asleep: no polling unless the page is the one shown
// Queue one tap; sent by the task. confirmed: a risky approval that got its second tap.
void act(const char* key, const char* action, bool confirmed = false);
void snapshot(AgentsView& v);
uint32_t generation();  // bumps on every new result
uint32_t alerts();      // bumps when a poll finds more agents needing the user than the one before

}  // namespace agents
