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
            /EHa         # C++ exception handling, SEH-aware (Async, matches TCMT.vcxproj)
            /Zc:__cplusplus  # Enable the correct __cplusplus macro
            /permissive-  # Standards conformance mode
        )

        # Debug / Release flags via generator expressions so multi-config
        # generators (Visual Studio, Xcode) pick the right set per config;
        # CMAKE_BUILD_TYPE is empty for those generators.
        add_compile_options(
            "$<$<CONFIG:Debug>:/Zi>"
            "$<$<CONFIG:Debug>:/Od>"
            "$<$<CONFIG:Debug>:/RTC1>"
            "$<$<NOT:$<CONFIG:Debug>>:/O2>"
            "$<$<NOT:$<CONFIG:Debug>>:/GL>"
            "$<$<NOT:$<CONFIG:Debug>>:/Gy>"
        )
        add_compile_definitions(
            "$<$<CONFIG:Debug>:_DEBUG>"
            "$<$<NOT:$<CONFIG:Debug>>:NDEBUG>"
        )

    else()
        # GCC/Clang compiler options
        add_compile_options(
            -fvisibility=hidden
            -fstack-protector-strong
        )

        # Debug / Release flags via generator expressions, same reason as MSVC:
        # Xcode (and Visual Studio with Ninja Multi-Config) leave CMAKE_BUILD_TYPE
        # empty, so a plain if() applied the Release flags to Debug as well.
        add_compile_options(
            "$<$<CONFIG:Debug>:-g>"
            "$<$<CONFIG:Debug>:-O0>"
            "$<$<CONFIG:Debug>:-fno-inline>"
            "$<$<NOT:$<CONFIG:Debug>>:-O3>"
            "$<$<NOT:$<CONFIG:Debug>>:${TCMT_LTO_FLAG}>"
        )
        add_compile_definitions(
            "$<$<CONFIG:Debug>:_DEBUG>"
            "$<$<NOT:$<CONFIG:Debug>>:NDEBUG>"
        )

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
        message(STATUS "  MSVC options: /MP /EHa /permissive- (Debug/Release flags per config)")
    else()
        message(STATUS "  GCC/Clang options: -fvisibility=hidden -fstack-protector-strong (Debug/Release flags per config)")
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

        # Windows subsystem setting: per-config so multi-config generators do
        # not apply it to Debug as well.
        target_link_options(${target} PRIVATE
            "$<$<NOT:$<CONFIG:Debug>>:/SUBSYSTEM:CONSOLE>"
            "$<$<NOT:$<CONFIG:Debug>>:/ENTRY:mainCRTStartup>"
        )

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

    # Link-time optimization. Per-config for the same reason as the compile
    # flags above; with a multi-config generator CMAKE_BUILD_TYPE is empty, so a
    # configure-time test applied /LTCG and -flto to Debug as well.
    if(MSVC)
        target_link_options(${target} PRIVATE "$<$<NOT:$<CONFIG:Debug>>:/LTCG>")
    else()
        # The compile-side flag is already added globally by
        # tcmt_set_compile_options; linking needs it again to run LTO.
        target_link_options(${target} PRIVATE "$<$<NOT:$<CONFIG:Debug>>:${TCMT_LTO_FLAG}>")
    endif()

    message(STATUS "  Target options configured")
endfunction()
