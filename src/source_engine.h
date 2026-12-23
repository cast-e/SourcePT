#pragma once

// The source-built engine's own engine side (PROXY_GAME_SOURCE_ENGINE), beside
// engine_hooks and engine_lights: what it must not leave out of a path traced
// scene. Slots checked by name in tools/source_engine_check.cpp.
namespace proxy::source_engine {

constexpr unsigned kSlotCullBox = 33; // IVEngineClient (VEngineClient013)
constexpr unsigned kSlotFindVar = 12; // ICvar (VEngineCvar004)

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

} // namespace proxy::source_engine
