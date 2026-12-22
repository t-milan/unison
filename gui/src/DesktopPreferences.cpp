#include "DesktopPreferences.h"

#include "Json.h"

#include <filesystem>
#include <fstream>
#include <iterator>

namespace unison {

namespace fs = std::filesystem;

namespace {

fs::path fileIn(const std::string& unisonDir) { return fs::u8path(unisonDir) / "veloUnison-desktop.json"; }

json::Value read(const std::string& unisonDir) {
    try {
        std::ifstream in(fileIn(unisonDir), std::ios::binary);
        if (!in) return json::Object{};
        auto value = json::parse(std::string(std::istreambuf_iterator<char>(in), {}));
        if (value.isObject()) return value;
    } catch (const std::exception&) {
    }
    return json::Object{};
}

} // namespace

DesktopPreferences DesktopPreferences::load(const std::string& unisonDir) {
    DesktopPreferences prefs;
    if (unisonDir.empty()) return prefs;
    const auto value = read(unisonDir);
    if (const auto* x = value.get("performanceExpanded")) prefs.performanceExpanded = x->asBool(true);
    if (const auto* x = value.get("performanceSeconds")) {
        const int seconds = x->asInt(60);
        if (seconds == 0 || seconds == 300) prefs.performanceSeconds = seconds;
    }
    return prefs;
}

void DesktopPreferences::save(const std::string& unisonDir) const {
    if (unisonDir.empty()) return;
    // Keeps what a newer version may have put there
    auto object = read(unisonDir).asObject();
    object["performanceExpanded"] = performanceExpanded;
    object["performanceSeconds"]  = performanceSeconds;
    std::error_code error;
    const auto file = fileIn(unisonDir);
    auto temporary  = file;
    temporary += ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary);
        out << json::stringify(json::Value(std::move(object))) << '\n';
        if (!out.flush()) return;
    }
    fs::rename(temporary, file, error);
    if (error) fs::remove(temporary, error);
}

} // namespace unison
