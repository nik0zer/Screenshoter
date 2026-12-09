#define NOMINMAX
#include "border_access.hpp"
#include "capture_api.h"
#include <windows.h>
#include <appmodel.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Metadata.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Security.Authorization.AppCapabilityAccess.h>

using namespace winrt;
using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::Graphics::Capture;
using namespace winrt::Windows::Security::Authorization::AppCapabilityAccess;

namespace {
constexpr auto preferenceKey = L"Software\\Screenshoter\\Client";
constexpr auto preferenceName = L"PreferBorderlessCapture";
using Request = IAsyncOperation<AppCapabilityAccessStatus>;

bool supported() {
    UINT32 length = 0;
    return GetCurrentPackageFullName(&length, nullptr) == ERROR_INSUFFICIENT_BUFFER &&
           Metadata::ApiInformation::IsPropertyPresent(
               L"Windows.Graphics.Capture.GraphicsCaptureSession", L"IsBorderRequired");
}

bool optedIn() {
    DWORD value = 0, size = sizeof(value);
    return RegGetValueW(HKEY_CURRENT_USER, preferenceKey, preferenceName, RRF_RT_REG_DWORD,
                        nullptr, &value, &size) == ERROR_SUCCESS && value == 1;
}
BorderResult save(bool enabled) {
    DWORD value = enabled ? 1 : 0;
    if (RegSetKeyValueW(HKEY_CURRENT_USER, preferenceKey, preferenceName, REG_DWORD,
                        &value, sizeof(value)) != ERROR_SUCCESS)
        return BorderFailed;
    return enabled ? BorderEnabled : BorderRequired;
}

AppCapabilityAccessStatus access() {
    return AppCapability::Create(L"graphicsCaptureWithoutBorder").CheckAccess();
}
}

bool useWindowsBorderlessPermission() noexcept {
    try {
        return optedIn() && supported() && access() == AppCapabilityAccessStatus::Allowed;
    } catch (...) {
        return false;
    }
}

// The UI thread owns the pending WinRT operation and polls it without blocking its message loop.
extern "C" BorderResult __cdecl ConfigureCaptureBorder(BorderAction action, void **pending) noexcept {
    try {
        if (!pending)
            return BorderFailed;
        if (*pending) {
            Request request{*pending, take_ownership_from_abi};
            *pending = nullptr;
            if (action == BorderCancel) {
                request.Cancel();
                return BorderRequired;
            }
            if (request.Status() == AsyncStatus::Started) {
                *pending = detach_abi(request);
                return BorderPending;
            }
            if (request.Status() != AsyncStatus::Completed)
                return BorderFailed;
            return request.GetResults() == AppCapabilityAccessStatus::Allowed ? save(true) : BorderDenied;
        }
        if (action == BorderRestore)
            return save(false);
        if (!supported())
            return BorderUnavailable;
        auto permission = access();
        if (permission == AppCapabilityAccessStatus::NotDeclaredByApp)
            return BorderUnavailable;
        if (action == BorderAsk) {
            auto request = GraphicsCaptureAccess::RequestAccessAsync(GraphicsCaptureAccessKind::Borderless);
            *pending = detach_abi(request);
            return BorderPending;
        }
        return optedIn() && permission == AppCapabilityAccessStatus::Allowed ? BorderEnabled : BorderRequired;
    } catch (...) {
        return BorderFailed;
    }
}
