set(BENCHMARK_ENABLE_TESTING OFF)
set(BENCHMARK_ENABLE_GTEST_TESTS OFF)
set(BENCHMARK_ENABLE_INSTALL OFF)

FetchContent_Declare(
        google-benchmark
        GIT_REPOSITORY "https://github.com/google/benchmark.git"
        GIT_TAG "v1.9.5"
)
FetchContent_MakeAvailable(google-benchmark)

add_subdirectory(ComponentArray)
add_subdirectory(EcsHotPath)
add_subdirectory(SparseSet)
add_subdirectory(ComponentOps)
add_subdirectory(MPMCQueue)
add_subdirectory(HierarchyTransform)
add_subdirectory(HierarchyScenarios)
add_subdirectory(HierarchyChildren)
add_subdirectory(SystemScheduling)
