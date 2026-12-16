## What SwitchWaker does

SwitchWaker uses an original ESP32 with Bluetooth Classic to send the configured HOME sequence to a previously paired Nintendo Switch when power is restored to the dock and ESP32. The dock causes the console to wake briefly; SwitchWaker does not independently wake a sleeping console or switch dock power.

- Persistent Bluetooth pairing and automatic reconnect; optional initial HOME press and one or three unlock presses.
- Automatic Bluetooth disconnect after the Unlock or Standby sequence, freeing the controller slot while Wi-Fi remains available.
- Mobile-friendly local portal with Unlock, HOME, Standby, Reconnect, Disconnect, pairing and factory reset.
- Local setup AP or home Wi-Fi, with optional MQTT and Home Assistant button discovery.
- Standby requests Sleep Mode via controller inputs while the console is awake and unlocked. Neither Unlock nor Standby reports the actual console power state.

## Installation

Use the original ESP32 (at least 4 MB flash), not S2, S3, C3 or C6. The Web installer uses a merged factory image that can overwrite pairing and settings. For compatible installations, use the app-only binary at offset `0x10000` without erasing flash. Pair once, then test on your own console. Use only a trusted local network: HTTP and MQTT are unencrypted and the portal is unauthenticated.

## License and attribution

GPL-3.0-only; original concept and development by Benedikt Hübschen (BRUNOsys).
HID descriptor and response data: ESP32-Switch-Controller-Joycon (ghostside-net).
See the accompanying GPL-3.0 LICENSE, NOTICE and third-party dependency notices.
