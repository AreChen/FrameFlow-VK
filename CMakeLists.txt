cmake_minimum_required(VERSION 3.20)
project(FrameFlowVK VERSION 0.1.0 LANGUAGES CXX)

option(FRAMEFLOW_BENCH "Build the GPU smoke test" ON)
set(PICOSHA2_INCLUDE_DIR "" CACHE PATH "Local directory containing picosha2.h (offline builds)")
if(NOT PICOSHA2_INCLUDE_DIR)
    set(PICOSHA2_INCLUDE_DIR "${CMAKE_CURRENT_BINARY_DIR}/_deps/picosha2")
    file(MAKE_DIRECTORY "${PICOSHA2_INCLUDE_DIR}")
    file(DOWNLOAD
        "https://raw.githubusercontent.com/okdshin/PicoSHA2/161cb3fc4170fa7a3eca9e582cebd27cc4d1fe29/picosha2.h"
        "${PICOSHA2_INCLUDE_DIR}/picosha2.h"
        EXPECTED_HASH SHA256=b13c180161ffac8d0adc81e033e493c409457c4d1258ab9781ac80579ba3bdd8
        TLS_VERIFY ON TIMEOUT 45)
endif()

add_library(frameflow STATIC src/engine.cpp src/resources.cpp)
add_library(FrameFlow::VK ALIAS frameflow)
target_compile_features(frameflow PUBLIC cxx_std_17)
target_include_directories(frameflow PUBLIC include PRIVATE "${PICOSHA2_INCLUDE_DIR}")
if(ANDROID)
    target_link_libraries(frameflow PUBLIC vulkan)
else()
    find_package(Vulkan REQUIRED)
    target_link_libraries(frameflow PUBLIC Vulkan::Vulkan)
endif()

option(FRAMEFLOW_STATIC_GUARD "Compile experimental stationary edge correction" OFF)
if(FRAMEFLOW_STATIC_GUARD)
    find_program(FRAMEFLOW_GLSLC glslc HINTS "$ENV{VULKAN_SDK}/Bin" REQUIRED NO_CMAKE_FIND_ROOT_PATH)
    set(guard_inc "${CMAKE_CURRENT_BINARY_DIR}/static_guard.inc")
    add_custom_command(OUTPUT "${guard_inc}"
        COMMAND "${FRAMEFLOW_GLSLC}" --target-env=vulkan1.2 -O -mfmt=c
                "${CMAKE_CURRENT_SOURCE_DIR}/src/static_guard.comp" -o "${guard_inc}"
        DEPENDS src/static_guard.comp VERBATIM)
    target_sources(frameflow PRIVATE "${guard_inc}")
    target_include_directories(frameflow PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_compile_definitions(frameflow PRIVATE FRAMEFLOW_STATIC_GUARD)
endif()

if(FRAMEFLOW_BENCH)
    add_executable(frameflow-bench tools/bench.cpp)
    target_link_libraries(frameflow-bench PRIVATE FrameFlow::VK)
endif()

if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
    include(CTest)
    if(BUILD_TESTING)
        foreach(test cadence contracts)
            add_executable(${test} tests/${test}.cpp)
            target_link_libraries(${test} PRIVATE FrameFlow::VK)
            target_include_directories(${test} PRIVATE src)
            add_test(NAME ${test} COMMAND ${test})
        endforeach()
    endif()
endif()
