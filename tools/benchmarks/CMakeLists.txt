add_executable(bengine_ui_benchmark ui_benchmark.cpp)
target_link_libraries(bengine_ui_benchmark PRIVATE commons)
target_compile_definitions(bengine_ui_benchmark PRIVATE
    BENGINE_BENCHMARK_BUILD="$<CONFIG>"
    BENGINE_BENCHMARK_COMPILER="${CMAKE_CXX_COMPILER_ID}-${CMAKE_CXX_COMPILER_VERSION}")

add_executable(bengine_profiler_benchmark profiler_benchmark.cpp)
target_link_libraries(bengine_profiler_benchmark PRIVATE commons)

add_executable(bengine_foliage_benchmark foliage_benchmark.cpp)
target_link_libraries(bengine_foliage_benchmark PRIVATE commons)

add_executable(bengine_ecs_benchmark ecs_benchmark.cpp)
target_link_libraries(bengine_ecs_benchmark PRIVATE commons)
