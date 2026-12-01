#pragma once
#include <windows.h>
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
    bool dialogMessage(MSG &msg) const;
    void clear();

  private:
    std::vector<HWND> windows;
};
