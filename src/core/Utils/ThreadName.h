#pragma once

// Thread names show up in profilers (samply, Instruments), lldb's thread list
// and `sample`. Without them every worker is just "unnamed thread".
//
// Only builds that are actually profiled carry the names: the CMake and
// MSBuild configurations define TCMT_THREAD_NAMES for Debug, and a release
// build turns the whole call into a no-op without embedding the string.
#if defined(TCMT_THREAD_NAMES)
#if defined(_WIN32)
#include <windows.h>
#include <processthreadsapi.h>
#elif defined(__APPLE__)
#include <pthread.h>
#else
#include <sys/prctl.h>
#endif
#endif

namespace tcmt {

inline void SetCurrentThreadName(const char* name) {
#if !defined(TCMT_THREAD_NAMES)
    (void)name;
#else
    if (name == nullptr || *name == '\0') return;
#if defined(_WIN32)
    // SetThreadDescription takes UTF-16; names here are ASCII.
    wchar_t wide[64];
    int i = 0;
    for (; name[i] != '\0' && i < 63; ++i) wide[i] = static_cast<wchar_t>(name[i]);
    wide[i] = L'\0';
    SetThreadDescription(GetCurrentThread(), wide);
#elif defined(__APPLE__)
    pthread_setname_np(name);
#else
    prctl(PR_SET_NAME, name, 0, 0, 0);
#endif
#endif
}

} // namespace tcmt
