// Over-the-air update helpers (local addition). Arduino-free so the host tests cover them.
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "gfx/grid.h"
#include "gfx/theme.h"

// OTA is on only with a password set and Wi-Fi up; an empty password disables it completely. Not during an OTA
// trial boot either: the update would be written over the other slot, the previous image the rollback needs.
inline bool otaShouldRun(const char* password, bool wifi_up, bool trial) {
  return password && password[0] && wifi_up && !trial;
}

// "UPDATING  42%"; the percentage is clamped to 0-100, and an unknown total reads 0%.
inline void otaProgressText(unsigned done, unsigned total, char* out, size_t len) {
  const unsigned pct = total == 0 ? 0 : done >= total ? 100 : (unsigned)((unsigned long long)done * 100 / total);
  snprintf(out, len, "UPDATING  %u%%", pct);
}

// Index = ArduinoOTA's ota_error_t (auth, begin, connect, receive, end); main.cpp static_asserts it.
inline void otaErrorText(int code, char* out, size_t len) {
  static const char* const WHY[] = {"auth", "begin", "connect", "receive", "end"};
  snprintf(out, len, "update failed: %s", code >= 0 && code < 5 ? WHY[code] : "error");
}

// Full-screen message in 2x letters, centred (13-23 characters fit the 48 columns).
inline void otaDraw(Grid& g, const char* text, bool error) {
  g.clear();
  g.big((GRID_COLS - 2 * (int)strlen(text)) / 2, GRID_ROWS / 2 - 1, text, error ? theme::STATE_BAD : theme::TITLE);
}

// What an ArduinoOTA error does. A bad password or a failed invite errors before onStart ever ran, so nothing
// was changed: the screen, touch and the agents task must stay exactly as they were. Only a started update
// shows the error page and undoes what start changed; a screen that was asleep goes back to sleep after it.
struct OtaAfterError {
  bool show;         // draw the error page and restore what the start changed
  bool sleep_again;  // ... then put the screen back to sleep when the page times out
};
inline OtaAfterError otaAfterError(bool started, bool asleep_before) { return {started, started && asleep_before}; }

// First boot after an OTA (the bootloader marked the image pending): it must reach the network within
// OTA_TRIAL_MS or the previous image comes back. Not pending (USB-flashed or already confirmed): nothing to do.
// By design a LAN or Spark outage longer than that right after an OTA reverts a good image too.
enum class OtaTrial { NONE, WAIT, CONFIRM, ROLLBACK };
constexpr uint32_t OTA_TRIAL_MS = 10 * 60 * 1000;
inline OtaTrial otaTrialStep(bool pending, bool proven, uint32_t ms_since_boot) {
  if (!pending) return OtaTrial::NONE;
  if (proven) return OtaTrial::CONFIRM;
  return ms_since_boot < OTA_TRIAL_MS ? OtaTrial::WAIT : OtaTrial::ROLLBACK;
}
