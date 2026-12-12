LOCAL_PATH := $(call my-dir)

# Face detection of the hammerhead image library across stream off,
# loaded as its shim
include $(CLEAR_VARS)
LOCAL_MODULE := libshim_faceproc
LOCAL_SRC_FILES := faceproc_shim.c
LOCAL_SHARED_LIBRARIES := liblog
LOCAL_CXX_STL := none
LOCAL_CFLAGS := -Wall -Werror -fvisibility=hidden
LOCAL_MODULE_TAGS := optional
LOCAL_32_BIT_ONLY := true
LOCAL_VENDOR_MODULE := true
include $(BUILD_SHARED_LIBRARY)
