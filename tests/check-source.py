from pathlib import Path
import hashlib
import re
root=Path(__file__).resolve().parents[1]
r6=(root/'reference/R6.ino.txt').read_text()
new=(root/'SwitchWaker.ino').read_text()
assert hashlib.sha256((root/'reference/R6.ino.txt').read_bytes()).hexdigest()=='f7e3639ac07b9386eb6f551bb10e8d03efff0fcc352ec8223995dad572d88cfe'
# The entire report data block and the functions that implement the verified R6
# Bluetooth initialization and packet serialization must remain identical.
def part(text, start, end):
    a=text.index(start)
    return text[a:text.index(end,a)]
for start,end in [
    ('static uint8_t hid_descriptor[]','static void initNvs()'),
    ('static void setStableBaseMac()', 'static controller_snapshot_t controllerSnapshot()'),
    ('static void fillInputPrefix(', 'static void markPaired()'),
    ('static bool initBluetoothHid()', 'static void reportTask('),
    ('  uint8_t report3f[11]', '  while (true) {'),
    ('    if (!snapshot.connected) {','      report30[11] = 0x80;'),
]:
    assert part(new,start,end)==part(r6,start,end),start
# R7 only adds readiness bookkeeping after the very same replies were submitted.
old=part(r6,'static void handleSwitchCommand(', 'static void hiddEventCallback(')
cur=part(new,'static void handleSwitchCommand(', 'static void hiddEventCallback(')
cur=cur.replace('          noteHandshakeReady();\n','')
cur=cur.replace('      if (sendSubcommandReply(reply3001_template, sizeof(reply3001_template)) && len > 10 && data[10] != 0) {\n        noteHandshakeReady();\n      }', '      sendSubcommandReply(reply3001_template, sizeof(reply3001_template));')
assert cur==old, 'Subcommand handling changed unexpectedly'
assert '#define REPORT_TASK_DELAY_MS 15' in new
assert '#define SIMPLE_REPORT_INTERVAL_MS 100' in new
assert 'esp_bt_hid_device_virtual_cable_unplug(' not in new
assert new.count('esp_bt_gap_remove_bond_device(')==1
assert 'ESP_BT_GAP_REMOVE_BOND_DEV_COMPLETE_EVT' in new
assert 'esp_deep_sleep_start(' not in new
assert 'WiFi.mode(WIFI_OFF)' not in new
assert 'g_boot_auto_pending = !resetPending()' in new
assert 'g_state.parked || g_wake.suppressReports()' in new
assert 'removeSetting("reset_mode")' in new
assert 'removeSetting(kPrefsBaseMacKey)' not in new
assert 'esp_bt_hid_device_disconnect()' in new
assert 'esp_bt_hid_device_connect(g_host)' in new
assert 'WiFi.begin(' not in new  # Network operations live in a separate module.
assert 'WiFi.begin(' in (root/'network_service.h').read_text()
assert 'g_prefs.putBytes(kPrefsHostKey' in new
print('PASS: R6 identity, descriptor, replies, input serialization, initialization, MAC persistence, and report-mode timing preserved; R8 preserves normal reconnect/disconnect and confines bond removal to explicit reset')
