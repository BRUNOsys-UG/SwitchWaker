#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.."
python3 tests/check-r6-original.py
python3 tests/check-source.py
python3 tests/check-reply-length.py
python3 tests/test-reset.py
python3 tests/test-reconnect.py
python3 tests/test-portal.py
binary=$(mktemp)
trap 'rm -f "$binary"' EXIT
${CXX:-c++} -std=c++17 -Wall -Wextra -Werror -pedantic tests/test-wake.cpp -o "$binary"
"$binary"
${CXX:-c++} -std=c++17 -Wall -Wextra -Werror -pedantic tests/test-standby.cpp -o "$binary"
"$binary"
${CXX:-c++} -std=c++17 -Wall -Wextra -Werror -pedantic tests/test-network.cpp -o "$binary"
"$binary"
${CXX:-c++} -std=c++17 -Wall -Wextra -Werror -pedantic -Itests/mocks tests/test-network-service.cpp -o "$binary"
"$binary"
for script in build.sh flash.sh scripts/*.sh; do bash -n "$script"; done
