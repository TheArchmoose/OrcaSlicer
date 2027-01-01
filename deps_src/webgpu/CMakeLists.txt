cmake_minimum_required(VERSION 3.13)

project(webgpu)

# The headers of wgpu-native as released with wgpu-py 0.33.0. The library is loaded at run time, see deps/WGPU.
add_library(webgpu INTERFACE)

target_include_directories(webgpu SYSTEM
    INTERFACE
        ${CMAKE_CURRENT_SOURCE_DIR}
)
