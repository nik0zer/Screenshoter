#pragma once
#include <windows.h>

enum class SupervisorTheme { System, Light, Dark };

// Colors are stored as Direct2D 0xRRGGBB values.
struct SupervisorColors {
    unsigned paper, sidebar, field, ink, muted, line, fieldBorder;
    unsigned accent, onAccent, accentHover, accentDown, selection, hover, down, disabled;
    unsigned connected, connectedBg, idleBg, offline, stop;
};
inline constexpr SupervisorColors lightColors{
    0xFAFBFC, 0xE9EFF3, 0xFFFFFF, 0x172C3C, 0x4C6476, 0xCBDAE2, 0x9EAFBB,
    0x215B9B, 0xFFFFFF, 0x194E89, 0x163D6B, 0xD4E3EF, 0xEAF1F6, 0xD6E4ED, 0xE2E8ED,
    0x227354, 0xDDEDE6, 0xE2EBF2, 0x8293A0, 0xAC302B,
};
inline constexpr SupervisorColors darkColors{
    0x19232C, 0x131C24, 0x22303C, 0xEFF4F8, 0xB1C3D0, 0x405361, 0x687D8C,
    0x91BEED, 0x10253A, 0xA7CEF5, 0x76A9DD, 0x314B61, 0x2B3E4E, 0x354D60, 0x2B3944,
    0x83CDAA, 0x223E35, 0x263C4D, 0x869CAA, 0xFF8177,
};
constexpr COLORREF gdiColor(unsigned rgb) {
    return RGB(rgb >> 16, rgb >> 8, rgb);
}
