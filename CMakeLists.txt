cmake_minimum_required(VERSION 3.21)

project(Scripta VERSION 1.0 LANGUAGES CXX)

# Use modern C++20
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Export compile_commands.json so editors/IntelliSense find Qt & src headers
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Automatically run Qt's Meta-Object Compiler (signals & slots) and Resource Compiler (app icon)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

# Find Qt 6 modules
find_package(Qt6 REQUIRED COMPONENTS Widgets Pdf Multimedia Network)

# Modular source layout
add_executable(NoteApp
    src/main.cpp

    # Core data, math & preferences
    src/core/Types.h
    src/core/StrokeMath.h
    src/core/StrokeMath.cpp
    src/core/ShapeRecognizer.h
    src/core/ShapeRecognizer.cpp
    src/core/StickerStore.h
    src/core/StickerStore.cpp
    src/core/NoteStorage.h
    src/core/NoteStorage.cpp
    src/core/NoteExporter.h
    src/core/NoteExporter.cpp
    src/core/AudioManager.h
    src/core/AudioManager.cpp
    src/core/LatexMathRenderer.h
    src/core/LatexMathRenderer.cpp
    src/core/OneNoteImporter.h
    src/core/OneNoteImporter.cpp
    src/core/PdfRenderUtil.h
    src/core/AppSettings.h
    src/core/AppSettings.cpp

    # Drawing surface & rendering
    src/canvas/CanvasRenderer.h
    src/canvas/CanvasRenderer.cpp
    src/canvas/Canvas.h
    src/canvas/Canvas.cpp

    # User interface
    src/ui/Icons.h
    src/ui/Icons.cpp
    src/ui/ToolDialogs.h
    src/ui/ToolDialogs.cpp
    src/ui/SettingsDrawer.h
    src/ui/SettingsDrawer.cpp
    src/ui/LeftToolSidebar.h
    src/ui/LeftToolSidebar.cpp
    src/ui/PageManagerDialog.h
    src/ui/PageManagerDialog.cpp
    src/ui/NewNoteDialog.h
    src/ui/NewNoteDialog.cpp
    src/ui/OneNoteImportDialog.h
    src/ui/OneNoteImportDialog.cpp
    src/ui/LibraryView.h
    src/ui/LibraryView.cpp
    src/ui/MainWindow.h
    src/ui/MainWindow.cpp

    # Embedded app icon resource
    resources/app.qrc
)

if(WIN32)
    target_sources(NoteApp PRIVATE resources/app.rc)
endif()

# Allow clean includes like #include "core/Types.h" and #include "ui/MainWindow.h"
target_include_directories(NoteApp PRIVATE src)

target_link_libraries(NoteApp PRIVATE Qt6::Widgets Qt6::Pdf Qt6::Multimedia Qt6::Network)
if(WIN32)
    target_link_libraries(NoteApp PRIVATE shell32)
endif()

# Output binary as Scripta (.exe on Windows) and hide background console window
set_target_properties(NoteApp PROPERTIES
    OUTPUT_NAME "Scripta"
    WIN32_EXECUTABLE ON
)
