#!/usr/bin/env bash
# Run after a repeater build, or pass an installed rweather/Crypto directory.
set -eu
cd "$(dirname "$0")/../../.."
crypto=${1:-$(find .pio/libdeps -type d -name Crypto -print -quit)}
test -f "$crypto/Ed25519.cpp" || { echo "Expected rweather/Crypto sources" >&2; exit 1; }
testdir=test/host/advert_throttle
output=$(mktemp -d)
trap 'rm -rf "$output"' EXIT
# Compile the upstream source unchanged beside a minimal MyMesh.h so the
# quoted include resolves without a board, its radio driver or an RTC.
cp examples/simple_repeater/ChannelFilter.cpp "$output/"
printf '%s\n' '#include <helpers/RegionMap.h>' '#include <helpers/ClientACL.h>' > "$output/MyMesh.h"
"${CXX:-g++}" -std=c++17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all \
  -fno-omit-frame-pointer -ffunction-sections -fdata-sections -Wl,--gc-sections \
  -DRP2040_PLATFORM=1 -DPACKET_FILTER=1 -DPACKET_ADVERT_THROTTLE=1 \
  -I src -I examples/simple_repeater -I "$crypto" -I "$testdir" -I test/mocks \
  "$testdir/main.cpp" "$output/ChannelFilter.cpp" examples/simple_repeater/{AdvertThrottle,FilterParser}.cpp \
  src/{Utils,Packet,Mesh,Dispatcher}.cpp src/helpers/{ConfigSerializer,StaticPoolPacketManager}.cpp \
  "$crypto"/{Crypto,SHA256,SHA512,Ed25519,Curve25519,BigNumberUtil,Hash,AES128,AESCommon,BlockCipher,Cipher}.cpp \
  -o "$output/test"
"$output/test"
