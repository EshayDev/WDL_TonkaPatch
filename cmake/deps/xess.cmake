include_guard(GLOBAL)

# Intel XeSS SDK v3.0.2.
set(XESS_REV "8fe81bdbbaf00b3c1b733fd0d830c333dc84e6f0")
set(XESS_DIR "${CMAKE_BINARY_DIR}/_deps/xess-3.0.2")
set(XESS_FILES
    "inc/xess/xess.h|98dc435f5aed252d83a161fc1f86223f20c67eb863214fe3b5cb215a3f6e3319"
    "inc/xess/xess_d3d12.h|a582a60c3e39ee6fd6aa4871e23082cfb5ec510f98a19fc04acf7a7edb2f6b6c"
)
foreach(entry IN LISTS XESS_FILES)
    string(REPLACE "|" ";" parts "${entry}")
    list(GET parts 0 rel_path)
    list(GET parts 1 sha256)
    set(dest "${XESS_DIR}/${rel_path}")
    if(EXISTS "${dest}")
        file(SHA256 "${dest}" have)
        if(have STREQUAL sha256)
            continue()
        endif()
    endif()
    message(STATUS "Intel XeSS SDK: downloading ${rel_path}")
    execute_process(COMMAND curl.exe -fsSL --retry 3 --create-dirs
        "https://raw.githubusercontent.com/intel/xess/${XESS_REV}/${rel_path}"
        -o "${dest}.tmp" COMMAND_ERROR_IS_FATAL ANY)
    file(SHA256 "${dest}.tmp" have)
    if(NOT have STREQUAL sha256)
        message(FATAL_ERROR "XeSS SDK hash mismatch: ${rel_path}")
    endif()
    file(RENAME "${dest}.tmp" "${dest}")
endforeach()

add_library(XeSS::Headers INTERFACE IMPORTED)
target_include_directories(XeSS::Headers SYSTEM INTERFACE "${XESS_DIR}/inc")
