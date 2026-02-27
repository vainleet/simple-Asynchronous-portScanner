cmake_minimum_required(VERSION 3.28)   # or 3.31 / 4.0 if your CLion has it
project(untitled8 LANGUAGES CXX)       # ← note: project name matches target

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_WIN32_EXECUTABLE OFF)

find_package(Boost REQUIRED COMPONENTS system)

add_executable(untitled8 main.cpp)

target_link_libraries(untitled8 PRIVATE Boost::system)

# Fix for MinGW + Boost.Asio (Winsock2 linking)
if(MINGW)
    target_link_libraries(untitled8 PRIVATE ws2_32)
    # Optional but sometimes helpful: mswsock for more Winsock extensions
    # target_link_libraries(untitled8 PRIVATE mswsock)
endif()