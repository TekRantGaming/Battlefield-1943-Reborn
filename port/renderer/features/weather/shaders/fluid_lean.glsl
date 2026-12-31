// The storm's air (../../sky/fluid.h) with less work for the card and the same numbers: docs/r2d/temporal.md, "The storm's
// simulation". ../shaders.py puts the fluid's common part in front, without its buffers, and defines one of the AIR_ words.
//
// The original's particles keep their places in the buffers, so a neighbour lies anywhere in them, and each pass writes what
// the next reads. Here the particles themselves are laid in the order of their cells in every step (a_id says who each one
// is), so neighbours lie together. The cells are the domain's own, not hashed: three of a column are one run. What two
// passes did with nothing between them for another particle is one pass.
//
// The method is that of threejs-particle-fluids (MIT, Copyright (c) Daniel Greenheck and Bryan Amrein) as WeatherSphere's
// programs have it. The sums are in their order, so that the numbers are theirs too.
#define AIR(at, how, name, type, field) layout(std430, set = 0, binding = at) how buffer name { type field[]; };

const uint kMost = 64u;    // neighbours of a particle
const uint kCells = 4096u;  // a power of two, more than the domain has

vec3 place(vec2 p) { return vec3(p.x, f_domain_min.y, p.y); }
int cells_across() { return int(floor((f_domain_max.z - f_domain_min.z) / f_counts.w)) + 1; }
uint cell_at(ivec2 c) {
  int across = cells_across();
  c = clamp(c, ivec2(0), ivec2(across - 1));
  return min(uint(c.x * across + c.y), kCells - 2u);
}

// Two neighbours a word, a row of words for all particles after the other.
uint near_word(uint k) { return (k >> 1u) * particle_count() + gl_GlobalInvocationID.x; }

// The density's constraint at a particle: what each neighbour adds, and the pressure that comes of it.
struct Density {
  float rho, squares;
  vec3 slope;
};
void add_to(inout Density d, vec3 r) {
  float m = f_solve.w;
  d.rho += m * poly6(dot(r, r));
  vec3 g = spiky_grad(r) * m;
  d.slope += g;
  d.squares += dot(g, g);
}
float pressure(Density d) {
  float c = d.rho * f_solve.y - 1.0;
  if (c <= 0.0) return 0.0;
  float norm = (dot(d.slope, d.slope) + d.squares) * f_solve.y * f_solve.y;
  return -c / max(norm + f_solve.z, 1e-20);
}

#if defined(AIR_SCAN)
// Where each cell's particles begin: the counts summed up, 16 cells a thread.
AIR(1, readonly, AirCounts, uint, a_count) AIR(2, writeonly, AirStarts, uint, a_start)
layout(local_size_x = 256) in;
shared uint s_sum[256];
void main() {
  uint t = gl_LocalInvocationID.x, own = 0u;
  for (uint k = 0u; k < 16u; ++k) own += a_count[t * 16u + k];
  s_sum[t] = own;
  barrier();
  for (uint off = 1u; off < 256u; off <<= 1u) {
    uint before = t >= off ? s_sum[t - off] : 0u;
    barrier();
    s_sum[t] += before;
    barrier();
  }
  uint start = s_sum[t] - own;
  for (uint k = 0u; k < 16u; ++k) {
    a_start[t * 16u + k] = start;
    start += a_count[t * 16u + k];
  }
}

#else
layout(local_size_x = 64) in;

#if defined(AIR_PREDICT)
AIR(1, , AirPlaces, vec2, a_x) AIR(2, readonly, AirSpeeds, vec2, a_v) AIR(3, readonly, AirIds, uint, a_id)
AIR(4, writeonly, AirAhead, vec2, a_ahead) AIR(5, writeonly, AirCells, uint, a_cell) AIR(6, , AirCounts, uint, a_count)
// Where a particle goes, and its cell.
void ahead(uint i, vec3 p) {
  a_ahead[i] = p.xz;
  uint cell = cell_at(cell_of(p).xz);
  a_cell[i] = cell;
  atomicAdd(a_count[cell], 1u);
}

