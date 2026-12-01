#pragma once
#include <windows.h>
#include <string>
#include <optional>
#include <vector>

constexpr UINT PresetSaved = WM_APP + 31, SettingsClosed = WM_APP + 32, EditNotePreset = WM_APP + 33;

struct NoteColors {
    unsigned background = 0x202226, bubble = 0x36393F, text = 0xF5F5F3;
    bool valid() const { return background <= 0xffffff && bubble <= 0xffffff && text <= 0xffffff; }
};
struct NotePreset {
    std::wstring name = L"Графит";
    NoteColors colors;
    int viewerOpacity = 63, clientOpacity = 63, radius = 24;
    int headerPercent = 0, inputPercent = 0; // Zero preserves the original automatic sizing.
    int frame = 0;                           // Follow the supervisor theme, light, dark.
    std::optional<NoteColors> clientColors;
    const NoteColors &publishedColors() const { return clientColors ? *clientColors : colors; }
    float headerHeight(float height) const;
    float inputHeight(float height) const;
};
class NotePresets {
  public:
    static constexpr int builtins = 3;
    NotePresets();
    void load();
    bool save(int &index, NotePreset value, bool copy, bool makeDefault, std::wstring &error);
    const std::vector<NotePreset> &all() const { return entries; }
    int preferred() const { return initial; }

  private:
    std::vector<NotePreset> entries;
    int initial = 0;
    std::string path;
};

HWND OpenNoteSettings(HWND parent, NotePresets &library, bool dark, int selected);
void SetNoteSettingsTheme(HWND dialog, bool dark);
