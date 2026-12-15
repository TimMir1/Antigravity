cmake_minimum_required(VERSION 3.22.1)
project(solarsystem LANGUAGES CXX)

find_package(openxr_loader_for_android REQUIRED CONFIG)

add_library(solarsystem SHARED
    solar3d.cpp
)

target_link_libraries(solarsystem
    openxr_loader_for_android::openxr_loader
    EGL
    GLESv3
    log
)
