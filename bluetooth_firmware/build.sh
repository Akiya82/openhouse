#!/bin/sh
# Builds the openhouse Bluetooth app for 1.0 base stations (BCM20736) with the WICED Smart SDK
# 2.2.3 (default ~/wiced-smart-sdk-2.2.3, or WICED_SDK=...). Output: build/openhouse_bs.ota.bin,
# for tools/bs_ota.py.
set -e
here=$(cd "$(dirname "$0")" && pwd)
sdk=${WICED_SDK:-$HOME/wiced-smart-sdk-2.2.3}
rm -rf "$sdk/Apps/openhouse_bs"
cp -r "$here/openhouse_bs" "$sdk/Apps/openhouse_bs"
# The OTA upgrade service is the SDK's own (Broadcom's licence: not in this repo), unchanged.
for f in ws_upgrade.c ws_upgrade.h ws_upgrade_ota.c ws_upgrade_ota.h; do
  cp "$sdk/Apps/ota_firmware_upgrade/$f" "$sdk/Apps/openhouse_bs/$f"
done
cd "$sdk"
rm -rf build/openhouse_bs-*
./make openhouse_bs-BCM920736TAG_Q32 build
out=build/openhouse_bs-BCM920736TAG_Q32-rom-ram-Wiced-release
mkdir -p "$here/build"
cp "$out/openhouse_bs-BCM920736TAG_Q32-rom-ram-Wiced-release.ota.bin" "$here/build/openhouse_bs.ota.bin"
ls -l "$here/build/openhouse_bs.ota.bin"
