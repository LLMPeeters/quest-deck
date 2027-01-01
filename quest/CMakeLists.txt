cmake_minimum_required(VERSION 3.22)
project(questdeck CXX C)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# OPENXR_DIR is the unpacked openxr_loader_for_android .aar; build.sh passes it.
set(GLUE ${ANDROID_NDK}/sources/android/native_app_glue)

add_library(openxr_loader SHARED IMPORTED)
set_target_properties(openxr_loader PROPERTIES
    IMPORTED_LOCATION ${OPENXR_DIR}/prefab/modules/openxr_loader/libs/android.arm64-v8a/libopenxr_loader.so)

add_library(questdeck SHARED
    src/main.cpp src/calibrate.cpp src/camera.cpp src/depth.cpp src/depth_probe.cpp src/hands.cpp src/measure.cpp src/measurer.cpp
    src/panel.cpp src/permissions.cpp src/pointer.cpp src/text.cpp
    ${GLUE}/android_native_app_glue.c)
target_include_directories(questdeck PRIVATE ${GLUE} ${OPENXR_DIR}/prefab/modules/headers/include)
target_compile_options(questdeck PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -Wno-missing-field-initializers>)
target_link_libraries(questdeck openxr_loader android log EGL GLESv3 jnigraphics camera2ndk mediandk)
target_link_options(questdeck PRIVATE -u ANativeActivity_onCreate)
