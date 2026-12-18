cmake_minimum_required(VERSION 3.22)
project(UdonWubi86 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(WUBI_BUILD_TSF_ONLY "Build only the TSF COM DLL (e.g. for x86 WOW64)" OFF)
option(WUBI_BUILD_INSTALLER "Build single-EXE UdonWubi86-Setup installer" OFF)
set(UDON_VERSION "1.0.0" CACHE STRING "Udon Wubi86 version string")

if(MSVC)
    add_compile_options(/utf-8 /W4 /EHsc)
    add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

if(NOT WUBI_BUILD_TSF_ONLY)
    add_library(wubi_core STATIC
        core/src/aux_dict.cpp
        core/src/dict_loader.cpp
        core/src/encoder.cpp
        core/src/freq_store.cpp
        core/src/user_dict.cpp
        core/src/engine.cpp
    )
    target_include_directories(wubi_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/core/include)

    add_executable(core_tests tests/core_tests.cpp)
    target_link_libraries(core_tests PRIVATE wubi_core)

    add_executable(sandbox_cli tests/sandbox_cli.cpp)
    target_link_libraries(sandbox_cli PRIVATE wubi_core)

    if(WIN32)
        add_executable(Wubi86Daemon WIN32
            win32/daemon/main.cpp
            win32/daemon/candidate_window.cpp
            win32/daemon/status_bar.cpp
            win32/daemon/tray_and_manager.cpp
            win32/common/app_icon.rc
        )
        target_link_libraries(Wubi86Daemon PRIVATE
            wubi_core
            d2d1
            dwrite
            dwmapi
            uxtheme
            comctl32
            advapi32
            shell32
            user32
            gdi32
        )
    endif()
endif()

if(WIN32)
    add_library(Wubi86TSF SHARED
        win32/tsf/dllmain.cpp
        win32/tsf/text_service.cpp
        win32/tsf/ipc_client.cpp
        win32/tsf/Wubi86TSF.def
        win32/common/app_icon.rc
    )
    target_include_directories(Wubi86TSF PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/core/include
        ${CMAKE_CURRENT_SOURCE_DIR}/win32/common
    )
    target_link_libraries(Wubi86TSF PRIVATE
        ole32
        oleaut32
        uuid
        advapi32
        user32
    )
endif()

if(WIN32 AND WUBI_BUILD_INSTALLER)
    set(INSTALLER_RC "${CMAKE_CURRENT_BINARY_DIR}/installer_res.rc")
    add_executable(UdonWubi86Setup WIN32
        win32/installer/setup_main.cpp
        ${INSTALLER_RC}
    )
    target_compile_definitions(UdonWubi86Setup PRIVATE UDON_VERSION="${UDON_VERSION}")
    target_link_libraries(UdonWubi86Setup PRIVATE
        cabinet
        comctl32
        dwmapi
        uxtheme
        shell32
        advapi32
        user32
        gdi32
    )
endif()
