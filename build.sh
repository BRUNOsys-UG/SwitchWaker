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
reset=0
clean=0
for arg in "$@"; do
    case "$arg" in
        --reset-config) reset=1;;
        --clean) clean=1;;
        -h|--help) echo 'Usage: ./build.sh [--reset-config] [--clean]'; exit 0;;
        *) sw_die "Unknown option: $arg";;
    esac
done
sw_init_idf
if (( reset )) && [[ -f sdkconfig ]]; then
    backup=$(mktemp sdkconfig.backup.XXXXXX)
    mv sdkconfig "$backup"
    echo "Previous sdkconfig saved to $backup"
fi
if (( clean )) && [[ -f build/CMakeCache.txt ]]; then idf.py fullclean; fi
idf.py reconfigure
bash scripts/check-config.sh sdkconfig
idf.py build
