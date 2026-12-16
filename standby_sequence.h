// SPDX-License-Identifier: GPL-3.0-only
// SwitchWaker — original project concept and development: Benedikt Hübschen (BRUNOsys).
// See NOTICE for third-party HID attribution and prior Apache-2.0 grants.
#pragma once
#include <stdint.h>

struct StandbyConfig {
  uint32_t initial_ms = 700;
  uint32_t home_ms = 1500;
  uint32_t menu_ms = 800;
  uint32_t final_ms = 700;
  uint8_t steps = 0;
  bool down = false;
};

inline bool validStandby(const StandbyConfig &c) {
  return c.initial_ms <= 10000 && c.home_ms >= 1000 && c.home_ms <= 5000 &&
         c.menu_ms >= 200 && c.menu_ms <= 10000 && c.final_ms >= 200 &&
         c.final_ms <= 5000 && c.steps <= 8;
}

enum class StandbyButton : uint8_t { None, Home, Up, Down, A };
// Payload does not include report ID. Leave all other report bytes unchanged.
inline void applyStandbyButton(uint8_t *report, StandbyButton button) {
  switch (button) {
    case StandbyButton::Home: report[3] |= 0x10; break;
    case StandbyButton::Up: report[4] |= 0x02; break;
    case StandbyButton::Down: report[4] |= 0x01; break;
    case StandbyButton::A: report[2] |= 0x08; break;
    default: break;
  }
}
