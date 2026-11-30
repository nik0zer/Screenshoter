#include "projection.hpp"
#include <chrono>
#include <iostream>
#include <thread>

int main(int argc, char **argv) {
    const bool generated = !(argc == 2 && std::string(argv[1]) == "--devices");
    gst_init(nullptr, nullptr);
    // By default both tracks are synthetic. --devices opts into local capture.
    const unsigned frames = generated ? 120 : 10;
    for (int attempt = 0; attempt < 2; ++attempt) {
        Projection client, supervisor;
        std::string error;
        if (!supervisor.open(false, true, 0, error) || !client.open(true, generated, 0, error)) {
            std::cerr << error << '\n';
            return 1;
        }
        auto relay = [&](Projection &other, const std::string &type, const std::string &data) {
            if (type == "error" || type == "warning")
                error = data;
            else if (error.empty())
                other.receive(type, data, error);
        };
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        while (std::chrono::steady_clock::now() < deadline && error.empty()) {
            while (g_main_context_iteration(nullptr, false)) {
            }
            client.poll([&](auto &type, auto &data) { relay(supervisor, type, data); });
            supervisor.poll([&](auto &type, auto &data) { relay(client, type, data); });
            if (supervisor.videoFrames() >= frames && supervisor.audioBuffers() >= 10)
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        std::cout << supervisor.videoFrames() << " video frames, " << supervisor.audioBuffers()
                  << " audio buffers\n";
        if (!error.empty() || supervisor.videoFrames() < frames || supervisor.audioBuffers() < 10) {
            std::cerr << error << '\n';
            return 1;
        }
    }
}
