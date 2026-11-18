#!/bin/sh
# SPDX-License-Identifier: MIT
# LADDER's test (tests/ladder_test.c): the float-model comparison, behaviour, cost, demo WAVs (build/ladder/*.wav).
# Under UBSan first (signed overflow is undefined behaviour: any fails the run), then optimised for the timing.
set -e
cd "$(dirname "$0")/.."
mkdir -p build/ladder
python3 firmware/engines/tools/gen_engine_tables.py build/ladder/fe_tables.h
F="-std=c99 -D_DEFAULT_SOURCE -Wall -Wextra -Wno-unused-function -Wno-unused-parameter -Ibuild/ladder"
${CC:-cc} -O1 -g -fsanitize=undefined -fno-sanitize-recover=all $F -o build/ladder/ladder_ubsan tests/ladder_test.c -lm
echo "== UBSan build"
(cd build/ladder && ./ladder_ubsan > ubsan.txt) || { cat build/ladder/ubsan.txt; exit 1; }
tail -1 build/ladder/ubsan.txt
${CC:-cc} -O2 $F -o build/ladder/ladder_test tests/ladder_test.c -lm
echo "== optimised build"
(cd build/ladder && ./ladder_test)
