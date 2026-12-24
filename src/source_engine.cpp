#include "source_engine.h"

#include "bsp_world.h"
#include "diag.h"
#include "game.h"
#include "pe_module.h"

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace proxy::engine {
void marker(const char *text); // engine_hooks.cpp
} // namespace proxy::engine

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
    // The path tracer shadows everything. The engine draws each entity's shadow
    // into _rt_Shadows and lays it over the scene as a decal, and reading that
    // texture back from D3D had the render thread wait for the GPU every frame.
    {"r_shadows", 0, false},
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

// ---- brush entities ----

void **vtableOf(void *object) { return *static_cast<void ***>(object); }

void *g_materials = nullptr;
const char *g_brushState = "not installed";
struct {
  std::atomic<uint64_t> taken{0}, takenOther{0}, faded{0}, tinted{0}, offTarget{0}, notBuilt{0};
} g_brushStats;

// Whether the calling thread draws into the back buffer (no render target
// pushed on its context).
bool backBufferView() {
  using GetFn = void *(*)(void *);
  void *context = reinterpret_cast<GetFn>(vtableOf(g_materials)[game::kSlotGetRenderContext])(g_materials);
  if (!context)
    return false;
  const bool backBuffer = !reinterpret_cast<GetFn>(vtableOf(context)[kSlotGetRenderTarget])(context);
  if (game::kRenderContextAddRef) // IRefCounted::Release
    reinterpret_cast<int (*)(void *)>(vtableOf(context)[1])(context);
  return backBuffer;
}

// DrawBrushModelMode_t (public/ivrenderview.h). Not GMod's numbers, whose
// engine has the last two the other way round (engine_nocull.cpp).
enum BrushMode : int { kDrawAll = 0, kOpaqueOnly = 1, kTranslucentOnly = 2 };
using DrawBrushModelFn = void (*)(void *self, void *entity, const uint8_t *model, const float *origin,
                                  const float *angles, bool unused);
using DrawBrushModelExFn = void (*)(void *self, void *entity, const uint8_t *model, const float *origin,
                                    const float *angles, int mode);
using BuildWorldListsFn = void (*)(void *self, void *list, void *info, int forceViewLeaf, const void *visData,
                                   bool shadowDepth, float *reflectionWaterHeight);
// Set before the hooks are in their slots.
DrawBrushModelFn g_drawBrushModel = nullptr;
DrawBrushModelExFn g_drawBrushModelEx = nullptr;
BuildWorldListsFn g_buildWorldLists = nullptr;

bool takeBrush(void *view, void *entity, const uint8_t *model, const float *origin, const float *angles) {
  if (!model || !origin || !angles)
    return false;
  if (reinterpret_cast<float (*)(void *)>(vtableOf(view)[kSlotGetBlend])(view) < 1.0f) {
    ++g_brushStats.faded;
    return false;
  }
  float color[3] = {};
  reinterpret_cast<void (*)(void *, float *)>(vtableOf(view)[kSlotGetColorModulation])(view, color);
  if (color[0] != 1.0f || color[1] != 1.0f || color[2] != 1.0f) {
    ++g_brushStats.tinted;
    return false;
  }
  const bool main = backBufferView();
  int32_t first, count;
  std::memcpy(&first, model + kModelFirstSurface, sizeof(first));
  std::memcpy(&count, model + kModelSurfaceCount, sizeof(count));
  if (!bsp::takeBrushEntity(entity, first, count, origin, angles, main)) {
    ++(main ? g_brushStats.notBuilt : g_brushStats.offTarget);
    return false;
  }
  ++(main ? g_brushStats.taken : g_brushStats.takenOther);
  return true;
}

void drawBrushModel(void *self, void *entity, const uint8_t *model, const float *origin, const float *angles,
                    bool unused) {
  if (takeBrush(self, entity, model, origin, angles))
    g_drawBrushModelEx(self, entity, model, origin, angles, kTranslucentOnly);
  else
    g_drawBrushModel(self, entity, model, origin, angles, unused);
}

