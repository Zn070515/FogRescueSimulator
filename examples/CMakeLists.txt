# C SDK example algorithm plugins. These are intentionally small, dependency-free
# C examples for the experimental/incomplete ABI v2; all gains and thresholds
# are uncalibrated placeholders for interface validation, not official rules.

add_library(fogrescue_example_cv_road_centering SHARED
    algorithms/cv_road_centering.c)
add_library(fogrescue_example_sensor_fusion_speed_guard SHARED
    algorithms/sensor_fusion_speed_guard.c)
add_library(fogrescue_example_multirate_task_controller SHARED
    algorithms/multirate_task_controller.c)

foreach(example_target
        fogrescue_example_cv_road_centering
        fogrescue_example_sensor_fusion_speed_guard
        fogrescue_example_multirate_task_controller)
    target_include_directories(${example_target} PRIVATE ${PROJECT_SOURCE_DIR}/include)
    target_compile_definitions(${example_target} PRIVATE FOGRE_ALGORITHM_BUILDING_DLL)
    set_target_properties(${example_target} PROPERTIES
        C_STANDARD 11
        C_STANDARD_REQUIRED ON
        C_EXTENSIONS OFF)
    if(MSVC)
        target_compile_options(${example_target} PRIVATE /W4 /utf-8)
    else()
        target_compile_options(${example_target} PRIVATE
            -Wall -Wextra -Wpedantic -Wconversion ${FOGRE_GCC_EXTRA_WARNINGS})
    endif()
    install(TARGETS ${example_target}
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
        LIBRARY DESTINATION ${CMAKE_INSTALL_BINDIR}
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
endforeach()
