// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
// vulkan/sky/cloud_light_cs.glsl: BF1943 NativeXRenderer sky.cpp's kCloudLightCS:
// the Vulkan entry's part: its bindings, inputs and outputs, or its main.


// (Each slice's part of a column worked out by a thread of its own, then summed down the column in the group's shared
// memory: one thread marching a whole column, 64 samples one after another, left the GPU waiting on its texture reads
// with too few threads to hide them, and cost as much for a quarter of the columns as for all.)
layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;
#ifndef CLOUD_LIGHT_FINE
#define CLOUD_LIGHT_FINE 1.0
#endif
#ifndef CLOUD_LIGHT_SPREAD
#define CLOUD_LIGHT_SPREAD 0.0
#endif
shared float seg[64];
void main() {
  int every = max(int(cloud_light_c.y + 0.5), 1), phase = int(cloud_light_c.x + 0.5);
  ivec3 s0 = imageSize(cloudLightOut), s1 = imageSize(cloudLightFarOut);
  int sl0 = clamp(s0.z, 1, 64), sl1 = clamp(s1.z, 1, 64);
  // The near volume's groups first, then the far one's.
  int g0 = (s0.x * ((s0.y + every - 1) / every) + 64 / sl0 - 1) / (64 / sl0);
  bool far = int(gl_WorkGroupID.x) >= g0;
  int n = far ? s1.x : s0.x, rows = far ? s1.y : s0.y, slices = far ? sl1 : sl0;
  int per = 64 / slices;  // columns a group
  int t = int(gl_LocalInvocationID.x), c = t / slices, k = t - c * slices;
  int g = (int(gl_WorkGroupID.x) - (far ? g0 : 0)) * per + c;  // this frame's column: its place in its row and which row
  int i = g % n, j = (g / n) * every + phase;
  bool live = c < per && j < rows;
  float part = 0.0;
  float cell = max(far ? cloud_light_d.x : cloud_light.z, 1.0);
  float y_lo = cloud_light_b.x, span = max(cloud_light_b.y, 1.0);
  float y_top = y_lo + span, dy = span / float(slices);
  vec3 l0 = normalize(sun_color.w > 0.5 ? moon_dir.xyz : sun_dir.xyz);
  vec3 l2 = normalize(vec3(l0.x, max(l0.y, 0.12), l0.z));  // (as the march reads it, as the shadow map is drawn)
  if (live) {
    // The column of the world this texel holds: of the n round the middle, the one whose number is this texel's,
    // modulo n.
    vec2 lo = (far ? cloud_light_d.zw : cloud_light_b.zw) - float(n / 2);
    vec2 rel = vec2(float(i), float(j)) - lo;
    vec2 at_xz = (lo + rel - float(n) * floor(rel / float(n)) + 0.5) * cell;
    float ws = max(misc.z, 1e-3);
    vec3 cam = eye.xyz / ws;
    // This slice's part: from the middle of the one over it (the top, for the highest) to its own, along the light,
    // in 64 samples a column. In the far volume each sample somewhere else across the column's width (a sequence of
    // places, the same every time it is made), so a cloud smaller than that between two columns is not missed; in the
    // near one on the column (CLOUD_LIGHT_SPREAD 1: spread too; it made no difference to the lit sides' darkening).
    int sub = max(64 / slices, 1);
#ifndef OLD_CLOUD_STRIPES
    // D652: under a low sun a slice's way along the light is long (430 m at 7 degrees): four times the samples there, or
    // one slice's sum is off from the next one's and shows as a stripe.
    sub *= 1 + int(3.0 * smoothstep(80.0, 160.0, dy / l2.y) + 0.5);
#endif
    float to = (float(slices - k) - 0.5) * dy / l2.y;
    float from = k == slices - 1 ? 0.0 : to - dy / l2.y;
    float h = (to - from) / float(sub);
    light_fine = CLOUD_LIGHT_FINE;
    for (int m = 0; m < sub; ++m) {
      vec2 off = (fract(vec2(0.7548777, 0.5698403) * float(k * sub + m) + 0.5) - 0.5) * cell * (far ? 1.0 : CLOUD_LIGHT_SPREAD);
      vec3 q = vec3(at_xz.x + off.x, y_top, at_xz.y + off.y) - l2 * (from + (float(m) + 0.5) * h);
      part += cloud_density(q, cam, true) * h;
    }
  }
  seg[t] = part;
  barrier();
  if (!live) return;
  float od = 0.0;  // all over this slice's middle along the column: its own part and those of the slices over it
  for (int m = k; m < slices; ++m) od += seg[c * slices + m];
  if (far) imageStore(cloudLightFarOut, ivec3(i, j, k), vec4(od, 0.0, 0.0, 0.0));
  else imageStore(cloudLightOut, ivec3(i, j, k), vec4(od, 0.0, 0.0, 0.0));
}
