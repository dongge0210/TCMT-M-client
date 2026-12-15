# Platform detection and configuration for TCMT Client
# Platform detection and configuration module

# Deprecated, kept as a no-op so existing build scripts that pass
# -DTCMT_ALLOW_UNSUPPORTED_LINUX=ON keep working (CMake warns about command-line
# variables that no CMakeLists mentions). Linux is a supported target now.
option(TCMT_ALLOW_UNSUPPORTED_LINUX "Deprecated no-op; Linux is a supported target" OFF)

function(tcmt_detect_platform)
    message(STATUS "Detecting platform...")

    # Platform detection
    if(WIN32)
        set(TCMT_WINDOWS ON CACHE BOOL "Building for Windows platform")
        set(TCMT_PLATFORM_NAME "Windows" CACHE STRING "Platform name")
        set(TCMT_PLATFORM "windows" CACHE STRING "Platform identifier")
        add_definitions(-DTCMT_WINDOWS)

        # Windows-specific definitions
        add_definitions(-DUNICODE -D_UNICODE -DNOMINMAX -DWIN32_LEAN_AND_MEAN)

        # Windows SDK version detection
        if(NOT CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION)
            set(CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION "10.0.26100.0" CACHE STRING "Windows Target Platform Version")
        endif()

        message(STATUS "  Target: Windows ${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}")

    elseif(APPLE)
        set(TCMT_MACOS ON CACHE BOOL "Building for macOS platform")
        set(TCMT_PLATFORM_NAME "macOS" CACHE STRING "Platform name")
        set(TCMT_PLATFORM "macos" CACHE STRING "Platform identifier")
        add_definitions(-DTCMT_MACOS)

        # macOS deployment target & architectures set in root CMakeLists.txt (before project())
        message(STATUS "  Minimum deployment target: macOS ${CMAKE_OSX_DEPLOYMENT_TARGET}")
        message(STATUS "  Architectures: ${CMAKE_OSX_ARCHITECTURES}")

        # macOS version detection
        execute_process(
            COMMAND sw_vers -productVersion
            OUTPUT_VARIABLE MACOS_VERSION
            OUTPUT_STRIP_TRAILING_WHITESPACE
        )
        message(STATUS "  Build host: macOS ${MACOS_VERSION}")

    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # Linux is a supported target. The platform code lives in Platform_Linux.cpp
        # and SharedMemoryManager_Linux.cpp, both pulled in by their parents' #include,
        # so they are not registered as standalone sources.
        if(TCMT_ALLOW_UNSUPPORTED_LINUX)
            message(STATUS
                "TCMT_ALLOW_UNSUPPORTED_LINUX is deprecated and ignored: "
                "Linux is a supported target now.")
        endif()
        set(TCMT_LINUX ON CACHE BOOL "Building for Linux platform")
        set(TCMT_PLATFORM_NAME "Linux" CACHE STRING "Platform name")
        set(TCMT_PLATFORM "linux" CACHE STRING "Platform identifier")
        add_definitions(-DTCMT_LINUX)

        execute_process(
            COMMAND uname -r
            OUTPUT_VARIABLE LINUX_KERNEL
            OUTPUT_STRIP_TRAILING_WHITESPACE
        )
        message(STATUS "  Target: Linux (kernel ${LINUX_KERNEL})")

    else()
        message(FATAL_ERROR "Unsupported platform: ${CMAKE_SYSTEM_NAME}")
    endif()

    # Architecture detection
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
        set(TCMT_ARCH_X64 ON CACHE BOOL "x64 architecture")
        message(STATUS "  Architecture: x64")
    elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64")
        set(TCMT_ARCH_ARM64 ON CACHE BOOL "ARM64 architecture")
        message(STATUS "  Architecture: ARM64")
    else()
        message(WARNING "Unknown architecture: ${CMAKE_SYSTEM_PROCESSOR}")
    endif()

    # Set platform variables for parent scope
    set(TCMT_WINDOWS ${TCMT_WINDOWS} PARENT_SCOPE)
    set(TCMT_MACOS ${TCMT_MACOS} PARENT_SCOPE)
    set(TCMT_LINUX ${TCMT_LINUX} PARENT_SCOPE)
    set(TCMT_PLATFORM_NAME ${TCMT_PLATFORM_NAME} PARENT_SCOPE)
    set(TCMT_PLATFORM ${TCMT_PLATFORM} PARENT_SCOPE)
    set(TCMT_ARCH_X64 ${TCMT_ARCH_X64} PARENT_SCOPE)
    set(TCMT_ARCH_ARM64 ${TCMT_ARCH_ARM64} PARENT_SCOPE)

endfunction()

