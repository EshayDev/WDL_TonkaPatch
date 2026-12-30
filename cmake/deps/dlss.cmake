# Legion owns the NGX runtime. Only use NVIDIA's parameter interface.
set(DLSS_SDK_TAG "v310.9.16")
set(DLSS_SDK_URL "https://raw.githubusercontent.com/NVIDIA/DLSS/${DLSS_SDK_TAG}")
set(DLSS_SDK_DIR "${CMAKE_BINARY_DIR}/_deps/dlss-${DLSS_SDK_TAG}")

set(DLSS_SDK_FILES
    "LICENSE.txt|d4216e39ebef5f9b50a6712ebb37beeb5379862a67733a9999c651f21592aaf0"
    "include/nvsdk_ngx_defs.h|ea23f33497cd274860d1c25a97644fce807dcb0037c594547203343103fad03e"
    "include/nvsdk_ngx_params.h|943bc8cc5cdae03b6303016fbad3183636f2335ae27a2d18776798c3b4efabbc"
)

foreach(entry IN LISTS DLSS_SDK_FILES)
    string(REPLACE "|" ";" parts "${entry}")
    list(GET parts 0 rel_path)
    list(GET parts 1 sha256)
    set(dest "${DLSS_SDK_DIR}/${rel_path}")
    if(EXISTS "${dest}")
        file(SHA256 "${dest}" have)
        if(have STREQUAL sha256)
            continue()
        endif()
    endif()
    message(STATUS "DLSS SDK: downloading ${rel_path}")
    execute_process(COMMAND curl.exe -fsSL --retry 3 --create-dirs
        "${DLSS_SDK_URL}/${rel_path}" -o "${dest}" COMMAND_ERROR_IS_FATAL ANY)
    file(SHA256 "${dest}" actual_hash)
    if(NOT actual_hash STREQUAL sha256)
        message(FATAL_ERROR "DLSS SDK hash mismatch: ${rel_path}")
    endif()
endforeach()


add_library(NGX::Headers INTERFACE IMPORTED)
target_include_directories(NGX::Headers SYSTEM INTERFACE "${DLSS_SDK_DIR}/include")
