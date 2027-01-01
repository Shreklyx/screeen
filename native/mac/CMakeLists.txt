# Zeylu for macOS (native) – AppKit, ScreenCaptureKit, VideoToolbox, Core Audio. Its file is still "Screen Share.app":
# the installed apps' updates look for that name (what is shown: Info.plist.in, hu.lproj).
# Apple silicon only (CMAKE_OSX_ARCHITECTURES=arm64, tuned with -mcpu=apple-m1: M1 and later).
# (a build made here, without the CI's number: newer than every published 2.0.x, so that the update button does
#  not put an older app in its place – and older than the first 2.1 the CI publishes from these sources)
set(SS_VERSION "2.2.0" CACHE STRING "version shown and compared for updates")
set(SS_BUILD "0" CACHE STRING "build number (CI run), shown in the About panel")

# what this Mac knows the app by. A test build has names of its own (core/channel.h): the same files, with those in them
set(SS_APP_FILE "Screen Share")
set(SS_APP_NAME "Zeylu")
set(SS_APP_ID "hu.mozizas.screenshare.native")
set(SS_LOGIN_ITEMS hu.mozizas.screenshare.always.plist hu.mozizas.screenshare.agent.plist)
set(SS_STRINGS hu.lproj/InfoPlist.strings)
set(SS_STARTER starter/Zeylu)
if(SS_TEST_BUILD)
  set(SS_APP_FILE "Zeylu Teszt")
  set(SS_APP_NAME "Zeylu Teszt")
  set(SS_APP_ID "hu.mozizas.screenshare.teszt")
  set(SS_LOGIN_ITEMS "${CMAKE_CURRENT_BINARY_DIR}/hu.mozizas.screenshare.teszt.always.plist")
  set(SS_STRINGS "${CMAKE_CURRENT_BINARY_DIR}/hu.lproj/InfoPlist.strings")
  foreach(file hu.mozizas.screenshare.always.plist hu.lproj/InfoPlist.strings)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${file})
    file(READ ${file} text)
    string(REPLACE "hu.mozizas.screenshare.native" "${SS_APP_ID}" text "${text}")
    string(REPLACE "hu.mozizas.screenshare.always" "${SS_APP_ID}.always" text "${text}")
    string(REPLACE "<string>Screen Share</string>" "<string>${SS_APP_FILE}</string>" text "${text}")
    string(REPLACE "\"Zeylu\"" "\"${SS_APP_NAME}\"" text "${text}")
    string(REPLACE "hu.mozizas.screenshare.always" "${SS_APP_ID}.always" out "${file}")
    file(CONFIGURE OUTPUT "${out}" CONTENT "${text}" @ONLY)
  endforeach()
  # (made with the app, not ahead of it: a new compiler may cost a test build its login item, no more)
  add_executable(zeylu_test_starter starter/starter.c)
  target_compile_definitions(zeylu_test_starter PRIVATE SS_PROGRAM="${SS_APP_FILE}")
  set(SS_STARTER)
endif()

add_executable(ScreenShareMac MACOSX_BUNDLE
  main_mac.mm views_mac.mm files_window.mm start_window.mm clip_mac.mm host_mac.mm inject_mac.mm layout_mac.mm capture_mac.mm player_mac.mm audio_out_mac.mm ws_mac.mm ../common/pixel_lossless.cpp sign_local.sh
  ${SS_LOGIN_ITEMS} ${SS_STARTER} MenuBarTemplate.png MenuBarTemplate@2x.png app.icns ${SS_STRINGS})
