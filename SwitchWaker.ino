// SPDX-License-Identifier: GPL-3.0-only
// SwitchWaker — original project concept and development: Benedikt Hübschen (BRUNOsys).
// See NOTICE for third-party HID attribution and prior Apache-2.0 grants.
#include <Arduino.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include <DNSServer.h>
#include "wake_sequence.h"
#include "portal_ui.h"
#include "esp_attr.h"

extern "C" {
#include "esp32-hal-bt.h"
// Arduino 4.x must retain Classic Bluetooth memory before setup().
#if __has_include("esp32-hal-alloc-bt-classic-mem.h")
#include "esp32-hal-alloc-bt-classic-mem.h"
#elif __has_include("esp32-hal-bt-mem.h")
#include "esp32-hal-bt-mem.h"
#else
// Arduino 4.0's documented strong override of the weak memory-use hook.
bool btClassicInUse(void) { return true; }
#endif
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_err.h"
#include "esp_event.h"
#include "esp_gap_bt_api.h"
#include "esp_hidd.h"
#include "esp_hidd_api.h"
#include "esp_system.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs_flash.h"
}

#define CONTROLLER_TYPE 0x03
#define HOME_PRESS_REPORTS 4
#define REPORT_TASK_DELAY_MS 15
#define SIMPLE_REPORT_INTERVAL_MS 100

static const char *kApSsid = "SwitchWaker";
static const char *kApPassword = "switchhome";

static const char *kPrefsNamespace = "switchwaker";
static const char *kPrefsBaseMacKey = "base_mac";
static const char *kPrefsPairedKey = "paired";
static const char *kPrefsHostKey = "host_bda";

#if CONFIG_IDF_TARGET_ESP32
static const char *kTargetName = "ESP32";
#elif CONFIG_IDF_TARGET_ESP32S3
static const char *kTargetName = "ESP32-S3";
#elif CONFIG_IDF_TARGET_ESP32S2
static const char *kTargetName = "ESP32-S2";
#elif CONFIG_IDF_TARGET_ESP32C3
static const char *kTargetName = "ESP32-C3";
#elif CONFIG_IDF_TARGET_ESP32C6
static const char *kTargetName = "ESP32-C6";
#elif CONFIG_IDF_TARGET_ESP32C2
static const char *kTargetName = "ESP32-C2";
#elif CONFIG_IDF_TARGET_ESP32H2
static const char *kTargetName = "ESP32-H2";
#elif CONFIG_IDF_TARGET_ESP32P4
static const char *kTargetName = "ESP32-P4";
#elif CONFIG_IDF_TARGET_ESP32C5
static const char *kTargetName = "ESP32-C5";
#elif CONFIG_IDF_TARGET_ESP32C61
static const char *kTargetName = "ESP32-C61";
#else
static const char *kTargetName = "unknown";
#endif

typedef struct {
  bool connected;
  bool paired;
  bool reporting_enabled;
  bool home_queued;
  uint8_t timer;
} controller_snapshot_t;

typedef struct {
  SemaphoreHandle_t mutex;
  bool connected;
  bool paired;
  bool reporting_enabled;
  uint8_t timer;
  uint8_t pending_home_reports;
  bool hid_started;
  bool session_ready;
  bool acl_active;
  bool authenticated;
  uint8_t acl_peer[6];
  uint8_t auth_peer[6];
  bool host_to_save;
  bool parked;
  bool bond_remove_pending;
  bool bond_remove_done;
  bool bond_remove_ok;
  uint8_t bond_remove_peer[6];
  uint8_t confirmed_peer[6];
} controller_state_t;

static controller_state_t g_state = {};
static Preferences g_prefs;
static WebServer g_server(80);
static esp_hidd_dev_t *g_hid_dev = nullptr;
static bool g_ap_mode = false;
static DNSServer g_dns;
static WakeConfig g_wake_config;
static StandbyConfig g_standby_config;
static WakeSequence g_wake;
static uint32_t g_disconnect_started = 0;
static bool g_hid_ready = false;
static bool g_auto_on = true;
static bool g_failure_logged = false;
// Host/configuration variables are owned by the Arduino loop task. Bluetooth
// callbacks only update the mutex-protected controller state above.
static uint8_t g_host[6] = {};
static bool g_host_valid = false;
static bool g_boot_auto_pending = false;
RTC_NOINIT_ATTR static uint32_t g_network_restart_cookie;
static constexpr uint32_t kNetworkRestartCookie = 0x53574E52;
static void restartForNetwork() { g_network_restart_cookie = kNetworkRestartCookie; ESP.restart(); }
static bool g_boot_check_pending = false;
static bool g_reconnect_armed = false;
static uint32_t g_reconnect_started = 0;
static uint32_t g_reconnect_last_attempt = 0;
static unsigned g_reconnect_attempts = 0;
static bool g_reconnect_manual = false;
static uint32_t g_reconnect_log_at = 0;
static uint32_t g_profile_poll_at = 0;
static uint32_t g_park_disconnect_at = 0;
// Reset request is journaled in NVS so a power cut cannot re-arm auto wake.
enum class ResetMode : uint8_t { None = 0, Pairing = 1, Factory = 2 };
enum class ResetStage { Idle, Close, Remove, AwaitRemove, Failed, Restart };
static ResetMode g_reset_mode = ResetMode::None;
static ResetStage g_reset_stage = ResetStage::Idle;
static uint32_t g_reset_started = 0;
static uint32_t g_reset_step_at = 0;
static const char *g_reset_message = "";

static bool resetPending() { return g_reset_mode != ResetMode::None; }

static bool openRadio() {
  if (resetPending()) return false;
  const auto err = esp_bt_gap_set_scan_mode(ESP_BT_CONNECTABLE, ESP_BT_GENERAL_DISCOVERABLE);
  if (err != ESP_OK) return false;
  xSemaphoreTake(g_state.mutex, portMAX_DELAY);
  g_state.parked = false;
  xSemaphoreGive(g_state.mutex);
  return true;
}

static void parkRadio() {
  xSemaphoreTake(g_state.mutex, portMAX_DELAY);
  g_state.parked = true;
  g_state.pending_home_reports = 0;
  g_state.host_to_save = false;
  xSemaphoreGive(g_state.mutex);
  g_reconnect_armed = false;
  g_park_disconnect_at = millis();
}

static void serviceParked() {
  xSemaphoreTake(g_state.mutex, portMAX_DELAY);
  const bool parked = g_state.parked;
  const bool connected = g_state.connected;
  xSemaphoreGive(g_state.mutex);
  if (!parked || !g_hid_ready || millis() - g_park_disconnect_at < 1000) return;
  g_park_disconnect_at = millis();
  // In case a queued stack operation reopens HID, close it again without
  // sending reports. Scan remains disabled until an explicit portal action.
  if (connected || (g_hid_dev && esp_hidd_dev_connected(g_hid_dev))) {
    esp_bt_gap_set_scan_mode(ESP_BT_NON_CONNECTABLE, ESP_BT_NON_DISCOVERABLE);
    esp_bt_hid_device_disconnect();
  }
}

static bool validHost(const uint8_t *bda) {
  bool all_zero = true, all_ff = true;
  for (size_t i = 0; i < 6; ++i) {
    if (bda[i] != 0) all_zero = false;
    if (bda[i] != 0xff) all_ff = false;
  }
  return !all_zero && !all_ff;
}

static String hostText(const uint8_t *bda) {
  char text[18];
  snprintf(text, sizeof(text), "%02X:%02X:%02X:%02X:%02X:%02X",
           bda[0], bda[1], bda[2], bda[3], bda[4], bda[5]);
  return String(text);
}

static bool storeHost(const uint8_t *bda) {
  if (!validHost(bda)) return false;
  if (!g_host_valid || memcmp(g_host, bda, sizeof(g_host)) != 0) {
    if (g_prefs.putBytes(kPrefsHostKey, bda, sizeof(g_host)) != sizeof(g_host)) {
      Serial.println("Could not save Switch host address; retry pairing before power off");
      return false;
    }
    memcpy(g_host, bda, sizeof(g_host));
    g_host_valid = true;
    Serial.printf("Switch host saved: %s\n", hostText(g_host).c_str());
  }
  if (!g_prefs.getBool(kPrefsPairedKey, false) && !g_prefs.putBool(kPrefsPairedKey, true)) {
    Serial.println("Could not save legacy paired flag; host address remains saved");
  }
  return true;
}

static void armReconnect(bool manual = false) {
  if (!g_host_valid) return;
  g_reconnect_armed = true;
  g_reconnect_manual = manual;
  g_reconnect_started = millis();
  g_reconnect_log_at = g_reconnect_started;
  g_reconnect_attempts = 0;
  g_reconnect_last_attempt = g_reconnect_started;
}

