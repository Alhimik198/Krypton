cmake_minimum_required(VERSION 3.23)

cmake_policy(SET CMP0091 NEW)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>" CACHE STRING "" FORCE)

set(PRODUCT_NAME "Krypton")
project(${PRODUCT_NAME} VERSION 1.10.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Configure CommonLibSSE-NG path
if(NOT DEFINED COMMONLIB_SSE_FOLDER)
    if(DEFINED ENV{COMMONLIB_SSE_FOLDER})
        set(COMMONLIB_SSE_FOLDER "$ENV{COMMONLIB_SSE_FOLDER}")
    else()
        set(COMMONLIB_SSE_FOLDER "${CMAKE_CURRENT_SOURCE_DIR}/../donors/CommonLibSSE-NG")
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

target_link_libraries(
    ${PROJECT_NAME}
    PRIVATE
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
# Deployment (optional)
#   KRYPTON_DEPLOY_DIR            - target SKSE/Plugins folder; empty disables deploy.
#                                   Can also come from the KRYPTON_DEPLOY_DIR env var.
#   KRYPTON_DEPLOY_OVERWRITE_INI  - OFF (default): Krypton.ini is copied only if missing,
#                                   so user edits of the deployed ini survive rebuilds.
# ---------------------------------------------------------------------------
if(DEFINED ENV{KRYPTON_DEPLOY_DIR})
    set(_kr_default_deploy "$ENV{KRYPTON_DEPLOY_DIR}")
else()
    set(_kr_default_deploy "")
endif()
set(KRYPTON_DEPLOY_DIR "${_kr_default_deploy}" CACHE PATH "SKSE/Plugins folder to deploy Krypton.dll/Krypton.ini into (empty = no deploy)")
option(KRYPTON_DEPLOY_OVERWRITE_INI "Overwrite an existing deployed Krypton.ini on every build" OFF)

if(KRYPTON_DEPLOY_DIR)
    set(_kr_ini_src "${CMAKE_CURRENT_SOURCE_DIR}/config/Krypton.ini")
    set(_kr_ini_dst "${KRYPTON_DEPLOY_DIR}/Krypton.ini")
    if(KRYPTON_DEPLOY_OVERWRITE_INI)
        set(_kr_ini_cmd ${CMAKE_COMMAND} -E copy_if_different "${_kr_ini_src}" "${_kr_ini_dst}")
    else()
        set(_kr_ini_cmd ${CMAKE_COMMAND} -DSRC=${_kr_ini_src} -DDST=${_kr_ini_dst}
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CopyIfMissing.cmake")
    endif()

    add_custom_command(
        TARGET ${PROJECT_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${KRYPTON_DEPLOY_DIR}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:${PROJECT_NAME}>" "${KRYPTON_DEPLOY_DIR}/$<TARGET_FILE_NAME:${PROJECT_NAME}>"
        COMMAND ${_kr_ini_cmd}
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/config/Languages" "${KRYPTON_DEPLOY_DIR}/Krypton/Languages"
        COMMENT "Deploying Krypton ${PROJECT_VERSION} to ${KRYPTON_DEPLOY_DIR}"
        VERBATIM
    )
    message(STATUS "Krypton: deploy -> ${KRYPTON_DEPLOY_DIR} (overwrite ini: ${KRYPTON_DEPLOY_OVERWRITE_INI})")
else()
    message(STATUS "Krypton: KRYPTON_DEPLOY_DIR not set, post-build deploy disabled")
endif()
