# Ask a running collector that lives in this build tree to quit before the
# link step replaces its binary. Invoked as a PRE_BUILD command:
#
#   cmake -DTCMT_BIN_DIR=<dir> -DTCMT_EXE=TCMT-M -P QuitRunningInstance.cmake
#
# The request travels over the same IPC control socket the frontends use
# (PipeMsgType::QuitRequest). Instances outside the build tree are listed
# only if they match and are never signalled here.

if(NOT DEFINED TCMT_BIN_DIR OR NOT DEFINED TCMT_EXE)
    message(FATAL_ERROR "QuitRunningInstance.cmake needs TCMT_BIN_DIR and TCMT_EXE")
endif()

get_filename_component(BIN_PREFIX "${TCMT_BIN_DIR}" ABSOLUTE)

if(WIN32)
    # MSBuild drives Windows builds; this branch only exists so the script
    # stays usable from a CMake tree on that platform.
    message(STATUS "[tcmt] Windows builds quit running instances in TCMT.vcxproj")
    return()
endif()

set(SOCK_PATH "/tmp/tcmt_ipc.sock")

# Resolve the executable path behind a PID. ps reports whatever argv[0] was,
# which can be relative ("./build/.../TCMT-M"), so the directory test has to
# start from the real path: lsof on macOS, /proc on Linux.
function(resolve_exe_path pid out_var)
    set(exe_path "")
    if(APPLE)
        execute_process(COMMAND lsof -a -p "${pid}" -d txt -Fn
            OUTPUT_VARIABLE lsof_out ERROR_QUIET)
        string(REPLACE "\n" ";" lsof_lines "${lsof_out}")
        foreach(l IN LISTS lsof_lines)
            if(l MATCHES "^n(.+)$")
                set(exe_path "${CMAKE_MATCH_1}")
                break()
            endif()
        endforeach()
    elseif(EXISTS "/proc/${pid}/exe")
        file(READ_SYMLINK "/proc/${pid}/exe" exe_path)
    endif()
    set(${out_var} "${exe_path}" PARENT_SCOPE)
endfunction()

# List every process whose executable is the collector inside BIN_PREFIX.
function(list_build_instances out_var)
    execute_process(
        COMMAND ps -axo pid=,comm=
        OUTPUT_VARIABLE ps_out
        ERROR_QUIET)
    string(REPLACE "\n" ";" lines "${ps_out}")
    set(found "")
    foreach(line IN LISTS lines)
        if(line MATCHES "^[ \t]*([0-9]+)[ \t]+(.+)$")
            set(pid "${CMAKE_MATCH_1}")
            set(ps_path "${CMAKE_MATCH_2}")
            get_filename_component(name "${ps_path}" NAME)
            if(NOT name STREQUAL "${TCMT_EXE}")
                continue()
            endif()
            resolve_exe_path("${pid}" exe_path)
            if(NOT exe_path)
                continue()
            endif()
            # Compare the directory prefix so a second checkout on this
            # machine is left alone.
            string(FIND "${exe_path}" "${BIN_PREFIX}/" prefix_pos)
            if(prefix_pos EQUAL 0)
                list(APPEND found "${pid}|${exe_path}")
            endif()
        endif()
    endforeach()
    set(${out_var} "${found}" PARENT_SCOPE)
endfunction()

list_build_instances(instances)
if(NOT instances)
    message(STATUS "[tcmt] no running ${TCMT_EXE} in ${BIN_PREFIX}")
    return()
endif()

foreach(entry IN LISTS instances)
    string(REPLACE "|" ";" parts "${entry}")
    list(GET parts 0 pid)
    list(GET parts 1 path)
    message(STATUS "[tcmt] running build instance: PID ${pid}  ${path}")
endforeach()

# 0x0C = QuitRequest, 0x01 = IPC_VERSION, payloadSize = 0.
execute_process(
    COMMAND /bin/sh -c
        "printf '\\014\\001\\000\\000' | nc -U -w 2 ${SOCK_PATH}"
    RESULT_VARIABLE nc_rc
    OUTPUT_QUIET
    ERROR_QUIET
    TIMEOUT 5)
if(nc_rc EQUAL 0)
    message(STATUS "[tcmt] quit request sent over ${SOCK_PATH}")
else()
    message(STATUS "[tcmt] no live IPC socket at ${SOCK_PATH} (exit ${nc_rc})")
endif()

# Cleanup (history flush, helper shutdown) takes a few seconds; only treat
# the instance as stuck after that.
execute_process(COMMAND sleep 5)
list_build_instances(remaining)
if(remaining)
    foreach(entry IN LISTS remaining)
        string(REPLACE "|" ";" parts "${entry}")
        list(GET parts 0 pid)
        list(GET parts 1 path)
        message(STATUS "[tcmt] still running after the quit request: PID ${pid}  ${path}; sending TERM")
        execute_process(COMMAND kill -TERM "${pid}" ERROR_QUIET)
    endforeach()
    execute_process(COMMAND sleep 1)
    list_build_instances(remaining)
    if(remaining)
        foreach(entry IN LISTS remaining)
            string(REPLACE "|" ";" parts "${entry}")
            list(GET parts 0 pid)
            list(GET parts 1 path)
            message(WARNING "[tcmt] PID ${pid} ${path} ignored both the IPC request and TERM")
        endforeach()
    endif()
else()
    message(STATUS "[tcmt] build-tree instance exited")
endif()
