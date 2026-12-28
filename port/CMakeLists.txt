# ao40recomp - ReXGlue Recompiled Project (Army of Two: The 40th Day)
#
# SDK boilerplate lives in generated/rexglue.cmake.

cmake_minimum_required(VERSION 3.25)
project(ao40recomp LANGUAGES CXX)

set(AO40_RELEASE_TAG "" CACHE STRING "Version supplied by the release tool")
if(AO40_RELEASE_TAG)
    set(AO40_VERSION "${AO40_RELEASE_TAG}")
else()
    execute_process(COMMAND git rev-parse --short=12 HEAD WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        OUTPUT_VARIABLE AO40_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
    set(AO40_VERSION "local-${AO40_COMMIT}")
endif()
configure_file(src/version.h.in version.h @ONLY)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(generated/rexglue.cmake)

# CPU baseline for all code, recompiled guest code included: x86-64-v3 (AVX2,
# BMI2, MOVBE - Haswell / Zen and newer) turns every big-endian guest memory
# access into one MOVBE and the VMX emulation into AVX. No FMA contraction:
# float results stay bit-identical to the SSE build. Empty = the compiler default.
set(AO2_CPU_ARCH "x86-64-v3" CACHE STRING "-march for the game (empty = compiler default)")
if(AO2_CPU_ARCH AND CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
    add_compile_options(-march=${AO2_CPU_ARCH} -ffp-contract=off)
    if(AO40_AVX1)
        add_compile_options(-mavx)
    endif()
endif()

# Profile-guided optimization: when pgo/ao40.profdata is there (build.cmd
# pgo-gen, tools/pgo.py, build.cmd pgo-merge) every build uses it except the
# instrumented one, whose flags take a profile of their own. A profile older
# than the code only misses what changed since; float results do not change
# (no fast math, contraction stays off). Ninja does not track the profile
# file: its hash in a define (build.cmd configures before every build)
# changes every command line, so a new profile rebuilds everything.
set(AO2_PGO_PROFILE "${CMAKE_CURRENT_SOURCE_DIR}/../pgo/ao40.profdata" CACHE FILEPATH
    "Clang instrumentation profile used for profile-guided optimization when it exists")
if(EXISTS "${AO2_PGO_PROFILE}" AND CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT CMAKE_CXX_FLAGS MATCHES "profile-instr")
    file(MD5 "${AO2_PGO_PROFILE}" AO2_PGO_HASH)
    add_compile_options(-fprofile-instr-use=${AO2_PGO_PROFILE} -Wno-profile-instr-unprofiled
                        -Wno-profile-instr-out-of-date -Wno-backend-plugin -DAO2_PGO_PROFILE_ID=${AO2_PGO_HASH})
    message(STATUS "PGO profile: ${AO2_PGO_PROFILE}")
endif()

set(AO40_RENDERER_SOURCES
    src/game_language_code.cpp
    src/gpu/native/native_graphics_system.cpp
    src/gpu/native/pm4.cpp
    src/gpu/native/hlsl_translator.cpp
    src/gpu/native/shader_cache.cpp
    src/gpu/native/shader_prewarm_window.cpp
    src/gpu/native/renderer.cpp
    src/gpu/native/overlay.cpp
    src/gpu/native/texture_loader.cpp
    src/gpu/xenos/register_file.cpp
    src/gpu/xenos/registers.cpp
    src/gpu/xenos/shader.cpp
    src/gpu/xenos/translator.cpp
    src/gpu/xenos/translator_disasm.cpp
    src/gpu/xenos/ucode.cpp
)
list(TRANSFORM AO40_RENDERER_SOURCES PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")

set(AO40RECOMP_SOURCES
    src/main.cpp
    src/aspect_ratio.cpp
    src/midasm_hooks.cpp
    src/limiter_wait.cpp
    src/package_lzx.cpp
    src/frame_time.cpp
    src/decouple.cpp
    src/shadow_skip.cpp
    src/interp_camera.cpp
    src/interp_objects.cpp
    src/draw_trace.cpp
    src/render_idle.cpp
    src/fence_wait.cpp
    src/guest_locks.cpp
    src/d3d_packets.cpp
    src/guest_crt.cpp
    src/d3d_wait.cpp
    src/movie_fade.cpp
    src/movie_free.cpp
    src/gfx_input_lock.cpp
    src/cutscene_skip.cpp
    src/game_thread.cpp
    src/movie_io.cpp
    src/console_cmd.cpp
    src/cheats.cpp
    src/input_script.cpp
    src/autopilot.cpp
    src/scaleform_guard.cpp
    src/keyboard_prompts.cpp
    src/action_keys.cpp
    src/shooter_keys.cpp
    src/mouse_aim.cpp
    src/recoil.cpp
    src/camera_shake.cpp
    src/post_effects.cpp
    src/menu_mouse.cpp
    src/menu_settings.cpp
    src/mp_launch.cpp
    src/relaunch_wait.cpp
    src/split_join.cpp
    src/port_dialog.cpp
    src/perf_overlay.cpp
    src/perf_host.cpp
    src/subtitles.cpp
    src/game_language.cpp
    src/cyrillic_fonts.cpp
    src/ue3_fonts.cpp
    src/text_probe.cpp
    src/debug_menu.cpp
    src/achievements.cpp
    src/audio_settings.cpp
    src/ui_theme.cpp
    src/hang_watchdog.cpp
    src/log_files.cpp
    src/ea_server.cpp
    src/openportroid_net.cpp
    src/steam_net.cpp
    src/coop_invite.cpp
    src/mask_locker.cpp
    src/utility_drive.cpp
    src/cinematic_masks.cpp
    src/coop_debug.cpp
    src/coop_checksum.cpp
    src/coop_reload.cpp
    src/coop_teleport.cpp
    src/coop_resync.cpp
    src/coop_render_sync.cpp
    src/ue3_reflect.cpp
    src/movie_codec_guard.cpp
    src/pgo.cpp
    ${AO40_RENDERER_SOURCES}
)

if(WIN32)
    # RC dependency scanning can miss the configured header on incremental builds.
    set_source_files_properties(src/ao40recomp.rc PROPERTIES
        OBJECT_DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/version.h")
    list(APPEND AO40RECOMP_SOURCES
        src/ao40recomp.rc
    )
endif()

if(WIN32)
    add_executable(ao40recomp WIN32 ${AO40RECOMP_SOURCES})
else()
    add_executable(ao40recomp ${AO40RECOMP_SOURCES})
endif()
target_include_directories(ao40recomp PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
if(NOT AO40_RELEASE_TAG)
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/local.version"
        CONTENT "release_version = ${AO40_VERSION}\nchannel = \nisa = $<IF:$<BOOL:${AO40_AVX1}>,avx1,$<IF:$<STREQUAL:${AO2_CPU_ARCH},x86-64-v3>,avx2,>>\norigin = local\n")
    add_custom_target(ao40_local_version ALL COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_BINARY_DIR}/local.version" "$<TARGET_FILE_DIR:ao40recomp>/ao40recomp.version")
    add_dependencies(ao40_local_version ao40recomp)
endif()

rexglue_setup_target(ao40recomp GPU_PLUGINS xenos)

# Cheaper stack accesses in the recompiled code (see src/recomp_memory.h);
# included after the generated precompiled header.
if(TARGET ao40recomp_recomp)
    target_precompile_headers(ao40recomp_recomp PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/recomp_memory.h")
endif()

# Line tables for the port's own code too (profiling; no effect on the
# generated code).
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    set(AO2_CXX_SOURCES ${AO40RECOMP_SOURCES})
    list(FILTER AO2_CXX_SOURCES INCLUDE REGEX "\\.cpp$")
    set_source_files_properties(${AO2_CXX_SOURCES} PROPERTIES COMPILE_OPTIONS "-gline-tables-only")
endif()

if(WIN32)
    target_link_libraries(ao40recomp PRIVATE d3d12 dxgi d3dcompiler ws2_32 iphlpapi synchronization dbghelp pdh gdi32 winmm gdiplus windowscodecs ole32)

    # Use the redistributable compiler under Wine, where the built-in HLSL compiler differs from FXC.
    set(AO40_FXC_REDIST "$ENV{WindowsSdkDir}/Redist/D3D/x64/d3dcompiler_47.dll"
        CACHE FILEPATH "Windows SDK D3DCompiler_47 x64 redistributable")
    if(EXISTS "${AO40_FXC_REDIST}")
        add_custom_command(TARGET ao40recomp POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${AO40_FXC_REDIST}" "$<TARGET_FILE_DIR:ao40recomp>/ao40_d3dcompiler_47.dll"
            VERBATIM)
    elseif(AO40_RELEASE_TAG)
        message(FATAL_ERROR "Windows SDK D3DCompiler_47 redistributable missing. Set AO40_FXC_REDIST.")
    endif()

    add_executable(ao2_install tools/ao2_install.cpp)
    target_link_libraries(ao2_install PRIVATE rex::runtime)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(ao2_install PRIVATE -march=x86-64-v2)
    endif()
endif()

# Online play over Steam (src/steam_net.cpp) with the Steamworks SDK in
# steamworks/sdk (not in the repository, as in the first game's port); without
# it the game is built without Steam. steam_api64.dll is loaded late: the game
# starts without it.
set(AO40_STEAMWORKS_SDK "${CMAKE_CURRENT_SOURCE_DIR}/../steamworks/sdk" CACHE PATH "Steamworks SDK folder")
if(WIN32 AND EXISTS "${AO40_STEAMWORKS_SDK}/public/steam/steam_api.h")
    message(STATUS "Steamworks SDK: ${AO40_STEAMWORKS_SDK}")
    set(AO40_STEAM_BIN "${AO40_STEAMWORKS_SDK}/redistributable_bin/win64")
    target_include_directories(ao40recomp PRIVATE "${AO40_STEAMWORKS_SDK}/public")
    target_compile_definitions(ao40recomp PRIVATE AO2_STEAM)
    target_link_libraries(ao40recomp PRIVATE "${AO40_STEAM_BIN}/steam_api64.lib" delayimp)
    target_link_options(ao40recomp PRIVATE "LINKER:/DELAYLOAD:steam_api64.dll")
    add_custom_command(TARGET ao40recomp POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${AO40_STEAM_BIN}/steam_api64.dll"
                "$<TARGET_FILE_DIR:ao40recomp>/steam_api64.dll"
        COMMENT "Copying steam_api64.dll next to ao40recomp.exe")
endif()

# SDL looks for this file (name set by settings/mapping.toml's
# hid_mappings_file) next to the exe at startup to fill in gamepads it
# doesn't already recognize.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/settings/gamecontrollerdb.txt")
    add_custom_command(TARGET ao40recomp POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/settings/gamecontrollerdb.txt"
                "$<TARGET_FILE_DIR:ao40recomp>/gamecontrollerdb.txt"
        COMMENT "Copying gamecontrollerdb.txt next to ao40recomp.exe")
endif()

# The subtitles (subtitles.cpp reads subtitles\<language>.tsv next to the exe).
add_custom_command(TARGET ao40recomp POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:ao40recomp>/subtitles"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/subtitles/en.tsv"
            "${CMAKE_CURRENT_SOURCE_DIR}/subtitles/ru.tsv"
            "$<TARGET_FILE_DIR:ao40recomp>/subtitles"
    COMMAND ${CMAKE_COMMAND} -E rm -f "$<TARGET_FILE_DIR:ao40recomp>/subtitles/ru_mat.tsv"
    COMMENT "Copying the subtitles next to ao40recomp.exe")

# The Russian text (game_language.cpp reads localization/rus/*.int next to the exe).
add_custom_command(TARGET ao40recomp POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/localization"
            "$<TARGET_FILE_DIR:ao40recomp>/localization"
    COMMENT "Copying the Russian text next to ao40recomp.exe")

# Offline shader translator check (see tools/xenos_hlsl_test.cpp).
if(WIN32)
    add_executable(xenos_hlsl_test
        tools/xenos_hlsl_test.cpp
        src/gpu/native/hlsl_translator.cpp
        src/gpu/native/shader_cache.cpp
        src/gpu/xenos/register_file.cpp
        src/gpu/xenos/shader.cpp
        src/gpu/xenos/translator.cpp
        src/gpu/xenos/translator_disasm.cpp
        src/gpu/xenos/ucode.cpp
    )
    target_link_libraries(xenos_hlsl_test PRIVATE rex::runtime d3dcompiler)

    # The fonts with Cyrillic built outside the game (see tools/cyrillic_fonts_test.cpp).
    add_executable(cyrillic_fonts_test tools/cyrillic_fonts_test.cpp src/cyrillic_fonts.cpp src/ue3_fonts.cpp)
    target_link_libraries(cyrillic_fonts_test PRIVATE rex::runtime gdi32)
endif()

# Link both guest images into ao40recomp when MP codegen is available.
set(AO40_BUILD_MP ON CACHE BOOL "Include Versus in ao40recomp when generated")
set(AO40_HAS_MP 0)
if(AO40_BUILD_MP AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/mp/generated/default/sources.cmake")
    add_subdirectory(mp)
    set(AO40_HAS_MP 1)
elseif(AO40_BUILD_MP AND AO40_RELEASE_TAG)
    message(FATAL_ERROR "Missing prepared Versus sources. Run build.cmd codegen-mp or set AO40_BUILD_MP=OFF.")
endif()
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/mp_config.h"
    CONTENT "#pragma once\n#define AO40_HAS_MP ${AO40_HAS_MP}\n")

# Give lld one COMDAT per guest function so it can fold identical machine
# code across translation units and the two titles. Keep separate PPC maps
# and explicitly enable folding even when /DEBUG is used for the PDB.
if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    foreach(guest IN ITEMS ao40recomp_recomp ao40mp_recomp)
        if(TARGET ${guest})
            target_compile_options(${guest} PRIVATE "$<$<CONFIG:Release>:-ffunction-sections>")
        endif()
    endforeach()
    target_link_options(ao40recomp PRIVATE "$<$<CONFIG:Release>:LINKER:/OPT:REF,/OPT:ICF>")
endif()
