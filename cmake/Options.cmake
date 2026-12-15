# Compilation options configuration for TCMT Client
# Compiler option configuration module

# MSVC /MP (multi-processor compilation). Disable for static-analysis jobs:
# parallel cl.exe processes each emit a SARIF run, which upload-sarif rejects.
option(TCMT_MP "Enable MSVC multi-processor compilation (/MP)" ON)

# Plain -flto makes GCC run the LTRANS jobs at link time serially
# ("using serial compilation of N LTRANS jobs"). =auto lets it use all cores
# without pinning a count. AppleClang only accepts the bare flag.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    set(TCMT_LTO_FLAG "-flto=auto")
else()
    set(TCMT_LTO_FLAG "-flto")
endif()

function(tcmt_set_compile_options)
    message(STATUS "Setting compilation options...")

    # Global compiler options
    if(MSVC)
        # MSVC compiler options
        if(TCMT_MP)
            add_compile_options(/MP)   # Multiprocessor compilation
        endif()
        add_compile_options(
            /EHsc         # C++ exception handling
            /Zc:__cplusplus  # Enable the correct __cplusplus macro
            /permissive-  # Standards conformance mode
        )

        # Debug options
        if(CMAKE_BUILD_TYPE STREQUAL "Debug")
            add_compile_options(
                /Zi         # Debug information
                /Od         # Disable optimization
                /RTC1       # Runtime checks
            )
            add_definitions(-D_DEBUG)
        else()
            add_compile_options(
                /O2         # Maximum optimization (speed)
                /GL         # Whole-program optimization
                /Gy         # Function-level linking
            )
            add_definitions(-DNDEBUG)
        endif()

    else()
        # GCC/Clang compiler options
        add_compile_options(
            -fvisibility=hidden
            -fstack-protector-strong
        )

        # Debug options
        if(CMAKE_BUILD_TYPE STREQUAL "Debug")
            add_compile_options(
                -g          # Debug information
                -O0         # Disable optimization
                -fno-inline # Disable inlining
            )
            add_definitions(-D_DEBUG)
        else()
            add_compile_options(
                -O3         # Maximum optimization
                ${TCMT_LTO_FLAG}  # Link-time optimization (GCC uses =auto for parallel LTRANS)
            )
            add_definitions(-DNDEBUG)
        endif()

        # Platform-specific options
        if(TCMT_MACOS)
            add_compile_options(
                -mmacosx-version-min=${CMAKE_OSX_DEPLOYMENT_TARGET}
            )
            # -stdlib=libc++ is C++-only; applying it to C files triggers
            # "unused during compilation" warning. Set via CXX flags only.
            set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -stdlib=libc++")
        elseif(TCMT_LINUX)
            add_compile_options(
                -pipe
            )
        endif()
    endif()

    # Common definitions
    add_definitions(
        -DTCMT_VERSION="${PROJECT_VERSION}"
        -DTCMT_BUILD_TIMESTAMP="${CMAKE_BUILD_TIMESTAMP}"
    )

    # Security-related options
    if(NOT MSVC)
        add_compile_options(
            -D_FORTIFY_SOURCE=2
            -Wformat
            -Wformat-security
        )
    endif()

    # Print the options that were set
    message(STATUS "  C++ standard: C++${CMAKE_CXX_STANDARD}")
    if(MSVC)
        message(STATUS "  MSVC options: /MP /EHsc /permissive-")
        if(CMAKE_BUILD_TYPE STREQUAL "Debug")
            message(STATUS "  Debug options: /Zi /Od /RTC1")
        else()
            message(STATUS "  Release options: /O2 /GL /Gy")
        endif()
    else()
        message(STATUS "  GCC/Clang options: -fvisibility=hidden -fstack-protector-strong")
        if(TCMT_MACOS)
            message(STATUS "  macOS options: -mmacosx-version-min=${CMAKE_OSX_DEPLOYMENT_TARGET} -stdlib=libc++")
        elseif(TCMT_LINUX)
            message(STATUS "  Linux options: -pipe")
        endif()
    endif()

endfunction()

# Target-specific compiler options
function(tcmt_target_set_options target)
    message(STATUS "Setting options for target ${target}...")

    # Target property settings
    set_target_properties(${target} PROPERTIES
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
    )

    # Platform-specific options
    if(TCMT_WINDOWS)
        # Windows target options
        if(MSVC)
            target_compile_options(${target} PRIVATE
                /W4           # Warning level 4
                /wd4251       # Disable the dll-interface warning (if applicable)
                /wd4275       # Disable the non-dll-interface base class warning
            )
        endif()

        # Windows subsystem setting
        if(NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
            target_link_options(${target} PRIVATE
                /SUBSYSTEM:CONSOLE
                /ENTRY:mainCRTStartup
            )
        endif()

    elseif(TCMT_MACOS)
        # macOS target options
        target_compile_options(${target} PRIVATE
            -ObjC++          # Objective-C++ support
        )

        # macOS framework linking
        find_library(COREFOUNDATION_LIB CoreFoundation)
        find_library(IOKIT_LIB IOKit)
        find_library(FOUNDATION_LIB Foundation)
        find_library(APPKIT_LIB AppKit)

        if(COREFOUNDATION_LIB)
            target_link_libraries(${target} PRIVATE ${COREFOUNDATION_LIB})
        endif()
        if(IOKIT_LIB)
            target_link_libraries(${target} PRIVATE ${IOKIT_LIB})
        endif()
        if(FOUNDATION_LIB)
            target_link_libraries(${target} PRIVATE ${FOUNDATION_LIB})
        endif()
        if(APPKIT_LIB)
            target_link_libraries(${target} PRIVATE ${APPKIT_LIB})
        endif()

    elseif(TCMT_LINUX)
        # Linux target options
        target_compile_options(${target} PRIVATE
            -pthread
        )
        target_link_libraries(${target} PRIVATE
            pthread
            rt
        )
    endif()

    # Link-time optimization
    if(NOT CMAKE_BUILD_TYPE STREQUAL "Debug")
        if(MSVC)
            target_link_options(${target} PRIVATE /LTCG)
        else()
            target_compile_options(${target} PRIVATE ${TCMT_LTO_FLAG})
            target_link_options(${target} PRIVATE ${TCMT_LTO_FLAG})
        endif()
    endif()

    message(STATUS "  Target options configured")
endfunction()
