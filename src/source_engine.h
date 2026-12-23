#pragma once

#include <cstddef>
#include <cstdio>

// The source-built engine's own engine side (PROXY_GAME_SOURCE_ENGINE), beside
// engine_hooks and engine_lights: what it must not leave out of a path traced
// scene. Slots checked by name in tools/source_engine_check.cpp.
namespace proxy::source_engine {

constexpr unsigned kSlotCullBox = 33; // IVEngineClient (VEngineClient013)
constexpr unsigned kSlotFindVar = 12; // ICvar (VEngineCvar004)
// IVRenderView (VEngineRenderView014)
constexpr unsigned kSlotDrawBrushModel = 0, kSlotGetBlend = 5, kSlotGetColorModulation = 7, kSlotBuildWorldLists = 12,
                   kSlotDrawBrushModelEx = 51;
constexpr unsigned kSlotGetRenderTarget = 7; // IMatRenderContext
constexpr unsigned kSlotGetHDREnabled = 69;  // IMaterialSystemHardwareConfig (012)
// model_t: brush.firstmodelsurface and brush.nummodelsurfaces.
constexpr size_t kModelFirstSurface = 0x50, kModelSurfaceCount = 0x54;

// IVEngineClient::CullBox answers "in view": the client asks it for every
// entity, and one outside the camera's view was missing from reflections,
// shadows and, for brush entities, the scene (bsp_world's
// placeBrushEntities hides what the engine stopped drawing).
// OPENREMIX_PROXY_ENGINE_NOCULL=0 leaves the engine's culling, here and in
// applySettings.
void installCulling(void *engineClient);

// Before the world is drawn, on the main thread (Present is another one's with
// mat_queue_mode 2): the first time, sets the console variables the scene
// needs (source_engine.cpp lists them). The configs have been run by then.
void applySettings(void *engineClient);

// Brush entities (func_door, func_brush, ...) drawn from the BSP world, as
// engine_nocull.cpp does in GMod: in a view of the back buffer, one whose
// model bsp_world built is placed there, and the engine draws only its
// translucent faces. OPENREMIX_PROXY_BSP_BRUSH_ENTITIES=0 leaves them.
void installBrushDraws(void *materials, void *renderView);

// What the engine's shaders scale a projected texture's light by
// (SetFlashLightColorFromState): 0.25 on a map with HDR lighting, 2 on one
// without. The engine decides at each map load, by the map's lumps alone, and
// bsp_world takes the lights of the same lumps, so the flashlight keeps its
// strength relative to the map's lights.
float projectedLightScale();

void dumpStatistics(FILE *out);

} // namespace proxy::source_engine
