#pragma once

struct IMMDeviceEnumerator;

class AudioDeviceChanges {
  public:
    static constexpr unsigned playback = 1, microphone = 2;
    AudioDeviceChanges() = default;
    AudioDeviceChanges(const AudioDeviceChanges &) = delete;
    AudioDeviceChanges &operator=(const AudioDeviceChanges &) = delete;
    ~AudioDeviceChanges() { stop(); }
    void start();
    void stop();
    unsigned take();

  private:
    class Listener;
    IMMDeviceEnumerator *devices = nullptr;
    Listener *listener = nullptr;
    bool initializedCom = false;
};
