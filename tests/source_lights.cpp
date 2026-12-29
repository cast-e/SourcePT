#include "source_lights.h"
#include <cmath>
#include <cwchar>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <remix/remix_native_ext.h>

namespace {
remixapi_LightInfoSphereEXT sphere;
remixapi_LightInfoDistantEXT distant;
remixapi_Float3D radiance;
unsigned calls = 0;
bool reject = false;
bool hasCookie = false;
float forwardCutoff = 0;
remixapi_LightBakingHintEXT bakingHint = REMIXAPI_LIGHT_BAKING_DEFAULT_EXT;
void require(bool value, const char *message) {
  if (!value) { std::fprintf(stderr, "%s\n", message); std::exit(1); }
}
bool ignoresPlayer = false;
remixapi_ErrorCode REMIXAPI_CALL capture(const remixapi_LightInfo *info, remixapi_LightHandle *out) {
  ignoresPlayer = info->ignoreFirstPersonPlayerShadow != 0;
  ++calls;
  radiance = info->radiance;
  bakingHint = REMIXAPI_LIGHT_BAKING_DEFAULT_EXT;
  hasCookie = false;
  forwardCutoff = 0;
  const auto type = *static_cast<const remixapi_StructType *>(info->pNext);
  if (type == REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT)
    sphere = *static_cast<const remixapi_LightInfoSphereEXT *>(info->pNext);
  else if (type == REMIXAPI_STRUCT_TYPE_LIGHT_INFO_DISTANT_EXT)
    distant = *static_cast<const remixapi_LightInfoDistantEXT *>(info->pNext);
  else
    require(false, "Unknown native light shape");
  if (type == REMIXAPI_STRUCT_TYPE_LIGHT_INFO_SPHERE_EXT && sphere.pNext) {
    const void *next = sphere.pNext;
    if (*static_cast<const remixapi_StructType *>(next) == REMIXAPI_STRUCT_TYPE_LIGHT_INFO_FORWARD_CUTOFF_EXT) {
      const auto &cutoff = *static_cast<const remixapi_LightInfoForwardCutoffEXT *>(next);
      forwardCutoff = cutoff.distance;
      next = cutoff.pNext;
    }
    if (next && *static_cast<const remixapi_StructType *>(next) == REMIXAPI_STRUCT_TYPE_LIGHT_INFO_COOKIE_EXT) {
      const auto &cookie = *static_cast<const remixapi_LightInfoCookieEXT *>(next);
      require(std::wcscmp(cookie.texture, L"0xABC") == 0 && cookie.fovDegrees == 90 && cookie.up.y == 1,
              "Projected cookie retains texture, orientation and FOV");
      hasCookie = true;
      next = cookie.pNext;
    }
    if (!next) {
      *out = reinterpret_cast<remixapi_LightHandle>(uintptr_t(info->hash));
      return REMIXAPI_ERROR_CODE_SUCCESS;
    }
    const auto &baking = *static_cast<const remixapi_LightInfoBakingEXT *>(next);
    require(baking.sType == REMIXAPI_STRUCT_TYPE_LIGHT_BAKING_EXT, "Optional light hint uses its own extension");
    bakingHint = baking.hint;
  }
  *out = reject ? nullptr : reinterpret_cast<remixapi_LightHandle>(uintptr_t(info->hash));
  return reject ? REMIXAPI_ERROR_CODE_INVALID_ARGUMENTS : REMIXAPI_ERROR_CODE_SUCCESS;
}
} // namespace