# Platform-specific library configuration
function(tcmt_set_platform_libraries target)
    message(STATUS "Configuring platform libraries for ${target}...")

    if(TCMT_WINDOWS)
        # Windows platform libraries
        target_link_libraries(${target} PRIVATE
            kernel32
            user32
            advapi32
            shell32
            ole32
            oleaut32
            uuid
            psapi
            pdh
            wbemuuid
            winmm
        )

        # Windows-specific compile options
        if(MSVC)
            target_compile_options(${target} PRIVATE
                /W4           # Warning level 4
                /wd4100       # Disable unused parameter warning
                /wd4201       # Disable unnamed struct/union warning
                /wd4456       # Disable hidden local variable declaration warning
                /wd4458       # Disable hidden class member declaration warning
                /wd4459       # Disable hidden global declaration warning
                /wd4996       # Disable unsafe function warning
            )

            # Set the Windows SDK version
            target_compile_definitions(${target} PRIVATE
                _WIN32_WINNT=0x0A00  # Windows 10
                NTDDI_VERSION=0x0A000000  # Windows 10
            )
        endif()

    elseif(TCMT_MACOS)
        # macOS platform libraries
        find_library(IOKIT_LIB IOKit)
        find_library(COREFOUNDATION_LIB CoreFoundation)
        find_library(APPLICATIONSERVICES_LIB ApplicationServices)
        find_library(FOUNDATION_LIB Foundation)
        find_library(CORESERVICES_LIB CoreServices)
        find_library(COREWLAN_LIB CoreWLAN)
        find_library(CORELOCATION_LIB CoreLocation)
        find_library(APPKIT_LIB AppKit)
        find_library(SERVICEMANAGEMENT_LIB ServiceManagement)
        find_library(SECURITY_LIB Security)

        # Build the list of libraries to link
        set(MACOS_LIBS)

        if(IOKIT_LIB)
            list(APPEND MACOS_LIBS ${IOKIT_LIB})
            message(STATUS "    Found IOKit framework")
        endif()
        if(COREFOUNDATION_LIB)
            list(APPEND MACOS_LIBS ${COREFOUNDATION_LIB})
            message(STATUS "    Found CoreFoundation framework")
        endif()
        if(APPLICATIONSERVICES_LIB)
            list(APPEND MACOS_LIBS ${APPLICATIONSERVICES_LIB})
            message(STATUS "    Found ApplicationServices framework")
        endif()
        if(FOUNDATION_LIB)
            list(APPEND MACOS_LIBS ${FOUNDATION_LIB})
            message(STATUS "    Found Foundation framework")
        endif()
        if(CORESERVICES_LIB)
            list(APPEND MACOS_LIBS ${CORESERVICES_LIB})
            message(STATUS "    Found CoreServices framework")
        endif()
        if(COREWLAN_LIB)
            list(APPEND MACOS_LIBS ${COREWLAN_LIB})
            message(STATUS "    Found CoreWLAN framework")
        endif()
        if(CORELOCATION_LIB)
            list(APPEND MACOS_LIBS ${CORELOCATION_LIB})
            message(STATUS "    Found CoreLocation framework")
        endif()
        if(APPKIT_LIB)
            list(APPEND MACOS_LIBS ${APPKIT_LIB})
            message(STATUS "    Found AppKit framework")
        endif()
        if(SERVICEMANAGEMENT_LIB)
            list(APPEND MACOS_LIBS ${SERVICEMANAGEMENT_LIB})
            message(STATUS "    Found ServiceManagement framework")
        endif()
        if(SECURITY_LIB)
            list(APPEND MACOS_LIBS ${SECURITY_LIB})
            message(STATUS "    Found Security framework")
        endif()
        target_link_libraries(${target} PRIVATE ${MACOS_LIBS})

        # macOS-specific compile options
        target_compile_options(${target} PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Wno-unused-parameter
            -Wno-deprecated-declarations
        )

        # macOS version definition
        target_compile_definitions(${target} PRIVATE
            _DARWIN_C_SOURCE
            _DARWIN_USE_64_BIT_INODE=1
        )

    elseif(TCMT_LINUX)
        # Linux platform libraries
        find_package(Curses REQUIRED)

        target_link_libraries(${target} PRIVATE
            pthread
            rt
        )

        # Linux-specific compile options
        target_compile_options(${target} PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Wno-unused-parameter
            -Wno-deprecated-declarations
        )

        target_compile_definitions(${target} PRIVATE
            _GNU_SOURCE
        )

    endif()

    message(STATUS "  Platform libraries configured")
endfunction()

# Platform-specific output directory setup
function(tcmt_set_output_directories target)
    if(TCMT_WINDOWS)
        # Windows output directory (matches the Visual Studio project)
        set_target_properties(${target} PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/${CMAKE_BUILD_TYPE}"
            LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib/${CMAKE_BUILD_TYPE}"
            ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib/${CMAKE_BUILD_TYPE}"
        )
    else()
        # Unix-style output directory
        set_target_properties(${target} PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
            LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
            ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
        )
    endif()
endfunction()