#elif defined(AIR_SORT)
layout(constant_id = 0) const bool BY_ID = false;  // for a test: a cell's particles by their number, not as they come
AIR(1, readonly, AirPlaces, vec2, a_x) AIR(2, readonly, AirIds, uint, a_id) AIR(3, readonly, AirAhead, vec2, a_ahead)
AIR(4, readonly, AirCells, uint, a_cell) AIR(5, , AirCounts, uint, a_count) AIR(9, readonly, AirStarts, uint, a_start)
AIR(6, writeonly, AirPlacesTo, vec2, a_x_to) AIR(7, writeonly, AirIdsTo, uint, a_id_to)
AIR(8, writeonly, AirAheadTo, vec2, a_ahead_to)
void main() {
  uint i = gl_GlobalInvocationID.x, n = particle_count();
  if (i >= n) return;
  // Each particle takes the last place of its cell that is left: so the counts are nothing again for the next step.
  uint cell = a_cell[i], to = a_start[cell], left = atomicAdd(a_count[cell], 0xffffffffu) - 1u;
  if (BY_ID) {
    for (uint j = 0u; j < n; ++j) to += uint(a_cell[j] == cell && a_id[j] < a_id[i]);
  } else {
    to += left;
  }
  a_x_to[to] = a_x[i], a_id_to[to] = a_id[i], a_ahead_to[to] = a_ahead[i];
}

#elif defined(AIR_NEAR)
// Who is near whom, and the first pressure, of the same places.
AIR(1, readonly, AirAhead, vec2, a_ahead) AIR(2, readonly, AirStarts, uint, a_start) AIR(3, writeonly, AirNear, uint, a_near)
AIR(4, writeonly, AirNearCounts, uint, a_near_count) AIR(5, writeonly, AirPressures, float, a_pressure)
void main() {
  uint i = gl_GlobalInvocationID.x;
  if (i >= particle_count()) return;
  vec3 x = place(a_ahead[i]);
  ivec3 c = cell_of(x);
  int across = cells_across();
  uint count = 0u, first = 0u;
  Density d = Density(0.0, 0.0, vec3(0.0));
  for (int cx = max(c.x - 1, 0); cx <= min(c.x + 1, across - 1); ++cx) {
    uint k = a_start[cell_at(ivec2(cx, c.z - 1))], end = a_start[cell_at(ivec2(cx, c.z + 1)) + 1u];
    for (; k < end && count < kMost; ++k) {
      vec3 r = x - place(a_ahead[k]);
      if (!(dot(r, r) < f_kernel.y)) continue;
      add_to(d, r);
      if ((count & 1u) == 0u) first = k;
      else a_near[near_word(count)] = first | k << 16u;
      ++count;
    }
  }
  if ((count & 1u) == 1u) a_near[near_word(count)] = first;
  a_near_count[i] = count;
  a_pressure[i] = pressure(d);
}

#else
AIR(1, readonly, AirNear, uint, a_near) AIR(2, readonly, AirNearCounts, uint, a_near_count)
uint near(uint k, inout uint word) {
  if ((k & 1u) == 0u) {
    word = a_near[near_word(k)];
    return word & 0xffffu;
  }
  return word >> 16u;
}
#define FOR_NEAR(j) uint word_ = 0u, count_ = a_near_count[i]; for (uint k_ = 0u, j; k_ < count_ && (j = near(k_, word_)) < kNone; ++k_)
const uint kNone = 0xffffffffu;

#if defined(AIR_PRESSURE)
AIR(3, readonly, AirAhead, vec2, a_ahead) AIR(4, writeonly, AirPressures, float, a_pressure)
void main() {
  uint i = gl_GlobalInvocationID.x;
  if (i >= particle_count()) return;
  vec3 x = place(a_ahead[i]);
  Density d = Density(0.0, 0.0, vec3(0.0));
  FOR_NEAR(j) add_to(d, x - place(a_ahead[j]));
  a_pressure[i] = pressure(d);
}