int main() {
  using namespace proxy::lighting;
  constexpr float pi = 3.14159265f;
  remixapi_Interface api = {};
  api.CreateLight = capture;
  SourceLight light = {};
  light.type = 1;
  light.color[0] = 4;
  light.color[1] = 2;
  light.color[2] = 1;
  light.position[0] = 128;
  light.attenuation2 = 1;
  light.carried = 1;
  require(createLight(api, light, 122) && ignoresPlayer, "The player's body shadows the flashlight they carry");
  light.carried = 0;
  require(createLight(api, light, 123), "Point conversion failed");
  require(!ignoresPlayer, "The player's body does not shadow other lights");
  require(bakingHint == REMIXAPI_LIGHT_BAKING_DEFAULT_EXT, "Explicit point lights retain default mixed policy");
  require(sphere.position.x == 128 && sphere.radius == 2 && !sphere.shaping_hasvalue,
          "Point positions/radii retain Source units and isotropic emission");
  require(std::abs(radiance.x * pi * sphere.radius * sphere.radius - 4) < 1e-5f,
          "Quadratic point conversion preserves forward radiant intensity");
  const auto pointRadiance = radiance;
  require(forwardCutoff == 0, "Ordinary point lights omit the cutoff extension");
  light.forwardCutoff = 128;
  require(createLight(api, light, 131) && forwardCutoff == 128 && sphere.radius == 2 &&
              radiance.x == pointRadiance.x,
          "Compiled point cutoff stays separate from emitter size and energy");
  light.forwardCutoff = 0;
  light.type = kSurface;
  light.direction[2] = -7;
  require(createLight(api, light, 124), "Surface conversion failed");
  require(bakingHint == REMIXAPI_LIGHT_BAKING_PREFER_BAKED_EXT,
          "Surface emission supplies a generic baked preference without changing its sphere shape");
  require(sphere.shaping_hasvalue && sphere.shaping_value.direction.z == -1 &&
              sphere.shaping_value.coneAngleDegrees == 90 && sphere.shaping_value.coneSoftness == 0 &&
              sphere.shaping_value.focusExponent == 1,
          "Texture lights retain normal-oriented cosine emission and an unsoftened hemisphere boundary");
  require(radiance.x == pointRadiance.x && sphere.radius == 2 && sphere.position.x == 128,
          "Sidedness correction does not rescale frontal energy or relocate embedded lights");
  light.direction[2] = 0;
  const auto beforeInvalid = calls;
  require(!createLight(api, light, 125) && calls == beforeInvalid,
          "Invalid surface normal cannot silently produce an isotropic light");
  light.type = 3;
  light.direction[2] = -2;
  light.phiDot = .5f;
  light.thetaDot = std::cos(pi / 6);
  require(createLight(api, light, 126) && sphere.shaping_hasvalue &&
              sphere.shaping_value.direction.z == -1 &&
              std::abs(sphere.shaping_value.coneAngleDegrees - 60) < .001f &&
              std::abs(sphere.shaping_value.coneSoftness - .5f) < .001f &&
              sphere.shaping_value.focusExponent == 0,
          "Spot angular transition and normalization are preserved");
  light.cookie = 0xabc;
  light.cookieFov = 90;
  light.cookieUp[1] = 1;
  require(createLight(api, light, 130) && hasCookie && sphere.shaping_value.coneSoftness == 0 &&
              sphere.volumetricRadianceScale == 1, "Projected lights retain cookie and volumetric contribution");
  light.cookie = 0;
  light.type = 2;
  require(createLight(api, light, 127, 3, 2) && distant.direction.z == -1 &&
              std::abs(radiance.x - 8 * pi) < 1e-5f && distant.angularDiameterDegrees == .5f && distant.volumetricRadianceScale == 1,
          "Distant light scale and angular diameter are preserved");
  light.color[0] = std::numeric_limits<float>::infinity();
  require(!createLight(api, light, 128), "Nonfinite radiance rejected");
  light.color[0] = 1;
  // Edited parameters (the map light editor): describeLight gives what
  // createLight makes; the edit replaces type, radius, shaping, volumetric
  // scale and radiance, and a disabled light keeps its slot with none.
  light.type = 1;
  LightParams params;
  require(describeLight(light, params) && params.type == 1 && params.radius == 2 && params.volumetric == 1,
          "describeLight matches the default conversion");
  params.type = 3;
  params.radius = 8;
  params.coneAngle = 30;
  params.volumetric = 2.5f;
  params.radiance[0] = 7;
  require(createLight(api, light, params, 132) && sphere.radius == 8 && sphere.shaping_hasvalue &&
              sphere.shaping_value.coneAngleDegrees == 30 && sphere.shaping_value.direction.z == -1 &&
              sphere.volumetricRadianceScale == 2.5f && radiance.x == 7,
          "Edited point light becomes a spot with its radius, cone and volumetric scale");
  params.type = 2;
  params.radius = 1.5f;
  require(createLight(api, light, params, 133) && distant.angularDiameterDegrees == 1.5f && distant.direction.z == -1,
          "Edited directional light takes the angular diameter and a downward direction");
  params.enabled = false;
  require(createLight(api, light, params, 134) && radiance.x == 0 && radiance.y == 0 && radiance.z == 0,
          "Disabled light keeps its slot without radiance");
  reject = true;
  require(!createLight(api, light, 129), "Runtime rejection is propagated");
  std::puts("Source light units, intensity, surface sidedness, spot cones and ABI passed");
}
