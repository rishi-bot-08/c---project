cmake_minimum_required(VERSION 3.10)
project(wasteloop CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Threads REQUIRED)
add_executable(wasteloop main.cpp)
target_link_libraries(wasteloop PRIVATE Threads::Threads)

if(WIN32)
  target_link_libraries(wasteloop PRIVATE ws2_32)
  target_compile_definitions(wasteloop PRIVATE _WIN32_WINNT=0x0A00)
endif()
if(MSVC)
  target_compile_options(wasteloop PRIVATE /utf-8)
endif()
