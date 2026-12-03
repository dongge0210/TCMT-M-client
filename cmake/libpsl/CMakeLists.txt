cmake_minimum_required(VERSION 3.20)
project(tcmt_libpsl C)

set(PSL_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../src/third_party/libpsl")
find_package(Python3 COMPONENTS Interpreter REQUIRED)

# libpsl.h is generated from libpsl.h.in by the upstream build.
file(READ "${PSL_ROOT}/version.txt" PSL_VERSION)
string(STRIP "${PSL_VERSION}" PSL_VERSION)
string(REPLACE "." ";" PSL_VERSION_PARTS "${PSL_VERSION}")
list(GET PSL_VERSION_PARTS 0 PSL_VERSION_MAJOR)
list(GET PSL_VERSION_PARTS 1 PSL_VERSION_MINOR)
list(GET PSL_VERSION_PARTS 2 PSL_VERSION_PATCH)
set(LIBPSL_VERSION_MAJOR ${PSL_VERSION_MAJOR})
set(LIBPSL_VERSION_MINOR ${PSL_VERSION_MINOR})
set(LIBPSL_VERSION_PATCH ${PSL_VERSION_PATCH})
set(LIBPSL_VERSION ${PSL_VERSION})
set(LIBPSL_VERSION_NUMBER "0x00170003")
set(COPYRIGHT_YEAR "2026")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/include")
configure_file("${PSL_ROOT}/include/libpsl.h.in"
               "${CMAKE_CURRENT_BINARY_DIR}/include/libpsl.h" @ONLY)

set(PSL_DATA "${CMAKE_CURRENT_BINARY_DIR}/suffixes_dafsa.h")
add_custom_command(
    OUTPUT "${PSL_DATA}"
    COMMAND "${Python3_EXECUTABLE}" "${PSL_ROOT}/src/psl-make-dafsa"
            --output-format=cxx+ "${PSL_ROOT}/list/public_suffix_list.dat" "${PSL_DATA}"
    DEPENDS "${PSL_ROOT}/list/public_suffix_list.dat" "${PSL_ROOT}/src/psl-make-dafsa"
    COMMENT "Generating libpsl DAFSA data"
    VERBATIM)

add_library(psl STATIC
    "${PSL_ROOT}/src/psl.c"
    "${PSL_ROOT}/src/lookup_string_in_fixed_set.c"
    "${PSL_DATA}")
target_include_directories(psl PUBLIC
    "${CMAKE_CURRENT_BINARY_DIR}/include"
    "${PSL_ROOT}/include"
    "${PSL_ROOT}/src"
    "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(psl PRIVATE
    ENABLE_BUILTIN
    PSL_STATIC
    PACKAGE_VERSION="${PSL_VERSION}")
if(MSVC)
    target_compile_definitions(psl PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
