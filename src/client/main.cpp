#define _WIN32_WINNT 0x0A00
#define WIN32_LEAN_AND_MEAN // Уменьшает размер заголовков Windows
#include <windows.h>
#include <roapi.h>
#include <objidl.h>         // Для PROPID и др., нужно перед gdiplus.h
#include <gdiplus.h>       // Для сохранения в PNG
#include <shellscalingapi.h> // Для SetProcessDpiAwarenessContext (улучшение качества)
#include <string>
#include <filesystem>     // Требуется C++17
#include <chrono>
#include <ctime>

// Линкуем необходимые библиотеки
#pragma comment (lib,"Gdiplus.lib")
#pragma comment (lib,"Shcore.lib") // Необходимо для SetProcessDpiAwarenessContext

#include "../ui/application.hpp"

const std::filesystem::path SAVE_DIRECTORY = L"C:\\SS";
bool TakeScreenshotAndSave(bool testProfile);

int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR, int show) {
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token, &input, nullptr) != Gdiplus::Ok) return 1;
    const HRESULT apartment = RoInitialize(RO_INIT_SINGLETHREADED);
    const int result = RunApplication(instance, show, TakeScreenshotAndSave);
    if (SUCCEEDED(apartment)) RoUninitialize();
    Gdiplus::GdiplusShutdown(token);
    return result;
}

// --- Реализация функций ---
// Определяет, в какой четверти экрана находится курсор мыши в момент вызова.
// Возвращает один из: LEFT_UP, LEFT_DOWN, RIGHT_UP, RIGHT_DOWN.
// Координаты курсора физические (приложение DPI-aware), поэтому сравниваются
// напрямую с половинами SM_CXSCREEN / SM_CYSCREEN.
const wchar_t* GetMouseQuadrant() {
    POINT pt = {0, 0};
    GetCursorPos(&pt);
    int screenWidth = GetSystemMetrics(SM_CXSCREEN);
    int screenHeight = GetSystemMetrics(SM_CYSCREEN);

    bool left = pt.x < screenWidth / 2;
    bool up   = pt.y < screenHeight / 2;

    if (left)  return up ? L"LEFT_UP"  : L"LEFT_DOWN";
    else       return up ? L"RIGHT_UP" : L"RIGHT_DOWN";
}

// Генерирует уникальное имя файла на основе времени с расширением .png.
// Перед расширением дописывается четверть экрана, где была мышь.
std::wstring GenerateUniqueFilename() {
    auto now = std::chrono::system_clock::now();
    auto now_c = std::chrono::system_clock::to_time_t(now);
    std::tm now_tm;
    localtime_s(&now_tm, &now_c); // Потокобезопасная версия

    wchar_t buffer[128];
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;
    // Формат: Screenshot_YYYYMMDD_HHMMSS_ms_QUADRANT.png
    swprintf_s(buffer, sizeof(buffer)/sizeof(wchar_t), L"Screenshot_%04d%02d%02d_%02d%02d%02d_%03lld_%ls.png",
               now_tm.tm_year + 1900, now_tm.tm_mon + 1, now_tm.tm_mday,
               now_tm.tm_hour, now_tm.tm_min, now_tm.tm_sec, ms.count(), GetMouseQuadrant());

    return std::wstring(buffer);
}

// Вспомогательная функция для получения CLSID кодировщика GDI+
int GetEncoderClsid(const WCHAR* format, CLSID* pClsid) {
    UINT num = 0;  // number of image encoders
    UINT size = 0; // size of the image encoder array in bytes

    Gdiplus::ImageCodecInfo* pImageCodecInfo = NULL;

    Gdiplus::GetImageEncodersSize(&num, &size);
    if (size == 0) return -1; // Failure

    pImageCodecInfo = (Gdiplus::ImageCodecInfo*)(malloc(size));
    if (pImageCodecInfo == NULL) return -1; // Failure

    Gdiplus::GetImageEncoders(num, size, pImageCodecInfo);

    for (UINT j = 0; j < num; ++j) {
        if (wcscmp(pImageCodecInfo[j].MimeType, format) == 0) {
            *pClsid = pImageCodecInfo[j].Clsid;
            free(pImageCodecInfo);
            return j; // Success
        }
    }

    free(pImageCodecInfo);
    return -1; // Failure
}

