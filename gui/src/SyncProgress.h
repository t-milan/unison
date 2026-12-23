#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>

namespace unison {

enum class SyncOperation {
    Starting, Copying, CopyingSmallFiles, CopyingLargeFile, Replacing, Deleting, Renaming, UpdatingDetails, Merging,
    Checking, SavingHistory, WaitingForAnswer, Pausing, Paused, Stopping
};

struct SpeedSample {
    double time;        // Seconds of syncing, without pauses
    double bytesPerSec;
    double itemsPerSec;
};

// What the progress window shows
struct SyncProgressState {
    // The active folder pair, source first. bothWays: changes go to both.
    std::string from, to;
    bool bothWays = false;
    std::string pairText; // "Pair 2 of 3", empty for one pair

    double fraction = 0;
    std::string timeText;  // "About 3–5 min remaining"
    std::string bytesText; // "34.0 of 50.0 GB"
    std::string itemsText; // "8,240 of 12,000 items"
    std::string elapsedText;

    SyncOperation operation = SyncOperation::Starting;
    std::string operationText;
    std::string note; // Why it is slow, if known
    std::string path; // Relative to the folders
    bool slow = false;

    double elapsed    = 0; // Seconds since the start, pauses included
    double activeTime = 0; // The clock of the samples
    std::vector<SpeedSample> newSamples; // Since the previous state

    bool paused = false; // Or about to
    bool canPause = false, canStop = false;
};

// Turns progress events into speeds, an estimate of the time left and an
// explanation of what is going on. Times are seconds on any steady clock.
//
// Copying takes time per byte and per item. The estimate learns both rates
// from the sync so far, so it holds when many small files follow a few large
// ones. How far the recent pace is from it gives the range.
class SyncProgressTracker {
public:
    static constexpr double kSampleInterval = 0.5;
    static constexpr double kStalledAfter   = 5;

    struct Counts {
        int64_t bytesDone = 0, bytesTotal = 0;
        int64_t itemsDone = 0, itemsTotal = 0;
    };

    void start(double now);
    void progress(double now, const Counts& counts, double fraction);
    // The kind of the current action; Copying is refined by what is measured
    void setOperation(double now, SyncOperation operation, const std::string& path);
    // Time doesn't count while held: paused, or waiting for an answer
    void setHeld(double now, bool held);
    bool isHeld() const { return heldSince_.has_value(); }

    // Takes a sample if one is due
    void tick(double now);

    // Fills in everything but the route, path labels and what can be clicked
    void fill(double now, SyncProgressState& state);

    // Lower and upper bound in seconds; none before there is enough to go by
    std::optional<std::array<double, 2>> remaining(double now) const;

private:
    struct Mark {
        double time;
        int64_t bytes, items;
    };

    double activeAt(double now) const;
    Mark before(double time) const; // The last mark at or before time

    double start_ = 0, held_ = 0;
    std::optional<double> heldSince_;
    double lastProgress_ = 0; // Active time
    Counts counts_;
    double fraction_ = 0;
    SyncOperation operation_ = SyncOperation::Starting;
    std::string path_;

    std::deque<Mark> marks_; // The last half minute, one per sample
    std::vector<SpeedSample> pending_;
    int64_t bytesAtItem_ = 0; // When the last item was finished
    double bestRate_ = 0; // Bytes per second, sustained for 5 s

    // Sums over the samples for the least squares fit time = a·bytes + b·items
    double sbb_ = 0, sbi_ = 0, sii_ = 0, stb_ = 0, sti_ = 0;

    std::optional<std::array<double, 2>> shown_;
    double shownAt_ = 0;
};

// "0:04", "8:12" or "1:02:03"
std::string formatClock(double seconds);
std::string formatCount(int64_t count);                         // "12,000"
std::string formatByteProgress(int64_t done, int64_t total);    // "34.0 of 50.0 GB"
std::string formatRemaining(double lowSeconds, double highSeconds);

} // namespace unison
