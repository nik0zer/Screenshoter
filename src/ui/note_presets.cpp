#include "note_presets.hpp"
#include "supervisor_view.hpp"
#include <glib.h>
#include <algorithm>
#include <array>
#include <cstdlib>
#include <cwctype>
#include <memory>

namespace {
using Values = std::array<int, 13>;
Values values(const NotePreset &p) {
    const auto &c = p.publishedColors();
    return {int(p.colors.background),
            int(p.colors.bubble),
            int(p.colors.text),
            p.viewerOpacity,
            p.clientOpacity,
            p.radius,
            p.headerPercent,
            p.inputPercent,
            p.frame,
            int(p.clientColors.has_value()),
            int(c.background),
            int(c.bubble),
            int(c.text)};
}
bool valid(const NotePreset &p) {
    return !p.name.empty() && p.name.size() <= 24 &&
           std::none_of(p.name.begin(), p.name.end(), [](wchar_t c) { return iswcntrl(c); }) &&
           p.colors.valid() && p.publishedColors().valid() && p.viewerOpacity >= 20 &&
           p.viewerOpacity <= 100 && p.clientOpacity >= 20 && p.clientOpacity <= 100 && p.radius >= 0 &&
           p.radius <= 56 && (p.headerPercent == 0 || (p.headerPercent >= 8 && p.headerPercent <= 28)) &&
           (p.inputPercent == 0 || (p.inputPercent >= 12 && p.inputPercent <= 45)) && p.frame >= 0 &&
           p.frame <= 2;
}
auto keyFile() {
    return std::unique_ptr<GKeyFile, decltype(&g_key_file_free)>(g_key_file_new(), g_key_file_free);
}
std::string group(int i) { return "Preset " + std::to_string(i); }
} // namespace
float NotePreset::headerHeight(float h) const {
    return headerPercent ? std::max(36.f, h * headerPercent / 100.f) : 48.f;
}
float NotePreset::inputHeight(float h) const {
    return inputPercent ? std::max(42.f, h * inputPercent / 100.f) : std::clamp((h - 78) / 6, 56.f, 100.f);
}
NotePresets::NotePresets()
    : entries{NotePreset{},
              {L"Мел", {0xF4F3EF, 0xFFFFFF, 0x1C2730}},
              {L"Индиго", {0x252A49, 0x383F64, 0xF3F4FF}}} {
    entries[1].frame = 1;
    entries[2].frame = 2;
}
void NotePresets::load() {
    const auto *dir = _wgetenv(L"LOCALAPPDATA");
    if (!dir)
        return;
    path = ToUtf8(std::wstring(dir) + L"\\Screenshoter\\supervisor\\note-presets.ini");
    auto f = keyFile();
    if (!g_key_file_load_from_file(f.get(), path.c_str(), G_KEY_FILE_NONE, nullptr))
        return;
    entries.resize(builtins);
    int count = g_key_file_get_integer(f.get(), "Library", "Count", nullptr);
    gchar *preferred = g_key_file_get_string(f.get(), "Library", "Default", nullptr);
    auto name = FromUtf8(preferred ? preferred : "");
    g_free(preferred);
    for (int i = 0; i < std::min(count, 512); ++i) {
        auto g = group(i);
        gchar *label = g_key_file_get_string(f.get(), g.c_str(), "Name", nullptr);
        gsize n = 0;
        gint *v = g_key_file_get_integer_list(f.get(), g.c_str(), "Values", &n, nullptr);
        if (label && v && (n == 9 || (n == Values{}.size() && (v[9] == 0 || v[9] == 1)))) {
            NotePreset p{FromUtf8(label),
                         {unsigned(v[0]), unsigned(v[1]), unsigned(v[2])},
                         v[3],
                         v[4],
                         v[5],
                         v[6],
                         v[7],
                         v[8]};
            if (n > 9 && v[9])
                p.clientColors = NoteColors{unsigned(v[10]), unsigned(v[11]), unsigned(v[12])};
            if (valid(p) && std::none_of(entries.begin(), entries.end(), [&](const auto &e) {
                    return !_wcsicmp(e.name.c_str(), p.name.c_str());
                }))
                entries.push_back(p);
        }
        g_free(label);
        g_free(v);
    }
    initial = 0;
    for (size_t i = 0; i < entries.size(); ++i)
        if (entries[i].name == name)
            initial = int(i);
}
bool NotePresets::save(int &index, NotePreset p, bool copy, bool makeDefault, std::wstring &error) {
    if (index < 0 || size_t(index) >= entries.size())
        return false;
    auto first = p.name.find_first_not_of(L" \t");
    p.name = first == p.name.npos ? L"" : p.name.substr(first, p.name.find_last_not_of(L" \t") - first + 1);
    if (!valid(p)) {
        error = L"Введите короткое имя пресета (до 24 символов).";
        return false;
    }
    bool append =
        copy || (index < builtins && (p.name != entries[index].name || values(p) != values(entries[index])));
    int dest = append ? int(entries.size()) : index;
    if (dest >= builtins + 512) {
        error = L"Библиотека пресетов заполнена.";
        return false;
    }
    auto used = [&](const std::wstring &n) {
        for (size_t i = 0; i < entries.size(); ++i)
            if (int(i) != dest && !_wcsicmp(entries[i].name.c_str(), n.c_str()))
                return true;
        return false;
    };
    if (append && p.name == entries[index].name) {
        auto base = p.name;
        for (int n = 2; used(p.name); ++n) {
            auto suffix = L" " + std::to_wstring(n);
            p.name = base.substr(0, 24 - suffix.size()) + suffix;
        }
    }
    if (used(p.name)) {
        error = L"Это имя уже занято. Выберите другое.";
        return false;
    }
    auto next = entries;
    if (append)
        next.push_back(p);
    else
        next[dest] = p;
    int preferred = makeDefault ? dest : (dest == initial ? 0 : initial);
    auto f = keyFile();
    g_key_file_set_integer(f.get(), "Library", "Count", int(next.size()) - builtins);
    g_key_file_set_string(f.get(), "Library", "Default", ToUtf8(next[preferred].name).c_str());
    for (size_t i = builtins; i < next.size(); ++i) {
        auto g = group(int(i) - builtins);
        auto v = values(next[i]);
        g_key_file_set_string(f.get(), g.c_str(), "Name", ToUtf8(next[i].name).c_str());
        g_key_file_set_integer_list(f.get(), g.c_str(), "Values", v.data(), v.size());
    }
    gsize length{};
    gchar *data = g_key_file_to_data(f.get(), &length, nullptr);
    bool ok =
        data && !path.empty() &&
        g_file_set_contents_full(path.c_str(), data, length, G_FILE_SET_CONTENTS_CONSISTENT, 0600, nullptr);
    g_free(data);
    if (!ok) {
        error = L"Не удалось сохранить пресет в профиле супервайзера.";
        return false;
    }
    index = dest;
    initial = preferred;
    entries.swap(next);
    return true;
}
