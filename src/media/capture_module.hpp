#pragma once
#include <filesystem>
#include <windows.h>

// Load only our adjacent bridge. Keep it available for the WinRT consent operation and capture worker.
inline HMODULE captureModule() {
    static HMODULE module = []() -> HMODULE {
        wchar_t path[32768];
        DWORD size = GetModuleFileNameW(nullptr, path, 32768);
        if (!size || size >= 32768)
            return nullptr;
        const auto dll = std::filesystem::path(path).parent_path() / L"ScreenshoterCapture.dll";
        return LoadLibraryExW(dll.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    }();
    return module;
}
