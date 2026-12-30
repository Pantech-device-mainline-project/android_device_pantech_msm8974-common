#
# Copyright (C) 2014 The CyanogenMod Project
#           (C) 2017-2026 The LineageOS Project
#
# SPDX-License-Identifier: Apache-2.0
#
# The Pantech MSM8974 devices on the mainline kernel: common product configuration.
#
LOCAL_PATH := device/pantech/msm8974-common

$(call inherit-product, $(SRC_TARGET_DIR)/product/emulated_storage.mk)
$(call inherit-product, frameworks/native/build/phone-xhdpi-2048-dalvik-heap.mk)

# Overlay
DEVICE_PACKAGE_OVERLAYS += \
    $(LOCAL_PATH)/overlay \
    $(LOCAL_PATH)/overlay-lineage

# Privapp permissions (of the priv-apps of the vendor tree)
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/configs/privapp-permissions-qti.xml:$(TARGET_COPY_OUT_SYSTEM)/etc/permissions/privapp-permissions-qti.xml

# IMS (VoLTE of the Korean carriers through phh IMS, from the vendor tree),
# with the libril that sets up its data calls
PRODUCT_SOONG_NAMESPACES += \
    $(LOCAL_PATH)/ril

PRODUCT_PACKAGES += \
    ims_reattach \
    msm8974_apns-conf.xml \
    privapp-permissions-me.phh.ims.xml \
    qmi_pcscf

# Boot animation
TARGET_SCREEN_HEIGHT := 1920
TARGET_SCREEN_WIDTH := 1080

# Debugfs: the legacy QCOM sepolicy still reads debugfs, which the
# restrictions neverallow
PRODUCT_SET_DEBUGFS_RESTRICTIONS := false

# Permissions
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.touchscreen.multitouch.jazzhand.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.touchscreen.multitouch.jazzhand.xml \
    frameworks/native/data/etc/android.hardware.telephony.gsm.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.telephony.gsm.xml \
    frameworks/native/data/etc/android.hardware.telephony.ims.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.telephony.ims.xml \
    frameworks/native/data/etc/android.hardware.usb.accessory.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.usb.accessory.xml \
    frameworks/native/data/etc/android.hardware.usb.host.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.usb.host.xml \
    frameworks/native/data/etc/android.hardware.bluetooth.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.bluetooth.xml \
    frameworks/native/data/etc/android.hardware.bluetooth_le.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.bluetooth_le.xml \
    frameworks/native/data/etc/android.hardware.vulkan.level-0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.level-0.xml \
    $(LOCAL_PATH)/configs/android.hardware.vulkan.version-1_2.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.version-1_2.xml \
    frameworks/native/data/etc/android.software.vulkan.deqp.level-2020-03-01.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.vulkan.deqp.level.xml \
    frameworks/native/data/etc/android.hardware.wifi.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.wifi.xml \
    frameworks/native/data/etc/android.hardware.wifi.direct.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.wifi.direct.xml \
    frameworks/native/data/etc/android.hardware.wifi.passpoint.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.wifi.passpoint.xml

# APEX
OVERRIDE_TARGET_FLATTEN_APEX := true
OVERRIDE_PRODUCT_COMPRESSED_APEX := false

# Camera: the msm8974-common camera HAL (HAL3, in the vendor camera provider)
# and the hammerhead mm-camera daemon with the Pantech sensor libraries (the
# rear ones in the device trees),
# over the camera_v2 port of the kernel
PRODUCT_PACKAGES += \
    android.hardware.camera.provider@2.4-impl \
    android.hardware.camera.provider@2.4-service \
    camera.device@3.2-impl \
    camera.msm8974 \
    libmmcamera_interface \
    libmmjpeg_interface \
    libqomx_core \
    libmmcamera_s5k6b2yx \
    libshim_af_tune \
    libshim_isp_dual \
    libshim_faceproc \
    libstdc++.vendor

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.camera.flash-autofocus.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.camera.flash-autofocus.xml \
    frameworks/native/data/etc/android.hardware.camera.front.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.camera.front.xml \
    device/pantech/msm8974-common/configs/media_profiles_V1_0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_profiles_V1_0.xml

# Video: the Venus H.264 encoder of the mainline kernel through the V4L2
# Codec2 HAL, which the camera records through
PRODUCT_SOONG_NAMESPACES += external/v4l2_codec2

PRODUCT_COPY_FILES += \
    device/pantech/msm8974-common/configs/media_codecs_c2_venus.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_c2.xml \
    device/pantech/msm8974-common/configs/seccomp/android.hardware.media.c2-extended-seccomp_policy:$(TARGET_COPY_OUT_VENDOR)/etc/seccomp_policy/android.hardware.media.c2-extended-seccomp_policy

PRODUCT_PACKAGES += \
    android.hardware.media.c2@1.2-service-v4l2 \
    libavservices_minijail.vendor \
    libc2plugin_store

# Features the device cannot back yet
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/configs/msm8974-unavailable-features.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/msm8974-unavailable-features.xml

