#version 450
// A draw of the view drawn again as its depth (../game/reflect_masks.h), as NativeXRenderer's glass mask (D191).
layout(location = 0) out float out_depth;
void main() { out_depth = gl_FragCoord.z; }
