cmake_minimum_required(VERSION 3.22)
project(blood_android_fs C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

add_library(blood_android_fs SHARED
    android_fs_bridge.c
)

target_include_directories(blood_android_fs PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

if(ANDROID)
    target_link_libraries(blood_android_fs PRIVATE android log)
endif()
