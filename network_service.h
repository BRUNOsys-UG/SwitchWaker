// SPDX-License-Identifier: GPL-3.0-only
// SwitchWaker — original project concept and development: Benedikt Hübschen (BRUNOsys).
// See NOTICE for third-party HID attribution and prior Apache-2.0 grants.
#pragma once
#include <atomic>
#include <ESPmDNS.h>
#include "mqtt_client.h"
#include "freertos/queue.h"
#include "network_config.h"

// This module is included after the existing controller and reset handlers.
// Only the Arduino loop invokes controller actions. MQTT events queue requests.
static NetworkConfig g_network, g_network_pending;
static StationWatch g_station_watch;
static bool g_sta_running = false, g_mdns_running = false, g_network_fallback = false;
static bool g_apply_network = false, g_network_reset_notified = false, g_network_reboot = false;
static uint32_t g_apply_at = 0, g_mqtt_retry = 0, g_status_at = 0;
static esp_mqtt_client_handle_t g_mqtt = nullptr;
static QueueHandle_t g_mqtt_queue = nullptr;
static std::atomic<bool> g_mqtt_online{false}, g_mqtt_announce{false};
static String g_device_id, g_topic, g_command_topic, g_availability_topic, g_last_status;

static bool staOnline() { return g_sta_running && WiFi.status() == WL_CONNECTED; }
static const char *networkMode() { return g_ap_mode ? (g_network_fallback ? "ap-fallback" : "ap") : (staOnline() ? "sta" : (g_sta_running ? "sta-connecting" : "offline")); }
static String networkIp() { return g_ap_mode ? WiFi.softAPIP().toString() : (staOnline() ? WiFi.localIP().toString() : String("0.0.0.0")); }
static String escapeHtml(const char *value) {
  String s(value); s.replace("&", "&amp;"); s.replace("<", "&lt;"); s.replace(">", "&gt;"); s.replace("\"", "&quot;"); s.replace("'", "&#39;"); return s;
}
static String networkStatusJson() {
  String s = String(",\"networkConfigured\":\"") + (g_network.sta ? "sta" : "ap") + "\",\"mqttEnabled\":" + (g_network.mqtt ? "true" : "false") +
    ",\"mqttConnected\":" + (g_mqtt_online.load() ? "true" : "false") + ",\"haDiscovery\":" + (g_network.discovery ? "true" : "false") + ",\"mqttTopic\":\"" + g_topic + "\"";
  return s;
}
static String networkHtml() {
  String s = "<details class='panel' id='network-panel'><summary>Network &amp; MQTT</summary><p id='network-status' class='network-summary hint'>Loading network status...</p><p class='hint'>Use a trusted, isolated LAN. HTTP and MQTT are unencrypted, the portal has no authentication and the setup Wi-Fi password is public. Do not expose them to the internet.</p><form method='post' action='/network' data-success='Network settings saved.'>";
  s += String("<label>Wi-Fi mode<select name='mode'><option value='ap'") + (!g_network.sta ? " selected" : "") + ">Access Point</option><option value='sta'" + (g_network.sta ? " selected" : "") + ">Station</option></select></label>";
  s += "<div id='sta-fields'>";
  s += String("<label>SSID<input name='ssid' maxlength='32' value=\"") + escapeHtml(g_network.ssid) + "\"></label>";
  s += "<label>Wi-Fi password<input type='password' name='wifi_password' maxlength='64' autocomplete='new-password'></label><label>Clear saved Wi-Fi password<input type='checkbox' name='clear_wifi'></label>";
  s += String("<label>Hostname (.local)<input name='hostname' required maxlength='32' value=\"") + escapeHtml(g_network.hostname) + "\"></label>";
  s += "</div>";
  s += String("<h3>MQTT (optional)</h3><label>Enable MQTT<input type='checkbox' name='mqtt'") + (g_network.mqtt ? " checked" : "") + "></label>";
  s += "<div id='mqtt-fields'>";
  s += String("<label>Broker (IPv4 or DNS name)<input name='broker' maxlength='253' value=\"") + escapeHtml(g_network.broker) + "\"></label>";
  s += numberField("Port", "port", g_network.port, 1, 65535);
  s += String("<label>Username<input name='username' maxlength='128' value=\"") + escapeHtml(g_network.username) + "\"></label>";
  s += "<label>MQTT password<input type='password' name='mqtt_password' maxlength='128' autocomplete='new-password'></label><label>Clear saved MQTT password<input type='checkbox' name='clear_mqtt'></label>";
  s += String("<label>Home Assistant discovery<input type='checkbox' name='discovery'") + (g_network.discovery ? " checked" : "") + "></label>";
  s += String("<details class='diagnostics'><summary>MQTT connection details</summary><p>Topic: <code>") + g_topic + "</code><br>MQTT requires a connected home Wi-Fi network. Do not publish retained commands.</p></details></div>";
  s += "<p class='hint'>Leave password fields blank to keep saved passwords.</p><button class='save'>Save network settings</button></form><p class='hint'>Wi-Fi changes restart SwitchWaker. If the connection fails, its setup Wi-Fi returns after 30 seconds.</p></details>";
  return s;
}

