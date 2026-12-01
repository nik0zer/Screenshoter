#include "desktop_source.hpp"
#include "../capture/capture_api.h"
#include <cstring>
#include "capture_module.hpp"
#include <windows.h>

bool DesktopSource::start(GstElement *element, std::string &error) {
    HMODULE module = captureModule();
    auto capture =
        module ? reinterpret_cast<ProjectionCapture>(GetProcAddress(module, "CapturePrimary")) : nullptr;
    if (!capture) {
        error = "ScreenshoterCapture.dll unavailable";
        return false;
    }
    source = GST_APP_SRC(gst_object_ref(element));
    active = true;
    width = height = 0;
    try {
        thread = std::thread([this, capture] {
            auto running = [](void *p) -> int { return static_cast<DesktopSource *>(p)->active.load(); };
            auto publish = [](void *p, const uint8_t *data, int w, int h, unsigned stride) {
                static_cast<DesktopSource *>(p)->frame(data, w, h, stride);
            };
            long result = capture(this, running, publish);
            if (active.load())
                GST_ELEMENT_ERROR(source, RESOURCE, READ,
                                  ("Windows Graphics Capture stopped (0x%08lx)", result), (nullptr));
        });
    } catch (const std::exception &e) {
        stop();
        error = e.what();
        return false;
    }
    return true;
}
void DesktopSource::frame(const uint8_t *data, int w, int h, unsigned stride) {
    if (!active.load() || w <= 0 || h <= 0 || w > 16384 || h > 16384 || stride < unsigned(w) * 4)
        return;
    bool first = width == 0;
    if (w != width || h != height) {
        auto *caps = gst_caps_new_simple("video/x-raw", "format", G_TYPE_STRING, "BGRA", "width", G_TYPE_INT,
                                         w, "height", G_TYPE_INT, h, "pixel-aspect-ratio", GST_TYPE_FRACTION,
                                         1, 1, "framerate", GST_TYPE_FRACTION, 30, 1, nullptr);
        gst_app_src_set_caps(source, caps);
        gst_caps_unref(caps);
        width = w;
        height = h;
    }
    auto row = size_t(w) * 4;
    auto *buffer = gst_buffer_new_allocate(nullptr, row * h, nullptr);
    if (!buffer)
        return;
    GstMapInfo map{};
    if (!gst_buffer_map(buffer, &map, GST_MAP_WRITE)) {
        gst_buffer_unref(buffer);
        return;
    }
    for (int y = 0; y < h; ++y)
        std::memcpy(map.data + row * y, data + size_t(y) * stride, row);
    gst_buffer_unmap(buffer, &map);
    GST_BUFFER_DURATION(buffer) = GST_SECOND / 30;
    if (gst_app_src_push_buffer(source, buffer) == GST_FLOW_OK && first) {
        auto *fields = gst_structure_new_empty("projection-capture-ready");
        gst_element_post_message(GST_ELEMENT(source),
                                 gst_message_new_application(GST_OBJECT(source), fields));
    }
}
void DesktopSource::stop() {
    active = false;
    if (thread.joinable())
        thread.join();
    if (source)
        gst_object_unref(source);
    source = nullptr;
}
