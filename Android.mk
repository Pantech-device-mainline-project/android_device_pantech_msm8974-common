#
# Copyright (C) 2014 The LineageOS Project
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#      http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
#

LOCAL_PATH := $(call my-dir)

ifneq ($(filter ef56 ef59 ef60 ef63 ef65,$(TARGET_DEVICE)),)
# The mainline device trees build none of the downstream HALs here
ifneq ($(TARGET_PANTECH_MAINLINE),true)
include $(call all-subdir-makefiles,$(LOCAL_PATH))
else
# The makefiles that are included set LOCAL_PATH to their own directory
MSM8974_COMMON_PATH := $(LOCAL_PATH)
include $(MSM8974_COMMON_PATH)/rootdir/Android.mk
endif

endif
