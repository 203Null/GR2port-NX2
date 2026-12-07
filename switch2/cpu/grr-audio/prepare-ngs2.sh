#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -euo pipefail
adapter=$(cd "$(dirname "$0")" && pwd)
base=$(mktemp)
trap 'rm -f -- "$base"' EXIT
sed 's/\r$//' "$1" > "$base"
patch --batch --forward --fuzz=0 --reject-file=- --output "$2" "$base" \
    < <(sed 's/\r$//' "$adapter/ngs2-context-lifecycle.patch")
python3 "$adapter/patch-ngs2-vag.py" "$2" "$adapter/../../../src/core/libraries/ngs2/ngs2_vag_coefs.h"
