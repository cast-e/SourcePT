#include "physics_effects.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>

namespace proxy::physics_effects {
namespace {
const char *const kDefaultPrefixes = "sprites/zerogxplode,sprites/fexplo,effects/fire_cloud,effects/explosion";
const char *const kDefaultSmoke = "particle/smokesprites,particle/particle_smokegrenade,particle/particle_noisesphere";
const char *const kDefaultEmbers = "effects/fire_embers";
const char *const kDefaultFlames = "particle/fire_burning_character/,particle/fire_particle_,particle/tinyfiresprites/,"
                                   "particle/vfire/,particles/flamelet,particles/fire1,sprites/flamelet,sprites/flames1/,sprites/fire1,sprites/fire2";
const char *const kDefaultFireSmoke = "particle/smoke1/,particle/smoke2/,particle/vistasmokev1/";

float distanceSquared(const float a[3], const float b[3]) {
  const float d[3] = {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
  return d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
}
char fold(char c) { return c == '\\' ? '/' : char(std::tolower(static_cast<unsigned char>(c))); }
} // namespace

bool matchesPrefixes(const char *name, const std::string &prefixes) {
  if (!name || !*name)
    return false;
  // "materials/" and a leading slash are not part of a material's name.
  std::string n;
  for (const char *p = name; *p; ++p)
    n += fold(*p);
  if (n.rfind("materials/", 0) == 0)
    n.erase(0, 10);
  while (!n.empty() && n[0] == '/')
    n.erase(0, 1);
  for (size_t begin = 0; begin <= prefixes.size();) {
    const size_t end = std::min(prefixes.find(',', begin), prefixes.size());
    std::string prefix;
    for (size_t i = begin; i < end; ++i)
      if (!std::isspace(static_cast<unsigned char>(prefixes[i])))
        prefix += fold(prefixes[i]);
    if (!prefix.empty() && n.rfind(prefix, 0) == 0)
      return true;
    begin = end + 1;
  }
  return false;
}

bool explosionMaterial(const char *name) {
  static const std::string prefixes = [] {
    const char *v = std::getenv("OPENREMIX_PROXY_FLOW_MATERIALS");
    return std::string(v && *v ? v : kDefaultPrefixes);
  }();
  return matchesPrefixes(name, prefixes);
}

bool splashMaterial(const char *name) {
  static const std::string prefixes = [] {
    const char *v = std::getenv("OPENREMIX_PROXY_WATER_SPLASHES");
    return std::string(v && *v ? v : "effects/splashwake");
  }();
  return matchesPrefixes(name, prefixes);
}

void SplashTracker::note(const std::vector<SpriteSource> &sprites) {
  std::lock_guard<std::mutex> lock(m_mutex);
  for (const auto &s : sprites)
    if (m_sprites.size() < 2048)
      m_sprites.push_back(s);
}

std::vector<SplashTracker::Splash> SplashTracker::update(double seconds) {
  std::lock_guard<std::mutex> lock(m_mutex);
  for (auto &p : m_places)
    p.unseen += seconds, p.since += seconds, p.before = p.rings, p.rings = 0;
  std::vector<Splash> out;
  const auto strike = [&](const Place &p, float radius) {
    Splash splash;
    std::copy(p.position, p.position + 3, splash.position);
    // (Rings are born small; one born wider than a person is an explosion's.)
    splash.radius = std::clamp(radius * .5f, 6.f, radius >= 60 ? 90.f : 16.f);
    out.push_back(splash);
  };
  for (const auto &s : m_sprites) {
    const auto near = std::find_if(m_places.begin(), m_places.end(), [&](const Place &p) {
      const float dx = p.position[0] - s.position[0], dy = p.position[1] - s.position[1];
      return dx * dx + dy * dy < kReach * kReach;
    });
    if (near != m_places.end()) {
      near->unseen = 0;
      if (++near->rings > near->before && near->since > kRepeatSeconds) {
        near->since = 0;
        strike(*near, s.radius);
      }
      continue;
    }
    if (m_places.size() >= 256)
      break;
    Place p;
    std::copy(s.position, s.position + 3, p.position);
    p.rings = 1;
    m_places.push_back(p);
    strike(p, s.radius);
  }
  m_sprites.clear();
  m_places.erase(std::remove_if(m_places.begin(), m_places.end(), [](const Place &p) { return p.unseen > kKeep; }),
                 m_places.end());
  return out;
}

bool bloodDecalMaterial(const char *name, bool *yellow) {
  static const std::string prefixes = [] {
    const char *v = std::getenv("OPENREMIX_PROXY_BLOOD_DECALS");
    return std::string(v && *v ? v : "decals/blood,decals/yblood,decals/flesh/blood");
  }();
  if (!matchesPrefixes(name, prefixes))
    return false;
  if (yellow)
    *yellow = matchesPrefixes(name, "decals/yblood");
  return true;
}

bool bloodSpriteMaterial(const char *name) {
  return matchesPrefixes(name, "effects/blood,particle/blood,sprites/blood");
}

bool BloodTracker::note(const float (&position)[3][3], const float (&uv)[3][2],
                        const std::vector<BloodPicture> &pictures) {
  const float middle[2] = {(uv[0][0] + uv[1][0] + uv[2][0]) / 3, (uv[0][1] + uv[1][1] + uv[2][1]) / 3};
  const auto picture = std::find_if(pictures.begin(), pictures.end(), [&](const BloodPicture &p) {
    return middle[0] >= p.low[0] && middle[0] <= p.high[0] && middle[1] >= p.low[1] && middle[1] <= p.high[1];
  });
  if (picture == pictures.end())
    return false;
  // Where the picture's middle lies on the triangle's plane, and how large it
  // is: the same for every piece the engine clipped the decal into there.
  float e1[3], e2[3];
  for (int k = 0; k < 3; ++k)
    e1[k] = position[1][k] - position[0][k], e2[k] = position[2][k] - position[0][k];
  const float u1 = uv[1][0] - uv[0][0], v1 = uv[1][1] - uv[0][1], u2 = uv[2][0] - uv[0][0], v2 = uv[2][1] - uv[0][1];
  const float det = u1 * v2 - u2 * v1;
  Hit hit;
  hit.normal[0] = e1[1] * e2[2] - e1[2] * e2[1];
  hit.normal[1] = e1[2] * e2[0] - e1[0] * e2[2];
  hit.normal[2] = e1[0] * e2[1] - e1[1] * e2[0];
  const float area = std::sqrt(hit.normal[0] * hit.normal[0] + hit.normal[1] * hit.normal[1] + hit.normal[2] * hit.normal[2]);
  // A sliver tells neither: it goes the way of the stain it is part of, which other pieces tell.
  if (!(area > 1e-2f) || !(std::fabs(det) > 1e-9f))
    return true;
  const float half = (picture->high[0] - picture->low[0]) * .5f;
  const float u = (picture->low[0] + picture->high[0]) * .5f - uv[0][0], v = (picture->low[1] + picture->high[1]) * .5f - uv[0][1];
  const float a = (u * v2 - v * u2) / det, b = (v * u1 - u * v1) / det;
  float across = 0;
  for (int k = 0; k < 3; ++k) {
    hit.normal[k] /= area;
    hit.position[k] = position[0][k] + e1[k] * a + e2[k] * b;
    const float along = (e1[k] * v2 - e2[k] * v1) / det;
    across += along * along;
  }
  hit.radius = std::sqrt(across) * half;
  hit.yellow = picture->yellow;
  if (!(hit.radius > .5f) || !(hit.radius < 256))
    return true;
  uint64_t key = 14695981039346656037ull;
  const auto mix = [&](int64_t value) { key = (key ^ uint64_t(value)) * 1099511628211ull; };
  for (int k = 0; k < 3; ++k)
    mix(int64_t(std::floor(hit.position[k] / 2 + .5f)));
  mix(int64_t(picture - pictures.begin()));

  std::lock_guard<std::mutex> lock(m_mutex);
  auto found = m_stains.find(key);
  if (found == m_stains.end())
    // Rounded to the next place, or on a surface beside the stain's own.
    found = std::find_if(m_stains.begin(), m_stains.end(), [&](const auto &s) {
      return s.second.hit.seed == uint32_t(picture - pictures.begin()) &&
             distanceSquared(s.second.hit.position, hit.position) < hit.radius * hit.radius * .3f && s.second.age < .2;
    });
  if (found == m_stains.end()) {
    if (m_stains.size() >= 8192)
      return false;
    hit.key = key;
    hit.seed = uint32_t(picture - pictures.begin()); // (which picture, until it is sent)
    Stain stain;
    stain.hit = hit;
    // (An infodecal may stand a few units off its surface.)
    stain.refused = std::any_of(m_mapStains.begin(), m_mapStains.end(), [&](const auto &place) {
      return distanceSquared(place.data(), hit.position) < 10.f * 10.f;
    });
    m_stains.emplace(key, stain);
    return !stain.refused;
  }
  found->second.drawn = true;
  return !found->second.refused && !found->second.far_;
}

void BloodTracker::noteSprites(const std::vector<SpriteSource> &sprites) {
  std::lock_guard<std::mutex> lock(m_mutex);
  for (const auto &s : sprites) {
    // (A wound's sprites fly apart: those near one of a moment ago are its.)
    const auto near_ = std::find_if(m_wounds.begin(), m_wounds.end(), [&](const Wound &w) {
      return distanceSquared(w.position, s.position) < 60.f * 60.f && w.since < .1;
    });
    if (near_ != m_wounds.end()) {
      near_->since = 0;
      continue;
    }
    if (m_wounds.size() >= 256)
      break;
    Wound w;
    std::copy(s.position, s.position + 3, w.position);
    m_wounds.push_back(w);
  }
}

std::vector<BloodTracker::Hit> BloodTracker::update(double seconds, const float eye[3], const float forward[3],
                                                    bool &cleared) {
  std::lock_guard<std::mutex> lock(m_mutex);
  std::vector<Hit> out;
  cleared = false;
  // A stain drawn from about here before, near and well within the view, and
  // not drawn now, is gone. The engine lets its oldest go one by one as it
  // makes new ones: only when none that is as old is left were they cleared.
  double oldestDrawn = -1, youngestGone = 1e30;
  for (auto &[key, stain] : m_stains) {
    if (stain.drawn) {
      std::copy(eye, eye + 3, stain.from);
      stain.missing = 0;
      oldestDrawn = std::max(oldestDrawn, stain.age);
      continue;
    }
    float to[3], ahead = 0;
    for (int k = 0; k < 3; ++k)
      to[k] = stain.hit.position[k] - eye[k], ahead += to[k] * forward[k];
    const float distance = std::sqrt(distanceSquared(stain.hit.position, eye));
    if (distanceSquared(eye, stain.from) < 96.f * 96.f && distance < 1500 && ahead > distance * .85f)
      stain.missing += seconds;
    else
      stain.missing = 0;
    if (stain.missing > kGone)
      youngestGone = std::min(youngestGone, stain.age);
  }
  cleared = youngestGone < 1e30 && oldestDrawn < youngestGone;
  if (cleared)
    for (auto it = m_stains.begin(); it != m_stains.end();) {
      if (!it->second.drawn) {
        it = m_stains.erase(it);
        continue;
      }
      it->second.sent = false;
      it->second.refused = std::any_of(m_mapStains.begin(), m_mapStains.end(), [&](const auto &place) {
        return distanceSquared(place.data(), it->second.hit.position) < 10.f * 10.f;
      });
      ++it;
    }
  for (auto &[key, stain] : m_stains)
    stain.drawn = false;
  for (auto &w : m_wounds)
    w.age += seconds, w.since += seconds;
  m_wounds.erase(std::remove_if(m_wounds.begin(), m_wounds.end(), [](const Wound &w) { return w.age > kWound; }),
                 m_wounds.end());
  for (auto &[key, stain] : m_stains) {
    stain.age += seconds;
    if (stain.sent || stain.refused)
      continue;
    const Wound *from = nullptr;
    float best = kReach * kReach;
    for (const auto &w : m_wounds) {
      float off[3], ahead = 0;
      for (int k = 0; k < 3; ++k)
        off[k] = w.position[k] - stain.hit.position[k], ahead += off[k] * stain.hit.normal[k];
      const float distance = distanceSquared(w.position, stain.hit.position);
      if (std::fabs(ahead) > 4 && distance < best)
        best = distance, from = &w;
    }
    if (!from && (stain.age < kWait || !stain.waited)) {
      stain.waited = true;
      continue; // the wound's sprites may come a frame later
    }
    stain.far_ = !from && distanceSquared(stain.hit.position, eye) > kNear * kNear;
    if (stain.far_)
      continue;
    stain.sent = true;
    Hit hit = stain.hit;
    hit.settled = !from;
    std::copy_n(from ? from->position : hit.position, 3, hit.origin);
    if (from) {
      // (The triangle's winding does not tell its front.)
      float ahead = 0;
      for (int k = 0; k < 3; ++k)
        ahead += (from->position[k] - hit.position[k]) * hit.normal[k];
      if (ahead < 0)
        for (float &n : hit.normal)
          n = -n;
    } else {
      // Seen from its front.
      float ahead = 0;
      for (int k = 0; k < 3; ++k)
        ahead += (eye[k] - hit.position[k]) * hit.normal[k];
      if (ahead < 0)
        for (float &n : hit.normal)
          n = -n;
    }
    hit.seed = uint32_t(key ^ key >> 32) | 1;
    out.push_back(hit);
  }
  return out;
}

void BloodTracker::refuse(uint64_t key) {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (const auto found = m_stains.find(key); found != m_stains.end())
    found->second.refused = true;
}
void BloodTracker::setMapStains(std::vector<std::array<float, 3>> places) {
  std::lock_guard<std::mutex> lock(m_mutex);
  m_mapStains = std::move(places);
}
void BloodTracker::clear() {
  std::lock_guard<std::mutex> lock(m_mutex);
  m_stains.clear();
  m_wounds.clear();
}
size_t BloodTracker::size() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_stains.size();
}
bool BloodTracker::wounded(const float position[3], float reach) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return std::any_of(m_wounds.begin(), m_wounds.end(),
                     [&](const Wound &w) { return distanceSquared(w.position, position) < reach * reach; });
}

