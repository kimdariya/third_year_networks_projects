cmake_minimum_required(VERSION 3.10)
project(tcp-file-transfer CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_executable(socks5_proxy
        src/main.cpp
        src/Socks5Proxy.cpp
        src/Connection.cpp
        src/DnsResolver.cpp)

target_include_directories(socks5_proxy PRIVATE include)
target_compile_options(socks5_proxy PRIVATE -Wall -Wextra)