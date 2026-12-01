#pragma once
#include <windows.h>

// The panel belongs to one local projection. Hiding it preserves the draft until that projection ends.
class ProjectionNotes {
  public:
    bool open(HWND owner, POINT at);
    void followOwner();
    void hide();
    void clear();
    HWND window{};
};
