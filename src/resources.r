/* Raw 1-bit bitmap data: 512x342 pixels */
data 'RAWB' (128, "Background") {
    $$read("../src/sprites/background.bin")
};

/* Lock sprites: 12x15 pixels, 1-bit */
data 'RAWB' (129, "Lock1") {
    $$read("../src/sprites/lock1.bin")
};
data 'RAWB' (130, "Lock2") {
    $$read("../src/sprites/lock2.bin")
};
data 'RAWB' (131, "Lock3") {
    $$read("../src/sprites/lock3.bin")
};
data 'RAWB' (132, "Lock4") {
    $$read("../src/sprites/lock4.bin")
};

/* ---- Level 1: Boston Common. Built by tools/mkassets.py ---- */

/* Street plan with no trees, 512x342, rowBytes 64 */
data 'RAWB' (140, "BostonMap") {
    $$read("../src/sprites/boston_bg.bin")
};
/* Tree occluder silhouette, same geometry */
data 'RAWB' (141, "BostonTreeMask") {
    $$read("../src/sprites/boston_tmask.bin")
};
/* Tree line art, same geometry */
data 'RAWB' (142, "BostonTreeArt") {
    $$read("../src/sprites/boston_tart.bin")
};
/* Snake route: int16 (x,y) pairs one pixel apart */
data 'RAWB' (143, "BostonPath") {
    $$read("../src/sprites/path.bin")
};
/* Packed field sprites, one left-aligned uint32 per row */
data 'RAWB' (144, "Sprites") {
    $$read("../src/sprites/sprites.bin")
};
/* Opaque HUD panels at their own rowBytes */
data 'RAWB' (145, "UiPanels") {
    $$read("../src/sprites/ui.bin")
};
