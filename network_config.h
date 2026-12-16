// SPDX-License-Identifier: GPL-3.0-only
// SwitchWaker — original project concept and development: Benedikt Hübschen (BRUNOsys).
// See NOTICE for third-party HID attribution and prior Apache-2.0 grants.
#pragma once
#include <cstdint>
#include <cstring>
#include <cstddef>

// One versioned NVS record: Wi-Fi and MQTT settings are saved together.
struct NetworkConfig {
  uint32_t version = 1;
  uint8_t sta = 0, mqtt = 0, discovery = 0, reserved = 0;
  uint16_t port = 1883;
  char ssid[33] = {}, wifi_password[65] = {}, hostname[33] = "switchwaker";
  char broker[254] = {}, username[129] = {}, mqtt_password[129] = {};
};

template <size_t N> inline bool terminated(const char (&value)[N]) {
  return std::memchr(value, '\0', N) != nullptr;
}
inline bool hostLabel(const char *s, bool dots) {
  if (!*s) return false;
  size_t len = 0;
  for (const char *p = s; ; ++p) {
    const char c = *p;
    if (!c || (dots && c == '.')) {
      if (!len || len > 63 || p[-1] == '-') return false;
      if (!c) return true;
      len = 0;
      continue;
    }
    if (!(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') &&
        !(c >= '0' && c <= '9') && c != '-') return false;
    if (!len && c == '-') return false;
    ++len;
  }
}
inline bool validNetwork(const NetworkConfig &c) {
  if (c.version != 1 || c.sta > 1 || c.mqtt > 1 || c.discovery > 1 || !c.port ||
      !terminated(c.ssid) || !terminated(c.wifi_password) || !terminated(c.hostname) ||
      !terminated(c.broker) || !terminated(c.username) || !terminated(c.mqtt_password)) return false;
  if (!hostLabel(c.hostname, false) || (c.sta && !c.ssid[0])) return false;
  const size_t n = std::strlen(c.wifi_password);
  if (n && (n < 8 || n > 63)) {
    if (n != 64) return false;
    for (size_t i = 0; i < n; ++i) {
      char v = c.wifi_password[i];
      if (!(v >= '0' && v <= '9') && !(v >= 'A' && v <= 'F') && !(v >= 'a' && v <= 'f')) return false;
    }
  }
  return !c.mqtt || hostLabel(c.broker, true);
}

enum class NetworkAction : uint8_t { None, Wake, Home, Reconnect, Disconnect, Standby };
struct MqttAction { const char *id; const char *name; NetworkAction action; };
inline constexpr MqttAction kMqttActions[] = {
  {"wake", "Unlock", NetworkAction::Wake}, {"home", "HOME", NetworkAction::Home},
  {"standby", "Standby", NetworkAction::Standby}, {"reconnect", "Reconnect", NetworkAction::Reconnect}, {"disconnect", "Disconnect", NetworkAction::Disconnect}
};
inline NetworkAction parseMqttAction(const char *data, size_t size, bool retained, bool duplicate, bool complete) {
  if (!data || retained || duplicate || !complete) return NetworkAction::None;
  for (const auto &a : kMqttActions)
    if (size == std::strlen(a.id) && std::memcmp(data, a.id, size) == 0) return a.action;
  return NetworkAction::None;
}

class StationWatch {
public:
  enum class Decision { None, Online, Lost, Fallback };
  void start(uint32_t now) { online = false; since = now; }
  Decision tick(uint32_t now, bool connected) {
    if (connected) {
      if (!online) { online = true; return Decision::Online; }
      return Decision::None;
    }
    if (online) { online = false; since = now; return Decision::Lost; }
    return now - since >= 30000 ? Decision::Fallback : Decision::None;
  }
private:
  bool online = false;
  uint32_t since = 0;
};
