#include "../wake_sequence.h"
#include <cassert>
#include <cstdio>
#include <vector>
using Phase = WakeSequence::Phase;

static void runSequence(bool initial, uint8_t count, uint32_t base) {
  WakeConfig cfg{};
  cfg.initial_ms = 700; cfg.hold_ms = 75; cfg.gap_ms = 250;
  cfg.unlock_delay_ms = 500; cfg.unlock_count = count; cfg.initial_home = initial;
  WakeSequence seq;
  seq.start(cfg, base);
  std::vector<uint32_t> presses, releases;
  bool was_pressed = false;
  for (uint32_t t=0; t<10000; t+=15) {
    seq.tick(base+t, t>=300);
    bool pressed = seq.pressed();
    if (pressed && !was_pressed) presses.push_back(t);
    if (!pressed && was_pressed) releases.push_back(t);
    was_pressed = pressed;
    if (seq.phase==Phase::Done) break;
    if (seq.phase==Phase::Press || seq.phase==Phase::Release) seq.submitted(base+t, true);
  }
  assert(seq.phase==Phase::Done);
  assert(seq.suppressReports());
  assert(presses.size()==static_cast<size_t>(count)+(initial?1u:0u));
  assert(presses.size()==releases.size());
  assert(presses[0]>=1000);
  for (size_t i=0;i<presses.size();++i) {
    assert(releases[i]-presses[i]>=75);
    if(i>0) assert(presses[i]-releases[i-1]>=(initial&&i==1?500u:250u));
  }
  seq.tick(base+12000,true);
  assert(seq.phase==Phase::Done);
}
int main() {
  for(bool initial:{false,true}) for(uint8_t count:{1,3}) runSequence(initial,count,0);
  runSequence(true,3,UINT32_MAX-400);
  WakeConfig cfg{}; cfg.initial_ms=0;
  WakeSequence seq;
  seq.start(cfg,0); seq.tick(1,true);
  assert(seq.phase==Phase::Press);
  for(uint32_t t=1;t<1000;t+=15) seq.submitted(t,false);
  assert(seq.phase==Phase::Press);
  seq.submitted(1000,true); seq.submitted(1075,true);
  assert(seq.phase==Phase::Release);
  seq.tick(1080,false); assert(seq.phase==Phase::Failed);
  seq.start(cfg,100); seq.tick(60100,false); assert(seq.phase==Phase::Failed);
  seq.start(cfg,0); seq.tick(1,false); assert(seq.phase==Phase::Waiting);
  seq.tick(2,true); assert(seq.phase==Phase::Press);
  std::puts("PASS: four wake configurations, rollover, send failure, connection loss, timeout, and no repeat after completion");
}
