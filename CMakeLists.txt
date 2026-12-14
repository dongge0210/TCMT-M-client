# TCMT Windows Client - CMake build system
# Supports Windows and macOS platforms with conditional compilation

cmake_minimum_required(VERSION 3.20)

# macOS deployment target & architecture (must be set BEFORE project())
# arm64 (Apple Silicon) only. Intel/x86_64 is not a target.
if(APPLE)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "15.0" CACHE STRING "Minimum macOS deployment target")
    # Deliberately arm64 only — do NOT go back to "arm64;x86_64". A universal build
    # cannot link here anyway: Homebrew's ncurses and the prebuilt third_party/openssl
    # are arm64-only, so a fresh `cmake -B build -DCMAKE_BUILD_TYPE=Release` died with
    # "symbol(s) not found for architecture x86_64" (_wgetch, _wmove, ...). An existing
    # build/ directory hid it, because its cache already pinned arm64. CI pins arm64 too.
endif()

project(TCMT-M
    VERSION 0.0.80
    DESCRIPTION "TCMT Windows Client - Cross-platform hardware monitoring tool"
    LANGUAGES C CXX
)

# 对外显示的版本串，带阶段标记：ALPHA_0.0.80。
#
# 为什么不直接写进 project(VERSION)：CMake 只接受 主.次.修订[.补丁] 这种纯数字，
# 传 ALPHA_0.0.80 进去 configure 就报错。所以数字给 CMake 管（它自己要用），
# 带标记的那份在这里拼一次，再由 src/CMakeLists.txt 注入成编译宏。
#
# 改版本时这几处要一起改（清单也写在 AvaloniaUI/Core/Constants.cs 上面）：
#   本文件 project(VERSION) + 这一行
#   src/core/DataStruct/DataStruct.h          TCMT_VERSION_STR 兜底
#   AvaloniaUI/Core/Constants.cs              AppVersion
#   AvaloniaUI/TCMT.Avalonia.csproj           AssemblyVersion（同样只能填数字）
#   src/core/MCP/MCPServer.cpp                SERVER_VERSION
#   CLAUDE.md                                 开头那句
# git 短 SHA：同一个版本号的不同构建靠它区分。取不到（源码包解压出来没有 .git）就退成 nogit。
# 注意如果是一条命令都跑不起来，CMAKE_CURRENT_SOURCE_DIR 这类变量此时已经可用。
execute_process(
    COMMAND git rev-parse --short HEAD
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    OUTPUT_VARIABLE TCMT_GIT_SHA
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
if(NOT TCMT_GIT_SHA)
    set(TCMT_GIT_SHA "nogit")
else()
    execute_process(COMMAND git rev-parse --git-path HEAD
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        OUTPUT_VARIABLE _git_head OUTPUT_STRIP_TRAILING_WHITESPACE)
    execute_process(COMMAND git symbolic-ref -q HEAD
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        OUTPUT_VARIABLE _git_ref OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    execute_process(COMMAND git rev-parse --git-path packed-refs
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        OUTPUT_VARIABLE _git_packed_refs OUTPUT_STRIP_TRAILING_WHITESPACE)
    get_filename_component(_git_head "${_git_head}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_git_head}")
    if(_git_ref)
        execute_process(COMMAND git rev-parse --git-path "${_git_ref}"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            OUTPUT_VARIABLE _git_ref_path OUTPUT_STRIP_TRAILING_WHITESPACE)
        get_filename_component(_git_ref_path "${_git_ref_path}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_git_ref_path}")
    endif()
    get_filename_component(_git_packed_refs "${_git_packed_refs}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    if(EXISTS "${_git_packed_refs}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_git_packed_refs}")
    endif()
endif()

# HEAD 或当前分支变化后重新配置，避免仅构建时沿用旧 SHA。
set(TCMT_VERSION_DISPLAY "ALPHA_${PROJECT_VERSION}-${TCMT_GIT_SHA}")

# Set C++20 standard
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 输出构建类型
message(STATUS "Project: ${PROJECT_NAME} v${PROJECT_VERSION}")
message(STATUS "Build type: ${CMAKE_BUILD_TYPE}")
message(STATUS "C++ standard: C++${CMAKE_CXX_STANDARD}")

# Include CMake modules
set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} "${CMAKE_SOURCE_DIR}/cmake")
include(Platform)
include(Options)
include(Dependencies)

# Local development: keep the optimised build but make it debuggable. The
# option also switches the bundle to the get-task-allow entitlements, without
# which macOS refuses to attach.
option(TCMT_DEBUG_ATTACH "Build with debug info and a debuggable bundle signature" OFF)
if(TCMT_DEBUG_ATTACH)
    string(APPEND CMAKE_CXX_FLAGS_RELEASE " -g")
    string(APPEND CMAKE_C_FLAGS_RELEASE " -g")
endif()

# Keep frame pointers so Instruments, sample(1) and lldb give usable stacks
# instead of guessing through omitted frames.
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    string(APPEND CMAKE_CXX_FLAGS_DEBUG " -fno-omit-frame-pointer")
    string(APPEND CMAKE_C_FLAGS_DEBUG " -fno-omit-frame-pointer")
endif()

# 平台检测和配置
tcmt_detect_platform()

# Configure compile options
tcmt_set_compile_options()

# Add subdirectories
add_subdirectory(src)

# Install configuration
if(TCMT_INSTALL)
    install(TARGETS TCMT-M
        RUNTIME DESTINATION bin
        LIBRARY DESTINATION lib
        ARCHIVE DESTINATION lib
    )

    # Install project license
    install(FILES
        ${PROJECT_SOURCE_DIR}/LICENSE
        DESTINATION .
    )

    # Install third-party notices
    install(FILES
        ${PROJECT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md
        DESTINATION .
    )

    # Install third-party license texts
    install(DIRECTORY
        ${PROJECT_SOURCE_DIR}/LICENSES/
        DESTINATION LICENSES
    )
endif()

# Overall build configuration
message(STATUS "========================================")
message(STATUS "TCMT Client Build Configuration Summary")
message(STATUS "========================================")
message(STATUS "Platform: ${TCMT_PLATFORM_NAME}")
message(STATUS "Architecture: ${CMAKE_SYSTEM_PROCESSOR}")
message(STATUS "Compiler: ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS "Build type: ${CMAKE_BUILD_TYPE}")
if(TCMT_WINDOWS)
    message(STATUS "Windows SDK: ${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}")
    if(MSVC)
        message(STATUS "MSVC工具集: v${MSVC_TOOLSET_VERSION}")
    endif()
endif()
message(STATUS "========================================")