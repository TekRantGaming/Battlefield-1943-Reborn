#version 450
// stand.cpp, --new: about as much program as a large shader of the game, another one for each seed. The seed is a
// constant of the pipeline, so the driver compiles every one anew and no store on a disk has it.
layout(constant_id = 0) const uint kSeed = 1;
layout(constant_id = 1) const uint kParts = 8;
layout(location = 0) in vec2 at;
layout(location = 1) flat in uint seed;
layout(location = 0) out vec4 colour;
float hash(vec2 p) { return fract(sin(dot(p, vec2(12.9898, 78.233)) + float(kSeed % 8191u) * 0.013) * 43758.5453); }
float noise(vec2 p) {
  vec2 i = floor(p), f = fract(p), u = f * f * (3.0 - 2.0 * f);
  return mix(mix(hash(i), hash(i + vec2(1, 0)), u.x), mix(hash(i + vec2(0, 1)), hash(i + vec2(1, 1)), u.x), u.y);
}
vec3 part(uint n, vec2 p) {
  uint kind = (kSeed >> (n * 3u)) & 7u;
  if (kind == 0u) return vec3(noise(p * 3.0), noise(p * 5.0), noise(p * 7.0));
  if (kind == 1u) return vec3(sin(p.x * 9.0), cos(p.y * 7.0), sin(p.x * p.y));
  if (kind == 2u) return vec3(length(p), atan(p.y, p.x + 1.5), pow(abs(p.x), 1.7));
  if (kind == 3u) return normalize(vec3(p, noise(p * 11.0) + 0.1));
  if (kind == 4u) return vec3(exp(-dot(p, p)), log(1.0 + abs(p.y)), inversesqrt(1.0 + p.x * p.x));
  if (kind == 5u) return reflect(normalize(vec3(p, 1.0)), normalize(vec3(noise(p), noise(p.yx), 1.0)));
  if (kind == 6u) return vec3(dFdx(noise(p * 4.0)), dFdy(noise(p * 6.0)), fwidth(p.x)) * 40.0;
  return mat3(p.x, p.y, 1.0, 1.0, p.x, p.y, p.y, 1.0, p.x) * vec3(noise(p * 2.0), p);
}
void main() {
  vec3 sum = vec3(0.0);
  vec2 p = at + 0.001 * float(seed & 1023u);
  for (uint n = 0u; n < kParts; ++n) {
    sum += part(n, p) * (0.2 + 0.1 * float(n));
    p = p * 1.3 + sum.xy * 0.1;
  }
  // One dark grey for each seed: colours would look like a card that breaks. The sum still counts, for 1/255.
  colour = vec4(vec3(0.05 + 0.0001 * float(kSeed % 500u)) + clamp(0.5 + 0.2 * sum, 0.0, 1.0) / 255.0, 1.0);
}