template <size_t N> static bool formText(const char *key, char (&target)[N], bool preserveEmpty = false) {
  if (!g_server.hasArg(key)) return false;
  const String value = g_server.arg(key);
  if (value.length() >= N || std::strlen(value.c_str()) != value.length()) return false;
  if (preserveEmpty && value.isEmpty()) return true;
  memset(target, 0, N); memcpy(target, value.c_str(), value.length()); return true;
}
static bool mqttPublish(const String &topic, const char *payload, bool retain);
static void publishDiscovery(bool enable);
static void handleNetworkSettings() {
  if (resetPending() || wakeBusy() || g_apply_network) { g_server.send(409, "text/plain", "Controller or network operation active; retry shortly"); return; }
  NetworkConfig c = g_network;
  const String mode = g_server.arg("mode");
  uint32_t port = 0;
  if ((mode != "ap" && mode != "sta") || !readSetting("port", 1, 65535, port) ||
      !formText("ssid", c.ssid) || !formText("hostname", c.hostname) || !formText("broker", c.broker) ||
      !formText("username", c.username) || !formText("wifi_password", c.wifi_password, true) || !formText("mqtt_password", c.mqtt_password, true)) {
    g_server.send(400, "text/plain", "Invalid or missing network settings"); return;
  }
  if (g_server.hasArg("clear_wifi")) memset(c.wifi_password, 0, sizeof(c.wifi_password));
  if (g_server.hasArg("clear_mqtt")) memset(c.mqtt_password, 0, sizeof(c.mqtt_password));
  c.sta = mode == "sta"; c.mqtt = g_server.hasArg("mqtt"); c.discovery = g_server.hasArg("discovery"); c.port = static_cast<uint16_t>(port);
  if (!validNetwork(c)) { g_server.send(400, "text/plain", "Invalid SSID, hostname, WPA password or broker address"); return; }
  if (g_prefs.putBytes("net_config", &c, sizeof(c)) != sizeof(c)) { g_server.send(500, "text/plain", "Network settings could not be saved"); return; }
  // Remove retained discovery from the old broker when possible, before replacing
  // the connection. Keep the old configuration immutable until its task stops.
  if (g_mqtt_online.load()) {
    const bool brokerChanged = strcmp(c.broker, g_network.broker) || c.port != g_network.port;
    if (g_network.discovery && (!c.discovery || !c.mqtt || !c.sta || brokerChanged)) publishDiscovery(false);
    mqttPublish(g_availability_topic, "offline", true);
  }
  g_network_reboot = g_network.sta != c.sta || strcmp(g_network.ssid, c.ssid) || strcmp(g_network.wifi_password, c.wifi_password) || strcmp(g_network.hostname, c.hostname) || g_network_fallback || (!g_ap_mode && !g_sta_running);
  g_network_pending = c; g_apply_network = true; g_apply_at = millis();
  const String url = c.sta ? String("http://") + c.hostname + ".local/" : String("http://192.168.4.1/");
  const char *message = g_network_reboot ? (c.sta ? "Settings saved. Restarting. Join your home Wi-Fi and open SwitchWaker again. Use its DHCP address if the hostname does not resolve. If it cannot connect, the setup Wi-Fi returns after 30 seconds at 192.168.4.1." : "Settings saved. Restarting. Join the SwitchWaker setup Wi-Fi again.") : "Network settings saved.";
  if (g_server.hasArg("_ui")) {
    String response = String("{\"restart\":") + (g_network_reboot ? "true" : "false") + ",\"message\":\"" + message + "\",\"url\":\"" + url + "\"}";
    g_server.send(200, "application/json", response);
  } else {
    String page = kPortalHead;
    page += String("<section class='result-page'><h2>Settings saved</h2><p>") + message + "</p><a href='" + (g_network_reboot ? url : String("/")) + "'>Open SwitchWaker</a></section></main></body></html>";
    g_server.send(200, "text/html; charset=utf-8", page);
  }
}

