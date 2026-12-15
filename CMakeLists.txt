cmake_minimum_required(VERSION 3.25)

project(FogRescueSimulator
    VERSION 0.1.0
    DESCRIPTION "High-fidelity virtual-physical driving simulator for the Fog Rescue competition"
    LANGUAGES C CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(FOGRE_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
if(FOGRE_WARNINGS_AS_ERRORS)
    if(MSVC)
        add_compile_options(/WX)
    else()
        add_compile_options(-Werror)
    endif()
endif()

option(FOGRE_SECURITY_HARDENING "Enable supported compiler/linker security hardening flags" ON)
if(FOGRE_SECURITY_HARDENING)
    if(MSVC)
        add_compile_options(/sdl /guard:cf)
        add_link_options(/guard:cf /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT)
    else()
        add_compile_options(-fstack-protector-strong)
        add_link_options(-Wl,-z,relro -Wl,-z,now)
    endif()
endif()

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    set(FOGRE_GCC_EXTRA_WARNINGS -Wuse-after-free=3 -Wdangling-pointer=2)
else()
    set(FOGRE_GCC_EXTRA_WARNINGS "")
endif()

# Emit compile_commands.json for clangd / IDEs.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Planned module graph (docs/07_STACK_AND_ADR.md):
#   sim_core <- world / mission / vehicle_interface / observation
#   renderer consumes snapshots; runtime consumes observations and emits commands;
#   workbench / cli compose services. Core must not depend on GPU, UI or inference.
# Only the W0 build-chain skeleton exists at the moment.
add_subdirectory(src/core)
add_subdirectory(src/algorithms)
add_subdirectory(poc/workbench_demo)

# Optional formal renderer (raylib fetched via FetchContent; off by default).
option(FOGRE_BUILD_RENDERER "Build formal optional renderer module (requires network for raylib)" OFF)
# Optional graphical workbench main workspace; implies the formal renderer module.
option(FOGRE_BUILD_WORKBENCH_GUI "Build graphical workbench main workspace (requires renderer)" OFF)
# Optional libFuzzer parser harness (requires Clang with -fsanitize=fuzzer).
option(FOGRE_BUILD_FUZZERS "Build libFuzzer parser harness (Clang only)" OFF)
# Optional W2 render-selection PoC; implies the formal renderer module.
option(FOGRE_BUILD_RENDER_POC "Build raylib offscreen render PoC (requires network)" OFF)
if((FOGRE_BUILD_RENDER_POC OR FOGRE_BUILD_WORKBENCH_GUI) AND NOT FOGRE_BUILD_RENDERER)
    set(FOGRE_BUILD_RENDERER ON CACHE BOOL "Build formal optional renderer module" FORCE)
endif()
if(FOGRE_BUILD_RENDERER)
    add_subdirectory(src/renderer)
endif()
if(FOGRE_BUILD_WORKBENCH_GUI)
    add_subdirectory(src/workbench_ui)
endif()
if(FOGRE_BUILD_RENDER_POC)
    add_subdirectory(poc/render_poc)
endif()

enable_testing()
add_subdirectory(tests)
