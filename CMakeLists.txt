cmake_minimum_required(VERSION 3.16)

project(pvr_webtv VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# The Windows Kodi build uses the dynamic MSVC runtime (/MD), and add-on
# binaries must match it because the PVR ABI passes std::string.
if(MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreadedDLL")
endif()

list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")

find_package(Kodi REQUIRED)

if(NOT WIN32)
  find_package(Threads REQUIRED)
endif()

set(PVR_WEBTV_SOURCES
    src/addon.cpp
    src/channelid.cpp
    src/channels.cpp
    src/epg.cpp
    src/h5e.cpp
    src/http.cpp
    src/json.cpp
    src/logos.cpp
    src/proxy.cpp
    src/stream.cpp
    src/url.cpp

    # Optional user-supplied XMLTV guides: a small XML parser plus miniz for
    # the common *.xml.gz feeds.
    src/xmltv/miniz.c
    src/xmltv/xmltv.cpp

    # Provincial broadcasters: one shared resolver and an EPG repository driven
    # by the per-site table in prov/channels.cpp. 吉林 and 内蒙古 additionally
    # need the XXTEA response decoder.
    src/prov/channels.cpp
    src/prov/crypto.cpp
    src/prov/epg.cpp
    src/prov/live.cpp
    src/prov/xxtea.cpp

    # 央视频 (m.yangshipin.cn) source: signed player API, CMG descrambler and
    # its own loopback HLS proxy.
    src/yangshipin/aes.cpp
    src/yangshipin/channels.cpp
    src/yangshipin/cmg.cpp
    src/yangshipin/epg.cpp
    src/yangshipin/http.cpp
    src/yangshipin/json.cpp
    src/yangshipin/live.cpp
    src/yangshipin/log.cpp
    src/yangshipin/md5.cpp
    src/yangshipin/proxy.cpp
    src/yangshipin/signing.cpp
    src/yangshipin/url.cpp
)

add_library(pvr_webtv MODULE ${PVR_WEBTV_SOURCES})

target_include_directories(pvr_webtv PRIVATE "${KODI_INCLUDE_DIRS}")

if(MSVC)
  target_compile_options(pvr_webtv PRIVATE /W4 /utf-8 /EHsc)
else()
  target_compile_options(pvr_webtv PRIVATE -Wall -Wextra -Wpedantic)
endif()

# The add-on fetches everything through Kodi's VFS on Linux, macOS and Android
# (WEBTV_HTTP_KODI_VFS below), so Kodi owns TLS, redirects, proxy settings and
# the cache - and on Android there is no libcurl that an add-on could link
# against. Windows keeps its own WinHTTP client: it needs no extra runtime, is
# already verified end to end, and does not depend on how Kodi's VFS treats
# request headers.
if(WIN32)
  # TARGET_WINDOWS is required: without it Kodi's c-api/addon_base.h defines
  # __declspec(X) to nothing on MSVC, which strips __declspec(dllimport) from
  # every STL declaration included afterwards and breaks the link with
  # unresolved std::locale symbols.
  target_compile_definitions(pvr_webtv PRIVATE
      TARGET_WINDOWS
      _CRT_SECURE_NO_WARNINGS
      NOMINMAX
      WIN32_LEAN_AND_MEAN)
  # WinHTTP is part of Windows, so the add-on has no external DLL dependency
  # and keeps working with a stock Kodi installation.
  target_link_libraries(pvr_webtv PRIVATE winhttp ws2_32)
elseif(ANDROID)
  target_compile_definitions(pvr_webtv PRIVATE
      WEBTV_HTTP_KODI_VFS
      YSP_HTTP_KODI_VFS
      TARGET_POSIX
      TARGET_ANDROID)
  target_link_libraries(pvr_webtv PRIVATE Threads::Threads)
elseif(APPLE)
  target_compile_definitions(pvr_webtv PRIVATE
      WEBTV_HTTP_KODI_VFS
      YSP_HTTP_KODI_VFS
      TARGET_POSIX
      TARGET_DARWIN)
  target_link_libraries(pvr_webtv PRIVATE Threads::Threads)
elseif(UNIX)
  # timegm()/gmtime_r() are POSIX/GNU extensions; -std=c++17 sets
  # __STRICT_ANSI__ and can otherwise hide their declarations in glibc.
  target_compile_definitions(pvr_webtv PRIVATE
      WEBTV_HTTP_KODI_VFS
      YSP_HTTP_KODI_VFS
      TARGET_POSIX
      TARGET_LINUX
      _GNU_SOURCE)
  target_link_libraries(pvr_webtv PRIVATE Threads::Threads)
endif()

set_target_properties(pvr_webtv PROPERTIES
    OUTPUT_NAME "pvr.webtv"
    PREFIX ""
)

if(WIN32)
  set_target_properties(pvr_webtv PROPERTIES SUFFIX ".dll")
elseif(APPLE)
  set_target_properties(pvr_webtv PROPERTIES SUFFIX ".dylib")
else()
  set_target_properties(pvr_webtv PROPERTIES SUFFIX ".so")
endif()

# Keep the binary in a predictable place for the packaging scripts, also with
# multi-config generators (Visual Studio).
set_target_properties(pvr_webtv PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/addon"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/addon"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
)
foreach(CONFIG ${CMAKE_CONFIGURATION_TYPES})
  string(TOUPPER "${CONFIG}" CONFIG_UPPER)
  set_target_properties(pvr_webtv PROPERTIES
      RUNTIME_OUTPUT_DIRECTORY_${CONFIG_UPPER} "${CMAKE_BINARY_DIR}/addon"
      LIBRARY_OUTPUT_DIRECTORY_${CONFIG_UPPER} "${CMAKE_BINARY_DIR}/addon"
      ARCHIVE_OUTPUT_DIRECTORY_${CONFIG_UPPER} "${CMAKE_BINARY_DIR}/lib"
  )
endforeach()

message(STATUS "Kodi headers: ${KODI_INCLUDE_DIRS}")
if(ANDROID)
  message(STATUS "Target: Android ${ANDROID_ABI} (HTTP backend: Kodi VFS)")
elseif(WIN32)
  message(STATUS "Target: Windows (HTTP backend: WinHTTP)")
else()
  message(STATUS "Target: ${CMAKE_SYSTEM_NAME} (HTTP backend: Kodi VFS)")
endif()

# The self-check programmes are kept out of the release repository. Skip them
# when the tests directory is absent so a source-only checkout still configures.
if(EXISTS "${PROJECT_SOURCE_DIR}/tests")
  set(PVR_WEBTV_HAVE_TESTS ON)
else()
  set(PVR_WEBTV_HAVE_TESTS OFF)
endif()

# Standalone end-to-end check of the decrypting proxy (no Kodi required). It
# cannot use the Kodi VFS, so it keeps its own HTTP client (WinHTTP on Windows,
# libcurl elsewhere). Android cannot run it, so it is off by default there.
if(ANDROID)
  set(PVR_WEBTV_SMOKE_TEST_DEFAULT OFF)
else()
  set(PVR_WEBTV_SMOKE_TEST_DEFAULT ON)
endif()
option(PVR_WEBTV_BUILD_SMOKE_TEST "Build the standalone HLS proxy smoke test"
       ${PVR_WEBTV_SMOKE_TEST_DEFAULT})

if(PVR_WEBTV_BUILD_SMOKE_TEST AND PVR_WEBTV_HAVE_TESTS)
  if(NOT WIN32)
    find_package(CURL REQUIRED)
  endif()

  add_executable(pvr_webtv_proxy_smoke
      tests/proxy_smoke.cpp
      src/h5e.cpp
      src/http.cpp
      src/proxy.cpp
      src/url.cpp
  )
  target_include_directories(pvr_webtv_proxy_smoke PRIVATE "${PROJECT_SOURCE_DIR}/src")
  if(MSVC)
    target_compile_options(pvr_webtv_proxy_smoke PRIVATE /W4 /utf-8 /EHsc)
    target_compile_definitions(pvr_webtv_proxy_smoke PRIVATE
        _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
  endif()
  if(WIN32)
    target_link_libraries(pvr_webtv_proxy_smoke PRIVATE winhttp ws2_32)
  elseif(TARGET CURL::libcurl)
    target_link_libraries(pvr_webtv_proxy_smoke PRIVATE CURL::libcurl Threads::Threads)
  else()
    target_include_directories(pvr_webtv_proxy_smoke PRIVATE ${CURL_INCLUDE_DIRS})
    target_link_libraries(pvr_webtv_proxy_smoke PRIVATE ${CURL_LIBRARIES} Threads::Threads)
  endif()
  set_target_properties(pvr_webtv_proxy_smoke PROPERTIES
      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/addon")
endif()

# Self-check for the provincial crypto primitives (Base64, SHA-256, RSA).
if(PVR_WEBTV_BUILD_SMOKE_TEST AND PVR_WEBTV_HAVE_TESTS)
  add_executable(pvr_webtv_crypto_test
      tests/crypto_test.cpp
  )
  target_include_directories(pvr_webtv_crypto_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
  if(MSVC)
    target_compile_options(pvr_webtv_crypto_test PRIVATE /W4 /utf-8 /EHsc)
    target_compile_definitions(pvr_webtv_crypto_test PRIVATE
        _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
  endif()
  set_target_properties(pvr_webtv_crypto_test PROPERTIES
      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/addon")

  # Self-check for the XMLTV parser and gzip handling. It supplies its own
  # HttpClient::Get, so it needs neither Kodi nor a network connection.
  add_executable(pvr_webtv_xmltv_test
      tests/xmltv_test.cpp
      src/xmltv/miniz.c
      src/xmltv/xmltv.cpp
  )
  target_include_directories(pvr_webtv_xmltv_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
  if(MSVC)
    target_compile_options(pvr_webtv_xmltv_test PRIVATE /W4 /utf-8 /EHsc)
    target_compile_definitions(pvr_webtv_xmltv_test PRIVATE
        _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
  else()
    target_compile_options(pvr_webtv_xmltv_test PRIVATE -Wall -Wextra -Wpedantic)
  endif()
  set_target_properties(pvr_webtv_xmltv_test PROPERTIES
      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/addon")

  # Self-check for the stable channel ids: every channel of the add-on must
  # have a unique id that round-trips to its Kodi uid. Needs no Kodi and no
  # network, only the static channel tables.
  add_executable(pvr_webtv_channelid_test
      tests/channelid_test.cpp
      src/channelid.cpp
      src/channels.cpp
      src/prov/channels.cpp
      src/yangshipin/channels.cpp
  )
  target_include_directories(pvr_webtv_channelid_test PRIVATE "${PROJECT_SOURCE_DIR}/src")
  if(MSVC)
    target_compile_options(pvr_webtv_channelid_test PRIVATE /W4 /utf-8 /EHsc)
    target_compile_definitions(pvr_webtv_channelid_test PRIVATE
        _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
  else()
    target_compile_options(pvr_webtv_channelid_test PRIVATE -Wall -Wextra -Wpedantic)
  endif()
  set_target_properties(pvr_webtv_channelid_test PROPERTIES
      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/addon")

  # Standalone playback helper: resolves one channel and keeps its decrypting
  # proxy alive for an external player. Used by the full playback sweep.
  add_executable(pvr_webtv_playback_check
      tests/playback_check.cpp
      src/channelid.cpp
      src/channels.cpp
      src/h5e.cpp
      src/http.cpp
      src/json.cpp
      src/proxy.cpp
      src/stream.cpp
      src/url.cpp
      src/prov/channels.cpp
      src/prov/crypto.cpp
      src/prov/epg.cpp
      src/prov/live.cpp
      src/prov/xxtea.cpp
      src/yangshipin/aes.cpp
      src/yangshipin/channels.cpp
      src/yangshipin/cmg.cpp
      src/yangshipin/epg.cpp
      src/yangshipin/http.cpp
      src/yangshipin/json.cpp
      src/yangshipin/live.cpp
      src/yangshipin/md5.cpp
      src/yangshipin/proxy.cpp
      src/yangshipin/signing.cpp
      src/yangshipin/url.cpp
  )
  target_include_directories(pvr_webtv_playback_check PRIVATE
      "${PROJECT_SOURCE_DIR}/src"
      "${PROJECT_SOURCE_DIR}/src/yangshipin")
  if(MSVC)
    target_compile_options(pvr_webtv_playback_check PRIVATE /W4 /utf-8 /EHsc)
    target_compile_definitions(pvr_webtv_playback_check PRIVATE
        _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
  else()
    target_compile_options(pvr_webtv_playback_check PRIVATE -Wall -Wextra -Wpedantic)
  endif()
  if(WIN32)
    target_link_libraries(pvr_webtv_playback_check PRIVATE winhttp ws2_32)
  else()
    find_package(CURL REQUIRED)
    target_link_libraries(pvr_webtv_playback_check PRIVATE CURL::libcurl Threads::Threads)
  endif()
  set_target_properties(pvr_webtv_playback_check PROPERTIES
      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/addon")
endif()

# Standalone check of every provincial source: resolves each stream URL,
# fetches each playlist and, where published, today's programme guide. Kept
# separate from the add-on so it runs without a Kodi instance.
option(PVR_WEBTV_BUILD_PROV_CHECK "Build the standalone provincial sources check"
       ${PVR_WEBTV_SMOKE_TEST_DEFAULT})

if(PVR_WEBTV_BUILD_PROV_CHECK AND PVR_WEBTV_HAVE_TESTS)
  if(NOT WIN32)
    find_package(CURL REQUIRED)
  endif()

  add_executable(pvr_webtv_prov_check
      tests/prov_live_check.cpp
      src/http.cpp
      src/json.cpp
      src/url.cpp
      src/prov/channels.cpp
      src/prov/crypto.cpp
      src/prov/epg.cpp
      src/prov/live.cpp
      src/prov/xxtea.cpp
      src/yangshipin/aes.cpp
      src/yangshipin/md5.cpp
  )
  target_include_directories(pvr_webtv_prov_check PRIVATE "${PROJECT_SOURCE_DIR}/src")
  if(MSVC)
    target_compile_options(pvr_webtv_prov_check PRIVATE /W4 /utf-8 /EHsc)
    target_compile_definitions(pvr_webtv_prov_check PRIVATE
        _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
  else()
    target_compile_options(pvr_webtv_prov_check PRIVATE -Wall -Wextra -Wpedantic)
  endif()
  if(WIN32)
    target_link_libraries(pvr_webtv_prov_check PRIVATE winhttp ws2_32)
  elseif(TARGET CURL::libcurl)
    target_link_libraries(pvr_webtv_prov_check PRIVATE CURL::libcurl Threads::Threads)
  else()
    target_include_directories(pvr_webtv_prov_check PRIVATE ${CURL_INCLUDE_DIRS})
    target_link_libraries(pvr_webtv_prov_check PRIVATE ${CURL_LIBRARIES} Threads::Threads)
  endif()
  set_target_properties(pvr_webtv_prov_check PROPERTIES
      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/addon")
endif()

# Standalone check of the 央视频 resolver: signs a real playback request, fetches
# the playlist and descrambles the first CMG segment. Skips log.cpp because the
# test supplies its own ysp::Log* implementation.
option(PVR_WEBTV_BUILD_YSP_CHECK "Build the standalone Yangshipin resolver check"
       ${PVR_WEBTV_SMOKE_TEST_DEFAULT})

if(PVR_WEBTV_BUILD_YSP_CHECK AND PVR_WEBTV_HAVE_TESTS)
  if(NOT WIN32)
    find_package(CURL REQUIRED)
  endif()

  add_executable(pvr_webtv_ysp_check
      tests/yangshipin_live_check.cpp
      src/yangshipin/aes.cpp
      src/yangshipin/channels.cpp
      src/yangshipin/cmg.cpp
      src/yangshipin/epg.cpp
      src/yangshipin/http.cpp
      src/yangshipin/json.cpp
      src/yangshipin/live.cpp
      src/yangshipin/md5.cpp
      src/yangshipin/proxy.cpp
      src/yangshipin/signing.cpp
      src/yangshipin/url.cpp
  )
  target_include_directories(pvr_webtv_ysp_check PRIVATE "${PROJECT_SOURCE_DIR}/src/yangshipin")
  if(MSVC)
    target_compile_options(pvr_webtv_ysp_check PRIVATE /W4 /utf-8 /EHsc)
    target_compile_definitions(pvr_webtv_ysp_check PRIVATE
        _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
  else()
    target_compile_options(pvr_webtv_ysp_check PRIVATE -Wall -Wextra -Wpedantic)
  endif()
  if(WIN32)
    target_link_libraries(pvr_webtv_ysp_check PRIVATE winhttp ws2_32)
  elseif(TARGET CURL::libcurl)
    target_link_libraries(pvr_webtv_ysp_check PRIVATE CURL::libcurl Threads::Threads)
  else()
    target_include_directories(pvr_webtv_ysp_check PRIVATE ${CURL_INCLUDE_DIRS})
    target_link_libraries(pvr_webtv_ysp_check PRIVATE ${CURL_LIBRARIES} Threads::Threads)
  endif()
  set_target_properties(pvr_webtv_ysp_check PROPERTIES
      RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/addon")
endif()
