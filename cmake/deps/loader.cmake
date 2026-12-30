include_guard(GLOBAL)
include(FetchContent)

# The launcher imports CreateDXGIFactory1 directly, before loading the renderer.
# Use the Windows trust store even with MinGW distributions of CMake.
set(archive "${CMAKE_BINARY_DIR}/_deps/ual-10.1.4-x64.zip")
if(NOT EXISTS "${archive}")
    execute_process(COMMAND "$ENV{SystemRoot}/System32/curl.exe" -fsSL
        https://github.com/ThirteenAG/Ultimate-ASI-Loader/releases/download/v10.1.4/Ultimate-ASI-Loader-NoPDB_x64.zip
        -o "${archive}.tmp" COMMAND_ERROR_IS_FATAL ANY)
    file(RENAME "${archive}.tmp" "${archive}")
endif()
FetchContent_Declare(ual
    URL "${archive}"
    URL_HASH SHA256=d16e0fccf13b92c07baf41ef5b3394a085a03027f07186a1fc44085c574ca461
)
FetchContent_MakeAvailable(ual)
install(FILES "${ual_SOURCE_DIR}/dinput8.dll" DESTINATION . RENAME dxgi.dll)
