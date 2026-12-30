# NoteApp (v0.1.0-beta)

A native C++ / Qt 6 note-taking app designed specifically for Windows 2-in-1 laptops and styluses.

## Features (Beta v0.1.0)
- **Pressure-sensitive stylus ink** with smooth variable-width strokes and pixel-locked HiDPI offscreen caching (`QPixmap`)
- **Smart palm rejection** (pen-proximity cooldown, contact-size filtering, and ignoring synthesized touch clicks)
- **Touch navigation** across all paper modes: 1-finger free pan with smooth momentum braking & tap-to-stop, 2-finger ID-tracked pinch-to-zoom, wheel/trackpad zoom & pan
- **Brand-agnostic stylus button customization** (works with Lenovo, HP, Surface, Dell, Wacom, etc.) with **Detect** button and **single-press toggle** mode
- **Paper modes & patterns:** A4, Custom size (mm + presets), `Infinite (↓ ← →)`, and full `Infinite Canvas` — with Lined, Grid, Dotted, and Blank backgrounds
- **Zoom Lock & Save Zoom** persisted across launches via `QSettings`
- **Floating pill toolbar** (`Pen | Eraser | Lasso | Mini`) dockable at Top, Bottom, Left, or Right + customizable mini bar
- **Saved Pen Badges** along the left side (colored circles showing pen nib & size)
- **3 Eraser modes:** Whole Stroke, Partial (analytic segment–circle splitting), and Lasso Erase — with customizable radius
- **Separate Lasso Select & Move tool** (circle strokes to drag them around, `Delete` to remove)
- **Undo / Redo** (`Ctrl+Z` / `Ctrl+Y`, plus **2-finger tap = Undo**, **3-finger tap = Redo**)
- **True full-screen mode** (`F11` / `Esc` + top-right round button) and right-side scrollable **Settings** drawer (Gear button)

## Build & Run (Windows + MSYS2 UCRT64)
```bash
# Configure Release build (once)
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release

# Compile
cmake --build build-release

# Run
./build-release/NoteApp.exe
```

## Planned Next Steps
- Notebooks, folders, and local-first saving (OneDrive-ready)
- PDF import & annotation + PDF/PNG export
- Shape snapping & LaTeX math blocks
- Synced audio recording
