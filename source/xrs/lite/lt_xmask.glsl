// (TEST86-LITE) XRS Lite + XRS in the masks: what XRS has to compose even if the combo mask did not mark it (Q = 960x540).
//  - zoomed pause map (still + vg_sync_pan): gmont has the path for the map; Lite only copied N+1;
//  - turning minimap (EXT[27] = MMAP): gmont's rectangle [84,648) x [1772,2078) of 4K, with the border of the bilinear DM read.
bool lt_xforce(ivec2 q) {
	int RW = max(int(ext.e[0]), 1), RH = max(int(ext.e[1]), 1);
	bool still = ext.e[2] < uint(RW * RH) / 4000u || ext.e[6] * 200u > uint(max(RW / 4, 1) * max(RH / 4, 1));
	if (still && ext.e[31] == 0x50414E31u) return true;
	return ext.e[27] == 0x4D4D4150u && q.x >= 20 && q.x <= 162 && q.y >= 442 && q.y <= 519;
}
