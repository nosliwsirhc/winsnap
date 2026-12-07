cmake_minimum_required(VERSION 3.21)
project(winsnap LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 DBus Test)
find_package(LayerShellQt REQUIRED)
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
  pkg_check_modules(HYPRLAND QUIET hyprland)
endif()

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB winsnap_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM winsnap_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(winsnap_core STATIC ${winsnap_sources})
target_include_directories(winsnap_core PUBLIC src)
target_link_libraries(winsnap_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::DBus
  LayerShellQt::Interface)
target_compile_options(winsnap_core PUBLIC -Wall -Wextra)

add_executable(winsnap src/main.cpp src/resources.qrc)
target_link_libraries(winsnap PRIVATE winsnap_core)

# Optional read-only Hyprland plugin for instant (<1 ms) mouse-release events
# during titlebar drags. Built when Hyprland headers are installed; skipped
# cleanly on headless CI containers where Hyprland isn't present.
if(HYPRLAND_FOUND)
  add_library(winsnap-hypr MODULE plugin/winsnap_hypr.cpp)
  set_target_properties(winsnap-hypr PROPERTIES
    PREFIX ""
    CXX_STANDARD 23
    CXX_STANDARD_REQUIRED ON
    AUTOMOC OFF
    AUTORCC OFF)
  target_include_directories(winsnap-hypr PRIVATE ${HYPRLAND_INCLUDE_DIRS})
  target_compile_options(winsnap-hypr PRIVATE ${HYPRLAND_CFLAGS_OTHER} -Wall -Wextra)
endif()

# The tests load the real Main.qml, so they carry the resources too.
enable_testing()
add_executable(winsnap_tests tests/winsnap_tests.cpp src/resources.qrc)
target_link_libraries(winsnap_tests PRIVATE winsnap_core Qt6::Test)
add_test(NAME winsnap_tests COMMAND winsnap_tests)
set_tests_properties(winsnap_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
include(GNUInstallDirs)
install(TARGETS winsnap RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
if(TARGET winsnap-hypr)
  install(TARGETS winsnap-hypr LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}/winsnap)
endif()
install(FILES share/winsnap.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES share/winsnap.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES share/winsnap.service DESTINATION ${CMAKE_INSTALL_DATADIR}/systemd/user)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/winsnap)
