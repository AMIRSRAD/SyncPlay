#pragma once
// Prints where a test crashed. No debugger needed.
#include <windows.h>
#include <dbghelp.h>
#include <cstdio>
#pragma comment(lib, "dbghelp.lib")

inline LONG WINAPI printCrash(EXCEPTION_POINTERS* e) {
    const HANDLE p = GetCurrentProcess();
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME);
    SymInitialize(p, nullptr, TRUE);
    printf("CRASH %08lx\n", e->ExceptionRecord->ExceptionCode);
    CONTEXT c = *e->ContextRecord;
    STACKFRAME64 f{};
    f.AddrPC = {c.Rip, 0, AddrModeFlat}; f.AddrFrame = {c.Rbp, 0, AddrModeFlat}; f.AddrStack = {c.Rsp, 0, AddrModeFlat};
    for (int i = 0; i < 30 && StackWalk64(IMAGE_FILE_MACHINE_AMD64, p, GetCurrentThread(), &f, &c, nullptr,
                                         SymFunctionTableAccess64, SymGetModuleBase64, nullptr); ++i) {
        alignas(SYMBOL_INFO) char b[sizeof(SYMBOL_INFO) + 512]{};
        auto* s = reinterpret_cast<SYMBOL_INFO*>(b);
        s->SizeOfStruct = sizeof(SYMBOL_INFO); s->MaxNameLen = 500;
        DWORD64 off = 0; DWORD col = 0;
        IMAGEHLP_LINE64 l{sizeof l};
        IMAGEHLP_MODULE64 m{sizeof m};
        SymGetModuleInfo64(p, f.AddrPC.Offset, &m);
        printf("  %s!%s", m.ModuleName, SymFromAddr(p, f.AddrPC.Offset, &off, s) ? s->Name : "?");
        if (SymGetLineFromAddr64(p, f.AddrPC.Offset, &col, &l)) printf("  %s:%lu", l.FileName, l.LineNumber);
        printf("\n");
    }
    fflush(stdout);
    TerminateProcess(p, 3);
    return EXCEPTION_EXECUTE_HANDLER;
}
