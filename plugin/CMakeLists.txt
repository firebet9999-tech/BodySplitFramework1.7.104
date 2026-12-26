cmake_minimum_required(VERSION 3.24)

project(BodySplitFramework VERSION 0.5.1 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

# Universal SSE/AE build. Skyrim 1.7.x is detected as AE by the updated
# CommonLibSSE-NG dependency used by the GitHub Actions workflow.
set(ENABLE_SKYRIM_SE ON CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_AE ON CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_VR OFF CACHE BOOL "" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)

set(BSF_DEPS "${CMAKE_CURRENT_SOURCE_DIR}/../deps" CACHE PATH "Third-party dependency directory")
set(BSF_COMMONLIB_DIR "${BSF_DEPS}/CommonLibSSE-NG" CACHE PATH "CommonLibSSE-NG source directory")
set(BSF_SMF_DIR "${BSF_DEPS}/SKSE-Menu-Framework-3" CACHE PATH "SKSE Menu Framework SDK checkout")

if(NOT EXISTS "${BSF_COMMONLIB_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "CommonLibSSE-NG not found: ${BSF_COMMONLIB_DIR}")
endif()
if(NOT EXISTS "${BSF_DEPS}/spdlog")
    # spdlog is provided by vcpkg in CI/local instructions.
    find_package(spdlog CONFIG REQUIRED)
else()
    find_package(spdlog CONFIG REQUIRED)
endif()
find_path(RAPIDCSV_INCLUDE_DIRS "rapidcsv.h" REQUIRED)

# CommonLib's CMakeLists discovers spdlog, rapidcsv and DirectXTK itself.
add_subdirectory("${BSF_COMMONLIB_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/_deps/commonlib-build")
get_target_property(COMMONLIB_SRC_DIR CommonLibSSE SOURCE_DIR)
include("${COMMONLIB_SRC_DIR}/cmake/CommonLibSSE.cmake")

# The SKSE Menu Framework SDK header is distributed in its source repository.
# Add every SDK header directory so its ImGui/FontAwesome includes resolve.
set(BSF_SMF_INCLUDE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/include")
if(EXISTS "${BSF_SMF_DIR}")
    file(GLOB_RECURSE BSF_SMF_HEADERS CONFIGURE_DEPENDS "${BSF_SMF_DIR}/*.h" "${BSF_SMF_DIR}/*.hpp")
    foreach(_header IN LISTS BSF_SMF_HEADERS)
        get_filename_component(_header_dir "${_header}" DIRECTORY)
        list(APPEND BSF_SMF_INCLUDE_DIRS "${_header_dir}")
    endforeach()
    list(REMOVE_DUPLICATES BSF_SMF_INCLUDE_DIRS)
endif()

set(BSF_SOURCES
    src/main.cpp
    src/Settings.cpp
    src/SceneUtil.cpp
    src/GeometrySplit.cpp
    src/Splitter.cpp
    src/Events.cpp
    src/DFRule.cpp
    src/OrganSystem.cpp
    src/OrganChain.cpp
    src/UI.cpp
    src/OBodyLink.cpp
    src/FadeLock.cpp
    src/Inflation.cpp
    src/ModGuards.cpp
    src/CumJet.cpp
    src/StabGut.cpp
    src/PDABridge.cpp
    src/DBFLink.cpp
    src/FrameProbe.cpp
)

add_commonlibsse_plugin(
    BodySplitFramework
    AUTHOR "BodySplitFramework (unofficial 1.7.104 port)"
    VERSION 0.5.1
    SOURCES ${BSF_SOURCES}
)
target_include_directories(BodySplitFramework PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    ${BSF_SMF_INCLUDE_DIRS}
    "${RAPIDCSV_INCLUDE_DIRS}"
)
target_precompile_headers(BodySplitFramework PRIVATE src/PCH.h)
target_compile_options(BodySplitFramework PRIVATE /utf-8 /permissive- /Zc:preprocessor /EHsc /W3 /Zi /bigobj)
target_link_options(BodySplitFramework PRIVATE /DEBUG:FULL /OPT:REF /OPT:ICF)
target_compile_definitions(BodySplitFramework PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
target_link_libraries(BodySplitFramework PRIVATE d3d11 dxgi)

option(BSF_BUILD_OBODY_ADDON "Build the optional OBody random-body add-on" ON)
if(BSF_BUILD_OBODY_ADDON)
    add_commonlibsse_plugin(
        BodySplitFramework_OBodyRandom
        AUTHOR "BodySplitFramework (unofficial 1.7.104 port)"
        VERSION 0.5.1
        SOURCES addon_obody/main.cpp
    )
    target_include_directories(BodySplitFramework_OBodyRandom PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
        ${BSF_SMF_INCLUDE_DIRS}
    )
    target_precompile_headers(BodySplitFramework_OBodyRandom PRIVATE src/PCH.h)
    target_compile_options(BodySplitFramework_OBodyRandom PRIVATE /utf-8 /permissive- /Zc:preprocessor /EHsc /W3 /Zi)
    target_link_options(BodySplitFramework_OBodyRandom PRIVATE /DEBUG:FULL /OPT:REF /OPT:ICF)
    target_compile_definitions(BodySplitFramework_OBodyRandom PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
endif()

target_compile_options(CommonLibSSE PRIVATE /utf-8)
