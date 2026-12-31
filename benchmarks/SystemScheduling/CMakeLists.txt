add_executable(SystemSchedulingBench src/main.cpp)

target_link_libraries(SystemSchedulingBench PUBLIC benchmark::benchmark freyr::freyr)
