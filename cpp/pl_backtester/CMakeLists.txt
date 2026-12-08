cmake_minimum_required(VERSION 3.16)
project(pl_backtester CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_compile_options(-Wall -Wextra -Wpedantic)

add_executable(pl_backtest src/main.cpp)
target_include_directories(pl_backtest PRIVATE include)

enable_testing()
add_executable(test_pl_backtester tests/test_pl_backtester.cpp)
target_include_directories(test_pl_backtester PRIVATE include)
add_test(NAME pl_backtester_unit COMMAND test_pl_backtester)