# the icon (icon.png is the same picture at 1024 px), its one-coloured form for the menu bar, and the name shown
set_source_files_properties(MenuBarTemplate.png MenuBarTemplate@2x.png app.icns PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
set_source_files_properties(${SS_STRINGS} PROPERTIES MACOSX_PACKAGE_LOCATION Resources/hu.lproj)
# signs the app (and its updates) with this Mac's own identity, so that macOS remembers the permissions
set_source_files_properties(sign_local.sh PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
# always available: launchd's job for the login item (SMAppService), in Contents/Library/LaunchAgents, and the program it
# starts, which is never built with the app (starter/starter.c says why): beside the app's own, and once more among the
# resources, where no signing touches it. "agent" is the login item of the versions up to 2.2.147: only there so that it
# can be taken off.
set_source_files_properties(${SS_LOGIN_ITEMS} PROPERTIES
  MACOSX_PACKAGE_LOCATION Library/LaunchAgents)
if(SS_TEST_BUILD)
  add_dependencies(ScreenShareMac zeylu_test_starter)
  foreach(place MacOS Resources)
    add_custom_command(TARGET ScreenShareMac POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy
      "$<TARGET_FILE:zeylu_test_starter>" "$<TARGET_BUNDLE_CONTENT_DIR:ScreenShareMac>/${place}/Zeylu" VERBATIM)
  endforeach()
else()
  set_source_files_properties(starter/Zeylu PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  add_custom_command(TARGET ScreenShareMac POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy
    "${CMAKE_CURRENT_SOURCE_DIR}/starter/Zeylu" "$<TARGET_BUNDLE_CONTENT_DIR:ScreenShareMac>/MacOS/Zeylu" VERBATIM)
endif()
set_target_properties(ScreenShareMac PROPERTIES
  OUTPUT_NAME "${SS_APP_FILE}"
  MACOSX_BUNDLE_GUI_IDENTIFIER ${SS_APP_ID}
  MACOSX_BUNDLE_BUNDLE_NAME "${SS_APP_NAME}"
  MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in
  MACOSX_BUNDLE_BUNDLE_VERSION ${SS_BUILD}
  MACOSX_BUNDLE_SHORT_VERSION_STRING ${SS_VERSION})
target_include_directories(ScreenShareMac PRIVATE . ../common)
target_compile_definitions(ScreenShareMac PRIVATE SS_VERSION="${SS_VERSION}" SS_BUILD="${SS_BUILD}")
set_source_files_properties(main_mac.mm views_mac.mm files_window.mm start_window.mm clip_mac.mm host_mac.mm inject_mac.mm layout_mac.mm capture_mac.mm player_mac.mm audio_out_mac.mm ws_mac.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
target_compile_options(ScreenShareMac PRIVATE -Wall -Wno-missing-field-initializers)
set(SS_MAC_FRAMEWORKS
  "-framework CoreGraphics" "-framework AppKit" "-framework AVFoundation" "-framework CoreMedia" "-framework CoreVideo"
  "-framework VideoToolbox" "-framework ScreenCaptureKit" "-framework AudioToolbox" "-framework CoreAudio"
  "-framework QuartzCore" "-framework CoreImage" "-framework ImageIO" "-framework UniformTypeIdentifiers" "-framework IOSurface" "-framework Metal" "-framework Security" "-framework CoreMotion"
  "-framework ServiceManagement" "-framework ApplicationServices" "-framework IOKit" "-framework GameController"
  "-framework Carbon") # (Carbon: the keyboard layout that is chosen – there is no newer way to ask)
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

  # what a controlling device's keys and text become here: the events are looked at, none is posted
  add_executable(mac_inject_test inject_test.mm inject_mac.mm layout_mac.mm)
  set_source_files_properties(inject_test.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
  target_link_libraries(mac_inject_test PRIVATE "-framework Foundation" "-framework AppKit" "-framework ApplicationServices" "-framework Carbon")
  add_test(NAME mac_inject_test COMMAND mac_inject_test)

  # the QR codes the Windows app makes itself, read by the Mac's own reader
  add_executable(mac_qr_read_test qr_read_test.mm)
  set_source_files_properties(qr_read_test.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
  target_link_libraries(mac_qr_read_test PRIVATE "-framework Foundation" "-framework CoreGraphics" "-framework CoreImage")
  add_test(NAME mac_qr_read_test COMMAND mac_qr_read_test)

  # the viewer's sound on a pretended Mac: every kind of output, and what is said (and done) when one does not work – in real
  # time, nothing is played
  add_executable(mac_audio_out_test audio_out_test.mm)
  set_source_files_properties(audio_out_test.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
  target_compile_options(mac_audio_out_test PRIVATE -Wall -Wextra -Wno-missing-field-initializers -Wno-unguarded-availability-new)
  target_link_libraries(mac_audio_out_test PRIVATE ssaudio "-framework Foundation" "-framework CoreMotion" "-framework AudioToolbox" "-framework CoreAudio")
  foreach(part outputs faults)
    add_test(NAME mac_audio_${part}_test COMMAND mac_audio_out_test ${part})
    set_tests_properties(mac_audio_${part}_test PROPERTIES RESOURCE_LOCK realtime)
  endforeach()

  # the Windows app's own screens, drawn and pressed here (a local simulation: its Windows part is a stand-in) – and on a real
  # server (tests/windows_screens_session.sh)
  set_source_files_properties(../windows/test/canvas_mac.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
  foreach(t shell live)
    add_executable(windows_${t}_test ../windows/test/${t}_test.cpp ../windows/test/canvas_mac.mm ../windows/look.cpp
      ../windows/widgets.cpp ../windows/shell.cpp ../windows/shell_home.cpp ../windows/shell_sharing.cpp)
    target_include_directories(windows_${t}_test PRIVATE ../windows ../common)
    target_compile_definitions(windows_${t}_test PRIVATE SS_VERSION="${SS_VERSION}" SS_ICON="${CMAKE_CURRENT_SOURCE_DIR}/icon.png")
    target_compile_options(windows_${t}_test PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
    target_link_libraries(windows_${t}_test PRIVATE sscore "-framework AppKit" "-framework CoreText" "-framework CoreGraphics" "-framework ImageIO")
  endforeach()
  add_test(NAME windows_shell_test COMMAND windows_shell_test)
  # … and its other windows: „Fájlok”, „Indítás és BIOS”
  foreach(t files start)
    add_executable(windows_${t}_test ../windows/test/${t}_test.cpp ../windows/test/canvas_mac.mm ../windows/look.cpp ../windows/widgets.cpp ../windows/${t}_screen.cpp $<$<STREQUAL:${t},start>:../windows/starts.cpp>)
    target_include_directories(windows_${t}_test PRIVATE ../windows ../common)
    target_compile_definitions(windows_${t}_test PRIVATE SS_ICON="${CMAKE_CURRENT_SOURCE_DIR}/icon.png")
    target_compile_options(windows_${t}_test PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
    target_link_libraries(windows_${t}_test PRIVATE sscore "-framework AppKit" "-framework CoreText" "-framework CoreGraphics" "-framework ImageIO")
    add_test(NAME windows_${t}_test COMMAND windows_${t}_test WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/../..)
  endforeach()

  # the app itself, compiled into its tests: where a click on the picture lands, the always-available Mac's
  # question about a device that wants to be paired, the account gate and the control panel, the picture over the whole
  # screen and back (none shows a window)
  foreach(t picture_click agent account_panel full_screen)
    add_executable(mac_${t}_test ${t}_test.mm views_mac.mm files_window.mm start_window.mm clip_mac.mm host_mac.mm inject_mac.mm layout_mac.mm capture_mac.mm player_mac.mm audio_out_mac.mm ws_mac.mm
      ../common/pixel_lossless.cpp)
    set_source_files_properties(${t}_test.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
    target_include_directories(mac_${t}_test PRIVATE . ../common)
    target_link_libraries(mac_${t}_test PRIVATE sscore ssaudio ${SS_MAC_FRAMEWORKS})
    add_test(NAME mac_${t}_test COMMAND mac_${t}_test)
  endforeach()
  # the „Fájlok” window: what the exchange tells is played, what is pressed is looked at (nothing is copied, no window shown)
  add_executable(mac_files_window_test files_window_test.mm files_window.mm)
  set_source_files_properties(files_window_test.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
  target_include_directories(mac_files_window_test PRIVATE . ../common)
  target_compile_options(mac_files_window_test PRIVATE -Wall -Wno-missing-field-initializers)
  target_link_libraries(mac_files_window_test PRIVATE sscore "-framework AppKit" "-framework QuartzCore" "-framework CoreImage" "-framework UniformTypeIdentifiers")
  add_test(NAME mac_files_window_test COMMAND mac_files_window_test)
  # … and the „Indítás és BIOS” window: what is told of a computer is shown, a restart is asked about first (nothing is restarted)
  add_executable(mac_start_window_test start_window_test.mm start_window.mm views_mac.mm)
  set_source_files_properties(start_window_test.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
  target_include_directories(mac_start_window_test PRIVATE . ../common)
  target_compile_options(mac_start_window_test PRIVATE -Wall -Wno-missing-field-initializers)
  target_link_libraries(mac_start_window_test PRIVATE sscore "-framework AppKit" "-framework QuartzCore" "-framework CoreImage")
  add_test(NAME mac_start_window_test COMMAND mac_start_window_test WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../..")
  # what is on a clipboard, read and written (on pasteboards of the test's own)
  add_executable(mac_clip_test clip_test.mm clip_mac.mm)
  set_source_files_properties(clip_test.mm PROPERTIES COMPILE_OPTIONS -fobjc-arc)
  target_include_directories(mac_clip_test PRIVATE .)
  target_compile_options(mac_clip_test PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
  target_link_libraries(mac_clip_test PRIVATE sscore "-framework AppKit" "-framework ApplicationServices" "-framework ImageIO" "-framework UniformTypeIdentifiers")
  add_test(NAME mac_clip_test COMMAND mac_clip_test)
  # an update that cannot go in leaves the app as it was (a small app of the test's own, nothing of this Mac's touched)
  add_test(NAME mac_update_swap_test COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/../tests/mac_update_swap.sh" "${CMAKE_CURRENT_SOURCE_DIR}/sign_local.sh")
  target_compile_definitions(mac_account_panel_test PRIVATE SS_ICON="${CMAKE_CURRENT_SOURCE_DIR}/icon.png")
endif()
