cmake_minimum_required(VERSION 3.23)

cmake_policy(SET CMP0091 NEW)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>" CACHE STRING "" FORCE)

set(PRODUCT_NAME "Krypton")
project(${PRODUCT_NAME} VERSION 1.17.13 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Configure CommonLibSSE-NG path
if(NOT DEFINED COMMONLIB_SSE_FOLDER)
    if(DEFINED ENV{COMMONLIB_SSE_FOLDER})
        set(COMMONLIB_SSE_FOLDER "$ENV{COMMONLIB_SSE_FOLDER}")
    else()
        set(COMMONLIB_SSE_FOLDER "${CMAKE_CURRENT_SOURCE_DIR}/../donors/CommonLibSSE-NG-alandtse")
    endif()
endif()

set(SKSE_SUPPORT_XBYAK OFF CACHE BOOL "Disable Xbyak" FORCE)
set(ENABLE_SKYRIM_SE ON CACHE BOOL "Enable Skyrim SE (1.5.97)" FORCE)
set(ENABLE_SKYRIM_AE ON CACHE BOOL "Enable Skyrim AE" FORCE)
set(ENABLE_SKYRIM_VR OFF CACHE BOOL "Enable Skyrim VR" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "Disable tests" FORCE)

find_package(spdlog CONFIG REQUIRED)
find_package(imgui CONFIG REQUIRED)
find_package(ZLIB REQUIRED)
find_package(lz4 CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)

add_subdirectory("${COMMONLIB_SSE_FOLDER}" ${CMAKE_CURRENT_BINARY_DIR}/_deps/clib-build)
get_target_property(COMMONLIB_SRC_DIR CommonLibSSE SOURCE_DIR)

include(${COMMONLIB_SRC_DIR}/cmake/CommonLibSSE.cmake)

# Source and header files
file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS "src/*.cpp")
file(GLOB_RECURSE HEADERS CONFIGURE_DEPENDS "include/*.h" "include/*.hpp")

configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/version.rc.in
    ${CMAKE_CURRENT_BINARY_DIR}/version.rc
    @ONLY
)
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/Version.h.in
    ${CMAKE_CURRENT_BINARY_DIR}/generated/KryptonVersion.h
    @ONLY
)

add_commonlibsse_plugin(
    ${PROJECT_NAME}
    NAME "Krypton"
    AUTHOR "Krypton"
    VERSION ${PROJECT_VERSION}
    MINIMUM_SKSE_VERSION 0.0.0.0
    SOURCES
        ${SOURCES}
        ${HEADERS}
        ${CMAKE_CURRENT_BINARY_DIR}/version.rc
)

target_compile_features(${PROJECT_NAME} PRIVATE cxx_std_23)
target_precompile_headers(${PROJECT_NAME} PRIVATE include/PCH.h)

target_compile_definitions(
    ${PROJECT_NAME}
    PRIVATE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        IMGUI_DEFINE_MATH_OPERATORS
)

if(MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE /utf-8)
endif()

target_include_directories(
    ${PROJECT_NAME}
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_BINARY_DIR}/generated
)

# Dear ImGui's core from extern/imgui (the same version as vcpkg's: headers and backends still come from there), built
# with the marks its tests use, for src/UI/UiItems.cpp. Before imgui::imgui, so that its own core is not taken.
add_library(krypton_imgui STATIC
    extern/imgui/imgui.cpp extern/imgui/imgui_draw.cpp extern/imgui/imgui_tables.cpp extern/imgui/imgui_widgets.cpp)
target_compile_definitions(krypton_imgui PRIVATE IMGUI_ENABLE_TEST_ENGINE)
target_include_directories(krypton_imgui PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/extern/imgui $<TARGET_PROPERTY:imgui::imgui,INTERFACE_INCLUDE_DIRECTORIES>)
find_path(KRYPTON_IMGUI_H imgui.h REQUIRED)
file(STRINGS ${KRYPTON_IMGUI_H}/imgui.h _imgui_have REGEX "define IMGUI_VERSION +\"")
string(REGEX MATCH "[0-9]+\\.[0-9.]+[0-9]" _imgui_have "${_imgui_have}")
file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/extern/imgui/imgui.cpp _imgui_core LIMIT_COUNT 1)
if(NOT _imgui_have OR NOT _imgui_core MATCHES "v${_imgui_have}")
    message(FATAL_ERROR "extern/imgui is '${_imgui_core}', the installed imgui is '${_imgui_have}': they must be the same version")
endif()

