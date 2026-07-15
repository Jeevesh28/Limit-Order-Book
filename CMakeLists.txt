cmake_minimum_required(VERSION 3.16)
project(limit_order_book CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Threads REQUIRED)

add_library(lob_core
  src/order_book.cpp src/matching_engine.cpp src/snapshot.cpp
  src/protocol.cpp src/exchange.cpp)
target_include_directories(lob_core PUBLIC include)
target_link_libraries(lob_core PUBLIC Threads::Threads)
target_compile_options(lob_core PRIVATE -Wall -Wextra -Wpedantic)

add_executable(engine src/tcp_server.cpp src/main.cpp)
target_link_libraries(engine PRIVATE lob_core)

add_executable(unit_tests tests/unit_tests.cpp)
target_link_libraries(unit_tests PRIVATE lob_core)

enable_testing()
add_test(NAME unit_tests COMMAND unit_tests)
