# Zeylu for Windows (native): ScreenShare.exe
# (a build made here, without the CI's number: newer than every published 2.0.x, so that the update button does
#  not put an older app in its place – and older than the first 2.1 the CI publishes from these sources)
set(SS_VERSION "2.2.0" CACHE STRING "version shown and compared for updates")
set(SS_BUILD "0" CACHE STRING "build number (CI run), shown in the About window")
string(REPLACE "." "," SS_VERSION_NUMBERS "${SS_VERSION},0")

# Some resource compilers omit the referenced .ico from their dependency list.
set_property(SOURCE app.rc APPEND PROPERTY OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/app.ico")
add_executable(ScreenShare WIN32
  main.cpp shell.cpp shell_home.cpp shell_sharing.cpp files_window.cpp files_screen.cpp start_window.cpp start_screen.cpp starts.cpp win_parts.cpp widgets.cpp ui.cpp look.cpp host.cpp inject.cpp local_hid.cpp vinput_client.cpp pads_win.cpp capture.cpp nvenc.cpp mfenc.cpp player.cpp audio.cpp update.cpp service.cpp firmware_desk.cpp machine_win.cpp ws_winhttp.cpp tls_schannel.cpp ../common/pixel_lossless.cpp app.rc)
target_include_directories(ScreenShare PRIVATE . ../common ../third_party/nvenc)
target_compile_definitions(ScreenShare PRIVATE UNICODE _UNICODE _WIN32_WINNT=0x0A00 WINVER=0x0A00 SS_VERSION="${SS_VERSION}" SS_BUILD="${SS_BUILD}")
set(SS_APP_NAME "Zeylu")
if(SS_TEST_BUILD)
  set(SS_APP_NAME "Zeylu Teszt")
endif()
configure_file(version.h.in ${CMAKE_CURRENT_BINARY_DIR}/version.h)
target_include_directories(ScreenShare PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(ScreenShare PRIVATE sscore ssaudio cfgmgr32 d2d1 dwrite dwmapi windowscodecs hid setupapi
  d3d11 dxgi mfplat mf mfuuid wmcodecdspuuid strmiids winhttp secur32 crypt32 comctl32 uxtheme winmm avrt ole32 oleaut32 shell32 user32 gdi32 uuid wtsapi32 userenv advapi32 version iphlpapi powrprof wevtapi wbemuuid)
if(MSVC)
  target_compile_options(ScreenShare PRIVATE /W3 /utf-8)
  target_link_options(ScreenShare PRIVATE /MANIFEST:NO)
else()
  target_compile_options(ScreenShare PRIVATE -Wall -Wno-missing-field-initializers)
  target_link_options(ScreenShare PRIVATE -municode -static -static-libgcc -static-libstdc++)
endif()

if(SS_TESTS)
  # the pointer as the GPU draws it into the picture, on Windows' software renderer
  add_executable(pointer_draw_test pointer_draw_test.cpp)
  target_include_directories(pointer_draw_test PRIVATE . ../common)
  target_compile_definitions(pointer_draw_test PRIVATE UNICODE _UNICODE _WIN32_WINNT=0x0A00 WINVER=0x0A00 WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
  target_link_libraries(pointer_draw_test PRIVATE d3d11 dxgi uuid)
  if(MSVC)
    target_compile_options(pointer_draw_test PRIVATE /W3 /utf-8)
  else()
    target_link_options(pointer_draw_test PRIVATE -static -static-libgcc -static-libstdc++)
  endif()
  add_test(NAME pointer_draw_test COMMAND pointer_draw_test)
endif()
