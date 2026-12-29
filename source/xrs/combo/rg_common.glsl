#extension GL_EXT_samplerless_texture_functions : require
layout(push_constant) uniform Params { int EW, EH; } pc;
const int QW = 960, QH = 540, MAXC = 8;
const vec2 OS = vec2(3840.0, 2160.0);
// RGB (buffer linear, 65536 uints = 256 KB):
// [0..5] camera q, [6] f, [7] n cars, [8] on, [9] n components
// CB  car k: 16 uints (vm.xy, zc, vr.xy, -, -, box x0 y0 x1 y1, component)
// RB  rows of the car (xmin, xmax) per car and row of the 960 image
// TC  8x8 tiles that move (count), TL component of the tile (0xFFFF = nothing)
// ST  statistics per component (32 x 24), CP partial sums of the camera (8 x 32 groups x 27), QS camera per iteration, PT points of the camera
const int CB = 64, RB = 256, TC = 9216, TL = 17408, ST = 25600, NS = 24, CP = 26624, QSB = 33536, PT = 33600;
const int TW = 120, TH = 68, NT = TW * TH, NPT = 96 * 54, NCG = 21;
// fields of ST
const int S_N = 0, S_Z = 1, S_N2 = 2, S_Z2 = 3, C_N = 4, C_VX = 5, C_VY = 6, C_CX = 7, C_CY = 8, B_X0 = 9, B_Y0 = 10, B_X1 = 11, B_Y1 = 12,
          D_X = 13, D_Y = 14, R_N = 15, R_VX = 16, R_VY = 17, F_N = 18, F_VX = 19, F_VY = 20, CAR = 21, G_L = 22, G_N = 23;
vec3 rotv(vec3 w, vec3 P) { float th = length(w); if (th < 1e-12) return P; vec3 k = w / th; return P * cos(th) + cross(k, P) * sin(th) + k * dot(k, P) * (1.0 - cos(th)); }
// (16 minimum) statistics per tile in buffer TSB (16 uints per tile): n moving, sum Z*4096, sum V*8 (x,y), sum camera*8 (x,y),
// sum (V*8)^2 (x,y), n still, sum V*8 still (x,y), box of the moving ones (x0, y0, x1, y1 in the 960 image). CAR of component c:
// rg.r[ST + NS * c + CAR] (as before).
const int T_N = 0, T_Z = 1, T_VX = 2, T_VY = 3, T_CX = 4, T_CY = 5, T_V2X = 6, T_V2Y = 7, T_BN = 8, T_BX = 9, T_BY = 10, T_X0 = 11, T_Y0 = 12, T_X1 = 13, T_Y1 = 14, TSF = 15, TSN = 16;