void BodyCover::place(const float bind[3], float (&uv)[2], float &off) const {
  float d[3], x = 0, y = 0;
  off = 0;
  for (int k = 0; k < 3; ++k)
    d[k] = bind[k] - centre[k], x += d[k] * across[k], y += d[k] * along[k], off += d[k] * normal[k];
  uv[0] = .5f + x / (2 * half), uv[1] = .5f + y / (2 * half);
}

BodyPatch patchFor(const BodyCover &cover, const std::vector<float> &positions, const std::vector<uint32_t> &triangles,
                   uint32_t low, float winding) {
  BodyPatch out;
  const uint32_t count = uint32_t(positions.size() / 3);
  std::vector<float> uv(size_t(count) * 2), off(count);
  for (uint32_t v = 0; v < count; ++v) {
    float at[2];
    cover.place(&positions[size_t(v) * 3], at, off[v]);
    uv[size_t(v) * 2] = at[0], uv[size_t(v) * 2 + 1] = at[1];
  }
  uint32_t least = ~0u, most = 0;
  for (size_t t = 0; t + 2 < triangles.size(); t += 3) {
    const uint32_t *i = &triangles[t];
    if (i[0] < low || i[1] < low || i[2] < low || std::max({i[0], i[1], i[2]}) - low >= count)
      continue;
    const uint32_t v[3] = {i[0] - low, i[1] - low, i[2] - low};
    bool apart = !cover.splashes.empty();
    for (const auto &s : cover.splashes) {
      const float reach = s.radius * 2;
      apart = apart && (std::max({uv[v[0] * 2], uv[v[1] * 2], uv[v[2] * 2]}) < s.u - reach ||
                        std::min({uv[v[0] * 2], uv[v[1] * 2], uv[v[2] * 2]}) > s.u + reach ||
                        std::max({uv[v[0] * 2 + 1], uv[v[1] * 2 + 1], uv[v[2] * 2 + 1]}) < s.v - reach);
    }
    for (int k = 0; k < 2; ++k)
      apart |= std::max({uv[v[0] * 2 + k], uv[v[1] * 2 + k], uv[v[2] * 2 + k]}) <= 0 ||
               std::min({uv[v[0] * 2 + k], uv[v[1] * 2 + k], uv[v[2] * 2 + k]}) >= 1;
    // Not what lies behind it (the back, another limb), or faces away.
    const float depth = (off[v[0]] + off[v[1]] + off[v[2]]) / 3;
    if (apart || std::fabs(depth) > cover.half * .7f)
      continue;
    const float *a = &positions[size_t(v[0]) * 3], *b = &positions[size_t(v[1]) * 3], *c = &positions[size_t(v[2]) * 3];
    float e[3], f[3];
    for (int k = 0; k < 3; ++k)
      e[k] = b[k] - a[k], f[k] = c[k] - a[k];
    const float n[3] = {e[1] * f[2] - e[2] * f[1], e[2] * f[0] - e[0] * f[2], e[0] * f[1] - e[1] * f[0]};
    const float length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (!(length > 1e-9f) ||
        winding * (n[0] * cover.normal[0] + n[1] * cover.normal[1] + n[2] * cover.normal[2]) < .15f * length)
      continue;
    out.indices.insert(out.indices.end(), i, i + 3);
    least = std::min({least, i[0], i[1], i[2]}), most = std::max({most, i[0], i[1], i[2]});
  }
  if (out.indices.empty())
    return out;
  out.low = least, out.count = most - least + 1;
  out.uv.assign(uv.begin() + size_t(least - low) * 2, uv.begin() + size_t(most - low + 1) * 2);
  return out;
}

std::vector<uint64_t> BodyBlood::sort(const std::vector<Piece> &pieces) {
  std::vector<uint64_t> out(pieces.size());
  uint64_t fresh = 0;
  std::vector<uint64_t> drawn;
  for (size_t i = 0; i < pieces.size(); ++i) {
    uint64_t name = 14695981039346656037ull;
    unsigned char bytes[sizeof(pieces[i].uv)];
    std::memcpy(bytes, pieces[i].uv, sizeof(bytes));
    for (unsigned char b : bytes)
      name = (name ^ b) * 1099511628211ull;
    auto found = m_pieces.find(name);
    if (found == m_pieces.end()) {
      if (!fresh) {
        fresh = m_next++;
        m_canvases[fresh].key = fresh;
      }
      found = m_pieces.emplace(name, fresh).first;
      m_canvases[fresh].pieces.push_back(name);
    }
    out[i] = found->second;
    if (std::find(drawn.begin(), drawn.end(), out[i]) == drawn.end())
      drawn.push_back(out[i]);
  }
  for (uint64_t key : drawn) {
    Canvas &canvas = m_canvases[key];
    canvas.unseen = 0;
    double size = 0, weight = 0, down[2] = {}, middle[3] = {};
    float low[2] = {1e9f, 1e9f}, high[2] = {-1e9f, -1e9f};
    for (int pass = 0; pass < 2 && !(weight > 0); ++pass) // (without any in the picture's middle, all of them)
      for (size_t i = 0; i < pieces.size(); ++i) {
        if (out[i] != key)
          continue;
        const auto &p = pieces[i];
        float centre[2] = {};
        for (int k = 0; k < 2; ++k)
          for (int c = 0; c < 3; ++c) {
            centre[k] += p.uv[c][k] / 3;
            low[k] = std::min(low[k], p.uv[c][k]), high[k] = std::max(high[k], p.uv[c][k]);
          }
        if (!pass && !(centre[0] > 0 && centre[0] < 1 && centre[1] > 0 && centre[1] < 1))
          continue;
        double e1[3], e2[3], a = 0, b = 0, c = 0;
        for (int k = 0; k < 3; ++k) {
          e1[k] = p.position[1][k] - p.position[0][k], e2[k] = p.position[2][k] - p.position[0][k];
          a += e1[k] * e1[k], b += e1[k] * e2[k], c += e2[k] * e2[k];
        }
        const double det = a * c - b * b;
        const double u1 = p.uv[1][0] - p.uv[0][0], v1 = p.uv[1][1] - p.uv[0][1], u2 = p.uv[2][0] - p.uv[0][0],
                     v2 = p.uv[2][1] - p.uv[0][1], across = std::fabs(u1 * v2 - u2 * v1);
        if (!(det > 1e-9) || !(across > 1e-9))
          continue;
        // Down (0, 0, -1) along the triangle, as so much of each edge; and what of the picture that crosses.
        const double g1 = -e1[2], g2 = -e2[2], s = (g1 * c - g2 * b) / det, t = (g2 * a - g1 * b) / det;
        const double area = std::sqrt(det), units = std::sqrt(area / across); // units for the whole picture
        size += area * units, weight += area;
        down[0] += area * (s * u1 + t * u2) * units, down[1] += area * (s * v1 + t * v2) * units;
        for (int k = 0; k < 3; ++k)
          middle[k] += area * (p.position[0][k] + p.position[1][k] + p.position[2][k]) / 3;
      }
    std::copy(low, low + 2, canvas.low);
    std::copy(high, high + 2, canvas.high);
    if (!(weight > 0))
      continue;
    canvas.radius = float(size / weight * .5);
    for (int k = 0; k < 3; ++k)
      canvas.middle[k] = float(middle[k] / weight);
    for (int k = 0; k < 2; ++k)
      canvas.down[k] = float(std::clamp(down[k] / weight, -1.0, 1.0));
  }
  return out;
}
BodyBlood::Canvas *BodyBlood::find(uint64_t key) {
  const auto found = m_canvases.find(key);
  return found == m_canvases.end() ? nullptr : &found->second;
}
std::vector<uint64_t> BodyBlood::update(double seconds) {
  std::vector<uint64_t> gone;
  for (auto &[key, canvas] : m_canvases)
    canvas.age += seconds, canvas.unseen += seconds;
  const auto drop = [&](std::map<uint64_t, Canvas>::iterator it) {
    if (it->second.handle)
      gone.push_back(it->second.handle);
    for (uint64_t piece : it->second.pieces)
      m_pieces.erase(piece);
    return m_canvases.erase(it);
  };
  for (auto it = m_canvases.begin(); it != m_canvases.end();)
    it = it->second.unseen > kKeep ? drop(it) : std::next(it);
  while (m_canvases.size() > kMost) // the longest unseen, or else the oldest
    drop(std::max_element(m_canvases.begin(), m_canvases.end(), [](const auto &a, const auto &b) {
      const double x = a.second.unseen > 1 ? a.second.unseen : 0, y = b.second.unseen > 1 ? b.second.unseen : 0;
      return x != y ? x < y : a.second.age < b.second.age;
    }));
  return gone;
}
void BodyBlood::clear() {
  m_canvases.clear();
  m_pieces.clear();
}

