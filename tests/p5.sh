#!/bin/sh
# SPDX-License-Identifier: MIT
# P5 test (tests/p5_test.c): presets and corners, SYNC / PMOD / XMOD, cost, demo WAVs (build/p5/*.wav).
# Under UBSan first (signed overflow is undefined behaviour: any fails the run), then optimised for the timing.
set -e
cd "$(dirname "$0")/.."
mkdir -p build/p5
python3 firmware/engines/tools/gen_engine_tables.py build/p5/fe_tables.h
F="-std=c99 -D_DEFAULT_SOURCE -Wall -Wextra -Wno-unused-function -Wno-unused-parameter -Ibuild/p5"
${CC:-cc} -O1 -g -fsanitize=undefined -fno-sanitize-recover=all $F -o build/p5/p5_ubsan tests/p5_test.c -lm
echo "== UBSan build"
(cd build/p5 && ./p5_ubsan > ubsan.txt) || { cat build/p5/ubsan.txt; exit 1; }
tail -1 build/p5/ubsan.txt
${CC:-cc} -O2 $F -o build/p5/p5_test tests/p5_test.c -lm
echo "== optimised build"
(cd build/p5 && ./p5_test)
