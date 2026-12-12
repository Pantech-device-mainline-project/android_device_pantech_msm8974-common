OLD_LOCAL_PATH := $(LOCAL_PATH)
LOCAL_PATH := $(call my-dir)
include $(CLEAR_VARS)

LOCAL_CFLAGS+= -D_ANDROID_

LOCAL_C_INCLUDES += \
    frameworks/native/include/media/openmax \
    $(LOCAL_PATH)/inc \
    $(LOCAL_PATH)/../common \
    $(LOCAL_PATH)/../../../ \
    $(LOCAL_PATH)/../../../mm-image-codec/qexif \
    $(LOCAL_PATH)/../../../mm-image-codec/qomx_core

LOCAL_HEADER_LIBRARIES := generated_kernel_headers

ifeq ($(strip $(TARGET_USES_ION)),true)
    LOCAL_CFLAGS += -DUSE_ION
endif

LOCAL_SRC_FILES := \
    src/mm_jpeg_queue.c \
    src/mm_jpeg_exif.c \
    src/mm_jpeg.c \
    src/mm_jpeg_interface.c

LOCAL_MODULE           := libmmjpeg_interface
LOCAL_SHARED_LIBRARIES := libdl libcutils liblog libqomx_core
LOCAL_MODULE_TAGS := optional
LOCAL_PROPRIETARY_MODULE := true

ifeq ($(TARGET_PANTECH_MAINLINE),true)
# Mainline kernel: the camera uapi of the msm-3.4 kernel in place of the
# headers of the kernel, which has none, and minigbm buffers
LOCAL_HEADER_LIBRARIES := msm8974_camera_kernel_headers \
        $(filter-out msm8974_camera_kernel_headers generated_kernel_headers,$(LOCAL_HEADER_LIBRARIES))
LOCAL_CFLAGS += -DCAMERA_GRALLOC_MINIGBM
LOCAL_C_INCLUDES += external/minigbm/cros_gralloc
endif
include $(BUILD_SHARED_LIBRARY)

LOCAL_PATH := $(OLD_LOCAL_PATH)
