# Dependencies management for TCMT Client
# Dependency management module

function(tcmt_find_dependencies)
    message(STATUS "Finding dependencies...")

    # Common dependency checks
    if(NOT CMAKE_CXX_COMPILER_ID)
        message(FATAL_ERROR "C++ compiler not found")
    endif()

    message(STATUS "  Compiler: ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")

    # Platform-specific dependencies
    if(TCMT_WINDOWS)
        tcmt_find_windows_dependencies()
    elseif(TCMT_MACOS)
        tcmt_find_macos_dependencies()
    elseif(TCMT_LINUX)
        tcmt_find_linux_dependencies()
    endif()

    # Third-party library check
    tcmt_check_third_party_libs()

    message(STATUS "Dependencies check completed")
endfunction()

# Windows platform dependencies
function(tcmt_find_windows_dependencies)
    message(STATUS "  Checking Windows dependencies...")

    # Windows SDK check
    if(NOT CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION)
        message(WARNING "Windows SDK version not specified, using default")
        set(CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION "10.0.26100.0" CACHE STRING "Windows Target Platform Version" FORCE)
    endif()

    # Check required Windows headers
    check_include_file_cxx(windows.h HAVE_WINDOWS_H)
    if(NOT HAVE_WINDOWS_H)
        message(FATAL_ERROR "windows.h not found - Windows SDK may not be installed")
    endif()

    check_include_file_cxx(pdh.h HAVE_PDH_H)
    if(NOT HAVE_PDH_H)
        message(FATAL_ERROR "pdh.h not found - Performance Data Helper library missing")
    endif()

    check_include_file_cxx(wbemidl.h HAVE_WBEMIDL_H)
    if(NOT HAVE_WBEMIDL_H)
        message(FATAL_ERROR "wbemidl.h not found - WMI library missing")
    endif()

    # Check required libraries
    check_library_exists(kernel32 GetSystemTime "" HAVE_KERNEL32)
    check_library_exists(user32 MessageBoxW "" HAVE_USER32)
    check_library_exists(pdh PdhOpenQueryW "" HAVE_PDH_LIB)
    check_library_exists(wbemuuid CLSID_WbemLocator "" HAVE_WBEMUUID_LIB)

    if(NOT HAVE_KERNEL32)
        message(FATAL_ERROR "kernel32 library not found")
    endif()
    if(NOT HAVE_PDH_LIB)
        message(FATAL_ERROR "pdh library not found")
    endif()
    if(NOT HAVE_WBEMUUID_LIB)
        message(FATAL_ERROR "wbemuuid library not found")
    endif()

    message(STATUS "  Windows dependencies OK")
endfunction()

# macOS platform dependencies
function(tcmt_find_macos_dependencies)
    message(STATUS "  Checking macOS dependencies...")

    # Check macOS frameworks
    check_include_file_cxx(IOKit/IOKitLib.h HAVE_IOKIT_H)
    check_include_file_cxx(CoreFoundation/CoreFoundation.h HAVE_COREFOUNDATION_H)
    check_include_file_cxx(sys/sysctl.h HAVE_SYSCTL_H)
    check_include_file_cxx(mach/mach.h HAVE_MACH_H)

    if(NOT HAVE_IOKIT_H)
        message(FATAL_ERROR "IOKit framework not found")
    endif()
    if(NOT HAVE_COREFOUNDATION_H)
        message(FATAL_ERROR "CoreFoundation framework not found")
    endif()
    if(NOT HAVE_SYSCTL_H)
        message(FATAL_ERROR "sysctl.h not found")
    endif()
    if(NOT HAVE_MACH_H)
        message(FATAL_ERROR "mach.h not found")
    endif()

    # Check required functions
    check_symbol_exists(sysctlbyname "sys/sysctl.h" HAVE_SYSCTLBYNAME)
    check_symbol_exists(host_statistics "mach/mach_host.h" HAVE_HOST_STATISTICS)
    check_symbol_exists(shm_open "sys/mman.h" HAVE_SHM_OPEN)

    if(NOT HAVE_SYSCTLBYNAME)
        message(FATAL_ERROR "sysctlbyname function not found")
    endif()
    if(NOT HAVE_HOST_STATISTICS)
        message(FATAL_ERROR "host_statistics function not found")
    endif()
    if(NOT HAVE_SHM_OPEN)
        message(FATAL_ERROR "shm_open function not found (POSIX shared memory)")
    endif()

    # Check Metal framework (for GPU monitoring)
    check_include_file_cxx(Metal/Metal.h HAVE_METAL_H)
    if(HAVE_METAL_H)
        message(STATUS "    Metal framework found")
    else()
        message(WARNING "Metal framework not found - GPU monitoring may be limited")
    endif()

    message(STATUS "  macOS dependencies OK")