bool emberMaterial(const char *name) {
  static const std::string prefixes = [] {
    const char *v = std::getenv("OPENREMIX_PROXY_FLOW_EMBERS");
    return std::string(v && *v ? v : kDefaultEmbers);
  }();
  return matchesPrefixes(name, prefixes);
}

bool smokeMaterial(const char *name) {
  static const std::string prefixes = [] {
    const char *v = std::getenv("OPENREMIX_PROXY_FLOW_SMOKE");
    return std::string(v && *v ? v : kDefaultSmoke);
  }();
  return matchesPrefixes(name, prefixes);
}

bool flameMaterial(const char *name) {
  static const std::string prefixes = [] {
    const char *v = std::getenv("OPENREMIX_PROXY_FLOW_FLAMES");
    return std::string(v && *v ? v : kDefaultFlames);
  }();
  return matchesPrefixes(name, prefixes);
}

bool fireGlowMaterial(const char *name) { return matchesPrefixes(name, "sprites/light_ignorez"); }

bool bodyFlameMaterial(const char *name) {
  return matchesPrefixes(name, "particle/fire_burning_character/fire_burning_character");
}

bool fireSmokeMaterial(const char *name) {
  static const std::string prefixes = [] {
    const char *v = std::getenv("OPENREMIX_PROXY_FLOW_FIRE_SMOKE");
    return std::string(v && *v ? v : kDefaultFireSmoke);
  }();
  return matchesPrefixes(name, prefixes);
}

std::vector<SpriteSource> spriteSources(const particles::Vertex *vertices, uint32_t count,
                                        const float (*toWorld)[4], float gain, bool fire, bool useAlpha, bool unseen) {
  std::vector<SpriteSource> out;
  if (!vertices || !count)
    return out;
  const uint32_t per = count % 4 == 0 ? 4 : count;
  for (uint32_t first = 0; first + per <= count; first += per) {
    float low[3] = {1e30f, 1e30f, 1e30f}, high[3] = {-1e30f, -1e30f, -1e30f};
    float brightness = 0, alpha = 0;
    bool valid = true;
    for (uint32_t i = first; i < first + per; ++i) {
      const auto &v = vertices[i];
      float p[3];
      for (int r = 0; r < 3; ++r)
        p[r] = toWorld ? toWorld[r][0] * v.position[0] + toWorld[r][1] * v.position[1] + toWorld[r][2] * v.position[2] +
                             toWorld[r][3]
                       : v.position[r];
      for (int r = 0; r < 3; ++r) {
        valid &= std::isfinite(p[r]);
        low[r] = std::min(low[r], p[r]), high[r] = std::max(high[r], p[r]);
      }
      // D3DCOLOR: B, G, R, A in memory; sRGB-encoded rgb. Rec. 709 luminance.
      const float red = std::pow(float((v.color >> 16) & 255) / 255, 2.2f);
      const float green = std::pow(float((v.color >> 8) & 255) / 255, 2.2f);
      const float blue = std::pow(float(v.color & 255) / 255, 2.2f);
      brightness += (.2126f * red + .7152f * green + .0722f * blue) / float(per);
      alpha += float(v.color >> 24) / 255 / float(per);
    }
    if (!valid)
      continue;
    SpriteSource source;
    float extent = 0;
    for (int r = 0; r < 3; ++r) {
      source.position[r] = (low[r] + high[r]) * .5f;
      extent = std::max(extent, (high[r] - low[r]) * .5f);
    }
    // A camera-facing square's widest axis spans its side (or its diagonal,
    // turned): half its size is about the half extent.
    source.radius = extent;
    source.density = fire ? brightness * std::max(gain, 1.f) * (useAlpha ? alpha : 1.f) : alpha;
    source.density = std::min(source.density, 4.f);
    source.shade = std::min(brightness * std::max(gain, 1.f), 1.f);
    if (source.radius > 0 && (unseen || source.density > 1e-3f))
      out.push_back(source);
  }
  return out;
}

uint64_t ExplosionTracker::groupAt(const float position[3]) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  for (auto it = m_recent.rbegin(); it != m_recent.rend(); ++it)
    if (it->groupUntil > m_time && distanceSquared(it->position, position) < 4 * it->radius * it->radius)
      return it->group;
  return 0;
}

bool ExplosionTracker::startedAt(const float position[3], uint64_t &group) const {
  if ((group = groupAt(position)))
    return true;
  std::lock_guard<std::mutex> lock(m_mutex);
  for (const auto &n : m_drawn)
    if (distanceSquared(n.position, position) < m_settings.materialReach * m_settings.materialReach)
      return true;
  return false;
}

bool ExplosionTracker::pending() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return !m_candidates.empty() || !m_clusters.empty() || !m_notes.empty();
}

bool ExplosionTracker::active() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  for (const auto &r : m_recent)
    if (r.groupUntil > m_time)
      return true;
  return false;
}

void ExplosionTracker::noteMaterial(const float position[3], float extent) {
  if (!std::isfinite(position[0]) || !std::isfinite(position[1]) || !std::isfinite(position[2]))
    return;
  std::lock_guard<std::mutex> lock(m_mutex);
  if (m_notes.size() < 256)
    m_notes.push_back({{position[0], position[1], position[2]}, std::isfinite(extent) ? extent : 0.f});
}

bool ExplosionTracker::cooling(const float position[3], bool light) const {
  // (`until` is cooldownSeconds after the explosion.)
  const double left = light ? m_settings.cooldownSeconds - m_settings.repeatSeconds : 0;
  for (const auto &r : m_recent)
    if (r.until - left > m_time && distanceSquared(r.position, position) < m_settings.cooldownDistance * m_settings.cooldownDistance)
      return true;
  return false;
}

void ExplosionTracker::log(uint64_t frame, std::string what) {
  m_decisions.push_back({frame, std::move(what)});
  if (m_decisions.size() > 64)
    m_decisions.erase(m_decisions.begin());
}

