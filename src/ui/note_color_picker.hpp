#pragma once
#include <windows.h>
#include <functional>
void PickNoteColor(HWND owner, const wchar_t *title, unsigned original, bool dark,
                   const std::function<void(unsigned)> &preview);
