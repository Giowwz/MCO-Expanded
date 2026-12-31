cmake_minimum_required(VERSION 3.21)
cmake_policy(SET CMP0091 NEW)

project(MCOExpanded VERSION 1.0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

if(PROJECT_SOURCE_DIR STREQUAL PROJECT_BINARY_DIR)
    message(FATAL_ERROR "In-source builds are not allowed.")
endif()

set(SKSE_SUPPORT_XBYAK ON CACHE BOOL "Enable Xbyak support" FORCE)
set(ENABLE_SKYRIM_SE ON CACHE BOOL "Enable Skyrim SE support" FORCE)
set(ENABLE_SKYRIM_AE ON CACHE BOOL "Enable Skyrim AE support" FORCE)
set(ENABLE_SKYRIM_VR OFF CACHE BOOL "Disable Skyrim VR support" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "Disable CommonLib tests" FORCE)

set(CommonLibSSEPath "" CACHE PATH "Path of the CommonLibSSE dependency")
add_subdirectory("${CommonLibSSEPath}" CommonLibSSE)
# CommonLib sets this from its own IPO check, to a value CMake ignores when the check passes.
# Pin it so whole-program optimization does not depend on the configure environment.
set_property(TARGET CommonLibSSE PROPERTY INTERPROCEDURAL_OPTIMIZATION ON)
find_package(spdlog CONFIG REQUIRED)

add_library(${PROJECT_NAME} SHARED
    src/Settings.cpp
    src/UI.cpp
    src/NormalAttackInput.cpp
    src/JumpOwnership.cpp
    src/JumpDiagnostics.cpp
    src/PerklessBash.cpp
    src/NPCCharge.cpp
    src/AttackSpeed.cpp
    src/AttackType.cpp
    src/MoveRelease.cpp
    src/OCPAPowerBash.cpp
    src/AttackKeys.cpp
    src/main.cpp
    src/PCH.h
)

target_link_libraries(${PROJECT_NAME} PRIVATE CommonLibSSE::CommonLibSSE spdlog::spdlog)
target_precompile_headers(${PROJECT_NAME} PRIVATE src/PCH.h)
target_compile_definitions(${PROJECT_NAME} PRIVATE GLM_ENABLE_EXPERIMENTAL _UNICODE)

if(MSVC)
    get_filename_component(MSVC_TOOLSET_ROOT "${CMAKE_CXX_COMPILER}/../../../../" ABSOLUTE)
    target_link_libraries(${PROJECT_NAME} PRIVATE "${MSVC_TOOLSET_ROOT}/lib/x64/msvcprt.lib")
    target_compile_options(${PROJECT_NAME} PRIVATE
        /MP
        /W0
        /WX
        /permissive-
        /Zc:__cplusplus
        /Zc:preprocessor
        /utf-8
        /wd4200
        /wd4201
        /Z7
    )
    # A .pdb so crash loggers can name our functions. /DEBUG would otherwise turn off unused-code removal;
    # /PDBALTPATH keeps the build folder out of the DLL.
    target_link_options(${PROJECT_NAME} PRIVATE /DEBUG:FULL /OPT:REF /OPT:ICF /INCREMENTAL:NO "/PDBALTPATH:%_PDB%")
endif()

set_target_properties(${PROJECT_NAME} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
)
