cmake_minimum_required(VERSION 3.22)
project(prism_recomp C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED sdl2)
pkg_check_modules(VULKAN REQUIRED vulkan)
pkg_check_modules(FFMPEG REQUIRED libavcodec libavutil libswscale)

# Determine version string dynamically from git tags unless explicitly overridden.
set(PRISM_RECOMP_VERSION "" CACHE STRING "Override Prism Recomp display version")
if(NOT PRISM_RECOMP_VERSION)
    execute_process(
        COMMAND git describe --tags --abbrev=0
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        OUTPUT_VARIABLE PRISM_GIT_TAG
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
        RESULT_VARIABLE PRISM_GIT_RC
    )
    if(PRISM_GIT_RC EQUAL 0 AND PRISM_GIT_TAG)
        set(PRISM_RECOMP_VERSION "${PRISM_GIT_TAG}")
    else()
        set(PRISM_RECOMP_VERSION "dev")
    endif()
endif()
message(STATUS "Prism Recomp version: ${PRISM_RECOMP_VERSION}")

add_subdirectory(runtime/recompiler)

set(GAME_GENERATED_DIR "${CMAKE_CURRENT_SOURCE_DIR}/generated" CACHE PATH "Directory containing generated C sources for the active game")
file(GLOB GENERATED_SOURCES "${GAME_GENERATED_DIR}/*.c")

if(GENERATED_SOURCES)
    add_library(prism_game SHARED
        ${GENERATED_SOURCES}
        "${CMAKE_CURRENT_SOURCE_DIR}/tools/gamelib_entry.c"
    )
    target_include_directories(prism_game PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/runtime/src
    )
    target_compile_options(prism_game PRIVATE
        -O2
        -fPIC
        -Wno-unused-variable
        -Wno-unused-label
        -Wno-parentheses
        -Wno-shift-count-overflow
        -Wno-unused-function
        -Wno-unused-but-set-variable
    )
    set_target_properties(prism_game PROPERTIES
        OUTPUT_NAME "prism_game"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    )
    target_link_options(prism_game PRIVATE -Wl,--allow-shlib-undefined)
endif()

file(GLOB NVN_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src/nnsdk/nvn/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src/nnsdk/nvn/lsfg/*.cpp"
)

set(IMGUI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/imgui")
set(IMGUI_SOURCES
    "${IMGUI_DIR}/imgui.cpp"
    "${IMGUI_DIR}/imgui_draw.cpp"
    "${IMGUI_DIR}/imgui_tables.cpp"
    "${IMGUI_DIR}/imgui_widgets.cpp"
    "${IMGUI_DIR}/backends/imgui_impl_sdl2.cpp"
    "${IMGUI_DIR}/backends/imgui_impl_vulkan.cpp"
)

option(PRISM_ENABLE_PLUGIN_FF_PR "Build the built-in FF I-VI Pixel Remaster plugin" ON)

set(PRISM_PLUGIN_SOURCES)
if(PRISM_ENABLE_PLUGIN_FF_PR)
    list(APPEND PRISM_PLUGIN_SOURCES
        runtime/src/plugins/ff_pr/ff_pr_profile.c
        runtime/src/plugins/ff_pr/ff_pr_hooks.c
        runtime/src/plugins/ff_pr/ff_pr_hooks_ff5.c
        runtime/src/plugins/ff_pr/ff_pr_ui.cpp
    )
endif()

add_executable(prism_recomp
    runtime/src/main.c
    runtime/src/loader.c
    runtime/src/dispatch.c
    runtime/src/game_profile.c
    runtime/src/gamelib.c
    ${PRISM_PLUGIN_SOURCES}
    runtime/src/launcher.cpp
    runtime/src/hle_libc.c
    runtime/src/hle_eh.c
    runtime/src/hle_unity.c
    runtime/src/hle_nn_os.c
    runtime/src/hle_nn_fs.c
    runtime/src/hle_nn_vi.c
    runtime/src/hle_nn_hid.c
    runtime/src/hle_movie.c
    runtime/src/niagara_vm.c
    runtime/src/nnsdk_compat.cpp
    ${IMGUI_SOURCES}
    ${NVN_SOURCES}
)
set_target_properties(prism_recomp PROPERTIES ENABLE_EXPORTS TRUE)
target_compile_definitions(prism_recomp PRIVATE
    PRISM_RECOMP_VERSION="${PRISM_RECOMP_VERSION}"
)
target_include_directories(prism_recomp PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/runtime/src
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
    ${SDL2_INCLUDE_DIRS}
    ${VULKAN_INCLUDE_DIRS}
    ${FFMPEG_INCLUDE_DIRS}
)
target_link_libraries(prism_recomp PRIVATE
    eden_shader
    Threads::Threads
    ${SDL2_LIBRARIES}
    ${VULKAN_LIBRARIES}
    ${FFMPEG_LIBRARIES}
    m
    dl
)