# Audio: TinyHAL plays through the Q6 front end MultiMedia1 of the ADSP into
# the WCD9320 on SLIMbus; audio.msm8974.xml holds its mixer paths. Only the
# loudspeaker so far, the software effects of AOSP
PRODUCT_SOONG_NAMESPACES += \
    external/tinyhal

PRODUCT_PACKAGES += \
    android.hardware.audio@7.0-impl \
    android.hardware.audio.effect@7.0-impl \
    android.hardware.audio.service \
    audio.primary.tinyhal \
    audio.r_submix.default \
    audio.usb.default \
    libaudioroute \
    libaudio-resampler

PRODUCT_COPY_FILES += \
    frameworks/av/media/libeffects/data/audio_effects.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_effects.xml \
    $(LOCAL_PATH)/audio/audio.msm8974.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio.msm8974.xml \
    $(LOCAL_PATH)/audio/audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_policy_configuration.xml \
    $(LOCAL_PATH)/audio/primary_audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/primary_audio_policy_configuration.xml \
    frameworks/av/services/audiopolicy/config/r_submix_audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/r_submix_audio_policy_configuration.xml \
    frameworks/av/services/audiopolicy/config/usb_audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/usb_audio_policy_configuration.xml \
    frameworks/av/services/audiopolicy/config/audio_policy_volumes.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_policy_volumes.xml \
    frameworks/av/services/audiopolicy/config/default_volume_tables.xml:$(TARGET_COPY_OUT_VENDOR)/etc/default_volume_tables.xml

# Bluetooth: the AOSP Linux HAL drives the WCN3680 through the btqcomsmd
# hci0, whose public address bdaddr sets from the serial number
PRODUCT_PACKAGES += \
    android.hardware.bluetooth@1.1-service.btlinux \
    bdaddr

# Display (mainline: DRM/KMS through drm_hwcomposer, buffers from minigbm,
# GPU through Mesa freedreno)
PRODUCT_PACKAGES += \
    android.hardware.graphics.composer@2.4-service \
    hwcomposer.drm \
    android.hardware.graphics.allocator@4.0-service.minigbm_msm \
    android.hardware.graphics.mapper@4.0-impl.minigbm_msm \
    gralloc.minigbm_msm \
    mesa3d \
    vulkan.doraji \
    android.frameworks.displayservice@1.0.vendor

# Gatekeeper
PRODUCT_PACKAGES += \
    android.hardware.gatekeeper@1.0-service.software

# GPS: libloc_api_v02 of the vendor tree reaches the location service of the
# modem through qrtr-msm-ipc
PRODUCT_PACKAGES += \
    android.hardware.gnss@1.0-impl.legacy \
    android.hardware.gnss@1.0-service.legacy \
    libgps.utils \
    gps.msm8974

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.location.gps.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.location.gps.xml \
    $(LOCAL_PATH)/gps/etc/flp.conf:system/etc/flp.conf \
    $(LOCAL_PATH)/gps/etc/gps.conf:system/etc/gps.conf \
    $(LOCAL_PATH)/gps/etc/izat.conf:system/etc/izat.conf \
    $(LOCAL_PATH)/gps/etc/sap.conf:system/etc/sap.conf

# Health
PRODUCT_PACKAGES += \
    android.hardware.health@2.1-impl \
    android.hardware.health@2.1-impl.recovery \
    android.hardware.health@2.1-service

# HIDL
PRODUCT_PACKAGES += \
    android.hidl.base@1.0 \
    android.hidl.base@1.0.vendor \
    android.hidl.manager@1.0 \
    libhidltransport \
    libhidltransport.vendor \
    libhwbinder \
    libhwbinder.vendor

# T-DMB: the TV/radio app, its JNI library and the VisualOn audio decoders
PRODUCT_PACKAGES += \
    Dmb

# Init
PRODUCT_PACKAGES += \
    init.msm8974.wlan_mac.sh \
    init.qcom.rc \
    init.qcom.usb.rc \
    init.recovery.qcom.rc \
    ueventd.qcom.rc \
    fstab.qcom \
    fstab.qcom_ramdisk \
    fstab.zram.2 \
    fstab.zram.4 \
    fstab.zram.6 \
    fstab.zram.8

# Keylayout
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/keylayout/fpc1080.kl:$(TARGET_COPY_OUT_VENDOR)/usr/keylayout/fpc1080.kl \
    $(LOCAL_PATH)/keylayout/gpio-keys.kl:$(TARGET_COPY_OUT_VENDOR)/usr/keylayout/gpio-keys.kl

# KeyMint (software, mainline has no QSEECom)
PRODUCT_PACKAGES += \
    android.hardware.security.keymint-service

# NFC: the PN547 behind the pn54x HAL of the vendor tree (nfc_nci.msm8974,
# which loads the libpn547 firmware), through the passthrough HIDL service
PRODUCT_PACKAGES += \
    android.hardware.nfc@1.0-impl \
    android.hardware.nfc@1.0-service \
    com.android.nfc_extras \
    NfcNci \
    Tag

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.nfc.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.nfc.xml \
    frameworks/native/data/etc/android.hardware.nfc.hce.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.nfc.hce.xml \
    frameworks/native/data/etc/com.android.nfc_extras.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/com.android.nfc_extras.xml \
    frameworks/native/data/etc/com.nxp.mifare.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/com.nxp.mifare.xml

