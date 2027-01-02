cmake_minimum_required(VERSION 3.21)
project(omargo VERSION 0.1.4 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 DBus Test)
find_package(LayerShellQt REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(WAYLAND REQUIRED IMPORTED_TARGET wayland-client)
pkg_check_modules(WAYLAND_PROTOCOLS_PACKAGE REQUIRED wayland-protocols)
pkg_check_modules(XKBCOMMON REQUIRED IMPORTED_TARGET xkbcommon)
pkg_check_modules(PIPEWIRE REQUIRED IMPORTED_TARGET libpipewire-0.3)
pkg_check_modules(RNNOISE REQUIRED IMPORTED_TARGET rnnoise)
find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)

# The protocols that move the pointer and press keys, which wayland-protocols
# doesn't carry, and the ones that take pictures of a monitor or a window, which
# it does. wayland-scanner turns each description into the C it takes to speak it.
pkg_get_variable(WAYLAND_PROTOCOLS wayland-protocols pkgdatadir)
set(protocol_sources)
foreach(description
    ${CMAKE_SOURCE_DIR}/protocols/wlr-virtual-pointer-unstable-v1.xml
    ${CMAKE_SOURCE_DIR}/protocols/virtual-keyboard-unstable-v1.xml
    ${WAYLAND_PROTOCOLS}/staging/ext-image-capture-source/ext-image-capture-source-v1.xml
    ${WAYLAND_PROTOCOLS}/staging/ext-image-copy-capture/ext-image-copy-capture-v1.xml
    ${WAYLAND_PROTOCOLS}/staging/ext-foreign-toplevel-list/ext-foreign-toplevel-list-v1.xml)
  get_filename_component(protocol ${description} NAME_WE)
  set(header ${CMAKE_BINARY_DIR}/${protocol}-client-protocol.h)
  set(code ${CMAKE_BINARY_DIR}/${protocol}-protocol.c)
  add_custom_command(OUTPUT ${header} ${code} DEPENDS ${description}
    COMMAND ${WAYLAND_SCANNER} client-header ${description} ${header}
    COMMAND ${WAYLAND_SCANNER} private-code ${description} ${code})
  list(APPEND protocol_sources ${header} ${code})
endforeach()

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB omargo_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM omargo_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(omargo_core STATIC ${omargo_sources} ${protocol_sources})
target_include_directories(omargo_core PUBLIC src PRIVATE ${CMAKE_BINARY_DIR})
target_link_libraries(omargo_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::DBus
  LayerShellQt::Interface PkgConfig::WAYLAND PkgConfig::XKBCOMMON
  PkgConfig::PIPEWIRE PkgConfig::RNNOISE)
target_compile_definitions(omargo_core PUBLIC OMARGO_VERSION="${PROJECT_VERSION}")
target_compile_options(omargo_core PUBLIC $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra>)

# What it takes to speak with ChatGPT's voice. All the rest works without.
find_package(LibDataChannel CONFIG QUIET)
pkg_check_modules(OPUS IMPORTED_TARGET opus)
if(TARGET LibDataChannel::LibDataChannel AND OPUS_FOUND)
  target_link_libraries(omargo_core PUBLIC LibDataChannel::LibDataChannel PkgConfig::OPUS)
  target_compile_definitions(omargo_core PUBLIC OMARGO_SOUND_LINK)
else()
  message(NOTICE "Without libdatachannel and opus, Omargo is built without ChatGPT's voice.")
endif()

add_executable(omargo src/main.cpp src/resources.qrc)
target_link_libraries(omargo PRIVATE omargo_core)

# One program for each tests/*_tests.cpp, so a new one needs no line here. Some
# load the real QML, so they all carry the resources.
enable_testing()
file(GLOB test_sources CONFIGURE_DEPENDS tests/*_tests.cpp)
foreach(source ${test_sources})
  get_filename_component(name ${source} NAME_WE)
  add_executable(${name} ${source} src/resources.qrc)
  target_link_libraries(${name} PRIVATE omargo_core Qt6::Test)
  target_compile_definitions(${name} PRIVATE SOURCE_DIRECTORY="${CMAKE_SOURCE_DIR}")
  add_test(NAME ${name} COMMAND ${name})
  set_tests_properties(${name} PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen TIMEOUT 1500)
endforeach()

# A speech recognition that only pretends, in the place of Omarchy's own.
add_library(fakespeech MODULE tests/fakespeech.c)
add_dependencies(voice_tests fakespeech)
target_compile_definitions(voice_tests PRIVATE FAKE_SPEECH="$<TARGET_FILE:fakespeech>")

# Tools for trying the desktop side by hand in a nested compositor; not built
# or run by default, since they press real keys.
option(OMARGO_LIVE_TOOLS "Build the tools in tests/live" OFF)
if(OMARGO_LIVE_TOOLS)
  file(GLOB live_sources CONFIGURE_DEPENDS tests/live/*.cpp)
  foreach(source ${live_sources})
    get_filename_component(name ${source} NAME_WE)
    add_executable(${name} ${source})
    target_link_libraries(${name} PRIVATE omargo_core)
  endforeach()
endif()

# Measures local models with the app itself; see bin/benchmark-local.
option(OMARGO_BENCHMARK "Build the benchmark of local models in tests/bench" OFF)
if(OMARGO_BENCHMARK)
  foreach(tool benchmark_local try_local)
    add_executable(${tool} tests/bench/${tool}.cpp tests/bench/stage.h)
    target_include_directories(${tool} PRIVATE tests)
    target_link_libraries(${tool} PRIVATE omargo_core Qt6::Test)
  endforeach()
endif()

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
include(GNUInstallDirs)
install(TARGETS omargo RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES share/omargo.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES share/omargo.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
# The rings of the logo run into each other when it is this small.
foreach(size 16x16 22x22 24x24)
  install(FILES share/omargo-small.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${size}/apps RENAME omargo.svg)
endforeach()
install(DIRECTORY share/omarchy-plugin DESTINATION ${CMAKE_INSTALL_DATADIR}/omargo)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/omargo)
install(FILES protocols/LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/omargo RENAME LICENSE.protocols)
