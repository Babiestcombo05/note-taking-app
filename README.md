# NoteApp

A fast, native **C++20 / Qt 6** handwritten note-taking & PDF studio designed for 2-in-1 laptops, tablets, and desktops on **Windows** and **Linux**.

---

## Download (No Terminal Needed!)

| Platform | Download | How to Run |
| :--- | :--- | :--- |
| **Windows 10 / 11 (64-bit)** | [**Download NoteApp-Windows-x64.zip**](https://github.com/Babiestcombo05/note-taking-app/releases/latest/download/NoteApp-Windows-x64.zip) | Right-click ZIP → **Extract All…** → double-click **`NoteApp.exe`** |
| **Linux (x86_64 AppImage)** | [**Download NoteApp-Linux-x86_64.AppImage**](https://github.com/Babiestcombo05/note-taking-app/releases/latest/download/NoteApp-Linux-x86_64.AppImage) | Right-click → **Properties** → enable **Executable as Program** → double-click |

> You can also browse all versions on the [**Releases page**](https://github.com/Babiestcombo05/note-taking-app/releases).

---

## Features

- **Visual Library & Folders:** GoodNotes-style shelf with 3D-tabbed folders, 12 vector folder symbols, custom cover images for both folders and notebooks, and **drag-and-drop** moving.
- **Local-First & Cloud Sync:** Real OS folders and `.noteapp` files with built-in sync setup for **OneDrive, Google Drive, Dropbox, iCloud, or custom cloud folders** (including Windows green-tick offline pinning).
- **Smooth Stylus & Touch Input:** Palm rejection, Stylus / Ballpoint / Fountain pens, Dashed & Dotted strokes, adjustable Pressure Sensitivity & Stabilization, bottom-layer Highlighter/Marker, 3-mode Eraser (Stroke / Partial / Lasso), Laser Pointer, and custom Stickers.
- **Smart Shape Recognition:** Draw and hold to snap perfect straight lines (with angle readout), circles, ellipses, rectangles, squares, triangles, pentagons, and hexagons — resizable & rotatable with Lasso.
- **PDF Studio & Multi-Format Export:**
  - Import PDFs at **Exact PDF size**, with **Extra writing space next to the PDF** (Right / Left / Both sides), or on an **Infinite Canvas** with razor-sharp zoom-adaptive rendering and magnetic page alignment.
  - Customize **Infinite Canvas direction locks** (block any combination of Top, Bottom, Left, Right).
  - Export any note to **PDF, PNG, JPEG, WebP, or SVG**.
- **Gestures & Shortcuts:** 1-finger inertial pan, 2-finger pinch zoom, 2-finger tap Undo, 3-finger tap Redo, `F11` Full Screen, and brand-agnostic stylus button customization.

---

## Building from Source (Optional, for Developers)

- **Requirements:** CMake ≥ 3.21, Ninja, C++20 compiler, Qt 6 (`Widgets`, `Pdf`, `Svg`).
- **Windows (MSYS2 UCRT64):**
  ```powershell
  powershell -ExecutionPolicy Bypass -File scripts\package_windows.ps1
  ```
- **Linux (Ubuntu / Debian):**
  ```bash
  sudo apt install cmake ninja-build g++ qt6-base-dev qt6-pdf-dev qt6-svg-dev
  cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
  cmake --build build
  ./build/NoteApp
  ```
