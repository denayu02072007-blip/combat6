LOCAL_PATH := $(call my-dir)
include $(CLEAR_VARS)
LOCAL_MODULE := GTASACombat
MOD_SRC := $(wildcard $(LOCAL_PATH)/mod/*.cpp)
LOCAL_SRC_FILES := main.cpp $(MOD_SRC:$(LOCAL_PATH)/%=%)
LOCAL_C_INCLUDES := $(LOCAL_PATH)
LOCAL_CFLAGS := -O2 -std=c++17 -DAML32
LOCAL_LDLIBS := -llog
include $(BUILD_SHARED_LIBRARY)
