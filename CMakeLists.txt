cmake_minimum_required(VERSION 3.20)
project(tjcap VERSION 3.1.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

enable_testing()

if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_compile_options(/W4 /wd4324 /utf-8 /EHsc /guard:cf /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS)
    add_link_options(/DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /CETCOMPAT /GUARD:CF)
else()
    add_compile_options(-Wall -Wextra -Wno-unused-parameter)
    if(WIN32)
        add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
        add_link_options(-Wl,--dynamicbase -Wl,--high-entropy-va -Wl,--nxcompat)
    endif()
endif()

option(TJCAP_USE_RUST_CORE "Build and link the Rust tjcap_core staticlib" ON)
if(TJCAP_USE_RUST_CORE AND CMAKE_CROSSCOMPILING AND NOT DEFINED TJCAP_RUST_TARGET)
    message(STATUS "TJCap: Cross-compiling without TJCAP_RUST_TARGET; using C++ fallback core")
    set(TJCAP_USE_RUST_CORE OFF)
endif()

if(TJCAP_USE_RUST_CORE)
    find_program(CARGO_EXECUTABLE cargo REQUIRED)
    set(TJCAP_RUST_MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/rust/tjcap_core/Cargo.toml")
    set(TJCAP_RUST_TARGET_DIR "${CMAKE_CURRENT_BINARY_DIR}/rust-target")
    set(TJCAP_RUST_SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/rust/tjcap_core/Cargo.toml"
        "${CMAKE_CURRENT_SOURCE_DIR}/rust/tjcap_core/src/lib.rs"
        "${CMAKE_CURRENT_SOURCE_DIR}/rust/tjcap_core/src/android_protocol.rs"
        "${CMAKE_CURRENT_SOURCE_DIR}/rust/tjcap_core/src/coremedia.rs"
        "${CMAKE_CURRENT_SOURCE_DIR}/rust/tjcap_core/src/diagnostics.rs"
        "${CMAKE_CURRENT_SOURCE_DIR}/rust/tjcap_core/src/image_convert.rs"
        "${CMAKE_CURRENT_SOURCE_DIR}/rust/tjcap_core/src/lockdown_plist.rs"
        "${CMAKE_CURRENT_SOURCE_DIR}/rust/tjcap_core/src/qt_session.rs"
        "${CMAKE_CURRENT_SOURCE_DIR}/rust/tjcap_core/src/shared_ipc_algo.rs"
        "${CMAKE_CURRENT_SOURCE_DIR}/rust/tjcap_core/src/updater.rs"
        "${CMAKE_CURRENT_SOURCE_DIR}/rust/tjcap_core/src/ffi.rs"
        "${CMAKE_CURRENT_SOURCE_DIR}/rust/tjcap_core/src/ffi_image.rs"
        "${CMAKE_CURRENT_SOURCE_DIR}/rust/tjcap_core/src/ffi_ios.rs"
        "${CMAKE_CURRENT_SOURCE_DIR}/rust/tjcap_core/src/ffi_ipc.rs"
        "${CMAKE_CURRENT_SOURCE_DIR}/rust/tjcap_core/src/ffi_phase3.rs"
    )
    set(TJCAP_CARGO_ARGS
        build
        --manifest-path "${TJCAP_RUST_MANIFEST}"
        --release
        --offline
        --target-dir "${TJCAP_RUST_TARGET_DIR}"
    )
    if(DEFINED TJCAP_RUST_TARGET AND NOT "${TJCAP_RUST_TARGET}" STREQUAL "")
        list(APPEND TJCAP_CARGO_ARGS --target "${TJCAP_RUST_TARGET}")
        set(TJCAP_RUST_OUT_DIR "${TJCAP_RUST_TARGET_DIR}/${TJCAP_RUST_TARGET}/release")
    else()
        set(TJCAP_RUST_OUT_DIR "${TJCAP_RUST_TARGET_DIR}/release")
    endif()

    if(MSVC)
        set(TJCAP_RUST_LIB "${TJCAP_RUST_OUT_DIR}/tjcap_core.lib")
        set(TJCAP_CARGO_CMD
            ${CMAKE_COMMAND} -E env "RUSTFLAGS=-C target-feature=+crt-static"
            "${CARGO_EXECUTABLE}" ${TJCAP_CARGO_ARGS}
        )
    else()
        set(TJCAP_RUST_LIB "${TJCAP_RUST_OUT_DIR}/libtjcap_core.a")
        set(TJCAP_CARGO_CMD
            "${CARGO_EXECUTABLE}" ${TJCAP_CARGO_ARGS}
        )
    endif()

    add_custom_command(
        OUTPUT "${TJCAP_RUST_LIB}"
        COMMAND ${TJCAP_CARGO_CMD}
        DEPENDS ${TJCAP_RUST_SOURCES}
        COMMENT "Building Rust core staticlib (tjcap_core)"
        VERBATIM
    )
    add_custom_target(tjcap_core_rs_build DEPENDS "${TJCAP_RUST_LIB}")

    add_library(tjcap_core_rs STATIC IMPORTED GLOBAL)
    set_target_properties(tjcap_core_rs PROPERTIES
        IMPORTED_LOCATION "${TJCAP_RUST_LIB}"
    )
    add_dependencies(tjcap_core_rs tjcap_core_rs_build)
    message(STATUS "TJCap: Rust core enabled (${TJCAP_RUST_LIB})")
endif()

# Unified cross-platform core library: iOS QuickTime/lockdownd + Android ADB/AOA protocols, USB probe, IPC, updater, screenshots, language, diagnostics
add_library(ios_vcam_core STATIC
    src/protocol/coremedia_codec.cpp
    src/protocol/qt_session.cpp
    src/protocol/ios_lockdown_plist.cpp
    src/protocol/ios_pair_crypto.cpp
    src/protocol/android_stream_protocol.cpp
    src/usb/ios_standalone_pair.cpp
    src/usb/usb_android_probe.cpp
    src/common/image_convert.cpp
    src/common/shared_ipc.cpp
    src/common/app_updater.cpp
    src/common/screenshot_util.cpp
    src/common/app_lang.cpp
    src/common/diagnostics.cpp
)
target_include_directories(ios_vcam_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
if(TJCAP_USE_RUST_CORE)
    target_link_libraries(ios_vcam_core PUBLIC tjcap_core_rs)
    target_compile_definitions(ios_vcam_core PUBLIC TJCAP_USE_RUST_CORE=1)
    if(WIN32)
        target_link_libraries(ios_vcam_core PUBLIC ws2_32 userenv ntdll synchronization)
    elseif(UNIX AND NOT APPLE)
        target_link_libraries(ios_vcam_core PUBLIC dl)
    endif()
endif()
if(WIN32)
    target_link_libraries(ios_vcam_core PUBLIC bcrypt crypt32 ncrypt secur32 advapi32 shell32)
elseif(UNIX AND NOT APPLE)
    target_link_libraries(ios_vcam_core PUBLIC pthread rt)
endif()
if(WIN32)
    target_link_libraries(ios_vcam_core PUBLIC setupapi cfgmgr32)
endif()

# Automated unit tests (buildable & runnable on both Linux and Windows)
add_executable(ios_vcam_tests
    tests/test_protocol_and_pipeline.cpp
)
target_link_libraries(ios_vcam_tests PRIVATE ios_vcam_core)
if(WIN32)
    target_link_libraries(ios_vcam_tests PRIVATE winhttp bcrypt shell32 ole32 advapi32 user32 windowscodecs setupapi cfgmgr32)
endif()
if(MINGW)
    target_link_options(ios_vcam_tests PRIVATE -static -static-libgcc -static-libstdc++)
endif()
add_test(NAME protocol_and_pipeline_tests COMMAND ios_vcam_tests)
if(TJCAP_USE_RUST_CORE)
    add_test(
        NAME rust_core_unit_tests
        COMMAND "${CARGO_EXECUTABLE}" test
            --manifest-path "${TJCAP_RUST_MANIFEST}"
            --offline
            --target-dir "${TJCAP_RUST_TARGET_DIR}"
    )
endif()

# Windows-native targets: DirectShow Virtual Capture Card DLL, Unified Host Daemon, Driver Setup, and TJCap GUI App
if(WIN32)
    # 1. DirectShow Video + Audio Virtual Capture Card DLL — TJCap (Video) & TJCap (Audio)
    add_library(ios_vcam_dshow SHARED
        src/dshow/dll_main.cpp
        src/dshow/video_capture_filter.cpp
        src/dshow/audio_capture_filter.cpp
        src/dshow/ios_vcam_dshow.def
        src/common/binary_version.rc
    )
    target_include_directories(ios_vcam_dshow PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/src/dshow
    )
    target_link_libraries(ios_vcam_dshow PRIVATE
        ios_vcam_core
        strmiids
        ole32
        oleaut32
        uuid
        advapi32
        shell32
        bcrypt
        user32
        gdi32
        winmm
    )
    set_target_properties(ios_vcam_dshow PROPERTIES
        PREFIX ""
        OUTPUT_NAME "ios_vcam_dshow"
    )
    if(MINGW)
        target_link_options(ios_vcam_dshow PRIVATE
            -static
            -static-libgcc
            -static-libstdc++
            -Wl,--kill-at
        )
    endif()

    # 2. Unified iOS + Android USB Capture, Hardware H.264 Decoder & WASAPI Audio Router Host Executable
    add_executable(ios_vcam_host
        src/host/host_main.cpp
        src/usb/usb_ios_transport.cpp
        src/usb/adb_stream_session.cpp
        src/usb/usb_aoa_session.cpp
        src/decoder/mf_h264_decoder.cpp
        src/decoder/wasapi_renderer.cpp
        src/common/binary_version.rc
    )
    target_include_directories(ios_vcam_host PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
    )
    target_link_libraries(ios_vcam_host PRIVATE
        ios_vcam_core
        ws2_32
        setupapi
        cfgmgr32
        ole32
        oleaut32
        uuid
        mfplat
        mfuuid
        d3d11
        dxgi
        avrt
        winmm
        advapi32
        shell32
        bcrypt
        user32
    )
    if(MINGW)
        target_link_options(ios_vcam_host PRIVATE -static -static-libgcc -static-libstdc++)
    endif()

    # 3. Unified Safe UpperFilter Driver, ADB Service & DirectShow Registration Tool
    add_executable(ios_vcam_driver_setup
        src/driver_tool/driver_setup_main.cpp
        src/common/binary_version.rc
    )
    target_include_directories(ios_vcam_driver_setup PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
    )
    target_link_libraries(ios_vcam_driver_setup PRIVATE
        ios_vcam_core
        setupapi
        newdev
        cfgmgr32
        advapi32
        ole32
        shell32
        user32
    )
    if(MINGW)
        target_link_options(ios_vcam_driver_setup PRIVATE -static -static-libgcc -static-libstdc++)
    endif()

    # 4. Unified Graphical App (TJCap.exe / ios_vcam_gui.exe) with custom App Icon & PerMonitorV2 DPI manifest
    set(IOS_VCAM_GUI_EXTRA_SRCS src/gui/ios_vcam_gui.rc)
    if(MSVC)
        list(APPEND IOS_VCAM_GUI_EXTRA_SRCS src/gui/ios_vcam_gui.manifest)
    endif()
    add_executable(ios_vcam_gui WIN32
        src/gui/gui_main.cpp
        src/usb/usb_ios_transport.cpp
        src/decoder/wasapi_renderer.cpp
        ${IOS_VCAM_GUI_EXTRA_SRCS}
    )
    target_include_directories(ios_vcam_gui PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
    )
    target_link_libraries(ios_vcam_gui PRIVATE
        ios_vcam_core
        setupapi
        cfgmgr32
        comctl32
        gdi32
        msimg32
        user32
        shell32
        advapi32
        ole32
        oleaut32
        uuid
        winmm
        winhttp
        bcrypt
        windowscodecs
        version
    )
    if(MINGW)
        target_compile_definitions(ios_vcam_gui PRIVATE IOS_VCAM_EMBED_RC_MANIFEST=1)
        target_link_options(ios_vcam_gui PRIVATE -static -static-libgcc -static-libstdc++)
    endif()
endif()
