#pragma once
#include "supervisor_theme.hpp"
#include <commctrl.h>
#include <d2d1.h>
#include <dwrite.h>
#include <array>
#include <string>
#include <vector>

enum Action {
    Connect = 101,
    Disconnect,
    Start,
    Stop,
    Pair,
    Forget,
    Quit,
    AllowPair,
    RejectPair,
    ChangeBorder,
    SelectSaved,
    SavedMenu,
    RenameDevice,
    SaveName,
    ForgetDevice,
    AcceptCode,
    CancelCode,
    DevicesPage,
    CancelRename,
    DeviceList,
    AddressEdit,
    AliasEdit,
    PairCode,
    ThemeSystem,
    ThemeLight,
    ThemeDark,
    NoteAppearance
};
struct SavedDevice {
    std::wstring key, name, ip, mac;
};

class SupervisorView {
  public:
    bool create(HWND parent);
    ~SupervisorView();
    void dpiChanged();
    void layout();
    void refresh();
    void reload(bool selectActive = false);
    void paint(HDC dc);
    void drawItem(const DRAWITEMSTRUCT &item);
    HBRUSH controlColors(HDC dc, HWND control) const;
    void chooseTheme(int action);
    void applyTheme();
    bool darkTheme() const { return colors == &darkColors; }
    void showMenu(POINT pt);
    void beginRename();
    bool storeName();
    void endRename();
    void selectRow();
    void updateTip();
    void showNotice(const std::wstring &message);
    std::wstring typedAddress() const;
    SavedDevice selected() const;
    HWND parent{}, stop{}, address{}, connect{}, disconnect{}, start{}, list{}, code{}, alias{}, devicesPage{};
    bool linked = false, connecting = false, inVideo = false, playing = false;
    int pairId = 0;
    std::wstring peerIP, activeKey, targetIP, pairValue, pairNote;

  private:
    HWND button(const wchar_t *title, int id);
    HWND child(const wchar_t *cls, const wchar_t *title, int id, DWORD style);
    void place(HWND h, int x, int y, int width, int height);

    void box(float x, float y, float w, float h, unsigned color, float radius = 0);
    void border(float x, float y, float w, float h, unsigned color, float radius = 0);
    void text(const std::wstring &s, float x, float y, float w, float h, int font, unsigned color,
              bool center = false);
    void monitor(float x, float y, float size, unsigned color);
    bool beginDraw(HDC dc, const RECT &rc);
    void endDraw();
    void drawListRow(const DRAWITEMSTRUCT &item);
    std::wstring nameFor(const std::wstring &key) const;
    int px(int dip) const;
    HWND appearance{}, quick{}, more{}, accept{}, decline{}, save{}, cancel{}, feedback{}, tooltip{};
    std::vector<SavedDevice> devices;
    std::wstring editingKey, tip, notice;
    UINT dpi = 96;
    int width = 880, height = 520, rail = 240, left = 280, content = 560, form = 226;
    HFONT nativeFont{};
    std::array<HWND, 3> themeButtons{};
    SupervisorTheme theme = SupervisorTheme::System;
    const SupervisorColors *colors = &lightColors;
    std::wstring settingsPath;
    ID2D1Factory *factory{};
    IDWriteFactory *writer{};
    ID2D1DCRenderTarget *surface{};
    ID2D1SolidColorBrush *brush{};
    std::array<IDWriteTextFormat *, 5> formats{};
};
std::wstring FromUtf8(const std::string &text);
std::string ToUtf8(const std::wstring &text);