std::vector<Explosion> ExplosionTracker::update(uint64_t frame, double seconds, const std::vector<DLightSample> &dlights) {
  std::lock_guard<std::mutex> lock(m_mutex);
  m_time += std::max(seconds, 0.0);
  std::vector<Explosion> out;
  const auto &s = m_settings;
  char line[256];
  m_drawn = m_notes;
  auto confirm = [&](const float position[3], float radius, uint64_t light, const char *why) {
    Explosion e;
    std::copy(position, position + 3, e.position);
    e.radius = radius;
    // A grenade's dlight is about 300 units wide, its fireball about 150.
    e.energy = std::clamp(radius / s.defaultRadius, .3f, 4.f);
    e.light = light;
    e.group = m_nextGroup++;
    out.push_back(e);
    m_recent.push_back({{position[0], position[1], position[2]}, radius, m_time + s.cooldownSeconds,
                        m_time + std::max(s.groupSeconds, s.cooldownSeconds), e.group});
    ++m_confirmed;
    std::snprintf(line, sizeof(line), "explosion at (%.0f %.0f %.0f) radius %.0f energy %.2f: %s", position[0],
                  position[1], position[2], radius, e.energy, why);
    log(frame, line);
  };
  m_recent.erase(std::remove_if(m_recent.begin(), m_recent.end(), [&](const Recent &r) { return r.groupUntil <= m_time; }),
                 m_recent.end());

  // New warm, wide dlights.
  std::vector<uint64_t> present;
  present.reserve(dlights.size());
  for (const auto &d : dlights) {
    present.push_back(d.hash);
    if (std::find(m_previous.begin(), m_previous.end(), d.hash) != m_previous.end())
      continue;
    const float red = d.color[0];
    if (!(d.radius >= s.candidateRadius) || !(red > 0) || d.color[1] > red * 1.05f || d.color[2] > red * s.warmth)
      continue;
    m_candidates.push_back({d, 0});
  }
  // The runtime lights what lights an explosion: the dlights within a recent
  // one's reach, while they last.
  m_replaced.clear();

  // Candidates confirmed by a material within their radius.
  for (auto it = m_candidates.begin(); it != m_candidates.end();) {
    bool matched = false;
    for (const auto &n : m_notes)
      if (distanceSquared(n.position, it->light.position) < it->light.radius * it->light.radius) {
        matched = true;
        break;
      }
    if (matched) {
      if (!cooling(it->light.position, true))
        confirm(it->light.position, std::clamp(it->light.radius * .5f, 64.f, 600.f), it->light.hash, "dlight and material");
      // Its materials belong to it.
      const float reach = std::max(it->light.radius, s.materialReach);
      m_notes.erase(std::remove_if(m_notes.begin(), m_notes.end(),
                                   [&](const Note &n) { return distanceSquared(n.position, it->light.position) < reach * reach; }),
                    m_notes.end());
      it = m_candidates.erase(it);
      continue;
    }
    if (++it->frames >= s.confirmFrames) {
      std::snprintf(line, sizeof(line), "dlight at (%.0f %.0f %.0f) radius %.0f: no explosion material (a muzzle flash?)",
                    it->light.position[0], it->light.position[1], it->light.position[2], it->light.radius);
      log(frame, line);
      it = m_candidates.erase(it);
      continue;
    }
    ++it;
  }

  // Materials alone: clusters seen confirmFrames frames in a row.
  for (auto &c : m_clusters)
    c.seenThisFrame = false;
  for (const auto &n : m_notes) {
    if (cooling(n.position))
      continue; // a recent explosion's own sprites
    Cluster *near = nullptr;
    for (auto &c : m_clusters) {
      const float centre[3] = {c.centre(0), c.centre(1), c.centre(2)};
      if (distanceSquared(centre, n.position) < s.materialReach * s.materialReach) {
        near = &c;
        break;
      }
    }
    if (!near) {
      m_clusters.emplace_back();
      near = &m_clusters.back();
    }
    for (int a = 0; a < 3; ++a)
      near->sum[a] += n.position[a];
    near->extent = std::max(near->extent, n.extent);
    ++near->draws;
    near->seenThisFrame = true;
  }
  for (auto it = m_clusters.begin(); it != m_clusters.end();) {
    if (!it->seenThisFrame) {
      it = m_clusters.erase(it);
      continue;
    }
    if (++it->frames >= s.confirmFrames) {
      const float centre[3] = {it->centre(0), it->centre(1), it->centre(2)};
      if (!cooling(centre))
        confirm(centre, std::clamp(it->extent > 0 ? it->extent : s.defaultRadius, 64.f, 600.f), 0, "material alone");
      it = m_clusters.erase(it);
      continue;
    }
    ++it;
  }
  m_notes.clear();

  for (const auto &d : dlights)
    for (const auto &r : m_recent)
      if (distanceSquared(d.position, r.position) < std::max(r.radius * 2, s.cooldownDistance) *
                                                        std::max(r.radius * 2, s.cooldownDistance) &&
          d.color[0] > 0 && d.color[2] <= d.color[0] * s.warmth) {
        m_replaced.push_back(d.hash);
        break;
      }
  m_previous.swap(present);
  return out;
}

bool ExplosionTracker::replacedLight(uint64_t hash) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return std::find(m_replaced.begin(), m_replaced.end(), hash) != m_replaced.end();
}

std::vector<Decision> ExplosionTracker::decisions() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return m_decisions;
}

namespace {
// Which of a fire's sprites are its base: a sprite above another of the fire is
// one the engine let rise, which the simulation's flames do themselves.
// `beside`: how far aside that other may be, over the larger one's reach.
std::vector<bool> risen(const std::vector<SpriteSource> &sprites, float beside) {
  std::vector<bool> out(sprites.size());
  // The sprites by columns as wide as the largest reaches: only a column's
  // neighbours can lie below.
  float widest = 1;
  for (const auto &p : sprites)
    widest = std::max(widest, p.radius);
  const auto key = [](int x, int y) { return uint64_t(uint32_t(x)) << 32 | uint32_t(y); };
  const auto column = [&](float v) { return int(std::floor(std::clamp(v / widest, -1e8f, 1e8f))); };
  std::unordered_map<uint64_t, std::vector<uint32_t>> columns;
  for (size_t i = 0; i < sprites.size(); ++i)
    columns[key(column(sprites[i].position[0]), column(sprites[i].position[1]))].push_back(uint32_t(i));
  for (size_t i = 0; i < sprites.size(); ++i) {
    const auto &p = sprites[i];
    const int x = column(p.position[0]), y = column(p.position[1]);
    for (int at = 0; at < 9 && !out[i]; ++at) {
      const auto it = columns.find(key(x + at % 3 - 1, y + at / 3 - 1));
      if (it == columns.end())
        continue;
      out[i] = std::any_of(it->second.begin(), it->second.end(), [&](uint32_t j) {
        const auto &q = sprites[j];
        const float dx = p.position[0] - q.position[0], dy = p.position[1] - q.position[1];
        const float reach = std::max(p.radius, q.radius);
        return p.position[2] - q.position[2] > .75f * reach && dx * dx + dy * dy < reach * reach * beside * beside;
      });
    }
  }
  return out;
}

// A fire's sprites as at most `most` flames: merged on a grid that coarsens
// until they fit. Those that rose count for little. A fire on much ground has
// more flames, each as wide as what it stands for, so that it burns all over;
// what rose there counts for nothing. A burning model's sprites are all on its surface: each counts, on a
// finer grid (merged across the model they would burn inside it).
void addFlames(std::vector<FlameSource> &out, const std::vector<SpriteSource> &sprites, const FireSettings &s,
               uint64_t group, bool body) {
  float low[2] = {1e30f, 1e30f}, high[2] = {-1e30f, -1e30f};
  for (const auto &p : sprites)
    for (int a = 0; a < 2; ++a)
      low[a] = std::min(low[a], p.position[a]), high[a] = std::max(high[a], p.position[a]);
  const float ground = sprites.empty() ? 0.f : std::max(high[0] - low[0], 1.f) * std::max(high[1] - low[1], 1.f);
  const bool large = !body && ground > s.largeGround;
  const uint32_t most = std::max(
      body ? s.maxBodyFlames
           : uint32_t(std::clamp(float(s.maxFlames) * ground / s.largeGround, float(s.maxFlames), float(s.maxLargeFlames))),
      1u);
  // (On uneven ground what burns higher up is no flame of what burns below.)
  const std::vector<bool> above = body ? std::vector<bool>(sprites.size()) : risen(sprites, large ? .4f : 1.f);
  for (float cell = body ? 10.f : 16.f; cell < 4096; cell *= body ? 1.2f : large ? 1.25f : 1.5f) {
    struct Sum {
      int32_t at[3];
      double weight = 0, position[3] = {}, square[2] = {}, radius = 0, strength = 0;
    };
    std::vector<Sum> sums;
    bool fits = true;
    for (size_t i = 0; i < sprites.size() && fits; ++i) {
      if (above[i] && large)
        continue;
      const auto &p = sprites[i];
      int32_t at[3];
      for (int a = 0; a < 3; ++a)
        at[a] = int32_t(std::floor(p.position[a] / cell));
      auto it = std::find_if(sums.begin(), sums.end(), [&](const Sum &sum) { return std::equal(at, at + 3, sum.at); });
      if (it == sums.end()) {
        if (sums.size() >= most) {
          fits = false;
          break;
        }
        sums.push_back({{at[0], at[1], at[2]}});
        it = sums.end() - 1;
      }
      const double counts = above[i] ? .15 : 1, w = counts * std::max(p.density, .01f);
      it->weight += w;
      for (int a = 0; a < 3; ++a)
        it->position[a] += w * p.position[a];
      for (int a = 0; a < 2; ++a)
        it->square[a] += w * p.position[a] * p.position[a];
      it->radius += w * p.radius;
      it->strength = std::max(it->strength, counts * std::min(p.density * 2, 1.f));
    }
    if (!fits)
      continue;
    for (const auto &sum : sums) {
      FlameSource f;
      for (int a = 0; a < 3; ++a)
        f.position[a] = float(sum.position[a] / sum.weight);
      // (A flame sprite's fire stands on its lower half.)
      f.position[2] -= float(sum.radius / sum.weight) * (body ? 0.f : s.drop);
      f.radius = float(sum.radius / sum.weight) * (body ? s.bodyScale : s.flameScale);
      if (large) {
        double spread = 0;
        for (int a = 0; a < 2; ++a)
          spread += std::max(sum.square[a] / sum.weight - double(f.position[a]) * f.position[a], 0.);
        f.radius = std::max(f.radius, std::min(f.radius * .5f + float(std::sqrt(spread)), cell * .6f));
      }
      f.density = float(sum.strength) * (body ? s.bodyStrength : large ? s.largeStrength : 1.f);
      f.group = group;
      if (f.density > .01f)
        out.push_back(f);
    }
    break;
  }
}
std::vector<FlameSource> flamesOf(const std::vector<SpriteSource> &sprites, const FireSettings &s, uint64_t group) {
  std::vector<SpriteSource> kinds[2];
  for (const auto &p : sprites)
    kinds[p.body].push_back(p);
  std::vector<FlameSource> out;
  addFlames(out, kinds[0], s, group, false);
  addFlames(out, kinds[1], s, group, true);
  return out;
}
} // namespace

float FireTracker::beside(const Fire &fire, const float position[3]) const {
  float d2 = 0;
  for (int a = 0; a < 3; ++a) {
    const float d = std::max({fire.low[a] - position[a], position[a] - fire.high[a], 0.f});
    d2 += d * d;
  }
  return std::sqrt(d2);
}

float FireTracker::ahead(const Fire &fire, const float position[3]) const {
  const float *v = fire.velocity;
  if (v[0] * v[0] + v[1] * v[1] + v[2] * v[2] < m_settings.slowest * m_settings.slowest)
    return beside(fire, position);
  Fire swept = fire;
  for (int a = 0; a < 3; ++a) {
    // (Half as far again: frames differ, and it may still gain speed.)
    const float way = v[a] * float(m_seconds) * 1.5f;
    (way < 0 ? swept.low : swept.high)[a] += way;
  }
  return beside(swept, position);
}

float FireTracker::flight(double seconds) const {
  return m_settings.reach + m_settings.fastest * float(std::clamp(seconds, 1 / 60., .1)) * 1.5f;
}

namespace {
bool seen(const SpriteSource &p) { return p.density > 1e-3f; }
constexpr double kSpriteSeconds = 1.2; // as long as a flame's sprite lasts
constexpr float kBeside = 24;          // units: from a prop's box, its own sprites
} // namespace

