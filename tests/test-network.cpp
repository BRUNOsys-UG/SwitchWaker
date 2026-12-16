#include "../network_config.h"
#include <cassert>
#include <cstdio>
int main() {
  NetworkConfig c{};
  assert(validNetwork(c) && !c.sta && !c.mqtt && !c.discovery);
  c.sta=1; assert(!validNetwork(c));
  std::strcpy(c.ssid,"My Wi-Fi"); assert(validNetwork(c));
  std::strcpy(c.wifi_password,"1234567"); assert(!validNetwork(c));
  std::strcpy(c.wifi_password,"12345678"); assert(validNetwork(c));
  std::memset(c.wifi_password,'a',64); c.wifi_password[64]=0; assert(validNetwork(c));
  c.wifi_password[12]='x'; assert(!validNetwork(c)); c.wifi_password[12]='a';
  c.mqtt=1; assert(!validNetwork(c)); std::strcpy(c.broker,"192.168.1.10"); assert(validNetwork(c));
  std::strcpy(c.broker,"broker.example.local"); assert(validNetwork(c));
  std::strcpy(c.broker,"mqtt://bad"); assert(!validNetwork(c));
  std::strcpy(c.broker,"broker.local"); std::strcpy(c.hostname,"bad-host-"); assert(!validNetwork(c));
  std::strcpy(c.hostname,"switchwaker"); c.port=0; assert(!validNetwork(c)); c.port=1883;
  c.sta=0; assert(validNetwork(c)); // stored but dormant MQTT in AP mode
  std::memset(c.hostname,'x',sizeof(c.hostname)); assert(!validNetwork(c));
  for (const auto &a:kMqttActions) assert(parseMqttAction(a.id,std::strlen(a.id),false,false,true)==a.action);
  assert(parseMqttAction("wake",4,true,false,true)==NetworkAction::None);
  assert(parseMqttAction("wake",4,false,true,true)==NetworkAction::None);
  assert(parseMqttAction("wake",4,false,false,false)==NetworkAction::None);
  assert(parseMqttAction("wake\0x",6,false,false,true)==NetworkAction::None);
  assert(parseMqttAction("standby",7,false,false,true)==NetworkAction::Standby);
  using D=StationWatch::Decision; StationWatch w;
  w.start(100); assert(w.tick(30099,false)==D::None); assert(w.tick(30100,false)==D::Fallback);
  w.start(10); assert(w.tick(500,true)==D::Online); assert(w.tick(800,true)==D::None);
  assert(w.tick(900,false)==D::Lost); assert(w.tick(30899,false)==D::None); assert(w.tick(30900,false)==D::Fallback);
  w.start(0xfffffff0u); assert(w.tick(0xfffffff0u+29999u,false)==D::None); assert(w.tick(0xfffffff0u+30000u,false)==D::Fallback);
  w.start(10); assert(w.tick(20,true)==D::Online); assert(w.tick(30,false)==D::Lost); assert(w.tick(40,true)==D::Online);
  std::puts("PASS: network defaults, credential validation, MQTT command parsing, STA loss/recovery/fallback and rollover");
}
