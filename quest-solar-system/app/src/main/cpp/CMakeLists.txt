cmake_minimum_required(VERSION 3.22.1)
project(solarsystem LANGUAGES C CXX)

find_package(openxr_loader_for_android REQUIRED CONFIG)

add_library(native_app_glue STATIC
    ${ANDROID_NDK}/sources/android/native_app_glue/android_native_app_glue.c
)
target_include_directories(native_app_glue PUBLIC
    ${ANDROID_NDK}/sources/android/native_app_glue
)

add_library(solarsystem SHARED
    main.cpp
    solar_system.cpp
)

target_include_directories(solarsystem PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${ANDROID_NDK}/sources/android/native_app_glue
)

target_compile_definitions(solarsystem PRIVATE
    XR_USE_PLATFORM_ANDROID
    XR_USE_GRAPHICS_API_OPENGL_ES
)

target_link_libraries(solarsystem
    native_app_glue
    openxr_loader_for_android::openxr_loader
    EGL
    GLESv3
    android
    log
)
