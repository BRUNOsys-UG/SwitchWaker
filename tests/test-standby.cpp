#include "../wake_sequence.h"
#include <cassert>
#include <cstdio>
#include <vector>
using P = WakeSequence::Phase;
using B = StandbyButton;
static void fullSequence(uint8_t steps, bool down, uint32_t base) {
  StandbyConfig c; c.steps = steps; c.down = down;
  WakeSequence s; s.startStandby(c, base);
  std::vector<B> buttons; std::vector<uint32_t> starts, releases;
  B previous = B::None;
  for (uint32_t t = 0; t < 18000 && s.phase != P::Done; t += 15) {
    s.tick(base + t, t >= 1000);
    B button = s.standbyButton();
    assert(!s.pressed()); // Never also send wake HOME.
    if (button != previous) {
      if (button != B::None) { buttons.push_back(button); starts.push_back(t); }
      else releases.push_back(t);
      previous = button;
    }
    if (t >= 1000) s.submitted(base + t, true);
  }
  assert(s.phase == P::Done && s.suppressReports());
  assert(buttons.size() == static_cast<size_t>(steps) + 2 && releases.size() == buttons.size());
  assert(buttons.front() == B::Home && buttons.back() == B::A);
  assert(starts.front() >= 1700 && releases[0] - starts[0] >= c.home_ms);
  assert(starts[1] - releases[0] >= c.menu_ms);
  for (size_t i = 1; i + 1 < buttons.size(); ++i) {
    assert(buttons[i] == (down ? B::Down : B::Up));
    assert(releases[i] - starts[i] >= 90 && starts[i+1] - releases[i] >= 250);
  }
  assert(releases.back() - starts.back() >= 90);
  s.tick(base + 19000, false); assert(s.phase == P::Done);
  s.start(WakeConfig{}, base); assert(!s.isStandby() && s.standbyButton() == B::None);
}
static void reachA(WakeSequence &s) {
  StandbyConfig c; c.initial_ms = 0;
  s.startStandby(c, 0); s.tick(0,true);
  s.submitted(0,true); s.submitted(1500,true);
  s.submitted(1515,true); s.submitted(2315,true);
  assert(s.standbyButton() == B::A);
}
int main() {
  for (bool down : {false,true}) for (uint8_t steps : {0,1,8}) fullSequence(steps,down,0);
  fullSequence(3,true,UINT32_MAX-400);
  StandbyConfig c; assert(validStandby(c)); c.steps=9; assert(!validStandby(c)); c.steps=0;c.home_ms=999;assert(!validStandby(c));
  for (B b : {B::None,B::Home,B::Up,B::Down,B::A}) {
    uint8_t r[48]={0x12,0x8e,0,0,0,0,8,0x80,0,8,0x80,0x80};
    applyStandbyButton(r,b);
    assert(r[2]==(b==B::A?8:0)); assert(r[3]==(b==B::Home?16:0));
    assert(r[4]==(b==B::Up?2:b==B::Down?1:0));
    assert(r[0]==0x12 && r[1]==0x8e && r[6]==8 && r[11]==0x80);
  }
  WakeSequence s; reachA(s); s.submitted(2330,false); s.tick(2340,false); assert(s.phase==P::Failed);
  reachA(s); s.submitted(2330,true); s.tick(2340,false); assert(s.phase==P::Done);
  reachA(s); s.submitted(2330,true); s.submitted(2420,true); s.tick(2430,false); assert(s.phase==P::Done);
  c=StandbyConfig{}; c.initial_ms=0;s.startStandby(c,0);s.tick(0,true);s.submitted(0,true);s.tick(50,false);assert(s.phase==P::Failed);
  s.startStandby(c,0);s.tick(60000,false);assert(s.phase==P::Failed);
  s.startStandby(c,0);s.tick(0,true);s.submitted(0,false);s.submitted(1500,false);assert(s.standbyButton()==B::Home);
  std::puts("PASS: standby menu timing, all button masks, navigation directions, rollover, send errors, connection loss before/after final A, timeout and wake isolation");
}
