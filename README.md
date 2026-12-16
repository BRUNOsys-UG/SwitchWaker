# BRUNOsys – SwitchWaker

[![License: GPL-3.0](https://img.shields.io/badge/License-GPL--3.0-blue.svg)](LICENSE) [![Firmware CI](https://github.com/BRUNOsys-UG/SwitchWaker/actions/workflows/firmware.yml/badge.svg)](https://github.com/BRUNOsys-UG/SwitchWaker/actions/workflows/firmware.yml)

Automatically unlock a docked Nintendo Switch after restoring power to the dock. The console itself wakes briefly when dock power returns; SwitchWaker does not wake the console independently. An original ESP32 emulates a Pro Controller over Bluetooth Classic, sends a configurable HOME sequence, then disconnects to free the controller slot. Wi-Fi remains available for configuration and remote commands.

**[Web installer](https://brunosys-ug.github.io/SwitchWaker/)** · **[Firmware releases](https://github.com/BRUNOsys-UG/SwitchWaker/releases)**.

## Features

- Automatic HOME/unlock sequence when power returns to the dock and ESP32, using the console's brief power-induced wake-up.
- Persistent Bluetooth pairing and automatic reconnect to the saved console.
- Optional initial HOME press followed by one or three unlock presses.
- Manual HOME/unlock and standby sequences, individual HOME presses, reconnect and disconnect from a mobile-friendly web interface (the console must be reachable over Bluetooth).
- Local setup access point or optional connection to your home Wi-Fi; no cloud account required.
- Optional MQTT and Home Assistant discovery; neither is required for normal operation.
- Pair again or factory reset from the web interface.

## Hardware and operation

Use an original ESP32 with Bluetooth Classic and at least 4 MB flash (e.g. ESP32-WROOM-32). ESP32-S2, S3, C3, C6 and other chips without Classic Bluetooth are not supported. Connect the ESP32 to a dock USB port for power, or use a supply switched together with the dock. A USB data connection to the console is not required.

![SwitchWaker power-cycle and unlock workflow](docs/workflow.png)

The power-cycle sequence is:

1. Switch off power to the dock and ESP32 together (for example, with a smart plug).
2. Switch the smart plug or other external supply back on. Restored dock power causes the console to wake briefly; the ESP32 boots.
3. SwitchWaker reconnects to the previously paired console and sends the configured HOME/unlock sequence.
4. SwitchWaker disconnects from Bluetooth to free the controller slot. Wi-Fi remains available.

Pairing is required only during initial setup. USB is used for power only. The initial HOME press is optional.

**SwitchWaker is not an independent wake-from-sleep or cold-boot solution.** It does not switch the dock's power itself. Use an external switched power supply or smart plug for the power cycle. With constant power, the web interface and MQTT can request HOME/unlock or standby sequences, but they cannot guarantee a connection to a sleeping console. SwitchWaker does not read the console's power state or verify that the HOME menu is visible.

## Install or update from your browser

Use the [web installer](https://brunosys-ug.github.io/SwitchWaker/) in a desktop Chrome or Edge browser via HTTPS. Connect the ESP32 with a USB data cable. The installer uses [ESP Web Tools](https://esphome.github.io/esp-web-tools/) via unpkg and needs internet access. This is separate from the local offline configuration portal.

**Connect & Install is for first installations or deliberate reinstalls.** The merged factory image at offset `0x0` includes padding across NVS; it can overwrite pairing and settings even if full-chip erase is not selected. To update an existing compatible SwitchWaker installation, use the app-only binary and command displayed on the installer, or build and flash without erasing. Back up important settings before flashing. There is no OTA update support.

For a source build, see the [developer documentation](docs/DEVELOPMENT.md).

## Initial setup

1. Flash the firmware using the installation instructions above.
2. Join Wi-Fi **`SwitchWaker`**, password **`switchhome`**. Open the captive portal or visit **`http://192.168.4.1/`**. HTTPS sites are not redirected.
3. On the console, open **Controllers → Change Grip/Order**. In the portal, expand **Pairing & reset** and select **Start pairing**. Wait until the controller is recognized and the portal reports the saved pairing.
4. Leave the Grip/Order screen. Configure **Unlock settings** and test the HOME/unlock sequence using **Unlock** while the console is awake and reachable. Test **Standby** only while the console is awake and unlocked.
5. Power-cycle the dock and ESP32 together to test automatic unlocking after the console wakes on power restoration. After the sequence, Bluetooth disconnects; the web interface stays available.

The portal's Controller controls and Connection details are collapsed by default. A command acknowledgement means it was accepted by the adapter, not that the console actually performed it. Unlock and Standby disconnect after their sequences; individual HOME and Reconnect commands do not. Use Disconnect to release the slot after those commands. The adapter stops accepting automatic Bluetooth reconnects after a completed sequence; a new command or power cycle reopens the connection.

## Unlock and standby settings

Settings are saved in NVS and applied to the next sequence. Times are milliseconds. Unlock sends the configured HOME sequence; it cannot independently wake a sleeping console.

| Unlock setting | Default | Range |
|---|---:|---|
| Automatic unlock on boot | On | On/off |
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

**Security:** HTTP and MQTT are unencrypted; the local web interface has no authentication and the setup AP password is public. Use only a trusted, isolated local network. Do not forward the portal or broker to the internet. MQTT credentials are stored in NVS and are not displayed in the portal.

| Mode | Behavior |
|---|---|
| Access Point (default) | Local setup Wi-Fi and captive DNS; `192.168.4.1` |
| Station (STA) | Joins your home Wi-Fi; AP and captive DNS are disabled |
| STA failure | Falls back to the setup AP after 30 seconds without a connection; retry STA by restarting or saving network settings |

Set SSID, Wi-Fi password and hostname in **Network & MQTT**. Saving changed Wi-Fi settings restarts the ESP32 without intentionally running the automatic HOME/unlock sequence. Rejoin your home Wi-Fi and open `http://switchwaker.local/` (or your configured hostname / router-assigned DHCP address). MQTT-only changes do not require a reboot. Empty password fields keep existing passwords unless the corresponding clear checkbox is selected.

MQTT is disabled by default and operates only on a connected STA network. Enter a broker hostname/IP, port (default 1883), and optional credentials. Enable Home Assistant discovery separately if desired. Five MQTT buttons are registered: Unlock, HOME, Standby, Reconnect, Disconnect. The Unlock button requests the HOME sequence; it cannot independently wake a sleeping console.

The device-specific base topic is shown in the portal: `switchwaker/switchwaker_<bluetooth-mac-without-colons>` (lowercase hexadecimal). For example:

| Topic suffix | Purpose |
|---|---|
| `/command` | Publish `wake` (Unlock), `home`, `standby`, `reconnect` or `disconnect` (non-retained) |
| `/result` | Command acceptance or error (not retained) |
| `/status` | Retained JSON: Bluetooth connection, pairing, reporting and sequence activity |
| `/availability` | Retained `online`/`offline` |

Example (replace the base topic and broker):

```sh
mosquitto_pub -h BROKER -t 'switchwaker/switchwaker_001122334455/command' -m wake
```

Do not publish retained commands. The availability topic describes the ESP32's MQTT connection, not console power. Home Assistant uses buttons rather than an on/off switch. Discovery messages are removed from the previous broker when possible; if it is unreachable, stale entities may require manual cleanup.

## Pairing and recovery

- **Pair again** removes saved Bluetooth bonds and host address, retains timings and network settings, and restarts in pairing mode. Remove the old controller on the console if necessary.
- **Factory reset** also resets unlock, standby, Wi-Fi and MQTT settings. Rejoin the default AP after reboot. The stable Bluetooth MAC is retained.
- To suppress the automatic HOME/unlock sequence on a DevKit, hold BOOT (GPIO0) after the ESP32 starts, not while applying power/reset (that enters the serial bootloader).
- Power cycling normally preserves settings. An app-only update or a compatible normal ESP-IDF flash preserves the NVS partition; a factory image can erase it.

## License and trademarks

SwitchWaker — original project concept and development: **Benedikt Hübschen (BRUNOsys)**. The combined project is licensed under the [GNU General Public License, version 3](LICENSE) (GPL-3.0-only). The inherited HID descriptor and response templates match [ESP32-Switch-Controller-Joycon](https://github.com/ghostside-net/ESP32-Switch-Controller-Joycon), licensed under GPL-3.0. See [NOTICE](NOTICE) for attribution and the exact source revision. See [third-party dependency notices](THIRD_PARTY_NOTICES.txt) for SDK license texts.

SwitchWaker is an independent project. It is not affiliated with, endorsed by, or sponsored by Nintendo. Nintendo Switch is a trademark of Nintendo. Names are used solely to identify compatibility.
