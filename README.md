# GeoSzkic

<img src="packaging/icon/icon.png" width="96" alt="GeoSzkic">

**English** | [Polski](README.pl.md)

A native desktop tool for surveyors working with DXF drawings. It previews a drawing, splits polygons into lines, manages survey points and places their numbers on a sketch without touching the linework, then prints to scale. It is meant for small jobs that do not justify opening a full GIS. It was called geoTools up to version 0.2.0.

| | |
|---|---|
| Language | C++20 |
| User interface | Qt 6 Widgets (in Polish) |
| Coordinate conversion | PROJ |
| Build | CMake 3.21+, Ninja |
| Platform | macOS on Apple Silicon, 64-bit Windows 10 (1809) or newer, tested automatically on Windows Server 2022; Linux is untested |
| Developed with | macOS: Qt 6.12.1, PROJ 9.9.1, Apple Clang 21. Windows: Qt 6.8.3, Visual Studio 2022 |

## Features

- **Preview** with per-layer visibility; right-click a layer to get the total length of its lines, show only that layer, delete it or export it; several layers can go to one DXF
- **Look of layers**: line widths and dashes from the DXF, your own color, moving to the back or front; the saved DXF is not changed by this
- **Hiding a layer**, e.g. one cable, also hides the points that lie on it
- **Search** (Ctrl+F) for texts of the drawing and point numbers
- **Polygons to lines** on a new layer, with shared sides output once and arcs kept as arcs
- **Points** snapped to vertices (W), placed anywhere on a line (L) or anywhere at all, or imported from TXT/CSV, saved on a layer you choose
- **Points for staking out**: every vertex, and long sides divided into equal parts of e.g. at most 40 m
- **Back to work**: points of a DXF saved in GeoSzkic can be edited again when it is opened, with their numbers in place
- **Point numbers** that avoid lines, texts, points and each other, and can be dragged; a number placed further away stands on a line joined to its point. The point sign (circle, dot or x), its size and colour can be chosen
- **Sign of a point** can be moved on the sketch only, e.g. out of a large symbol; the list and the DXF keep the true coordinates
- **Numbering in the order you choose** (N): click the points one after another or a whole line, and the list in the table follows
- **Length of the selected line** from beginning to end, also when it is built from several pieces on one layer, or along the line through the clicked points A, B, C…; in metres from the file coordinates
- **Texts**: add your own, move and turn them; texts of the drawing can be moved, turned, resized, changed or removed too, and shown larger or smaller
- **Descriptions**: copying, text on a leader and your own library of ready descriptions
- **Sheets** placed on the drawing by hand, any number of them printed together in the order you choose; a place for a title block can be left empty at the bottom
- **Projects** (`.geoszkic`): points, numbers, texts, sheets and the view are saved without touching the DXF; the drawing can be replaced with a newer one and the program points out what no longer fits
- **Several drawings**: another DXF can be attached, also from another coordinate system, and saved together
- **Print and PDF** from A4 to A0 at any scale, with an optional frame, title block, coordinate list on the sheet or on its own page, page numbers starting from any number and a north arrow
- **Coordinate systems**: PL-2000 zones 5–8 and PL-1992, detected automatically
- **Toolbar** divided into named groups: project, editing, view, drawing, points and printing
- **Recent** drawings and projects on the start screen and in the File menu; the window layout and paper size are remembered
- **Undo and redo** (200 steps) and a recovery copy after a crash

## Quick start

### Windows

