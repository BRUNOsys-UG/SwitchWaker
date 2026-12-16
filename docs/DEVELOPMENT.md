# Development

For installation and configuration, see the [user guide](../README.md). Historical recovery notes are in [R6 development history](R6-HISTORY.md). See [release process](RELEASING.md) for CI and tagged builds.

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

## Regression tests and hardware validation

```sh
bash tests/run.sh
python3 tests/test-release.py
# Optional browser test (Python Playwright + Chromium installed):
python3 tests/test-portal.py --browser
python3 tests/test-web-installer.py
```

Tests cover preserved R6 HID behavior, 48-byte replies, unlock and standby timing, reconnect and reset guards, network/MQTT state, portal rendering and release packaging. Host tests use mocks and do not replace firmware and hardware testing. Verify fresh pairing, automatic unlocking across repeated dock power cycles, runtime HOME/unlock and standby while the console is reachable, slot release, AP fallback, factory reset, MQTT and HA discovery before publishing. The original controller emulation is the compatibility baseline; other console models/firmware versions are not certified.
