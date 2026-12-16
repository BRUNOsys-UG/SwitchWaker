// SPDX-License-Identifier: GPL-3.0-only
// SwitchWaker — original project concept and development: Benedikt Hübschen (BRUNOsys).
// See NOTICE for third-party HID attribution and prior Apache-2.0 grants.
#pragma once
#include <stdint.h>
#include "standby_sequence.h"

struct WakeConfig {
  uint32_t initial_ms = 700;
  uint32_t hold_ms = 75;
  uint32_t gap_ms = 250;
  uint32_t unlock_delay_ms = 500;
  uint8_t unlock_count = 3;
  bool initial_home = true;
};

// Called by the existing report task. Progress requires successful submission
// of reports in each phase; it is not an acknowledgement from the console.
class WakeSequence {
public:
  enum class Phase { Idle, Waiting, Press, Release, Done, Disconnecting, Failed };
  Phase phase = Phase::Idle;
  void start(const WakeConfig &cfg, uint32_t now) {
    standby = false;
    config = cfg; started = now; phase = Phase::Waiting; ready_seen = false;
    press_index = 0; submitted_once = false;
  }
  void startStandby(const StandbyConfig &cfg, uint32_t now) {
    start(WakeConfig{}, now);
    standby = true; sleep_config = cfg;
  }
  bool isStandby() const { return standby; }
  StandbyButton standbyButton() const {
    if (!standby || phase != Phase::Press) return StandbyButton::None;
    if (press_index == 0) return StandbyButton::Home;
    if (press_index <= sleep_config.steps) return sleep_config.down ? StandbyButton::Down : StandbyButton::Up;
    return StandbyButton::A;
  }
  bool busy() const { return phase != Phase::Idle && phase != Phase::Failed; }
  bool suppressReports() const { return phase == Phase::Done || phase == Phase::Disconnecting; }
  bool ownsHome() const { return phase == Phase::Waiting || phase == Phase::Press || phase == Phase::Release; }
  bool pressed() const { return !standby && phase == Phase::Press; }
  void tick(uint32_t now, bool ready) {
    if (!ownsHome()) return;
    if (now - started >= 60000) { phase = Phase::Failed; return; }
    if (!ready) {
      // Sleep can close HID immediately after the final A press. Never retry
      // the menu sequence in this case; the console state is not observable.
      if (standby && press_index == sleep_config.steps + 1 &&
          ((phase == Phase::Press && submitted_once) || phase == Phase::Release)) {
        phase = Phase::Done; return;
      }
      if (phase != Phase::Waiting) phase = Phase::Failed;
      ready_seen = false;
      return;
    }
    if (phase == Phase::Waiting) {
      if (!ready_seen) { ready_seen = true; ready_at = now; }
      if (now - ready_at >= (standby ? sleep_config.initial_ms : config.initial_ms)) enter(Phase::Press);
    }
  }
  void submitted(uint32_t now, bool ok) {
    if (!ok || (phase != Phase::Press && phase != Phase::Release)) return;
    if (!submitted_once) { submitted_once = true; phase_at = now; }
    if (standby) {
      const bool last = press_index == sleep_config.steps + 1;
      const uint32_t duration = phase == Phase::Press ? (press_index == 0 ? sleep_config.home_ms : 90) :
          (press_index == 0 ? sleep_config.menu_ms : last ? sleep_config.final_ms : 250);
      if (now - phase_at < duration) return;
      if (phase == Phase::Press) enter(Phase::Release);
      else if (last) enter(Phase::Done);
      else { ++press_index; enter(Phase::Press); }
      return;
    }
    uint32_t duration = config.hold_ms;
    if (phase == Phase::Release) {
      duration = config.gap_ms;
      if (config.initial_home && press_index == 0) duration = config.unlock_delay_ms;
    }
    if (now - phase_at < duration) return;
    if (phase == Phase::Press) enter(Phase::Release);
    else if (++press_index == config.unlock_count + (config.initial_home ? 1 : 0)) enter(Phase::Done);
    else enter(Phase::Press);
  }
private:
  WakeConfig config{};
  StandbyConfig sleep_config{};
  bool standby = false;
  uint32_t started = 0, ready_at = 0, phase_at = 0;
  uint8_t press_index = 0;
  bool ready_seen = false, submitted_once = false;
  void enter(Phase next) { phase = next; submitted_once = false; }
};
