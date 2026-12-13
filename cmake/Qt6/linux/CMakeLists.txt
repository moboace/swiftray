message(STATUS "CMake Configuring for Linux")

# QT Base Settings
if(NOT DEFINED QT_ROOT_DIR)
  if(EXISTS "${CMAKE_SOURCE_DIR}/../.qt/6.7.2/gcc_64")
    set(QT_ROOT_DIR "${CMAKE_SOURCE_DIR}/../.qt/6.7.2/gcc_64")
  else()
    set(QT_ROOT_DIR "$ENV{HOME}/Qt/6.7.2/gcc_64")
  endif()
endif()
if(EXISTS "${QT_ROOT_DIR}")
  list(PREPEND CMAKE_PREFIX_PATH "${QT_ROOT_DIR}")
endif()

# Set build type if none was specified
set(_default_build_type "RelWithDebInfo")
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE "${_default_build_type}" CACHE STRING "Choose the type of build." FORCE)
  set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS "Debug" "Release" "MinSizeRel" "RelWithDebInfo")
endif()

if(NOT CMAKE_CONFIGURATION_TYPES)
  message(STATUS "Using \"${CMAKE_GENERATOR}\" generator and build type \"${CMAKE_BUILD_TYPE}\"")
else()
  message(STATUS "Using \"${CMAKE_GENERATOR}\" generator (multi-config)")
endif()

# Setup include path
get_filename_component(SRC_DIR "src" REALPATH)
include_directories(
  ${CMAKE_BINARY_DIR} # Generated config.h before SRC_DIR so tracked src/config.h stays untouched
  third_party
  ${SRC_DIR}
)

# ==== Find dependency packages ====
find_package(Qt6 COMPONENTS Core Widgets Quick QuickWidgets WebSockets Network OpenGL QuickControls2 Qml Gui Svg SerialPort OpenGLWidgets Core5Compat REQUIRED)
find_package(Qt6Gui COMPONENTS Private REQUIRED)
find_package(Qt6Widgets COMPONENTS Private REQUIRED)
find_package(Qt6Svg COMPONENTS Private REQUIRED)
find_package(OpenCV REQUIRED)
find_package(Boost REQUIRED COMPONENTS thread OPTIONAL_COMPONENTS system)
find_package(LibXml2 REQUIRED)
find_package(Cairo REQUIRED)
find_package(GLib REQUIRED)
find_package(Poppler REQUIRED)
include(${CMAKE_SOURCE_DIR}/cmake/onnxruntime.cmake)

set_property(DIRECTORY APPEND
  PROPERTY COMPILE_DEFINITIONS
  $<$<VERSION_EQUAL:${Boost_MAJOR_VERSION}.${Boost_MINOR_VERSION},1.81>:BOOST_PHOENIX_STL_TUPLE_H_>
)

# ==== Generate config.h in build directory ====
configure_file(${CMAKE_SOURCE_DIR}/cmakeconfig.h.in ${CMAKE_BINARY_DIR}/config.h)

# ==== General included headers ====
include_directories(
  ${Qt6Gui_PRIVATE_INCLUDE_DIRS}
  ${Qt6Svg_PRIVATE_INCLUDE_DIRS}
  ${Qt6Widgets_PRIVATE_INCLUDE_DIRS}
  ${OpenCV_INCLUDE_DIRS}
)

# ==== Executable target ====
add_executable(${PROJECT_NAME}
  ${SRC_DIR}/main.cpp
)

set_target_properties(${PROJECT_NAME} PROPERTIES
  BUILD_RPATH "${ORT_DIR}/lib;${QT_ROOT_DIR}/lib"
  INSTALL_RPATH "$ORIGIN/lib;${ORT_DIR}/lib;${QT_ROOT_DIR}/lib"
)

target_sources(${PROJECT_NAME} PRIVATE
  "qml.qrc"
)

# ==== Subdirectory sources ====
add_subdirectory(src)
add_subdirectory(third_party)

add_library(third_party_libs INTERFACE)
target_link_libraries(third_party_libs INTERFACE
  clipper
  QxPotrace
  libdxfrw
  liblcs
)

# ==== Link and include libraries ====
target_link_libraries(${PROJECT_NAME} PRIVATE
  Qt6::Core
  Qt6::Qml
  Qt6::Quick
  Qt6::QuickWidgets
  Qt6::Gui
  Qt6::Svg
  Qt6::Widgets
  Qt6::QuickControls2
  Qt6::Core5Compat
  Qt6::WebSockets
  Qt6::Network
  Qt6::SerialPort
  Qt6::OpenGL
  Qt6::OpenGLWidgets
  opencv_core
  opencv_imgproc
  opencv_flann
  third_party_libs
  Poppler::Poppler
  Cairo::Cairo
  GLib::GLib
  GLib::GObject
  LibXml2::LibXml2
  Boost::thread
  ${ORT_LIBRARY}
  ${CMAKE_DL_LIBS}
)

target_include_directories(${PROJECT_NAME} PRIVATE
  ${ORT_INCLUDE_DIR}
  ${LIBXML2_INCLUDE_DIR}
  ${Boost_INCLUDE_DIRS}
)

# Copy MobileSAM models next to the binary so SegmentWorker::modelsDir() finds them
add_custom_command(
  TARGET ${PROJECT_NAME} POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${SEGMENT_MODELS_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/models"
)