endfunction()

# Linux platform dependencies
function(tcmt_find_linux_dependencies)
    message(STATUS "  Checking Linux dependencies...")

    check_include_file_cxx(linux/version.h HAVE_LINUX_VERSION_H)
    check_include_file_cxx(sys/sysinfo.h HAVE_SYSINFO_H)
    check_include_file_cxx(pthread.h HAVE_PTHREAD_H)

    if(NOT HAVE_SYSINFO_H)
        message(FATAL_ERROR "sys/sysinfo.h not found")
    endif()
    if(NOT HAVE_PTHREAD_H)
        message(FATAL_ERROR "pthread.h not found")
    endif()

    # notcurses is configured below with pkg-config; it needs ncursesw/tinfo
    # (terminfo) and libunistring. Check them here so a missing dependency fails
    # with an actionable message instead of deep inside the submodule build.
    find_package(PkgConfig QUIET)
    if(NOT PkgConfig_FOUND)
        message(FATAL_ERROR "pkg-config not found - install pkg-config")
    endif()
    pkg_search_module(TCMT_TERMINFO QUIET tinfo>=6.1 ncursesw>=6.1)
    if(NOT TCMT_TERMINFO_FOUND)
        message(FATAL_ERROR "ncursesw >= 6.1 not found - install libncurses-dev")
    endif()
    find_path(TCMT_UNISTRING_INCLUDE unigbrk.h)
    find_library(TCMT_UNISTRING_LIBRARY unistring)
    if(NOT TCMT_UNISTRING_INCLUDE OR NOT TCMT_UNISTRING_LIBRARY)
        message(FATAL_ERROR "libunistring not found - install libunistring-dev")
    endif()
    message(STATUS "    notcurses deps: ${TCMT_TERMINFO_VERSION}, libunistring found")

    # libdbus-1 is optional. WiFi and Bluetooth use it to talk to NetworkManager
    # and BlueZ when those services are present; without it they fall back to
    # /proc and sysfs. Never make it required — a machine without D-Bus must
    # still build and run.
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(DBUS QUIET dbus-1)
    endif()
    if(DBUS_FOUND)
        message(STATUS "    libdbus-1 found: ${DBUS_VERSION}")
    else()
        message(STATUS "    libdbus-1 not found - WiFi/Bluetooth D-Bus detection disabled")
    endif()

    message(STATUS "  Linux dependencies OK")
endfunction()

# Third-party library checks
function(tcmt_check_third_party_libs)
    message(STATUS "  Checking third-party libraries...")

    # Check if third-party directory exists
    if(EXISTS "${CMAKE_SOURCE_DIR}/src/third_party")
        message(STATUS "    Third-party directory exists")

        # Check other third-party libraries
        if(EXISTS "${CMAKE_SOURCE_DIR}/src/third_party/curl")
            message(STATUS "    curl found")
        endif()

    else()
        message(WARNING "Third-party directory not found - some features may be unavailable")
    endif()

    # Check the nlohmann/json submodule
    if(EXISTS "${CMAKE_SOURCE_DIR}/src/third_party/json/single_include/nlohmann/json.hpp")
        message(STATUS "    nlohmann/json found")
    else()
        message(WARNING "nlohmann/json not found - may need to initialize submodules")
    endif()

    message(STATUS "  Third-party libraries check completed")
endfunction()

# Dependency configuration summary
function(tcmt_print_dependencies_summary)
    message(STATUS "========================================")
    message(STATUS "Dependencies Summary")
    message(STATUS "========================================")
    message(STATUS "Platform: ${TCMT_PLATFORM_NAME}")
    message(STATUS "Compiler: ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")

    if(TCMT_WINDOWS)
        message(STATUS "Windows SDK: ${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}")
    elseif(TCMT_MACOS)
        message(STATUS "macOS frameworks: IOKit, CoreFoundation")
    elseif(TCMT_LINUX)
        message(STATUS "Linux libraries: pthread, rt, notcurses (ncursesw, unistring), sqlite3")
    endif()

    if(EXISTS "${CMAKE_SOURCE_DIR}/src/third_party")
        message(STATUS "Third-party libraries: Available")
    else()
        message(STATUS "Third-party libraries: Not found")
    endif()

    message(STATUS "========================================")
endfunction()
