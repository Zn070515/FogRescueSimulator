# Formal optional renderer module: raylib 5.5 fetched via FetchContent.
# Enabled with -DFOGRE_BUILD_RENDERER=ON (or -DFOGRE_BUILD_RENDER_POC=ON).

include(FetchContent)

set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(BUILD_GAMES OFF CACHE BOOL "" FORCE)
set(PLATFORM Desktop CACHE STRING "" FORCE)

FetchContent_Declare(
    raylib
    GIT_REPOSITORY https://github.com/raysan5/raylib.git
    GIT_TAG 5.5
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(raylib)

add_library(fogrescue_renderer STATIC
    observation_source.cpp
    world_renderer.cpp
)
add_library(FogRescue::Render ALIAS fogrescue_renderer)

target_include_directories(fogrescue_renderer
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
)
target_link_libraries(fogrescue_renderer PUBLIC FogRescue::Core PRIVATE raylib)
target_compile_features(fogrescue_renderer PUBLIC cxx_std_20)

if(MSVC)
    target_compile_options(fogrescue_renderer PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(fogrescue_renderer PRIVATE -Wall -Wextra -Wpedantic -Wconversion ${FOGRE_GCC_EXTRA_WARNINGS})
endif()

add_executable(fogrescue_render_stage_demo
    ${PROJECT_SOURCE_DIR}/poc/render_poc/render_stage_demo.cpp
)
target_link_libraries(fogrescue_render_stage_demo PRIVATE FogRescue::Render FogRescue::Core)
target_include_directories(fogrescue_render_stage_demo PRIVATE ${PROJECT_SOURCE_DIR}/third_party)
if(MSVC)
    target_compile_options(fogrescue_render_stage_demo PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(fogrescue_render_stage_demo PRIVATE -Wall -Wextra -Wpedantic ${FOGRE_GCC_EXTRA_WARNINGS})
endif()

# Offline deterministic re-simulation + arbitrary-view PNG re-render tool.
add_executable(fogrescue_rerender
    ${PROJECT_SOURCE_DIR}/poc/resim_rerender/main.cpp
)
target_link_libraries(fogrescue_rerender PRIVATE FogRescue::Render FogRescue::Core FogRescue::Algorithms)
target_include_directories(fogrescue_rerender PRIVATE ${PROJECT_SOURCE_DIR}/third_party)
if(MSVC)
    target_compile_options(fogrescue_rerender PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(fogrescue_rerender PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion ${FOGRE_GCC_EXTRA_WARNINGS})
endif()
install(TARGETS fogrescue_rerender RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
