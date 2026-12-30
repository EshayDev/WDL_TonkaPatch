include_guard(GLOBAL)

# Intel XeSS SDK 3.0.2. Runtime loading is optional and does not require import libraries.
set(XEFG_REV "8fe81bdbbaf00b3c1b733fd0d830c333dc84e6f0")
set(XEFG_DIR "${CMAKE_BINARY_DIR}/_deps/xess-3.0.2/inc")
set(XEFG_FILES
    "xell/xell.h|0a65a677001edf473156e6ed1d6cf97150fa12ff9930811bbaf4613b080c11b2"
    "xell/xell_d3d12.h|e3b07f2f3adc317416a6aaa2343ae9b56c7707a34bb0e56fbefea14463a76bce"
    "xess_fg/xefg_swapchain.h|39f20fc1eef0b5d3fd41e25a2c5c04734d1a2cbdcf3f3da1c86cefef181ce976"
    "xess_fg/xefg_swapchain_d3d12.h|1aa9a1c31214aaefb2c4ca4fd3bce29a166c8384148466d69f679ea554cf2dbc"
)
foreach(entry IN LISTS XEFG_FILES)
    string(REPLACE "|" ";" parts "${entry}")
    list(GET parts 0 rel_path)
    list(GET parts 1 sha256)
    set(dest "${XEFG_DIR}/${rel_path}")
    if(EXISTS "${dest}")
        file(SHA256 "${dest}" have)
        if(have STREQUAL sha256)
            continue()
        endif()
    endif()
    message(STATUS "Intel XeFG SDK: downloading ${rel_path}")
    execute_process(COMMAND curl.exe -fsSL --retry 3 --create-dirs
        "https://raw.githubusercontent.com/intel/xess/${XEFG_REV}/inc/${rel_path}"
        -o "${dest}.tmp" COMMAND_ERROR_IS_FATAL ANY)
    file(SHA256 "${dest}.tmp" have)
    if(NOT have STREQUAL sha256)
        message(FATAL_ERROR "XeFG SDK hash mismatch: ${rel_path}")
    endif()
    file(RENAME "${dest}.tmp" "${dest}")
endforeach()

add_library(XeFG::Headers INTERFACE IMPORTED)
target_include_directories(XeFG::Headers SYSTEM INTERFACE "${XEFG_DIR}")
