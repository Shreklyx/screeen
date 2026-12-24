# Zeylu for macOS (native) – AppKit, ScreenCaptureKit, VideoToolbox, Core Audio. Its file is still "Screen Share.app":
# the installed apps' updates look for that name (what is shown: Info.plist.in, hu.lproj).
# Apple silicon only (CMAKE_OSX_ARCHITECTURES=arm64, tuned with -mcpu=apple-m1: M1 and later).
# (a build made here, without the CI's number: newer than every published 2.0.x, so that the update button does
#  not put an older app in its place – and older than the first 2.1 the CI publishes from these sources)
set(SS_VERSION "2.2.0" CACHE STRING "version shown and compared for updates")
set(SS_BUILD "0" CACHE STRING "build number (CI run), shown in the About panel")

add_executable(ScreenShareMac MACOSX_BUNDLE
  main_mac.mm host_mac.mm inject_mac.mm capture_mac.mm player_mac.mm ws_mac.mm ../common/pixel_lossless.cpp sign_local.sh
  hu.mozizas.screenshare.always.plist hu.mozizas.screenshare.agent.plist starter/Zeylu MenuBarTemplate.png MenuBarTemplate@2x.png app.icns hu.lproj/InfoPlist.strings)
# the icon (icon.png is the same picture at 1024 px), its one-coloured form for the menu bar, and the name shown
set_source_files_properties(MenuBarTemplate.png MenuBarTemplate@2x.png app.icns PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
set_source_files_properties(hu.lproj/InfoPlist.strings PROPERTIES MACOSX_PACKAGE_LOCATION Resources/hu.lproj)
# signs the app (and its updates) with this Mac's own identity, so that macOS remembers the permissions
set_source_files_properties(sign_local.sh PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
# always available: launchd's job for the login item (SMAppService), in Contents/Library/LaunchAgents, and the program it
# starts, which is never built with the app (starter/starter.c says why): beside the app's own, and once more among the
# resources, where no signing touches it. "agent" is the login item of the versions up to 2.2.147: only there so that it
# can be taken off.
set_source_files_properties(hu.mozizas.screenshare.always.plist hu.mozizas.screenshare.agent.plist PROPERTIES
  MACOSX_PACKAGE_LOCATION Library/LaunchAgents)
set_source_files_properties(starter/Zeylu PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
add_custom_command(TARGET ScreenShareMac POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy
  "${CMAKE_CURRENT_SOURCE_DIR}/starter/Zeylu" "$<TARGET_BUNDLE_CONTENT_DIR:ScreenShareMac>/MacOS/Zeylu" VERBATIM)
set_target_properties(ScreenShareMac PROPERTIES
  OUTPUT_NAME "Screen Share"
  MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in
  MACOSX_BUNDLE_BUNDLE_VERSION ${SS_BUILD}
  MACOSX_BUNDLE_SHORT_VERSION_STRING ${SS_VERSION})
target_include_directories(ScreenShareMac PRIVATE . ../common)
target_compile_definitions(ScreenShareMac PRIVATE SS_VERSION="${SS_VERSION}" SS_BUILD="${SS_BUILD}")
set_source_files_properties(main_mac.mm host_mac.mm inject_mac.mm capture_mac.mm player_mac.mm ws_mac.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
target_compile_options(ScreenShareMac PRIVATE -Wall -Wno-missing-field-initializers)
set(SS_MAC_FRAMEWORKS
  "-framework CoreGraphics" "-framework AppKit" "-framework AVFoundation" "-framework CoreMedia" "-framework CoreVideo"
  "-framework VideoToolbox" "-framework ScreenCaptureKit" "-framework AudioToolbox" "-framework CoreAudio"
  "-framework QuartzCore" "-framework IOSurface" "-framework Metal" "-framework Security" "-framework CoreMotion"
  "-framework ServiceManagement" "-framework ApplicationServices" "-framework IOKit" "-framework GameController")
target_link_libraries(ScreenShareMac PRIVATE sscore ssaudio ${SS_MAC_FRAMEWORKS})

if(SS_TESTS)
  add_executable(mac_capture_devices_test capture_devices_test.mm)
  set_source_files_properties(capture_devices_test.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
  target_link_libraries(mac_capture_devices_test PRIVATE "-framework Foundation" "-framework IOKit" "-framework GameController")
  add_test(NAME mac_capture_devices_test COMMAND mac_capture_devices_test)

  add_executable(mac_capture_stop_test host_stop_test.mm ../common/pixel_lossless.cpp)
  set_source_files_properties(host_stop_test.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
  target_link_libraries(mac_capture_stop_test PRIVATE sscore ssaudio
    "-framework Foundation" "-framework CoreGraphics" "-framework CoreAudio"
    "-framework CoreMedia" "-framework CoreVideo" "-framework VideoToolbox" "-framework ScreenCaptureKit")
  add_test(NAME mac_capture_stop_test COMMAND mac_capture_stop_test)

  # the app itself, compiled into its tests: where a click on the picture lands, the always-available Mac's
  # question about a device that wants to be paired, the account gate and the control panel (none shows a window)
  foreach(t picture_click pairing_alert account_panel)
    add_executable(mac_${t}_test ${t}_test.mm host_mac.mm inject_mac.mm capture_mac.mm player_mac.mm ws_mac.mm
      ../common/pixel_lossless.cpp)
    set_source_files_properties(${t}_test.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
    target_include_directories(mac_${t}_test PRIVATE . ../common)
    target_link_libraries(mac_${t}_test PRIVATE sscore ssaudio ${SS_MAC_FRAMEWORKS})
    add_test(NAME mac_${t}_test COMMAND mac_${t}_test)
  endforeach()
  target_compile_definitions(mac_account_panel_test PRIVATE SS_ICON="${CMAKE_CURRENT_SOURCE_DIR}/icon.png")
endif()
