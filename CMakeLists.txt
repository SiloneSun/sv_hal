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

set(HAL_SOURCE_FILES)
set(HAL_HEADER_FILES)
set(HAL_INCLUDE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}")

set(HAL_MODULE_DIRS app hal "${HAL_PLATFORM_DIR}" utils)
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

add_executable(hal_demo ${HAL_SOURCE_FILES} ${HAL_HEADER_FILES})
target_include_directories(hal_demo PRIVATE ${HAL_INCLUDE_DIRS})
target_link_libraries(hal_demo PRIVATE Threads::Threads sv_hal_logging)

include(CTest)
if(BUILD_TESTING AND HAL_PLATFORM STREQUAL "test")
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
        app/camera/camera.cpp
        app/camera/recording_selection.cpp
        hal/hal_node_factory.cpp
        hal/hal_base_node.cpp
        hal/hal_pipeline.cpp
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
