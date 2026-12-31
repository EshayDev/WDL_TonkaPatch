cmake_minimum_required(VERSION 4.2)
set(CMAKE_POLICY_VERSION_MINIMUM 3.10)

project(WDL_TonkaPatch VERSION 0.1.1 LANGUAGES CXX RC)
set(PLUGIN_VERSION "${PROJECT_VERSION}")

if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "WDL_TonkaPatch requires 64-bit Windows")
endif()

set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
option(TONKAPATCH_WERROR "Treat warnings as errors" OFF)

include(cmake/deps/mINI.cmake)
include(cmake/deps/spdlog.cmake)
include(cmake/deps/safetyhook.cmake)
include(cmake/deps/antilag.cmake)
include(cmake/deps/dlss.cmake)
include(cmake/deps/fsr.cmake)
include(cmake/deps/xess.cmake)
include(cmake/deps/xefg.cmake)
include(cmake/deps/streamline.cmake)

set(PLUGIN_NAME "${PROJECT_NAME}")
set(GENERATED_DIR "${CMAKE_BINARY_DIR}/generated")
configure_file(src/resources/plugin_info.hpp.in "${GENERATED_DIR}/plugin_info.hpp" @ONLY)
configure_file(src/resources/version.rc.in "${GENERATED_DIR}/${PLUGIN_NAME}.rc" @ONLY)

add_library(${PROJECT_NAME} SHARED src/dllmain.cpp src/init.cpp src/config/settings.cpp
    src/startup.cpp src/game/addresses.cpp src/rendering/frames.cpp
    src/hooks/intro.cpp src/hooks/startup_cursor.cpp src/hooks/online_wait.cpp
    src/hooks/cutscene_bars.cpp src/hooks/frame_limits.cpp
    src/rendering/dlss.cpp src/rendering/upscale.cpp src/rendering/latency.cpp
    src/rendering/fsr.cpp src/rendering/xess.cpp
    src/rendering/fsr_fg.cpp src/rendering/xefg.cpp src/rendering/streamline.cpp
    src/rendering/hudless.cpp
    src/rendering/dlss_fg.cpp src/rendering/temporal_params.cpp src/rendering/temporal_gate.cpp
    "${GENERATED_DIR}/${PLUGIN_NAME}.rc")
set_target_properties(${PROJECT_NAME} PROPERTIES
    CXX_STANDARD 23 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF PREFIX "" SUFFIX ".asi")
target_include_directories(${PROJECT_NAME} PRIVATE src "${GENERATED_DIR}")
target_compile_definitions(${PROJECT_NAME} PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX SPDLOG_WCHAR_FILENAMES UNICODE _UNICODE)
target_compile_options(${PROJECT_NAME} PRIVATE /W4 $<$<BOOL:${TONKAPATCH_WERROR}>:/WX>)
target_link_libraries(${PROJECT_NAME} PRIVATE mINI spdlog::spdlog_header_only safetyhook user32 dxgi AntiLag2::Headers NGX::Headers)
target_link_libraries(${PROJECT_NAME} PRIVATE FSR::Headers XeSS::Headers XeFG::Headers Streamline::Headers)

set(config "${PROJECT_NAME}.ini")
add_custom_target(copy_config
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${PROJECT_NAME}>"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PROJECT_SOURCE_DIR}/${config}"
            "$<TARGET_FILE_DIR:${PROJECT_NAME}>/${config}" VERBATIM)
add_dependencies(${PROJECT_NAME} copy_config)
install(FILES "$<TARGET_FILE:${PROJECT_NAME}>" "${config}" DESTINATION .)

include(cmake/deps/loader.cmake)
include(cmake/graphics.cmake)
set(CPACK_GENERATOR ZIP)
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY OFF)
set(CPACK_PACKAGE_FILE_NAME "${PROJECT_NAME}")
set(CPACK_PACKAGE_DIRECTORY "${PROJECT_SOURCE_DIR}/out/release-${PLUGIN_VERSION}")
include(CPack)
