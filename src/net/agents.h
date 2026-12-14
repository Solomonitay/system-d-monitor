// Agent grid networking (local addition, not upstream): polls agent_grid.py
// (often while the agents page is shown, slowly otherwise) and relays taps to it.
#pragma once
#include <stdint.h>

#include "ui/agents.h"
#include "ui/ask.h"
#include "ui/keys.h"
#include "ui/models.h"

namespace agents {

bool enabled();  // AGENTS_HOST is set in config.h
void begin(uint32_t connect_ms, uint32_t read_ms);
void setActive(bool on);                        // the page is visible: poll at the fast rate
void setPaused(bool on);                        // display asleep: no polling unless the page is the one shown
void setKeys(bool on);  // the KEYS page is visible: poll /keys each second (the agents poll slows to every 5 s)
// Queue a keypad tap (button n, 1-based, of the page with this id); the same slot and 5 s freshness as an agent tap.
// False if an earlier tap is still waiting.
bool keyTap(const char* id, int n);
void keysSnapshot(KeysView& v);
// The MODELS page is visible: poll /models every 2 s, less every third turn, which the agents poll takes (so
// /agents is asked about every 6 s, and /models is 4 s apart then).
void setModels(bool on);
// Queue a model tap (row n, 1-based, of the list with this id; force: an F row, sent with x=1): the same slot
// and 5 s freshness as an agent tap. False if an earlier tap is still waiting.
bool modelTap(const char* id, int n, bool force);
void modelsSnapshot(ModelsView& v);  // the list; page and prompt are the caller's to set afterwards
// The quick prompts page (ASK): visible; run prompt n of the list with this id (label is shown over the answer; false if
// an earlier tap is waiting); another page of the answer (dir -1/+1); back to the list; the state as it is now.
void setAsk(bool on);
bool askTap(const char* id, int n, const char* label);
void askPage(int dir);
void askBack();
void askSnapshot(AskView& v);
// Queue one tap; sent by the task. confirmed: a risky approval that got its second tap.
// False if it was refused: an earlier tap is still waiting (the status line says so).
// preset 1..8: a launch (a=new) of that preset; 0 = the default.
bool act(const char* key, const char* action, bool confirmed = false, int preset = 0);
// Ask for page `page` of the agent's full text (flag M): the view's text shows LOADING until it arrives, and
// the page is kept only if it is still the one wanted. A tap in the queue always goes first.
void wantText(const char* key, int page);
void dropText();  // the agent was left or its key changed: forget the page
void note(const char* s);  // show s as a tap result on the status line
// Which agents the poll asks for (filter AGENTS_*, page offset); polls again at once.
void setQuery(uint8_t filter, int offset);
void snapshot(AgentsView& v);
uint32_t generation();  // bumps on every new result
uint32_t alerts();      // bumps when a poll finds more agents needing the user than the one before
bool proven();          // a bridge reply passed the MAC check since boot

}  // namespace agents
