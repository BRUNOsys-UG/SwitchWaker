#!/usr/bin/env bash
# Shared environment for build.sh and flash.sh; source only.

sw_die() { printf 'SwitchWaker: %s\n' "$*" >&2; exit 1; }

sw_init_idf() {
    local candidate export_script='' version
    if [[ -n ${SW_IDF_ACTIVATE:-} ]]; then
        [[ -f "$SW_IDF_ACTIVATE" ]] || sw_die "Activation script not found: $SW_IDF_ACTIVATE"
        export_script="$SW_IDF_ACTIVATE"
    elif ! command -v idf.py >/dev/null 2>&1 || [[ -z ${IDF_PATH:-} ]]; then
        if [[ -n ${IDF_PATH:-} ]]; then
            [[ -f "$IDF_PATH/export.sh" ]] || sw_die "No export.sh found in IDF_PATH=$IDF_PATH"
            export_script="$IDF_PATH/export.sh"
        else
            # Prefer the EIM-installed 6.1.1 over legacy installations.
            for candidate in \
                "$HOME/.espressif/tools/activate_idf_v6.1.1.sh" \
                "$HOME/.espressif/activate_idf_v6.1.1.sh" \
                "$HOME/esp/activate_idf_v6.1.1.sh" \
                "$HOME/.espressif/tools/activate_idf_6.1.1.sh" \
                "$HOME/.espressif/activate_idf_6.1.1.sh" \
                "$HOME/esp/activate_idf_6.1.1.sh" \
                "$HOME/esp/v6.1.1/esp-idf/export.sh" \
                "$HOME/.espressif/v6.1.1/esp-idf/export.sh" \
                "$HOME/esp/esp-idf/export.sh" \
                "$HOME/esp-idf/export.sh" \
                "$HOME/esp/v5.5/esp-idf/export.sh"; do
                if [[ -f "$candidate" ]]; then
                    export_script="$candidate"
                    break
                fi
            done
        fi
        [[ -n "$export_script" ]] || sw_die 'ESP-IDF not found. Activate ESP-IDF 6.1.1 in the Installation Manager, or set SW_IDF_ACTIVATE or IDF_PATH.'
    fi
    if [[ -n "$export_script" ]]; then
        # Activation scripts may reference unset variables and non-zero probes.
        local original_dir="$PWD" activation_status=0
        set +u
        # shellcheck disable=SC1090
        source "$export_script" || activation_status=$?
        set -u
        cd "$original_dir" || sw_die 'Could not restore project directory.'
        (( activation_status == 0 )) || sw_die 'Could not activate the ESP-IDF environment.'
    fi
    command -v idf.py >/dev/null 2>&1 || sw_die 'idf.py not found in PATH.'
    [[ -n ${IDF_PATH:-} ]] || sw_die 'IDF_PATH is not set after activation.'
    version=$(idf.py --version) || sw_die 'Could not determine ESP-IDF version.'
    if [[ ! "$version" =~ ESP-IDF[[:space:]]+v?6\.1\.1([[:space:]]|$) ]]; then
        sw_die "Expected ESP-IDF 6.1.1, found: $version"
    fi
    if [[ -n ${IDF_TARGET:-} && $IDF_TARGET != esp32 ]]; then
        sw_die "IDF_TARGET=$IDF_TARGET is incompatible. Only the original ESP32 with Bluetooth Classic is supported."
    fi
    export IDF_TARGET=esp32
    printf '%s\n' "$version" >&2
}

sw_select_port() {
    local p
    local -a ports=()
    if [[ -n ${SW_PORT:-} ]]; then return; fi
    if [[ -n ${ESPPORT:-} ]]; then SW_PORT=$ESPPORT; return; fi
    for p in /dev/cu.usbserial* /dev/cu.usbmodem* /dev/cu.SLAB_USBtoUART* /dev/cu.wchusbserial* /dev/ttyUSB* /dev/ttyACM*; do
        [[ -c "$p" ]] && ports+=("$p")
    done
    if (( ${#ports[@]} == 1 )); then
        SW_PORT=${ports[0]}
    elif (( ${#ports[@]} == 0 )); then
        sw_die 'No USB serial port found. Connect the ESP32 or specify --port PORT.'
    else
        printf 'Multiple USB serial ports found:\n' >&2
        printf '  %s\n' "${ports[@]}" >&2
        sw_die 'Specify --port PORT.'
    fi
}
