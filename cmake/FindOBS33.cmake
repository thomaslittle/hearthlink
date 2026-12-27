# SPDX-License-Identifier: MIT
# Locates OBS Studio 33.0.3+ (libobs, obs-frontend-api), FFmpeg (libavcodec/libavutil/libswresample),
# and Qt6 (Core, Gui, Widgets) from either installed CMake packages or explicit SDK/deps prefixes.

set(OBS_SDK_DIR "" CACHE PATH "Prefix containing installed OBS Studio 33.0.3+ headers and libraries")
set(OBS_DEPS_DIR "" CACHE PATH "Prefix containing obs-deps (FFmpeg headers and import libraries)")
set(QT6_DIR "" CACHE PATH "Prefix containing Qt6 CMake packages (obs-deps qt6)")

if(OBS_SDK_DIR)
  list(PREPEND CMAKE_PREFIX_PATH "${OBS_SDK_DIR}")
endif()
if(OBS_DEPS_DIR)
  list(PREPEND CMAKE_PREFIX_PATH "${OBS_DEPS_DIR}")
endif()
if(QT6_DIR)
  list(PREPEND CMAKE_PREFIX_PATH "${QT6_DIR}")
endif()

# ---------------------------------------------------------------------------
# libobs
# ---------------------------------------------------------------------------
find_package(libobs QUIET)
if(TARGET OBS::libobs)
  add_library(Hearthlink::libobs ALIAS OBS::libobs)
else()
  find_path(
    HEARTHLINK_OBS_INCLUDE_DIR
    NAMES obs-module.h obs/obs-module.h
    HINTS "${OBS_SDK_DIR}/include" "${OBS_SDK_DIR}/include/obs" "${OBS_SDK_DIR}/libobs"
  )
  find_library(
    HEARTHLINK_OBS_LIBRARY
    NAMES obs libobs
    HINTS
      "${OBS_SDK_DIR}/lib"
      "${OBS_SDK_DIR}/lib/64bit"
      "${OBS_SDK_DIR}/bin/64bit"
      "${OBS_SDK_DIR}/build_x64/libobs/RelWithDebInfo"
      "${OBS_SDK_DIR}/build_x64/libobs/Release"
  )
  if(NOT HEARTHLINK_OBS_INCLUDE_DIR OR NOT HEARTHLINK_OBS_LIBRARY)
    message(
      FATAL_ERROR
      "Could not find OBS Studio libobs. Set -DOBS_SDK_DIR=<path> or add libobs to CMAKE_PREFIX_PATH."
    )
  endif()
  add_library(Hearthlink::libobs UNKNOWN IMPORTED)
  set_target_properties(
    Hearthlink::libobs
    PROPERTIES
      IMPORTED_LOCATION "${HEARTHLINK_OBS_LIBRARY}"
      INTERFACE_INCLUDE_DIRECTORIES "${HEARTHLINK_OBS_INCLUDE_DIR}"
  )
  if(WIN32)
    set_target_properties(Hearthlink::libobs PROPERTIES IMPORTED_IMPLIB "${HEARTHLINK_OBS_LIBRARY}")
  endif()
endif()

# ---------------------------------------------------------------------------
# obs-frontend-api & Qt6 (optional for dock UI)
# ---------------------------------------------------------------------------
if(HEARTHLINK_ENABLE_QT)
  find_package(obs-frontend-api QUIET)
  if(TARGET OBS::obs-frontend-api)
    add_library(Hearthlink::obs-frontend-api ALIAS OBS::obs-frontend-api)
  else()
    find_path(
      HEARTHLINK_FRONTEND_INCLUDE_DIR
      NAMES obs-frontend-api.h
      HINTS
        "${OBS_SDK_DIR}/include"
        "${OBS_SDK_DIR}/include/obs"
        "${OBS_SDK_DIR}/frontend/api"
        "${OBS_SDK_DIR}/UI/obs-frontend-api"
    )
    find_library(
      HEARTHLINK_FRONTEND_LIBRARY
      NAMES obs-frontend-api
      HINTS
        "${OBS_SDK_DIR}/lib"
        "${OBS_SDK_DIR}/lib/64bit"
        "${OBS_SDK_DIR}/bin/64bit"
        "${OBS_SDK_DIR}/build_x64/frontend/api/RelWithDebInfo"
        "${OBS_SDK_DIR}/build_x64/frontend/api/Release"
    )
    if(NOT HEARTHLINK_FRONTEND_INCLUDE_DIR OR NOT HEARTHLINK_FRONTEND_LIBRARY)
      message(
        FATAL_ERROR
        "Could not find obs-frontend-api. Set -DOBS_SDK_DIR=<path> or disable with -DHEARTHLINK_ENABLE_QT=OFF."
      )
    endif()
    add_library(Hearthlink::obs-frontend-api UNKNOWN IMPORTED)
    set_target_properties(
      Hearthlink::obs-frontend-api
      PROPERTIES
        IMPORTED_LOCATION "${HEARTHLINK_FRONTEND_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${HEARTHLINK_FRONTEND_INCLUDE_DIR}"
    )
    if(WIN32)
      set_target_properties(
        Hearthlink::obs-frontend-api
        PROPERTIES IMPORTED_IMPLIB "${HEARTHLINK_FRONTEND_LIBRARY}"
      )
    endif()
  endif()

  find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)
endif()

# ---------------------------------------------------------------------------
# FFmpeg (libavcodec, libavutil, libswresample) from obs-deps or system
# ---------------------------------------------------------------------------
find_path(
  HEARTHLINK_FFMPEG_INCLUDE_DIR
  NAMES libavcodec/avcodec.h
  HINTS "${OBS_DEPS_DIR}/include"
)
find_library(
  HEARTHLINK_AVCODEC_LIB
  NAMES avcodec libavcodec
  HINTS "${OBS_DEPS_DIR}/lib" "${OBS_DEPS_DIR}/bin"
)
find_library(
  HEARTHLINK_AVUTIL_LIB
  NAMES avutil libavutil
  HINTS "${OBS_DEPS_DIR}/lib" "${OBS_DEPS_DIR}/bin"
)
find_library(
  HEARTHLINK_SWRESAMPLE_LIB
  NAMES swresample libswresample
  HINTS "${OBS_DEPS_DIR}/lib" "${OBS_DEPS_DIR}/bin"
)

if(NOT HEARTHLINK_FFMPEG_INCLUDE_DIR OR NOT HEARTHLINK_AVCODEC_LIB OR NOT HEARTHLINK_AVUTIL_LIB OR NOT HEARTHLINK_SWRESAMPLE_LIB)
  message(
    FATAL_ERROR
    "Could not find FFmpeg (libavcodec, libavutil, libswresample). Set -DOBS_DEPS_DIR=<path>."
  )
endif()

add_library(Hearthlink::ffmpeg INTERFACE IMPORTED)
set_target_properties(
  Hearthlink::ffmpeg
  PROPERTIES
    INTERFACE_INCLUDE_DIRECTORIES "${HEARTHLINK_FFMPEG_INCLUDE_DIR}"
    INTERFACE_LINK_LIBRARIES "${HEARTHLINK_AVCODEC_LIB};${HEARTHLINK_AVUTIL_LIB};${HEARTHLINK_SWRESAMPLE_LIB}"
)