void FireTracker::noteProps(const std::vector<burning_props::Prop> &props) {
  std::lock_guard<std::mutex> lock(m_mutex);
  m_noted = props;
}

void FireTracker::moveProps(double seconds) {
  std::vector<Burning> now;
  now.reserve(m_noted.size());
  for (const auto &prop : m_noted) {
    const auto last = std::find_if(m_props.begin(), m_props.end(), [&](const Burning &b) { return b.prop.id == prop.id; });
    Burning b = last != m_props.end() ? *last : Burning{};
    for (auto &at : b.way)
      at.age += seconds;
    b.sinceMoved += seconds;
    if (last != m_props.end() && seconds > 0) {
      float length = 0;
      for (int a = 0; a < 3; ++a)
        b.step[a] = prop.centre[a] - b.prop.centre[a], length += b.step[a] * b.step[a];
      if (std::sqrt(length) > m_settings.fastest * float(seconds) * 1.5f + 64) {
        // Put elsewhere: no movement.
        b.way.clear();
        std::fill(b.velocity, b.velocity + 3, 0.f);
      } else {
        const float share = float(1 - std::exp(-seconds / .03));
        for (int a = 0; a < 3; ++a)
          b.velocity[a] += (b.step[a] / float(seconds) - b.velocity[a]) * share;
      }
      b.speed = std::sqrt(b.velocity[0] * b.velocity[0] + b.velocity[1] * b.velocity[1] + b.velocity[2] * b.velocity[2]);
      if (b.speed > m_settings.slowest)
        b.sinceMoved = 0;
    } else
      std::fill(b.step, b.step + 3, 0.f);
    b.prop = prop;
    // (One older than any sprite stays: the way begins there.)
    while (b.way.size() > 1 && b.way[1].age > kSpriteSeconds)
      b.way.erase(b.way.begin());
    // (A few points of it: what is between them is looked up.)
    if (b.way.empty() || distanceSquared(b.way.back().centre, prop.centre) > 48 * 48) {
      Burning::At at;
      std::copy(prop.centre, prop.centre + 3, at.centre);
      b.way.push_back(at);
    }
    now.push_back(std::move(b));
  }
  m_props.swap(now);
}

float FireTracker::bornAt(const Burning &b, const float p[3]) {
  constexpr float kRise = 130; // units/s, at most
  float nearest = -1;
  for (size_t i = 0; i < b.way.size(); ++i) {
    // The nearest of the way from here to the next, or to where it is.
    const auto &from = b.way[i];
    const float *const to = i + 1 < b.way.size() ? b.way[i + 1].centre : b.prop.centre;
    float along = 0, length = 0;
    for (int a = 0; a < 2; ++a)
      along += (p[a] - from.centre[a]) * (to[a] - from.centre[a]), length += (to[a] - from.centre[a]) * (to[a] - from.centre[a]);
    along = length > 1 ? std::clamp(along / length, 0.f, 1.f) : 1;
    bool inside = true;
    float beside = 0;
    for (int a = 0; a < 3 && inside; ++a) {
      const float d = p[a] - (from.centre[a] + (to[a] - from.centre[a]) * along);
      inside = d > -b.prop.half[a] - kBeside && d < b.prop.half[a] + kBeside + (a == 2 ? kRise * float(std::min(from.age, kSpriteSeconds)) : 0);
      beside += a < 2 ? d * d : 0;
    }
    if (inside && (nearest < 0 || beside < nearest))
      nearest = beside;
  }
  return nearest;
}

const FireTracker::Burning *FireTracker::propOf(uint64_t group, size_t *of) const {
  const Burning *one = nullptr;
  size_t count = 0;
  for (const auto &b : m_props)
    if (b.fire == group)
      one = &b, ++count;
  if (of)
    *of = count;
  return count == 1 ? one : nullptr;
}

bool FireTracker::noteFlames(const std::vector<SpriteSource> &sprites) {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (sprites.empty())
    return false;
  float mean[3] = {};
  for (const auto &p : sprites)
    for (int a = 0; a < 3; ++a)
      mean[a] += p.position[a] / float(sprites.size());
  for (const auto &p : sprites)
    if (m_sprites.size() < 4096)
      m_sprites.push_back(p);
  const bool room = m_taken < m_settings.maxFires;
  // Of props whose fires it shows: theirs, however far those left them.
  std::vector<const Burning *> known;
  for (const auto &b : m_props)
    if (std::any_of(m_fires.begin(), m_fires.end(), [&](const Fire &f) { return f.shown && f.group == b.fire; }))
      known.push_back(&b);
  if (!known.empty() && size_t(std::count_if(sprites.begin(), sprites.end(), [&](const SpriteSource &p) {
                          return std::any_of(known.begin(), known.end(), [&](const Burning *b) { return bornAt(*b, p.position) >= 0; });
                        })) * 2 > sprites.size())
    return true;
  for (const auto &f : m_fires)
    if (ahead(f, mean) < m_settings.reach && (f.shown || (room && f.young && !f.taken && f.age < kUndecided)))
      return true;
  for (const auto &f : m_fires)
    if (beside(f, mean) < m_settings.reach)
      return false;
  // Where none was: one of the runtime's, thrown (update tells; a fire that
  // only began beside it is known by the next frame).
  for (const auto &f : m_fires)
    if (f.shown && beside(f, mean) < flight(m_seconds))
      return true;
  // Nobody's: a new fire, or one that comes into view.
  return room && std::count_if(sprites.begin(), sprites.end(), seen) < kBurning &&
         distanceSquared(mean, m_eye) < m_settings.farthest * m_settings.farthest;
}

bool FireTracker::ownsSmoke(const float p[3]) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  return smokeOf(p);
}

bool FireTracker::ownsSmoke(const std::vector<SpriteSource> &puffs) const {
  std::lock_guard<std::mutex> lock(m_mutex);
  size_t own = 0;
  for (const auto &p : puffs)
    own += p.radius < kFogRadius && smokeOf(p.position);
  return own * 2 > puffs.size();
}

// Finds a fire's newest sprites, those where none was a moment ago, and from
// them whether it flies, where it is and how fast.
void FireTracker::fly(Fire &f, const std::vector<SpriteSource> &sprites, double seconds) const {
  const auto &s = m_settings;
  constexpr double kMoment = .025, kKept = .1; // s
  constexpr float kApart = 8, kRise = 100;     // units, units/s: a sprite's own way
  for (auto &p : f.past)
    p.age += seconds;
  f.landed += seconds;
  f.sinceLeap += seconds;
  // The youngest that is old enough; at few frames a second the last one.
  const Fire::Past *then = nullptr;
  for (const auto &p : f.past)
    if (p.age >= kMoment)
      then = &p;
  if (then && then->age < 4 * kKept) {
    const float apart = kApart + kRise * float(then->age);
    float middle[3] = {};
    uint32_t count = 0;
    for (const auto &p : sprites) {
      if (std::any_of(then->at.begin(), then->at.end(),
                      [&](const auto &q) { return distanceSquared(q.data(), p.position) < apart * apart; }))
        continue;
      for (int a = 0; a < 3; ++a)
        middle[a] += p.position[a];
      ++count;
    }
    if (count >= 2) {
      float outside = 0, beyond[3];
      for (int a = 0; a < 3; ++a) {
        middle[a] /= float(count);
        beyond[a] = std::min(middle[a] - then->low[a], 0.f) + std::max(middle[a] - then->high[a], 0.f);
        outside += beyond[a] * beyond[a];
      }
      // They were born all along the last moment's way: the prop is at its end.
      float velocity[3], speed = 0;
      const float *from = f.headKnown ? f.head : f.mean;
      for (int a = 0; a < 3; ++a) {
        velocity[a] = seconds > 0 ? (middle[a] - from[a]) / float(seconds) : 0;
        speed += velocity[a] * velocity[a];
      }
      speed = std::sqrt(speed);
      if (!f.flying && (!f.young || f.age >= s.spreadSeconds) && outside > 8 * 8 && std::sqrt(outside) > s.flying * .4f * float(then->age)) {
        // Once is no flight: a flame is born where the others have just risen
        // from. A prop's are beyond them again a moment later, on the same way.
        float way = 0, length = 0;
        for (int a = 0; a < 3; ++a)
          way += (middle[a] - f.leapt[a]) * f.leap[a], length += f.leap[a] * f.leap[a];
        if (f.sinceLeap > 4 * kKept) {
          std::copy(middle, middle + 3, f.leapt), std::copy(beyond, beyond + 3, f.leap);
          f.sinceLeap = 0;
        } else if (f.sinceLeap >= kMoment) {
          if (way > s.flying * .4f * float(f.sinceLeap) * std::sqrt(length)) {
            f.flying = true, f.slow = 0;
            for (int a = 0; a < 3; ++a)
              f.headVelocity[a] = std::clamp((middle[a] - f.leapt[a]) / float(f.sinceLeap), -s.fastest, s.fastest);
            f.sinceLeap = 1e9;
          } else { // (another way: it may begin here)
            std::copy(middle, middle + 3, f.leapt), std::copy(beyond, beyond + 3, f.leap);
            f.sinceLeap = 0;
          }
        }
      } else if (f.flying && f.headKnown) {
        const float share = float(1 - std::exp(-seconds / .05));
        for (int a = 0; a < 3; ++a)
          f.headVelocity[a] += (std::clamp(velocity[a], -s.fastest, s.fastest) - f.headVelocity[a]) * share;
      }
      std::copy(middle, middle + 3, f.head);
      f.headKnown = f.flying;
    } else if (f.flying) {
      // None born: it is taken to go on, more slowly.
      const float share = float(std::exp(-seconds / .06));
      for (int a = 0; a < 3; ++a)
        f.head[a] += f.headVelocity[a] * float(seconds) * .5f, f.headVelocity[a] *= share;
    }
    if (f.flying) {
      const float *v = f.headVelocity;
      const bool fast = v[0] * v[0] + v[1] * v[1] + v[2] * v[2] > s.flying * s.flying * .25f;
      f.slow = fast ? 0 : f.slow + seconds;
      f.landed = 0;
      if (f.slow > .1)
        f.flying = f.headKnown = false;
    }
  }
  Fire::Past now;
  now.at.reserve(sprites.size());
  std::copy(sprites[0].position, sprites[0].position + 3, now.low);
  std::copy(sprites[0].position, sprites[0].position + 3, now.high);
  for (const auto &p : sprites) {
    now.at.push_back({p.position[0], p.position[1], p.position[2]});
    for (int a = 0; a < 3; ++a)
      now.low[a] = std::min(now.low[a], p.position[a]), now.high[a] = std::max(now.high[a], p.position[a]);
  }
  while (f.past.size() > 1 && f.past[1].age >= kMoment)
    f.past.erase(f.past.begin());
  f.past.push_back(std::move(now));
}

