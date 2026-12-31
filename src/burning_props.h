#pragma once
// Garry's Mod (x64): the props, players and NPCs that burn, and where they are.
//
// What burns has an entity on it (C_EntityFlame, networked as CEntityFlame)
// that names it (m_hEntAttached). The engine leaves the flames' sprites in the
// air behind a prop that moves, so they do not tell where it is: this does.
//
// Reads only: the client's entity list by its interface, the class by its RTTI
// name, the variable's offset from the client's own receive tables. Each thing
// called must be client.dll's code; whatever is not as expected turns this
// off, and the fires are followed by their sprites alone (physics_effects.h).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace proxy::burning_props {

struct Prop {
  uint64_t id = 0; // its entity handle: another entity in its place has another
  float centre[3] = {}, half[3] = {}; // the box around it, along the world's axes
  bool operator==(const Prop &o) const {
    return id == o.id && std::equal(centre, centre + 3, o.centre) && std::equal(half, half + 3, o.half);
  }
};

// Main thread, once per view. Empty when nothing burns or it is off.
void sample(std::vector<Prop> &out);

void dumpStatistics(FILE *out);

} // namespace proxy::burning_props
