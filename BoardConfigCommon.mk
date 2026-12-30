#
# Copyright (C) 2016 The CyanogenMod Project
#           (C) 2017-2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
#
# The Pantech MSM8974 devices on the mainline kernel: common board configuration.
#

COMMON_PATH := device/pantech/msm8974-common

# Keeps the downstream HALs of device/pantech/msm8974-common out of the build
TARGET_PANTECH_MAINLINE := true

# Architecture
TARGET_ARCH := arm
TARGET_ARCH_VARIANT := armv7-a-neon
TARGET_CPU_ABI := armeabi-v7a
TARGET_CPU_ABI2 := armeabi
TARGET_CPU_VARIANT := generic
TARGET_CPU_VARIANT_RUNTIME := krait

TARGET_BOARD_PLATFORM := msm8974
TARGET_BOARD_PLATFORM_GPU := qcom-adreno330

# Build
BUILD_BROKEN_DUP_RULES := true
BUILD_BROKEN_ELF_PREBUILT_PRODUCT_COPY_FILES := true

# Binder: the mainline kernel only speaks the 64-bit binder protocol
TARGET_USES_64_BIT_BINDER := true

# Bootloader
TARGET_BOOTLOADER_BOARD_NAME := MSM8974
TARGET_NO_BOOTLOADER := true
TARGET_NO_RADIOIMAGE := true

# Graphics (Mesa: GLES from freedreno, Vulkan from doraji, as turnip does not
# drive the A330)
BOARD_MESA3D_USES_MESON_BUILD := true
BOARD_MESA3D_GALLIUM_DRIVERS := freedreno
BOARD_MESA3D_VULKAN_DRIVERS := doraji
# HWUI renders with Vulkan (ro.hwui.use_vulkan, set by the build system)
TARGET_USES_VULKAN := true

# Kernel (mainline)
BOARD_KERNEL_BASE := 0x00000000
BOARD_KERNEL_CMDLINE := androidboot.hardware=qcom loop.max_part=7 printk.devkmsg=on
BOARD_KERNEL_CMDLINE += androidboot.boot_devices=soc/f9824900.mmc
BOARD_KERNEL_CMDLINE += androidboot.usbcontroller=f9200000.usb
BOARD_KERNEL_CMDLINE += androidboot.init_fatal_reboot_target=recovery
# GPU microcode in /vendor/firmware
BOARD_KERNEL_CMDLINE += firmware_class.path=/vendor/firmware
# The clocks and power domains the aboot left on for the splash: the
# display still takes over what the bootloader set up
BOARD_KERNEL_CMDLINE += clk_ignore_unused pd_ignore_unused
# Most drivers are modules loaded late: do not keep the power domains of a
# clock controller on for good when one of its consumers fails to probe
BOARD_KERNEL_CMDLINE += fw_devlink.sync_state=timeout
# No kernel console: the stdout-path of the DT would put one on the UART, which
# slows printk down and starts the console shell of init. pstore still keeps
# the kernel log across a reset.
BOARD_KERNEL_CMDLINE += console=null
# A stalled CPU leaves its log in pstore and restarts the phone
BOARD_KERNEL_CMDLINE += sysctl.kernel.panic_on_rcu_stall=1
# No fbdev: nothing touches the command mode panel before the system does, so
# it keeps the bootloader logo in its own frame memory up to the boot
# animation, as on the stock kernels (no kernel log on it either)
BOARD_KERNEL_CMDLINE += drm_kms_helper.fbdev_emulation=0
# No eviction of the GPU buffers to swap: under memory pressure a submit
# waits on them to be read back, as on the ef71 where the frames of Sling
# Shot Extreme took tens of seconds. As the stock kgsl, which keeps them in
# memory.
BOARD_KERNEL_CMDLINE += msm.enable_eviction=0
BOARD_KERNEL_IMAGE_NAME := zImage
BOARD_KERNEL_PAGESIZE := 2048
# The aboot reads a QCDT dt.img, by msm-id and Pantech board-id
BOARD_KERNEL_SEPARATED_DT := true
BOARD_DTBTOOL_ARGS := -2
BOARD_MKBOOTIMG_ARGS := --ramdisk_offset 0x02000000 --tags_offset 0x01e00000
# The 7.4 kernel needs a recent clang: the clang 18 of the AOSP prebuilts
# the local manifest adds next to the clang 12 of 19.1
TARGET_KERNEL_CLANG_PATH := $(abspath prebuilts/clang/kernel/aosp/linux-x86/clang-r510928)
KERNEL_CC := CC=clang
KERNEL_LD := LLVM=1
TARGET_KERNEL_ARCH := arm
TARGET_KERNEL_SOURCE := kernel/pantech/msm8974
# ashmem is the Rust driver of the Android common kernel: without rustc and
# bindgen Kconfig drops CONFIG_RUST, and ashmem with it. The host Rust
# toolchain (rustup), overridable from the environment.
# (the EF63_ names of before are still taken)
MSM8974_RUST_TOOLCHAIN ?= $(or $(EF63_RUST_TOOLCHAIN),$(HOME)/.rustup/toolchains/stable-x86_64-unknown-linux-gnu)
MSM8974_BINDGEN ?= $(or $(EF63_BINDGEN),$(HOME)/.cargo/bin/bindgen)
MSM8974_KERNEL_HOST_FLAGS ?= $(EF63_KERNEL_HOST_FLAGS)
TARGET_KERNEL_ADDITIONAL_FLAGS := \
    RUSTC=$(MSM8974_RUST_TOOLCHAIN)/bin/rustc \
    HOSTRUSTC=$(MSM8974_RUST_TOOLCHAIN)/bin/rustc \
    RUST_LIB_SRC=$(MSM8974_RUST_TOOLCHAIN)/lib/rustlib/src/rust/library \
    BINDGEN=$(MSM8974_BINDGEN) \
    LIBCLANG_PATH=$(TARGET_KERNEL_CLANG_PATH)/lib \
    $(MSM8974_KERNEL_HOST_FLAGS)