static bool mqttPublish(const String &topic, const char *payload, bool retain) {
  if (!g_mqtt || !g_mqtt_online.load()) return false;
  return esp_mqtt_client_enqueue(g_mqtt, topic.c_str(), payload, 0, 1, retain, true) >= 0;
}
static void publishDiscovery(bool enable) {
  for (const auto &a : kMqttActions) {
    const String key = g_device_id + "_" + a.id;
    const String topic = String("homeassistant/button/") + key + "/config";
    if (!enable) { mqttPublish(topic, "", true); continue; }
    String data = String("{\"name\":\"") + a.name + "\",\"unique_id\":\"" + key +
        "\",\"command_topic\":\"" + g_command_topic + "\",\"payload_press\":\"" + a.id + "\",\"qos\":0,\"retain\":false,\"availability_topic\":\"" + g_availability_topic +
        "\",\"device\":{\"identifiers\":[\"" + g_device_id + "\"],\"name\":\"SwitchWaker\",\"manufacturer\":\"BRUNOsys\",\"model\":\"SwitchWaker\"}}";
    mqttPublish(topic, data.c_str(), true);
  }
}
static bool matchesTopic(const esp_mqtt_event_t &e, const char *topic) {
  return e.topic && e.topic_len >= 0 && static_cast<size_t>(e.topic_len) == strlen(topic) && memcmp(e.topic, topic, e.topic_len) == 0;
}
static void mqttEvent(void *, esp_event_base_t, int32_t id, void *eventData) {
  auto *e = static_cast<esp_mqtt_event_handle_t>(eventData);
  if (id == MQTT_EVENT_CONNECTED) {
    esp_mqtt_client_subscribe(e->client, g_command_topic.c_str(), 0);
    if (g_network.discovery) esp_mqtt_client_subscribe(e->client, "homeassistant/status", 0);
    g_mqtt_online.store(true); g_mqtt_announce.store(true);
  } else if (id == MQTT_EVENT_DISCONNECTED) {
    g_mqtt_online.store(false); g_mqtt_announce.store(false);
    if (g_mqtt_queue) xQueueReset(g_mqtt_queue);
  } else if (id == MQTT_EVENT_DATA) {
    const bool complete = e->current_data_offset == 0 && e->data_len == e->total_data_len && e->data_len >= 0;
    if (complete && matchesTopic(*e, "homeassistant/status") && e->data && e->data_len == 6 && memcmp(e->data, "online", 6) == 0) g_mqtt_announce.store(true);
    if (!matchesTopic(*e, g_command_topic.c_str())) return;
    const auto action = parseMqttAction(e->data, complete ? static_cast<size_t>(e->data_len) : 0, e->retain, e->dup, complete);
    if (action != NetworkAction::None && g_mqtt_queue && xQueueSend(g_mqtt_queue, &action, 0) != pdTRUE) Serial.println("MQTT command dropped: queue full");
  }
}
static void startMqtt() {
  if (g_mqtt || !g_network.mqtt || !staOnline()) return;
  if (!g_mqtt_queue) g_mqtt_queue = xQueueCreate(4, sizeof(NetworkAction));
  if (!g_mqtt_queue) return;
  esp_mqtt_client_config_t c = {};
  c.broker.address.hostname = g_network.broker; c.broker.address.port = g_network.port; c.broker.address.transport = MQTT_TRANSPORT_OVER_TCP;
  c.credentials.client_id = g_device_id.c_str();
  c.credentials.username = g_network.username[0] ? g_network.username : nullptr;
  c.credentials.authentication.password = g_network.mqtt_password[0] ? g_network.mqtt_password : nullptr;
  c.session.keepalive = 20; c.session.last_will.topic = g_availability_topic.c_str(); c.session.last_will.msg = "offline"; c.session.last_will.qos = 1; c.session.last_will.retain = true;
  c.network.timeout_ms = 3000; c.network.reconnect_timeout_ms = 5000;
  g_mqtt = esp_mqtt_client_init(&c);
  if (!g_mqtt) { Serial.println("MQTT initialization failed"); return; }
  if (esp_mqtt_client_register_event(g_mqtt, MQTT_EVENT_ANY, mqttEvent, nullptr) != ESP_OK || esp_mqtt_client_start(g_mqtt) != ESP_OK) {
    esp_mqtt_client_destroy(g_mqtt); g_mqtt = nullptr; Serial.println("MQTT start failed");
  }
}
static void stopMqtt() {
  if (g_mqtt) { esp_mqtt_client_destroy(g_mqtt); g_mqtt = nullptr; }
  g_mqtt_online.store(false); g_mqtt_announce.store(false); g_last_status = "";
  if (g_mqtt_queue) xQueueReset(g_mqtt_queue);
}
static const char *executeNetworkAction(NetworkAction action) {
  if (!g_hid_ready || resetPending() || wakeBusy() || !g_host_valid) return "busy-or-unpaired";
  if (action == NetworkAction::Disconnect) {
    parkRadio();
    const auto scan = esp_bt_gap_set_scan_mode(ESP_BT_NON_CONNECTABLE, ESP_BT_NON_DISCOVERABLE);
    const bool connected = controllerSnapshot().connected || (g_hid_dev && esp_hidd_dev_connected(g_hid_dev));
    const auto result = connected ? esp_bt_hid_device_disconnect() : ESP_OK;
    return scan == ESP_OK && result == ESP_OK ? "accepted" : "disconnect-request-failed";
  }
  if (action == NetworkAction::None) return "unknown-command";
  if (!openRadio()) return "radio-failed";
  switch (action) {
    case NetworkAction::Wake: startWake(true); break;
    case NetworkAction::Standby: startStandby(); break;
    case NetworkAction::Reconnect: armReconnect(true); break;
    case NetworkAction::Home: if (!queueHomePress()) return "home-not-queued"; if (!controllerSnapshot().connected) armReconnect(true); break;
    default: return "unknown-command";
  }
  return "accepted";
}
static void handleDisconnect() {
  const char *result = executeNetworkAction(NetworkAction::Disconnect);
  if (strcmp(result, "accepted") != 0) { g_server.send(409, "text/plain", result); return; }
  redirectRoot();
}
static void stopMdns() { if (g_mdns_running) { MDNS.end(); g_mdns_running = false; } }
static void startAp(bool fallback) {
  stopMdns(); g_sta_running = false; g_network_fallback = fallback;
  if (g_ap_mode) g_dns.stop();
  g_ap_mode = false;
  WiFi.persistent(false); WiFi.mode(WIFI_AP);
  if (!WiFi.softAP(kApSsid, kApPassword)) { Serial.println("SoftAP start failed"); return; }
  g_ap_mode = true; g_dns.start(53, "*", WiFi.softAPIP());
  Serial.printf("WiFi %s ready, SSID=%s IP=%s\n", fallback ? "fallback AP" : "AP", kApSsid, WiFi.softAPIP().toString().c_str());
}
static void startNetworkWifi() {
  stopMdns();
  if (g_ap_mode) { g_dns.stop(); WiFi.softAPdisconnect(true); }
  g_ap_mode = false; g_sta_running = false; g_network_fallback = false;
  if (!g_network.sta) { startAp(false); return; }
  WiFi.persistent(false); WiFi.mode(WIFI_MODE_NULL); WiFi.setHostname(g_network.hostname); WiFi.mode(WIFI_STA);
  g_sta_running = true; g_station_watch.start(millis());
  WiFi.setAutoReconnect(true); WiFi.begin(g_network.ssid, g_network.wifi_password[0] ? g_network.wifi_password : nullptr);
  Serial.println("WiFi STA connecting; AP and captive DNS disabled");
}
static void startWifi() {
  NetworkConfig saved{};
  if (g_prefs.getBytesLength("net_config") == sizeof(saved) && g_prefs.getBytes("net_config", &saved, sizeof(saved)) == sizeof(saved) && validNetwork(saved)) g_network = saved;
  uint8_t mac[6] = {}; esp_read_mac(mac, ESP_MAC_BT);
  char id[32]; snprintf(id, sizeof(id), "switchwaker_%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  g_device_id = id; g_topic = String("switchwaker/") + id; g_command_topic = g_topic + "/command"; g_availability_topic = g_topic + "/availability";
  startNetworkWifi();
}
static void serviceNetwork() {
  const uint32_t now = millis();
  if (resetPending()) {
    if (g_reset_mode == ResetMode::Factory && !g_network_reset_notified) {
      g_network_reset_notified = true;
      if (g_mqtt_online.load()) { if (g_network.discovery) publishDiscovery(false); mqttPublish(g_availability_topic, "offline", true); }
    }
    return;
  }
  g_network_reset_notified = false;
  if (g_apply_network) {
    if (now - g_apply_at < 1200 || wakeBusy()) return;
    stopMqtt();
    if (g_network_reboot) { restartForNetwork(); return; }
    g_network = g_network_pending; g_apply_network = false;
  }
  if (g_sta_running) {
    switch (g_station_watch.tick(now, staOnline())) {
      case StationWatch::Decision::Online:
        g_mdns_running = MDNS.begin(g_network.hostname);
        if (g_mdns_running) MDNS.addService("http", "tcp", 80);
        Serial.printf("WiFi STA online: %s (%s.local)\n", WiFi.localIP().toString().c_str(), g_network.hostname); break;
      case StationWatch::Decision::Lost: stopMdns(); break;
      case StationWatch::Decision::Fallback:
        stopMqtt(); startAp(true); break;
      default: break;
    }
  }
  if (!staOnline() || !g_network.mqtt) return;
  if (!g_mqtt && !g_boot_check_pending && !wakeBusy() && now - g_mqtt_retry >= 5000) { g_mqtt_retry = now; startMqtt(); }
  if (!g_mqtt_online.load() || !g_mqtt) return;
  if (g_mqtt_announce.exchange(false)) {
    mqttPublish(g_availability_topic, "online", true);
    if (g_network.discovery) publishDiscovery(true);
    g_last_status = "";
  }
  NetworkAction action = NetworkAction::None;
  if (g_mqtt_queue && xQueueReceive(g_mqtt_queue, &action, 0) == pdTRUE) {
    const char *result = executeNetworkAction(action);
    mqttPublish(g_topic + "/result", result, false);
    Serial.printf("MQTT command result: %s\n", result);
  }
  if (now - g_status_at >= 1000) {
    g_status_at = now;
    const auto snapshot = controllerSnapshot();
    String state = String("{\"connected\":") + (snapshot.connected ? "true" : "false") + ",\"paired\":" + (g_host_valid ? "true" : "false") + ",\"reporting\":" + (snapshot.reporting_enabled ? "true" : "false") + ",\"wake\":\"" + wakeStatus() + "\"}";
    if (state != g_last_status && mqttPublish(g_topic + "/status", state.c_str(), true)) g_last_status = state;
  }
}
