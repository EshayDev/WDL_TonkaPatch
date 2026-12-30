include_guard(GLOBAL)

# Header-only SDK. The implementation uses the already loaded Radeon driver.
set(ANTILAG_REV "390aa4a8c8655d0ae6e90079db2c85e103a96da3")
set(ANTILAG_DIR "${CMAKE_BINARY_DIR}/_deps/antilag2-${ANTILAG_REV}")
set(ANTILAG_HEADER "${ANTILAG_DIR}/ffx_antilag2_dx12.h")
set(ANTILAG_HASH "0554c804cfb02442974b90cf1887031bfd18d41fba2054a2cd23c8ee65e6265f")
if(EXISTS "${ANTILAG_HEADER}")
    file(SHA256 "${ANTILAG_HEADER}" cached_hash)
endif()
if(NOT cached_hash STREQUAL ANTILAG_HASH)
    file(MAKE_DIRECTORY "${ANTILAG_DIR}")
    execute_process(COMMAND curl.exe -fsSL --retry 3
        "https://raw.githubusercontent.com/GPUOpen-LibrariesAndSDKs/AntiLag2-SDK/${ANTILAG_REV}/ffx_antilag2_dx12.h"
        -o "${ANTILAG_HEADER}" COMMAND_ERROR_IS_FATAL ANY)
    file(SHA256 "${ANTILAG_HEADER}" actual_hash)
    if(NOT actual_hash STREQUAL ANTILAG_HASH)
        message(FATAL_ERROR "Anti-Lag 2 header hash mismatch")
    endif()
endif()

add_library(AntiLag2::Headers INTERFACE IMPORTED GLOBAL)
target_include_directories(AntiLag2::Headers SYSTEM INTERFACE "${ANTILAG_DIR}")
