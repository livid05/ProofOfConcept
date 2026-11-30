#!/bin/sh
# PC tests of the v1 firmware with gcc or clang (Linux, macOS, WSL, MSYS2).
# Logic only: nothing is flashed and no board is needed.
#   v1-logic   : key_engine.c, encoder.c, hid_report.c, link_proto.c
#   v1-app     : the whole app.c with fake clock, matrix, TMR, USB and UART
#   hw-model   : matrix_hw.c against an electrical model of the matrix
# Runs each with AddressSanitizer and UndefinedBehaviorSanitizer when the
# compiler supports them. Exit code 0 = everything passed.
set -e
cd "$(dirname "$0")/.."
CC=${CC:-cc}
OUT=build/host-tests
mkdir -p "$OUT"
FLAGS="-std=c11 -Wall -Wextra -Werror -O1 -g"
if echo 'int main(void){return 0;}' | $CC -x c - -fsanitize=address,undefined -o "$OUT/san" 2>/dev/null; then
    FLAGS="$FLAGS -fsanitize=address,undefined"
fi
S=firmware/Core/Src
$CC $FLAGS -Ifirmware/Core/Inc tests/host/harness_v1.c \
    $S/key_engine.c $S/encoder.c $S/hid_report.c $S/link_proto.c -o "$OUT/v1-logic"
"$OUT/v1-logic"
$CC $FLAGS -Itests/host/fakes_app -Ifirmware/Core/Inc tests/host/harness_app.c $S/app.c \
    $S/key_engine.c $S/encoder.c $S/hid_report.c $S/link_proto.c $S/tmr_analysis.c -o "$OUT/v1-app"
"$OUT/v1-app"
$CC $FLAGS -Itests/host/fakes -Ifirmware/Core/Inc tests/host/harness_hw.c $S/matrix_hw.c -o "$OUT/hw-model"
"$OUT/hw-model" && echo "PASS: matrix_hw.c pin mapping, one row at a time, settle time, all 65536 key patterns"
echo "ALL V1 HOST TESTS PASSED"
