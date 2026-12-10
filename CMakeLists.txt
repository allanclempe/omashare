cmake_minimum_required(VERSION 3.21)
project(omashare LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(PkgConfig REQUIRED)
find_package(Qt6 REQUIRED COMPONENTS Concurrent Core Gui Network Qml Quick QuickControls2 DBus Svg Test)
find_package(LayerShellQt REQUIRED)
pkg_check_modules(WaylandClient REQUIRED IMPORTED_TARGET wayland-client)
find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)

set(PROTOCOL_XMLS
  /usr/share/wayland-protocols/staging/ext-foreign-toplevel-list/ext-foreign-toplevel-list-v1.xml
  /usr/share/wayland-protocols/staging/ext-image-capture-source/ext-image-capture-source-v1.xml
  /usr/share/wayland-protocols/staging/ext-image-copy-capture/ext-image-copy-capture-v1.xml
  /usr/share/wayland-protocols/staging/ext-workspace/ext-workspace-v1.xml
  ${CMAKE_CURRENT_SOURCE_DIR}/protocols/wlr-foreign-toplevel-management-unstable-v1.xml
  ${CMAKE_CURRENT_SOURCE_DIR}/protocols/hyprland-toplevel-mapping-v1.xml
  ${CMAKE_CURRENT_SOURCE_DIR}/protocols/hyprland-workspace-image-capture-source-v1.xml
)

set(PROTOCOL_SOURCES)
foreach(PROTOCOL_XML IN LISTS PROTOCOL_XMLS)
  get_filename_component(PROTOCOL_NAME "${PROTOCOL_XML}" NAME_WE)
  set(PROTOCOL_HEADER "${CMAKE_CURRENT_BINARY_DIR}/${PROTOCOL_NAME}-client-protocol.h")
  set(PROTOCOL_CODE "${CMAKE_CURRENT_BINARY_DIR}/${PROTOCOL_NAME}-protocol.c")
  add_custom_command(
    OUTPUT "${PROTOCOL_HEADER}" "${PROTOCOL_CODE}"
    COMMAND "${WAYLAND_SCANNER}" client-header "${PROTOCOL_XML}" "${PROTOCOL_HEADER}"
    COMMAND "${WAYLAND_SCANNER}" private-code "${PROTOCOL_XML}" "${PROTOCOL_CODE}"
    DEPENDS "${PROTOCOL_XML}"
    VERBATIM
  )
  list(APPEND PROTOCOL_SOURCES "${PROTOCOL_HEADER}" "${PROTOCOL_CODE}")
endforeach()

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB omashare_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM omashare_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(omashare_core STATIC ${omashare_sources} ${PROTOCOL_SOURCES})
target_include_directories(omashare_core PUBLIC
  "${CMAKE_CURRENT_BINARY_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(omashare_core PUBLIC
  Qt6::Concurrent
  Qt6::Core
  Qt6::Gui
  Qt6::Network
  Qt6::Qml
  Qt6::Quick
  Qt6::QuickControls2
  Qt6::DBus
  Qt6::Svg
  LayerShellQt::Interface
  PkgConfig::WaylandClient
)
target_compile_options(omashare_core PUBLIC
  $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra>
)

add_executable(omashare src/main.cpp src/resources.qrc)
target_link_libraries(omashare PRIVATE omashare_core)

# The tests load the real Main.qml, so they carry the resources too.
enable_testing()
add_executable(omashare_tests tests/omashare_tests.cpp src/resources.qrc)
target_link_libraries(omashare_tests PRIVATE omashare_core Qt6::Test)
add_test(NAME omashare_tests COMMAND omashare_tests)
set_tests_properties(omashare_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
include(GNUInstallDirs)
install(TARGETS omashare RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES share/omashare.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES share/omashare.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/omashare)
