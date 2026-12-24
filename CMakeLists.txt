cmake_minimum_required(VERSION 3.21)
project(GeoSzkic VERSION 0.4.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
option(GEOSZKIC_SANITIZE "Detect memory errors (for tests)" OFF)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets PrintSupport Test)
find_package(PROJ CONFIG REQUIRED)

if(MSVC)
  add_compile_options(/W4 /utf-8)
  add_compile_definitions(_USE_MATH_DEFINES NOMINMAX)
else()
  add_compile_options(-Wall -Wextra)
endif()
if(GEOSZKIC_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

# Core: DXF, coordinate systems, points. No windows, so it can be tested on its own.
add_library(geocore STATIC
  src/core/Crs.cpp
  src/core/DxfReader.cpp
  src/core/DxfWriter.cpp
  src/core/Measure.cpp
  src/core/PointsIO.cpp
  src/core/Tools.cpp)
target_include_directories(geocore PUBLIC src/core)
target_link_libraries(geocore PUBLIC Qt6::Core Qt6::Gui PRIVATE PROJ::proj)

add_library(geoui STATIC
  src/ui/Labels.cpp
  src/ui/MainWindow.cpp
  src/ui/MapView.cpp
  src/ui/PointModel.cpp
  src/ui/PrintDialog.cpp
  src/ui/Render.cpp
  src/ui/Session.cpp
  src/ui/Sheets.cpp)
qt_add_resources(geoui icons PREFIX /icons BASE src/ui/icons FILES
  src/ui/icons/open.png
  src/ui/icons/save.png
  src/ui/icons/select.png
  src/ui/icons/points.png
  src/ui/icons/snap-corner.png
  src/ui/icons/snap-line.png
  src/ui/icons/numbers.png
  src/ui/icons/renumber.png
  src/ui/icons/arrange.png
  src/ui/icons/copy.png
  src/ui/icons/to-layer.png
  src/ui/icons/delete.png
  src/ui/icons/points-in.png
  src/ui/icons/points-out.png
  src/ui/icons/lines.png
  src/ui/icons/fit.png
  src/ui/icons/lengths.png
  src/ui/icons/search.png
  src/ui/icons/attach.png
  src/ui/icons/project.png
  src/ui/icons/sheets.png
  src/ui/icons/texts.png
  src/ui/icons/undo.png
  src/ui/icons/redo.png
  src/ui/icons/print.png)
target_include_directories(geoui PUBLIC src/ui)
target_link_libraries(geoui PUBLIC geocore Qt6::Widgets Qt6::PrintSupport)

add_executable(GeoSzkic MACOSX_BUNDLE WIN32 src/main.cpp)
target_link_libraries(GeoSzkic PRIVATE geoui)
if(WIN32)
  target_sources(GeoSzkic PRIVATE packaging/windows.rc)
elseif(APPLE)
  target_sources(GeoSzkic PRIVATE packaging/icon/GeoSzkic.icns)
  set_source_files_properties(packaging/icon/GeoSzkic.icns PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
endif()
set_target_properties(GeoSzkic PROPERTIES
  MACOSX_BUNDLE_INFO_PLIST ${CMAKE_SOURCE_DIR}/packaging/Info.plist.in)

enable_testing()
add_executable(core_test tests/core_test.cpp)
target_link_libraries(core_test PRIVATE geocore Qt6::Test)
add_test(NAME core COMMAND core_test)
add_executable(ui_test tests/ui_test.cpp)
target_link_libraries(ui_test PRIVATE geoui Qt6::Test)
add_test(NAME ui COMMAND ui_test)
if(NOT WIN32) # on Windows the tests use the real platform plugin
  set_tests_properties(ui PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

# Test helper: reads a DXF, appends lines and points, writes a new file.
add_executable(roundtrip tests/roundtrip.cpp)
target_link_libraries(roundtrip PRIVATE geocore)
target_compile_definitions(core_test PRIVATE TEST_DATA="${CMAKE_SOURCE_DIR}/tests/data")
target_compile_definitions(ui_test PRIVATE TEST_DATA="${CMAKE_SOURCE_DIR}/tests/data")
