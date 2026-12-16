FetchContent_Declare(
  gtest
  GIT_REPOSITORY "https://github.com/google/googletest"
  GIT_TAG        "v1.17.0"
)
FetchContent_MakeAvailable(gtest)

include(GoogleTest)

include_directories(${gtest_SOURCE_DIR}/include ${gtest_SOURCE_DIR})

file(GLOB_RECURSE TESTS_SRC
        "src/**.cpp"
)

add_executable(Tests_run ${TESTS_SRC}
        src/EmptyApp.hpp)

target_compile_definitions(Tests_run PUBLIC -DFREYR_BUILDING_TESTS)
target_link_libraries(Tests_run gtest gtest_main freyr::freyr)
target_include_directories(Tests_run PUBLIC ${gtest_SOURCE_DIR}/include ../include)

gtest_discover_tests(Tests_run)

if (FREYR_BUILD_SHARED)
    add_library(FreyrTestPlugin SHARED plugin/Plugin.cpp)
    target_compile_definitions(FreyrTestPlugin PRIVATE FREYR_TEST_PLUGIN_BUILDING)
    target_link_libraries(FreyrTestPlugin PUBLIC freyr::freyr)
    target_include_directories(FreyrTestPlugin PUBLIC ../include)
    if (MINGW)
        set_target_properties(FreyrTestPlugin PROPERTIES PREFIX "")
    endif ()

    target_compile_definitions(Tests_run PRIVATE FREYR_TEST_SHARED_PLUGIN)
    target_link_libraries(Tests_run FreyrTestPlugin)
endif ()
