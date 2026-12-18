cmake_minimum_required(VERSION 3.22)

project(CWtango
    VERSION 0.1.0
    DESCRIPTION "Cross-platform Morse Code (CW) training suite with KiloKeyer ESP32-S3 hardware integration"
    LANGUAGES C CXX
)

# ---------------------------------------------------------------------------
# Strict C++20 configuration — zero external framework installs, zero LLVM.
# Compilers: GCC (Linux/RPi 5), MSVC (Windows), Apple Clang (macOS).
# ---------------------------------------------------------------------------
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(FetchContent)

# ---------------------------------------------------------------------------
# FetchContent Dependencies: GLFW, Dear ImGui, IXWebSocket
# ---------------------------------------------------------------------------
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    glfw
    GIT_REPOSITORY https://github.com/glfw/glfw.git
    GIT_TAG        3.4
    GIT_SHALLOW    TRUE
)

FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG        v1.91.6
    GIT_SHALLOW    TRUE
)

set(USE_TLS OFF CACHE BOOL "" FORCE)
set(USE_ZLIB OFF CACHE BOOL "" FORCE)
set(IXWEBSOCKET_INSTALL OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    ixwebsocket
    GIT_REPOSITORY https://github.com/machinezone/IXWebSocket.git
    GIT_TAG        v11.4.5
    GIT_SHALLOW    TRUE
)

FetchContent_MakeAvailable(glfw imgui ixwebsocket)

# Build Dear ImGui (Core + GLFW + OpenGL3 backend) as a static library
add_library(imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
)
target_include_directories(imgui PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
)
target_link_libraries(imgui PUBLIC glfw)

# ---------------------------------------------------------------------------
# Vendored SQLite3 Amalgamation (compiled directly into the binary)
# ---------------------------------------------------------------------------
add_library(sqlite3_vendored STATIC
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/sqlite3.c
)
target_include_directories(sqlite3_vendored PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)
target_compile_definitions(sqlite3_vendored PRIVATE
    SQLITE_THREADSAFE=1
    SQLITE_ENABLE_FTS5
)
if(NOT MSVC)
    target_compile_options(sqlite3_vendored PRIVATE -w)
endif()

# System OpenGL (provided natively by macOS, Linux, and Windows)
find_package(OpenGL REQUIRED)

# ---------------------------------------------------------------------------
# CWtango Application Sources (Milestone 1 Foundation)
# ---------------------------------------------------------------------------
set(CWTANGO_SOURCES
    src/main.cpp
    src/hardware/SerialPort.h
    src/hardware/SerialPort.cpp
    src/hardware/KiloKeyerManager.h
    src/hardware/KiloKeyerManager.cpp
    src/audio/AudioEngine.h
    src/audio/AudioEngine.cpp
    src/ui/AppIconData.h
    src/ui/MainWindow.h
    src/ui/MainWindow.cpp
)

# Attach platform-native icon resources
if(WIN32 AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets/cwtango.rc")
    list(APPEND CWTANGO_SOURCES assets/cwtango.rc)
elseif(APPLE AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/assets/icon_002.icns")
    set(CWTANGO_MACOS_ICON "${CMAKE_CURRENT_SOURCE_DIR}/assets/icon_002.icns")
    set_source_files_properties(${CWTANGO_MACOS_ICON} PROPERTIES
        MACOSX_PACKAGE_LOCATION "Resources"
    )
    list(APPEND CWTANGO_SOURCES ${CWTANGO_MACOS_ICON})
endif()

add_executable(CWtango ${CWTANGO_SOURCES})

target_include_directories(CWtango PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)

target_link_libraries(CWtango PRIVATE
    imgui
    glfw
    OpenGL::GL
    sqlite3_vendored
    ixwebsocket
)

# Platform-native OS libraries for SerialPort (IOKit/SetupAPI) and miniaudio
if(APPLE)
    target_link_libraries(CWtango PRIVATE
        "-framework CoreFoundation"
        "-framework IOKit"
        "-framework CoreAudio"
        "-framework AudioToolbox"
    )
    target_compile_definitions(CWtango PRIVATE GL_SILENCE_DEPRECATION)
    set_target_properties(CWtango PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_BUNDLE_NAME "CWtango"
        MACOSX_BUNDLE_GUI_IDENTIFIER "org.kilodelta8.cwtango"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        MACOSX_BUNDLE_ICON_FILE "icon_002.icns"
    )
elseif(WIN32)
    target_link_libraries(CWtango PRIVATE setupapi ole32 winmm ws2_32)
    target_compile_definitions(CWtango PRIVATE _USE_MATH_DEFINES NOMINMAX WIN32_LEAN_AND_MEAN)
    set_target_properties(CWtango PROPERTIES WIN32_EXECUTABLE TRUE)
else()
    # Debian Linux & Raspberry Pi 5 (ARM64)
    find_package(Threads REQUIRED)
    target_link_libraries(CWtango PRIVATE Threads::Threads ${CMAKE_DL_LIBS} m)
endif()

# Strict warnings for CWtango's own C++20 sources
if(MSVC)
    target_compile_options(CWtango PRIVATE /W4 /permissive-)
else()
    target_compile_options(CWtango PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# Install & CPack Packaging (.dmg, .deb, .exe)
# ---------------------------------------------------------------------------
include(GNUInstallDirs)
install(TARGETS CWtango
    BUNDLE DESTINATION .
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

if(UNIX AND NOT APPLE)
    install(FILES assets/icon_002.png
        DESTINATION share/icons/hicolor/512x512/apps
        RENAME cwtango.png
    )
    install(FILES assets/cwtango.desktop
        DESTINATION share/applications
    )
endif()

set(CPACK_PACKAGE_NAME "CWtango")
set(CPACK_PACKAGE_VENDOR "John Durham (KD8UFZ)")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "${PROJECT_DESCRIPTION}")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_DEBIAN_PACKAGE_MAINTAINER "John Durham (KD8UFZ)")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
include(CPack)
