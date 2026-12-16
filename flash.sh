#!/usr/bin/env bash
cat <<'LOGO'
 ___ ___ _   _ _  _  ___                     ___        _ _      _ __      __    _
| _ ) _ \ | | | \| |/ _ \ ____  _ ___  ___  / __|_ __ _(_) |_ __| |\ \    / /_ _| |_____ _ _
| _ \   / |_| | .` | (_) (_-< || (_-< |___| \__ \ V  V / |  _/ _| ' \ \/\/ / _` | / / -_) '_|
|___/_|_\\___/|_|\_|\___//__/\_, /__/       |___/\_/\_/|_|\__\__|_||_\_/\_/\__,_|_\_\___|_|
                             |__/

LOGO
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")"
source scripts/idf-env.sh
monitor=0
SW_PORT=${SW_PORT:-}
while (( $# )); do
    case "$1" in
        -p|--port) [[ $# -ge 2 && -n $2 ]] || sw_die 'Missing serial port.'; SW_PORT=$2; shift;;
        --monitor) monitor=1;;
        -h|--help) echo 'Usage: ./flash.sh [-p PORT] [--monitor]'; exit 0;;
        *) sw_die "Unknown option: $1";;
    esac
    shift
done
sw_init_idf
sw_select_port
./build.sh
# Flash does not erase the NVS partition.
if (( monitor )); then idf.py -p "$SW_PORT" flash monitor; else idf.py -p "$SW_PORT" flash; fi
