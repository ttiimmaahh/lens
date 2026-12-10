cmake_minimum_required(VERSION 3.21)
# The one place the version lives; a release tag (v0.0.1) must match it.
project(lens VERSION 0.0.2 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 DBus Multimedia Test)

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB lens_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM lens_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(lens_core STATIC ${lens_sources})
target_include_directories(lens_core PUBLIC src)
target_link_libraries(lens_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::DBus Qt6::Multimedia)
target_compile_options(lens_core PUBLIC -Wall -Wextra)
# A build between releases says how far past the release it is
# ("0.0.2+6.gabc1234"; "0.0.3-pre+1.gabc1234" once bumped for the next
# release; "dirty" with uncommitted changes), so the window and
# `lens --version` tell an installed release from a newer checkout. A build
# of the release tag, or outside git, is just the version.
set(LENS_VERSION "${PROJECT_VERSION}")
find_package(Git QUIET)
if(GIT_FOUND)
  execute_process(COMMAND "${GIT_EXECUTABLE}" describe --tags --long --dirty --match "v[0-9]*"
                  WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" OUTPUT_VARIABLE lens_describe
                  OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET RESULT_VARIABLE lens_describe_result)
  if(lens_describe_result EQUAL 0 AND lens_describe MATCHES "^v([0-9.]+)-([0-9]+)-g([0-9a-f]+)(-dirty)?$")
    set(lens_tag "${CMAKE_MATCH_1}")
    set(lens_ahead "${CMAKE_MATCH_2}")
    set(lens_hash "${CMAKE_MATCH_3}")
    set(lens_dirty "${CMAKE_MATCH_4}")
    if(NOT lens_tag VERSION_EQUAL PROJECT_VERSION)
      # Bumped for the next release but not tagged yet.
      set(LENS_VERSION "${PROJECT_VERSION}-pre+${lens_ahead}.g${lens_hash}")
    elseif(NOT lens_ahead EQUAL 0)
      set(LENS_VERSION "${PROJECT_VERSION}+${lens_ahead}.g${lens_hash}")
    endif()
    if(lens_dirty)
      if(lens_ahead EQUAL 0)
        set(LENS_VERSION "${LENS_VERSION}+dirty")
      else()
        set(LENS_VERSION "${LENS_VERSION}.dirty")
      endif()
    endif()
  endif()
endif()
target_compile_definitions(lens_core PUBLIC LENS_VERSION="${LENS_VERSION}")

add_executable(lens src/main.cpp src/resources.qrc)
target_link_libraries(lens PRIVATE lens_core)

# The tests load the real Main.qml, so they carry the resources too.
enable_testing()
add_executable(lens_tests tests/lens_tests.cpp src/resources.qrc)
target_link_libraries(lens_tests PRIVATE lens_core Qt6::Test)
add_test(NAME lens_tests COMMAND lens_tests)
set_tests_properties(lens_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
include(GNUInstallDirs)
install(TARGETS lens RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES share/lens.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
# The icon is artwork, so it ships as PNGs at the sizes launchers ask for.
foreach(size 32 48 64 128 256 512)
  install(FILES share/icons/lens-${size}.png DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${size}x${size}/apps
          RENAME lens.png)
endforeach()
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/lens)
# The bar widget, for copying into ~/.config/omarchy/plugins until it's in the marketplace.
install(DIRECTORY bar-widget/ DESTINATION ${CMAKE_INSTALL_DATADIR}/lens/bar-widget)
