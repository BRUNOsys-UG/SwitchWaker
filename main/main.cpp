#include "sdkconfig.h"

#if !CONFIG_IDF_TARGET_ESP32 || !CONFIG_BT_ENABLED || !CONFIG_BT_BLUEDROID_ENABLED || !CONFIG_BT_CLASSIC_ENABLED || !CONFIG_BT_HID_ENABLED || !CONFIG_BT_HID_DEVICE_ENABLED
#error "Original ESP32 with Bluedroid Classic HID Device is required. Run ./build.sh --reset-config."
#endif
#if !CONFIG_AUTOSTART_ARDUINO || CONFIG_FREERTOS_HZ != 1000
#error "Arduino autostart and a 1000 Hz FreeRTOS tick are required."
#endif

// Arduino supplies app_main() and calls the original setup() and loop().
#include "../SwitchWaker.ino"
