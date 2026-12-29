#include "dump_memory.h"

#include <algorithm>
#include <cstdint>
#include <initializer_list>

namespace proxy::diag {
namespace {

// The heap is gathered in chunks, breadth first from each root: the registers,
// then the pointers on the stack from its top. A crash in an engine's code
// needs a few steps: register -> physics object -> its entity -> its model's
// name. Every root has its own share of the limit, and every chunk may add
// only so many, so that one that leads to a large table does not take the room
// of the others; what the shares left unfollowed comes last. Text that a
// gathered chunk points to (names, paths) is kept apart, in small pieces.
constexpr size_t kChunk = 1024;
constexpr size_t kText = 128;
constexpr size_t kTexts = 8192;
constexpr size_t kChunks = (kDumpMemoryLimit - kTexts * kText) / kChunk;
constexpr size_t kRegisterChunks = kChunks * 4 / 10; // shared evenly
constexpr size_t kStackChunks = kChunks * 4 / 10;    // kPerRoot at a time
constexpr size_t kPerRoot = 64;
constexpr size_t kPerChunk = 64;         // chunks one chunk's pointers may add
constexpr size_t kStackBytes = 64 << 10; // of the faulting thread, from its top
constexpr size_t kSlots = 32768;         // of the hash set, a power of two
static_assert(kSlots >= 2 * (kChunks + kTexts)); // roots come on top: insert() stops short of full

// Static: the handler may run with a broken heap or little stack left.
struct Range {
  uintptr_t base;
  size_t size;
};
uintptr_t g_chunks[kChunks]; // in the order found
uintptr_t g_texts[kTexts];
Range g_ranges[kChunks + kTexts];
bool g_followed[kChunks];
uintptr_t g_seen[kSlots]; // chunks; texts with the lowest bit set, roots with the next
size_t g_seenCount;
uintptr_t g_words[kChunk / sizeof(uintptr_t)];
uintptr_t g_stackWords[kStackBytes / sizeof(uintptr_t)];
size_t g_count, g_textCount, g_rangeCount, g_nextRange;
uintptr_t g_stackLow, g_stackHigh;
MEMORY_BASIC_INFORMATION g_region; // the last one asked for

// Data that can be read, other than a module's (a debugger has the file) and
// the faulting thread's stack (in the dump already).
bool wanted(uintptr_t address) {
  if (address < 0x10000 || (address >= g_stackLow && address < g_stackHigh))
    return false;
  const auto base = reinterpret_cast<uintptr_t>(g_region.BaseAddress);
  if (address < base || address - base >= g_region.RegionSize)
    if (!VirtualQuery(reinterpret_cast<void *>(address), &g_region, sizeof(g_region))) {
      g_region = {};
      return false;
    }
  return g_region.State == MEM_COMMIT && g_region.Type != MEM_IMAGE &&
         !(g_region.Protect & (PAGE_NOACCESS | PAGE_GUARD | PAGE_NOCACHE | PAGE_WRITECOMBINE | PAGE_EXECUTE));
}

// False when the key was in the set, or the set is full.
bool insert(uintptr_t key) {
  if (g_seenCount >= kSlots * 3 / 4)
    return false;
  size_t slot = size_t((uint64_t(key) * 0x9E3779B97F4A7C15ull) >> 40) & (kSlots - 1);
  for (; g_seen[slot]; slot = (slot + 1) & (kSlots - 1))
    if (g_seen[slot] == key)
      return false;
  g_seen[slot] = key;
  ++g_seenCount;
  return true;
}

void addChunk(uintptr_t address, size_t limit) {
  const uintptr_t chunk = address & ~uintptr_t(kChunk - 1); // within the page
  if (g_count < limit && wanted(address) && insert(chunk))
    g_chunks[g_count++] = chunk;
}

// Text of six characters or more.
bool isText(uintptr_t address) {
  char text[6];
  SIZE_T got = 0;
  if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(address), text, sizeof(text), &got))
    return false;
  for (const char c : text)
    if (c < 0x20 || c > 0x7e)
      return false;
  return true;
}

// What a pointer leads to: text, or its chunk and the one after.
void follow(uintptr_t pointer, size_t limit) {
  if (!wanted(pointer))
    return;
  if (g_textCount < kTexts && isText(pointer)) {
    const uintptr_t piece = pointer & ~uintptr_t(kText - 1);
    for (const uintptr_t at : {piece, piece + kText})
      if (g_textCount < kTexts && wanted(at) && insert(at | 1))
        g_texts[g_textCount++] = at;
    return;
  }
  addChunk(pointer, limit);
  if (pointer <= UINTPTR_MAX - kChunk)
    addChunk(pointer + kChunk, limit);
}

// What the words of a chunk's worth of memory lead to. Text is looked for past
// the limit too.
void followWords(uintptr_t from, size_t limit) {
  SIZE_T got = 0;
  if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(from), g_words, kChunk, &got))
    return;
  limit = std::min(limit, g_count + kPerChunk);
  for (size_t i = 0; i < got / sizeof(uintptr_t); ++i)
    follow(g_words[i], limit);
}

