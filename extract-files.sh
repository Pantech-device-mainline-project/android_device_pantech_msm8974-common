#!/bin/bash
#
# Copyright (C) 2016 The LineageOS Project
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
# http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
#

set -e

# Load extractutils and do some sanity checks
MY_DIR="${BASH_SOURCE%/*}"
if [[ ! -d "$MY_DIR" ]]; then MY_DIR="$PWD"; fi

CM_ROOT="$MY_DIR"/../../..

HELPER="$CM_ROOT"/vendor/lineage/build/tools/extract_utils.sh
if [ ! -f "$HELPER" ]; then
    echo "Unable to find helper script at $HELPER"
    exit 1
fi
. "$HELPER"

if [ $# -gt 2 ]; then
    echo "$0: bad number of arguments"
    echo ""
    echo "usage: $0 [PATH_TO_EXPANDED_ROM] [PATH_TO_QC_BLOBS]"
    echo ""
    echo "If PATH_TO_EXPANDED_ROM is not specified, blobs will be extracted from"
    echo "the device using adb pull. PATH_TO_QC_BLOBS defaults to the extracted"
    echo "Nexus 5 blobs in vendor/lge/hammerhead/proprietary."
    exit 1
fi

SRC="${1:-adb}"
SRC_QC="${2:-$CM_ROOT/vendor/lge/hammerhead/proprietary}"

# Initialize the helper for common device
function blob_fixup() {
    case "${1}" in
        vendor/lib/libmmcamera2_stats_algorithm.so)
            # aec_set_roi: drop the CAMIF to preview translation of the
            # touch point (blx at 0xaa3e), which gives 0 on these devices;
            # the HAL passes the point in preview coordinates instead.
            printf '\x00\xbf\x00\xbf' | dd of="${2}" bs=1 seek=$((0xaa3e)) \
                count=4 conv=notrunc 2>/dev/null
            ;;
        vendor/lib/libmmjpeg.so)
            # Text relocations: the linker writes the code and protects it
            # back, which execmod denies. Load the code writable from the
            # start (p_flags RWX) and drop DT_TEXTREL (now DT_BIND_NOW) and
            # DF_TEXTREL, so the linker never changes its protection.
            printf '\x07' | dd of="${2}" bs=1 seek=$((0x8c)) count=1 \
                conv=notrunc 2>/dev/null
            printf '\x18' | dd of="${2}" bs=1 seek=$((0x2fb5c)) count=1 \
                conv=notrunc 2>/dev/null
            printf '\x08' | dd of="${2}" bs=1 seek=$((0x2fb68)) count=1 \
                conv=notrunc 2>/dev/null
            ;;
        vendor/firmware/libpn547_fw.so | vendor/firmware/libpn547_fw_platform.so | vendor/firmware/libpn547_pku.so)
            # Text relocations, which the linker refuses: the only one is the
            # literal of __on_dlclose that holds the address of __dso_handle.
            # Load it PC relative (ldr r0, [pc, #4]; add r0, pc, r0, literal
            # minus its own address), make the relocation R_ARM_NONE and
            # drop DT_TEXTREL (now DT_BIND_NOW) and DF_TEXTREL.
            if [ "${1##*/}" = libpn547_fw.so ]; then
                set -- "${1}" "${2}" 0x404 '\x10\x94' 0x3d0 0x10bc 0x10d0 '\x02'
            elif [ "${1##*/}" = libpn547_pku.so ]; then
                set -- "${1}" "${2}" 0x3dc '\xb8\xa4' 0x360 0xf98 0xfac '\x0a'
            else
                set -- "${1}" "${2}" 0x3dc '\x48\x1d' 0x360 0xf98 0xfac '\x0a'
            fi
            printf '\x04\x00\x9f\xe5\x00\x00\x8f\xe0' | dd of="${2}" bs=1 \
                seek=$((${3})) count=8 conv=notrunc 2>/dev/null
            printf "${4}" | dd of="${2}" bs=1 seek=$((${3} + 12)) count=2 \
                conv=notrunc 2>/dev/null
            printf '\x00' | dd of="${2}" bs=1 seek=$((${5})) count=1 \
                conv=notrunc 2>/dev/null
            printf '\x18' | dd of="${2}" bs=1 seek=$((${6})) count=1 \
                conv=notrunc 2>/dev/null
            printf "${8}" | dd of="${2}" bs=1 seek=$((${7})) count=1 \
                conv=notrunc 2>/dev/null
            ;;
        vendor/bin/mm-qcamera-daemon)
            # Its sockets in /dev/socket/cam: only init may write the root of
            # /data. The same length, the HAL connects there too.
            sed -i 's|/data/cam_socket%d|/dev/socket/cam/%d|' "${2}"
            ;;
    esac
}

setup_vendor "$DEVICE_COMMON" "$VENDOR" "$CM_ROOT" true

extract "$MY_DIR"/proprietary-files.txt "$SRC"
extract "$MY_DIR"/proprietary-files-qc.txt "$SRC_QC"

# Reinitialize the helper for device
setup_vendor "$DEVICE" "$VENDOR" "$CM_ROOT"

extract "$MY_DIR"/../$DEVICE/device-proprietary-files.txt "$SRC"

"$MY_DIR"/setup-makefiles.sh
