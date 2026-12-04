cmake_minimum_required(VERSION 3.22)
project(TinkerFab VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(TINKERFAB_BUILD_TESTS "Build automated tests" ON)

find_package(OpenCASCADE REQUIRED)
find_package(nlohmann_json 3.10 REQUIRED)
find_package(spdlog REQUIRED)
find_package(pugixml REQUIRED)
find_package(ZLIB REQUIRED)
find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets Network OpenGL OpenGLWidgets)

if(MSVC)
  add_compile_options(/W3 /utf-8 /permissive- /bigobj)
  add_compile_definitions(_USE_MATH_DEFINES NOMINMAX)
else()
  add_compile_options(-Wall -Wextra -Wno-deprecated-declarations)
endif()

# OCCT 7.8 renamed the data-exchange toolkits.
if(TARGET TKDESTEP)
  set(OCCT_EXCHANGE TKDESTEP TKDESTL TKXSBase)
else()
  set(OCCT_EXCHANGE TKSTEP TKSTEPBase TKSTEPAttr TKSTEP209 TKSTL TKXSBase)
endif()

add_library(tfcore STATIC
  src/core/Math.cpp
  src/core/Node.cpp
  src/core/Geometry.cpp
  src/core/Document.cpp
  src/core/ProjectIO.cpp
  src/core/Import.cpp
  src/core/Snapping.cpp
  src/core/Clay.cpp
  src/core/Threads.cpp
  src/core/Shaping.cpp
  src/core/ThreeMf.cpp
  src/core/Textures.cpp
)
target_include_directories(tfcore PUBLIC src)
target_include_directories(tfcore SYSTEM PRIVATE third_party/nanosvg)
target_include_directories(tfcore SYSTEM PUBLIC ${OpenCASCADE_INCLUDE_DIR})
target_link_libraries(tfcore
  PUBLIC TKernel TKMath TKG2d TKG3d TKGeomBase TKBRep TKGeomAlgo TKTopAlgo
         TKPrim TKBO TKBool TKFillet TKOffset TKMesh TKShHealing ${OCCT_EXCHANGE}
  PRIVATE nlohmann_json::nlohmann_json pugixml::pugixml ZLIB::ZLIB)

# The Model Context Protocol, for AI apps.
add_library(tfmcp STATIC src/mcp/McpProtocol.cpp src/mcp/Tools.cpp)
target_include_directories(tfmcp PUBLIC src)
target_link_libraries(tfmcp PUBLIC nlohmann_json::nlohmann_json)

add_library(tfapp STATIC
  src/app/AiLink.cpp
  src/app/AiSetup.cpp
  src/app/Viewport.cpp
  src/app/AdvancedPanel.cpp
  src/app/SculptPanel.cpp
  src/app/TexturePanel.cpp
  src/app/SketchDialog.cpp
  src/app/MainWindow.cpp
  src/app/ShapeLibrary.cpp
  src/app/PropertiesPanel.cpp
  src/app/ObjectTree.cpp
  src/app/Icons.cpp
  src/app/Theme.cpp
  src/app/TextShape.cpp
)
set_target_properties(tfapp PROPERTIES AUTOMOC ON)
target_compile_definitions(tfapp PRIVATE TINKERFAB_VERSION="${PROJECT_VERSION}")
target_link_libraries(tfapp PUBLIC tfcore tfmcp Qt6::Network Qt6::Core Qt6::Gui Qt6::Widgets
  Qt6::OpenGL Qt6::OpenGLWidgets spdlog::spdlog)

add_executable(tinkerfab src/app/main.cpp)
qt_add_resources(tinkerfab appicon PREFIX /icons BASE packaging/icon
  FILES packaging/icon/tinkerfab.png)
if(WIN32)
  target_sources(tinkerfab PRIVATE packaging/icon/tinkerfab.rc)
endif()
target_link_libraries(tinkerfab PRIVATE tfapp)
set_target_properties(tinkerfab PROPERTIES WIN32_EXECUTABLE ON MACOSX_BUNDLE ON
  MACOSX_BUNDLE_BUNDLE_NAME TinkerFab
  MACOSX_BUNDLE_ICON_FILE tinkerfab.icns
  MACOSX_BUNDLE_GUI_IDENTIFIER io.github.sacredhills.tinkerfab)

# The helper an AI app starts; it talks to the open window.
add_executable(tinkerfab-mcp src/mcp/bridge.cpp)
target_link_libraries(tinkerfab-mcp PRIVATE tfmcp Qt6::Core Qt6::Network)
if(APPLE) # ship it inside the application bundle
  set_target_properties(tinkerfab-mcp PROPERTIES RUNTIME_OUTPUT_DIRECTORY
    "${CMAKE_BINARY_DIR}/tinkerfab.app/Contents/MacOS")
else()
  install(TARGETS tinkerfab-mcp RUNTIME DESTINATION bin)
endif()

install(TARGETS tinkerfab RUNTIME DESTINATION bin BUNDLE DESTINATION .)

if(UNIX AND NOT APPLE)
  include(cmake/Packaging.cmake)
endif()

if(TINKERFAB_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
