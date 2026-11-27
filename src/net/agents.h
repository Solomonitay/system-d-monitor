// Agent grid networking (local addition, not upstream): polls agent_grid.py
// while the agents page is shown and relays taps to it.
#pragma once
#include <stdint.h>

#include "ui/agents.h"

namespace agents {

bool enabled();  // AGENTS_HOST is set in config.h
void begin(uint32_t connect_ms, uint32_t read_ms);
void setActive(bool on);                        // only polls while the page is visible
void act(const char* key, const char* action);  // queue one tap; sent by the task
void snapshot(AgentsView& v);
uint32_t generation();  // bumps on every new result

}  // namespace agents
