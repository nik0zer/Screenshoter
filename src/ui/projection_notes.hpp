#pragma once
#include "note_presets.hpp"
#include <functional>
#include <string>
#include <vector>

class ProjectionNotes {
  public:
    ProjectionNotes() = default;
    ProjectionNotes(const ProjectionNotes &) = delete;
    ProjectionNotes &operator=(const ProjectionNotes &) = delete;
    ~ProjectionNotes() {
        clear();
    }
    void loadPresets() { presets.load(); }
    void showSettings(HWND owner, int index = -1);
    void settingsClosed(HWND h) {
        if (settings == h)
            settings = nullptr;
    }
    void refreshPresets(int changed);
    HWND open(HWND owner, POINT at);
    void followOwner();
    void setVisible(bool visible);
    void setDarkTheme(bool dark);
    void setScreenSize(SIZE size);
    void synchronize(const std::function<void(std::string)> &send, bool styledPeer = false);
    bool dialogMessage(MSG &msg) const;
    void clear();

  private:
    NotePresets presets;
    HWND settings{};
    std::vector<HWND> windows;
    std::vector<unsigned> published;
    SIZE screen{};
    unsigned nextId = 0;
    bool darkTheme = true;
};
