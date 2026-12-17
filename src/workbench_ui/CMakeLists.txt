# Optional graphical workbench main workspace (requires FOGRE_BUILD_RENDERER).
add_executable(fogrescue_workbench_gui
    algorithm_workspace.cpp
    main.cpp
    model_workspace.cpp
    replay_workspace.cpp
    scene_map.cpp
    scene_workspace.cpp
    ui_canvas.cpp
    workbench_session.cpp
)
target_link_libraries(fogrescue_workbench_gui PRIVATE
    FogRescue::Render
    FogRescue::Core
    FogRescue::Algorithms
    raylib
)
target_include_directories(fogrescue_workbench_gui PRIVATE
    ${PROJECT_SOURCE_DIR}/third_party
)
target_compile_features(fogrescue_workbench_gui PRIVATE cxx_std_20)
if(MSVC)
    target_compile_options(fogrescue_workbench_gui PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(fogrescue_workbench_gui PRIVATE -Wall -Wextra -Wpedantic ${FOGRE_GCC_EXTRA_WARNINGS})
endif()
