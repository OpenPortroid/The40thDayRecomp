# Versus is a second guest image inside the campaign executable. Both images
# use many of the same PowerPC addresses, including their save/restore thunks.
if(AO40_RELEASE_TAG)
    # Use the campaign's SDK settings and the prepared, stack-patched MP
    # sources. Regenerating rexglue.cmake must not enable release codegen.
    set(GENERATED_SOURCES "")
    include(generated/default/sources.cmake)
    if(NOT GENERATED_SOURCES)
        message(FATAL_ERROR "Prepare the Versus sources before building release ${AO40_RELEASE_TAG}")
    endif()
    set(REXGLUE_ENTRYPOINT_GENERATED_SOURCES ${GENERATED_SOURCES})
    set(REXGLUE_ENTRYPOINT_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/generated/default")
    set_source_files_properties(${GENERATED_SOURCES} PROPERTIES COMPILE_OPTIONS "${REXGLUE_RECOMP_OPTIONS}")
    add_custom_target(ao40mp_codegen)
else()
    include(generated/rexglue.cmake)
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(mp_symbols "${CMAKE_CURRENT_BINARY_DIR}/mp_symbols.h")
add_custom_command(OUTPUT "${mp_symbols}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/prefix_symbols.py"
            "${REXGLUE_ENTRYPOINT_INCLUDE_DIR}/ao40mp_funcs.h" "${mp_symbols}"
    DEPENDS ao40mp_codegen "${REXGLUE_ENTRYPOINT_INCLUDE_DIR}/ao40mp_funcs.h"
            "${CMAKE_CURRENT_SOURCE_DIR}/prefix_symbols.py"
    VERBATIM)
add_library(ao40mp_recomp OBJECT ${REXGLUE_ENTRYPOINT_GENERATED_SOURCES} "${mp_symbols}")
add_dependencies(ao40mp_recomp ao40mp_codegen)
target_include_directories(ao40mp_recomp PRIVATE "${REXGLUE_ENTRYPOINT_INCLUDE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(ao40mp_recomp PRIVATE rex::runtime)
rexglue_apply_target_settings(ao40mp_recomp)
rexglue_apply_recomp_settings(ao40mp_recomp "${mp_symbols}")
target_precompile_headers(ao40mp_recomp PRIVATE
    "${REXGLUE_ENTRYPOINT_INCLUDE_DIR}/ao40mp_pch.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/../src/recomp_memory.h")

target_link_libraries(ao40recomp PRIVATE ao40mp_recomp)
target_sources(ao40recomp PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/mp_ui.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/mp_mouse.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/mp_sync.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/mp_progress.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/physx_scene.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/extraction.cpp")
