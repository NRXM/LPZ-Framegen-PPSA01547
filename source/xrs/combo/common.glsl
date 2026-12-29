// LPZ Framegen - frame gen with the game's vectors (vg). Common to all passes.
// Game texture (vectors/depth): EW x EH (push). Area drawn in this frame (dynamic resolution):
// EXT[0] x EXT[1] (measured by the pass vg_ext). Game vectors: pixels of EW x EH, from the current to the previous frame.
#extension GL_EXT_samplerless_texture_functions : require
#include "../shaders/lpz_out.glsl"
layout(local_size_x = 8, local_size_y = 8) in;
layout(push_constant) uniform Params { int EW, EH; } pc;
#ifndef T_GEN
#define T_GEN 0.5
#endif
const float T = T_GEN;   // time of the generated frame (0 = previous, 1 = current; 1.5 = extrapolation, half a frame ahead)
