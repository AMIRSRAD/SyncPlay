#include "CrashDump.h"

#include <windows.h>
#include <dbghelp.h>

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <string>
#include <vector>

#pragma comment(lib, "dbghelp.lib")

// While writing the process is already broken: static buffers and plain Win32 only.
namespace {
wchar_t g_folder[MAX_PATH]{};
std::atomic<bool> g_writing{false};

LONG WINAPI writeDump(EXCEPTION_POINTERS* info) {
    if (g_writing.exchange(true))
        return EXCEPTION_EXECUTE_HANDLER;
    SYSTEMTIME t{};
    GetLocalTime(&t);
    static wchar_t path[MAX_PATH + 64];
    _snwprintf_s(path, _TRUNCATE, L"%s\\crash-%04u%02u%02u-%02u%02u%02u.dmp", g_folder, t.wYear, t.wMonth, t.wDay,
                 t.wHour, t.wMinute, t.wSecond);
    const HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return EXCEPTION_CONTINUE_SEARCH;
    MINIDUMP_EXCEPTION_INFORMATION e{GetCurrentThreadId(), info, FALSE};
    MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file,
                      MINIDUMP_TYPE(MiniDumpNormal | MiniDumpWithDataSegs | MiniDumpWithHandleData | MiniDumpWithThreadInfo),
                      info ? &e : nullptr, nullptr, nullptr);
    CloseHandle(file);
    return EXCEPTION_EXECUTE_HANDLER;
}

// For the ways to die that raise no Windows exception.
[[noreturn]] void dumpHere() {
    CONTEXT c{};
    RtlCaptureContext(&c);
    EXCEPTION_RECORD r{};
    r.ExceptionCode = STATUS_FATAL_APP_EXIT;
#ifdef _M_X64
    r.ExceptionAddress = reinterpret_cast<void*>(c.Rip);
#endif
    EXCEPTION_POINTERS p{&r, &c};
    writeDump(&p);
    TerminateProcess(GetCurrentProcess(), STATUS_FATAL_APP_EXIT);
    for (;;) {}
}

void keepNewest(size_t count) {
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW f{};
    const std::wstring dir = std::wstring(g_folder) + L"\\";
    const HANDLE h = FindFirstFileW((dir + L"crash-*.dmp").c_str(), &f);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do
        names.emplace_back(f.cFileName);
    while (FindNextFileW(h, &f));
    FindClose(h);
    std::sort(names.begin(), names.end());
    for (size_t i = 0; i + count < names.size(); ++i)
        DeleteFileW((dir + names[i]).c_str());
}
} // namespace

void installCrashDumps(const wchar_t* folder) {
    wcsncpy_s(g_folder, folder, _TRUNCATE);
    keepNewest(5);
    SetUnhandledExceptionFilter(writeDump);
    std::set_terminate([] { dumpHere(); });
    std::signal(SIGABRT, [](int) { dumpHere(); });
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    _set_purecall_handler([] { dumpHere(); });
    _set_invalid_parameter_handler([](const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) { dumpHere(); });
}
