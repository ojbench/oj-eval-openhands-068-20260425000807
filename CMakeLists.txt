
cmake_minimum_required(VERSION 3.10)
project(TLSFAllocator CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Set compiler flags for optimization
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -O2 -Wall -Wextra -Wpedantic")

# Create the executable
add_executable(code
    allocator.cpp
    main.cpp
)

# Include directories
target_include_directories(code PRIVATE .)
