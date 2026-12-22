#pragma once

#include <string>

namespace unison {

// How the desktop app looks, apart from any sync job. Kept in
// veloUnison-desktop.json in the Unison directory. Missing or unreadable
// settings keep their defaults, and a failure to save is ignored: neither
// matters enough to interrupt a sync.
struct DesktopPreferences {
    bool performanceExpanded = true;
    int performanceSeconds   = 60; // Shown in the speed charts; 0 for the whole sync

    static DesktopPreferences load(const std::string& unisonDir);
    void save(const std::string& unisonDir) const;
};

} // namespace unison
