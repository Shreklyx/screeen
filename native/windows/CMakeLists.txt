# Zeylu for Windows (native): ScreenShare.exe
# (a build made here, without the CI's number: newer than every published 2.0.x, so that the update button does
#  not put an older app in its place – and older than the first 2.1 the CI publishes from these sources)
set(SS_VERSION "2.2.0" CACHE STRING "version shown and compared for updates")
set(SS_BUILD "0" CACHE STRING "build number (CI run), shown in the About window")
string(REPLACE "." "," SS_VERSION_NUMBERS "${SS_VERSION},0")

# Some resource compilers omit the referenced .ico from their dependency list.
set_property(SOURCE app.rc APPEND PROPERTY OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/app.ico")
add_executable(ScreenShare WIN32
  main.cpp shell.cpp shell_home.cpp shell_sharing.cpp widgets.cpp ui.cpp look.cpp host.cpp inject.cpp local_hid.cpp vinput_client.cpp pads_win.cpp capture.cpp nvenc.cpp mfenc.cpp player.cpp audio.cpp update.cpp service.cpp ws_winhttp.cpp tls_schannel.cpp ../common/pixel_lossless.cpp app.rc)
target_include_directories(ScreenShare PRIVATE . ../common ../third_party/nvenc)
target_compile_definitions(ScreenShare PRIVATE UNICODE _UNICODE _WIN32_WINNT=0x0A00 WINVER=0x0A00 SS_VERSION="${SS_VERSION}" SS_BUILD="${SS_BUILD}")
set(SS_APP_NAME "Zeylu")
if(SS_TEST_BUILD)
  set(SS_APP_NAME "Zeylu Teszt")
endif()
configure_file(version.h.in ${CMAKE_CURRENT_BINARY_DIR}/version.h)
target_include_directories(ScreenShare PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(ScreenShare PRIVATE sscore ssaudio cfgmgr32 d2d1 dwrite dwmapi windowscodecs hid setupapi
  d3d11 dxgi mfplat mf mfuuid wmcodecdspuuid strmiids winhttp secur32 crypt32 comctl32 uxtheme winmm avrt ole32 oleaut32 shell32 user32 gdi32 uuid wtsapi32 userenv advapi32 version)
if(MSVC)
  target_compile_options(ScreenShare PRIVATE /W3 /utf-8)
  target_link_options(ScreenShare PRIVATE /MANIFEST:NO)
else()
  target_compile_options(ScreenShare PRIVATE -Wall -Wno-missing-field-initializers)
  target_link_options(ScreenShare PRIVATE -municode -static -static-libgcc -static-libstdc++)
endif()
