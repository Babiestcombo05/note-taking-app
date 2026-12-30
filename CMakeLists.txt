cmake_minimum_required(VERSION 3.21)

project(NoteApp VERSION 0.1 LANGUAGES CXX)

# Use modern C++20
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Export compile_commands.json so editors/IntelliSense know where Qt headers live
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Automatically run Qt's Meta-Object Compiler (needed later for signals & slots)
set(CMAKE_AUTOMOC ON)

# Find Qt 6 (for Step 1 we only need Widgets; we will add Pdf/Multimedia later)
find_package(Qt6 REQUIRED COMPONENTS Widgets)

# Define our executable from our source files
add_executable(NoteApp
    src/main.cpp
    src/Canvas.h
    src/Canvas.cpp
)

# Link our executable against Qt6 Widgets
target_link_libraries(NoteApp PRIVATE Qt6::Widgets)

# Hide the background console window on Windows when launching the GUI app
set_target_properties(NoteApp PROPERTIES
    WIN32_EXECUTABLE ON
)
