cmake_minimum_required(VERSION 3.28...3.30)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/bootstrap.cmake" NO_POLICY_SCOPE)

project(${_name} VERSION ${_version})

option(ENABLE_FRONTEND_API "Use obs-frontend-api for UI functionality" ON)
option(ENABLE_QT "Use Qt functionality" ON)
# The multi-rendition SRT output behind Twitch dual format. It links libsrt,
# which the prebuilt Windows dependencies carry; other platforms opt in once
# the library is available to the build.
option(ENABLE_LADDER_OUTPUT "Build the multi-rendition SRT output" ${OS_WINDOWS})

include(compilerconfig)
include(defaults)
include(helpers)

add_library(${CMAKE_PROJECT_NAME} MODULE)

find_package(libobs REQUIRED)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::libobs)

if(ENABLE_FRONTEND_API)
  find_package(obs-frontend-api REQUIRED)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::obs-frontend-api)
endif()

find_package(CURL REQUIRED)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE CURL::libcurl)

if(OS_WINDOWS)
  # DPAPI, for encrypting cached stream keys against the signed-in user.
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE Crypt32)
endif()

if(ENABLE_LADDER_OUTPUT)
  list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake/finders")
  find_package(Libsrt REQUIRED)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE Libsrt::Libsrt)
  target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE DSR_LADDER_OUTPUT=1)
  target_sources(
    ${CMAKE_PROJECT_NAME}
    PRIVATE
      src/ladder-output.c
      src/ladder-output-uplink.c
      src/ladder-output-writer.c
      src/ladder-srt.c
      src/uplink-check.c
      src/uplink-law.c
      src/uplink-probe.c
      src/uplink-rules.c
      src/uplink-session.c
      src/uplink-socket.c
      src/ladder-ts.c
      src/ladder-ts-tables.c
      src/ladder-encoders.cpp
  )
  if(OS_WINDOWS)
    target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE ws2_32)
  endif()
endif()

if(ENABLE_QT)
  find_package(Qt6 REQUIRED COMPONENTS Core Widgets Network)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE Qt6::Core Qt6::Widgets Qt6::Network)
  target_compile_options(
    ${CMAKE_PROJECT_NAME}
    PRIVATE $<$<C_COMPILER_ID:Clang,AppleClang>:-Wno-quoted-include-in-framework-header -Wno-comma>
  )
  set_target_properties(
    ${CMAKE_PROJECT_NAME}
    PROPERTIES AUTOMOC ON AUTOUIC ON AUTORCC ON
  )
endif()

target_sources(
  ${CMAKE_PROJECT_NAME}
  PRIVATE
    src/plugin-main.c
    src/relay-host.c
    src/relay-limits.c
    src/relay-output.c
    src/relay-profile.c
    src/relay-route.c
    src/relay-service.c
    src/relay-stream-watch.c
    src/aitum-bridge.cpp
    src/aitum-bridge-account.cpp
    src/aitum-bridge-mobile.cpp
    src/aitum-bridge-rows.cpp
    src/aitum-bridge-sync.cpp
    src/aitum-canvas.cpp
    src/encoder-choice.cpp
    src/ladder-state.cpp
    src/ladder-plan.cpp
    src/ladder-plan-spec.cpp
    src/ladder-prepare.cpp
    src/vertical-audio.cpp
    src/relay-audio-buses.cpp
    src/relay-auth.cpp
    src/relay-checkout.cpp
    src/relay-destinations.cpp
    src/relay-direct.cpp
    src/relay-http.cpp
    src/relay-pairing.cpp
    src/relay-sign-in.cpp
    src/relay-secrets.cpp
    src/relay-slate.cpp
    src/relay-status.cpp
    src/relay-update.cpp
    src/twitch-test.cpp
    src/uplink-test.cpp
    src/vertical-canvas.cpp
    src/vertical-canvas-aitum.cpp
    src/vertical-layout.cpp
    src/vertical-scenes.cpp
    src/vertical-output.cpp
    src/vertical-transition.cpp
    src/whatnot-link.cpp
    src/whatnot-requests.cpp
    src/whatnot-requests-config.cpp
    src/whatnot-session.cpp
    src/whatnot-show.cpp
    src/whatnot-socket.cpp
    src/ui/dsr-platform-mark.cpp
    src/ui/dsr-source-icon.cpp
    src/ui/dsr-ui-common.cpp
    src/ui/dsr-ui-styles.cpp
    src/ui/dsr-widgets.cpp
    src/ui/relay-dock.cpp
    src/ui/relay-dock-build.cpp
    src/ui/relay-dock-direct.cpp
    src/ui/relay-dock-events.cpp
    src/ui/relay-dock-mobile.cpp
    src/ui/relay-dock-notes.cpp
    src/ui/relay-dock-warnings.cpp
    src/ui/relay-dock-rows.cpp
    src/ui/relay-dock-state.cpp
    src/ui/relay-dock-routing.cpp
    src/ui/relay-dock-text.cpp
    src/ui/relay-module.cpp
    src/ui/vertical-common.cpp
    src/ui/vertical-preview.cpp
    src/ui/vertical-preview-draw.cpp
    src/ui/vertical-preview-edit.cpp
    src/ui/vertical-preview-input.cpp
    src/ui/vertical-preview-menu.cpp
    src/ui/vertical-dock.cpp
    src/ui/vertical-sources-dock.cpp
    src/ui/vertical-audio-toggle.cpp
    src/ui/destination-dialog.cpp
    src/ui/destination-dialog-add.cpp
    src/ui/destination-dialog-youtube.cpp
    src/ui/account-dialog.cpp
    src/ui/premium-dialog.cpp
    src/ui/sign-in-dialog.cpp
    src/ui/premium-browser.cpp
    src/ui/settings-dialog.cpp
    src/ui/settings-slate.cpp
    src/ui/settings-accounts.cpp
    src/ui/settings-whatnot.cpp
    src/ui/youtube-dual.cpp
    src/ui/youtube-dual-view.cpp
)

set_target_properties_plugin(${CMAKE_PROJECT_NAME} PROPERTIES OUTPUT_NAME ${_name})
