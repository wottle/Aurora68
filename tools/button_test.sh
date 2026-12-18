#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# button_test.sh [BUILD_DIR] - lisa.button=: the option's words and a button's debounce
# (emu68/src/psmac/psmac_button_core.c) on the host.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
B=${1:-$ROOT/mac/build}
mkdir -p "$B"
cc -std=c99 -O1 -Wall -Wextra -Werror -o "$B/button_test" "$ROOT/tools/button_test.c" "$ROOT/emu68/src/psmac/psmac_button_core.c"
"$B/button_test"
