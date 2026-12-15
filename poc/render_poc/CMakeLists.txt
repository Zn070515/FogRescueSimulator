# W2 render-selection PoC and closed-loop demo. Requires FOGRE_BUILD_RENDER_POC=ON,
# which also enables src/renderer (raylib FetchContent shared there).

add_executable(fogrescue_render_poc render_poc.cpp)
target_link_libraries(fogrescue_render_poc PRIVATE raylib FogRescue::Core)

add_executable(fogrescue_closed_loop_demo closed_loop_demo.cpp)
target_link_libraries(fogrescue_closed_loop_demo PRIVATE FogRescue::Render FogRescue::Core
    FogRescue::Algorithms)

if(MSVC)
    target_compile_options(fogrescue_render_poc PRIVATE /W4 /permissive- /utf-8)
    target_compile_options(fogrescue_closed_loop_demo PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(fogrescue_render_poc PRIVATE -Wall -Wextra -Wpedantic ${FOGRE_GCC_EXTRA_WARNINGS})
    target_compile_options(fogrescue_closed_loop_demo PRIVATE -Wall -Wextra -Wpedantic ${FOGRE_GCC_EXTRA_WARNINGS})
endif()
