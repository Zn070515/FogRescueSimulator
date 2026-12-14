function(fogrescue_add_test target source ctest_name)
    add_executable(${target} ${source})
    target_link_libraries(${target} PRIVATE FogRescue::Core)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Wconversion)
    endif()
    add_test(NAME ${ctest_name} COMMAND ${target})
endfunction()

fogrescue_add_test(smoke_test smoke_test.cpp smoke.version)
target_compile_definitions(smoke_test PRIVATE
    FOGRE_TEST_EXPECTED_VERSION="${PROJECT_VERSION}"
)

fogrescue_add_test(test_time test_time.cpp core.time)
fogrescue_add_test(test_event_scheduler test_event_scheduler.cpp core.event_scheduler)
fogrescue_add_test(test_delay_queue test_delay_queue.cpp core.delay_queue)
fogrescue_add_test(test_random test_random.cpp core.random)
fogrescue_add_test(test_session test_session.cpp core.session)
fogrescue_add_test(test_ou_noise test_ou_noise.cpp core.ou_noise)
fogrescue_add_test(test_command_channel test_command_channel.cpp core.command_channel)