void addRoot(uintptr_t pointer, size_t limit) {
  const uintptr_t chunk = pointer & ~uintptr_t(kChunk - 1);
  if (!wanted(pointer) || !insert(chunk | 2))
    return;
  size_t next = g_count;
  follow(pointer, limit);
  // Its own words even when an earlier root led to it: that one's share may
  // have ended before them.
  for (const uintptr_t at : {chunk, chunk + kChunk})
    if (wanted(at))
      followWords(at, limit);
  for (; next < g_count && g_count < limit; ++next) {
    g_followed[next] = true;
    followWords(g_chunks[next], limit);
  }
}

void gather(const CONTEXT &c) {
  g_count = g_textCount = g_rangeCount = g_nextRange = g_seenCount = 0;
  g_region = {};
  std::fill(g_seen, g_seen + kSlots, 0);
  std::fill(g_followed, g_followed + kChunks, false);
#ifdef _WIN64
  const uintptr_t registers[] = {c.Rcx, c.Rdx, c.Rax, c.Rbx, c.Rsi, c.Rdi, c.Rbp, c.R8,
                                 c.R9,  c.R10, c.R11, c.R12, c.R13, c.R14, c.R15};
  const uintptr_t top = c.Rsp;
#else
  const uintptr_t registers[] = {c.Ecx, c.Edx, c.Eax, c.Ebx, c.Esi, c.Edi, c.Ebp};
  const uintptr_t top = c.Esp;
#endif
  g_stackHigh = reinterpret_cast<uintptr_t>(reinterpret_cast<NT_TIB *>(NtCurrentTeb())->StackBase);
  g_stackLow = top < g_stackHigh ? top : g_stackHigh;

  size_t left = 0;
  for (const uintptr_t value : registers)
    left += wanted(value);
  for (const uintptr_t value : registers)
    if (wanted(value))
      addRoot(value, g_count + (kRegisterChunks - g_count) / left--);

  const uintptr_t words = g_stackLow & ~uintptr_t(sizeof(uintptr_t) - 1);
  SIZE_T got = 0;
  if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(words), g_stackWords,
                         std::min<size_t>(kStackBytes, g_stackHigh - words), &got))
    got = 0;
  const size_t stackEnd = g_count + kStackChunks;
  for (size_t i = 0; i < got / sizeof(uintptr_t); ++i)
    addRoot(g_stackWords[i], std::min(stackEnd, g_count + kPerRoot));

  for (size_t i = 0; i < g_count; ++i)
    if (!g_followed[i])
      followWords(g_chunks[i], kChunks);

  for (size_t i = 0; i < g_count; ++i)
    g_ranges[g_rangeCount++] = {g_chunks[i], kChunk};
  for (size_t i = 0; i < g_textCount; ++i)
    if (std::find(g_chunks, g_chunks + g_count, g_texts[i] & ~uintptr_t(kChunk - 1)) == g_chunks + g_count)
      g_ranges[g_rangeCount++] = {g_texts[i], kText};
  std::sort(g_ranges, g_ranges + g_rangeCount, [](const Range &a, const Range &b) { return a.base < b.base; });
  size_t merged = 0;
  for (size_t i = 0; i < g_rangeCount; ++i) {
    if (merged && g_ranges[merged - 1].base + g_ranges[merged - 1].size == g_ranges[i].base)
      g_ranges[merged - 1].size += g_ranges[i].size;
    else
      g_ranges[merged++] = g_ranges[i];
  }
  g_rangeCount = merged;
}

BOOL CALLBACK callback(PVOID, const PMINIDUMP_CALLBACK_INPUT in, PMINIDUMP_CALLBACK_OUTPUT out) {
  switch (in->CallbackType) {
  case ModuleCallback:
  case ThreadCallback:
  case ThreadExCallback:
  case IncludeThreadCallback:
  case IncludeModuleCallback:
    return TRUE; // as the dump's type has them
  case MemoryCallback: // asked again until it answers with no size
    if (g_nextRange >= g_rangeCount)
      return FALSE;
    out->MemoryBase = g_ranges[g_nextRange].base;
    out->MemorySize = ULONG(g_ranges[g_nextRange].size);
    ++g_nextRange;
    return TRUE;
  case ReadMemoryFailureCallback:
    out->Status = S_OK; // go on without it
    return TRUE;
  default:
    return FALSE;
  }
}

} // namespace

bool writeCrashDump(MiniDumpWriteDumpFn write, HANDLE file, EXCEPTION_POINTERS *info) {
  MINIDUMP_EXCEPTION_INFORMATION exception = {GetCurrentThreadId(), info, FALSE};
  const auto type = MINIDUMP_TYPE(MiniDumpNormal | MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules);
  gather(*info->ContextRecord);
  MINIDUMP_CALLBACK_INFORMATION more = {&callback, nullptr};
  if (write(GetCurrentProcess(), GetCurrentProcessId(), file, type, &exception, nullptr, &more))
    return true;
  SetFilePointer(file, 0, nullptr, FILE_BEGIN);
  SetEndOfFile(file);
  return write(GetCurrentProcess(), GetCurrentProcessId(), file, type, &exception, nullptr, nullptr) != FALSE;
}

} // namespace proxy::diag
