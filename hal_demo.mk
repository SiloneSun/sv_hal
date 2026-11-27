# SEE0115 SDK entry point. Host CMake remains the original test/mock demo.
EXEFILE := prog_hal_demo
APP_REL_PREFIX := bin
HAL_PLATFORM ?= sigma_308g
ifneq ($(HAL_PLATFORM),sigma_308g)
$(error hal_demo.mk supports only HAL_PLATFORM=sigma_308g; use CMake for host platforms)
endif
HAL_DEMO_ROOT := $(BUILD_TOP)/$(MODULE_PATH)
SUBDIRS := $(HAL_DEMO_ROOT)/hal $(HAL_DEMO_ROOT)/app/preview
SUBDIRS += $(HAL_DEMO_ROOT)/hal_adaptor/sigma_308g
SUBDIRS += $(HAL_DEMO_ROOT)/bsp/see0115 $(HAL_DEMO_ROOT)/bsp/see0115/calibration
INC += $(PROJ_ROOT)/release/include/isp
INC += $(ALKAID_PROJ)/release/include/isp
INC += $(HAL_DEMO_ROOT)
INC += $(BUILD_TOP)/libraries/sv/svel/sv_element
INC += $(BUILD_TOP)/libraries/sv/svel/sv_element/mp4record
INC += $(BUILD_TOP)/libraries/sv/svel/sv_element/third_party/libmov/include
INC += $(BUILD_TOP)/libraries/sv/svbs/svbase
INC += $(BUILD_TOP)/libraries/sv/3rd/3rdparty/spdlog
INC += $(BUILD_TOP)/source/internal/common
INC += $(BUILD_TOP)/applications/sv_stream_demo/camera/calibrateparams
INC += $(BUILD_TOP)/applications/sv_stream_demo/camera
INC += $(BUILD_TOP)/libraries/sv/3rd/3rdparty/libyuv/include
CODEDEFINE += -DSV_ISP_SSC379G -D__308DE_PLATFORM__ -DCONFIG_BUILD_308G
LOCAL_CXXFLAGS += -std=c++17
# Existing svel is an aggregate library. Its transitive MI dependencies remain.
LIBS += -Wl,--start-group -lsvel -lsvbs -lrgn
LIBS += -lmi_sensor -lmi_vif -lmi_isp -lmi_scl -lmi_sys -lmi_common
LIBS += -lcus3a -lispalgo -lmi_iqserver -lmi_venc -lmi_disp -lmi_rgn
LIBS += -lmi_ldc -lmi_ai -lmi_ao -lmi_hdmi -lmi_vdisp -lmi_dpu
LIBS += -lcam_os_wrapper -lcam_fs_wrapper
LIBS += -L$(BUILD_TOP)/libraries/sv/svel/sv_element/third_party/libmov/lib32 -lmov
LIBS += -L$(BUILD_TOP)/libraries/sv/3rd/3rdparty/libfaac/arm32 -lfaac
LIBS += $(BUILD_TOP)/libraries/sv/3rd/3rdparty/libyuv/arm32/libyuv.a
LIBS += -Wl,--end-group
