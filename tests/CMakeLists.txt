add_executable(smoke_test smoke_test.cpp)
target_link_libraries(smoke_test PRIVATE FogRescue::Core)

if(MSVC)
    target_compile_options(smoke_test PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(smoke_test PRIVATE -Wall -Wextra -Wpedantic -Wconversion)
endif()

target_compile_definitions(smoke_test PRIVATE
    FOGRE_TEST_EXPECTED_VERSION="${PROJECT_VERSION}"
)

add_test(NAME smoke.version COMMAND smoke_test)
