#pragma once
#include <windows.h>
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
    HWND open(HWND owner, POINT at);
    void followOwner();
    void setVisible(bool visible);
    void setDarkTheme(bool dark);
    void setScreenSize(SIZE size);
    void synchronize(const std::function<void(std::string)> &send);
    bool dialogMessage(MSG &msg) const;
    void clear();

  private:
    std::vector<HWND> windows;
    std::vector<unsigned> published;
    SIZE screen{};
    unsigned nextId = 0;
    bool darkTheme = true;
};