bool FireTracker::smokeOf(const float p[3]) const {
  for (const auto &f : m_fires) {
    if (!f.shown)
      continue;
    const float base[3] = {p[0], p[1], std::clamp(p[2], f.low[2], f.high[2])};
    if (ahead(f, base) < m_settings.smokeReach && p[2] > f.low[2] - m_settings.smokeReach &&
        p[2] < f.high[2] + m_settings.smokeHeight)
      return true;
  }
  // Where one was a moment ago: thrown, it leaves its smoke behind.
  for (const auto &t : m_trail) {
    const float d[2] = {p[0] - t.position[0], p[1] - t.position[1]};
    if (d[0] * d[0] + d[1] * d[1] < t.reach * t.reach && p[2] > t.position[2] - t.reach &&
        p[2] < t.position[2] + t.reach + m_settings.smokeHeight)
      return true;
  }
  return false;
}

bool FireTracker::ownsLight(const float position[3], const float color[3]) const {
  if (!(color[0] > 0) || color[1] > color[0] * 1.05f || color[2] > color[0] * .8f)
    return false;
  std::lock_guard<std::mutex> lock(m_mutex);
  for (const auto &f : m_fires)
    if (f.warm && ahead(f, position) < m_settings.reach)
      return true;
  return false;
}

std::vector<FlameSource> FireTracker::update(double seconds, const Camera &camera) {
  std::lock_guard<std::mutex> lock(m_mutex);
  seconds = std::max(seconds, 0.0);
  m_seconds = std::min(seconds, .1);
  const auto &s = m_settings;
  auto distance = [&](const Fire &f) { return beside(f, camera.eye); };
  // The sprites to their fires: a known one's within reach, else a new one's.
  std::vector<std::vector<SpriteSource>> of(m_fires.size());
  const size_t known = m_fires.size();
  std::vector<Fire> grown = m_fires; // new fires' bounds grow as their sprites are met
  moveProps(seconds);
  // What moves has a fire of its own: the one it had to itself, or, thrown out
  // of a pile that burns, a new one.
  std::vector<std::pair<const Burning *, size_t>> burning; // and those at rest, with their fires
  for (auto &b : m_props) {
    size_t others = 0;
    propOf(b.fire, &others);
    size_t own = 0;
    while (own < grown.size() && grown[own].group != b.fire)
      ++own;
    if (b.sinceMoved < kSpriteSeconds && (own == grown.size() || others > 1)) {
      // (Slowly: once it is clear of the others.)
      const bool clear = std::none_of(m_props.begin(), m_props.end(), [&](const Burning &o) {
        float gap = 0;
        for (int a = 0; a < 3; ++a)
          gap = std::max(gap, std::fabs(o.prop.centre[a] - b.prop.centre[a]) - o.prop.half[a] - b.prop.half[a]);
        return &o != &b && o.fire == b.fire && gap < s.reach * .4f;
      });
      if ((b.speed >= s.flying * .4f || (others > 1 && clear)) && grown.size() < 64) {
        Fire f;
        f.group = b.fire = m_nextGroup++;
        for (int a = 0; a < 3; ++a)
          f.low[a] = b.prop.centre[a] - b.prop.half[a], f.high[a] = b.prop.centre[a] + b.prop.half[a];
        own = grown.size();
        grown.push_back(f);
        of.emplace_back();
      }
    }
    if (own < grown.size())
      burning.push_back({&b, own});
  }
  const size_t split = grown.size(); // from `known` to here: those of a prop
  for (const auto &p : m_sprites) {
    size_t born = grown.size();
    float least = 1e30f;
    for (const auto &[prop, fire] : burning)
      if (const float d = bornAt(*prop, p.position); d >= 0 && d < least)
        least = d, born = fire;
    if (born < grown.size()) {
      of[born].push_back(p);
      continue;
    }
    size_t best = grown.size();
    float nearest = s.reach;
    for (size_t i = 0; i < grown.size(); ++i) {
      const float d = i < known ? ahead(grown[i], p.position) : beside(grown[i], p.position);
      if (d < nearest)
        nearest = d, best = i;
    }
    if (best == grown.size()) {
      if (grown.size() >= 64)
        continue;
      Fire f;
      f.group = m_nextGroup++;
      std::copy(p.position, p.position + 3, f.low);
      std::copy(p.position, p.position + 3, f.high);
      grown.push_back(f);
      of.emplace_back();
    }
    of[best].push_back(p);
    if (best >= known)
      for (int a = 0; a < 3; ++a) {
        grown[best].low[a] = std::min(grown[best].low[a], p.position[a]);
        grown[best].high[a] = std::max(grown[best].high[a], p.position[a]);
      }
  }
  m_sprites.clear();
  // One the runtime shows whose sprites are gone, and new ones within its
  // flight: it was thrown, and stays the fire it was.
  std::vector<bool> thrown(grown.size());
  std::fill(thrown.begin() + ptrdiff_t(known), thrown.begin() + ptrdiff_t(split), true);
  for (size_t i = 0; i < known; ++i) {
    if (propOf(grown[i].group) || !grown[i].shown || grown[i].unseen > 0 || !of[i].empty())
      continue;
    size_t best = grown.size();
    float nearest = flight(seconds);
    for (size_t j = split; j < grown.size(); ++j) {
      const float centre[3] = {grown[j].centre(0), grown[j].centre(1), grown[j].centre(2)};
      const float d = beside(grown[i], centre);
      if (!of[j].empty() && d < nearest)
        nearest = d, best = j;
    }
    if (best < grown.size())
      of[i].swap(of[best]);
  }
  // New ones beside the sprites it has now are its own as well; what else is
  // new within its flight was left on its way, and the runtime's at once.
  for (size_t i = 0; i < known; ++i) {
    if (!grown[i].shown || grown[i].unseen > 0 || of[i].empty())
      continue;
    Fire now;
    std::copy(of[i][0].position, of[i][0].position + 3, now.low);
    std::copy(of[i][0].position, of[i][0].position + 3, now.high);
    for (const auto &p : of[i])
      for (int a = 0; a < 3; ++a)
        now.low[a] = std::min(now.low[a], p.position[a]), now.high[a] = std::max(now.high[a], p.position[a]);
    for (size_t j = split; j < grown.size(); ++j) {
      if (of[j].empty())
        continue;
      if (std::any_of(of[j].begin(), of[j].end(), [&](const SpriteSource &p) { return beside(now, p.position) < s.reach; })) {
        of[i].insert(of[i].end(), of[j].begin(), of[j].end());
        of[j].clear();
        continue;
      }
      const float centre[3] = {grown[j].centre(0), grown[j].centre(1), grown[j].centre(2)};
      thrown[j] = thrown[j] || beside(grown[i], centre) < flight(seconds);
    }
  }
  for (size_t j = grown.size(); j-- > known;)
    if (of[j].empty())
      grown.erase(grown.begin() + ptrdiff_t(j)), of.erase(of.begin() + ptrdiff_t(j)), thrown.erase(thrown.begin() + ptrdiff_t(j));
  m_fires.swap(grown);
  // Those yet without a fire: the one that burns at them.
  for (auto &b : m_props) {
    if (std::any_of(m_fires.begin(), m_fires.end(), [&](const Fire &f) { return f.group == b.fire; }))
      continue;
    b.fire = 0;
    size_t most = 0;
    for (size_t i = 0; i < m_fires.size(); ++i) {
      const size_t count = size_t(std::count_if(of[i].begin(), of[i].end(), [&](const auto &p) { return bornAt(b, p.position) >= 0; }));
      if (count > most)
        most = count, b.fire = m_fires[i].group;
    }
  }
  for (size_t i = 0; i < m_fires.size(); ++i) {
    auto &f = m_fires[i];
    size_t props = 0;
    const Burning *const prop = propOf(f.group, &props);
    f.sprites = uint32_t(std::count_if(of[i].begin(), of[i].end(), seen));
    f.age += i < known ? seconds : 0;
    if (i >= known)
      f.young = f.sprites < kBurning || thrown[i];
    f.held = false;
    if (of[i].empty()) {
      f.unseen += seconds;
      if (prop) // it goes along
        for (int a = 0; a < 3; ++a) {
          f.low[a] += prop->step[a], f.high[a] += prop->step[a], f.mean[a] += prop->step[a], f.head[a] = prop->prop.centre[a];
          for (auto &flame : f.flames)
            flame.position[a] += prop->step[a], flame.velocity[a] = prop->speed > s.slowest ? prop->velocity[a] : 0;
        }
      continue;
    }
    float mean[3] = {};
    for (const auto &p : of[i])
      for (int a = 0; a < 3; ++a)
        mean[a] += p.position[a] / float(of[i].size());
    if (f.unseen > 0)
      f.past.clear(), f.flying = f.headKnown = false;
    if (props) {
      f.past.clear();
      f.landed += seconds;
      f.flying = prop && prop->speed > s.flying * (f.flying ? .3f : .5f);
      if (prop) {
        std::copy(prop->prop.centre, prop->prop.centre + 3, f.head);
        std::copy(prop->velocity, prop->velocity + 3, f.headVelocity);
        f.landed = prop->speed > s.slowest ? 0 : f.landed;
      }
      f.headKnown = f.flying;
    } else
      fly(f, of[i], seconds);
    // (Those yet to fade in told where it is; they burn once they are seen.)
    of[i].erase(std::remove_if(of[i].begin(), of[i].end(), [](const SpriteSource &p) { return !seen(p); }), of[i].end());
    if (of[i].empty()) {
      f.unseen += seconds;
      continue;
    }
    if (prop && prop->speed > s.slowest)
      std::copy(prop->velocity, prop->velocity + 3, f.velocity);
    else if (props || i >= known || f.unseen > 0)
      std::fill(f.velocity, f.velocity + 3, 0.f);
    else if (seconds > 0) {
      // Sprites come and go: their mean jitters, so its speed is smoothed.
      const float share = float(1 - std::exp(-seconds / .12));
      for (int a = 0; a < 3; ++a)
        if (!f.young || f.age >= (a == 2 ? s.riseSeconds : s.spreadSeconds))
          f.velocity[a] += ((mean[a] - f.mean[a]) / float(seconds) - f.velocity[a]) * share;
    }
    std::copy(mean, mean + 3, f.mean);
    f.unseen = 0;
    for (int a = 0; a < 3; ++a) {
      f.low[a] = f.high[a] = of[i][0].position[a];
      for (const auto &p : of[i]) {
        f.low[a] = std::min(f.low[a], p.position[a]);
        f.high[a] = std::max(f.high[a], p.position[a]);
      }
    }
    float largest = 0;
    for (const auto &p : of[i])
      largest = std::max(largest, p.radius);
    // The engine's new flames start as points: one that has several is a fire
    // of its later size from the start, or its flames came a third of a second late.
    const bool growing = f.young && f.age < s.growSeconds && f.sprites > 1;
    // Flying, or just come to rest: the sprites at the prop alone.
    std::vector<SpriteSource> base;
    const bool drifts = prop && !f.flying && prop->speed > s.slowest;
    if (drifts) {
      for (const auto &p : of[i]) {
        bool at = true;
        for (int a = 0; a < 3; ++a) {
          const float d = p.position[a] - f.head[a], half = prop->prop.half[a];
          at = at && d > -half - kBeside && d < half + (a == 2 ? s.reach : kBeside);
        }
        if (at)
          base.push_back(p);
      }
    } else if (f.flying || f.landed < 1) {
      const float near2 = f.flying ? 40.f * 40.f : s.reach * s.reach;
      for (const auto &p : of[i])
        if (distanceSquared(p.position, f.head) < near2)
          base.push_back(p);
    }
    f.flames = largest < s.smallest && !growing ? std::vector<FlameSource>{}
                                                : flamesOf(base.empty() ? of[i] : base, s, f.group);
    if (f.flying) {
      // A few large ones about the prop.
      f.flames.clear();
      float spread[3] = {};
      for (const auto &p : base)
        for (int a = 0; a < 3; ++a)
          spread[a] = std::max(spread[a], std::min(std::fabs(p.position[a] - f.head[a]), 16.f));
      if (prop)
        for (int a = 0; a < 3; ++a)
          spread[a] = std::min(prop->prop.half[a], 16.f);
      const float *v = f.headVelocity;
      const float lead = std::min(s.leadSeconds, s.farthestLead / std::max(std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]), 1.f));
      for (uint32_t n = 0; n < s.flyingFlames; ++n) {
        FlameSource flame;
        const float turn = float(n) / float(s.flyingFlames) * 6.2831853f;
        const float side[3] = {std::cos(turn), std::sin(turn), n % 2 ? .7f : -.7f};
        for (int a = 0; a < 3; ++a) {
          flame.velocity[a] = f.headVelocity[a];
          flame.position[a] = f.head[a] + side[a] * spread[a] * .7f + f.headVelocity[a] * lead;
        }
        flame.radius = s.flyingRadius;
        flame.density = 1;
        flame.group = f.group;
        f.flames.push_back(flame);
      }
      continue;
    }
    if (growing)
      for (auto &flame : f.flames)
        flame.radius = std::max(flame.radius, s.growRadius);
    // At rest again: the last of its trail goes out, which is no movement, and
    // it burns at once as it did on its way.
    if (!base.empty() && !drifts) {
      std::fill(f.velocity, f.velocity + 3, 0.f);
      for (auto &flame : f.flames)
        flame.radius = std::max(flame.radius, s.growRadius), flame.density = std::max(flame.density, .9f);
      continue;
    }
    const float speed = std::sqrt(f.velocity[0] * f.velocity[0] + f.velocity[1] * f.velocity[1] + f.velocity[2] * f.velocity[2]);
    if (speed > s.slowest)
      for (auto &flame : f.flames)
        for (int a = 0; a < 3; ++a) {
          flame.velocity[a] = f.velocity[a];
          flame.position[a] += f.velocity[a] * s.leadSeconds;
        }
  }
  // A fire not drawn: gone, or only out of view.
  m_fires.erase(std::remove_if(m_fires.begin(), m_fires.end(), [&](Fire &f) {
    if (f.unseen <= 0)
      return false;
    float to[3], length = 0, along = 0;
    for (int a = 0; a < 3; ++a) {
      to[a] = f.centre(a) - camera.eye[a];
      length += to[a] * to[a];
      along += to[a] * camera.forward[a];
    }
    f.held = along < std::sqrt(length) * camera.cosHalfAngle;
    return f.unseen > (f.held ? s.holdSeconds : s.graceSeconds);
  }), m_fires.end());
  // Which the runtime has: those it has while they are near, then the nearest.
  uint32_t taken = 0;
  for (auto &f : m_fires) {
    if (f.taken && (f.flames.empty() || distance(f) > s.farthest * 1.25f))
      f.taken = f.shown = f.warm = f.young = false, f.burning = f.fed = 0;
    taken += f.taken;
  }
  while (true) {
    Fire *next = nullptr;
    for (auto &f : m_fires)
      if (!f.taken && !f.flames.empty() && f.unseen <= 0 && distance(f) < (next ? distance(*next) : s.farthest))
        next = &f;
    if (!next)
      break;
    if (taken >= s.maxFires) {
      // One that is out, and only waits to be seen again, makes room.
      Fire *out = nullptr;
      for (auto &f : m_fires)
        if (f.taken && !f.held && f.unseen > (out ? out->unseen : 0))
          out = &f;
      if (!out)
        break;
      out->taken = out->shown = out->warm = out->young = false, out->burning = out->fed = 0;
      --taken;
    }
    next->taken = true;
    ++taken;
  }
  std::vector<FlameSource> out;
  for (auto &f : m_fires)
    if (f.taken) {
      f.burning += seconds;
      float strongest = 0;
      for (const auto &flame : f.flames)
        strongest = std::max(strongest, flame.density);
      if (f.burning <= s.kindleSeconds && strongest > 0 && strongest < s.kindleStrength) {
        for (auto &flame : f.flames)
          flame.density *= s.kindleStrength / strongest;
        strongest = s.kindleStrength;
      }
      f.fed += seconds * std::min(strongest, 1.f);
      f.warm = f.warm || f.fed >= s.warmupSeconds;
      f.shown = f.shown || f.warm || f.young;
      for (const auto &flame : f.flames)
        if (flame.density > .05f)
          out.push_back(flame);
    }
  for (auto &t : m_trail)
    t.age += seconds;
  m_trail.erase(std::remove_if(m_trail.begin(), m_trail.end(), [&](const Passed &t) { return t.age > s.trailSeconds; }),
                m_trail.end());
  for (const auto &f : m_fires) {
    if (!f.shown || f.unseen > 0 || m_trail.size() >= 512)
      continue;
    Passed now;
    for (int a = 0; a < 3; ++a) {
      now.position[a] = f.centre(a);
      now.reach = std::max(now.reach, (f.high[a] - f.low[a]) * .5f);
    }
    now.reach += s.smokeReach;
    now.group = f.group;
    // (Every so often, if it moves at all.)
    const auto last = std::find_if(m_trail.rbegin(), m_trail.rend(), [&](const Passed &t) { return t.group == f.group; });
    if (last != m_trail.rend() && distanceSquared(last->position, now.position) < s.smokeReach * s.smokeReach * .25f) {
      last->age = 0;
      continue;
    }
    m_trail.push_back(now);
  }
  m_taken = taken;
  std::copy(camera.eye, camera.eye + 3, m_eye);
  return out;
}

