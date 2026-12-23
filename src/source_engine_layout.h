#pragma once

#include "pe_module.h"

#include <cstddef>

// An engine built from source (PROXY_GAME_SOURCE_ENGINE): its modules change
// with every rebuild, so nothing here compares whole functions with the bytes
// of one build, as engine_materials does for the games. The fields the proxy
// reads itself are taken from the engine's own accessors (one or two
// instructions each), and the slots it calls are told by what their code does.
// Used by engine_materials and by tools/source_engine_check.cpp.
namespace proxy::source_engine {

struct Layout {
  size_t materialCount = 0, materialParams = 0, materialName = 0, materialShader = 0; // CMaterial
  size_t varType = 0, varTexture = 0;                                                 // CMaterialVar
  size_t subRectPage = 0, subRectName = 0;                                            // CMaterialSubRect
  bool subRects = false; // CMaterialSubRect recognized
  void **material = nullptr, **var = nullptr, **subRect = nullptr; // the classes' vtables
};

// A function behind the linker's jump stubs (an incrementally linked module's
// vtables point at "jmp <function>"); null when it leaves the module's code.
const uint8_t *body(const pe::Module &module, const void *function);

// Whether `function` is IShaderAPI::Bind: it flushes the buffered primitives,
// the interface's next slot (call [rax+8*(slot+1)]).
bool isBind(const pe::Module &shaderApi, const void *function, unsigned slot);

// Reads materialsystem.dll's layout. False, with `failure` the function that
// was not as expected, when it cannot be told.
bool read(const pe::Module &materials, Layout &out, const char *&failure);

} // namespace proxy::source_engine
