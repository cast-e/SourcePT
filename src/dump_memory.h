#pragma once
#include <windows.h>

#include <dbghelp.h>

namespace proxy::diag {

using MiniDumpWriteDumpFn = BOOL(WINAPI *)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                           PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);

// Writes a minidump of the calling thread's exception to `file`: every
// thread's stack, and the memory the crash was working on, found by following
// pointers from the registers and the faulting thread's stack (at most
// kDumpMemoryLimit of it). Without that memory when the writer refuses it.
// For exception handlers: allocates nothing. One call at a time.
constexpr size_t kDumpMemoryLimit = 6 << 20;
bool writeCrashDump(MiniDumpWriteDumpFn write, HANDLE file, EXCEPTION_POINTERS *info);

} // namespace proxy::diag