std::vector<FireTracker::Status> FireTracker::status() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  std::vector<Status> out;
  for (const auto &f : m_fires)
    out.push_back({{f.centre(0), f.centre(1), f.centre(2)}, f.sprites, uint32_t(f.flames.size()), f.taken, f.shown, f.held});
  return out;
}

void FireTracker::clear() {
  std::lock_guard<std::mutex> lock(m_mutex);
  m_sprites.clear();
  m_fires.clear();
  m_noted.clear(), m_props.clear();
  m_trail.clear();
  m_taken = 0;
}

bool steamMaterial(const char *name) {
  static const std::string prefixes = [] {
    const char *v = std::getenv("OPENREMIX_PROXY_FLOW_STEAM_MATERIALS");
    return std::string(v && *v ? v : "particle/particle_smokegrenade,particle/smokestack,particle/smokesprites,"
                                     "particle/particle_noisesphere,particles/smokey,sprites/steam");
  }();
  return matchesPrefixes(name, prefixes);
}
bool muzzleMaterial(const char *name) {
  return matchesPrefixes(name, "effects/muzzleflash,effects/combinemuzzle,sprites/muzzleflash");
}

float SteamTracker::beside(const Cloud &cloud, const float position[3]) const {
  float d2 = 0;
  for (int a = 0; a < 3; ++a) {
    const float d = std::max({cloud.low[a] - position[a], position[a] - cloud.high[a], 0.f});
    d2 += d * d;
  }
  return std::sqrt(d2);
}

bool fogSprites(const std::vector<SpriteSource> &sprites) {
  return std::any_of(sprites.begin(), sprites.end(), [](const SpriteSource &p) { return p.radius > kFogRadius; });
}

bool SteamTracker::note(const std::vector<SpriteSource> &sprites) {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (sprites.empty() || fogSprites(sprites))
    return false;
  float mean[3] = {};
  for (const auto &p : sprites) {
    for (int a = 0; a < 3; ++a)
      mean[a] += p.position[a] / float(sprites.size());
    if (m_sprites.size() < 4096)
      m_sprites.push_back(p);
  }
  for (const auto &c : m_clouds)
    if (c.shown && beside(c, mean) < m_settings.reach)
      return true;
  return false;
}

void ShotTracker::noteDust(const std::vector<SpriteSource> &sprites) {
  std::lock_guard<std::mutex> lock(m_mutex);
  for (const auto &p : sprites)
    if (p.radius < kYoung && m_dust.size() < 1024)
      m_dust.push_back(p);
}

void ShotTracker::noteMuzzle(const std::vector<SpriteSource> &sprites) {
  std::lock_guard<std::mutex> lock(m_mutex);
  if (sprites.empty() || m_muzzles.size() >= 32)
    return;
  Place m;
  m.since = 0;
  std::copy(sprites[0].position, sprites[0].position + 3, m.position);
  m_muzzles.push_back(m);
}

