# ao40mp - Versus: the multiplayer executable AO3MPGame-XeReleaseLTCG.xex,
# recompiled as a second program (ao40mp.exe) next to ao40recomp.exe.
# Added from ../CMakeLists.txt; codegen: build.cmd codegen-mp.

project(ao40mp LANGUAGES CXX)

include(generated/rexglue.cmake)

set(AO40MP_SOURCES
    src/main.cpp
    ../src/log_files.cpp
)

if(WIN32)
    add_executable(ao40mp WIN32 ${AO40MP_SOURCES} ../src/ao40recomp.rc)
else()
    add_executable(ao40mp ${AO40MP_SOURCES})
endif()

rexglue_setup_target(ao40mp GPU_PLUGINS xenos)
target_include_directories(ao40mp PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src" "${CMAKE_BINARY_DIR}")

if(TARGET ao40mp_recomp)
    target_precompile_headers(ao40mp_recomp PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src/recomp_memory.h")
endif()

# Next to ao40recomp.exe: the same rexruntime.dll, GPU plugin and files.
set_target_properties(ao40mp PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

if(WIN32)
    target_link_libraries(ao40mp PRIVATE ws2_32 winmm)
endif()
