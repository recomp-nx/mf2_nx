// mf2_nx: written by tools/switch_buttons.py (do not edit). The Switch buttons drawn over the game's
// GUI atlas (Default.dds, 1024x1024 DXT5): a PNG of the icons at their sizes (no pixel of the game's),
// the cells' places in it (x, y, w, h) and the slots in the atlas (x, y, w, h, cell). Icons: Kenney's
// "Nintendo Switch" input prompts (CC0), made black with a white outline.

constexpr uint32_t kCellSheetW = 836, kCellSheetH = 51;
constexpr uint8_t kCellSheetPng[] = {
#embed "mf2_switch_buttons.png"
};

enum ButtonCell : uint16_t {
  kCellA, kCellB, kCellX, kCellY, kCellStick, kCellStickL, kCellStickR, kCellDpad, kCellPlus, kCellMinus, kCellL, kCellR, kCellLGrey, kCellRGrey, kCellZL, kCellZR, kCellBonA, kCellAonB, kCellHudDpad, kCellHudDpadDot, kCellCount
};
constexpr uint16_t kCellPlaces[kCellCount][4] = {
    {0, 0, 51, 51},  // A
    {51, 0, 51, 51},  // B
    {102, 0, 51, 51},  // X
    {153, 0, 51, 51},  // Y
    {204, 0, 40, 41},  // Stick
    {244, 0, 40, 41},  // StickL
    {284, 0, 40, 41},  // StickR
    {324, 0, 40, 41},  // Dpad
    {364, 0, 40, 41},  // Plus
    {404, 0, 40, 41},  // Minus
    {444, 0, 40, 41},  // L
    {484, 0, 40, 41},  // R
    {524, 0, 40, 41},  // LGrey
    {564, 0, 40, 41},  // RGrey
    {604, 0, 41, 42},  // ZL
    {645, 0, 41, 42},  // ZR
    {686, 0, 51, 51},  // BonA
    {737, 0, 51, 51},  // AonB
    {788, 0, 41, 41},  // HudDpad
    {829, 0, 7, 13},  // HudDpadDot
};
constexpr uint16_t kButtonSlots[25][5] = {
    {810, 1, 51, 51, kCellA},
    {864, 1, 51, 51, kCellY},
    {918, 1, 51, 51, kCellX},
    {972, 1, 51, 51, kCellB},
    {472, 85, 51, 51, kCellA},
    {526, 85, 51, 51, kCellY},
    {580, 85, 51, 51, kCellX},
    {634, 85, 51, 51, kCellB},
    {471, 0, 40, 41, kCellStick},
    {512, 0, 40, 41, kCellDpad},
    {553, 0, 40, 41, kCellPlus},
    {471, 42, 40, 41, kCellMinus},
    {779, 54, 40, 41, kCellStickL},
    {819, 54, 41, 41, kCellHudDpad},
    {861, 54, 40, 41, kCellPlus},
    {902, 54, 40, 41, kCellMinus},
    {943, 54, 40, 41, kCellL},
    {687, 96, 40, 41, kCellLGrey},
    {728, 96, 40, 41, kCellRGrey},
    {769, 96, 40, 41, kCellR},
    {786, 150, 40, 41, kCellStickR},
    {790, 192, 40, 41, kCellMinus},
    {970, 96, 7, 13, kCellHudDpadDot},
    {725, 930, 41, 42, kCellZL},
    {766, 930, 41, 42, kCellZR},
};