std::vector<Shot> ShotTracker::update(double seconds, const Camera &camera) {
  std::lock_guard<std::mutex> lock(m_mutex);
  std::vector<Shot> shots;
  for (auto &p : m_places)
    p.before = p.young, p.young = 0, p.since += seconds, p.unseen += seconds, p.smallestBefore = p.smallest, p.smallest = 1e30f;
  for (const auto &d : m_dust) {
    auto at = std::find_if(m_places.begin(), m_places.end(), [&](const Place &p) {
      return distanceSquared(p.position, d.position) < kReach * kReach;
    });
    if (at == m_places.end()) {
      if (m_places.size() >= 128)
        break;
      m_places.emplace_back();
      at = m_places.end() - 1;
      std::copy(d.position, d.position + 3, at->position);
    }
    at->unseen = 0;
    ++at->young;
    at->smallest = std::min(at->smallest, d.radius);
  }
  m_dust.clear();
  for (auto &p : m_places) {
    // More of them than the frame before, or a smaller one (they only grow,
    // and the last shot's may be going as this one's come): something struck here.
    if ((p.young <= p.before && !(p.smallest < p.smallestBefore * .9f)) || p.since < .04 || shots.size() >= 16)
      continue;
    p.since = 0;
    Shot shot;
    std::copy(p.position, p.position + 3, shot.to);
    float length = 0, along = 0;
    for (int a = 0; a < 3; ++a) {
      const float to = p.position[a] - camera.eye[a];
      length += to * to, along += to * camera.forward[a];
    }
    length = std::sqrt(length);
    const Place *nearest = nullptr;
    float distance = 3000;
    for (const auto &m : m_muzzles)
      if (const float d = std::sqrt(distanceSquared(m.position, p.position)); d < distance)
        distance = d, nearest = &m;
    if (length > 1 && along > .995f * length)
      std::copy(camera.eye, camera.eye + 3, shot.from);
    else if (nearest)
      std::copy(nearest->position, nearest->position + 3, shot.from);
    else
      continue;
    shots.push_back(shot);
  }
  m_places.erase(std::remove_if(m_places.begin(), m_places.end(), [](const Place &p) { return p.unseen > .3; }), m_places.end());
  for (auto &m : m_muzzles)
    m.since += seconds;
  m_muzzles.erase(std::remove_if(m_muzzles.begin(), m_muzzles.end(), [](const Place &m) { return m.since > .15; }),
                  m_muzzles.end());
  return shots;
}

std::vector<SteamSource> SteamTracker::update(double seconds, const Camera &camera) {
  std::lock_guard<std::mutex> lock(m_mutex);
  seconds = std::max(seconds, 0.0);
  const auto &s = m_settings;
  // The sprites to their clouds: a known one's within reach, else a new one's.
  std::vector<std::vector<SpriteSource>> of(m_clouds.size());
  const size_t known = m_clouds.size();
  std::vector<Cloud> grown = m_clouds;
  for (const auto &p : m_sprites) {
    size_t best = grown.size();
    float nearest = s.reach;
    for (size_t i = 0; i < grown.size(); ++i) {
      const float d = beside(grown[i], p.position);
      if (d < nearest)
        nearest = d, best = i;
    }
    if (best == grown.size()) {
      if (grown.size() >= 48)
        continue;
      Cloud c;
      c.group = m_nextGroup++;
      std::copy(p.position, p.position + 3, c.low);
      std::copy(p.position, p.position + 3, c.high);
      grown.push_back(c);
      of.emplace_back();
    }
    of[best].push_back(p);
    if (best >= known)
      for (int a = 0; a < 3; ++a) {
        grown[best].low[a] = std::min(grown[best].low[a], p.position[a]);
        grown[best].high[a] = std::max(grown[best].high[a], p.position[a]);
      }
  }
  m_sprites.clear();
  m_clouds.swap(grown);
  for (size_t i = 0; i < m_clouds.size(); ++i) {
    auto &c = m_clouds[i];
    c.age += i < known ? seconds : 0;
    c.held = false;
    c.sprites = uint32_t(of[i].size());
    if (of[i].empty()) {
      c.unseen += seconds;
      continue;
    }
    c.unseen = 0;
    double weight = 0, shade = 0;
    c.largest = 0;
    for (int a = 0; a < 3; ++a)
      c.low[a] = c.high[a] = of[i][0].position[a];
    for (const auto &p : of[i]) {
      for (int a = 0; a < 3; ++a) {
        c.low[a] = std::min(c.low[a], p.position[a]);
        c.high[a] = std::max(c.high[a], p.position[a]);
      }
      c.largest = std::max(c.largest, p.radius);
      weight += p.density, shade += p.density * p.shade;
    }
    c.shade = weight > 0 ? float(shade / weight) : c.shade;
    c.fog = c.fog || std::min(c.high[0] - c.low[0], c.high[1] - c.low[1]) > s.widest;
    if (c.fog) { // the engine's again
      c.taken = c.shown = false, c.fed = 0;
      c.sources.clear();
      continue;
    }
    // Its sources: the sprites, merged on a grid that coarsens until they fit.
    // Another grid moves every source, and the smoke they hold with them: it
    // stays while they fit half as many again, and until a finer one has room.
    c.sources.clear();
    if (c.largest < s.smallest)
      continue;
    struct Sum {
      int32_t at[3];
      double weight = 0, position[3] = {}, square = 0, radius = 0, shade = 0, clear = 1;
    };
    std::vector<Sum> sums;
    const auto merge = [&](float cell, uint32_t most) {
      sums.clear();
      std::unordered_map<uint64_t, size_t> places;
      for (const auto &p : of[i]) {
        int32_t at[3];
        uint64_t key = 0;
        for (int a = 0; a < 3; ++a)
          at[a] = int32_t(std::floor(p.position[a] / cell)), key = key << 21 | (uint32_t(at[a]) & 0x1fffff);
        const auto [it, added] = places.try_emplace(key, sums.size());
        if (added) {
          if (sums.size() >= most)
            return false;
          sums.push_back({{at[0], at[1], at[2]}});
        }
        Sum &sum = sums[it->second];
        const double w = std::max(p.density, 1e-3f);
        sum.weight += w;
        for (int a = 0; a < 3; ++a) {
          const double inside = p.position[a] - double(at[a]) * cell;
          sum.position[a] += w * inside;
          sum.square += w * inside * inside;
        }
        sum.radius += w * p.radius;
        sum.shade += w * p.shade;
        sum.clear *= 1 - std::min(p.density, .95f);
      }
      return true;
    };
    constexpr float kStep = 1.5f;
    if (c.cell <= 0)
      c.cell = 4;
    else
      while (c.cell > 4 && merge(c.cell / kStep, s.maxSources * 6 / 10))
        c.cell = std::max(c.cell / kStep, 4.f);
    if (!merge(c.cell, s.maxSources * 3 / 2))
      do
        c.cell *= kStep;
      while (c.cell < 4096 && !merge(c.cell, s.maxSources));
    for (const auto &sum : sums) {
      SteamSource out;
      double spread = sum.square / sum.weight;
      for (int a = 0; a < 3; ++a) {
        const double inside = sum.position[a] / sum.weight;
        out.position[a] = float(double(sum.at[a]) * c.cell + inside);
        spread -= inside * inside;
      }
      // As wide as what it stands for, or a coarse grid's sources are balls
      // with nothing between them. (The runtime makes a source's sphere about
      // .4 of a sprite's half size, thus the 3.5.)
      out.radius = float(sum.radius / sum.weight + 3.5 * std::sqrt(std::max(spread, 0.) / 3));
      out.density = float(1 - sum.clear);
      out.shade = float(sum.shade / sum.weight);
      c.sources.push_back(out);
    }
  }
  // One not drawn: gone, or only out of view (its sources go on).
  m_clouds.erase(std::remove_if(m_clouds.begin(), m_clouds.end(), [&](Cloud &c) {
    if (c.unseen <= 0)
      return false;
    float length = 0, along = 0;
    for (int a = 0; a < 3; ++a) {
      const float to = (c.low[a] + c.high[a]) * .5f - camera.eye[a];
      length += to * to, along += to * camera.forward[a];
    }
    c.held = c.age > 2 && along < std::sqrt(length) * camera.cosHalfAngle;
    return c.unseen > (c.held ? s.holdSeconds : s.graceSeconds);
  }), m_clouds.end());
  // Which the runtime has: those it has while they are near, then the nearest.
  const auto distance = [&](const Cloud &c) { return beside(c, camera.eye); };
  uint32_t taken = 0;
  for (auto &c : m_clouds) {
    if (c.taken && distance(c) > s.farthest * 1.25f)
      c.taken = c.shown = false, c.fed = 0;
    taken += c.taken;
  }
  while (taken < s.maxClouds) {
    Cloud *next = nullptr;
    for (auto &c : m_clouds)
      if (!c.taken && !c.sources.empty() && c.unseen <= 0 && distance(c) < (next ? distance(*next) : s.farthest))
        next = &c;
    if (!next)
      break;
    next->taken = true;
    ++taken;
  }
  std::vector<SteamSource> out;
  for (auto &c : m_clouds) {
    if (!c.taken || (c.unseen > 0 && !c.held))
      continue;
    c.fed += seconds;
    c.shown = c.shown || c.fed >= s.warmupSeconds;
    for (auto source : c.sources) {
      source.group = c.age >= s.settledSeconds ? c.group : 0;
      out.push_back(source);
    }
  }
  return out;
}

std::vector<SteamTracker::Status> SteamTracker::status() const {
  std::lock_guard<std::mutex> lock(m_mutex);
  std::vector<Status> out;
  for (const auto &c : m_clouds) {
    Status status;
    for (int a = 0; a < 3; ++a)
      status.position[a] = (c.low[a] + c.high[a]) * .5f;
    status.largest = c.largest, status.shade = c.shade;
    status.sprites = c.sprites, status.sources = uint32_t(c.sources.size());
    status.taken = c.taken, status.shown = c.shown, status.held = c.held;
    out.push_back(status);
  }
  return out;
}

void SteamTracker::clear() {
  std::lock_guard<std::mutex> lock(m_mutex);
  m_sprites.clear();
  m_clouds.clear();
}

} // namespace proxy::physics_effects