target_link_libraries(
    ${PROJECT_NAME}
    PRIVATE
        krypton_imgui
        spdlog::spdlog
        imgui::imgui
        ZLIB::ZLIB
        lz4::lz4
        nlohmann_json::nlohmann_json
        d3d11.lib
        dxgi.lib
        d3dcompiler.lib
)

# ---------------------------------------------------------------------------
# Deployment (optional). One DLL runs on SE 1.5.97 and AE 1.6.x, so it can go to two builds.
#   KRYPTON_DEPLOY_DIR            - SKSE/Plugins folder of the SE build; empty = none.
#   KRYPTON_DEPLOY_DIR_AE         - SKSE/Plugins folder of the AE build; empty = none.
#   KRYPTON_MO2_INI_AE            - ModOrganizer.ini of the AE build, written into the
#                                   Krypton.ini deployed there (the repo ini points at the SE build).
#   KRYPTON_DEPLOY_OVERWRITE_INI  - OFF (default): Krypton.ini is copied only if missing,
#                                   so user edits of the deployed ini survive rebuilds.
# All can also come from environment variables of the same name.
# ---------------------------------------------------------------------------
foreach(_v KRYPTON_DEPLOY_DIR KRYPTON_DEPLOY_DIR_AE KRYPTON_MO2_INI_AE)
    if(DEFINED ENV{${_v}})
        set(_kr_default_${_v} "$ENV{${_v}}")
    else()
        set(_kr_default_${_v} "")
    endif()
endforeach()
set(KRYPTON_DEPLOY_DIR "${_kr_default_KRYPTON_DEPLOY_DIR}" CACHE PATH "SE build SKSE/Plugins folder (empty = no deploy)")
set(KRYPTON_DEPLOY_DIR_AE "${_kr_default_KRYPTON_DEPLOY_DIR_AE}" CACHE PATH "AE build SKSE/Plugins folder (empty = no deploy)")
set(KRYPTON_MO2_INI_AE "${_kr_default_KRYPTON_MO2_INI_AE}" CACHE FILEPATH "ModOrganizer.ini of the AE build")
option(KRYPTON_DEPLOY_OVERWRITE_INI "Overwrite an existing deployed Krypton.ini on every build" OFF)

set(_kr_ini_repo "${CMAKE_CURRENT_SOURCE_DIR}/config/Krypton.ini")
function(krypton_add_deploy a_dir a_ini_src a_label)
    set(_dst "${a_dir}/Krypton.ini")
    if(KRYPTON_DEPLOY_OVERWRITE_INI)
        set(_ini_cmd ${CMAKE_COMMAND} -E copy_if_different "${a_ini_src}" "${_dst}")
    else()
        set(_ini_cmd ${CMAKE_COMMAND} -DSRC=${a_ini_src} -DDST=${_dst} -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CopyIfMissing.cmake")
    endif()
    add_custom_command(
        TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${a_dir}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:${PROJECT_NAME}>" "${a_dir}/$<TARGET_FILE_NAME:${PROJECT_NAME}>"
        COMMAND ${_ini_cmd}
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/config/Languages" "${a_dir}/Krypton/Languages"
        COMMENT "Deploying Krypton ${PROJECT_VERSION} (${a_label}) to ${a_dir}"
        VERBATIM
    )
    message(STATUS "Krypton: deploy ${a_label} -> ${a_dir} (overwrite ini: ${KRYPTON_DEPLOY_OVERWRITE_INI})")
endfunction()

if(KRYPTON_DEPLOY_DIR)
    krypton_add_deploy("${KRYPTON_DEPLOY_DIR}" "${_kr_ini_repo}" "SE")
endif()
if(KRYPTON_DEPLOY_DIR_AE AND NOT KRYPTON_DEPLOY_DIR_AE STREQUAL KRYPTON_DEPLOY_DIR)
    set(_kr_ini_ae "${_kr_ini_repo}")
    if(KRYPTON_MO2_INI_AE)
        file(READ "${_kr_ini_repo}" _kr_ini_text)
        string(REGEX REPLACE "\nModOrganizerIni *=[^\n]*" "\nModOrganizerIni = ${KRYPTON_MO2_INI_AE}" _kr_ini_text "${_kr_ini_text}")
        set(_kr_ini_ae "${CMAKE_CURRENT_BINARY_DIR}/deploy_ae/Krypton.ini")
        file(WRITE "${_kr_ini_ae}" "${_kr_ini_text}")
    endif()
    krypton_add_deploy("${KRYPTON_DEPLOY_DIR_AE}" "${_kr_ini_ae}" "AE")
endif()
if(NOT KRYPTON_DEPLOY_DIR AND NOT KRYPTON_DEPLOY_DIR_AE)
    message(STATUS "Krypton: no deploy folder set, post-build deploy disabled")
endif()