static void serviceReconnect() {
  if (!g_reconnect_armed || !g_hid_ready || resetPending()) return;
  const uint32_t now = millis();
  xSemaphoreTake(g_state.mutex, portMAX_DELAY);
  const bool connected = g_state.connected;
  const bool started = g_state.hid_started;
  const bool acl = g_state.acl_active;
  const bool same_acl = acl && memcmp(g_state.acl_peer, g_host, 6) == 0;
  const bool ready = g_state.session_ready && g_state.reporting_enabled;
  const auto phase = g_wake.phase;
  xSemaphoreGive(g_state.mutex);
  if (ready || phase == WakeSequence::Phase::Done || phase == WakeSequence::Phase::Disconnecting ||
      now - g_reconnect_started >= 30000) {
    g_reconnect_armed = false;
    if (!ready && phase != WakeSequence::Phase::Done && phase != WakeSequence::Phase::Disconnecting)
      Serial.println("Reconnect window expired; passive pairing remains available");
    return;
  }
  // Keep the tested cold-start path. A manual reconnect may reopen HID on
  // the existing ACL to the same host after the previous HID session closed.
  const uint32_t grace = g_reconnect_attempts == 0 ? 1500 : 8000;
  if (!g_reconnect_manual && (!started || connected || acl || g_reconnect_attempts >= 3)) return;
  if (now - g_reconnect_last_attempt < grace || now - g_profile_poll_at < 250) return;
  g_profile_poll_at = now;
  esp_hidd_profile_status_t profile = {};
  const auto status = esp_bt_hid_device_get_profile_status(&profile);
  const bool hid_connected = g_hid_dev && esp_hidd_dev_connected(g_hid_dev);
  const bool acl_blocks = acl && !(g_reconnect_manual && same_acl);
  if (!started || connected || hid_connected || acl_blocks || g_reconnect_attempts >= 3 ||
      status != ESP_OK || !profile.hidd_inited || !profile.reg_app_num || profile.conn_num) {
    if (g_reconnect_manual && now - g_reconnect_log_at >= 2000) {
      g_reconnect_log_at = now;
      Serial.printf("Reconnect waiting: started=%d connected=%d hid=%d acl=%d same_acl=%d profile=%s registered=%u connections=%u attempts=%u\n",
                    started, connected, hid_connected, acl, same_acl, esp_err_to_name(status),
                    static_cast<unsigned>(profile.reg_app_num), static_cast<unsigned>(profile.conn_num), g_reconnect_attempts);
    }
    return;
  }
  if (g_reconnect_manual && same_acl) Serial.println("Manual reconnect: reopening HID on existing Switch ACL");
  ++g_reconnect_attempts;
  g_reconnect_last_attempt = now;
  Serial.printf("Reconnect %u/3 to %s\n", g_reconnect_attempts, hostText(g_host).c_str());
  const auto err = esp_bt_hid_device_connect(g_host);
  Serial.printf("HID reconnect request: %s\n", esp_err_to_name(err));
}

static void noteHandshakeReady() {
  xSemaphoreTake(g_state.mutex, portMAX_DELAY);
  if (!g_state.parked && g_state.connected && g_state.reporting_enabled) {
    g_state.session_ready = true;
    // A resumed bonded connection may omit a fresh GAP authentication event.
    // Use the actual ACL peer after the successful Nintendo handshake in that case.
    if (g_state.acl_active && validHost(g_state.acl_peer)) {
      memcpy(g_state.confirmed_peer, g_state.acl_peer, 6);
      g_state.host_to_save = true;
    } else if (g_state.authenticated && validHost(g_state.auth_peer)) {
      memcpy(g_state.confirmed_peer, g_state.auth_peer, 6);
      g_state.host_to_save = true;
    }
  }
  xSemaphoreGive(g_state.mutex);
}

static void serviceHostStorage() {
  uint8_t peer[6] = {};
  xSemaphoreTake(g_state.mutex, portMAX_DELAY);
  const bool pending = !g_state.parked && !resetPending() && g_state.host_to_save;
  if (pending) {
    memcpy(peer, g_state.confirmed_peer, 6);
    g_state.host_to_save = false;
  }
  xSemaphoreGive(g_state.mutex);
  if (pending && !storeHost(peer)) {
    // Do not write repeatedly on every loop iteration or pretend it was saved.
    Serial.println("Host persistence failed; reconnect address not updated");
  }
}

static void startWake(bool manual = false) {
  xSemaphoreTake(g_state.mutex, portMAX_DELAY);
  g_state.pending_home_reports = 0;
  g_wake.start(g_wake_config, millis());
  xSemaphoreGive(g_state.mutex);
  g_failure_logged = false;
  armReconnect(manual);
  Serial.println("Unlock sequence armed");
}

static void startStandby() {
  xSemaphoreTake(g_state.mutex, portMAX_DELAY);
  g_state.pending_home_reports = 0;
  g_wake.startStandby(g_standby_config, millis());
  xSemaphoreGive(g_state.mutex);
  g_failure_logged = false;
  armReconnect(true);
  Serial.println("Standby sequence armed (HOME long press, menu navigation, A)");
}

static const char *wakeStatus() {
  xSemaphoreTake(g_state.mutex, portMAX_DELAY);
  const auto phase = g_wake.phase;
  const bool parked = g_state.parked;
  const bool standby = g_wake.isStandby();
  xSemaphoreGive(g_state.mutex);
  if (resetPending()) return g_reset_message;
  if (parked) return phase == WakeSequence::Phase::Failed ? "Sequence failed - Bluetooth parked" : "Finished - Bluetooth disconnected";
  if (standby) {
    switch (phase) {
      case WakeSequence::Phase::Waiting: return "Standby: waiting for connection / handshake / delay";
      case WakeSequence::Phase::Press: return "Standby: pressing button";
      case WakeSequence::Phase::Release: return "Standby: releasing button / menu delay";
      case WakeSequence::Phase::Done: return "Standby reports submitted; console state unknown";
      case WakeSequence::Phase::Disconnecting: return "Standby: disconnecting";
      case WakeSequence::Phase::Failed: return "Standby sequence failed";
      default: break;
    }
  }
  switch (phase) {
    case WakeSequence::Phase::Waiting: return "Waiting for connection / handshake / delay";
    case WakeSequence::Phase::Press: return "HOME pressed";
    case WakeSequence::Phase::Release: return "HOME released";
    case WakeSequence::Phase::Done: return "Sequence submitted";
    case WakeSequence::Phase::Disconnecting: return "Disconnecting";
    case WakeSequence::Phase::Failed: return "Failed; use manual test or reboot";
    default: return "Idle";
  }
}

static bool wakeBusy() {
  xSemaphoreTake(g_state.mutex, portMAX_DELAY);
  bool busy = g_wake.busy();
  xSemaphoreGive(g_state.mutex);
  return busy;
}

static void loadWakeConfig() {
  g_auto_on = g_prefs.getBool("auto_wake", true);
  g_standby_config.initial_ms = g_prefs.getUInt("sb_initial", 700);
  g_standby_config.home_ms = g_prefs.getUInt("sb_home", 1500);
  g_standby_config.menu_ms = g_prefs.getUInt("sb_menu", 800);
  g_standby_config.final_ms = g_prefs.getUInt("sb_final", 700);
  g_standby_config.steps = g_prefs.getUChar("sb_steps", 0);
  g_standby_config.down = g_prefs.getBool("sb_down", false);
  if (!validStandby(g_standby_config)) g_standby_config = StandbyConfig{};
  g_wake_config.initial_ms = g_prefs.getUInt("initial_ms", 700);
  g_wake_config.hold_ms = g_prefs.getUInt("hold_ms", 75);
  g_wake_config.gap_ms = g_prefs.getUInt("gap_ms", 250);
  g_wake_config.unlock_delay_ms = g_prefs.getUInt("unlock_ms", 500);
  g_wake_config.unlock_count = g_prefs.getUChar("unlock_count", 3) == 1 ? 1 : 3;
  g_wake_config.initial_home = g_prefs.getBool("initial_home", true);
  if (g_wake_config.initial_ms > 10000) g_wake_config.initial_ms = 700;
  if (g_wake_config.hold_ms < 30 || g_wake_config.hold_ms > 1000) g_wake_config.hold_ms = 75;
  if (g_wake_config.gap_ms < 30 || g_wake_config.gap_ms > 3000) g_wake_config.gap_ms = 250;
  if (g_wake_config.unlock_delay_ms < 30 || g_wake_config.unlock_delay_ms > 10000) g_wake_config.unlock_delay_ms = 500;
}


static uint8_t hid_descriptor[] = {
    0x05, 0x01, 0x09, 0x05, 0xA1, 0x01, 0x06, 0x01, 0xFF, 0x85, 0x21, 0x09,
    0x21, 0x75, 0x08, 0x95, 0x30, 0x81, 0x02, 0x85, 0x30, 0x09, 0x30, 0x75,
    0x08, 0x95, 0x30, 0x81, 0x02, 0x85, 0x31, 0x09, 0x31, 0x75, 0x08, 0x96,
    0x69, 0x01, 0x81, 0x02, 0x85, 0x32, 0x09, 0x32, 0x75, 0x08, 0x96, 0x69,
    0x01, 0x81, 0x02, 0x85, 0x33, 0x09, 0x33, 0x75, 0x08, 0x96, 0x69, 0x01,
    0x81, 0x02, 0x85, 0x3F, 0x05, 0x09, 0x19, 0x01, 0x29, 0x10, 0x15, 0x00,
    0x25, 0x01, 0x75, 0x01, 0x95, 0x10, 0x81, 0x02, 0x05, 0x01, 0x09, 0x39,
    0x15, 0x00, 0x25, 0x07, 0x75, 0x04, 0x95, 0x01, 0x81, 0x42, 0x05, 0x09,
    0x75, 0x04, 0x95, 0x01, 0x81, 0x01, 0x05, 0x01, 0x09, 0x30, 0x09, 0x31,
    0x09, 0x33, 0x09, 0x34, 0x16, 0x00, 0x00, 0x27, 0xFF, 0xFF, 0x00, 0x00,
    0x75, 0x10, 0x95, 0x04, 0x81, 0x02, 0x06, 0x01, 0xFF, 0x85, 0x01, 0x09,
    0x01, 0x75, 0x08, 0x95, 0x30, 0x91, 0x02, 0x85, 0x10, 0x09, 0x10, 0x75,
    0x08, 0x95, 0x30, 0x91, 0x02, 0x85, 0x11, 0x09, 0x11, 0x75, 0x08, 0x95,
    0x30, 0x91, 0x02, 0x85, 0x12, 0x09, 0x12, 0x75, 0x08, 0x95, 0x30, 0x91,
    0x02, 0xC0};

