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
        vendor/lib/libmmcamera2_imglib_modules.so)
            # The face detection lists the buffers of a stream in an array of
            # 20 without a check, and a video stream has up to 32. Allocate,
            # clear and note the size of 32 entries of 448 bytes.
            printf '\x20' | dd of="${2}" bs=1 seek=$((0x7d10)) count=1 \
                conv=notrunc 2>/dev/null
            printf '\x60\x50' | dd of="${2}" bs=1 seek=$((0x7d14)) count=2 \
                conv=notrunc 2>/dev/null
            printf '\x60\x52' | dd of="${2}" bs=1 seek=$((0x7d42)) count=2 \
                conv=notrunc 2>/dev/null
            ;;
        vendor/lib/libmmcamera2_stats_algorithm.so)
            # aec_set_crop: the zoom window comes as 0x0 until the zoom is
            # used, and the AEC then takes the size of the preview for it, so
            # that it meters the top left corner of the sensor only. Take the
            # output size of the ISP instead (push; copy the camif window;
            # load the zoom window and the output size; replace a 0 width or
            # height; store them; return 1).
            {
                printf '\x70\xb5\x00\xf5\xfc\x53\xb1\xe8\x70\x10\xa3\xe8'
                printf '\x70\x10\xb1\xe8\x70\x10\xd1\xe9\x00\x12\x00\x2e'
                printf '\x08\xbf\x0e\x46\xbc\xf1\x00\x0f\x08\xbf\x94\x46'
                printf '\xa3\xe8\x70\x10\xc3\xe9\x00\x12\x01\x20\x70\xbd'
            } | dd of="${2}" bs=1 seek=$((0xaa80)) count=48 conv=notrunc \
                2>/dev/null
            ;;
        vendor/lib/libchromatix_*_common.so)
            ;;
        vendor/lib/libchromatix_*.so)
            # AEC: take 0.15 of the way in every frame instead of 0.6 in every
            # third, which shows as steps, except at 120 fps, and give the
            # touched region a weight of 0.8 instead of 0.4, as for the front.
            if [ "${1%hfr_120.so}" = "${1}" ]; then
                printf '\x9a\x99\x19\x3e' | dd of="${2}" bs=1 \
                    seek=$((0x1000 + 17976)) count=4 conv=notrunc 2>/dev/null
                printf '\x00\x00\x00\x00' | dd of="${2}" bs=1 \
                    seek=$((0x1000 + 20184)) count=4 conv=notrunc 2>/dev/null
            fi
            printf '\xcd\xcc\x4c\x3f' | dd of="${2}" bs=1 \
                seek=$((0x1000 + 20156)) count=4 conv=notrunc 2>/dev/null
            # The modes of the IMX135 that the Pantech library does not have:
            # exposures up to the length of their frames
            case "${1}" in
                *_imx135_hfr_60.so)
                    set -- "${1}" "${2}" 1220 5120
                    ;;
                *_imx135_hfr_120.so)
                    set -- "${1}" "${2}" 778 10240
                    ;;
                *_imx135_video_uhd.so)
                    set -- "${1}" "${2}" 2338 2560
                    ;;
            esac
            if [ $# = 4 ]; then
                python3 "$MY_DIR"/camera/sensors/tools/chromatix_exposure.py \
                    "${2}" "${3}" "${4}"
            fi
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
        vendor/firmware/libpn547_fw.so | vendor/firmware/libpn547_fw_platform.so)
            # Text relocations, which the linker refuses: the only one is the
            # literal of __on_dlclose that holds the address of __dso_handle.
            # Load it PC relative (ldr r0, [pc, #4]; add r0, pc, r0, literal
            # minus its own address), make the relocation R_ARM_NONE and
            # drop DT_TEXTREL (now DT_BIND_NOW) and DF_TEXTREL.
            if [ "${1##*/}" = libpn547_fw.so ]; then
                set -- "${1}" "${2}" 0x404 '\x10\x94' 0x3d0 0x10bc 0x10d0 '\x02'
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
