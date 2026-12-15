add_library(fogrescue_algorithms STATIC
    demo_vision.cpp
    onnx_model_algorithm.cpp
    tflite_model_algorithm.cpp
)
add_library(FogRescue::Algorithms ALIAS fogrescue_algorithms)

target_link_libraries(fogrescue_algorithms PUBLIC FogRescue::Core)
target_compile_features(fogrescue_algorithms PUBLIC cxx_std_20)

if(MSVC)
    target_compile_options(fogrescue_algorithms PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(fogrescue_algorithms PRIVATE -Wall -Wextra -Wpedantic -Wconversion ${FOGRE_GCC_EXTRA_WARNINGS})
endif()