static esp_hid_raw_report_map_t g_report_maps[] = {
    {hid_descriptor, sizeof(hid_descriptor)},
};

static const uint8_t reply02_template[] = {
    0x00, 0x8E, 0x00, 0x00, 0x00, 0x00, 0x08, 0x80, 0x00, 0x00, 0x00, 0x00,
    0x82, 0x02, 0x04, 0x00, CONTROLLER_TYPE, 0x02, 0xD4, 0xF0, 0x57, 0x6E,
    0xF0, 0xD7, 0x01, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00};

static const uint8_t reply08_template[] = {
    0x01, 0x8E, 0x00, 0x00, 0x00, 0x00, 0x08, 0x80, 0x00, 0x00, 0x00, 0x00,
    0x80, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

static const uint8_t reply03_template[] = {
    0x04, 0x8E, 0x00, 0x00, 0x00, 0x00, 0x08, 0x80, 0x00, 0x00, 0x00, 0x00,
    0x80, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

static const uint8_t reply04_template[] = {
    0x0A, 0x8E, 0x00, 0x00, 0x00, 0x00, 0x08, 0x80, 0x00, 0x00, 0x00, 0x00,
    0x83, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x2C, 0x01,
    0x2C, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

static const uint8_t spi_reply_address_0_template[] = {
    0x02, 0x8E, 0x00, 0x00, 0x00, 0x00, 0x08, 0x80, 0x00, 0x00, 0x00, 0x00,
    0x90, 0x10, 0x00, 0x60, 0x00, 0x00, 0x10, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00,
    0x00, CONTROLLER_TYPE, 0xA0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00};

static const uint8_t spi_reply_address_0x50_template[] = {
    0x03, 0x8E, 0x00, 0x00, 0x00, 0x00, 0x08, 0x80, 0x00, 0x00, 0x00, 0x00,
    0x90, 0x10, 0x50, 0x60, 0x00, 0x00, 0x0D, 0x23, 0x23, 0x23, 0xFF, 0xFF,
    0xFF, 0x95, 0x15, 0x15, 0x15, 0x15, 0x95, 0xFF, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

static const uint8_t spi_reply_address_0x80_template[] = {
    0x0B, 0x8E, 0x00, 0x00, 0x00, 0x00, 0x08, 0x80, 0x00, 0x00, 0x00, 0x00,
    0x90, 0x10, 0x80, 0x60, 0x00, 0x00, 0x18, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00};

static const uint8_t spi_reply_address_0x98_template[] = {
    0x0C, 0x8E, 0x00, 0x00, 0x00, 0x00, 0x08, 0x80, 0x00, 0x00, 0x00, 0x00,
    0x90, 0x10, 0x98, 0x60, 0x00, 0x00, 0x12, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

static const uint8_t spi_reply_address_0x10_template[] = {
    0x0D, 0x8E, 0x00, 0x00, 0x00, 0x00, 0x08, 0x80, 0x00, 0x00, 0x00, 0x00,
    0x90, 0x10, 0x10, 0x80, 0x00, 0x00, 0x18, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00};

static const uint8_t spi_reply_address_0x3d_template[] = {
    0x0E, 0x8E, 0x00, 0x00, 0x00, 0x00, 0x08, 0x80, 0x00, 0x00, 0x00, 0x00,
    0x90, 0x10, 0x3D, 0x60, 0x00, 0x00, 0x19, 0x00, 0x07, 0x70, 0x00, 0x08,
    0x80, 0x00, 0x07, 0x70, 0x00, 0x08, 0x80, 0x00, 0x07, 0x70, 0x00, 0x07,
    0x70, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00};

static const uint8_t spi_reply_address_0x20_template[] = {
    0x10, 0x8E, 0x00, 0x00, 0x00, 0x00, 0x08, 0x80, 0x00, 0x00, 0x00, 0x00,
    0x90, 0x10, 0x20, 0x60, 0x00, 0x00, 0x18, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00};

static const uint8_t reply4001_template[] = {
    0x15, 0x8E, 0x00, 0x00, 0x00, 0x00, 0x08, 0x80, 0x00, 0x00, 0x00, 0x00,
    0x80, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

static const uint8_t reply4801_template[] = {
    0x1A, 0x8E, 0x00, 0x00, 0x00, 0x00, 0x08, 0x80, 0x00, 0x00, 0x00, 0x00,
    0x80, 0x48, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

static const uint8_t reply3001_template[] = {
    0x1C, 0x8E, 0x00, 0x00, 0x00, 0x00, 0x08, 0x80, 0x00, 0x00, 0x00, 0x00,
    0x80, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

static const uint8_t reply3333_template[] = {
    0x31, 0x8E, 0x00, 0x00, 0x00, 0x00, 0x08, 0x80, 0x00, 0x08, 0x80, 0x00,
    0xA0, 0x21, 0x01, 0x00, 0x00, 0x00, 0x03, 0x00, 0x05, 0x01, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x7B};

static const uint8_t reply3401_template[] = {
    0x12, 0x8E, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x80, 0x00,
    0x80, 0x22, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

static void initNvs() {
  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_ERROR_CHECK(nvs_flash_erase());
    err = nvs_flash_init();
  }
  ESP_ERROR_CHECK(err);
}

static void setStableBaseMac() {
  uint8_t base_mac[6] = {0};
  size_t bytes = g_prefs.getBytesLength(kPrefsBaseMacKey);

  if (bytes != sizeof(base_mac)) {
    base_mac[0] = 0xD4;
    base_mac[1] = 0xF0;
    base_mac[2] = 0x57;
    base_mac[3] = static_cast<uint8_t>(esp_random());
    base_mac[4] = static_cast<uint8_t>(esp_random());
    base_mac[5] = static_cast<uint8_t>(esp_random());
    g_prefs.putBytes(kPrefsBaseMacKey, base_mac, sizeof(base_mac));
  } else {
    g_prefs.getBytes(kPrefsBaseMacKey, base_mac, sizeof(base_mac));
  }

  ESP_ERROR_CHECK(esp_base_mac_addr_set(base_mac));
}

static controller_snapshot_t controllerSnapshot() {
  controller_snapshot_t snapshot = {};

  xSemaphoreTake(g_state.mutex, portMAX_DELAY);
  snapshot.connected = g_state.connected;
  snapshot.paired = g_state.paired;
  snapshot.reporting_enabled = g_state.reporting_enabled;
  snapshot.home_queued = g_state.pending_home_reports > 0;
  snapshot.timer = g_state.timer++;
  xSemaphoreGive(g_state.mutex);

  return snapshot;
}

static bool reserveHomePress(controller_snapshot_t *snapshot) {
  bool should_send = false;

  xSemaphoreTake(g_state.mutex, portMAX_DELAY);
  snapshot->connected = g_state.connected;
  snapshot->paired = g_state.paired;
  snapshot->reporting_enabled = g_state.reporting_enabled;
  snapshot->timer = g_state.timer++;
  snapshot->home_queued = g_state.pending_home_reports > 0;

  if (!g_state.parked && g_state.connected && g_state.reporting_enabled && g_state.pending_home_reports > 0) {
    g_state.pending_home_reports--;
    should_send = true;
  }

  xSemaphoreGive(g_state.mutex);
  return should_send;
}

static void fillInputPrefix(uint8_t *buffer, const controller_snapshot_t &snapshot, bool home_pressed) {
  buffer[0] = snapshot.timer;
  buffer[1] = 0x8E;
  buffer[2] = 0x00;
  buffer[3] = home_pressed ? (1U << 4) : 0x00;
  buffer[4] = 0x00;
  buffer[5] = 0x00;
  buffer[6] = 0x08;
  buffer[7] = 0x80;
  buffer[8] = 0x00;
  buffer[9] = 0x08;
  buffer[10] = 0x80;
}

static bool sendInputReport(uint8_t report_id, uint8_t *data, size_t len) {
  if (g_hid_dev == nullptr) {
    return false;
  }

  esp_err_t err = esp_hidd_dev_input_set(g_hid_dev, 0, report_id, data, len);
  if (err != ESP_OK) {
    Serial.printf("HID send failed for report 0x%02X: %s\n", report_id, esp_err_to_name(err));
  }
  return err == ESP_OK;
}

static bool sendSubcommandReply(const uint8_t *tmpl, size_t len) {
  uint8_t reply[64];
  controller_snapshot_t snapshot = controllerSnapshot();

  if (len > 48 || len > sizeof(reply)) {
    Serial.printf("Invalid subcommand reply length: %u\n", static_cast<unsigned>(len));
    return false;
  }

  memcpy(reply, tmpl, len);
  fillInputPrefix(reply, snapshot, false);
  if (tmpl == reply02_template) {
    uint8_t mac[6] = {};
    esp_err_t err = esp_read_mac(mac, ESP_MAC_BT);
    if (err != ESP_OK) {
      Serial.printf("Device info MAC read failed: %s\n", esp_err_to_name(err));
      return false;
    }
    memcpy(reply + 18, mac, sizeof(mac));
  }
  if (!sendInputReport(0x21, reply, len)) {
    return false;
  }
  if (tmpl == reply02_template) {
    Serial.printf("Device info TX: id=0x21 len=%u ACK=%02X subcommand=%02X MAC=%02X:%02X:%02X:%02X:%02X:%02X\n",
                  static_cast<unsigned>(len), reply[12], reply[13],
                  reply[18], reply[19], reply[20], reply[21], reply[22], reply[23]);
  }
  return true;
}

static void markPaired() {
  xSemaphoreTake(g_state.mutex, portMAX_DELAY);
  g_state.paired = true;
  xSemaphoreGive(g_state.mutex);
  // Legacy in-memory flag; persist the actual peer only after a handshake response.
}

static bool queueHomePress() {
  bool accepted = false;

  xSemaphoreTake(g_state.mutex, portMAX_DELAY);
  if (g_state.paired && !g_state.parked && !g_wake.busy()) {
    g_state.pending_home_reports = HOME_PRESS_REPORTS;
    accepted = true;
  }
  xSemaphoreGive(g_state.mutex);

  return accepted;
}

static String networkIp();
static const char *networkMode();
static String networkHtml();
static String networkStatusJson();
static String wifiIpString() { return networkIp(); }

static String numberField(const char *label, const char *name, uint32_t value, uint32_t low, uint32_t high) {
  return String("<label>") + label + "<input type='number' required name='" + name + "' min='" + low + "' max='" + high + "' value='" + value + "'></label>";
}

static void handleRoot() {
  String body;
  body.reserve(20000);
  body += kPortalHead;
  body += kPortalControls;
  body += String("<label>Automatic unlock on boot<input type='checkbox' name='auto'") + (g_auto_on ? " checked" : "") + "></label>";
  body += String("<label>Initial HOME press<input type='checkbox' name='initial'") + (g_wake_config.initial_home ? " checked" : "") + "></label>";
  body += "<label>Unlock presses<select name='count'>";
  body += String("<option value='1'") + (g_wake_config.unlock_count == 1 ? " selected" : "") + ">1</option>";
  body += String("<option value='3'") + (g_wake_config.unlock_count == 3 ? " selected" : "") + ">3</option></select></label>";
  body += numberField("Initial delay (ms)", "initial_ms", g_wake_config.initial_ms, 0, 10000);
  body += numberField("Press duration (ms)", "hold_ms", g_wake_config.hold_ms, 30, 1000);
  body += numberField("Release duration (ms)", "gap_ms", g_wake_config.gap_ms, 30, 3000);
  body += numberField("Initial HOME to unlock delay (ms)", "unlock_ms", g_wake_config.unlock_delay_ms, 30, 10000);
  body += R"HTML(<button class="save">Save unlock settings</button></form><p class="hint">Changes apply to the next sequence.</p><details class="diagnostics"><summary>Configuration mode</summary><p>Hold BOOT immediately after the ESP32 starts, not while applying power.</p></details></details>)HTML";
  body += R"HTML(<details class="panel"><summary>Standby settings</summary><form method="post" action="/standby-settings" data-success="Standby settings saved.">)HTML";
  body += numberField("Initial delay (ms)", "sb_initial", g_standby_config.initial_ms, 0, 10000);
  body += numberField("HOME long press (ms)", "sb_home", g_standby_config.home_ms, 1000, 5000);
  body += numberField("Menu settling time (ms)", "sb_menu", g_standby_config.menu_ms, 200, 10000);
  body += numberField("Navigation steps", "sb_steps", g_standby_config.steps, 0, 8);
  body += "<label>Navigation direction<select name='sb_direction'>";
  body += String("<option value='up'") + (!g_standby_config.down ? " selected" : "") + ">Up</option>";
  body += String("<option value='down'") + (g_standby_config.down ? " selected" : "") + ">Down</option></select></label>";
  body += numberField("Delay after A (ms)", "sb_final", g_standby_config.final_ms, 200, 5000);
  body += R"HTML(<button class="save">Save standby settings</button></form><p class="hint">Use only when the console is awake and unlocked. Zero navigation steps assumes Sleep Mode is selected. The console does not report its actual power state.</p></details>)HTML";
  body += networkHtml();
  body += kPortalEnd;
  g_server.sendHeader("Cache-Control", "no-store");
  g_server.send(200, "text/html; charset=utf-8", body);
}

static bool readSetting(const char *name, uint32_t low, uint32_t high, uint32_t &out) {
  if (!g_server.hasArg(name)) return false;
  String value = g_server.arg(name);
  if (!value.length() || value.length() > 5) return false;
  for (unsigned i = 0; i < value.length(); ++i) if (value[i] < '0' || value[i] > '9') return false;
  const auto parsed = static_cast<uint32_t>(value.toInt());
  if (parsed < low || parsed > high) return false;
  out = parsed; return true;
}

static void redirectRoot() {
  if (g_server.hasArg("_ui")) { g_server.send(200, "application/json", "{}"); return; }
  g_server.sendHeader("Location", g_ap_mode ? "http://192.168.4.1/" : "/", true);
  g_server.send(303, "text/plain", "See configuration");
}

static void handleSettings() {
  WakeConfig config{};
  uint32_t count = 0;
  if (!readSetting("initial_ms", 0, 10000, config.initial_ms) ||
      !readSetting("hold_ms", 30, 1000, config.hold_ms) ||
      !readSetting("gap_ms", 30, 3000, config.gap_ms) ||
      !readSetting("unlock_ms", 30, 10000, config.unlock_delay_ms) ||
      !readSetting("count", 1, 3, count) || count == 2) {
    g_server.send(400, "text/plain", "Invalid timing or unlock count"); return;
  }
  if (resetPending() || wakeBusy()) { g_server.send(409, "text/plain", "Reset or controller sequence active"); return; }
  config.unlock_count = static_cast<uint8_t>(count);
  config.initial_home = g_server.hasArg("initial");
  const bool automatic = g_server.hasArg("auto");
  bool ok = g_prefs.putUInt("initial_ms", config.initial_ms) != 0;
  ok = (g_prefs.putUInt("hold_ms", config.hold_ms) != 0) && ok;
  ok = (g_prefs.putUInt("gap_ms", config.gap_ms) != 0) && ok;
  ok = (g_prefs.putUInt("unlock_ms", config.unlock_delay_ms) != 0) && ok;
  ok = (g_prefs.putUChar("unlock_count", config.unlock_count) != 0) && ok;
  ok = (g_prefs.putBool("initial_home", config.initial_home) != 0) && ok;
  ok = (g_prefs.putBool("auto_wake", automatic) != 0) && ok;
  if (!ok) { g_server.send(500, "text/plain", "Some settings could not be saved"); return; }
  g_wake_config = config; g_auto_on = automatic; redirectRoot();
}

static void handlePair() {
  if (!g_hid_ready || resetPending() || wakeBusy()) { g_server.send(409, "text/plain", "HID unavailable, reset or controller sequence active"); return; }
  g_reconnect_armed = false;
  if (!openRadio()) { g_server.send(500, "text/plain", "Could not enable pairing"); return; }
  redirectRoot();
}

static void handleReconnect() {
  if (!g_hid_ready || resetPending() || wakeBusy() || !g_host_valid) { g_server.send(409, "text/plain", "No saved host, reset or controller sequence active"); return; }
  if (!openRadio()) { g_server.send(500, "text/plain", "Could not enable Bluetooth"); return; }
  armReconnect(true); redirectRoot();
}

static void handleWake() {
  if (!g_hid_ready || resetPending() || wakeBusy() || !g_host_valid) { g_server.send(409, "text/plain", "Save a paired Switch first or cancel the pending sequence"); return; }
  if (!openRadio()) { g_server.send(500, "text/plain", "Could not enable Bluetooth"); return; }
  startWake(true); redirectRoot();
}

static void handleStandbySettings() {
  if (resetPending() || wakeBusy()) { g_server.send(409, "text/plain", "Reset or sequence active"); return; }
  StandbyConfig config{};
  uint32_t steps = 0;
  const String direction = g_server.arg("sb_direction");
  if (!readSetting("sb_initial", 0, 10000, config.initial_ms) ||
      !readSetting("sb_home", 1000, 5000, config.home_ms) ||
      !readSetting("sb_menu", 200, 10000, config.menu_ms) ||
      !readSetting("sb_steps", 0, 8, steps) ||
      !readSetting("sb_final", 200, 5000, config.final_ms) ||
      (direction != "up" && direction != "down")) {
    g_server.send(400, "text/plain", "Invalid standby settings"); return;
  }
  config.steps = static_cast<uint8_t>(steps);
  config.down = direction == "down";
  bool ok = g_prefs.putUInt("sb_initial", config.initial_ms) != 0;
  ok = (g_prefs.putUInt("sb_home", config.home_ms) != 0) && ok;
  ok = (g_prefs.putUInt("sb_menu", config.menu_ms) != 0) && ok;
  ok = (g_prefs.putUInt("sb_final", config.final_ms) != 0) && ok;
  ok = (g_prefs.putUChar("sb_steps", config.steps) != 0) && ok;
  ok = (g_prefs.putBool("sb_down", config.down) != 0) && ok;
  if (!ok) { g_server.send(500, "text/plain", "Some settings could not be saved"); return; }
  g_standby_config = config; redirectRoot();
}

static void handleStandby() {
  if (!g_hid_ready || resetPending() || wakeBusy() || !g_host_valid) { g_server.send(409, "text/plain", "No saved host, reset or sequence active"); return; }
  if (!openRadio()) { g_server.send(500, "text/plain", "Could not enable Bluetooth"); return; }
  startStandby(); redirectRoot();
}

static void handleCancel() {
  if (resetPending()) { g_server.send(409, "text/plain", "Reset active"); return; }
  xSemaphoreTake(g_state.mutex, portMAX_DELAY);
  const bool cancellable = g_wake.phase == WakeSequence::Phase::Waiting;
  if (cancellable) { g_wake.phase = WakeSequence::Phase::Idle; g_reconnect_armed = false; }
  xSemaphoreGive(g_state.mutex);
  if (!cancellable) { g_server.send(409, "text/plain", "Only a waiting sequence can be cancelled"); return; }
  redirectRoot();
}

static void resetFailed(const char *message) {
  g_reset_stage = ResetStage::Failed;
  g_reset_message = message;
  xSemaphoreTake(g_state.mutex, portMAX_DELAY);
  g_state.bond_remove_pending = false;
  xSemaphoreGive(g_state.mutex);
  Serial.printf("Reset failed: %s; retry reset in portal\n", message);
}

static void beginReset() {
  parkRadio();
  g_boot_auto_pending = false;
  g_boot_check_pending = false;
  xSemaphoreTake(g_state.mutex, portMAX_DELAY);
  g_wake.phase = WakeSequence::Phase::Idle;
  g_state.bond_remove_pending = false;
  g_state.bond_remove_done = false;
  xSemaphoreGive(g_state.mutex);
  g_reset_started = g_reset_step_at = millis();
  g_reset_stage = ResetStage::Close;
  g_reset_message = "Reset: closing Bluetooth connection";
  if (esp_bt_gap_set_scan_mode(ESP_BT_NON_CONNECTABLE, ESP_BT_NON_DISCOVERABLE) != ESP_OK) {
    resetFailed("Reset failed: could not disable discovery");
    return;
  }
  if (g_hid_dev && esp_hidd_dev_connected(g_hid_dev)) {
    if (esp_bt_hid_device_disconnect() != ESP_OK) {
      resetFailed("Reset failed: disconnect request rejected");
    }
  }
}

static bool removeSetting(const char *key) {
  return !g_prefs.isKey(key) || g_prefs.remove(key);
}

static void serviceReset() {
  if (!resetPending() || !g_hid_ready) return;
  if (g_reset_stage == ResetStage::Idle) {
    xSemaphoreTake(g_state.mutex, portMAX_DELAY);
    const bool started = g_state.hid_started;
    xSemaphoreGive(g_state.mutex);
    if (started) beginReset();
    return;
  }
  if (g_reset_stage == ResetStage::Failed) return;
  if (g_reset_stage == ResetStage::Restart) {
    if (millis() - g_reset_step_at >= 1000) ESP.restart();
    return;
  }
  const uint32_t now = millis();
  if (now - g_reset_started >= 60000) { resetFailed("Reset failed: timeout"); return; }
  if (g_reset_stage == ResetStage::Close) {
    xSemaphoreTake(g_state.mutex, portMAX_DELAY);
    const bool active = g_state.connected || g_state.acl_active;
    xSemaphoreGive(g_state.mutex);
    esp_hidd_profile_status_t profile = {};
    if (active || (g_hid_dev && esp_hidd_dev_connected(g_hid_dev)) ||
        esp_bt_hid_device_get_profile_status(&profile) != ESP_OK || profile.conn_num) {
      if (now - g_reset_step_at >= 15000) resetFailed("Reset failed: Bluetooth link did not close");
      return;
    }
    if (now - g_reset_step_at < 1000) return;
    g_reset_stage = ResetStage::Remove;
    g_reset_message = "Reset: removing Bluetooth bonds";
  }
  if (g_reset_stage == ResetStage::AwaitRemove) {
    xSemaphoreTake(g_state.mutex, portMAX_DELAY);
    const bool done = g_state.bond_remove_done;
    const bool ok = g_state.bond_remove_ok;
    xSemaphoreGive(g_state.mutex);
    if (!done) {
      if (now - g_reset_step_at >= 5000) resetFailed("Reset failed: bond removal timeout");
      return;
    }
    if (!ok) { resetFailed("Reset failed: bond removal rejected"); return; }
    g_reset_stage = ResetStage::Remove;
  }
  if (g_reset_stage != ResetStage::Remove) return;
  const int count = esp_bt_gap_get_bond_device_num();
  if (count < 0) { resetFailed("Reset failed: cannot read Bluetooth bonds"); return; }
  if (count > 0) {
    // Remove one bond at a time; require its matching GAP completion event.
    esp_bd_addr_t *peers = static_cast<esp_bd_addr_t *>(calloc(static_cast<size_t>(count), sizeof(esp_bd_addr_t)));
    if (!peers) { resetFailed("Reset failed: not enough memory"); return; }
    int capacity = count;
    if (esp_bt_gap_get_bond_device_list(&capacity, peers) != ESP_OK || capacity < 1) {
      free(peers); resetFailed("Reset failed: cannot list Bluetooth bonds"); return;
    }
    xSemaphoreTake(g_state.mutex, portMAX_DELAY);
    memcpy(g_state.bond_remove_peer, peers[0], 6);
    g_state.bond_remove_pending = true;
    g_state.bond_remove_done = false;
    g_state.bond_remove_ok = false;
    xSemaphoreGive(g_state.mutex);
    const auto err = esp_bt_gap_remove_bond_device(peers[0]);
    free(peers);
    if (err != ESP_OK) { resetFailed("Reset failed: bond removal request rejected"); return; }
    g_reset_step_at = now;
    g_reset_stage = ResetStage::AwaitRemove;
    return;
  }
  // The documented bond database is empty. Retain the stable MAC as device
  // identity; only factory reset clears wake settings. Clear journal last.
  bool ok = removeSetting(kPrefsHostKey);
  ok = removeSetting(kPrefsPairedKey) && ok;
  if (g_reset_mode == ResetMode::Factory) {
    const char *const keys[] = {"auto_wake", "initial_home", "unlock_count", "initial_ms", "hold_ms", "gap_ms", "unlock_ms", "net_config", "sb_initial", "sb_home", "sb_menu", "sb_final", "sb_steps", "sb_down"};
    for (const char *key : keys) {
      ok = removeSetting(key) && ok;
    }
  }
  if (!ok) { resetFailed("Reset failed: settings could not be cleared"); return; }
  if (!removeSetting("reset_mode")) { resetFailed("Reset failed: could not clear journal"); return; }
  memset(g_host, 0, sizeof(g_host));
  g_host_valid = false;
  xSemaphoreTake(g_state.mutex, portMAX_DELAY);
  g_state.paired = false;
  g_state.host_to_save = false;
  xSemaphoreGive(g_state.mutex);
  g_reset_message = "Reset complete - restarting for pairing";
  Serial.println(g_reset_message);
  g_reset_stage = ResetStage::Restart;
  g_reset_step_at = now;
}

static void requestReset(ResetMode mode) {
  if (!g_hid_ready || (resetPending() && g_reset_stage != ResetStage::Failed)) {
    g_server.send(409, "text/plain", "Bluetooth unavailable or reset active"); return;
  }
  if (g_server.arg("confirm") != "yes") { g_server.send(400, "text/plain", "Confirmation required"); return; }
  xSemaphoreTake(g_state.mutex, portMAX_DELAY);
  const auto phase = g_wake.phase;
  xSemaphoreGive(g_state.mutex);
  if (phase == WakeSequence::Phase::Press || phase == WakeSequence::Phase::Release ||
      phase == WakeSequence::Phase::Done || phase == WakeSequence::Phase::Disconnecting) {
    g_server.send(409, "text/plain", "Wait for the current HOME sequence to finish"); return;
  }
  // Once a factory reset starts, retry cannot silently downgrade it.
  if (g_reset_mode == ResetMode::Factory) mode = ResetMode::Factory;
  if (g_prefs.putUChar("reset_mode", static_cast<uint8_t>(mode)) != 1) {
    g_server.send(500, "text/plain", "Could not persist reset request"); return;
  }
  g_reset_mode = mode;
  beginReset();
  redirectRoot();
}

static void handleRepair() { requestReset(ResetMode::Pairing); }
static void handleFactoryReset() { requestReset(ResetMode::Factory); }

static void handleStatus() {
  controller_snapshot_t snapshot = controllerSnapshot();
  String body = "{";
  body += "\"connected\":";
  body += snapshot.connected ? "true" : "false";
  body += ",\"paired\":";
  body += g_host_valid ? "true" : "false";
  body += ",\"reporting\":";
  body += snapshot.reporting_enabled ? "true" : "false";
  body += ",\"homeQueued\":";
  body += snapshot.home_queued ? "true" : "false";
  body += ",\"mode\":\"";
  body += networkMode();
  body += "\",\"ip\":\"";
  body += wifiIpString();
  body += "\",\"wake\":\"";
  body += wakeStatus();
  body += "\",\"host\":\"";
  if (g_host_valid) body += hostText(g_host);
  body += "\",\"bonds\":";
  body += String(g_hid_ready ? esp_bt_gap_get_bond_device_num() : -1);
  body += networkStatusJson();
  body += "}";
  g_server.send(200, "application/json", body);
}

static void handleHome() {
  if (!g_hid_ready || resetPending() || wakeBusy() || !g_host_valid) {
    g_server.send(409, "text/plain", "No saved host, reset or controller sequence active"); return;
  }
  if (!openRadio()) { g_server.send(500, "text/plain", "Could not enable Bluetooth"); return; }
  if (!queueHomePress()) {
    g_server.send(409, "application/json",
                  "{\"queued\":false,\"error\":\"No paired controller or sequence active\"}");
    return;
  }

  if (!controllerSnapshot().connected) armReconnect(true);
  g_server.send(200, "application/json",
                "{\"queued\":true,\"button\":\"HOME\",\"note\":\"sent when Switch reconnects or is already linked\"}");
}

static void handleNotFound() {
  if (g_ap_mode) redirectRoot();
  else g_server.send(404, "text/plain", "Not found");
}

#include "network_service.h"

static void startHttpServer() {
  g_server.on("/", HTTP_GET, handleRoot);
  g_server.on("/status", HTTP_GET, handleStatus);
  g_server.on("/home", HTTP_GET, handleHome);
  g_server.on("/home", HTTP_POST, handleHome);
  g_server.on("/settings", HTTP_POST, handleSettings);
  g_server.on("/pair", HTTP_POST, handlePair);
  g_server.on("/repair", HTTP_POST, handleRepair);
  g_server.on("/factory-reset", HTTP_POST, handleFactoryReset);
  g_server.on("/reconnect", HTTP_POST, handleReconnect);
  g_server.on("/wake", HTTP_POST, handleWake);
  g_server.on("/standby", HTTP_POST, handleStandby);
  g_server.on("/standby-settings", HTTP_POST, handleStandbySettings);
  g_server.on("/cancel", HTTP_POST, handleCancel);
  g_server.on("/network", HTTP_POST, handleNetworkSettings);
  g_server.on("/disconnect", HTTP_POST, handleDisconnect);
  g_server.onNotFound(handleNotFound);
  g_server.begin();
}

static void handleSwitchCommand(const uint8_t *data, size_t len) {
  if (data == nullptr || len < 10) {
    return;
  }

  switch (data[9]) {
    case 0x02:
      sendSubcommandReply(reply02_template, sizeof(reply02_template));
      break;

    case 0x03:
      if (len > 10 && sendSubcommandReply(reply03_template, sizeof(reply03_template))) {
        xSemaphoreTake(g_state.mutex, portMAX_DELAY);
        g_state.reporting_enabled = data[10] == 0x30;
        xSemaphoreGive(g_state.mutex);
        Serial.printf("Switch report mode set to 0x%02X\n", data[10]);
      }
      break;

    case 0x04:
      sendSubcommandReply(reply04_template, sizeof(reply04_template));
      break;

    case 0x08:
      sendSubcommandReply(reply08_template, sizeof(reply08_template));
      break;

    case 0x10:
      if (len < 12) {
        return;
      }
      if (data[10] == 0x00 && data[11] == 0x60) {
        sendSubcommandReply(spi_reply_address_0_template, sizeof(spi_reply_address_0_template));
      } else if (data[10] == 0x50 && data[11] == 0x60) {
        sendSubcommandReply(spi_reply_address_0x50_template, sizeof(spi_reply_address_0x50_template));
      } else if (data[10] == 0x80 && data[11] == 0x60) {
        sendSubcommandReply(spi_reply_address_0x80_template, sizeof(spi_reply_address_0x80_template));
      } else if (data[10] == 0x98 && data[11] == 0x60) {
        sendSubcommandReply(spi_reply_address_0x98_template, sizeof(spi_reply_address_0x98_template));
      } else if (data[10] == 0x10 && data[11] == 0x80) {
        sendSubcommandReply(spi_reply_address_0x10_template, sizeof(spi_reply_address_0x10_template));
      } else if (data[10] == 0x3D && data[11] == 0x60) {
        sendSubcommandReply(spi_reply_address_0x3d_template, sizeof(spi_reply_address_0x3d_template));
      } else if (data[10] == 0x20 && data[11] == 0x60) {
        sendSubcommandReply(spi_reply_address_0x20_template, sizeof(spi_reply_address_0x20_template));
      }
      break;

    case 0x21:
      if (len > 10 && data[10] == 0x21) {
        if (sendSubcommandReply(reply3333_template, sizeof(reply3333_template))) {
          markPaired();
          noteHandshakeReady();
          Serial.println("MCU configuration reply submitted (0x21, 48 bytes)");
        }
      }
      break;

    case 0x22:
      sendSubcommandReply(reply3401_template, sizeof(reply3401_template));
      break;

    case 0x30:
      markPaired();
      if (sendSubcommandReply(reply3001_template, sizeof(reply3001_template)) && len > 10 && data[10] != 0) {
        noteHandshakeReady();
      }
      break;

    case 0x40:
      sendSubcommandReply(reply4001_template, sizeof(reply4001_template));
      break;

    case 0x48:
      sendSubcommandReply(reply4801_template, sizeof(reply4801_template));
      break;

    default:
      Serial.printf("Unhandled Switch subcommand: 0x%02X\n", data[9]);
      break;
  }
}

static void hiddEventCallback(void *handler_arg, esp_event_base_t base, int32_t id, void *event_data) {
  (void)handler_arg;
  (void)base;

  esp_hidd_event_t event = static_cast<esp_hidd_event_t>(id);
  esp_hidd_event_data_t *data = static_cast<esp_hidd_event_data_t *>(event_data);

  switch (event) {
    case ESP_HIDD_START_EVENT:
      if (data != nullptr) {
        xSemaphoreTake(g_state.mutex, portMAX_DELAY);
        g_state.hid_started = data->start.status == ESP_OK;
        xSemaphoreGive(g_state.mutex);
        Serial.printf("HID start status: %s\n", esp_err_to_name(data->start.status));
      }
      break;

    case ESP_HIDD_CONNECT_EVENT:
      if (data == nullptr || data->connect.status != ESP_OK) {
        Serial.println("HID connection did not complete successfully");
        break;
      }
      xSemaphoreTake(g_state.mutex, portMAX_DELAY);
      g_state.connected = true;
      g_state.session_ready = false;
      xSemaphoreGive(g_state.mutex);
      markPaired();
      if (g_hid_dev != nullptr) {
        esp_hidd_dev_battery_set(g_hid_dev, 100);
      }
      Serial.println("Switch connected");
      break;

    case ESP_HIDD_DISCONNECT_EVENT:
      xSemaphoreTake(g_state.mutex, portMAX_DELAY);
      g_state.connected = false;
      g_state.reporting_enabled = false;
      g_state.session_ready = false;
      g_state.authenticated = false;
      xSemaphoreGive(g_state.mutex);
      Serial.println("Switch disconnected");
      break;

    case ESP_HIDD_PROTOCOL_MODE_EVENT:
      if (data != nullptr) {
        Serial.printf("Protocol mode: %u\n", data->protocol_mode.protocol_mode);
      }
      break;

    case ESP_HIDD_CONTROL_EVENT:
      if (data != nullptr) {
        Serial.printf("Control event: %u\n", data->control.control);
      }
      break;

    case ESP_HIDD_OUTPUT_EVENT:
      xSemaphoreTake(g_state.mutex, portMAX_DELAY);
      if (g_state.parked) { xSemaphoreGive(g_state.mutex); break; }
      xSemaphoreGive(g_state.mutex);
      if (data != nullptr) {
        handleSwitchCommand(data->output.data, data->output.length);
        if (data->output.report_id == 0x01 && data->output.data != nullptr && data->output.length >= 10) {
          Serial.printf("HID command handled: 0x%02X len=%u\n",
                        static_cast<unsigned>(data->output.data[9]),
                        static_cast<unsigned>(data->output.length));
        }
      }
      break;

    case ESP_HIDD_FEATURE_EVENT:
      xSemaphoreTake(g_state.mutex, portMAX_DELAY);
      if (g_state.parked) { xSemaphoreGive(g_state.mutex); break; }
      xSemaphoreGive(g_state.mutex);
      if (data != nullptr) {
        handleSwitchCommand(data->feature.data, data->feature.length);
      }
      break;

    case ESP_HIDD_STOP_EVENT:
      if (data != nullptr) {
        Serial.printf("HID stop status: %s\n", esp_err_to_name(data->stop.status));
      }
      break;

    default:
      Serial.printf("HID event %ld\n", static_cast<long>(id));
      break;
  }
}

static void btGapCallback(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t *param) {
  if (param == nullptr) return;
  if (event == ESP_BT_GAP_REMOVE_BOND_DEV_COMPLETE_EVT) {
    xSemaphoreTake(g_state.mutex, portMAX_DELAY);
    if (g_state.bond_remove_pending && memcmp(g_state.bond_remove_peer, param->remove_bond_dev_cmpl.bda, 6) == 0) {
      g_state.bond_remove_ok = param->remove_bond_dev_cmpl.status == ESP_BT_STATUS_SUCCESS;
      g_state.bond_remove_done = true;
      g_state.bond_remove_pending = false;
    }
    xSemaphoreGive(g_state.mutex);
  } else if (event == ESP_BT_GAP_ACL_CONN_CMPL_STAT_EVT && param->acl_conn_cmpl_stat.stat == ESP_BT_STATUS_SUCCESS) {
    xSemaphoreTake(g_state.mutex, portMAX_DELAY);
    g_state.acl_active = true;
    memcpy(g_state.acl_peer, param->acl_conn_cmpl_stat.bda, 6);
    xSemaphoreGive(g_state.mutex);
  } else if (event == ESP_BT_GAP_ACL_DISCONN_CMPL_STAT_EVT) {
    xSemaphoreTake(g_state.mutex, portMAX_DELAY);
    if (memcmp(g_state.acl_peer, param->acl_disconn_cmpl_stat.bda, 6) == 0) {
      g_state.acl_active = false;
      g_state.authenticated = false;
    }
    xSemaphoreGive(g_state.mutex);
  } else if (event == ESP_BT_GAP_AUTH_CMPL_EVT) {
    if (param->auth_cmpl.stat == ESP_BT_STATUS_SUCCESS) {
      xSemaphoreTake(g_state.mutex, portMAX_DELAY);
      memcpy(g_state.auth_peer, param->auth_cmpl.bda, 6);
      g_state.authenticated = true;
      xSemaphoreGive(g_state.mutex);
      markPaired();
      Serial.println("BT authentication completed");
    } else {
      Serial.printf("BT authentication failed: %d\n", param->auth_cmpl.stat);
    }
  }
}

static const char *btControllerStatusName(esp_bt_controller_status_t status) {
  switch (status) {
    case ESP_BT_CONTROLLER_STATUS_IDLE:
      return "IDLE";
    case ESP_BT_CONTROLLER_STATUS_INITED:
      return "INITED";
    case ESP_BT_CONTROLLER_STATUS_ENABLED:
      return "ENABLED";
    default:
      return "UNKNOWN";
  }
}

static const char *bluedroidStatusName(esp_bluedroid_status_t status) {
  switch (status) {
    case ESP_BLUEDROID_STATUS_UNINITIALIZED:
      return "UNINITIALIZED";
    case ESP_BLUEDROID_STATUS_INITIALIZED:
      return "INITIALIZED";
    case ESP_BLUEDROID_STATUS_ENABLED:
      return "ENABLED";
    case ESP_BLUEDROID_STATUS_DISABLING:
      return "DISABLING";
    default:
      return "UNKNOWN";
  }
}

static bool requireEsp(const char *step, esp_err_t err) {
  if (err != ESP_OK) {
    Serial.printf("%s failed: %s\n", step, esp_err_to_name(err));
    return false;
  }
  return true;
}

static bool initBluetoothHid() {
  esp_err_t err = esp_event_loop_create_default();
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
    Serial.printf("esp_event_loop_create_default failed: %s\n", esp_err_to_name(err));
    return false;
  }

#if !CONFIG_IDF_TARGET_ESP32
  Serial.printf("Unsupported target %s: this sketch needs Classic Bluetooth HID, which Arduino-ESP32 only provides on the original ESP32.\n",
                kTargetName);
  return false;
#endif

  esp_bt_controller_status_t bt_status = esp_bt_controller_get_status();
  Serial.printf("BT controller status before init: %s\n", btControllerStatusName(bt_status));

  if (bt_status == ESP_BT_CONTROLLER_STATUS_IDLE) {
    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    bt_cfg.mode = ESP_BT_MODE_CLASSIC_BT;
    if (!requireEsp("esp_bt_controller_init", esp_bt_controller_init(&bt_cfg))) {
      return false;
    }
    bt_status = esp_bt_controller_get_status();
    Serial.printf("BT controller status after init: %s\n", btControllerStatusName(bt_status));
  }

  if (bt_status == ESP_BT_CONTROLLER_STATUS_INITED) {
    if (!requireEsp("esp_bt_controller_enable",
                    esp_bt_controller_enable(ESP_BT_MODE_CLASSIC_BT))) {
      return false;
    }
    bt_status = esp_bt_controller_get_status();
    Serial.printf("BT controller status after enable: %s\n", btControllerStatusName(bt_status));
  }

  if (bt_status != ESP_BT_CONTROLLER_STATUS_ENABLED) {
    Serial.printf("BT controller did not reach ENABLED state, current=%s\n",
                  btControllerStatusName(bt_status));
    return false;
  }

  esp_bluedroid_status_t bluedroid_status = esp_bluedroid_get_status();
  Serial.printf("Bluedroid status before init: %s\n", bluedroidStatusName(bluedroid_status));
  if (bluedroid_status == ESP_BLUEDROID_STATUS_UNINITIALIZED) {
    err = esp_bluedroid_init();
    if (err == ESP_ERR_INVALID_STATE) {
      bluedroid_status = esp_bluedroid_get_status();
      if (bluedroid_status == ESP_BLUEDROID_STATUS_INITIALIZED ||
          bluedroid_status == ESP_BLUEDROID_STATUS_ENABLED) {
        err = ESP_OK;
      }
    }
    if (!requireEsp("esp_bluedroid_init", err)) {
      return false;
    }
    bluedroid_status = esp_bluedroid_get_status();
    Serial.printf("Bluedroid status after init: %s\n", bluedroidStatusName(bluedroid_status));
  }

  if (bluedroid_status == ESP_BLUEDROID_STATUS_INITIALIZED) {
    err = esp_bluedroid_enable();
    if (err == ESP_ERR_INVALID_STATE &&
        esp_bluedroid_get_status() == ESP_BLUEDROID_STATUS_ENABLED) {
      err = ESP_OK;
    }
    if (!requireEsp("esp_bluedroid_enable", err)) {
      return false;
    }
    bluedroid_status = esp_bluedroid_get_status();
    Serial.printf("Bluedroid status after enable: %s\n", bluedroidStatusName(bluedroid_status));
  }

  if (bluedroid_status != ESP_BLUEDROID_STATUS_ENABLED) {
    Serial.printf("Unexpected Bluedroid status: %d\n", static_cast<int>(bluedroid_status));
    return false;
  }

  if (!requireEsp("esp_bt_gap_register_callback", esp_bt_gap_register_callback(btGapCallback))) {
    return false;
  }
  if (!requireEsp("esp_bt_gap_set_device_name", esp_bt_gap_set_device_name("Pro Controller"))) {
    return false;
  }

  esp_bt_cod_t cod = {};
  cod.major = 0x05;
  cod.minor = 0x02;
  cod.service = 0x01;
  if (!requireEsp("esp_bt_gap_set_cod", esp_bt_gap_set_cod(cod, ESP_BT_SET_COD_ALL))) {
    return false;
  }
  if (!requireEsp("esp_bt_gap_set_scan_mode",
                  esp_bt_gap_set_scan_mode(ESP_BT_CONNECTABLE, ESP_BT_GENERAL_DISCOVERABLE))) {
    return false;
  }

  esp_hid_device_config_t config = {};
  config.vendor_id = 0x057E;
  config.product_id = 0x2009;
  config.version = 0x0200;
  config.device_name = "Pro Controller";
  config.manufacturer_name = "Nintendo";
  config.serial_number = "000000000001";
  config.report_maps = g_report_maps;
  config.report_maps_len = 1;

  if (!requireEsp("esp_hidd_dev_init",
                  esp_hidd_dev_init(&config, ESP_HID_TRANSPORT_BT, hiddEventCallback, &g_hid_dev))) {
    return false;
  }

  return true;
}

static void reportTask(void *arg) {
  (void)arg;
  uint8_t report30[48];
  // Simple HID mode: no buttons, neutral hat, four centered 16-bit axes.
  // esp_hidd_dev_input_set adds the report ID separately (11-byte payload).
  uint8_t report3f[11] = {0x00, 0x00, 0x08, 0x00, 0x80, 0x00, 0x80, 0x00, 0x80, 0x00, 0x80};
  bool simple_sent = false;
  TickType_t last_simple = 0;

  while (true) {
    controller_snapshot_t snapshot = {};
    bool press_home = reserveHomePress(&snapshot);
    xSemaphoreTake(g_state.mutex, portMAX_DELAY);
    g_wake.tick(millis(), snapshot.connected && snapshot.reporting_enabled && g_state.session_ready);
    const bool sequence_owns = g_wake.ownsHome();
    const auto phase_before = g_wake.phase;
    const bool suppress = g_state.parked || g_wake.suppressReports();
    if (sequence_owns) press_home = g_wake.pressed();
    const auto standby_button = g_wake.standbyButton();
    xSemaphoreGive(g_state.mutex);
    if (suppress) { simple_sent = false; vTaskDelay(pdMS_TO_TICKS(REPORT_TASK_DELAY_MS)); continue; }

    if (!snapshot.connected) {
      simple_sent = false;
    } else if (!snapshot.reporting_enabled) {
      const TickType_t now = xTaskGetTickCount();
      if (!simple_sent || now - last_simple >= pdMS_TO_TICKS(SIMPLE_REPORT_INTERVAL_MS)) {
        const bool first = !simple_sent;
        simple_sent = true;
        last_simple = now;
        sendInputReport(0x3F, report3f, sizeof(report3f));
        if (first) {
          Serial.println("HID bootstrap: simple 0x3F mode, 100 ms keepalive");
        }
      }
    } else {
      simple_sent = false;
      memset(report30, 0, sizeof(report30));
      fillInputPrefix(report30, snapshot, press_home);
      report30[11] = 0x80;
      applyStandbyButton(report30, standby_button);
      const bool submitted = sendInputReport(0x30, report30, sizeof(report30));
      if (sequence_owns) {
        xSemaphoreTake(g_state.mutex, portMAX_DELAY);
        if (g_wake.phase == phase_before) g_wake.submitted(millis(), submitted);
        xSemaphoreGive(g_state.mutex);
      }
    }

    vTaskDelay(pdMS_TO_TICKS(REPORT_TASK_DELAY_MS));
  }
}

void setup() {
  const bool network_restart = esp_reset_reason() == ESP_RST_SW && g_network_restart_cookie == kNetworkRestartCookie;
  g_network_restart_cookie = 0;
  Serial.begin(115200);
  delay(250);
  Serial.printf("SwitchWaker boot on target %s\n", kTargetName);

  initNvs();
  g_prefs.begin(kPrefsNamespace, false);
  setStableBaseMac();

  g_state.mutex = xSemaphoreCreateMutex();
  configASSERT(g_state.mutex != nullptr);
  g_state.paired = g_prefs.getBool(kPrefsPairedKey, false);
  const bool paired_at_boot = g_state.paired;
  g_host_valid = g_prefs.getBytesLength(kPrefsHostKey) == sizeof(g_host) &&
      g_prefs.getBytes(kPrefsHostKey, g_host, sizeof(g_host)) == sizeof(g_host) && validHost(g_host);
  if (g_host_valid) {
    g_state.paired = true;
    Serial.printf("Stored Switch host: %s\n", hostText(g_host).c_str());
  }
  loadWakeConfig();
  const uint8_t saved_reset = g_prefs.getUChar("reset_mode", 0);
  if (saved_reset == 1 || saved_reset == 2) {
    g_reset_mode = static_cast<ResetMode>(saved_reset);
    g_reset_message = "Resuming interrupted reset";
    g_state.parked = true;
  }
  pinMode(0, INPUT_PULLUP);
  const bool config_button = digitalRead(0) == LOW;

  g_hid_ready = initBluetoothHid();
  if (!g_hid_ready) {
    Serial.println("Bluetooth HID init failed. HTTP stays up for diagnostics, but pairing will not work.");
    startWifi();
    startHttpServer();
    return;
  }

  if (network_restart && g_host_valid && !resetPending()) parkRadio();
  if (resetPending() || (network_restart && g_host_valid)) esp_bt_gap_set_scan_mode(ESP_BT_NON_CONNECTABLE, ESP_BT_NON_DISCOVERABLE);
  startWifi();
  startHttpServer();

  xTaskCreatePinnedToCore(reportTask, "switch_report", 4096, nullptr, 5, nullptr, 0);

  Serial.println("Ready. Pair once on the Switch via Controller -> Change Grip/Order.");
  Serial.println("HTTP /home queues HOME; /reconnect connects to saved host; /wake requests the unlock sequence and disconnects after completion.");
  g_boot_check_pending = !resetPending();
  g_boot_auto_pending = !resetPending() && (paired_at_boot || g_host_valid) && g_auto_on && !network_restart && !config_button && digitalRead(0) != LOW;
  if (!paired_at_boot && !g_host_valid) Serial.println("No stored Switch host; pair once, then power cycle");
}

static void serviceBootHost() {
  if (!g_boot_check_pending) return;
  xSemaphoreTake(g_state.mutex, portMAX_DELAY);
  const bool started = g_state.hid_started;
  xSemaphoreGive(g_state.mutex);
  if (!started) return;
  g_boot_check_pending = false;
  const int count = esp_bt_gap_get_bond_device_num();
  Serial.printf("Stored Bluetooth bonds: %d\n", count);
  // R6 persisted only a Boolean. Migrate a single unambiguous bond, not an
  // arbitrary device from a list of multiple addresses.
  if (!g_host_valid && g_prefs.getBool(kPrefsPairedKey, false) && count == 1) {
    esp_bd_addr_t peers[1] = {};
    int capacity = 1;
    if (esp_bt_gap_get_bond_device_list(&capacity, peers) == ESP_OK && capacity == 1) {
      if (storeHost(peers[0])) Serial.println("Migrated single existing R6 bond");
    }
  }
  if (g_boot_auto_pending && g_host_valid && digitalRead(0) != LOW) startWake();
  else if (!g_host_valid) Serial.println("No unambiguous Switch address; pair once in configuration mode");
  g_boot_auto_pending = false;
}

void loop() {
  serviceHostStorage();
  serviceBootHost();
  if (g_ap_mode) g_dns.processNextRequest();
  g_server.handleClient();
  serviceNetwork();
  serviceReset();
  serviceParked();
  if (resetPending()) { delay(5); return; }
  xSemaphoreTake(g_state.mutex, portMAX_DELAY);
  auto phase = g_wake.phase;
  const bool standby = g_wake.isStandby();
  bool connected = g_state.connected;
  if (phase == WakeSequence::Phase::Waiting && digitalRead(0) == LOW) {
    g_wake.phase = WakeSequence::Phase::Idle;
    g_reconnect_armed = false;
    phase = g_wake.phase;
  }
  if (phase == WakeSequence::Phase::Done) g_wake.phase = WakeSequence::Phase::Disconnecting;
  xSemaphoreGive(g_state.mutex);
  if (phase == WakeSequence::Phase::Done) {
    g_reconnect_armed = false;
    // Stop input reports before asking the existing Classic HID stack to close.
    Serial.println(standby ? "Standby sequence finished; disconnecting without unpairing (console state unknown)" : "Unlock reports submitted; disconnecting without unpairing");
    g_disconnect_started = millis();
    const auto scan = esp_bt_gap_set_scan_mode(ESP_BT_NON_CONNECTABLE, ESP_BT_NON_DISCOVERABLE);
    const auto result = connected ? esp_bt_hid_device_disconnect() : ESP_OK;
    if (scan != ESP_OK || result != ESP_OK) {
      Serial.printf("Disconnect request failed: scan=%s, HID=%s\n", esp_err_to_name(scan), esp_err_to_name(result));
      xSemaphoreTake(g_state.mutex, portMAX_DELAY);
      g_wake.phase = WakeSequence::Phase::Failed;
      xSemaphoreGive(g_state.mutex);
    }
  } else if (phase == WakeSequence::Phase::Disconnecting) {
    if (!connected && g_hid_dev != nullptr && !esp_hidd_dev_connected(g_hid_dev)) {
      parkRadio();
      xSemaphoreTake(g_state.mutex, portMAX_DELAY);
      g_wake.phase = WakeSequence::Phase::Idle;
      xSemaphoreGive(g_state.mutex);
      Serial.println("HID disconnected; Wi-Fi configuration remains available");
    } else if (millis() - g_disconnect_started >= 5000) {
      xSemaphoreTake(g_state.mutex, portMAX_DELAY);
      g_wake.phase = WakeSequence::Phase::Failed;
      xSemaphoreGive(g_state.mutex);
    }
  } else if (phase == WakeSequence::Phase::Failed && !g_failure_logged) {
    g_failure_logged = true;
    g_reconnect_armed = false;
    if (standby) {
      Serial.println("Standby sequence failed; parking Bluetooth, Wi-Fi remains available");
      parkRadio();
      esp_bt_gap_set_scan_mode(ESP_BT_NON_CONNECTABLE, ESP_BT_NON_DISCOVERABLE);
      if (connected || (g_hid_dev && esp_hidd_dev_connected(g_hid_dev))) esp_bt_hid_device_disconnect();
    } else {
      Serial.println("Unlock sequence failed; web interface remains available");
      if (g_hid_ready) esp_bt_gap_set_scan_mode(ESP_BT_CONNECTABLE, ESP_BT_GENERAL_DISCOVERABLE);
    }
  }
  serviceReconnect();
  delay(5);
}
