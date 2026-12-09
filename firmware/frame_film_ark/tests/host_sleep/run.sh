#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
bin=$(mktemp /tmp/framefilm-ark-sleep-test.XXXXXX)
trap 'rm -f "$bin"' EXIT HUP INT TERM
for nfc in 0 1; do
  "${CC:-cc}" -std=c11 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function \
    -DSYS_NFC_ENABLE="$nfc" \
    -I"$here/stubs" \
    -I"$here/../../components/film_service/inc" \
    "$here/test_service_monitor.c" -o "$bin"
  "$bin"
done
