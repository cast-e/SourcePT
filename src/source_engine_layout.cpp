#include "source_engine_layout.h"

#include <cstring>

namespace proxy::source_engine {
namespace {

constexpr size_t kScan = 256; // how far into a function its code is looked at

// `bytes` (as pe::Pattern::bytes) at a function's entry; the byte at `field`
// is the offset it reads.
bool accessor(const pe::Module &m, const void *function, const char *bytes, size_t field, size_t &offset) {
  const uint8_t *p = body(m, function);
  if (!p || !pe::bytesAt(m, reinterpret_cast<uintptr_t>(p) - m.base, bytes))
    return false;
  offset = p[field];
  return offset < 0x80; // a signed 8-bit displacement
}

// The first `bytes` within a function's first kScan bytes; null: none.
const uint8_t *within(const pe::Module &m, const uint8_t *p, const char *bytes, size_t span = kScan) {
  if (!p)
    return nullptr;
  const uintptr_t from = reinterpret_cast<uintptr_t>(p) - m.base;
  const uintptr_t at = pe::findNext(m, from, from + span, bytes);
  return at ? m.at<const uint8_t>(at) : nullptr;
}

// mov r64,[r64+disp8] at p.
bool loadsField(const uint8_t *p, size_t &offset) {
  if ((p[0] & 0xf8) != 0x48 || p[1] != 0x8b || (p[2] & 0xc0) != 0x40 || (p[2] & 7) == 4 || p[3] >= 0x80)
    return false;
  offset = p[3];
  return true;
}

} // namespace

const uint8_t *body(const pe::Module &module, const void *function) {
  const auto *p = static_cast<const uint8_t *>(function);
  for (int hops = 0; hops < 4; ++hops) {
    if (!module.inCode(p) || !module.inCode(p + 5))
      return nullptr;
    if (*p != 0xe9)
      return p;
    int32_t distance;
    std::memcpy(&distance, p + 1, sizeof(distance));
    p += 5 + distance;
  }
  return nullptr;
}

bool isBind(const pe::Module &shaderApi, const void *function, unsigned slot) {
  const uint8_t *p = body(shaderApi, function);
  for (const uint8_t *at = p; (at = within(shaderApi, at, "FF 90", p ? size_t(p + kScan - at) : 0)); at += 2) {
    uint32_t called;
    std::memcpy(&called, at + 2, sizeof(called));
    if (called == (slot + 1) * sizeof(void *))
      return true;
    if (at + 2 >= p + kScan)
      break;
  }
  return false;
}

bool read(const pe::Module &m, Layout &out, const char *&failure) {
  out.material = pe::rttiVtable(m, ".?AVCMaterial@@");
  out.var = pe::rttiVtable(m, ".?AVCMaterialVar@@");
  if (!out.material || !out.var || !m.holds(out.material + 49) || !m.holds(out.var + 29)) {
    failure = out.material ? "CMaterialVar" : "CMaterial";
    return false;
  }
  // add rcx,<name symbol>; jmp CUtlSymbol::String
  if (!accessor(m, out.material[0], "48 83 C1 ? E9", 3, out.materialName)) {
    failure = "CMaterial::GetName (slot 0)";
    return false;
  }
  // movzx eax, byte [rcx+m_VarCount]; ret
  if (!accessor(m, out.material[40], "0F B6 41 ? C3", 3, out.materialCount)) {
    failure = "CMaterial::ShaderParamCount (slot 40)";
    return false;
  }
  // mov rax,[rcx+m_pShaderParams]; ret
  if (!accessor(m, out.material[41], "48 8B 41 ? C3", 3, out.materialParams)) {
    failure = "CMaterial::GetShaderParams (slot 41)";
    return false;
  }
  // PrecacheVars; then the shader's own GetName: mov rcx,[this+m_pShader];
  // test rcx,rcx (nothing before it is tested so).
  failure = "CMaterial::GetShaderName (slot 49)";
  const uint8_t *shader = within(m, body(m, out.material[49]), "48 8B ? ? 48 85 C9", 96);
  if (!shader || !loadsField(shader, out.materialShader))
    return false;
  // movzx eax, byte [rcx+m_Type]; and al,0xf; cmp al,6 (undefined)
  if (!accessor(m, out.var[17], "0F B6 41 ? 24 0F 3C 06", 3, out.varType)) {
    failure = "CMaterialVar::IsDefined (slot 17)";
    return false;
  }
  // The type compared with 3 (a texture); a jump; mov rcx,[this+m_pTexture].
  failure = "CMaterialVar::GetTextureValue (slot 0)";
  const uint8_t *type = within(m, body(m, out.var[0]), "3C 03");
  if (!type)
    return false;
  const uint8_t *texture = type[2] == 0x0f ? type + 8 : type + 4; // past jne rel32 or rel8
  if (!loadsField(texture, out.varTexture))
    return false;
  // The float getter loads a float (movss or vmovss xmm0,[this+disp8]): the
  // getters around it, at 26 and 29, are where the interface has them.
  const uint8_t *number = body(m, out.var[27]);
  if (!within(m, number, "F3 0F 10 ? ?") && !within(m, number, "C5 FA 10 ? ?")) {
    failure = "CMaterialVar::GetFloatValueInternal (slot 27)";
    return false;
  }
  // Sub-rectangles (optional): GetName; InMaterialPage (mov al,1; ret);
  // GetMaterialPage (mov rax,[rcx+m_pMaterialPage]; ret).
  size_t always = 0;
  out.subRect = pe::rttiVtable(m, ".?AVCMaterialSubRect@@");
  out.subRects = out.subRect && m.holds(out.subRect + 10) &&
                 accessor(m, out.subRect[0], "48 83 C1 ? E9", 3, out.subRectName) &&
                 accessor(m, out.subRect[7], "B0 01 C3", 1, always) &&
                 accessor(m, out.subRect[10], "48 8B 41 ? C3", 3, out.subRectPage);
  failure = "";
  return true;
}

} // namespace proxy::source_engine
