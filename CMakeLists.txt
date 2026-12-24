cmake_minimum_required(VERSION 3.16)

project(hal_demo LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 平台选择只影响构建，HAL 和 App 不包含芯片选择逻辑。
set(HAL_PLATFORM "sigma_308" CACHE STRING "Target HAL platform")
set_property(CACHE HAL_PLATFORM PROPERTY STRINGS sigma_308 hisi test)
if(HAL_PLATFORM STREQUAL "sigma_308")
    set(HAL_PLATFORM_DIR "hal_adaptor/sigma")
elseif(HAL_PLATFORM STREQUAL "hisi")
    set(HAL_PLATFORM_DIR "hal_adaptor/hisi")
elseif(HAL_PLATFORM STREQUAL "test")
    set(HAL_PLATFORM_DIR "hal_adaptor/test")
else()
    message(FATAL_ERROR "Unsupported HAL_PLATFORM: ${HAL_PLATFORM}")
endif()
message(STATUS "HAL platform: ${HAL_PLATFORM}")

option(SV_HAL_ENABLE_WEB "Enable optional browser camera control" OFF)
option(SV_HAL_ENABLE_HID "Enable optional SNH/1 USB HID control" OFF)
option(SV_HAL_ENABLE_UVC "Enable optional UVC video service" OFF)
option(SV_HAL_ENABLE_UAC "Enable optional USB microphone service" OFF)

set(HAL_SOURCE_FILES)
set(HAL_HEADER_FILES)
set(HAL_INCLUDE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}")

set(HAL_MODULE_DIRS app hal "${HAL_PLATFORM_DIR}" utils)
if(HAL_PLATFORM STREQUAL "sigma_308")
    list(APPEND HAL_MODULE_DIRS hal_adaptor/zhiyun bsp/308g/gimbal)
    list(APPEND HAL_SOURCE_FILES "${CMAKE_CURRENT_SOURCE_DIR}/bsp/308g/preview_layout.cpp")
endif()
if(HAL_PLATFORM STREQUAL "test")
    list(APPEND HAL_MODULE_DIRS bsp/test)
endif()
foreach(module IN LISTS HAL_MODULE_DIRS)
    set(module_dir "${CMAKE_CURRENT_SOURCE_DIR}/${module}")
    file(GLOB_RECURSE module_sources CONFIGURE_DEPENDS
        "${module_dir}/*.c"
        "${module_dir}/*.cpp"
    )
    file(GLOB_RECURSE module_headers CONFIGURE_DEPENDS
        "${module_dir}/*.h"
    )
    # Web不参与通用app递归收集，由可选独立目标管理。
    list(FILTER module_sources EXCLUDE REGEX "/app/web/")
    list(FILTER module_headers EXCLUDE REGEX "/app/web/")
    list(FILTER module_sources EXCLUDE REGEX "/app/uvc/")
    list(FILTER module_sources EXCLUDE REGEX "/sigma/uvc/")
    list(FILTER module_sources EXCLUDE REGEX "/sigma/audio/")
    list(FILTER module_headers EXCLUDE REGEX "/app/uvc/")
    list(FILTER module_sources EXCLUDE REGEX "/app/hid/")
    list(FILTER module_headers EXCLUDE REGEX "/app/hid/")
    list(APPEND HAL_SOURCE_FILES ${module_sources})
    list(APPEND HAL_HEADER_FILES ${module_headers})
    list(APPEND HAL_INCLUDE_DIRS "${module_dir}")
    foreach(header IN LISTS module_headers)
        get_filename_component(header_dir "${header}" DIRECTORY)
        list(APPEND HAL_INCLUDE_DIRS "${header_dir}")
    endforeach()
endforeach()

list(REMOVE_DUPLICATES HAL_INCLUDE_DIRS)

find_package(Threads REQUIRED)

# 独立日志模块仅在实现文件中使用本地spdlog，公共头不传播第三方类型。
list(REMOVE_ITEM HAL_SOURCE_FILES "${CMAKE_CURRENT_SOURCE_DIR}/utils/logging.cpp")
add_library(sv_hal_logging STATIC utils/logging.cpp)
target_include_directories(sv_hal_logging BEFORE PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/spdlog/include")
target_link_libraries(sv_hal_logging PRIVATE Threads::Threads)

# 测试执行器与Web独立；关闭Web也可由其他协议接入。
list(FILTER HAL_SOURCE_FILES EXCLUDE REGEX "/app/testing/")
add_library(sv_hal_testing STATIC
    app/testing/test_actions.cpp
    app/testing/test_control.cpp
    app/testing/test_runner.cpp
    app/testing/test_recording_files.cpp)
target_include_directories(sv_hal_testing PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(sv_hal_testing PRIVATE Threads::Threads sv_hal_logging)

add_executable(hal_demo ${HAL_SOURCE_FILES} ${HAL_HEADER_FILES})
target_include_directories(hal_demo PRIVATE ${HAL_INCLUDE_DIRS})
target_link_libraries(hal_demo PRIVATE Threads::Threads sv_hal_logging sv_hal_testing)

if(SV_HAL_ENABLE_WEB)
    add_library(sv_hal_web STATIC app/web/web_server.cpp)
    target_include_directories(sv_hal_web PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/cpp-httplib")
    target_link_libraries(sv_hal_web PRIVATE Threads::Threads sv_hal_logging sv_hal_testing)
    target_compile_definitions(hal_demo PRIVATE SV_HAL_ENABLE_WEB=1)
    target_link_libraries(hal_demo PRIVATE sv_hal_web)
endif()

# HID独立于HTTP/Web；关闭开关时不收集其源码或JSON依赖。
if(SV_HAL_ENABLE_HID)
    add_library(sv_hal_hid STATIC
        app/hid/hid_protocol.cpp app/hid/hid_json.cpp
        app/hid/hid_app_endpoint.cpp app/hid/hid_service.cpp
        app/hid/posix_hid_channel.cpp third_party/cjson/cJSON.c)
    target_include_directories(sv_hal_hid PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_definitions(sv_hal_hid PRIVATE CJSON_NESTING_LIMIT=16)
    target_link_libraries(sv_hal_hid PRIVATE Threads::Threads sv_hal_logging m)
    target_compile_definitions(hal_demo PRIVATE SV_HAL_ENABLE_HID=1)
    target_link_libraries(hal_demo PRIVATE sv_hal_hid)
endif()

if(SV_HAL_ENABLE_UVC)
    if(NOT HAL_PLATFORM STREQUAL "sigma_308")
        message(FATAL_ERROR "UVC backend requires sigma_308")
    endif()
    target_sources(hal_demo PRIVATE app/uvc/uvc_protocol_adapter.cpp app/uvc/uvc_controls.cpp
        hal_adaptor/sigma/uvc/sigma_308_uvc.cpp
        bsp/308g/uvc/runtime.cpp bsp/308g/uvc/stream_sink.cpp bsp/308g/uvc/frame_queue.cpp
        bsp/308g/uvc/sdk/ss_uvc.c)
    target_compile_definitions(hal_demo PRIVATE SV_HAL_ENABLE_UVC=1 _DEFAULT_SOURCE)
    target_link_libraries(hal_demo PRIVATE m)
endif()

if(SV_HAL_ENABLE_UAC)
    if(NOT HAL_PLATFORM STREQUAL "sigma_308")
        message(FATAL_ERROR "SV_HAL_ENABLE_UAC requires HAL_PLATFORM=sigma_308")
    endif()
    get_filename_component(UAC_SDK "${CMAKE_CURRENT_SOURCE_DIR}/../../../../common/ss_uac" ABSOLUTE)
    target_sources(hal_demo PRIVATE hal_adaptor/sigma/audio/sigma_308_audio.cpp
        bsp/308g/audio/mic_capture.cpp bsp/308g/audio/uac_runtime.cpp
        bsp/308g/audio/alsa_pcm.c bsp/308g/audio/alsa_mixer.c bsp/308g/audio/alsa_limits.c
        bsp/308g/recording/av_recorder.cpp bsp/308g/recording/mp4_muxer.cpp)
    target_include_directories(hal_demo PRIVATE "${UAC_SDK}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../../libraries/sv/3rd/3rdparty/libfaac/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../../libraries/sv/svel/sv_element/third_party/libmov/include")
    target_compile_definitions(hal_demo PRIVATE SV_HAL_ENABLE_UAC=1 _DEFAULT_SOURCE)
    target_link_directories(hal_demo PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../../libraries/sv/3rd/3rdparty/libfaac/arm32"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../../libraries/sv/3rd/3rdparty/libmov/arm32")
    target_link_libraries(hal_demo PRIVATE mi_ai faac mov)
endif()

include(CTest)
if(BUILD_TESTING AND HAL_PLATFORM STREQUAL "test")
    add_executable(av_recording_runtime_test tests/av_recording_runtime_test.cpp bsp/308g/recording/av_recorder.cpp)
    target_include_directories(av_recording_runtime_test BEFORE PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/av_recording_stubs" "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(av_recording_runtime_test PRIVATE Threads::Threads sv_hal_logging)
    add_test(NAME av_recording_runtime COMMAND av_recording_runtime_test)
    set_tests_properties(av_recording_runtime PROPERTIES TIMEOUT 10)
    add_executable(av_recording_pipeline_test tests/av_recording_pipeline_test.cpp
        hal/hal_pipeline_av_recording.cpp hal/hal_node_factory.cpp hal/hal_base_node.cpp
        hal/hal_node_identity.cpp hal/hal_pipeline.cpp hal/hal_pipeline_resources.cpp hal/hal_pipeline_reconfiguration.cpp)
    target_include_directories(av_recording_pipeline_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(av_recording_pipeline_test PRIVATE Threads::Threads sv_hal_logging)
    add_test(NAME av_recording_pipeline COMMAND av_recording_pipeline_test)
    add_executable(uac_service_test tests/uac_service_test.cpp app/audio/uac_service.cpp
        hal/hal_pipeline_audio.cpp hal/hal_node_factory.cpp hal/hal_base_node.cpp
        hal/hal_node_identity.cpp hal/hal_pipeline.cpp hal/hal_pipeline_resources.cpp
        hal/hal_pipeline_reconfiguration.cpp)
    target_include_directories(uac_service_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(uac_service_test PRIVATE Threads::Threads sv_hal_logging)
    add_test(NAME uac_service COMMAND uac_service_test)
    set_tests_properties(uac_service PROPERTIES TIMEOUT 10)

    add_executable(logging_test tests/logging_test.cpp)
    target_include_directories(logging_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(logging_test PRIVATE sv_hal_logging Threads::Threads)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9)
        target_link_libraries(logging_test PRIVATE stdc++fs)
    endif()
    add_test(NAME logging COMMAND logging_test)
    set_tests_properties(logging PROPERTIES TIMEOUT 30)

    add_executable(test_sensor_test
        tests/test_sensor_test.cpp
        hal/hal_node_factory.cpp
        hal_adaptor/test/test_factory.cpp
        hal_adaptor/test/test_isp.cpp
        hal_adaptor/test/test_scl.cpp
        bsp/test/scl.cpp
        bsp/test/isp.cpp
        hal/hal_base_node.cpp
        hal/hal_pipeline.cpp
        hal/hal_pipeline_reconfiguration.cpp
        hal/hal_node_identity.cpp
        hal/hal_pipeline_resources.cpp
        hal_adaptor/test/test_sensor.cpp
        bsp/test/color_sensor.cpp
        bsp/test/node.cpp
        bsp/test/file_save.cpp
    )
    target_include_directories(test_sensor_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(test_sensor_test PRIVATE Threads::Threads sv_hal_logging)
    add_test(NAME test_pipeline COMMAND test_sensor_test)
    set_tests_properties(test_pipeline PROPERTIES TIMEOUT 15)

    add_executable(bsp_isp_test
        tests/bsp_isp_test.cpp
        bsp/test/isp.cpp
        bsp/test/node.cpp
        bsp/test/color_sensor.cpp
        bsp/test/file_save.cpp
    )
    target_include_directories(bsp_isp_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(bsp_isp_test PRIVATE Threads::Threads sv_hal_logging)
    add_test(NAME bsp_isp COMMAND bsp_isp_test)
    set_tests_properties(bsp_isp PROPERTIES TIMEOUT 10)

    add_executable(bsp_scl_test
        tests/bsp_scl_test.cpp
        bsp/test/scl.cpp
        bsp/test/node.cpp
        bsp/test/color_sensor.cpp
        bsp/test/file_save.cpp
    )
    target_include_directories(bsp_scl_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(bsp_scl_test PRIVATE Threads::Threads sv_hal_logging)
    add_test(NAME bsp_scl COMMAND bsp_scl_test)
    set_tests_properties(bsp_scl PROPERTIES TIMEOUT 10)
endif()

if(BUILD_TESTING)
    add_executable(preview_layout_test tests/preview_layout_test.cpp bsp/308g/preview_layout.cpp)
    target_include_directories(preview_layout_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME preview_layout COMMAND preview_layout_test)
    add_executable(uvc_service_test tests/uvc_service_test.cpp app/uvc/uvc_protocol_adapter.cpp app/uvc/uvc_controls.cpp)
    target_include_directories(uvc_service_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(uvc_service_test PRIVATE Threads::Threads sv_hal_logging)
    add_test(NAME uvc_service COMMAND uvc_service_test)
    add_executable(uvc_controls_test tests/uvc_controls_test.cpp
        app/uvc/uvc_protocol_adapter.cpp app/uvc/uvc_controls.cpp)
    target_include_directories(uvc_controls_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(uvc_controls_test PRIVATE Threads::Threads sv_hal_logging)
    add_test(NAME uvc_controls COMMAND uvc_controls_test)

    set_tests_properties(uvc_service PROPERTIES TIMEOUT 10)
    add_executable(uvc_frame_queue_test tests/uvc_frame_queue_test.cpp bsp/308g/uvc/frame_queue.cpp)
    target_include_directories(uvc_frame_queue_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(uvc_frame_queue_test PRIVATE Threads::Threads)
    add_test(NAME uvc_frame_queue COMMAND uvc_frame_queue_test)
    add_executable(hid_protocol_test tests/hid_protocol_test.cpp app/hid/hid_protocol.cpp)
    target_include_directories(hid_protocol_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME hid_protocol COMMAND hid_protocol_test)
    if(SV_HAL_ENABLE_HID)
        add_executable(hid_app_endpoint_test tests/hid_app_endpoint_test.cpp)
        target_include_directories(hid_app_endpoint_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
        target_link_libraries(hid_app_endpoint_test PRIVATE sv_hal_hid)
        add_test(NAME hid_app_endpoint COMMAND hid_app_endpoint_test)
        add_executable(hid_service_test tests/hid_service_test.cpp)
        target_include_directories(hid_service_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
        target_link_libraries(hid_service_test PRIVATE sv_hal_hid Threads::Threads)
        add_test(NAME hid_service COMMAND hid_service_test)
        set_tests_properties(hid_service PROPERTIES TIMEOUT 10)
    endif()
    add_executable(gimbal_protocol_test tests/gimbal_protocol_test.cpp bsp/308g/gimbal/zhiyun_protocol.cpp)
    target_include_directories(gimbal_protocol_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME gimbal_protocol COMMAND gimbal_protocol_test)
    add_executable(gimbal_serial_test tests/gimbal_serial_test.cpp
        bsp/308g/gimbal/zhiyun_serial.cpp bsp/308g/gimbal/zhiyun_protocol.cpp)
    target_include_directories(gimbal_serial_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(gimbal_serial_test PRIVATE Threads::Threads sv_hal_logging)
    add_test(NAME gimbal_serial COMMAND gimbal_serial_test)
    set_tests_properties(gimbal_serial PROPERTIES TIMEOUT 10)
    add_executable(zhiyun_gimbal_test tests/zhiyun_gimbal_test.cpp
        hal_adaptor/zhiyun/zhiyun_gimbal.cpp bsp/308g/gimbal/zhiyun_serial.cpp bsp/308g/gimbal/zhiyun_protocol.cpp)
    target_include_directories(zhiyun_gimbal_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(zhiyun_gimbal_test PRIVATE Threads::Threads sv_hal_logging)
    add_test(NAME zhiyun_gimbal COMMAND zhiyun_gimbal_test)
    set_tests_properties(zhiyun_gimbal PROPERTIES TIMEOUT 10)
    add_executable(application_controller_test tests/application_controller_test.cpp
        app/control/application_controller.cpp app/gimbal/gimbal_controller.cpp)
    target_include_directories(application_controller_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(application_controller_test PRIVATE Threads::Threads sv_hal_logging)
    add_test(NAME application_controller COMMAND application_controller_test)
    set_tests_properties(application_controller PROPERTIES TIMEOUT 10)
    add_executable(gimbal_controller_test tests/gimbal_controller_test.cpp app/gimbal/gimbal_controller.cpp)
    target_include_directories(gimbal_controller_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(gimbal_controller_test PRIVATE Threads::Threads sv_hal_logging)
    add_test(NAME gimbal_controller COMMAND gimbal_controller_test)
    set_tests_properties(gimbal_controller PROPERTIES TIMEOUT 10)
    # 不依赖SDK，用protected虚接口与真实文件验证单节点访问桥不触碰旁路。
    add_executable(single_element_control_test
        tests/single_element_control_test.cpp
        bsp/308g/raw_bitstream_file.cpp)
    target_include_directories(single_element_control_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(single_element_control_test PRIVATE Threads::Threads sv_hal_logging)
    add_test(NAME single_element_control COMMAND single_element_control_test)

    add_executable(test_runner_test tests/test_runner_test.cpp)
    target_link_libraries(test_runner_test PRIVATE sv_hal_testing)
    add_test(NAME test_runner COMMAND test_runner_test)

    add_executable(camera_availability_test tests/camera_availability_test.cpp)
    target_include_directories(camera_availability_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME camera_availability COMMAND camera_availability_test)

    if(SV_HAL_ENABLE_WEB)
        add_executable(recording_form_test tests/recording_form_test.cpp)
        target_include_directories(recording_form_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
        add_test(NAME recording_form COMMAND recording_form_test)

        add_executable(web_server_test tests/web_server_test.cpp)
        target_include_directories(web_server_test PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}"
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/cpp-httplib")
        target_link_libraries(web_server_test PRIVATE sv_hal_web Threads::Threads)
        add_test(NAME web_server COMMAND web_server_test)
        set_tests_properties(web_server PROPERTIES TIMEOUT 20)
    endif()

    add_executable(camera_controller_test
        tests/camera_controller_test.cpp
        app/control/camera_controller.cpp
        app/camera/camera_service.cpp
        app/video/uvc_stream_session.cpp
        app/video/uvc_service.cpp
        app/video/video_coordinator.cpp app/recording/board_recording_service.cpp hal/hal_pipeline_av_recording.cpp
        app/camera/recording_selection.cpp
        hal/hal_node_factory.cpp
        hal/hal_base_node.cpp
        hal/hal_pipeline.cpp
        hal/hal_pipeline_preview.cpp
        hal/hal_pipeline_recording.cpp
        hal/hal_pipeline_uvc.cpp
        hal/hal_pipeline_video_reconfiguration.cpp
        hal/hal_pipeline_reconfiguration.cpp
        hal/hal_node_identity.cpp
        hal/hal_pipeline_resources.cpp
    )
    target_include_directories(camera_controller_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(camera_controller_test PRIVATE Threads::Threads sv_hal_logging)
    add_test(NAME camera_controller COMMAND camera_controller_test)
    set_tests_properties(camera_controller PROPERTIES TIMEOUT 10)

    add_executable(pipeline_reconfiguration_test
        tests/pipeline_reconfiguration_test.cpp
        hal/hal_base_node.cpp
        hal/hal_pipeline.cpp
        hal/hal_pipeline_reconfiguration.cpp
        hal/hal_node_identity.cpp
        hal/hal_pipeline_resources.cpp
    )
    target_include_directories(pipeline_reconfiguration_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(pipeline_reconfiguration_test PRIVATE Threads::Threads sv_hal_logging)
    add_test(NAME pipeline_reconfiguration COMMAND pipeline_reconfiguration_test)
    set_tests_properties(pipeline_reconfiguration PROPERTIES TIMEOUT 10)

    add_executable(recording_selection_test
        tests/recording_selection_test.cpp
        app/camera/recording_selection.cpp
    )
    target_include_directories(recording_selection_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME recording_selection COMMAND recording_selection_test)

    add_executable(screen_orientation_test
        tests/screen_orientation_test.cpp
        bsp/308g/screen_orientation.cpp
    )
    target_include_directories(screen_orientation_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(screen_orientation_test PRIVATE Threads::Threads)
    add_test(NAME screen_orientation COMMAND screen_orientation_test)

    # 不依赖 SDK，只测试同步码流文件的实际文件操作。
    add_executable(raw_bitstream_file_test
        tests/raw_bitstream_file_test.cpp
        bsp/308g/raw_bitstream_file.cpp
    )
    target_include_directories(raw_bitstream_file_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(raw_bitstream_file_test PRIVATE Threads::Threads sv_hal_logging)
    add_test(NAME raw_bitstream_file COMMAND raw_bitstream_file_test)
    set_tests_properties(raw_bitstream_file PROPERTIES TIMEOUT 10)

    add_executable(node_factory_test
        tests/node_factory_test.cpp
        hal/hal_node_factory.cpp
        hal/hal_base_node.cpp
        hal_adaptor/hisi/hisi_factory.cpp
    )
    target_include_directories(node_factory_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME node_factory COMMAND node_factory_test)

    add_executable(node_identity_test
        tests/node_identity_test.cpp
        hal/hal_node_identity.cpp
    )
    target_include_directories(node_identity_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME node_identity COMMAND node_identity_test)

    # camera lifecycle uses a software factory and does not access platform SDKs.
    add_executable(camera_lifecycle_test
        tests/camera_lifecycle_test.cpp
        app/control/camera_controller.cpp
        app/camera/camera_service.cpp
        app/video/uvc_stream_session.cpp
        app/video/uvc_service.cpp
        app/video/video_coordinator.cpp app/recording/board_recording_service.cpp hal/hal_pipeline_av_recording.cpp
        app/camera/recording_selection.cpp
        hal/hal_node_factory.cpp
        hal/hal_base_node.cpp
        hal/hal_pipeline.cpp
        hal/hal_pipeline_preview.cpp
        hal/hal_pipeline_recording.cpp
        hal/hal_pipeline_uvc.cpp
        hal/hal_pipeline_video_reconfiguration.cpp
        hal/hal_pipeline_reconfiguration.cpp
        hal/hal_node_identity.cpp
        hal/hal_pipeline_resources.cpp
    )
    target_include_directories(camera_lifecycle_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(camera_lifecycle_test PRIVATE Threads::Threads sv_hal_logging)
    add_test(NAME camera_lifecycle COMMAND camera_lifecycle_test)

    add_executable(port_media_info_test
        tests/port_media_info_test.cpp
        hal/hal_base_node.cpp
    )
    target_include_directories(port_media_info_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME port_media_info COMMAND port_media_info_test)

    add_executable(pipeline_lifecycle_test
        tests/pipeline_lifecycle_test.cpp
        hal/hal_base_node.cpp
        hal/hal_pipeline.cpp
        hal/hal_pipeline_reconfiguration.cpp
        hal/hal_node_identity.cpp
        hal/hal_pipeline_resources.cpp
    )
    target_include_directories(pipeline_lifecycle_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(pipeline_lifecycle_test PRIVATE Threads::Threads sv_hal_logging)
    add_test(NAME pipeline_lifecycle COMMAND pipeline_lifecycle_test)

    add_executable(pipeline_resource_test
        tests/pipeline_resource_test.cpp
        hal/hal_base_node.cpp
        hal/hal_pipeline.cpp
        hal/hal_pipeline_reconfiguration.cpp
        hal/hal_node_identity.cpp
        hal/hal_pipeline_resources.cpp
    )
    target_include_directories(pipeline_resource_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(pipeline_resource_test PRIVATE Threads::Threads sv_hal_logging)
    add_test(NAME pipeline_resource COMMAND pipeline_resource_test)

    add_executable(pipeline_concurrency_test
        tests/pipeline_concurrency_test.cpp
        hal/hal_base_node.cpp
        hal/hal_pipeline.cpp
        hal/hal_pipeline_reconfiguration.cpp
        hal/hal_node_identity.cpp
        hal/hal_pipeline_resources.cpp
    )
    target_include_directories(pipeline_concurrency_test PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(pipeline_concurrency_test PRIVATE Threads::Threads sv_hal_logging)
    add_test(NAME pipeline_concurrency COMMAND pipeline_concurrency_test)
    set_tests_properties(pipeline_concurrency PROPERTIES TIMEOUT 10)
endif()