# MSM8974_KERNEL_HOST_FLAGS: host tool overrides for the kernel build, such as
# HOSTCC=/usr/local/bin/gcc HOSTCXX=/usr/local/bin/g++ (absolute: the build
# hides the host PATH) where the prebuilt clang 12 finds no host GCC

# Display
TARGET_SCREEN_DENSITY := 480

# Dexpreopt
ifeq ($(HOST_OS),linux)
  ifneq ($(TARGET_BUILD_VARIANT),eng)
    WITH_DEXPREOPT := true
    WITH_DEXPREOPT_BOOT_IMG_AND_SYSTEM_SERVER_ONLY := true
  endif
endif

# Filesystem
TARGET_FS_CONFIG_GEN := $(COMMON_PATH)/config.fs

# HIDL
DEVICE_FRAMEWORK_COMPATIBILITY_MATRIX_FILE := \
    $(COMMON_PATH)/framework_compatibility_matrix.xml \
    vendor/lineage/config/device_framework_matrix.xml
DEVICE_MANIFEST_FILE := $(COMMON_PATH)/manifest.xml
DEVICE_MATRIX_FILE := $(COMMON_PATH)/compatibility_matrix.xml

# Power
TARGET_POWERHAL_MODE_EXT := $(COMMON_PATH)/power/power-mode.cpp

# Properties
TARGET_SYSTEM_PROP += $(COMMON_PATH)/system.prop
TARGET_VENDOR_PROP += $(COMMON_PATH)/vendor.prop

# Partitions: no vendor partition, the vendor tree lives in /system/vendor
TARGET_COPY_OUT_VENDOR := system/vendor
BOARD_FLASH_BLOCK_SIZE := 131072 # (BOARD_KERNEL_PAGESIZE * 64)
BOARD_BOOTIMAGE_PARTITION_SIZE := 33554432
BOARD_CACHEIMAGE_FILE_SYSTEM_TYPE := ext4
BOARD_CACHEIMAGE_PARTITION_SIZE := 209715200
BOARD_PERSISTIMAGE_PARTITION_SIZE := 33554432
BOARD_RECOVERYIMAGE_PARTITION_SIZE := 33554432
BOARD_SYSTEMIMAGE_PARTITION_SIZE := 2566914048
BOARD_ROOT_EXTRA_FOLDERS := persist
TARGET_USERIMAGES_USE_EXT4 := true
TARGET_USERIMAGES_USE_F2FS := true

# Camera: the hammerhead camera blobs predate the current runtime
USE_DEVICE_SPECIFIC_CAMERA := true
TARGET_NEEDS_PLATFORM_TEXT_RELOCATIONS := true
TARGET_LD_SHIM_LIBS := \
    /system/vendor/lib/libmmcamera2_sensor_modules.so|libshim_af_tune.so \
    /system/vendor/lib/libmmcamera2_isp_modules.so|libshim_isp_dual.so \
    /system/vendor/lib/libmmcamera2_imglib_modules.so|libshim_faceproc.so

# Platform
BOARD_USES_QCOM_HARDWARE := true

# Recovery
TARGET_RECOVERY_FSTAB := $(COMMON_PATH)/rootdir/etc/fstab.qcom

# RIL: libril of ril/libril
BOARD_PROVIDES_LIBRIL := true

# SELinux
include device/qcom/sepolicy-legacy-um/SEPolicy.mk
# SEPolicy.mk adds its vendor policy for the platforms it knows only, which
# msm8974 is not: add it as for msm8937, the closest one it has
BOARD_VENDOR_SEPOLICY_DIRS += \
    device/qcom/sepolicy-legacy-um \
    device/qcom/sepolicy-legacy-um/legacy/vendor/common/sysmonapp \
    device/qcom/sepolicy-legacy-um/legacy/vendor/ssg \
    device/qcom/sepolicy-legacy-um/legacy/vendor/common \
    device/qcom/sepolicy-legacy-um/legacy/vendor/msm8937
ifneq (,$(filter userdebug eng, $(TARGET_BUILD_VARIANT)))
BOARD_VENDOR_SEPOLICY_DIRS += device/qcom/sepolicy-legacy-um/legacy/vendor/test
endif
BOARD_VENDOR_SEPOLICY_DIRS += $(COMMON_PATH)/sepolicy/vendor
BOARD_VENDOR_SEPOLICY_DIRS += \
    $(COMMON_PATH)/sepolicy/vendor/minigbm_msm \
    external/minigbm/cros_gralloc/sepolicy
SYSTEM_EXT_PUBLIC_SEPOLICY_DIRS += $(COMMON_PATH)/sepolicy/public
SYSTEM_EXT_PRIVATE_SEPOLICY_DIRS += $(COMMON_PATH)/sepolicy/private

# Wi-Fi (wcn36xx over nl80211, no prima driver commands or firmware modes)
BOARD_HOSTAPD_DRIVER := NL80211
BOARD_WPA_SUPPLICANT_DRIVER := NL80211
# The country code of the framework, through nl80211
BOARD_WPA_SUPPLICANT_PRIVATE_LIB := lib_driver_cmd_msm8974
WIFI_HIDL_UNIFIED_SUPPLICANT_SERVICE_RC_ENTRY := true
WPA_SUPPLICANT_VERSION := VER_0_8_X

# Treble
PRODUCT_FULL_TREBLE_OVERRIDE := true
BOARD_VNDK_VERSION := current

-include vendor/pantech/msm8974-common/BoardConfigVendor.mk
