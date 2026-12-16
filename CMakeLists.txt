cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(SwitchWaker)

# Arduino-ESP32 4.0.0 emits upstream warnings with ESP-IDF 6.1.1.
# Keep diagnostics visible, but do not promote Arduino warnings to errors.
# SwitchWaker and all other ESP-IDF components retain their compiler flags.
# Genuine compiler errors remain fatal.
idf_component_get_property(arduino_lib espressif__arduino-esp32 COMPONENT_LIB)
target_compile_options(${arduino_lib} PRIVATE
    -Wno-error
    -Wno-error=missing-field-initializers
    -Wno-error=cpp
)
