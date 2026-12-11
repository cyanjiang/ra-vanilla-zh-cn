cmake_minimum_required(VERSION 3.20)
# Use forward-slash long paths (CMake 4.3 mishandles backslash escapes).
set(CMAKE_RC_COMPILER "C:/Program Files (x86)/Windows Kits/10/bin/10.0.26100.0/x64/rc.exe" CACHE FILEPATH "" FORCE)
set(CMAKE_MT "C:/Program Files (x86)/Windows Kits/10/bin/10.0.26100.0/x64/mt.exe" CACHE FILEPATH "" FORCE)
project(vc_i18n_inject LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)

# The localisation DLL: self-contained CJK engine + inline hooks.
add_library(vc_i18n_inject SHARED
    dllmain.cpp
    hook.cpp
    symbols.cpp
    engine/vc_i18n.cpp
    engine/ckf.cpp
)
target_include_directories(vc_i18n_inject PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(vc_i18n_inject PRIVATE dbghelp)
# Emit a MAP so crash offsets can be mapped back to functions.
target_link_options(vc_i18n_inject PRIVATE /MAP:vc_i18n_inject.map /MAPINFO:EXPORTS)

# The command-line injector (vc_inject.exe) is obsolete: the single-file GUI
# launcher now embeds and performs injection. injector.cpp is kept as reference.

# Copy the translation tables + fonts next to the built DLL at configure time
# so a test run needs no manual staging.
set(I18N_DIR "${CMAKE_CURRENT_SOURCE_DIR}/engine")
set(OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}")
file(MAKE_DIRECTORY "${OUT_DIR}/i18n/zh-cn")
file(GLOB CKF_FILES "${I18N_DIR}/*.ckf")
foreach(f ${CKF_FILES})
    get_filename_component(fname "${f}" NAME)
    configure_file("${f}" "${OUT_DIR}/i18n/zh-cn/${fname}" COPYONLY)
endforeach()
# The single unified translation table (strings.tsv). The old ui.tsv /
# ra.tsv / vc.tsv / local.json / fmv_zh-cn.tsv are no longer shipped or read.
set(UNIFIED_TABLE "${CMAKE_CURRENT_SOURCE_DIR}/../assets/zh-cn/strings.tsv")
if(NOT EXISTS "${UNIFIED_TABLE}")
    message(FATAL_ERROR "Missing unified translation table: ${UNIFIED_TABLE}")
endif()
configure_file("${UNIFIED_TABLE}" "${OUT_DIR}/i18n/zh-cn/strings.tsv" COPYONLY)

# All cutscene subtitles live in one file: subtitles.srt.
set(SUBTITLE_FILE "${CMAKE_CURRENT_SOURCE_DIR}/../assets/zh-cn/subtitles.srt")
if(NOT EXISTS "${SUBTITLE_FILE}")
    message(FATAL_ERROR "Missing combined subtitle file: ${SUBTITLE_FILE}")
endif()
configure_file("${SUBTITLE_FILE}" "${OUT_DIR}/i18n/zh-cn/subtitles.srt" COPYONLY)
