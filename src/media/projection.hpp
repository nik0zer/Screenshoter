#pragma once
#include "desktop_source.hpp"
#include <functional>
#include <gst/gst.h>
#include <string>
#include <vector>

class Projection {
  public:
    using Notify = std::function<void(const std::string &, const std::string &)>;
    Projection() = default;
    Projection(const Projection &) = delete;
    Projection &operator=(const Projection &) = delete;
    ~Projection() { close(); }
    bool open(bool sender, bool synthetic, uintptr_t videoWindow, std::string &error);
    bool receive(const std::string &type, const std::string &data, std::string &error);
    void poll(const Notify &notify);
    void close();
    unsigned videoFrames() const;
    unsigned audioBuffers() const;

  private:
    DesktopSource desktop;
    GstElement *pipeline = nullptr, *peer = nullptr;
    GstElement *encoder = nullptr;
    gint64 nextStats = 0;
    GstBus *bus = nullptr;
    bool hasRemote = false;
    std::vector<std::pair<unsigned, std::string>> pendingIce;
    bool description(bool offer, std::string &text, std::string &error);
    void addAudioInput(bool loopback);
};
