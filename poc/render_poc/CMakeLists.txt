# W2 render-selection PoC (optional, requires network for FetchContent).
# Build with -DFOGRE_BUILD_RENDER_POC=ON. Not part of the default build.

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

add_executable(fogrescue_render_poc render_poc.cpp)
target_link_libraries(fogrescue_render_poc PRIVATE raylib FogRescue::Core)

add_executable(fogrescue_closed_loop_demo closed_loop_demo.cpp)
target_link_libraries(fogrescue_closed_loop_demo PRIVATE raylib FogRescue::Core FogRescue::Algorithms)

if(MSVC)
    target_compile_options(fogrescue_render_poc PRIVATE /W4 /permissive- /utf-8)
    target_compile_options(fogrescue_closed_loop_demo PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(fogrescue_render_poc PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(fogrescue_closed_loop_demo PRIVATE -Wall -Wextra -Wpedantic)
endif()
