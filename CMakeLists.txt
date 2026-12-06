cmake_minimum_required(VERSION 3.20)
project(aether_core LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(OpenSSL 1.1.1 REQUIRED)
find_package(Threads REQUIRED)

add_executable(aether-core
  src/main.cpp
  src/crypto.cpp
  src/chaos.cpp
  src/chronos.cpp
  src/server.cpp
)
target_compile_options(aether-core PRIVATE -Wall -Wextra -Wpedantic -O2)
target_link_libraries(aether-core PRIVATE OpenSSL::Crypto Threads::Threads)