// Сохраняет HBITMAP в PNG файл с использованием GDI+
bool SaveBitmapToPNG(HBITMAP hBitmap, const std::wstring& filename) {
    if (!hBitmap) return false;

    Gdiplus::Bitmap bitmap(hBitmap, NULL);
    if (bitmap.GetLastStatus() != Gdiplus::Ok) {
        return false;
    }

    CLSID pngClsid;
    // Получаем CLSID для PNG кодировщика
    if (GetEncoderClsid(L"image/png", &pngClsid) < 0) {
        return false;
    }

    // Сохраняем изображение
    Gdiplus::Status status = bitmap.Save(filename.c_str(), &pngClsid, NULL);

    return (status == Gdiplus::Ok);
}

// Функция захвата и сохранения скриншота
bool TakeScreenshotAndSave(bool testProfile) {
    HDC hScreenDC = NULL, hMemoryDC = NULL;
    HBITMAP hBitmap = NULL, hOldBitmap = NULL;
    int screenWidth = 0, screenHeight = 0;

    bool saved = false;
    try {
        auto directory = SAVE_DIRECTORY;
        if (testProfile) {
            auto profile = _wgetenv(L"LOCALAPPDATA");
            if (!profile) return false;
            directory = std::filesystem::path(profile) / L"test-png";
        }
        std::filesystem::create_directories(directory);
        // 1. Получаем РЕАЛЬНЫЕ размеры экрана (благодаря DPI Awareness)
        screenWidth = GetSystemMetrics(SM_CXSCREEN);
        screenHeight = GetSystemMetrics(SM_CYSCREEN);
        if (screenWidth == 0 || screenHeight == 0) throw std::runtime_error("Не удалось получить размеры экрана");

        // 2. Получаем Device Context экрана
        hScreenDC = GetDC(NULL);
        if (!hScreenDC) throw std::runtime_error("Не удалось получить Screen DC");

        // 3. Создаем совместимый DC в памяти
        hMemoryDC = CreateCompatibleDC(hScreenDC);
        if (!hMemoryDC) throw std::runtime_error("Не удалось создать Memory DC");

        // 4. Создаем совместимый Bitmap для скриншота (реального размера)
        hBitmap = CreateCompatibleBitmap(hScreenDC, screenWidth, screenHeight);
        if (!hBitmap) throw std::runtime_error("Не удалось создать Bitmap");

        // 5. Выбираем наш Bitmap в Memory DC
        hOldBitmap = (HBITMAP)SelectObject(hMemoryDC, hBitmap);
        if (!hOldBitmap) throw std::runtime_error("Не удалось выбрать Bitmap в DC");

        // 6. Копируем изображение с экрана в Memory DC (пиксель в пиксель)
        if (!BitBlt(hMemoryDC, 0, 0, screenWidth, screenHeight, hScreenDC, 0, 0, SRCCOPY)) {
            throw std::runtime_error("Не удалось выполнить BitBlt");
        }

        // --- Восстанавливаем старый битмап ДО сохранения ---
        SelectObject(hMemoryDC, hOldBitmap);
        hOldBitmap = NULL; // Чтобы не пытаться выбрать еще раз в блоке finally

        // 7. Генерируем путь к файлу
        auto filename = (directory / GenerateUniqueFilename()).wstring();
        // 8. Сохраняем Bitmap в PNG файл
        if (!SaveBitmapToPNG(hBitmap, filename)) {
            throw std::runtime_error("Не удалось сохранить Bitmap в PNG файл");
        }

        saved = true;
    } catch (const std::exception&) {
        saved = false;
    }

    // 9. Очистка ресурсов GDI
    if (hOldBitmap) SelectObject(hMemoryDC, hOldBitmap); // На всякий случай
    if (hBitmap) DeleteObject(hBitmap);
    if (hMemoryDC) DeleteDC(hMemoryDC);
    if (hScreenDC) ReleaseDC(NULL, hScreenDC);
    return saved;
}
