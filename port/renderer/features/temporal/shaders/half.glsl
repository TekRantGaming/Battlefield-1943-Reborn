// A motion as the nearest number that the vectors' half floats can hold. A card may cut off what does not fit, and NVIDIA's
// does: then each motion is a little too short, always the same way, up to 0.008 of a pixel at 8 to 16 pixels a frame. The
// history of an upscaler adds that up over its frames, and in a turn the whole picture lay 0.2 of a pixel behind.
vec2 to_half(vec2 v) {
  ivec2 e;
  frexp(v, e);
  e = max(e, ivec2(-13));
  return ldexp(roundEven(ldexp(v, 11 - e)), e - 11);
}
