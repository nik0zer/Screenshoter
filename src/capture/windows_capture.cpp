#define NOMINMAX
#include "capture_api.h"
#include "border_access.hpp"
#include <atomic>
#include <chrono>
#include <d3d11.h>
#include <dxgi.h>
#include <memory>
#include <thread>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <windows.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>

using namespace winrt;
using namespace winrt::Windows::Graphics::Capture;
using namespace winrt::Windows::Graphics::DirectX;
using winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice;
using namespace std::chrono_literals;

namespace {
struct Apartment {
    Apartment() { init_apartment(apartment_type::multi_threaded); }
    ~Apartment() { uninit_apartment(); }
};
bool interactiveDesktop() {
    HDESK desktop = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!desktop)
        return false;
    wchar_t name[128]{};
    DWORD bytes = 0;
    bool usable = GetUserObjectInformationW(desktop, UOI_NAME, name, sizeof(name), &bytes) &&
                  !_wcsicmp(name, L"Default");
    CloseDesktop(desktop);
    return usable;
}
} // namespace
extern "C" long __cdecl CapturePrimary(void *user, ProjectionRunning running,
                                       ProjectionFrame publish) noexcept {
    try {
        Apartment apartment;
        if (!GraphicsCaptureSession::IsSupported() || !interactiveDesktop())
            return E_ACCESSDENIED;
        auto factory = get_activation_factory<GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
        GraphicsCaptureItem item{nullptr};
        auto monitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
        check_hresult(factory->CreateForMonitor(monitor, guid_of<GraphicsCaptureItem>(), put_abi(item)));
        com_ptr<ID3D11Device> device;
        com_ptr<ID3D11DeviceContext> context;
        check_hresult(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                        D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                                        device.put(), nullptr, context.put()));
        auto dxgi = device.as<IDXGIDevice>();
        com_ptr<::IInspectable> inspectable;
        check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgi.get(), inspectable.put()));
        auto graphicsDevice = inspectable.as<IDirect3DDevice>();
        constexpr auto format = DirectXPixelFormat::B8G8R8A8UIntNormalized;
        auto size = item.Size();
        auto pool = Direct3D11CaptureFramePool::CreateFreeThreaded(graphicsDevice, format, 2, size);
        auto session = pool.CreateCaptureSession(item);
        // On earlier WGC versions the system border is mandatory.
        if (auto border = session.try_as<IGraphicsCaptureSession3>(); border && useWindowsBorderlessPermission()) {
            try {
                border.IsBorderRequired(false);
            } catch (const hresult_error &) {
                // Access may have been revoked. The new session defaults to a required border.
                session.IsBorderRequired(true);
            }
        }
        auto closed = std::make_shared<std::atomic_bool>(false);
        auto revoked =
            item.Closed(auto_revoke, [closed](auto const &, auto const &) { closed->store(true); });
        session.StartCapture();
        com_ptr<ID3D11Texture2D> staging;
        auto nextDesktopCheck = std::chrono::steady_clock::now();
        auto lastFrame = nextDesktopCheck;
        bool haveFrame = false;
        while (running(user) && !closed->load()) {
            auto now = std::chrono::steady_clock::now();
            if (now >= nextDesktopCheck) {
                if (!interactiveDesktop())
                    return E_ACCESSDENIED;
                nextDesktopCheck = now + 500ms;
            }
            auto frame = pool.TryGetNextFrame();
            bool update = bool(frame);
            if (frame) {
                auto actual = frame.ContentSize();
                if (actual.Width <= 0 || actual.Height <= 0)
                    return E_BOUNDS;
                if (actual.Width != size.Width || actual.Height != size.Height) {
                    frame.Close();
                    size = actual;
                    staging = nullptr;
                    haveFrame = false;
                    pool.Recreate(graphicsDevice, format, 2, size);
                    continue;
                }
                auto access =
                    frame.Surface()
                        .as<::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
                com_ptr<ID3D11Texture2D> texture;
                check_hresult(access->GetInterface(IID_PPV_ARGS(texture.put())));
                D3D11_TEXTURE2D_DESC desc{};
                texture->GetDesc(&desc);
                if (desc.Width < UINT(size.Width) || desc.Height < UINT(size.Height))
                    return E_BOUNDS;
                if (!staging) {
                    desc.BindFlags = 0;
                    desc.MiscFlags = 0;
                    desc.Usage = D3D11_USAGE_STAGING;
                    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    check_hresult(device->CreateTexture2D(&desc, nullptr, staging.put()));
                }
                context->CopyResource(staging.get(), texture.get());
                frame.Close();
                haveFrame = true;
            }
            if (haveFrame && (update || now - lastFrame >= 250ms)) {
                D3D11_MAPPED_SUBRESOURCE map{};
                check_hresult(context->Map(staging.get(), 0, D3D11_MAP_READ, 0, &map));
                publish(user, static_cast<const uint8_t *>(map.pData), size.Width, size.Height,
                        map.RowPitch);
                context->Unmap(staging.get(), 0);
                lastFrame = now;
            }
            std::this_thread::sleep_until(now + 33ms);
        }
        session.Close();
        pool.Close();
        return closed->load() ? E_ABORT : S_OK;
    } catch (...) {
        return to_hresult();
    }
}
