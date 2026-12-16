# BRUNOsys – SwitchWaker

[![License: Apache 2.0](https://img.shields.io/badge/License-Apache_2.0-blue.svg)](LICENSE) [![Firmware CI](https://github.com/BRUNOsys-UG/SwitchWaker/actions/workflows/firmware.yml/badge.svg)](https://github.com/BRUNOsys-UG/SwitchWaker/actions/workflows/firmware.yml)

Wake and unlock a docked Nintendo Switch with an original ESP32 and Bluetooth Classic. SwitchWaker emulates a Pro Controller, sends a configurable HOME sequence, then disconnects to free the controller slot. Wi-Fi remains available for configuration and remote commands.

**[Web installer](https://brunosys-ug.github.io/SwitchWaker/)** · **[Firmware releases](https://github.com/BRUNOsys-UG/SwitchWaker/releases)** (available after the first published release and Pages deployment).

## Features

- Automatic wake and unlock when power returns to the dock and ESP32.
- Persistent Bluetooth pairing and automatic reconnect to the saved console.
- Optional initial HOME press followed by one or three unlock presses.
- Manual wake, standby, HOME, reconnect and disconnect from a mobile-friendly web interface.
- Local setup access point or optional connection to your home Wi-Fi; no cloud account required.
- Optional MQTT and Home Assistant discovery; neither is required for normal operation.
- Pair again or factory reset from the web interface.

## Hardware and operation

Use an original ESP32 with Bluetooth Classic and at least 4 MB flash (e.g. ESP32-WROOM-32). ESP32-S2, S3, C3, C6 and other chips without Classic Bluetooth are not supported. Connect the ESP32 to a dock USB port for power, or use a supply switched together with the dock. A USB data connection to the console is not required.

![SwitchWaker power-cycle and unlock workflow](docs/workflow.png)

The diagram illustrates the power-cycle workflow. Pairing is required only during initial setup; subsequent starts reconnect to the saved console. USB is used for power only, the initial HOME press is optional, and Wi-Fi remains available after Bluetooth disconnects.

This power-cycle method relies on the console waking briefly when dock power returns. It does not imply a true cold boot of a fully shut-down console. With the ESP32 continuously powered, the web interface or MQTT can request wake/standby; actual console behavior depends on its current state. SwitchWaker does not read the console's power state or verify that the HOME menu is visible.

## Initial setup

1. Flash the firmware using the browser installer or the build instructions below.
2. Join Wi-Fi **`SwitchWaker`**, password **`switchhome`**. Open the captive portal or visit **`http://192.168.4.1/`**. HTTPS sites are not redirected.
3. On the console, open **Controllers → Change Grip/Order**. In the portal, expand **Pairing & reset** and select **Start pairing**. Wait until the controller is recognized and the portal reports the saved pairing.
4. Leave the Grip/Order screen. Configure **Wake settings** and test **Wake & unlock**. Test **Standby** only while the console is awake and unlocked.
5. Power-cycle the dock and ESP32 together to test automatic wake. After the sequence, Bluetooth disconnects; the web interface stays available.

The portal's Controller controls and Connection details are collapsed by default. A command acknowledgement means it was accepted by the adapter, not that the console actually performed it. The adapter stops accepting automatic Bluetooth reconnects after a completed sequence; a new command or power cycle reopens the connection.

## Wake and standby settings

Settings are saved in NVS and applied to the next sequence. Times are milliseconds.

| Wake setting | Default | Range |
|---|---:|---|
| Automatic wake on boot | On | On/off |
| Initial HOME press | On | On/off |
| Unlock presses | 3 | 1 or 3 |
| Initial delay | 700 | 0–10,000 |
| Press duration | 75 | 30–1,000 |
| Release duration | 250 | 30–3,000 |
| Initial HOME to unlock delay | 500 | 30–10,000 |

| Standby setting | Default | Range |
|---|---:|---|
| Initial delay | 700 | 0–10,000 |
| HOME long press | 1,500 | 1,000–5,000 |
| Menu settling time | 800 | 200–10,000 |
| Navigation steps | 0 | 0–8 |
| Navigation direction | Up | Up/down |
| Delay after A | 700 | 200–5,000 |

Standby uses HOME long press, optional directional navigation, then A. Zero navigation steps assumes Sleep Mode is already selected in Quick Settings. Check this on your console before using unattended standby. No direct power-state feedback is available. If needed, adjust timings or navigation. The report task runs at 15 ms in full-report mode; actual timings include scheduling and Bluetooth delays. Sequences time out after 60 seconds and do not replay automatically after a connection loss mid-sequence.

## Wi-Fi and MQTT

| Mode | Behavior |
|---|---|
| Access Point (default) | Local setup Wi-Fi and captive DNS; `192.168.4.1` |
| Station (STA) | Joins your home Wi-Fi; AP and captive DNS are disabled |
| STA failure | Falls back to the setup AP after 30 seconds without a connection |

Set SSID, Wi-Fi password and hostname in **Network & MQTT**. Saving changed Wi-Fi settings restarts the ESP32 without intentionally running the automatic wake sequence. Rejoin your home Wi-Fi and open `http://switchwaker.local/` (or your configured hostname / router-assigned DHCP address). MQTT-only changes do not require a reboot. Empty password fields keep existing passwords unless the corresponding clear checkbox is selected.

MQTT is disabled by default and operates only on a connected STA network. Enter a broker hostname/IP, port (default 1883), and optional credentials. Enable Home Assistant discovery separately if desired. Five MQTT buttons are registered: Wake and Unlock, HOME, Standby, Reconnect, Disconnect.

The device-specific base topic is shown in the portal: `switchwaker/switchwaker_<bluetooth-mac-without-colons>` (lowercase hexadecimal). For example:

| Topic suffix | Purpose |
|---|---|
| `/command` | Publish `wake`, `home`, `standby`, `reconnect` or `disconnect` (non-retained) |
| `/result` | Command acceptance or error (not retained) |
| `/status` | Retained JSON: Bluetooth connection, pairing, reporting and sequence activity |
| `/availability` | Retained `online`/`offline` |

Example (replace the base topic and broker):

```sh
mosquitto_pub -h BROKER -t 'switchwaker/switchwaker_001122334455/command' -m wake
```

The availability topic describes the ESP32's MQTT connection, not console power. Home Assistant uses buttons rather than an on/off switch. Discovery messages are removed from the previous broker when possible; if it is unreachable, stale entities may require manual cleanup.

**Security:** HTTP and MQTT are unencrypted; the local web interface has no authentication and the setup AP password is public. Use only a trusted, isolated local network. Do not forward the portal or broker to the internet. MQTT credentials are stored in NVS and are not displayed in the portal. Do not publish retained commands.

## Pairing and recovery

- **Pair again** removes saved Bluetooth bonds and host address, retains timings and network settings, and restarts in pairing mode. Remove the old controller on the console if necessary.
- **Factory reset** also resets wake, standby, Wi-Fi and MQTT settings. Rejoin the default AP after reboot. The stable Bluetooth MAC is retained.
- To suppress automatic wake on a DevKit, hold BOOT (GPIO0) after the ESP32 starts, not while applying power/reset (that enters the serial bootloader).
- Power cycling normally preserves settings. An app-only update or a compatible normal ESP-IDF flash preserves the NVS partition; a factory image can erase it.

## Install or update from your browser

Use the [web installer](https://brunosys-ug.github.io/SwitchWaker/) in a desktop Chrome or Edge browser via HTTPS. Connect the ESP32 with a USB data cable. The installer uses [ESP Web Tools](https://esphome.github.io/esp-web-tools/) via unpkg and needs internet access. This is separate from the local offline configuration portal.

**Connect & Install is for first installations or deliberate reinstalls.** The merged factory image at offset `0x0` includes padding across NVS; it can overwrite pairing and settings even if full-chip erase is not selected. To update an existing compatible SwitchWaker installation, use the app-only binary and command displayed on the installer, or build and flash without erasing. Back up important settings before flashing. There is no OTA update support.

## Build and flash from source

Required: **ESP-IDF 6.1.1**, **Arduino-ESP32 4.0.0 as an ESP-IDF component**, ESP-MQTT 1.1.0, original ESP32. The component manager downloads the pinned dependencies; `dependencies.lock` records their resolution. A standard precompiled Arduino IDE core may lack Classic HID Device support and is not a supported build path.

On macOS or Linux:

```sh
./build.sh
./flash.sh --monitor
# Explicit serial port, if autodetection is ambiguous:
./flash.sh -p /dev/cu.usbserial-0001 --monitor
# Reset generated SDK configuration or rebuild from scratch:
./build.sh --reset-config --clean
```

Install and activate ESP-IDF with Espressif Installation Manager or the official toolchain. The scripts detect common 6.1.1 installation locations; set `SW_IDF_ACTIVATE=/path/to/activation.sh` or `IDF_PATH=/path/to/esp-idf` if necessary. `ESPPORT` or `SW_PORT` can select the serial port. Monitor speed is 115200. `flash.sh` builds first and never calls `erase-flash`.

Manual commands in an activated ESP-IDF shell:

```sh
idf.py set-target esp32
idf.py build
idf.py -p /dev/ttyUSB0 flash monitor
```

The SDK defaults enable Classic HID Device, BR/EDR and a 1 kHz FreeRTOS tick. The 4 MB partition layout includes NVS at `0x9000` and a single factory app at `0x10000`. Do not change the partition layout when preserving existing settings.

## CI and release process

One workflow (`.github/workflows/firmware.yml`) runs host tests and builds using the official ESP-IDF 6.1.1 Docker image on pushes/PRs to `main`, manual dispatch and version tags. It generates an app-only binary, merged factory binary, SHA-256 checksums, release metadata and ESP Web Tools manifest from the actual build offsets. Tagged stable releases deploy the same build to GitHub Pages and create a GitHub Release. No custom runner or PAT is required.

Repository setup: Settings → Pages → Build and deployment → GitHub Actions; allow stable `v*` tags in the `github-pages` deployment environment. Ensure repository Actions policy permits releases and Pages deployments. Only tag commits reachable from `main`. Review the licensing/provenance checklist below before making the repository or release public.

```sh
git switch main
git pull --ff-only
git tag v1.0.0
git push origin v1.0.0
```

Publish versions in increasing order; each successful tagged deployment replaces the installer site. Never reuse a release tag for a different build. Rerun a failed deployment job if necessary. The source `web/` directory alone does not include binaries or a manifest; CI generates them. The installer reports unavailable metadata until deployed.

## Tests and limitations

```sh
bash tests/run.sh
python3 tests/test-release.py
# Optional browser test (Python Playwright + Chromium installed):
python3 tests/test-portal.py --browser
python3 tests/test-web-installer.py
```

Tests cover preserved R6 HID behavior, 48-byte replies, wake and standby timing, reconnect and reset guards, network/MQTT state, portal rendering and release packaging. Host tests use mocks and do not replace firmware and hardware testing. Verify fresh pairing, repeated dock power cycles, runtime wake/standby, slot release, AP fallback, factory reset, MQTT and HA discovery before publishing. The original controller emulation is the compatibility baseline; other console models/firmware versions are not certified.

## License and trademarks

Copyright 2026 BRUNOsys. Original contributions are licensed under [Apache License 2.0](LICENSE); see [NOTICE](NOTICE). The inherited HID descriptor and protocol response data have not yet had their third-party provenance/license verified. Resolve this before public distribution. The project license does not override third-party rights.

SwitchWaker is an independent project. It is not affiliated with, endorsed by, or sponsored by Nintendo. Nintendo Switch is a trademark of Nintendo. Names are used solely to identify compatibility.
