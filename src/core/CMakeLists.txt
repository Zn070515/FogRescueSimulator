add_library(fogrescue_core STATIC
    algorithm_slot.cpp
    c_algorithm_adapter.cpp
    camera.cpp
    collision.cpp
    command_channel.cpp
    detection.cpp
    dynamic_algorithm.cpp
    entity_dynamics.cpp
    event_scheduler.cpp
    experiment_log.cpp
    file_replace.cpp
    fog.cpp
    frame_codec.cpp
    frame_store.cpp
    geometry.cpp
    image_preprocess.cpp
    litert_model.cpp
    localization.cpp
    localization_fusion.cpp
    mission.cpp
    model_profile.cpp
    observation.cpp
    observation_pipeline.cpp
    onnx_model.cpp
    ou_noise.cpp
    random.cpp
    render_model.cpp
    resimulation.cpp
    runtime.cpp
    scene.cpp
    scene_editor.cpp
    screen_camera.cpp
    sensors.cpp
    session.cpp
    sha256.cpp
    target_chip.cpp
    target_timing.cpp
    time.cpp
    vehicle.cpp
    vehicle_camera.cpp
    version.cpp
    workbench.cpp
)
add_library(FogRescue::Core ALIAS fogrescue_core)

target_include_directories(fogrescue_core
    PUBLIC
        $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
set_target_properties(fogrescue_core PROPERTIES EXPORT_NAME Core)
target_include_directories(fogrescue_core SYSTEM PRIVATE
    ${PROJECT_SOURCE_DIR}/third_party
    ${PROJECT_SOURCE_DIR}/third_party/litert
)
find_package(Threads REQUIRED)
target_link_libraries(fogrescue_core PUBLIC ${CMAKE_DL_LIBS} Threads::Threads)

target_compile_features(fogrescue_core PUBLIC cxx_std_20)

if(MSVC)
    target_compile_options(fogrescue_core PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(fogrescue_core PRIVATE -Wall -Wextra -Wpedantic -Wconversion ${FOGRE_GCC_EXTRA_WARNINGS})
endif()

target_compile_definitions(fogrescue_core PRIVATE FOGRE_VERSION="${PROJECT_VERSION}")
