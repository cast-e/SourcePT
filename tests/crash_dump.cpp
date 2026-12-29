// A child process installs the diagnostics and crashes for real; the parent
// reads the dump it left.
#include "diag.h"
#include "d3d_hooks.h"
#include "dump_memory.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace proxy::d3d { // diag.cpp's; not reached here
void *patchModuleImport(HMODULE, const char *, const char *, void *) { return nullptr; }
}

namespace {
void require(bool condition, const char *message) {
  if (!condition) throw std::runtime_error(message);
}
// Encoded: decoded only into the heap, so that no stack or module holds it.
std::string encoded(const char *text) {
  std::string out(text);
  for (char &c : out) c ^= 0x55;
  return out;
}
struct Node {
  char pad[1200]; // the next pointer lies in the chunk after the node's first
  void *next;
  void *inaccessible;
};

[[noreturn]] void crash(int kind) {
  proxy::diag::install(GetModuleHandleW(nullptr));
  proxy::diag::reinstall();
  const std::string code = encoded("models/four_steps_away.mdl");
  auto *text = static_cast<char *>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  for (size_t i = 0; i < code.size(); ++i) text[i] = code[i] ^ 0x55;
  void *hidden = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_NOACCESS);
  void *next = text;
  for (int i = 0; i < 3; ++i) {
    auto *node = static_cast<Node *>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    node->next = next;
    node->inaccessible = hidden;
    next = node;
  }
  // A graph far over the limit, reached from the stack too.
  constexpr size_t kMany = 1 << 20;
  auto **many = static_cast<void **>(VirtualAlloc(nullptr, kMany * 64, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
  for (size_t i = 0; i < kMany * 64 / sizeof(void *); ++i)
    many[i] = reinterpret_cast<char *>(many) + (i * 7919 * 64) % (kMany * 64);
  void *volatile onStack[] = {next, many, hidden};
  if (kind) // as the crash in vphysics: a bad pointer, the object in a register
    asm volatile("mov (%0), %%al" : : "r"(uintptr_t(0x13)), "c"(onStack[0]) : "eax");
  RaiseException(EXCEPTION_ACCESS_VIOLATION, EXCEPTION_NONCONTINUABLE, 0, nullptr);
  ExitProcess(99);
}

void check(const std::filesystem::path &self, int kind) {
  const auto path = self.parent_path() / "shaderapi_proxy_crash.dmp";
  std::filesystem::remove(path);
  std::wstring command = L"\"" + self.wstring() + L"\" " + std::to_wstring(kind);
  STARTUPINFOW start = {};
  start.cb = sizeof(start);
  PROCESS_INFORMATION process = {};
  require(CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &start, &process),
          "The child starts");
  const DWORD waited = WaitForSingleObject(process.hProcess, 25000);
  DWORD code = 0;
  GetExitCodeProcess(process.hProcess, &code);
  if (waited != WAIT_OBJECT_0) TerminateProcess(process.hProcess, 98);
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  require(waited == WAIT_OBJECT_0 && code == EXCEPTION_ACCESS_VIOLATION, "The child ends with its own exception");

  std::ifstream file(path, std::ios::binary);
  const std::vector<char> dump{std::istreambuf_iterator<char>(file), {}};
  require(dump.size() > sizeof(MINIDUMP_HEADER) && !std::memcmp(dump.data(), "MDMP", 4), "A dump is written");
  auto stream = [&](ULONG type) {
    PMINIDUMP_DIRECTORY directory = nullptr;
    PVOID data = nullptr;
    ULONG size = 0;
    return MiniDumpReadDumpStream(const_cast<char *>(dump.data()), type, &directory, &data, &size) ? data : nullptr;
  };
  require(stream(ExceptionStream) != nullptr, "The dump has the exception");
  const auto *list = static_cast<MINIDUMP_MEMORY_LIST *>(stream(MemoryListStream));
  require(list != nullptr, "The dump has memory");
  size_t total = 0;
  bool found = false;
  const std::string text = "models/four_steps_away.mdl";
  for (ULONG i = 0; i < list->NumberOfMemoryRanges; ++i) {
    MINIDUMP_MEMORY_DESCRIPTOR range;
    std::memcpy(&range, &list->MemoryRanges[i], sizeof(range));
    require(size_t(range.Memory.Rva) + range.Memory.DataSize <= dump.size(), "Ranges lie within the file");
    total += range.Memory.DataSize;
    const char *data = dump.data() + range.Memory.Rva; // neighbours are merged: anywhere in the range
    found |= std::search(data, data + range.Memory.DataSize, text.begin(), text.end()) != data + range.Memory.DataSize;
  }
  std::printf("kind %d: %zu KB file, %lu ranges, %zu KB of memory\n", kind, dump.size() >> 10,
              static_cast<unsigned long>(list->NumberOfMemoryRanges), total >> 10);
  require(found, "The text four pointers away is in the dump");
  require(total > (2u << 20), "The graph is followed");
  require(dump.size() < proxy::diag::kDumpMemoryLimit + (2u << 20), "The dump stays within its limit");
  file.close();
  std::filesystem::remove(path);
  std::filesystem::remove(self.parent_path() / "shaderapi_proxy_diag.log");
}
}

int main(int argc, char **argv) try {
  if (argc == 2) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    crash(argv[1][0] - '0');
  }
  wchar_t self[MAX_PATH];
  GetModuleFileNameW(nullptr, self, MAX_PATH);
  check(self, 0);
  check(self, 1);
} catch (const std::exception &error) {
  std::fprintf(stderr, "%s\n", error.what());
  return 1;
}
