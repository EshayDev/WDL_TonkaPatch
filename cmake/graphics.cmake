set(graphics_dir "${CMAKE_BINARY_DIR}/graphics")
set(dlss_commit "9981c6350dc58c0ce21f024fd65e31e851c31689")
set(dlss_hash "d00b5b0ab29c3ca101b70c3a5ecb3a01b7ef33766a3383a28a18623083e6123e")

function(fetch_runtime url dest sha256)
    if(EXISTS "${dest}")
        file(SHA256 "${dest}" have)
        if(have STREQUAL sha256)
            return()
        endif()
    endif()
    message(STATUS "Downloading ${url}")
    execute_process(COMMAND curl.exe -fsSL --retry 3 --create-dirs "${url}" -o "${dest}.tmp"
        COMMAND_ERROR_IS_FATAL ANY)
    file(SHA256 "${dest}.tmp" have)
    if(NOT have STREQUAL sha256)
        file(REMOVE "${dest}.tmp")
        message(FATAL_ERROR "Runtime SHA-256 mismatch: ${url}")
    endif()
    file(RENAME "${dest}.tmp" "${dest}")
endfunction()

function(graphics_runtime name path sha256)
    fetch_runtime("https://raw.githubusercontent.com/${path}/${name}"
        "${graphics_dir}/${name}" "${sha256}")
    install(FILES "${graphics_dir}/${name}" DESTINATION .)
endfunction()

# Preserve the original once when installing directly to a game directory.
install(CODE "set(dlss_hash \"${dlss_hash}\")")
install(CODE [[
    set(bin "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}")
    if(EXISTS "${bin}/WatchDogsLegion.exe" AND EXISTS "${bin}/nvngx_dlss.dll"
       AND NOT EXISTS "${bin}/nvngx_dlss.owo")
        file(SHA256 "${bin}/nvngx_dlss.dll" current)
        if(NOT current STREQUAL dlss_hash)
            file(COPY_FILE "${bin}/nvngx_dlss.dll" "${bin}/nvngx_dlss.owo")
        endif()
    endif()
]])

graphics_runtime(nvngx_dlss.dll "NVIDIA/DLSS/${dlss_commit}/lib/Windows_x86_64/rel" "${dlss_hash}")
graphics_runtime(amd_fidelityfx_dx12.dll "GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/${FSR_COMMIT}/PrebuiltSignedDLL"
    12a5081257ec95b0b53ad51b4a87fb3c03f97fe0bbb59f9496968f8d50ef93a6)
graphics_runtime(libxess.dll "intel/xess/${XESS_REV}/bin"
    251659dd84a3e84de67c886a4186e01f3eca49b00641906fe38bb6b807e5d5b7)
graphics_runtime(libxell.dll "intel/xess/${XEFG_REV}/bin"
    d2030dcd694fda8f2ec7e044b13e6db8f0b56d4ba9113a5efad334e3f3ded8c7)
graphics_runtime(libxess_fg.dll "intel/xess/${XEFG_REV}/bin"
    ec5e0c65e075570c6ede72618bb666d0be0c2e10b2ea9762c0fe8cb8e375ab27)

set(streamline_zip "streamline-sdk-${STREAMLINE_TAG}.zip")
fetch_runtime("https://github.com/NVIDIA-RTX/Streamline/releases/download/${STREAMLINE_TAG}/${streamline_zip}"
    "${graphics_dir}/${streamline_zip}"
    32041e51db0cab709a271b72a352281b690c2abbd669a827809401a5dd23956b)
set(streamline_files sl.interposer.dll sl.common.dll sl.dlss_g.dll sl.reflex.dll sl.pcl.dll nvngx_dlssg.dll)
list(TRANSFORM streamline_files PREPEND "bin/x64/")
file(ARCHIVE_EXTRACT INPUT "${graphics_dir}/${streamline_zip}"
    DESTINATION "${graphics_dir}" PATTERNS ${streamline_files})
list(TRANSFORM streamline_files PREPEND "${graphics_dir}/")
install(FILES ${streamline_files} DESTINATION streamline)
