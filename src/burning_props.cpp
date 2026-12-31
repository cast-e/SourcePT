#include "burning_props.h"
#include "diag.h"
#include "pe_module.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

namespace proxy::burning_props {
namespace {

// Vtable slots (Source SDK 2013's interfaces).
constexpr unsigned kGetAllClasses = 8;                         // IBaseClientDLL
constexpr unsigned kGetClientEntity = 3, kHighestIndex = 6;    // IClientEntityList
constexpr unsigned kGetRefHandle = 2, kGetCollideable = 3;     // IHandleEntity, IClientUnknown
constexpr unsigned kGetAbsOrigin = 9, kGetAbsAngles = 10;      // IClientEntity (its Release is IClientNetworkable's)
constexpr unsigned kObbMins = 3, kObbMaxs = 4;                 // ICollideable
constexpr int kMostEntities = 8192;                            // GMod's networked ones (MAX_EDICT_BITS 13)

pe::Module g_client;
void *g_list = nullptr;
void **g_flameVtable = nullptr;
int g_attached = -1; // m_hEntAttached's offset
bool g_on = false;
const char *g_status = "not looked for";
std::atomic<uint32_t> g_found{0}, g_refused{0};

template <typename T> T read(const void *p, size_t offset) {
  T value;
  std::memcpy(&value, static_cast<const uint8_t *>(p) + offset, sizeof(T));
  return value;
}

// A virtual function of an object, if it is client.dll's.
template <typename Fn> Fn method(void *object, unsigned slot) {
  void *const fn = object ? (*static_cast<void ***>(object))[slot] : nullptr;
  return g_client.inCode(fn) ? reinterpret_cast<Fn>(fn) : nullptr;
}

// As pe::findNetProp, in the 64-bit layout: RecvTable {props, count +8};
// RecvProp (0x60 bytes) {name, .., data table +0x40, offset +0x48, ..}.
int findNetProp(const uint8_t *table, const char *name, int base = 0, int depth = 0) {
  if (!table || !g_client.holds(table) || depth > 16)
    return -1;
  const auto *props = read<const uint8_t *>(table, 0);
  const int count = read<int>(table, 8);
  if (!props || count <= 0 || count > 4096 || !g_client.holds(props) || !g_client.holds(props + size_t(count) * 0x60 - 1))
    return -1;
  for (int i = 0; i < count; ++i) {
    const uint8_t *prop = props + size_t(i) * 0x60;
    const char *propName = read<const char *>(prop, 0);
    const int offset = read<int>(prop, 0x48);
    if (propName && g_client.holds(propName) && std::strcmp(propName, name) == 0)
      return base + offset;
    if (const int found = findNetProp(read<const uint8_t *>(prop, 0x40), name, base + offset, depth + 1); found >= 0)
      return found;
  }
  return -1;
}

const char *install() {
  if (!pe::envFlag("BURNING_PROPS", true))
    return "off (OPENREMIX_PROXY_BURNING_PROPS=0)";
  if (!g_client.open("client.dll"))
    return "client.dll not readable";
  g_list = pe::createInterface("client.dll", "VClientEntityList003");
  void *const client = pe::createInterface("client.dll", "VClient017");
  if (!g_list || !client)
    return "no interface";
  g_flameVtable = pe::rttiVtable(g_client, ".?AVC_EntityFlame@@");
  if (!g_flameVtable)
    return "C_EntityFlame not found";
  using GetAllClasses = const uint8_t *(*)(void *);
  const auto classes = method<GetAllClasses>(client, kGetAllClasses);
  // "mov rax,[head]; ret", and nothing else.
  if (!classes || !pe::bytesAt(g_client, reinterpret_cast<uintptr_t>(classes) - g_client.base, "48 8B 05 ? ? ? ? C3"))
    return "GetAllClasses not as expected";
  if (!method<void *>(g_list, kGetClientEntity) || !method<void *>(g_list, kHighestIndex))
    return "entity list not as expected";
  // ClientClass {create, create event, network name +0x10, table +0x18, next +0x20}.
  int seen = 0;
  for (const uint8_t *c = classes(client); c && g_client.holds(c) && seen < 4096; c = read<const uint8_t *>(c, 0x20), ++seen) {
    const char *name = read<const char *>(c, 0x10);
    if (name && g_client.holds(name) && std::strcmp(name, "CEntityFlame") == 0)
      g_attached = findNetProp(read<const uint8_t *>(c, 0x18), "m_hEntAttached");
  }
  if (g_attached <= 0 || g_attached > 0x4000 || g_attached % 4)
    return "m_hEntAttached not found";
  g_on = true;
  return "ok";
}

bool place(void *entity, Prop &out) {
  using Get = const float *(*)(void *);
  using GetObject = void *(*)(void *);
  const auto origin = method<Get>(entity, kGetAbsOrigin), angles = method<Get>(entity, kGetAbsAngles);
  const auto collideable = method<GetObject>(entity, kGetCollideable);
  if (!origin || !angles || !collideable)
    return false;
  float at[3], turn[3], low[3], high[3];
  std::memcpy(at, origin(entity), 12);
  std::memcpy(turn, angles(entity), 12);
  void *const box = collideable(entity);
  const auto mins = method<Get>(box, kObbMins), maxs = method<Get>(box, kObbMaxs);
  if (!mins || !maxs)
    return false;
  std::memcpy(low, mins(box), 12);
  std::memcpy(high, maxs(box), 12);
  for (int a = 0; a < 3; ++a)
    if (!(std::fabs(at[a]) < 1e5f) || !(std::fabs(turn[a]) < 1e5f) || !(low[a] >= -4096 && high[a] <= 4096 && low[a] <= high[a]))
      return false;
  // Source's AngleMatrix: columns forward, left, up.
  constexpr float kRadians = 3.14159265f / 180;
  const float sp = std::sin(turn[0] * kRadians), cp = std::cos(turn[0] * kRadians), sy = std::sin(turn[1] * kRadians),
              cy = std::cos(turn[1] * kRadians), sr = std::sin(turn[2] * kRadians), cr = std::cos(turn[2] * kRadians);
  const float m[3][3] = {{cp * cy, sr * sp * cy - cr * sy, cr * sp * cy + sr * sy},
                         {cp * sy, sr * sp * sy + cr * cy, cr * sp * sy - sr * cy},
                         {-sp, sr * cp, cr * cp}};
  for (int r = 0; r < 3; ++r) {
    out.centre[r] = at[r], out.half[r] = 0;
    for (int c = 0; c < 3; ++c) {
      out.centre[r] += m[r][c] * (low[c] + high[c]) * .5f;
      out.half[r] += std::fabs(m[r][c]) * (high[c] - low[c]) * .5f;
    }
  }
  return true;
}

} // namespace

void sample(std::vector<Prop> &out) {
  static const bool installed = [] {
    g_status = install();
    diag::stage("burning props: %s", g_status);
    return true;
  }();
  (void)installed;
  if (!g_on)
    return;
  using GetEntity = void *(*)(void *, int);
  using Highest = int (*)(void *);
  void **const slots = *static_cast<void ***>(g_list);
  const auto entity = reinterpret_cast<GetEntity>(slots[kGetClientEntity]);
  const int last = std::min(reinterpret_cast<Highest>(slots[kHighestIndex])(g_list), kMostEntities - 1);
  for (int i = 1; i <= last; ++i) {
    void *const flame = entity(g_list, i);
    if (!flame || *static_cast<void ***>(flame) != g_flameVtable)
      continue;
    // The handle: the entity's index, and which of those that were ever there.
    const auto handle = read<uint32_t>(flame, size_t(g_attached));
    void *const burning = handle != ~0u ? entity(g_list, int(handle % kMostEntities)) : nullptr;
    using GetHandle = const uint32_t *(*)(void *);
    const auto own = method<GetHandle>(burning, kGetRefHandle);
    if (!own || *own(burning) != handle)
      continue; // gone
    Prop p;
    p.id = handle;
    if (!place(burning, p)) {
      ++g_refused;
      continue;
    }
    // (Set alight again before the last flame went out: one prop.)
    if (std::none_of(out.begin(), out.end(), [&](const Prop &q) { return q.id == p.id; }))
      out.push_back(p);
  }
  g_found = uint32_t(out.size());
}

void dumpStatistics(FILE *out) {
  std::fprintf(out, "burning props: %s, %u now, %u not as expected\n", g_status, g_found.load(), g_refused.load());
}

} // namespace proxy::burning_props
