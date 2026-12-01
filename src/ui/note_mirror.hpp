#pragma once
#include <windows.h>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace noteMirror {
constexpr int unit = 1000000;
constexpr size_t chunk = 24 * 1024;
constexpr unsigned maxNotes = 64;
constexpr BYTE opacity = 160;
RECT monitorRect();
RECT pictureRect(RECT video, SIZE screen);
RECT relativeRect(RECT body, RECT picture);
bool validImage(int width, int height);
std::string encode(const void *bgra, int width, int height);

class Client {
  public:
    Client();
    ~Client();
    Client(const Client &) = delete;
    Client &operator=(const Client &) = delete;
    // Commands are accepted only from the currently paired, projecting supervisor.
    bool receive(const std::string &message);
    void reposition();
    void clear();

  private:
    struct Mirror;
    std::map<unsigned, std::unique_ptr<Mirror>> mirrors;
};
} // namespace noteMirror