Run `GeoSzkic-Setup.exe`. It installs for the current user, without administrator rights, and adds GeoSzkic to "Open with" for `.dxf` files. The installer is not signed, so Windows may show a warning: choose **More info → Run anyway**. Maintainers can take the latest build from the [Actions page](https://github.com/kuba-guider/GeoSzkic/actions/workflows/windows.yml), as the `GeoSzkic-Setup` artifact.

### macOS

```bash
brew install qtbase proj cmake ninja
```

```bash
./packaging/build-mac.sh
```

```bash
open dist/GeoSzkic.app
```

To try it, open `examples/przylacze_energetyczne.dxf` and import `examples/punkty_pomiar.txt`: a made-up power connection with 20 survey points in PL-2000 zone 6.

## Architecture

```mermaid
flowchart LR
  DXF[DXF file] --> R[DxfReader]
  R --> D[Drawing]
  TXT[TXT / CSV] --> P[PointsIO]
  D --> S[Session]
  P --> S
  S --> L[Labels]
  S --> V[Render]
  L --> V
  V --> M[MapView]
  V --> PR[PrintDialog]
  S --> W[DxfWriter]
  L --> W
  W --> OUT[New DXF file]
```

The code is split into two static libraries, so the core can be tested without a window.

**`geocore`** (`src/core`, Qt Core and Gui types only)

| File | Responsibility |
|---|---|
| `Drawing.h` | Data model: layers, primitives, block inserts, points, segments |
| `DxfReader` | Tokenizer and parser for ASCII DXF |
| `DxfWriter` | Appends to, and removes from, the original bytes |
| `Crs` | Coordinate system detection and conversion |
| `PointsIO` | Parsing point files and guessing their system and column order |
| `Measure` | Lengths of whole lines and the shortest way along lines from A to B |
| `Tools` | Polygons to lines, vertex collection, point numbering |

**`geoui`** (`src/ui`)

| File | Responsibility |
|---|---|
| `Session` | Document state, undo stack, visibility, recovery data |
| `Labels` | Collision-free placement of point numbers |
| `Render` | Drawing shared by the screen, the print preview and the printer |
| `MapView` | Pan, zoom, snapping, selection, dragging numbers |
| `PrintDialog` | Sheet geometry, preview and printing |
| `PointModel`, `MainWindow` | Point table, panels, menus, file operations |

`Session::apply()` is the only entry point for undoable edits. It stores a snapshot of points, added lines and deleted layers; Qt's implicit sharing keeps the snapshots cheap.

## How it works

### DXF reading

The file is tokenized into group code/value pairs that keep their byte offsets. Text is decoded as UTF-8 from AC1021 (AutoCAD 2007) on. Older files use `$DWGCODEPAGE`: Windows-1250 is the default, and any other code page is read as Latin-1.

| Handling | Entities |
|---|---|
| Drawn | `LINE`, `LWPOLYLINE`, `POLYLINE`, `CIRCLE`, `ARC`, `ELLIPSE`, `SPLINE`, `POINT`, `TEXT`, `MTEXT`, `ATTRIB`, `SOLID`, `TRACE`, `3DFACE`, `INSERT`, `DIMENSION`, `LEADER`, `HATCH` (light fill and outline, without the pattern) |
| Counted and reported, not drawn | everything else, e.g. `MULTILEADER`, and polyline meshes |
| Ignored | paper space, invisible entities, `ATTDEF`, `VIEWPORT` |

Nested blocks are expanded up to 16 levels, including arrays, non-uniform scale and mirrored (`230 = -1`) coordinate systems. Other extrusion directions are not applied. Drawings are limited to 3 million primitives.

### DXF writing

The writer never regenerates the drawing. It works on the original bytes and only:

1. inserts new `LAYER` records before the end of the layer table,
2. inserts new entities before the end of the `ENTITIES` section,
3. updates `$HANDSEED`,
4. cuts out entities and layer records when a layer is deleted or exported on its own.

With no edits the output is byte-identical to the input. From R13 on, new objects get unique handles, subclass markers and the model space owner. A layer record is removed only when nothing left in the file refers to it by name or handle. Point numbers are saved as `TEXT` fitted to a fixed width (`72 = 5`), so a different CAD font cannot push them onto a line.

Files are written through `QSaveFile`, so an interrupted save leaves no partial file. The program refuses to overwrite the source drawing.

### Coordinate systems

| System | EPSG | Central meridian | Scale factor | False easting | False northing |
|---|---|---|---|---|---|
| PL-2000 zone 5 | 2176 | 15° | 0.999923 | 5 500 000 | 0 |
| PL-2000 zone 6 | 2177 | 18° | 0.999923 | 6 500 000 | 0 |
| PL-2000 zone 7 | 2178 | 21° | 0.999923 | 7 500 000 | 0 |
| PL-2000 zone 8 | 2179 | 24° | 0.999923 | 8 500 000 | 0 |
| PL-1992 | 2180 | 19° | 0.9993 | 500 000 | −5 300 000 |

All of them use the GRS80 ellipsoid. The projections are defined in the code, so `proj.db` is not needed. The system is guessed from the median position of the objects, and swapped axes are recognised.

**Axis convention:** the interface and text files follow Polish surveying practice, where X is north and Y is east. In the DXF, CAD X is east. In the code, `QPointF.x()` is always east in display ("world") space.

### Point files

One point per row: `number X Y [H]`, separated by spaces, tabs, semicolons or commas. Decimal commas, a header row, comments starting with `#` or `//`, and a code before the coordinates are accepted. Encoding is UTF-8, with Windows-1250 as the fallback. The system and column order that put the points closest to the drawing are suggested and can be changed.

### Number placement

Number height is set in millimetres on paper, so the layout depends on the sketch scale, which the main window and the print window share.

1. Visible lines, texts and point markers become obstacles in a uniform grid.
2. Numbers moved by hand are placed first, as close as possible to where they were dropped.
3. The others are tried on growing rings around their point, starting at the upper right.
4. A number placed further away gets a leader line, which may cross the drawing but not another number.

The clearance is 0.18 of the number height, but at least 0.3 mm on paper. The search is greedy, not globally optimal, and capped at 60 million comparisons, so dense drawings at small scales cannot freeze the program. A number with no free space goes to the closest place without other numbers and texts, even on a line, and the program says how many there are.

### Tolerances

| Case | Value |
|---|---|
| Point lying on a line (hiding layers, numbering along a line) | 20 mm |
| Same vertex when adding points or merging sides | 1 mm |
| Same position when importing an existing number | 10 mm |
| Closing a polyline with a repeated last vertex | 0.5 mm |

## Development

### Build and test

```bash
cmake -S . -B build -G Ninja
```

```bash
cmake --build build
```

```bash
ctest --test-dir build --output-on-failure
```

`core_test` covers parsing, writing, coordinate systems and point files. `ui_test` drives the real window offscreen with simulated mouse and keyboard input, including an independent check that no number touches a line.

| Variable for `ui_test` | Effect |
|---|---|
| `SHOTS=<existing directory>` | Saves screenshots, PDFs and DXFs for inspection |
| `BIG=<file.dxf>` | Runs the timing test on a large drawing (skipped otherwise) |

To look for memory errors, build with AddressSanitizer and UBSan:

```bash
cmake -S . -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DGEOSZKIC_SANITIZE=ON
```

`roundtrip in.dxf out.dxf` converts every polygon, adds every vertex as a point and saves the result, which is handy for checking the output with another DXF library.

### Packaging for Windows

`packaging/build-windows.ps1` builds the program with MSVC, runs the tests and creates `dist\GeoSzkic-Setup.exe` with Inno Setup. It needs Visual Studio 2022 with C++, Qt 6 for MSVC in `PATH`, vcpkg and Inno Setup 6. PROJ comes from vcpkg without network and TIFF support.

The GitHub workflow `.github/workflows/windows.yml` runs the same script for `main`, `windows-build` and pull requests. It then installs the program silently, opens the sample drawing, checks that no library is loaded from outside the installation folder, and uninstalls it. Pushing a tag such as `v0.1.0` also publishes the installer on the Releases page.

### Packaging for macOS

`packaging/build-mac.sh [output.app]` builds a release, bundles Qt and PROJ with `macdeployqt`, rewrites the remaining Homebrew library paths and applies an ad-hoc signature. The default output is `dist/GeoSzkic.app`.

After raising the version, run `python3 packaging/icon/make_icon.py` on a Mac: the icon carries the version number.

The app needs an Apple Silicon Mac and at least the macOS version the Homebrew libraries were built for (currently 26). Supporting older systems means building against the official Qt packages. Without an Apple Developer signature, macOS warns when the app is opened on another Mac.

### Adding a tool

1. Put the logic in `src/core/Tools`, without any window code, and test it in `core_test`.
2. Add an operation to `MainWindow` that returns an error message, or an empty string on success.
3. Change the document through `Session::apply()`, so that undo and recovery work.
4. Add the button in `MainWindow::buildToolbar`.

Code comments are in English; interface texts are in Polish.

### Recovery files

Unsaved work is written one second after each document change to `~/Library/Application Support/GeoSzkic/GeoSzkic/kopia-<pid>.json` (on Windows `%APPDATA%\GeoSzkic\GeoSzkic`) and removed on a normal exit. A lock file keeps running copies of the program apart.

## Limitations

- DWG and binary DXF are not supported.
- Numbers do not avoid objects that are not drawn, such as hatches. Those objects stay in the saved file.
- Polygons inside blocks are not converted to lines.
- Deleting a layer also deletes the blocks inserted on it. Exporting a layer skips its objects that belong to blocks on other layers.
- Saved files were checked by hand with [ezdxf](https://ezdxf.mozman.at/) during development (this is not part of the tests), but have not been verified in AutoCAD.
