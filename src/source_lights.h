#pragma once
#include <cstdint>
#include <cstddef>
#include <remix/remix_c.h>

namespace proxy::lighting {
// Types 1..3 and this 76-byte prefix match Source's 88-byte LightDesc_t.
// The bridge skips its unused trailing fields when advancing engine arrays.
// Surface is an internal BSP tag; it never comes from the engine ABI.
constexpr int kSurface = 4;
struct SourceLight {
  int32_t type;
  float color[3], position[3], direction[3];
  float range, falloff, attenuation0, attenuation1, attenuation2, theta, phi, thetaDot, phiDot;
  // Projected cookie metadata follows the engine ABI prefix.
  float cookieUp[3] = {}, cookieFov = 0, forwardCutoff = 0;
  // A dynamic light's falloff as the engine lights the world with it
  // (remixapi_LightInfoFalloffEXT): no stronger within holdDistance than at
  // it, nothing past fadeRange. 0: by the inverse square alone.
  // shadowClearance: nothing nearer it than that shadows it (the thing that
  // carries it; LightParams' is for the lights the wrapper makes itself).
  // carried: 1 for the player's flashlight, which is inside their own body: the
  // body does not shadow it (remixapi_LightInfo::ignoreFirstPersonPlayerShadow).
  float holdDistance = 0, fadeRange = 0, shadowClearance = 0, carried = 0;
  uint64_t cookie = 0;
};
static_assert(offsetof(SourceLight, cookieUp) == 76 && offsetof(SourceLight, cookie) == 112 &&
              sizeof(SourceLight) == 120);

// The Remix light a Source light becomes, in the terms a person edits
// (light_editor): its type (SourceLight's: 1 point, 2 directional, 3 spot,
// kSurface), radiance, emitter radius (a sphere's, in Source units; a
// directional light's angular diameter in degrees), shaping (spot and
// surface lights) and volumetric radiance scale. A disabled light keeps its
// slot with no radiance. Position, direction, cookie and forward cutoff stay
// the Source light's.
struct LightParams {
  int32_t type = 1;
  float radiance[3] = {};
  float radius = 2;
  float coneAngle = 0, coneSoftness = 0, focusExponent = 0;
  float volumetric = 1;
  bool enabled = true;
  // Sphere lights: nothing nearer the centre than this shadows the light
  // (remixapi_LightInfoShadowClearanceEXT). 0: none.
  float shadowClearance = 0;
};

// The parameters createLight gives a Source light; false when it makes none
// (an unknown type, no direction where one is needed, no finite radiance).
bool describeLight(const SourceLight &light, LightParams &out, float lightScale = 1, float sunScale = 1);

// Shared by the engine bridge and the standalone map host. Positions, emitter
// radius and attenuation distances all remain in Source units.
remixapi_LightHandle createLight(remixapi_Interface &api, const SourceLight &light, uint64_t hash,
                                float lightScale = 1, float sunScale = 1);
// The light with these parameters in place of describeLight's (an edited light).
remixapi_LightHandle createLight(remixapi_Interface &api, const SourceLight &light, const LightParams &params,
                                uint64_t hash);
} // namespace proxy::lighting
