cmake_minimum_required(VERSION 3.16)
project(vlcord C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON)

option(BUILD_PLUGIN "Build VLC plugin DLL" ON)
option(BUILD_TESTING "Build unit tests" ON)

set(VLC_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/include")
set(VLC_LIB_DIR "${CMAKE_CURRENT_SOURCE_DIR}/lib")

set(VLCORD_CORE_SOURCES
    src/discord_rpc.c
    src/artwork.c
    src/presence.c
    src/json.c
)

if(BUILD_PLUGIN AND WIN32)
    if(NOT DEFINED VLC_CORE_LIB OR VLC_CORE_LIB STREQUAL "")
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(ARM64|arm64|aarch64)$")
            set(VLC_CORE_LIB "vlccore-arm64")
        elseif(CMAKE_SIZEOF_VOID_P EQUAL 4)
            set(VLC_CORE_LIB "vlccore32")
        else()
            set(VLC_CORE_LIB "vlccore")
        endif()
    endif()

    add_library(vlcord_plugin MODULE
        src/plugin.c
        ${VLCORD_CORE_SOURCES}
    )

    set_target_properties(vlcord_plugin PROPERTIES
        PREFIX "lib"
        OUTPUT_NAME "vlcord_plugin"
        SUFFIX ".dll"
    )

    target_include_directories(vlcord_plugin
        SYSTEM PRIVATE
            "${VLC_SRC_DIR}"
            "${VLC_SRC_DIR}/vlc/plugins"
    )
    target_include_directories(vlcord_plugin PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
    )

    target_compile_definitions(vlcord_plugin PRIVATE
        __PLUGIN__
        _WIN32_WINNT=0x0601
    )

    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(vlcord_plugin PRIVATE -Wall -Wextra -Wshadow -Wformat=2)
    endif()

    target_link_directories(vlcord_plugin PRIVATE "${VLC_LIB_DIR}")
    target_link_libraries(vlcord_plugin PRIVATE
        ${VLC_CORE_LIB}
        winhttp
        ws2_32
        -static-libgcc
    )
endif()

if(BUILD_TESTING)
    enable_testing()

    add_executable(vlcord_tests
        tests/test_vlcord.c
        ${VLCORD_CORE_SOURCES}
    )

    target_include_directories(vlcord_tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
    )

    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(vlcord_tests PRIVATE -Wall -Wextra -Wshadow -Wformat=2)
    endif()

    if(WIN32)
        target_compile_definitions(vlcord_tests PRIVATE _WIN32_WINNT=0x0601)
        target_link_libraries(vlcord_tests PRIVATE winhttp)
    endif()

    add_test(NAME vlcord_tests COMMAND vlcord_tests)
endif()
