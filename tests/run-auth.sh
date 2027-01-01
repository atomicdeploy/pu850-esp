#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/.."
data="${ARDUINO_DIRECTORIES_DATA:-$HOME/.arduino15}"
core="${ESP8266_CORE:-$data/packages/esp8266/hardware/esp8266/3.1.2/cores/esp8266}"
if [[ ! -f "$core/libb64/cdecode.cpp" ]]; then
  printf '%s\n' 'Set ESP8266_CORE to the installed ESP8266 cores/esp8266 directory.' >&2
  exit 1
fi

out="$(mktemp -d)"
trap 'rm -f -- "$out/auth-test.exe"; rmdir -- "$out"' EXIT
"${CXX:-g++}" -std=c++17 -Wall -Wextra -Werror -Itests/support -I"$core" \
  tests/auth.cpp "$core/libb64/cdecode.cpp" -o "$out/auth-test.exe"
"$out/auth-test.exe"
