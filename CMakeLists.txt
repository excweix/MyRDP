cmake_minimum_required(VERSION 3.21)
project(RemoteDesktopWindows LANGUAGES C CXX)
enable_language(RC)
include(CTest)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ---------------------------------------------------------------------------
# remote_core: RDP 参数模型、显示策略与帧调度
# ---------------------------------------------------------------------------
add_library(remote_core
    src/RdpSession.cpp
    src/FrameScheduler.cpp
    src/RdpDisplayProfiles.cpp
)
target_include_directories(remote_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
if(WIN32)
    target_compile_definitions(remote_core PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(remote_core PRIVATE ws2_32 winmm)
endif()

# ---------------------------------------------------------------------------
# exduir: ExDUIR DirectUI 引擎（D3D11 / D2D 渲染，非 GDI）
# 该引擎内置的 mpark.variant 与 C++17 标准库冲突，必须使用 C++14 编译。
# 源码已做 MinGW 兼容适配，见 thirdparty/exduir/include/stdafx.h。
# ---------------------------------------------------------------------------
set(EXDUIR_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/exduir)

file(GLOB EXDUIR_ENGINE_SOURCES ${EXDUIR_ROOT}/src/*.cpp)
file(GLOB EXDUIR_SVG_SOURCES
    ${EXDUIR_ROOT}/thirdparty/svgrender/*.cpp
    ${EXDUIR_ROOT}/thirdparty/svgrender/xml/*.cpp
)

# Canvas 自绘，仅保留编辑框、引擎依赖的控件和 SVG 渲染器。
list(FILTER EXDUIR_ENGINE_SOURCES EXCLUDE REGEX "/Class_.*\\.cpp$")
list(APPEND EXDUIR_ENGINE_SOURCES
    ${EXDUIR_ROOT}/src/Class_Scrollbar_ex.cpp
    ${EXDUIR_ROOT}/src/Class_SysMenu_ex.cpp
    ${EXDUIR_ROOT}/src/Class_SysButton_Page_ex.cpp
    ${EXDUIR_ROOT}/src/Class_Static_SysLink_ex.cpp
    ${EXDUIR_ROOT}/src/Class_Button_Item_ex.cpp
    ${EXDUIR_ROOT}/src/Class_Edit_ex.cpp
    ${EXDUIR_SVG_SOURCES}
)

add_library(exduir STATIC ${EXDUIR_ENGINE_SOURCES})
target_include_directories(exduir PUBLIC
    ${EXDUIR_ROOT}/include
    ${EXDUIR_ROOT}/thirdparty
    ${EXDUIR_ROOT}/thirdparty/stub
)
target_compile_features(exduir PUBLIC cxx_std_14)
set_target_properties(exduir PROPERTIES CXX_STANDARD 14 CXX_STANDARD_REQUIRED ON)
# 不能定义 WIN32_LEAN_AND_MEAN：ExDUIR 的 help_ex.h 依赖 PRINTDLGEX 等完整声明
target_compile_definitions(exduir PUBLIC UNICODE _UNICODE NOMINMAX)
target_compile_definitions(exduir PRIVATE EXDUIR_NO_EXTRA_CONTROLS)
# GCC 16 对整个 ExDUIR 启用 LTO 会导致界面启动崩溃，仅对 SVG 子模块启用。
target_compile_options(exduir PRIVATE -w -fpermissive -Oz -g0 -fno-lto -ffunction-sections -fdata-sections)
set_property(SOURCE ${EXDUIR_SVG_SOURCES} APPEND PROPERTY COMPILE_OPTIONS -flto=auto)

if(WIN32)
    target_link_libraries(exduir PUBLIC
        d3d11 d2d1 dwrite dxguid d3dcompiler windowscodecs
        shlwapi ole32 oleaut32 uuid winmm bcrypt wininet
        gdi32 comdlg32 comctl32 advapi32 shell32 user32 imm32 prntvpt kernel32
    )
endif()

# ---------------------------------------------------------------------------
# remote_desktop: 应用入口 + ExDUIR 界面
# ---------------------------------------------------------------------------
if(WIN32)
    find_program(MYRD_POWERSHELL_EXECUTABLE NAMES powershell.exe powershell REQUIRED)
    set(_myrdp_icon_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
    set(_logo_svg "${CMAKE_CURRENT_SOURCE_DIR}/assets/icons/logo.svg")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_logo_svg}")
    file(READ "${_logo_svg}" _logo_data)
    file(GENERATE OUTPUT "${_myrdp_icon_dir}/AppLogo.inc" CONTENT "R\"SVGICON(${_logo_data})SVGICON\"")
    set(_myrdp_icon "${_myrdp_icon_dir}/MyRDP.ico")
    set(_myrdp_icon_png "${_myrdp_icon_dir}/icon_1024.png")
    add_custom_command(
        OUTPUT "${_myrdp_icon}" "${_myrdp_icon_png}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_myrdp_icon_dir}"
        COMMAND "${MYRD_POWERSHELL_EXECUTABLE}" -NoProfile -ExecutionPolicy Bypass
                -File "${CMAKE_CURRENT_SOURCE_DIR}/tools/generate_app_icon.ps1"
                -SvgPath "${_logo_svg}"
                -IcoPath "${_myrdp_icon}" -PngPath "${_myrdp_icon_png}"
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/tools/generate_app_icon.ps1"
            "${_logo_svg}"
        VERBATIM
    )
    set_source_files_properties(app.rc PROPERTIES
        OBJECT_DEPENDS "${_myrdp_icon};${_myrdp_icon_png}")
endif()
set_property(SOURCE app.rc APPEND PROPERTY OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/AppVersion.h")
add_executable(remote_desktop WIN32
    src/main.cpp
    src/AppVersion.h
    src/ExduiShell.cpp
    src/Screenshot.cpp
    src/RdpWindow.cpp
    app.rc
)
set_target_properties(remote_desktop PROPERTIES OUTPUT_NAME "MyRDP")
set(MYRDP_VIDEO_DIR "${CMAKE_BINARY_DIR}/runtime")
set(runtime freerdp-3.35.0-video-usb)
set(deps "${CMAKE_SOURCE_DIR}/.deps/vcpkg-master/installed/x64-windows")

# Windows HID backend (driverless USB proxy, forwards WinUSB to the real libusb).
add_library(usb_hid_proxy SHARED tools/usb_hid_proxy.cpp)
set_target_properties(usb_hid_proxy PROPERTIES
    PREFIX "" OUTPUT_NAME "libusb-1.0" SUFFIX ".dll"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/generated"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/generated")
target_include_directories(usb_hid_proxy PRIVATE src "${deps}/include/libusb-1.0")
target_compile_definitions(usb_hid_proxy PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(usb_hid_proxy PRIVATE -Oz -g0)
target_link_libraries(usb_hid_proxy PRIVATE setupapi hid cfgmgr32)
target_link_options(usb_hid_proxy PRIVATE -static -static-libgcc -static-libstdc++ -s)
set(MYRDP_USB_PROXY_DLL "${CMAKE_BINARY_DIR}/generated/libusb-1.0.dll")
add_dependencies(remote_desktop usb_hid_proxy)
set(dlls "${deps}/bin/libcrypto-3-x64.dll" "${deps}/bin/libssl-3-x64.dll"
    "${deps}/bin/libz.dll" "${deps}/bin/cjson.dll" "${MYRDP_VIDEO_DIR}/winpr/libwinpr/winpr3.dll"
    "${MYRDP_VIDEO_DIR}/libfreerdp/freerdp3.dll" "${MYRDP_VIDEO_DIR}/client/common/freerdp-client3.dll"
    "${deps}/bin/legacy.dll")
list(APPEND dlls "${MYRDP_USB_PROXY_DLL}" "${deps}/bin/libusb-1.0.dll")
target_sources(remote_desktop PRIVATE src/UsbPicker.cpp)
target_link_libraries(remote_desktop PRIVATE setupapi)
target_compile_definitions(remote_core PUBLIC MYRDP_VIDEO=1 MYRDP_USB=1)
message(STATUS "Embedded runtime: ${runtime}")
set(payload "${CMAKE_CURRENT_BINARY_DIR}/freerdp_payload.rc")
set(rc "")
set(id 200)
foreach(dll IN LISTS dlls)
    math(EXPR id "${id}+1")
    string(APPEND rc "${id} RCDATA \"${dll}\"\n")
endforeach()
file(GENERATE OUTPUT "${payload}" CONTENT "${rc}")
set_source_files_properties("${payload}" PROPERTIES OBJECT_DEPENDS "${dlls}")
set(sdk "${deps}/include/freerdp3" "${deps}/include/winpr3")
target_sources(remote_core PRIVATE src/FreeRdpApi.cpp)
target_include_directories(remote_core PRIVATE ${sdk})
target_compile_definitions(remote_core PRIVATE MYRDP_RUNTIME_DIR=L"${runtime}")
target_link_libraries(remote_core PRIVATE shell32)
file(GLOB vectors CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/assets/snip/*.svg")
set(icons "")
foreach(svg IN LISTS vectors)
    get_filename_component(key "${svg}" NAME_WE)
    string(TOUPPER "${key}" key)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${svg}")
    file(READ "${svg}" data)
    string(APPEND icons "{${key}, R\"SVG(${data})SVG\"},\n")
endforeach()
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/SnipVectors.inc" CONTENT "${icons}")
add_library(native_snip STATIC src/snip.c src/snip_image.c src/snip_stitch.cpp src/snip_draw.c src/snip_ui.cpp src/SnipWindows.cpp)
set_target_properties(native_snip PROPERTIES C_STANDARD 99 C_EXTENSIONS OFF)
target_compile_options(native_snip PRIVATE -Wall -Wextra -Werror -Wvla)
target_compile_definitions(native_snip PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN)
target_link_libraries(native_snip PUBLIC user32 advapi32 gdi32 msimg32 uxtheme comdlg32 comctl32 shell32 ole32 windowscodecs uuid)
target_sources(remote_desktop PRIVATE "${payload}")
target_include_directories(remote_desktop PRIVATE src "${_myrdp_icon_dir}" "${CMAKE_BINARY_DIR}")
target_link_libraries(remote_desktop PRIVATE remote_core exduir crypt32 shell32 native_snip imm32 hid)
target_link_options(remote_desktop PRIVATE -municode -s -Wl,--gc-sections)
add_custom_command(TARGET remote_desktop POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/assets" "$<TARGET_FILE_DIR:remote_desktop>/assets"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_myrdp_icon}" "${_myrdp_icon_png}" "$<TARGET_FILE_DIR:remote_desktop>/assets")
if(BUILD_TESTING)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_executable(screenshot_tests tests/ScreenshotTests.cpp src/Screenshot.cpp)
    add_executable(snip_tests tests/snip_tests.c)
    add_executable(rdp_clipboard_tests tests/RdpClipboardTests.cpp "${payload}")
    add_executable(rdp_connection_probe tests/RdpConnectionProbe.cpp src/RdpWindow.cpp src/Screenshot.cpp "${payload}")
    add_executable(rdp_ui_pool_tests tests/UiPoolTests.cpp)
    add_executable(rdp_snip_icon_tests tests/SnipIconTests.cpp)
    add_executable(rdp_view_tests tests/RdpViewTests.cpp src/RdpDisplayProfiles.cpp src/FrameScheduler.cpp)
    target_link_libraries(screenshot_tests PRIVATE native_snip)
    target_link_libraries(snip_tests PRIVATE native_snip)
    target_link_libraries(rdp_clipboard_tests PRIVATE remote_core native_snip ole32 uuid shell32)
    target_link_libraries(rdp_connection_probe PRIVATE native_snip remote_core exduir ole32 oleaut32 uuid shell32 shlwapi gdi32)
    target_link_libraries(rdp_ui_pool_tests PRIVATE exduir)
    target_link_libraries(rdp_snip_icon_tests PRIVATE exduir)
    target_include_directories(rdp_snip_icon_tests PRIVATE ${CMAKE_BINARY_DIR})
    target_link_libraries(rdp_view_tests PRIVATE gdi32)
    foreach(t screenshot_tests snip_tests rdp_clipboard_tests rdp_connection_probe rdp_ui_pool_tests rdp_snip_icon_tests rdp_view_tests)
        target_include_directories(${t} PRIVATE src ${sdk})
        target_link_options(${t} PRIVATE -static)
    endforeach()
    add_test(NAME screenshot_settings COMMAND screenshot_tests)
    add_test(NAME screenshot_window_capture COMMAND screenshot_tests windows)
    add_test(NAME screenshot_overlay_selection COMMAND screenshot_tests overlay)
    add_test(NAME screenshot_pixels COMMAND snip_tests)
    add_test(NAME rdp_clipboard_files COMMAND rdp_clipboard_tests)
    add_test(NAME rdp_clipboard_ole COMMAND rdp_clipboard_tests isolated)
    add_test(NAME rdp_device_channels COMMAND rdp_clipboard_tests devices local)
        add_test(NAME rdp_video_decode COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_video_decode.py"
            "${CMAKE_BINARY_DIR}/test-localappdata/MyRDP/runtime/${runtime}" "${MYRDP_VIDEO_DIR}")
        set_tests_properties(rdp_device_channels PROPERTIES FIXTURES_SETUP video_runtime)
    # These three tests mutate the real session clipboard/OLE state; never run them concurrently.
    set_tests_properties(rdp_clipboard_files rdp_clipboard_ole rdp_device_channels
        PROPERTIES RESOURCE_LOCK myrdp_system_clipboard)
        set_tests_properties(rdp_video_decode PROPERTIES FIXTURES_REQUIRED video_runtime)
    add_test(NAME rdp_video_status COMMAND rdp_connection_probe video-status)
    function(probe name)
        add_test(NAME ${name} COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tests/test_rdp_connection.py" "$<TARGET_FILE:rdp_connection_probe>" ${ARGN})
    endfunction()
    probe(rdp_connection_initialization)
    probe(rdp_certificate_confirmation certificates)
    probe(rdp_cancel_while_connecting cancel)
    probe(rdp_concurrent_sessions multi)
    add_test(NAME rdp_ui_pool_growth COMMAND rdp_ui_pool_tests)
    add_test(NAME rdp_snip_icons COMMAND rdp_snip_icon_tests)
    add_test(NAME rdp_view_geometry_and_pixels COMMAND rdp_view_tests)
    get_property(tests DIRECTORY PROPERTY TESTS)
    set_tests_properties(${tests} PROPERTIES TIMEOUT 55 SKIP_RETURN_CODE 77 ENVIRONMENT
        "LOCALAPPDATA=${CMAKE_BINARY_DIR}/test-localappdata;APPDATA=${CMAKE_BINARY_DIR}/test-appdata")
endif()
foreach(t remote_core remote_desktop native_snip screenshot_tests snip_tests rdp_clipboard_tests rdp_connection_probe rdp_ui_pool_tests rdp_snip_icon_tests rdp_view_tests)
    if(TARGET ${t})
        if(NOT t STREQUAL "native_snip")
            target_compile_definitions(${t} PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _GLIBCXX_USE_CXX11_ABI=0)
        endif()
        if(NOT t STREQUAL "rdp_view_tests")
            target_compile_options(${t} PRIVATE "$<$<COMPILE_LANGUAGE:C,CXX>:-Oz;-g0;-flto=auto;-ffunction-sections;-fdata-sections>")
            target_link_options(${t} PRIVATE -static -Oz -flto=auto -flto-partition=one)
        endif()
    endif()
endforeach()
find_program(UPX_EXECUTABLE upx HINTS "${CMAKE_SOURCE_DIR}/.workbuddy/tools/upx-5.3.1-win64")
if(UPX_EXECUTABLE)
    set(packed "${CMAKE_BINARY_DIR}/package/MyRDP.exe")
    add_custom_target(package_upx
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_BINARY_DIR}/package" "${CMAKE_SOURCE_DIR}/dist"
        COMMAND "${CMAKE_COMMAND}" -E copy "$<TARGET_FILE:remote_desktop>" "${packed}"
        COMMAND "${UPX_EXECUTABLE}" --best --lzma "${packed}"
        COMMAND "${UPX_EXECUTABLE}" -t "${packed}"
        COMMAND "${CMAKE_COMMAND}" -E env "LOCALAPPDATA=${CMAKE_BINARY_DIR}/package-check" "${packed}" --check-runtime
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${packed}" "${CMAKE_SOURCE_DIR}/dist/MyRDP.exe"
        DEPENDS remote_desktop VERBATIM)
endif()