# Power: the framework matrix requires the HAL, without which the system warns
# of an internal problem at every boot
PRODUCT_PACKAGES += \
    android.hardware.power-service-qti

# Resolution
PRODUCT_AAPT_CONFIG := normal
PRODUCT_AAPT_PREF_CONFIG := xxhdpi

# Sensors: the sensor daemon of the vendor tree reaches the SSC of the ADSP
# through qrtr-msm-ipc, and its HAL goes behind the default HIDL service
PRODUCT_PACKAGES += \
    android.hardware.sensors@1.0-impl \
    android.hardware.sensors@1.0-service

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.sensor.accelerometer.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.accelerometer.xml \
    frameworks/native/data/etc/android.hardware.sensor.compass.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.compass.xml \
    frameworks/native/data/etc/android.hardware.sensor.gyroscope.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.gyroscope.xml \
    frameworks/native/data/etc/android.hardware.sensor.light.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.light.xml \
    frameworks/native/data/etc/android.hardware.sensor.proximity.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.proximity.xml

# USB
PRODUCT_PACKAGES += \
    android.hardware.usb@1.0-service.basic

# Vibrator: the one of the PM8941, as a force feedback input device
PRODUCT_PACKAGES += \
    android.hardware.vibrator-service.msm8974

# Wi-Fi: wcn36xx over nl80211, with the default Wi-Fi HAL and a vendor HAL
# of our own through which the framework sets the country code
PRODUCT_PACKAGES += \
    android.hardware.wifi@1.0-service \
    hostapd \
    libwpa_client \
    wifi_vendor_hal_msm8974.xml \
    wificond \
    wpa_supplicant

# The driver commands of wpa_supplicant (BOARD_WPA_SUPPLICANT_PRIVATE_LIB),
# built with CFI as wpa_supplicant is, which calls into them
PRODUCT_CFI_INCLUDE_PATHS += \
    device/pantech/msm8974-common/wifi/wpa_supplicant_8_lib

# The calibration of the WCN3680 of the vendor tree, which wcn36xx loads
# from the firmware path
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/wifi/p2p_supplicant_overlay.conf:$(TARGET_COPY_OUT_VENDOR)/etc/wifi/p2p_supplicant_overlay.conf \
    $(LOCAL_PATH)/wifi/wpa_supplicant.conf:$(TARGET_COPY_OUT_VENDOR)/etc/wifi/wpa_supplicant.conf \
    $(LOCAL_PATH)/wifi/wpa_supplicant_overlay.conf:$(TARGET_COPY_OUT_VENDOR)/etc/wifi/wpa_supplicant_overlay.conf \
    $(LOCAL_PATH)/wifi/WCNSS_qcom_wlan_nv.bin:$(TARGET_COPY_OUT_VENDOR)/firmware/wlan/prima/WCNSS_qcom_wlan_nv.bin

PRODUCT_PACKAGES += \
    WifiOverlay \
    TetheringConfigOverlay

PRODUCT_SOONG_NAMESPACES += \
    $(LOCAL_PATH)/rro_overlays

# zram: its size (persist.sys.zram_size) and use, in Settings > System
PRODUCT_PACKAGES += \
    ZramSettings

# Modem: the EFS it reads through rmtfs, the files it fetches by TFTP, and
# the tool that lists its QMI services
PRODUCT_SOONG_NAMESPACES += \
    hardware/mainline/qcom

PRODUCT_PACKAGES += \
    qrtr-lookup \
    rmtfs \
    tqftpserv

# Fingerprint: the sensor (FPC1080) is in the back cover that is sold with it.
# The HAL of msm8974-common reads the frames of a swipe from /dev/fpc1080 and
# has the engine of the vendor match them; the two libraries stand in for the
# ones of the system that the engine links against.
PRODUCT_PACKAGES += \
    android.hardware.biometrics.fingerprint@2.1-service \
    fingerprint.msm8974 \
    libjnigraphics_fpc1080_msm8974 \
    libnativehelper_fpc1080_msm8974

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.fingerprint.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.fingerprint.xml

# RIL: the RIL of the vendor and qmuxd, which carries its QMI to the control
# ports of the modem (the smd_pkt devices of the kernel). libmedia_ril_msm8974
# stands in for the libmedia.so of the system that the RIL links against.
# netmgrd sets up the data devices (rmnet0-7 of BAM-DMUX, with the ioctls of
# the rmnet driver of the vendor); librmnetctl_msm8974 has the symbols of the
# rmnet_data library it links against and does not use here.
PRODUCT_PACKAGES += \
    libmedia_ril_msm8974 \
    librmnetctl_msm8974

# Time: the RTC of the PMIC cannot be set from Linux, so TimeKeep keeps the
# offset of the time from it and timekeep puts the time back at boot
PRODUCT_PACKAGES += \
    timekeep \
    TimeKeep

# Call the proprietary setup
$(call inherit-product-if-exists, vendor/pantech/msm8974-common/msm8974-common-vendor.mk)
