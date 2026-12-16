#!/usr/bin/env bash
set -euo pipefail
config=${1:-sdkconfig}
[[ -f "$config" ]] || { echo "Missing configuration: $config" >&2; exit 1; }
for setting in 'CONFIG_IDF_TARGET="esp32"' CONFIG_AUTOSTART_ARDUINO=y CONFIG_FREERTOS_HZ=1000 CONFIG_BT_ENABLED=y CONFIG_BT_CONTROLLER_ENABLED=y CONFIG_BT_BLUEDROID_ENABLED=y CONFIG_BT_CLASSIC_ENABLED=y CONFIG_BTDM_CTRL_MODE_BR_EDR_ONLY=y CONFIG_BT_HID_ENABLED=y CONFIG_BT_HID_DEVICE_ENABLED=y CONFIG_ESPTOOLPY_FLASHSIZE_4MB=y CONFIG_PARTITION_TABLE_CUSTOM=y; do
    grep -Fxq "$setting" "$config" || { printf 'Required setting missing: %s\nRun ./build.sh --reset-config.\n' "$setting" >&2; exit 1; }
done
printf 'Arduino and Classic HID configuration verified.\n'
