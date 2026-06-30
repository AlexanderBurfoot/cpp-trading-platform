cmake_minimum_required(VERSION 3.16)
project(trading_platform VERSION 1.0.0 LANGUAGES CXX)

# C++20 required
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Compiler warnings
option(TRADING_WERROR "Treat warnings as errors (used in CI)" OFF)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(
        -Wall
        -Wextra
        -Wpedantic
        -Werror=return-type
        -Wno-unused-parameter
    )
    if(TRADING_WERROR)
        add_compile_options(-Werror)
    endif()
    
    # Optimization flags for Release
    set(CMAKE_CXX_FLAGS_RELEASE "-O3 -DNDEBUG")
    
    # Debug flags
    set(CMAKE_CXX_FLAGS_DEBUG "-g -O0")
endif()

# Output directories
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

# Header-only library interface
add_library(trading_lib INTERFACE)
target_include_directories(trading_lib INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

# Threading support
find_package(Threads REQUIRED)
target_link_libraries(trading_lib INTERFACE Threads::Threads)

# Example application
add_executable(trading_example examples/main.cpp)
target_link_libraries(trading_example PRIVATE trading_lib Threads::Threads)

# Backtest runner tool
add_executable(backtest_runner tools/backtest_runner.cpp)
target_link_libraries(backtest_runner PRIVATE trading_lib Threads::Threads)

# Tests
option(BUILD_TESTS "Build tests" ON)
if(BUILD_TESTS)
    enable_testing()

    # The tests assert() their expectations. Release builds define NDEBUG, which
    # turns every assert into a no-op and would make the suite pass without
    # checking anything. Force assertions on for test targets regardless of the
    # build type so ctest verifies real behavior even under -O3.
    set(TRADING_TEST_DEFS $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-UNDEBUG>)

    set(TRADING_TESTS
        types order_book lockfree order_manager pricing quoting hedging
        routing execution historical strategy backtest analytics simulation
        attribution risk portfolio ml demo reference signals config
        observability latency shadow)

    foreach(test_name IN LISTS TRADING_TESTS)
        add_executable(test_${test_name} tests/test_${test_name}.cpp)
        target_link_libraries(test_${test_name} PRIVATE trading_lib Threads::Threads)
        target_compile_options(test_${test_name} PRIVATE ${TRADING_TEST_DEFS})
        add_test(NAME test_${test_name} COMMAND test_${test_name})
    endforeach()
endif()

# Benchmarks (optional) — only wired up if the sources are actually present, so
# enabling the option without a benchmarks/ directory doesn't break configure.
option(BUILD_BENCHMARKS "Build benchmarks" OFF)
if(BUILD_BENCHMARKS)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/benchmark_order_book.cpp")
        add_executable(benchmark_order_book benchmarks/benchmark_order_book.cpp)
        target_link_libraries(benchmark_order_book PRIVATE trading_lib Threads::Threads)
        target_compile_options(benchmark_order_book PRIVATE -O3)
    else()
        message(WARNING "BUILD_BENCHMARKS=ON but benchmarks/ sources are missing; skipping.")
    endif()
endif()

# Installation
install(TARGETS trading_lib
    EXPORT trading_platform_targets
    INCLUDES DESTINATION include
)

install(DIRECTORY include/trading
    DESTINATION include
)

install(EXPORT trading_platform_targets
    FILE trading_platform_targets.cmake
    NAMESPACE trading::
    DESTINATION lib/cmake/trading_platform
)

# Package configuration
include(CMakePackageConfigHelpers)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/trading_platform_config_version.cmake"
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
)

configure_package_config_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/trading_platform_config.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/trading_platform_config.cmake"
    INSTALL_DESTINATION lib/cmake/trading_platform
)

install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/trading_platform_config.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/trading_platform_config_version.cmake"
    DESTINATION lib/cmake/trading_platform
)

# Print configuration summary
message(STATUS "")
message(STATUS "=== Trading Platform Configuration ===")
message(STATUS "  Version: ${PROJECT_VERSION}")
message(STATUS "  C++ Standard: ${CMAKE_CXX_STANDARD}")
message(STATUS "  Build Type: ${CMAKE_BUILD_TYPE}")
message(STATUS "  Tests: ${BUILD_TESTS}")
message(STATUS "  Benchmarks: ${BUILD_BENCHMARKS}")
message(STATUS "")
