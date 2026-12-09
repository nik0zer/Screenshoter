#include "audio_input.hpp"
#include <gst/app/gstappsink.h>
#include <windows.h>
#include <mmdeviceapi.h>
#include <initguid.h>
#include <functiondiscoverykeys_devpkey.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace {
std::string defaultDevice(IMMDeviceEnumerator *devices, EDataFlow flow, ERole role) {
    IMMDevice *device = nullptr;
    if (!devices || FAILED(devices->GetDefaultAudioEndpoint(flow, role, &device)))
        return "(нет устройства)";
    IPropertyStore *properties = nullptr;
    PROPVARIANT value{};
    std::string name = "(имя недоступно)";
    if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &properties))) {
        if (SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName, &value)) && value.vt == VT_LPWSTR) {
            gchar *utf8 = g_utf16_to_utf8(reinterpret_cast<const gunichar2 *>(value.pwszVal), -1,
                                          nullptr, nullptr, nullptr);
            if (utf8) {
                name = utf8;
                g_free(utf8);
            }
        }
        PropVariantClear(&value);
        properties->Release();
    }
    device->Release();
    return name;
}

struct Meter {
    GstElement *pipeline = nullptr;
    GstAppSink *sink = nullptr;
    std::string error;
    unsigned packets = 0;
    double peak = 0, tone = 0;

    void start(bool loopback) {
        GError *detail = nullptr;
        pipeline = gst_parse_launch("audioconvert name=convert ! audio/x-raw,format=F32LE,channels=1,"
                                    "rate=48000 ! appsink name=meter sync=false max-buffers=12 drop=true",
                                    &detail);
        if (!detail && pipeline) {
            GstElement *source = createProjectionAudioInput(loopback, &detail);
            if (source && !detail) {
                gst_bin_add(GST_BIN(pipeline), source);
                auto *convert = gst_bin_get_by_name(GST_BIN(pipeline), "convert");
                bool linked = gst_element_link(source, convert);
                gst_object_unref(convert);
                sink = GST_APP_SINK(gst_bin_get_by_name(GST_BIN(pipeline), "meter"));
                if (!linked)
                    error = "Не удалось подключить источник звука";
                else if (gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
                    error = "Не удалось запустить источник звука";
            } else if (source) {
                gst_object_unref(source);
            }
        }
        if (detail) {
            error = detail->message;
            g_error_free(detail);
        }
    }
    void read() {
        if (!pipeline)
            return;
        auto *bus = gst_element_get_bus(pipeline);
        if (auto *msg = gst_bus_pop_filtered(bus, GST_MESSAGE_ERROR)) {
            GError *detail = nullptr;
            gst_message_parse_error(msg, &detail, nullptr);
            if (detail) {
                error = detail->message;
                g_error_free(detail);
            }
            gst_message_unref(msg);
        }
        gst_object_unref(bus);
        if (!sink || !error.empty())
            return;
        const double coeff = 2 * std::cos(2 * 3.141592653589793 * 997 / 48000);
        while (auto *sample = gst_app_sink_try_pull_sample(sink, 0)) {
            GstBuffer *buffer = gst_sample_get_buffer(sample);
            GstMapInfo data{};
            if (gst_buffer_map(buffer, &data, GST_MAP_READ)) {
                const auto *pcm = reinterpret_cast<const float *>(data.data);
                const auto count = data.size / sizeof(float);
                double a = 0, b = 0;
                for (size_t i = 0; i < count; ++i) {
                    peak = std::max(peak, std::abs(static_cast<double>(pcm[i])));
                    double next = pcm[i] + coeff * a - b;
                    b = a;
                    a = next;
                }
                if (count) {
                    tone = std::max(tone, 2 * std::sqrt(std::max(0.0, a*a + b*b - coeff*a*b)) / count);
                    ++packets;
                }
                gst_buffer_unmap(buffer, &data);
            }
            gst_sample_unref(sample);
        }
    }
    void report(const char *label) const {
        std::printf("%s: ", label);
        if (!error.empty())
            std::printf("%s\n", error.c_str());
        else if (!packets)
            std::puts("нет аудиоданных");
        else if (peak == 0)
            std::printf("тишина (%u пакетов)\n", packets);
        else
            std::printf("пик %.1f dBFS (%u пакетов)\n", 20 * std::log10(peak), packets);
    }
    ~Meter() {
        if (pipeline)
            gst_element_set_state(pipeline, GST_STATE_NULL);
        if (sink)
            gst_object_unref(sink);
        if (pipeline)
            gst_object_unref(pipeline);
    }
};
}

int main() {
    SetConsoleOutputCP(CP_UTF8);
    std::puts("Проверка звука Screenshoter. Все измерения выполняются на этом ПК.");
    HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IMMDeviceEnumerator *devices = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(&devices)))) {
        for (auto flow : {eRender, eCapture}) {
            auto name = defaultDevice(devices, flow, eConsole);
            std::printf("%s: %s\n", flow == eRender ? "Выход Windows" : "Вход Windows", name.c_str());
            auto media = defaultDevice(devices, flow, eMultimedia);
            if (media != name)
                std::printf("  Для мультимедиа: %s\n", media.c_str());
        }
        devices->Release();
    }
    gst_init(nullptr, nullptr);
    {
        Meter system, mic;
        std::puts("Включите видео и скажите несколько слов. Для запуска проверки нажмите Enter.");
        std::getchar();
        system.start(true);
        mic.start(false);
        auto measure = [&](unsigned seconds) {
            auto until = GetTickCount64() + seconds * 1000;
            do {
                system.read();
                mic.read();
                Sleep(10);
            } while (GetTickCount64() < until);
        };
        measure(6);
        system.report("Системный звук во время видео");
        mic.report("Микрофон");
        std::puts("Поставьте видео на паузу и нажмите Enter. Прозвучит тихий контрольный тон.");
        std::getchar();
        measure(1);
        system.tone = 0;
        measure(1);
        double background = system.tone;
        GError *error = nullptr;
        auto *factory = gst_element_factory_find("wasapi2sink");
        std::string graph = "audiotestsrc freq=997 volume=0.04 is-live=true ! audioconvert ! audioresample ! ";
        graph += factory ? "wasapi2sink" : "wasapisink";
        if (factory)
            gst_object_unref(factory);
        auto *player = gst_parse_launch(graph.c_str(), &error);
        if (player && !error && gst_element_set_state(player, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE) {
            system.tone = 0;
            measure(2);
            auto *bus = gst_element_get_bus(player);
            auto *msg = gst_bus_pop_filtered(bus, GST_MESSAGE_ERROR);
            if (msg) {
                gst_message_parse_error(msg, &error, nullptr);
                gst_message_unref(msg);
            } else {
                std::printf("Тон на системном входе: %s (сигнал %.5f, фон %.5f)\n",
                            system.tone > std::max(0.001, background * 3) ? "обнаружен" : "не обнаружен",
                            system.tone, background);
            }
            gst_object_unref(bus);
        } else if (!error) {
            std::puts("Не удалось запустить проверочный тон");
        }
        if (error) {
            std::printf("Воспроизведение тона: %s\n", error->message);
            g_error_free(error);
        }
        if (player) {
            gst_element_set_state(player, GST_STATE_NULL);
            gst_object_unref(player);
        }
    }
    if (SUCCEEDED(init))
        CoUninitialize();
}
