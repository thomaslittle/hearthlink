cmake_minimum_required(VERSION 3.28)

project(
  hearthlink
  VERSION 0.1.0
  DESCRIPTION "Android TV / Google TV capture and control plugin for OBS Studio 33+"
  LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

option(HEARTHLINK_BUILD_PLUGIN "Build the OBS Studio 33+ plugin module" ON)
option(HEARTHLINK_BUILD_TESTS "Build standalone unit tests (requires no OBS)" ON)
option(HEARTHLINK_ENABLE_QT "Build the Qt6 Android TV remote/apps/files dock" ON)
option(HEARTHLINK_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
option(HEARTHLINK_INSTALL_PDB "Install MSVC .pdb debug symbols alongside hearthlink.dll" ON)

set(HEARTHLINK_SCRCPY_SERVER_PATH "" CACHE FILEPATH "Optional path to pinned scrcpy-server binary to install in plugin data/")

configure_file(
  "${CMAKE_CURRENT_SOURCE_DIR}/manifest.json.in"
  "${CMAKE_CURRENT_BINARY_DIR}/manifest.json"
  @ONLY
)

# ---------------------------------------------------------------------------
# Pure C++ core library (no OBS or Qt dependency; always unit-testable)
# ---------------------------------------------------------------------------
add_library(
  hearthlink_core
  STATIC
  src/core/adb_parser.cpp
  src/core/adb_parser.hpp
  src/core/adb_runner.cpp
  src/core/adb_runner.hpp
  src/core/dock_scheduler.cpp
  src/core/dock_scheduler.hpp
  src/core/frame_analyzer.cpp
  src/core/frame_analyzer.hpp
  src/core/net_socket.cpp
  src/core/net_socket.hpp
  src/core/reconnect_policy.cpp
  src/core/reconnect_policy.hpp
  src/core/scrcpy_protocol.cpp
  src/core/scrcpy_protocol.hpp
  src/core/scrcpy_server_locator.cpp
  src/core/scrcpy_server_locator.hpp
  src/core/setup_guide.cpp
  src/core/setup_guide.hpp
  src/core/sha256.cpp
  src/core/sha256.hpp
  src/core/status_slate.cpp
  src/core/status_slate.hpp
  src/core/subscriber_hub.hpp
  src/core/utf8_path.cpp
  src/core/utf8_path.hpp
)

target_include_directories(hearthlink_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
set_target_properties(hearthlink_core PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(MSVC)
  target_compile_options(hearthlink_core PRIVATE /W4 /utf-8 /EHsc /permissive-)
  target_compile_definitions(hearthlink_core PUBLIC WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
  target_link_libraries(hearthlink_core PUBLIC ws2_32)
  if(HEARTHLINK_WARNINGS_AS_ERRORS)
    target_compile_options(hearthlink_core PRIVATE /WX)
  endif()
else()
  target_compile_options(hearthlink_core PRIVATE -Wall -Wextra -Wpedantic)
  if(HEARTHLINK_WARNINGS_AS_ERRORS)
    target_compile_options(hearthlink_core PRIVATE -Werror)
  endif()
endif()

# ---------------------------------------------------------------------------
# Standalone unit tests (runnable without OBS Studio)
# ---------------------------------------------------------------------------
if(HEARTHLINK_BUILD_TESTS)
  enable_testing()
  add_executable(hearthlink_tests tests/test_main.cpp)
  target_link_libraries(hearthlink_tests PRIVATE hearthlink_core)
  if(MSVC)
    target_compile_options(hearthlink_tests PRIVATE /W4 /utf-8 /EHsc /permissive-)
  else()
    target_compile_options(hearthlink_tests PRIVATE -Wall -Wextra -Wpedantic)
  endif()
  add_test(NAME hearthlink_unit_tests COMMAND hearthlink_tests)
endif()

# ---------------------------------------------------------------------------
# OBS Studio 33.0.3+ plugin module
# ---------------------------------------------------------------------------
if(HEARTHLINK_BUILD_PLUGIN)
  include(FindOBS33)

  set(
    HEARTHLINK_PLUGIN_SOURCES
    src/plugin/ffmpeg_decoder.cpp
    src/plugin/ffmpeg_decoder.hpp
    src/plugin/plugin_main.cpp
    src/plugin/tv_session.cpp
    src/plugin/tv_session.hpp
    src/plugin/tv_source.cpp
    src/plugin/tv_source.hpp
  )

  if(HEARTHLINK_ENABLE_QT)
    list(
      APPEND
      HEARTHLINK_PLUGIN_SOURCES
      src/plugin/setup_dialog.cpp
      src/plugin/setup_dialog.hpp
      src/plugin/tv_dock.cpp
      src/plugin/tv_dock.hpp
    )
  endif()

  add_library(hearthlink MODULE ${HEARTHLINK_PLUGIN_SOURCES})

  target_link_libraries(
    hearthlink
    PRIVATE
      hearthlink_core
      Hearthlink::libobs
      Hearthlink::ffmpeg
  )

  if(HEARTHLINK_ENABLE_QT)
    target_link_libraries(
      hearthlink
      PRIVATE
        Hearthlink::obs-frontend-api
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
    )
    target_compile_definitions(hearthlink PRIVATE HEARTHLINK_HAS_QT=1)
    set_target_properties(hearthlink PROPERTIES AUTOMOC ON)
  endif()

  target_compile_definitions(
    hearthlink
    PRIVATE
      HEARTHLINK_VERSION="${PROJECT_VERSION}"
  )

  if(MSVC)
    target_compile_options(hearthlink PRIVATE /W4 /utf-8 /EHsc /permissive-)
    # Avoid embedding the build machine's absolute path to the PDB inside hearthlink.dll.
    target_link_options(hearthlink PRIVATE /PDBALTPATH:hearthlink.pdb)
    if(HEARTHLINK_WARNINGS_AS_ERRORS)
      target_compile_options(hearthlink PRIVATE /WX)
    endif()
  else()
    target_compile_options(hearthlink PRIVATE -Wall -Wextra -Wpedantic)
    if(HEARTHLINK_WARNINGS_AS_ERRORS)
      target_compile_options(hearthlink PRIVATE -Werror)
    endif()
  endif()

  set_target_properties(
    hearthlink
    PROPERTIES
      PREFIX ""
      OUTPUT_NAME "hearthlink"
  )

  # OBS 33+ plugin installation layout:
  #   Windows: <prefix>/hearthlink/hearthlink.dll + <prefix>/hearthlink/data/{manifest.json,locale/*}
  #   Linux:   <prefix>/hearthlink/hearthlink.so  + <prefix>/hearthlink/data/{manifest.json,locale/*}
  #   macOS:   <prefix>/hearthlink.plugin/Contents/{MacOS/hearthlink,Resources/*}
  if(APPLE)
    set_target_properties(
      hearthlink
      PROPERTIES
        BUNDLE TRUE
        BUNDLE_EXTENSION "plugin"
    )
    install(TARGETS hearthlink LIBRARY DESTINATION ".")
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/data/" DESTINATION "hearthlink.plugin/Contents/Resources")
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/manifest.json" DESTINATION "hearthlink.plugin/Contents/Resources")
    install(
      FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
        "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE-GPL-3.0.txt"
        "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE-APACHE-2.0.txt"
        "${CMAKE_CURRENT_SOURCE_DIR}/THIRD-PARTY.md"
      DESTINATION "hearthlink.plugin/Contents/Resources"
    )
    if(HEARTHLINK_SCRCPY_SERVER_PATH AND EXISTS "${HEARTHLINK_SCRCPY_SERVER_PATH}")
      install(FILES "${HEARTHLINK_SCRCPY_SERVER_PATH}" DESTINATION "hearthlink.plugin/Contents/Resources" RENAME "scrcpy-server")
    endif()
  else()
    install(TARGETS hearthlink RUNTIME DESTINATION "hearthlink" LIBRARY DESTINATION "hearthlink")
    if(MSVC AND HEARTHLINK_INSTALL_PDB)
      install(FILES "$<TARGET_PDB_FILE:hearthlink>" DESTINATION "hearthlink" OPTIONAL)
    endif()
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/INSTALL.txt" DESTINATION "hearthlink")
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/data/" DESTINATION "hearthlink/data")
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/manifest.json" DESTINATION "hearthlink/data")
    install(
      FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
        "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE-GPL-3.0.txt"
        "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE-APACHE-2.0.txt"
        "${CMAKE_CURRENT_SOURCE_DIR}/THIRD-PARTY.md"
      DESTINATION "hearthlink/data"
    )
    if(HEARTHLINK_SCRCPY_SERVER_PATH AND EXISTS "${HEARTHLINK_SCRCPY_SERVER_PATH}")
      install(FILES "${HEARTHLINK_SCRCPY_SERVER_PATH}" DESTINATION "hearthlink/data" RENAME "scrcpy-server")
    endif()
  endif()

  if(HEARTHLINK_BUILD_TESTS)
    add_executable(
      hearthlink_decoder_tests
      tests/test_decoder.cpp
      src/plugin/ffmpeg_decoder.cpp
      src/plugin/ffmpeg_decoder.hpp
    )
    target_link_libraries(hearthlink_decoder_tests PRIVATE hearthlink_core Hearthlink::ffmpeg)
    if(MSVC)
      target_compile_options(hearthlink_decoder_tests PRIVATE /W4 /utf-8 /EHsc /permissive-)
      if(HEARTHLINK_WARNINGS_AS_ERRORS)
        target_compile_options(hearthlink_decoder_tests PRIVATE /WX)
      endif()
    else()
      target_compile_options(hearthlink_decoder_tests PRIVATE -Wall -Wextra -Wpedantic)
      if(HEARTHLINK_WARNINGS_AS_ERRORS)
        target_compile_options(hearthlink_decoder_tests PRIVATE -Werror)
      endif()
    endif()
    add_test(NAME hearthlink_decoder_tests COMMAND hearthlink_decoder_tests)
    if(WIN32 AND OBS_DEPS_DIR)
      set_tests_properties(
        hearthlink_decoder_tests
        PROPERTIES ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${OBS_DEPS_DIR}/bin"
      )
    endif()
  endif()
endif()
