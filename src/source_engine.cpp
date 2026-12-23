#include "source_engine.h"

#include "diag.h"
#include "pe_module.h"

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace proxy::source_engine {
namespace {

constexpr unsigned kSlotClientCmdUnrestricted = 106; // IVEngineClient

struct Setting {
  const char *name;
  int value;
  bool culling;
};
// None of them is saved in the player's config (no FCVAR_ARCHIVE).
constexpr Setting kSettings[] = {
    // Entities are collected from the leaves the world walk lists, then tested
    // against the area portals' frustums and the occluders.
    {"r_frustumcullworld", 0, true},
    {"r_portalsopenall", 1, true},
    {"r_PortalTestEnts", 0, true},
    {"r_occlusion", 0, true},
    // Projected textures are path traced (engine_lights, which the client still
    // updates): without the engine's additive passes over what they light, and
    // without the depth maps drawn from them.
    {"r_flashlightrender", 0, false},
    {"r_flashlightdepthtexture", 0, false},
};

bool cullingOff() {
  static const bool off = pe::envFlag("ENGINE_NOCULL", true);
  return off;
}

bool cullBox(void *, const void *, const void *) { return false; }

// ConCommandBase on x64: vtable, next, registered, name, help, flags.
constexpr size_t kVarName = 0x18, kVarFlags = 0x28;
constexpr int32_t kDevelopmentOnly = 1 << 1, kCheat = 1 << 14;

// Lets the console set a variable without sv_cheats. False: no such variable,
// or not laid out as expected.
bool unlock(void *cvars, const char *name) {
  using FindVarFn = void *(*)(void *, const char *);
  auto *var = static_cast<uint8_t *>(
      reinterpret_cast<FindVarFn>((*static_cast<void ***>(cvars))[kSlotFindVar])(cvars, name));
  if (!var)
    return false;
  const char *own;
  std::memcpy(&own, var + kVarName, sizeof(own));
  if (!own || _stricmp(own, name) != 0)
    return false;
  int32_t flags;
  std::memcpy(&flags, var + kVarFlags, sizeof(flags));
  flags &= ~(kDevelopmentOnly | kCheat);
  std::memcpy(var + kVarFlags, &flags, sizeof(flags));
  return true;
}

} // namespace

void installCulling(void *engineClient) {
  if (!engineClient || !cullingOff())
    return;
  pe::Module engine;
  void **const vtable = engine.open("engine.dll") ? pe::rttiVtable(engine, ".?AVCEngineClient@@") : nullptr;
  if (!vtable || *static_cast<void ***>(engineClient) != vtable || !engine.inCode(vtable[kSlotCullBox])) {
    diag::stage("source engine: IVEngineClient is not as expected; view culling left on");
    return;
  }
  const bool hooked = pe::swapSlot(&vtable[kSlotCullBox], reinterpret_cast<void *>(&cullBox)) != nullptr;
  diag::stage("source engine: entity view culling %s", hooked ? "off" : "left on (hook failed)");
}

void applySettings(void *engineClient) {
  static bool done = false;
  if (done || !engineClient)
    return;
  done = true;
  void *cvars = pe::createInterface("vstdlib.dll", "VEngineCvar004");
  if (!cvars) {
    diag::stage("source engine: no VEngineCvar004; settings not applied");
    return;
  }
  using ClientCmdFn = void (*)(void *, const char *);
  const auto command = reinterpret_cast<ClientCmdFn>((*static_cast<void ***>(engineClient))[kSlotClientCmdUnrestricted]);
  for (const Setting &setting : kSettings) {
    if (setting.culling && !cullingOff())
      continue;
    if (!unlock(cvars, setting.name)) {
      diag::stage("source engine: %s not found", setting.name);
      continue;
    }
    char text[64];
    std::snprintf(text, sizeof(text), "%s %d\n", setting.name, setting.value);
    command(engineClient, text);
  }
  diag::stage("source engine: scene settings applied");
}

} // namespace proxy::source_engine
