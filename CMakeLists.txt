cmake_minimum_required(VERSION 3.24)
project(FarmDemo VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
option(FARM_OFFLINE "Require the checked local dependency sources, without downloads" OFF)
#公开仓库不含原题美术，默认先编译与验证不依赖贴图的玩法逻辑。
option(FARM_BUILD_APP "Build the graphical game after importing local assets" OFF)
if(FARM_BUILD_APP AND NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets/manifest.json")
    message(FATAL_ERROR "Local media missing. See docs/BUILD.md and run scripts/Import-LocalAssets.ps1 first.")
endif()
include(FetchContent)

#固定Release与哈希。源码随工程交付时直接读取third_party，不进入联网分支
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
set(JSON_Install OFF CACHE BOOL "" FORCE)
set(USE_EXTERNAL_GLFW OFF CACHE STRING "" FORCE)
set(CUSTOMIZE_BUILD OFF CACHE BOOL "" FORCE)

function(farm_dependency name folder url sha256)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/${folder}/CMakeLists.txt")
        message(STATUS "Farm dependency: LOCAL ${folder}")
        add_subdirectory("third_party/${folder}" "_deps/${name}-build" EXCLUDE_FROM_ALL)
    elseif(FARM_OFFLINE)
        message(FATAL_ERROR "Offline dependency missing: third_party/${folder}")
    else()
        message(STATUS "Farm dependency: verified download ${folder}")
        FetchContent_Declare(${name} URL "${url}" URL_HASH "SHA256=${sha256}" DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
        FetchContent_MakeAvailable(${name})
    endif()
endfunction()

if(FARM_BUILD_APP)
    farm_dependency(raylib raylib-6.2
        "https://codeload.github.com/raysan5/raylib/tar.gz/refs/tags/6.2"
        "df7a13129b1bec9e73a6962efff170beba310ee6eab8f94cd000b7316b4db5ee")
endif()

#仅附json的原版单头文件与MIT许可，核心测试可断网构建，无需整包文档和示例。
add_library(farm_json INTERFACE)
target_include_directories(farm_json INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/json-3.12.0/single_include")
add_library(nlohmann_json::nlohmann_json ALIAS farm_json)

#原有纯C++底座逐字保留。测试编译此头文件，显示层通过此目标获得包含路径
add_library(farm_core INTERFACE)
target_include_directories(farm_core INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/src/core")
target_compile_features(farm_core INTERFACE cxx_std_17)

function(farm_target target)
    set_target_properties(${target} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>")
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /utf-8 /permissive- /Zc:__cplusplus)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endfunction()

if(FARM_BUILD_APP)
add_executable(farm_preview
    src/app_raylib/main.cpp
    src/app_raylib/AssetStore.cpp
    src/app_raylib/RingGameView.cpp
    src/app_raylib/GameApp.cpp
    src/app_raylib/GameAudio.cpp
    src/app_raylib/LevelLoader.cpp
    src/app_raylib/RuntimePaths.cpp)
target_link_libraries(farm_preview PRIVATE farm_core raylib nlohmann_json::nlohmann_json)
farm_target(farm_preview)

#资源随可执行文件移动，工作目录可以是任意位置。每次构建同步新资源
add_custom_target(farm_assets
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:farm_preview>/assets"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/assets" "$<TARGET_FILE_DIR:farm_preview>/assets"
    COMMENT "Copying official textures and bundled fonts")
add_dependencies(farm_preview farm_assets)
set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT farm_preview)

endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(farm_tests tests/farm_tests.cpp tests/stage_a_tests.cpp src/app_raylib/LevelLoader.cpp)
    target_link_libraries(farm_tests PRIVATE farm_core nlohmann_json::nlohmann_json)
    target_include_directories(farm_tests PRIVATE src/app_raylib)
    farm_target(farm_tests)
    add_test(NAME farm.core COMMAND farm_tests core)
    add_test(NAME farm.viewport COMMAND farm_tests viewport)
    if(FARM_BUILD_APP)
        add_test(NAME farm.assets COMMAND farm_tests assets "${CMAKE_CURRENT_SOURCE_DIR}/assets")
        set_tests_properties(farm.assets PROPERTIES TIMEOUT 30)
    endif()
    foreach(case playloop merge props)
        add_test(NAME farm.${case} COMMAND farm_tests ${case} "${CMAKE_CURRENT_SOURCE_DIR}/assets/levels/level_1.json")
    endforeach()
    set_tests_properties(farm.core farm.viewport farm.playloop farm.merge farm.props PROPERTIES TIMEOUT 30)
    add_test(NAME farm.generator COMMAND farm_tests generator "${CMAKE_CURRENT_SOURCE_DIR}/assets/levels/level_1.json")
    set_tests_properties(farm.generator PROPERTIES TIMEOUT 180)

    if(FARM_BUILD_APP)
    add_executable(farm_view_tests tests/view_motion_tests.cpp
        src/app_raylib/AssetStore.cpp src/app_raylib/RingGameView.cpp
        src/app_raylib/GameApp.cpp src/app_raylib/LevelLoader.cpp)
    target_link_libraries(farm_view_tests PRIVATE farm_core raylib nlohmann_json::nlohmann_json)
    target_include_directories(farm_view_tests PRIVATE src/app_raylib)
    farm_target(farm_view_tests)
    add_test(NAME farm.motion COMMAND farm_view_tests "${CMAKE_CURRENT_SOURCE_DIR}/assets"
        "${CMAKE_CURRENT_SOURCE_DIR}/out/stage_a/motion_$<CONFIG>")
    set_tests_properties(farm.motion PROPERTIES TIMEOUT 120)
    endif()
endif()