void drawBrushModelEx(void *self, void *entity, const uint8_t *model, const float *origin, const float *angles,
                      int mode) {
  if (mode != kTranslucentOnly && takeBrush(self, entity, model, origin, angles)) {
    if (mode != kOpaqueOnly)
      g_drawBrushModelEx(self, entity, model, origin, angles, kTranslucentOnly);
    return;
  }
  g_drawBrushModelEx(self, entity, model, origin, angles, mode);
}

// Ordered with the draws where rendering is queued (bsp::brushViewBegan).
void announceBrushView() {
  char text[48];
  std::snprintf(text, sizeof(text), "openremix:brushes %u", bsp::brushViewBegan());
  engine::marker(text);
}

void buildWorldLists(void *self, void *list, void *info, int forceViewLeaf, const void *visData, bool shadowDepth,
                     float *reflectionWaterHeight) {
  if (!shadowDepth && backBufferView())
    announceBrushView();
  g_buildWorldLists(self, list, info, forceViewLeaf, visData, shadowDepth, reflectionWaterHeight);
}

} // namespace

void installBrushDraws(void *materials, void *renderView) {
  if (!pe::envFlag("BSP_BRUSH_ENTITIES", true)) {
    g_brushState = "off (OPENREMIX_PROXY_BSP_BRUSH_ENTITIES=0)";
    return;
  }
  pe::Module engine;
  void **const vtable = engine.open("engine.dll") ? pe::rttiVtable(engine, ".?AVCVRenderView@@") : nullptr;
  if (!materials || !vtable || vtableOf(renderView) != vtable) {
    g_brushState = "off (IVRenderView is not as expected)";
    return;
  }
  for (unsigned slot : {kSlotDrawBrushModel, kSlotGetBlend, kSlotGetColorModulation, kSlotBuildWorldLists,
                        kSlotDrawBrushModelEx})
    if (!engine.inCode(vtable[slot])) {
      g_brushState = "off (IVRenderView's slots are not the engine's)";
      return;
    }
  g_materials = materials;
  g_drawBrushModel = reinterpret_cast<DrawBrushModelFn>(vtable[kSlotDrawBrushModel]);
  g_drawBrushModelEx = reinterpret_cast<DrawBrushModelExFn>(vtable[kSlotDrawBrushModelEx]);
  g_buildWorldLists = reinterpret_cast<BuildWorldListsFn>(vtable[kSlotBuildWorldLists]);
  // The views first: without them, an entity the engine stopped drawing would
  // never be hidden.
  const bool hooked =
      pe::swapSlot(&vtable[kSlotBuildWorldLists], reinterpret_cast<void *>(&buildWorldLists)) &&
      pe::swapSlot(&vtable[kSlotDrawBrushModel], reinterpret_cast<void *>(&drawBrushModel)) &&
      pe::swapSlot(&vtable[kSlotDrawBrushModelEx], reinterpret_cast<void *>(&drawBrushModelEx));
  g_brushState = hooked ? "ok" : "hook failed";
}

float projectedLightScale() {
  static void *const config = pe::createInterface("materialsystem.dll", game::kHardwareConfigInterface);
  if (!config)
    return 0.25f;
  return reinterpret_cast<bool (*)(void *)>(vtableOf(config)[kSlotGetHDREnabled])(config) ? 0.25f : 2.0f;
}

void dumpStatistics(FILE *out) {
  std::fprintf(out,
               "== Source engine: brush entity draws %s: taken %llu (other views %llu) | left: faded %llu, tinted %llu, "
               "not built %llu, other views %llu | projected light scale %.2f\n",
               g_brushState, (unsigned long long)g_brushStats.taken.exchange(0),
               (unsigned long long)g_brushStats.takenOther.exchange(0),
               (unsigned long long)g_brushStats.faded.exchange(0), (unsigned long long)g_brushStats.tinted.exchange(0),
               (unsigned long long)g_brushStats.notBuilt.exchange(0),
               (unsigned long long)g_brushStats.offTarget.exchange(0), projectedLightScale());
}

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
