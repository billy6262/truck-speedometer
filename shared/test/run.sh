#!/bin/sh
# Build and run every PC test, and check that header copies match. Needs gcc/g++.
# Usage, from anywhere:  sh shared/test/run.sh
cd "$(dirname "$0")/../.." || exit 1
out=${TMPDIR:-/tmp}/speedo_tests
mkdir -p "$out"
fail=0

for sketch in SensorNode EngineNode FuelNode; do
    for h in "$sketch"/*.h; do
        cmp "$h" "shared/$(basename "$h")" || fail=1
    done
done

run() { # name, compiler command...
    name=$1
    shift
    printf '%-16s' "$name"
    if "$@" -o "$out/$name"; then
        "$out/$name" || fail=1
    else
        fail=1
    fi
}
run test_protocol gcc -std=c11 -Wall -Wextra -Ishared shared/test/test_protocol.c -lm
run test_node_a g++ -std=c++11 -Wall -DARDUINO_ARCH_ESP32 -Ishared/test/stub shared/test/test_node_a.cpp
run test_engine g++ -std=c++11 -Wall -DARDUINO_ARCH_ESP32 -Ishared/test/stub shared/test/test_engine.cpp
core=display/main/core
run test_devices gcc -std=c11 -Wall -Wextra -Ishared -I$core -Idisplay/test display/test/test_devices.c $core/devices.c -lm
run test_app gcc -std=c11 -Wall -Wextra -Wno-format-truncation -Ishared -I$core -Idisplay/test display/test/test_app.c     $core/app.c $core/gps.c $core/settings.c $core/devices.c -lm
run test_log gcc -std=c11 -Wall -Wextra -Wno-format-truncation -Ishared -I$core -Idisplay/test display/test/test_log.c $core/log_format.c $core/app.c $core/gps.c $core/settings.c $core/devices.c -lm

[ $fail = 0 ] && echo "ALL OK" || echo "FAILED"
exit $fail