#elif defined(AIR_PUSH) || defined(AIR_ARRIVE)
// The pressures move a particle, a quarter of the kernel's radius at the most. The last time it has arrived, and the way
// it came is its speed.
AIR(3, readonly, AirAhead, vec2, a_ahead) AIR(4, readonly, AirPressures, float, a_pressure)
#if defined(AIR_PUSH)
AIR(5, writeonly, AirAheadTo, vec2, a_ahead_to)
#else
AIR(5, , AirPlaces, vec2, a_x) AIR(6, writeonly, AirSpeeds, vec2, a_v)
#endif
void main() {
  uint i = gl_GlobalInvocationID.x;
  if (i >= particle_count()) return;
  vec3 x = place(a_ahead[i]);
  float own = a_pressure[i];
  vec3 sum = vec3(0.0);
  FOR_NEAR(j) sum += spiky_grad(x - place(a_ahead[j])) * ((own + a_pressure[j]) * f_solve.w);
  vec3 way = sum * f_solve.y;
  float l = length(way), most = f_kernel.x * 0.25;
  if (l > most) way *= most / l;
  vec3 to = keep_in(x + way);
#if defined(AIR_PUSH)
  a_ahead_to[i] = to.xz;
#else
  vec3 v = (to - place(a_x[i])) / max(dt(), 1e-6);
  float s = length(v);
  if (s > f_force3.w) v *= f_force3.w / s;
  a_v[i] = v.xz;
  a_x[i] = to.xz;
#endif
}

#elif defined(AIR_CURL)
AIR(3, readonly, AirPlaces, vec2, a_x) AIR(4, readonly, AirSpeeds, vec2, a_v) AIR(5, writeonly, AirTurns, float, a_turn)
AIR(6, writeonly, AirChanges, vec4, a_change)
void main() {
  uint i = gl_GlobalInvocationID.x;
  if (i >= particle_count()) return;
  vec3 x = place(a_x[i]), v = vec3(a_v[i].x, 0.0, a_v[i].y), curl = vec3(0.0), smoothing = vec3(0.0);
  float volume = f_solve.w * f_solve.y;
  FOR_NEAR(j) {
    vec3 r = x - place(a_x[j]), vj = vec3(a_v[j].x, 0.0, a_v[j].y);
    curl += cross(v - vj, spiky_grad(r)) * volume;
    smoothing += (vj - v) * poly6(dot(r, r)) * volume;
  }
  a_turn[i] = length(curl);
  a_change[i] = vec4(smoothing * f_flow.y, curl.y);  // (in the layer the air turns round its upright alone)
}

#elif defined(AIR_TURN)
AIR(3, readonly, AirPlaces, vec2, a_x) AIR(4, , AirSpeeds, vec2, a_v) AIR(5, readonly, AirTurns, float, a_turn)
AIR(6, readonly, AirChanges, vec4, a_change)
void main() {
  uint i = gl_GlobalInvocationID.x;
  if (i >= particle_count()) return;
  vec3 x = place(a_x[i]), eta = vec3(0.0);
  float own = a_turn[i], volume = f_solve.w * f_solve.y;
  if (f_flow.x > 0.0) {
    FOR_NEAR(j) eta += spiky_grad(x - place(a_x[j])) * ((a_turn[j] - own) * volume);
  }
  vec4 changes = a_change[i];
  vec2 change = changes.xz;
  float el = length(eta);
  if (el >= 1e-12) {  // (across the way to the swirl, by the upright turn: the cross product of the two)
    vec3 way = eta / el;
    change += vec2(-way.z, way.x) * changes.w * (f_flow.x * dt());
  }
  a_v[i] += change;
}
#endif
#endif
#endif
