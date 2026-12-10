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
# Translation assets from the source tree (Red Alert only).
file(GLOB TSV_FILES "${CMAKE_CURRENT_SOURCE_DIR}/../assets/zh-cn/*.tsv")
foreach(f ${TSV_FILES})
    get_filename_component(fname "${f}" NAME)
    # Skip the Tiberian Dawn string table: this build targets Red Alert only.
    if(NOT fname STREQUAL "td.tsv")
        configure_file("${f}" "${OUT_DIR}/i18n/zh-cn/${fname}" COPYONLY)
    endif()
endforeach()
# Community Chinese dictionary (SUN_I18N_Assets) and movie subtitles.
set(LOCALJSON "${CMAKE_CURRENT_SOURCE_DIR}/../assets/zh-cn/local.json")
if(EXISTS "${LOCALJSON}")
    configure_file("${LOCALJSON}" "${OUT_DIR}/i18n/zh-cn/local.json" COPYONLY)
endif()
