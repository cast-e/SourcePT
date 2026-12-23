// Checks an engine built from source (game.h's PROXY_GAME_SOURCE_ENGINE)
// against the proxy without starting the game: the material layout the proxy
// reads from its code (src/source_engine_layout.cpp), and, by the names in the
// build's own .pdb files, every interface slot game.h and the engine hooks
// use. A slot that moved is reported with where it is now.
//
//   source-engine-check "<engine>/hl2/bin" [more folders with its modules]
//
// Exit code: the number of things not as the proxy expects them.
#include "game.h"
#include "pe_module.h"
#include "source_engine.h"
#include "source_engine_layout.h"

#include <windows.h>

#include <dbghelp.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {
using namespace proxy;

std::vector<std::string> g_folders;
int g_failures = 0;

// Mapped as an image: no imports, no entry point.
bool map(const char *file, pe::Module &out) {
  for (const std::string &folder : g_folders)
    for (const std::string &path : {folder + "\\" + file, folder + "\\" + std::string(file).substr(0, std::strlen(file) - 4) + "\\" + file})
      if (HMODULE module = LoadLibraryExA(path.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES)) {
        if (!out.open(module))
          return false;
        const bool symbols = SymLoadModuleEx(GetCurrentProcess(), nullptr, path.c_str(), nullptr, out.base, DWORD(out.size), nullptr, 0) != 0;
        IMAGEHLP_MODULE64 info = {};
        info.SizeOfStruct = sizeof(info);
        const bool pdb = symbols && SymGetModuleInfo64(GetCurrentProcess(), out.base, &info) && info.SymType == SymPdb;
        std::printf("%s%s\n", path.c_str(), pdb ? "" : " (no .pdb: slots not checked by name)");
        return true;
      }
  std::printf("%s: not found\n", file);
  ++g_failures;
  return false;
}

// Every vtable of a class (one per base with virtual functions).
std::vector<void **> vtables(const pe::Module &m, const char *typeName) {
  std::vector<void **> out;
  const size_t length = std::strlen(typeName) + 1;
  const auto *image = m.at<uint8_t>(0);
  uint32_t descriptor = 0;
  for (uintptr_t at = m.codeEnd; at + length <= m.size && !descriptor; ++at)
    if (std::memcmp(image + at, typeName, length) == 0)
      descriptor = uint32_t(at - 2 * sizeof(void *));
  if (!descriptor)
    return out;
  for (uintptr_t col = 0; col + 24 <= m.size; col += 4) {
    const auto *locator = reinterpret_cast<const uint32_t *>(image + col);
    if (locator[0] != 1 || locator[3] != descriptor || locator[5] != col)
      continue;
    for (uintptr_t slot = 0; slot + 16 <= m.size; slot += 8) {
      const auto *entry = reinterpret_cast<const uintptr_t *>(image + slot);
      if (entry[0] == m.base + col)
        out.push_back(reinterpret_cast<void **>(m.base + slot + 8));
    }
  }
  return out;
}

// The function a vtable's slot holds, by its name without the class.
std::string nameOf(const pe::Module &m, const void *function) {
  const uint8_t *code = source_engine::body(m, function);
  if (!code)
    return {};
  alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 512] = {};
  auto *symbol = reinterpret_cast<SYMBOL_INFO *>(buffer);
  symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
  symbol->MaxNameLen = 511;
  DWORD64 displacement = 0;
  if (!SymFromAddr(GetCurrentProcess(), reinterpret_cast<uintptr_t>(code), &displacement, symbol) || displacement)
    return {};
  std::string name = symbol->Name;
  const size_t scope = name.rfind("::");
  return scope == std::string::npos ? name : name.substr(scope + 2);
}

void slot(const pe::Module &m, const char *typeName, unsigned index, const char *expected) {
  if (!m.base)
    return;
  const std::vector<void **> tables = vtables(m, typeName);
  const std::string type(typeName + 4, std::strlen(typeName) - 6); // ".?AV<class>@@"
  std::string found, elsewhere;
  for (void **table : tables) {
    if (m.holds(table + index) && m.inCode(table[index])) {
      const std::string name = nameOf(m, table[index]);
      if (name == expected) {
        std::printf("  ok    %-24s slot %3u %s\n", type.c_str(), index, expected);
        return;
      }
      found += (found.empty() ? "" : ", ") + (name.empty() ? "?" : name);
    }
    for (unsigned i = 0; m.holds(table + i) && m.inCode(table[i]); ++i)
      if (nameOf(m, table[i]) == expected)
        elsewhere += (elsewhere.empty() ? "" : ", ") + std::to_string(i);
  }
  ++g_failures;
  std::printf("  WRONG %-24s slot %3u %s: holds %s; it is at %s\n", type.c_str(), index, expected,
              tables.empty() ? "nothing (class not found)" : found.empty() ? "nothing" : found.c_str(),
              elsewhere.empty() ? "no slot" : elsewhere.c_str());
}

