#pragma once
#include <atomic>
#include <gst/app/gstappsrc.h>
#include <string>
#include <thread>

class DesktopSource {
  public:
    bool start(GstElement *source, std::string &error);
    void stop();
    ~DesktopSource() { stop(); }

  private:
    std::atomic_bool active{false};
    std::thread thread;
    GstAppSrc *source = nullptr;
    int width = 0, height = 0;
    void frame(const uint8_t *data, int w, int h, unsigned stride);
};
