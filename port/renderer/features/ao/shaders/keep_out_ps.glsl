layout(location = 0) out vec4 out_color;
// One wherever the draw is still the nearest thing: its depth is tested equal to what it wrote (keep_out.h).
void main() { out_color = vec4(1.0, 0.0, 0.0, 1.0); }