// A struct's member by its type in the .pdb: where `path` (member by member)
// is, from the struct's start.
void field(const pe::Module &m, const char *typeName, std::vector<std::string> path, size_t expected) {
  if (!m.base)
    return;
  const HANDLE process = GetCurrentProcess();
  alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 512] = {};
  auto *symbol = reinterpret_cast<SYMBOL_INFO *>(buffer);
  symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
  symbol->MaxNameLen = 511;
  bool found = SymGetTypeFromName(process, m.base, typeName, symbol) != 0;
  ULONG type = symbol->TypeIndex;
  size_t offset = 0;
  std::string name = typeName;
  for (const std::string &member : path) {
    name += "." + member;
    DWORD count = 0;
    if (!found || !SymGetTypeInfo(process, m.base, type, TI_GET_CHILDRENCOUNT, &count) || !count) {
      found = false;
      break;
    }
    std::vector<ULONG> list(2 + count);
    auto *children = reinterpret_cast<TI_FINDCHILDREN_PARAMS *>(list.data());
    children->Count = count;
    children->Start = 0;
    found = false;
    if (!SymGetTypeInfo(process, m.base, type, TI_FINDCHILDREN, children))
      break;
    for (DWORD i = 0; i < count && !found; ++i) {
      WCHAR *wide = nullptr;
      if (!SymGetTypeInfo(process, m.base, children->ChildId[i], TI_GET_SYMNAME, &wide) || !wide)
        continue;
      const std::string own(wide, wide + wcslen(wide));
      LocalFree(wide);
      DWORD at = 0;
      if (own != member || !SymGetTypeInfo(process, m.base, children->ChildId[i], TI_GET_OFFSET, &at) ||
          !SymGetTypeInfo(process, m.base, children->ChildId[i], TI_GET_TYPEID, &type))
        continue;
      offset += at;
      found = true;
    }
  }
  if (found && offset == expected) {
    std::printf("  ok    %s +0x%zx\n", name.c_str(), offset);
    return;
  }
  ++g_failures;
  std::printf(found ? "  WRONG %s: expected +0x%zx, it is at +0x%zx\n" : "  WRONG %s: expected +0x%zx, not found\n",
              name.c_str(), expected, offset);
}

} // namespace

