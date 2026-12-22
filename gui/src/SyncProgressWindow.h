#pragma once

#include "DesktopPreferences.h"
#include "SyncProgress.h"

#include <velo/Application.h>
#include <velo/TimeChart.h>
#include <velo/Widgets.h>

#include <functional>
#include <string>
#include <vector>

namespace unison {

// The progress of a sync in a window of its own beside the main one, which
// stays usable. The user can close it while the sync goes on and open it
// again: the speeds since the start are kept here.
class SyncProgressWindow {
public:
    // A sync has to take this long before the window opens
    static constexpr double kOpensAfter = 0.7;
    static constexpr int kChartsHeight  = 282; // Of the collapsible part, in logical pixels

    std::function<void(bool paused)> onPause;
    std::function<void()> onStop;
    std::function<void()> onClosed; // By the user

    SyncProgressWindow(velo::Application& app, velo::Window& main) : app_(app), main_(main) {}

    void setPreferencesDir(const std::string& unisonDir);

    // Null once the sync is over, which closes the window
    void update(const SyncProgressState* state);
    void open(); // Or brings it to the front
    bool isSyncing() const { return syncing_; }
    velo::Window* window() const { return window_; } // Null while closed

private:
    void bind();
    void show();       // state_ in the window
    void showSpeeds(); // The last sample
    void setExpanded(bool expanded, bool resize);
    void setTimeSpan(int seconds);

    velo::Application& app_;
    velo::Window& main_;
    velo::Window* window_ = nullptr;
    velo::TimeChart* transfer_ = nullptr;
    velo::TimeChart* items_    = nullptr;

    std::string preferencesDir_;
    DesktopPreferences preferences_;

    bool syncing_   = false;
    bool dismissed_ = false; // Closed by the user during this sync
    SyncProgressState state_;
    std::vector<velo::TimeChart::Point> transferHistory_, itemHistory_;
};

} // namespace unison
