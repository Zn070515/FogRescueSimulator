function(fogrescue_add_test target source ctest_name)
    add_executable(${target} ${source})
    target_link_libraries(${target} PRIVATE FogRescue::Core)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Wconversion ${FOGRE_GCC_EXTRA_WARNINGS})
    endif()
    add_test(NAME ${ctest_name} COMMAND ${target})
    set_tests_properties(${ctest_name} PROPERTIES TIMEOUT 60 LABELS "core;unit")
endfunction()

fogrescue_add_test(smoke_test smoke_test.cpp smoke.version)
target_compile_definitions(smoke_test PRIVATE
    FOGRE_TEST_EXPECTED_VERSION="${PROJECT_VERSION}"
)
set_tests_properties(smoke.version PROPERTIES TIMEOUT 30 LABELS "smoke")

fogrescue_add_test(test_time test_time.cpp core.time)
fogrescue_add_test(test_event_scheduler test_event_scheduler.cpp core.event_scheduler)
fogrescue_add_test(test_delay_queue test_delay_queue.cpp core.delay_queue)
fogrescue_add_test(test_random test_random.cpp core.random)
fogrescue_add_test(test_session test_session.cpp core.session)
fogrescue_add_test(test_ou_noise test_ou_noise.cpp core.ou_noise)
fogrescue_add_test(test_command_channel test_command_channel.cpp core.command_channel)
fogrescue_add_test(test_camera test_camera.cpp core.camera)
fogrescue_add_test(test_render_model test_render_model.cpp core.render_model)
fogrescue_add_test(test_fog test_fog.cpp core.fog)
fogrescue_add_test(test_screen_camera test_screen_camera.cpp core.screen_camera)
fogrescue_add_test(test_observation test_observation.cpp core.observation)
fogrescue_add_test(test_scene test_scene.cpp core.scene)
target_compile_definitions(test_scene PRIVATE FOGRE_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
fogrescue_add_test(test_scene_editor test_scene_editor.cpp core.scene_editor)
target_compile_definitions(test_scene_editor PRIVATE FOGRE_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
fogrescue_add_test(test_observation_pipeline test_observation_pipeline.cpp core.observation_pipeline)
fogrescue_add_test(test_detection test_detection.cpp core.detection)
fogrescue_add_test(test_runtime test_runtime.cpp core.runtime)
target_compile_definitions(test_runtime PRIVATE FOGRE_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
fogrescue_add_test(test_runtime_async test_runtime_async.cpp core.runtime_async)
fogrescue_add_test(test_demo_vision test_demo_vision.cpp core.demo_vision)
target_link_libraries(test_demo_vision PRIVATE FogRescue::Algorithms)
fogrescue_add_test(test_workbench test_workbench.cpp core.workbench)
target_compile_definitions(test_workbench PRIVATE FOGRE_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_include_directories(test_workbench PRIVATE ${PROJECT_SOURCE_DIR}/third_party)
fogrescue_add_test(test_vehicle test_vehicle.cpp core.vehicle)
target_compile_definitions(test_vehicle PRIVATE FOGRE_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_include_directories(test_vehicle PRIVATE ${PROJECT_SOURCE_DIR}/third_party)
fogrescue_add_test(test_mission test_mission.cpp core.mission)
target_compile_definitions(test_mission PRIVATE FOGRE_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
fogrescue_add_test(test_c_algorithm_adapter test_c_algorithm_adapter.cpp core.c_algorithm_adapter)
fogrescue_add_test(test_algorithm_slot test_algorithm_slot.cpp core.algorithm_slot)
fogrescue_add_test(test_entity_dynamics test_entity_dynamics.cpp core.entity_dynamics)
target_compile_definitions(test_entity_dynamics PRIVATE
    FOGRE_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
fogrescue_add_test(test_sensors test_sensors.cpp core.sensors)
fogrescue_add_test(test_localization test_localization.cpp core.localization)
fogrescue_add_test(test_localization_fusion test_localization_fusion.cpp core.localization_fusion)
fogrescue_add_test(test_collision test_collision.cpp core.collision)
fogrescue_add_test(test_geometry test_geometry.cpp core.geometry)
fogrescue_add_test(test_target_chip test_target_chip.cpp core.target_chip)
fogrescue_add_test(test_target_timing test_target_timing.cpp core.target_timing)
fogrescue_add_test(test_runtime_control test_runtime_control.cpp core.runtime_control)
fogrescue_add_test(test_config_pack test_config_pack.cpp core.config_pack)
target_compile_definitions(test_config_pack PRIVATE FOGRE_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
fogrescue_add_test(test_frame_codec test_frame_codec.cpp core.frame_codec)
add_executable(fogrescue_fake_ffmpeg fake_ffmpeg.cpp)
if(MSVC)
    target_compile_options(fogrescue_fake_ffmpeg PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(fogrescue_fake_ffmpeg PRIVATE -Wall -Wextra -Wpedantic -Wconversion ${FOGRE_GCC_EXTRA_WARNINGS})
endif()

fogrescue_add_test(test_video_export test_video_export.cpp core.video_export)
target_sources(test_video_export PRIVATE
    ${PROJECT_SOURCE_DIR}/poc/video_export/png_writer.cpp
    ${PROJECT_SOURCE_DIR}/poc/video_export/h264_pipe.cpp
)
target_include_directories(test_video_export PRIVATE ${PROJECT_SOURCE_DIR}/poc/video_export)
target_compile_definitions(test_video_export PRIVATE
    FOGRE_FAKE_FFMPEG_PATH="$<TARGET_FILE:fogrescue_fake_ffmpeg>")
add_dependencies(test_video_export fogrescue_fake_ffmpeg)
if(CMAKE_CROSSCOMPILING OR CMAKE_CROSSCOMPILING_EMULATOR)
    # Under QEMU user-mode emulation an emulated binary cannot exec/spawn the
    # target-arch helper binaries directly; skip only the subprocess assertions.
    target_compile_definitions(test_video_export PRIVATE FOGRE_SKIP_SUBPROCESS_TESTS=1)
endif()

fogrescue_add_test(test_video_export_cli test_video_export_cli.cpp core.video_export_cli)
target_include_directories(test_video_export_cli PRIVATE ${PROJECT_SOURCE_DIR}/third_party)
target_compile_definitions(test_video_export_cli PRIVATE
    FOGRE_VIDEO_EXPORT_PATH="$<TARGET_FILE:fogrescue_video_export>"
    FOGRE_FAKE_FFMPEG_PATH="$<TARGET_FILE:fogrescue_fake_ffmpeg>")
add_dependencies(test_video_export_cli fogrescue_video_export fogrescue_fake_ffmpeg)
set_tests_properties(core.video_export_cli PROPERTIES TIMEOUT 120
    LABELS "core;integration;video" SKIP_RETURN_CODE 77)
if(CMAKE_CROSSCOMPILING OR CMAKE_CROSSCOMPILING_EMULATOR)
    target_compile_definitions(test_video_export_cli PRIVATE FOGRE_SKIP_SUBPROCESS_TESTS=1)
endif()
fogrescue_add_test(test_frame_store test_frame_store.cpp core.frame_store)
target_compile_definitions(test_frame_store PRIVATE FOGRE_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
fogrescue_add_test(test_workbench_frame_store test_workbench_frame_store.cpp
    core.workbench_frame_store)
target_compile_definitions(test_workbench_frame_store PRIVATE
    FOGRE_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_include_directories(test_workbench_frame_store PRIVATE ${PROJECT_SOURCE_DIR}/third_party)

if(TARGET fogrescue_example_cv_road_centering AND TARGET fogrescue_example_sensor_fusion_speed_guard AND TARGET fogrescue_example_multirate_task_controller)
    fogrescue_add_test(test_sdk_examples test_sdk_examples.cpp core.sdk_examples)
    target_compile_definitions(test_sdk_examples PRIVATE
        FOGRE_EXAMPLE_CV_PATH="$<TARGET_FILE:fogrescue_example_cv_road_centering>"
        FOGRE_EXAMPLE_FUSION_PATH="$<TARGET_FILE:fogrescue_example_sensor_fusion_speed_guard>"
        FOGRE_EXAMPLE_MULTIRATE_PATH="$<TARGET_FILE:fogrescue_example_multirate_task_controller>"
    )
    add_dependencies(test_sdk_examples
        fogrescue_example_cv_road_centering
        fogrescue_example_sensor_fusion_speed_guard
        fogrescue_example_multirate_task_controller)
    set_tests_properties(core.sdk_examples PROPERTIES TIMEOUT 120
        LABELS "core;integration;plugin;sdk")
endif()

set(FOGRE_ORT_LIBRARY "" CACHE FILEPATH "Optional ONNX Runtime shared library path for inference tests")
fogrescue_add_test(test_onnx_model test_onnx_model.cpp core.onnx_model)
fogrescue_add_test(test_model_profile test_model_profile.cpp core.model_profile)
target_compile_definitions(test_model_profile PRIVATE FOGRE_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_compile_definitions(test_onnx_model PRIVATE FOGRE_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
if(FOGRE_ORT_LIBRARY)
    target_compile_definitions(test_onnx_model PRIVATE FOGRE_ORT_LIBRARY_PATH="${FOGRE_ORT_LIBRARY}")
endif()
set_tests_properties(core.onnx_model PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 LABELS "core;model")

fogrescue_add_test(test_onnx_model_algorithm test_onnx_model_algorithm.cpp core.onnx_model_algorithm)
target_link_libraries(test_onnx_model_algorithm PRIVATE FogRescue::Algorithms)
target_compile_definitions(test_onnx_model_algorithm PRIVATE FOGRE_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
if(FOGRE_ORT_LIBRARY)
    target_compile_definitions(test_onnx_model_algorithm PRIVATE FOGRE_ORT_LIBRARY_PATH="${FOGRE_ORT_LIBRARY}")
endif()
set_tests_properties(core.onnx_model_algorithm PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 LABELS "core;model")

set(FOGRE_LITERT_LIBRARY "" CACHE FILEPATH "Optional LiteRT runtime library path for TFLite tests")
set(FOGRE_TFLITE_MODEL "" CACHE FILEPATH "Optional complex TFLite model path for TFLite tests")
fogrescue_add_test(test_litert_model test_litert_model.cpp core.litert_model)
target_compile_definitions(test_litert_model PRIVATE FOGRE_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
if(FOGRE_LITERT_LIBRARY)
    target_compile_definitions(test_litert_model PRIVATE FOGRE_LITERT_LIBRARY_PATH="${FOGRE_LITERT_LIBRARY}")
endif()
if(FOGRE_TFLITE_MODEL)
    target_compile_definitions(test_litert_model PRIVATE FOGRE_TFLITE_MODEL_PATH="${FOGRE_TFLITE_MODEL}")
endif()
set_tests_properties(core.litert_model PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 LABELS "core;model")

fogrescue_add_test(test_tflite_model_algorithm test_tflite_model_algorithm.cpp
    core.tflite_model_algorithm)
target_link_libraries(test_tflite_model_algorithm PRIVATE FogRescue::Algorithms)
target_compile_definitions(test_tflite_model_algorithm PRIVATE
    FOGRE_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
if(FOGRE_LITERT_LIBRARY)
    target_compile_definitions(test_tflite_model_algorithm PRIVATE
        FOGRE_LITERT_LIBRARY_PATH="${FOGRE_LITERT_LIBRARY}")
endif()
if(FOGRE_TFLITE_MODEL)
    target_compile_definitions(test_tflite_model_algorithm PRIVATE
        FOGRE_TFLITE_MODEL_PATH="${FOGRE_TFLITE_MODEL}")
endif()
set_tests_properties(core.tflite_model_algorithm PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120 LABELS "core;model")

add_executable(test_c_header test_c_header.c)
target_include_directories(test_c_header PRIVATE ${PROJECT_SOURCE_DIR}/include)
if(MSVC)
    target_compile_options(test_c_header PRIVATE /W4 /utf-8)
else()
    target_compile_options(test_c_header PRIVATE -Wall -Wextra -Wpedantic ${FOGRE_GCC_EXTRA_WARNINGS})
endif()
add_test(NAME core.c_header_c COMMAND test_c_header)
set_tests_properties(core.c_header_c PROPERTIES TIMEOUT 60 LABELS "core;unit;c-abi")

# Test plugins for dynamic algorithm loading (shared libraries implementing the C ABI).
add_library(fogrescue_test_plugin_a SHARED plugins/test_plugin_algorithm.c)
target_include_directories(fogrescue_test_plugin_a PRIVATE ${PROJECT_SOURCE_DIR}/include)
target_compile_definitions(fogrescue_test_plugin_a PRIVATE FOGRE_TEST_PLUGIN_ID=1)

add_library(fogrescue_test_plugin_b SHARED plugins/test_plugin_algorithm.c)
target_include_directories(fogrescue_test_plugin_b PRIVATE ${PROJECT_SOURCE_DIR}/include)
target_compile_definitions(fogrescue_test_plugin_b PRIVATE FOGRE_TEST_PLUGIN_ID=2)

add_library(fogrescue_test_plugin_bad_abi SHARED plugins/test_plugin_bad_abi.c)
target_include_directories(fogrescue_test_plugin_bad_abi PRIVATE ${PROJECT_SOURCE_DIR}/include)

add_library(fogrescue_test_plugin_noentry SHARED plugins/test_plugin_noentry.c)
target_include_directories(fogrescue_test_plugin_noentry PRIVATE ${PROJECT_SOURCE_DIR}/include)

add_library(fogrescue_test_plugin_v2 SHARED plugins/test_plugin_v2.c)
target_include_directories(fogrescue_test_plugin_v2 PRIVATE ${PROJECT_SOURCE_DIR}/include)

add_library(fogrescue_test_plugin_v3 SHARED plugins/test_plugin_v3.c)
target_include_directories(fogrescue_test_plugin_v3 PRIVATE ${PROJECT_SOURCE_DIR}/include)

foreach(plugin_target fogrescue_test_plugin_a fogrescue_test_plugin_b
        fogrescue_test_plugin_bad_abi fogrescue_test_plugin_noentry fogrescue_test_plugin_v2
        fogrescue_test_plugin_v3)
    if(MSVC)
        target_compile_options(${plugin_target} PRIVATE /W4 /utf-8)
    else()
        target_compile_options(${plugin_target} PRIVATE -Wall -Wextra -Wpedantic ${FOGRE_GCC_EXTRA_WARNINGS})
    endif()
endforeach()

fogrescue_add_test(test_dynamic_algorithm test_dynamic_algorithm.cpp core.dynamic_algorithm)
target_compile_definitions(test_dynamic_algorithm PRIVATE
    FOGRE_PLUGIN_A_PATH="$<TARGET_FILE:fogrescue_test_plugin_a>"
    FOGRE_PLUGIN_B_PATH="$<TARGET_FILE:fogrescue_test_plugin_b>"
    FOGRE_PLUGIN_BAD_ABI_PATH="$<TARGET_FILE:fogrescue_test_plugin_bad_abi>"
    FOGRE_PLUGIN_NOENTRY_PATH="$<TARGET_FILE:fogrescue_test_plugin_noentry>"
    FOGRE_PLUGIN_V2_PATH="$<TARGET_FILE:fogrescue_test_plugin_v2>"
    FOGRE_PLUGIN_V3_PATH="$<TARGET_FILE:fogrescue_test_plugin_v3>"
)
add_dependencies(test_dynamic_algorithm
    fogrescue_test_plugin_a
    fogrescue_test_plugin_b
    fogrescue_test_plugin_bad_abi
    fogrescue_test_plugin_noentry
    fogrescue_test_plugin_v2
    fogrescue_test_plugin_v3
)
set_tests_properties(core.dynamic_algorithm PROPERTIES TIMEOUT 120 LABELS "core;integration;plugin")

fogrescue_add_test(test_resimulation test_resimulation.cpp core.resimulation)
target_link_libraries(test_resimulation PRIVATE FogRescue::Algorithms)
target_include_directories(test_resimulation PRIVATE ${PROJECT_SOURCE_DIR}/third_party)
target_compile_definitions(test_resimulation PRIVATE
    FOGRE_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
    FOGRE_PLUGIN_V2_PATH="$<TARGET_FILE:fogrescue_test_plugin_v2>"
)
add_dependencies(test_resimulation fogrescue_test_plugin_v2)
set_tests_properties(core.resimulation PROPERTIES TIMEOUT 180
    LABELS "core;integration;unit;resimulation")

if(TARGET FogRescue::Render)
    fogrescue_add_test(test_render_observation_source test_render_observation_source.cpp
        core.render_observation_source)
    target_link_libraries(test_render_observation_source PRIVATE FogRescue::Render)
    set_tests_properties(core.render_observation_source PROPERTIES
        TIMEOUT 120 LABELS "core;renderer;integration")
endif()

# Workspace logic does not require OpenGL/raylib; build and test it on every platform
# (including Linux CI/coverage/sanitizer) so async workspace code is covered.
add_executable(test_workbench_logic
    test_workbench_logic.cpp
    ${PROJECT_SOURCE_DIR}/src/workbench_ui/algorithm_workspace.cpp
    ${PROJECT_SOURCE_DIR}/src/workbench_ui/model_workspace.cpp
    ${PROJECT_SOURCE_DIR}/src/workbench_ui/replay_workspace.cpp
    ${PROJECT_SOURCE_DIR}/src/workbench_ui/scene_map.cpp
    ${PROJECT_SOURCE_DIR}/src/workbench_ui/scene_workspace.cpp
)
target_link_libraries(test_workbench_logic PRIVATE FogRescue::Core FogRescue::Algorithms)
target_include_directories(test_workbench_logic PRIVATE
    ${PROJECT_SOURCE_DIR}/src/workbench_ui
    ${PROJECT_SOURCE_DIR}/third_party
)
if(MSVC)
    target_compile_options(test_workbench_logic PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(test_workbench_logic PRIVATE -Wall -Wextra -Wpedantic -Wconversion ${FOGRE_GCC_EXTRA_WARNINGS})
endif()
target_compile_definitions(test_workbench_logic PRIVATE
    FOGRE_PLUGIN_A_PATH="$<TARGET_FILE:fogrescue_test_plugin_a>"
    FOGRE_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
)
add_dependencies(test_workbench_logic fogrescue_test_plugin_a)
add_test(NAME core.workbench_logic COMMAND test_workbench_logic)
set_tests_properties(core.workbench_logic PROPERTIES TIMEOUT 120
    LABELS "core;unit;workbench")

# Parser fuzz/robustness harness: deterministic standalone smoke test on every
# compiler, plus optional Clang libFuzzer target for CI smoke runs.
add_executable(fogre_fuzz_smoke fuzz_parsers.cpp)
target_link_libraries(fogre_fuzz_smoke PRIVATE FogRescue::Core)
target_compile_definitions(fogre_fuzz_smoke PRIVATE FOGRE_FUZZ_STANDALONE)
if(MSVC)
    target_compile_options(fogre_fuzz_smoke PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(fogre_fuzz_smoke PRIVATE -Wall -Wextra -Wpedantic -Wconversion ${FOGRE_GCC_EXTRA_WARNINGS})
endif()
add_test(NAME core.fuzz_smoke COMMAND fogre_fuzz_smoke)
set_tests_properties(core.fuzz_smoke PROPERTIES TIMEOUT 120 LABELS "core;unit;fuzz")

if(FOGRE_BUILD_FUZZERS)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "FOGRE_BUILD_FUZZERS requires Clang (libFuzzer runtime)")
    endif()
    add_executable(fogre_fuzz_parsers fuzz_parsers.cpp)
    target_link_libraries(fogre_fuzz_parsers PRIVATE FogRescue::Core)
    target_compile_options(fogre_fuzz_parsers PRIVATE
        -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer -O1 -g
        -Wall -Wextra -Wpedantic)
    target_link_options(fogre_fuzz_parsers PRIVATE -fsanitize=fuzzer,address,undefined)
endif()

# Deterministic cross-architecture behavior probe (compared native vs LoongArch/QEMU).
add_executable(fogre_behavior_probe behavior_probe.cpp)
target_link_libraries(fogre_behavior_probe PRIVATE FogRescue::Core FogRescue::Algorithms)
target_include_directories(fogre_behavior_probe PRIVATE ${PROJECT_SOURCE_DIR}/third_party)
if(MSVC)
    target_compile_options(fogre_behavior_probe PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(fogre_behavior_probe PRIVATE -Wall -Wextra -Wpedantic -Wconversion ${FOGRE_GCC_EXTRA_WARNINGS})
endif()
add_test(NAME core.behavior_probe COMMAND fogre_behavior_probe)
set_tests_properties(core.behavior_probe PROPERTIES TIMEOUT 120
    LABELS "core;unit;behavior")
