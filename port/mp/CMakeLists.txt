# Versus is a second guest image inside the campaign executable. Both images
# use many of the same PowerPC addresses, including their save/restore thunks.
include(generated/rexglue.cmake)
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
    "${CMAKE_CURRENT_SOURCE_DIR}/src/extraction.cpp")
