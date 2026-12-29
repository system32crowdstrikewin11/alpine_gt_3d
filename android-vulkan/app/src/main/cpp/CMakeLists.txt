cmake_minimum_required(VERSION 3.22)
project(ApexEngine LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(ENGINE_SOURCES
    engine/core/ThreadPool.cpp
    engine/platform/Platform.cpp
    engine/vk/CustomDriverLoader.cpp
    engine/vk/VkContext.cpp
    engine/vk/VkCapabilitiesExport.cpp
    engine/vk/RtContext.cpp
    engine/assets/ProceduralTextures.cpp
    engine/assets/AstcEncoder.cpp
    engine/assets/BcnEncoder.cpp
    engine/assets/Etc2Encoder.cpp
    engine/assets/ModelImporter.cpp
    engine/scene/Track.cpp
    engine/scene/AlpineTrain.cpp
    engine/scene/SubRoutes.cpp
    engine/scene/Forest.cpp
    engine/scene/VehicleMeshes.cpp
    engine/scene/JetMeshes.cpp
    engine/physics/VehiclePhysics.cpp
    engine/physics/SpringClothPhysics.cpp
    engine/physics/JetPhysics.cpp
    engine/net/NetSession.cpp
    engine/audio/AudioEngine.cpp
    engine/ui/HudRenderer.cpp
    engine/renderer/FfxAndSgsr.cpp
    engine/renderer/OcclusionCuller.cpp
    engine/renderer/ApexRenderer.cpp
    engine/app/ApexApp.cpp
)

set(VOLK_SRC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/volk)
list(APPEND ENGINE_SOURCES ${VOLK_SRC}/volk.c)
add_compile_definitions(VK_NO_PROTOTYPES)
if(ANDROID)
    add_compile_definitions(VK_USE_PLATFORM_ANDROID_KHR=1)
endif()
include_directories(${VOLK_SRC})

if(ANDROID)
    # Build android_native_app_glue static lib from NDK
    add_library(native_app_glue STATIC
        ${ANDROID_NDK}/sources/android/native_app_glue/android_native_app_glue.c
    )
    target_compile_options(native_app_glue PRIVATE -O2 -ffunction-sections -fdata-sections)
    target_include_directories(native_app_glue PUBLIC
        ${ANDROID_NDK}/sources/android/native_app_glue
    )

    if(ANDROID AND CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a")
    add_subdirectory(third_party/libadrenotools)
endif()

add_library(apexpass SHARED
        ${ENGINE_SOURCES}
        engine/platform/android_main.cpp
    )
    target_compile_options(apexpass PRIVATE -O2 -ffunction-sections -fdata-sections -fvisibility=hidden -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
    target_link_options(apexpass PRIVATE -u ANativeActivity_onCreate -Wl,--gc-sections -Wl,-z,max-page-size=16384)
    target_include_directories(apexpass PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(apexpass
        native_app_glue
        adrenotools
        aaudio
        android
        log
        dl
        m
    )
else()
    find_package(Vulkan REQUIRED)
    add_executable(apex_headless
        ${ENGINE_SOURCES}
        ../../../tests/headless_main.cpp
    )
    target_compile_options(apex_headless PRIVATE -O2 -ffunction-sections -fdata-sections -fvisibility=hidden -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
    target_link_options(apex_headless PRIVATE -Wl,--gc-sections)
    target_include_directories(apex_headless PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(apex_headless Vulkan::Vulkan pthread dl m)
endif()

if(ANDROID AND CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a")
    target_link_libraries(apexpass adrenotools)
    target_compile_definitions(apexpass PRIVATE APEX_HAS_ADRENOTOOLS=1 VK_USE_PLATFORM_ANDROID_KHR=1)
endif()