int main(int argc, char **argv) {
  if (argc < 2) {
    std::printf("usage: source-engine-check <folder with the engine's DLLs and .pdb files> [more folders]\n");
    return 100;
  }
  for (int i = 1; i < argc; ++i)
    g_folders.push_back(argv[i]);
  SymSetOptions(SYMOPT_UNDNAME | SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_EXACT_SYMBOLS);
  SymInitialize(GetCurrentProcess(), g_folders[0].c_str(), FALSE);

  pe::Module materials, shaderApi, engine, surface, tier0, vstdlib;
  map("materialsystem.dll", materials);
  // The engine's own shader API, renamed where the proxy is installed.
  const bool renamed = GetFileAttributesA((g_folders[0] + "\\shaderapidx9_orig.dll").c_str()) != INVALID_FILE_ATTRIBUTES;
  map(renamed ? "shaderapidx9_orig.dll" : "shaderapidx9.dll", shaderApi);
  map("engine.dll", engine);
  map("vguimatsurface.dll", surface);
  map("tier0.dll", tier0);
  map("vstdlib.dll", vstdlib);

  std::printf("material layout\n");
  source_engine::Layout layout;
  const char *failure = "";
  if (!materials.base || !source_engine::read(materials, layout, failure)) {
    ++g_failures;
    std::printf("  WRONG %s\n", failure);
  } else {
    std::printf("  ok    CMaterial: name +0x%zx, shader +0x%zx, param count +0x%zx, params +0x%zx\n", layout.materialName,
                layout.materialShader, layout.materialCount, layout.materialParams);
    std::printf("  ok    CMaterialVar: type +0x%zx, texture +0x%zx\n", layout.varType, layout.varTexture);
    if (layout.subRects)
      std::printf("  ok    CMaterialSubRect: page +0x%zx, name +0x%zx\n", layout.subRectPage, layout.subRectName);
    else
      ++g_failures, std::printf("  WRONG CMaterialSubRect: not recognized (decal atlases unread)\n");
  }
  if (shaderApi.base) {
    bool bind = false;
    for (void **table : vtables(shaderApi, ".?AVCShaderAPIDx8@@"))
      bind = bind || (shaderApi.holds(table + game::kSlotBind) &&
                      source_engine::isBind(shaderApi, table[game::kSlotBind], game::kSlotBind));
    g_failures += !bind;
    std::printf("  %s IShaderAPI::Bind by its code (slot %u)\n", bind ? "ok   " : "WRONG", game::kSlotBind);
  }

  std::printf("slots by name\n");
  constexpr char kApi[] = ".?AVCShaderAPIDx8@@";
  slot(shaderApi, kApi, game::kSlotSetLight, "SetLight");
  slot(shaderApi, kApi, game::kSlotBind, "Bind");
  slot(shaderApi, kApi, game::kSlotSetPIXMarker, "SetPIXMarker");
  slot(shaderApi, kApi, game::kSlotGetMatrix, "GetMatrix");
  slot(shaderApi, kApi, game::kSlotGetCurrentNumBones, "GetCurrentNumBones");
  slot(shaderApi, kApi, game::kSlotGetSceneFogMode, "GetSceneFogMode");
  slot(shaderApi, kApi, game::kSlotGetSceneFogColor, "GetSceneFogColor");
  slot(shaderApi, kApi, game::kSlotGetFogDistances, "GetFogDistances");
  slot(shaderApi, ".?AVCShaderDeviceMgrDx8@@", game::kSlotDeviceMgrSetMode, "SetMode");
  slot(materials, ".?AVCMaterialSystem@@", game::kSlotRestoreShaderObjects, "RestoreShaderObjects");
  slot(materials, ".?AVCMaterialSystem@@", game::kSlotGetRenderContext, "GetRenderContext");
  for (const char *context : {".?AVCMatRenderContext@@", ".?AVCMatQueuedRenderContext@@"}) {
    slot(materials, context, 1, "Release");
    slot(materials, context, game::kSlotContextSetPIXMarker, "SetPIXMarker");
  }
  slot(materials, ".?AVCMaterial@@", 0, "GetName");
  slot(materials, ".?AVCMaterial@@", 49, "GetShaderName");
  constexpr char kVar[] = ".?AVCMaterialVar@@";
  slot(materials, kVar, 1, "GetName");
  slot(materials, kVar, 6, "GetStringValue");
  slot(materials, kVar, 26, "GetIntValueInternal");
  slot(materials, kVar, 27, "GetFloatValueInternal");
  slot(materials, kVar, 29, "GetVecValueInternal");
  slot(engine, ".?AVCVRenderView@@", 13, "DrawWorldLists");
  constexpr char kView[] = ".?AVCVRenderView@@";
  slot(engine, kView, source_engine::kSlotDrawBrushModel, "DrawBrushModel");
  slot(engine, kView, source_engine::kSlotGetBlend, "GetBlend");
  slot(engine, kView, source_engine::kSlotGetColorModulation, "GetColorModulation");
  slot(engine, kView, source_engine::kSlotBuildWorldLists, "BuildWorldLists");
  slot(engine, kView, source_engine::kSlotDrawBrushModelEx, "DrawBrushModelEx");
  for (const char *context : {".?AVCMatRenderContext@@", ".?AVCMatQueuedRenderContext@@"})
    slot(materials, context, source_engine::kSlotGetRenderTarget, "GetRenderTarget");
  slot(shaderApi, ".?AVCHardwareConfig@@", source_engine::kSlotGetHDREnabled, "GetHDREnabled");
  field(engine, "model_t", {"brush", "firstmodelsurface"}, source_engine::kModelFirstSurface);
  field(engine, "model_t", {"brush", "nummodelsurfaces"}, source_engine::kModelSurfaceCount);
  slot(engine, ".?AVCEngineClient@@", source_engine::kSlotCullBox, "CullBox");
  slot(engine, ".?AVCEngineClient@@", 44, "LightStyleValue");
  slot(engine, ".?AVCVEfx@@", 6, "CL_GetActiveDLights");
  slot(engine, ".?AVCShadowMgr@@", 1, "DestroyShadow");
  slot(engine, ".?AVCShadowMgr@@", 16, "UpdateFlashlightState");
  slot(vstdlib, ".?AVCCvar@@", source_engine::kSlotFindVar, "FindVar");
  slot(engine, ".?AVCEngineClient@@", 51, "GetLevelName");
  slot(engine, ".?AVCEngineClient@@", 106, "ClientCmd_Unrestricted");
  slot(surface, ".?AVCMatSystemSurface@@", game::kSlotSetCursorAlwaysVisible, "SetCursorAlwaysVisible");
  slot(tier0, ".?AVCCommandLine@@", game::kSlotAppendParm, "AppendParm");
  slot(tier0, ".?AVCCommandLine@@", game::kSlotFindParm, "FindParm");
  std::printf("%d not as expected\n", g_failures);
  return g_failures;
}
