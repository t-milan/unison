#include "SyncProgress.h"

#include "SyncTypes.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace unison {

namespace {

constexpr double kMiB          = 1024.0 * 1024.0;
constexpr double kSpeedWindow  = 1.5; // Seconds a speed is averaged over
constexpr double kFirstEstimate = 3;
// What an item costs besides its bytes: a usual value, how many squared items
// per sample it counts for, and the least it can be
constexpr double kItemSeconds    = 0.01;
constexpr double kItemPrior      = 400;
constexpr double kMinItemSeconds = 0.001;
constexpr double kSmallFile    = 1 * kMiB;
constexpr double kLargeFile    = 20 * kMiB;

const char* operationText(SyncOperation operation) {
    switch (operation) {
    case SyncOperation::Starting:          return "Starting";
    case SyncOperation::Copying:           return "Copying files";
    case SyncOperation::CopyingSmallFiles: return "Copying small files";
    case SyncOperation::CopyingLargeFile:  return "Copying a large file";
    case SyncOperation::Replacing:         return "Updating files";
    case SyncOperation::Deleting:          return "Deleting";
    case SyncOperation::Renaming:          return "Renaming";
    case SyncOperation::UpdatingDetails:   return "Updating file details";
    case SyncOperation::Merging:           return "Merging changes";
    case SyncOperation::Checking:          return "Checking files";
    case SyncOperation::SavingHistory:     return "Saving sync history";
    case SyncOperation::WaitingForAnswer:  return "Waiting for your answer";
    case SyncOperation::Pausing:           return "Pausing…";
    case SyncOperation::Paused:            return "Paused";
    case SyncOperation::Stopping:          return "Stopping…";
    }
    return "";
}

bool transfersFiles(SyncOperation operation) {
    return operation == SyncOperation::Copying || operation == SyncOperation::Replacing;
}

} // namespace

void SyncProgressTracker::start(double now) {
    *this  = {};
    start_ = now;
    marks_.push_back({0, 0, 0});
}

double SyncProgressTracker::activeAt(double now) const {
    return std::max(heldSince_.value_or(now) - start_ - held_, 0.0);
}

void SyncProgressTracker::progress(double now, const Counts& counts, double fraction) {
    const bool moved = counts.bytesDone != counts_.bytesDone || counts.itemsDone != counts_.itemsDone;
    if (moved) lastProgress_ = activeAt(now);
    counts_   = counts;
    fraction_ = std::clamp(fraction, 0.0, 1.0);
}

void SyncProgressTracker::setOperation(double now, SyncOperation operation, const std::string& path) {
    if (operation_ == operation && path_ == path) return;
    operation_    = operation;
    path_         = path;
    lastProgress_ = activeAt(now);
}

void SyncProgressTracker::setHeld(double now, bool held) {
    if (held == isHeld()) return;
    if (held) {
        heldSince_ = now;
    } else {
        held_ += now - *heldSince_;
        heldSince_.reset();
        lastProgress_ = activeAt(now);
    }
}

SyncProgressTracker::Mark SyncProgressTracker::before(double time) const {
    auto it = std::upper_bound(marks_.begin(), marks_.end(), time,
                               [](double t, const Mark& mark) { return t < mark.time; });
    return it == marks_.begin() ? *it : *(it - 1);
}

void SyncProgressTracker::tick(double now) {
    if (isHeld() || marks_.empty()) return;
    const double time = activeAt(now);
    const Mark last   = marks_.back();
    if (time - last.time < kSampleInterval) return;
    // Totals can only grow; a retry counts from the higher figure on
    const Mark mark = {time, std::max(counts_.bytesDone, last.bytes), std::max(counts_.itemsDone, last.items)};

    const double dt = time - last.time;
    const double mb = (mark.bytes - last.bytes) / kMiB, items = static_cast<double>(mark.items - last.items);
    if (mark.items > last.items) bytesAtItem_ = mark.bytes;
    sbb_ += mb * mb;
    sbi_ += mb * items;
    sii_ += items * items;
    stb_ += dt * mb;
    sti_ += dt * items;

    marks_.push_back(mark);
    while (marks_.size() > 2 && marks_[1].time <= time - 30) marks_.pop_front();

    const auto rate = [&](double window) {
        const Mark from = before(time - window);
        return SpeedSample{time, (mark.bytes - from.bytes) / (time - from.time),
                           (mark.items - from.items) / (time - from.time)};
    };
    pending_.push_back(rate(kSpeedWindow));
    if (time >= 5) bestRate_ = std::max(bestRate_, rate(5).bytesPerSec);
}

std::optional<std::array<double, 2>> SyncProgressTracker::remaining(double now) const {
    const double time = activeAt(now);
    const Mark last   = marks_.empty() ? Mark{} : marks_.back();
    if (time < kFirstEstimate || (last.bytes == 0 && last.items == 0)) return std::nullopt;
    if (last.bytes == 0 && counts_.bytesTotal > 0) return std::nullopt; // Nothing copied yet

    // A few large files say nothing about what an item costs by itself. Start
    // from a typical figure, which many small files soon outweigh.
    const double sii = sii_ + kItemPrior, sti = sti_ + kItemPrior * kItemSeconds;
    double a = 0, b = sti / sii; // Seconds per MiB and per item
    if (sbb_ > 0) {
        const double det = sbb_ * sii - sbi_ * sbi_; // Positive because of the prior
        a = (stb_ * sii - sti * sbi_) / det;
        b = (sti * sbb_ - stb_ * sbi_) / det;
        if (a <= 0) {
            a = 0;
            b = sti / sii;
        } else if (b < kMinItemSeconds) {
            b = kMinItemSeconds;
            a = std::max(stb_ - b * sbi_, 0.0) / sbb_;
        }
    }
    const auto cost = [&](double bytes, double items) { return a * bytes / kMiB + b * items; };
    // Squares favor the busy moments: scale to the time it really took
    const double explained = cost(static_cast<double>(last.bytes), static_cast<double>(last.items));
    if (explained <= 0) return std::nullopt;
    const double scale = last.time / explained;
    const double left  = scale * cost(static_cast<double>(std::max<int64_t>(counts_.bytesTotal - last.bytes, 0)),
                                      static_cast<double>(std::max<int64_t>(counts_.itemsTotal - last.items, 0)));

    // The recent pace, if it is as different as that
    const Mark from   = before(time - std::clamp(time / 3, 5.0, 20.0));
    const double span = time - from.time;
    const double worth = scale * cost(static_cast<double>(last.bytes - from.bytes),
                                      static_cast<double>(last.items - from.items));
    // Checking a large file moves no counts, which doesn't make the rest slower
    const double pace = operation_ == SyncOperation::Checking
                            ? 1.0
                            : std::clamp(span / std::max(worth, 1e-6), 0.25, 4.0);
    // Little to go by at first
    const double doubt = 0.05 + 0.35 * std::exp(-time / 30);
    // The less the items so far say about the rest, the wider the range
    const double guessed = kItemPrior / sii * scale * b *
                           static_cast<double>(std::max<int64_t>(counts_.itemsTotal - last.items, 0));
    return std::array<double, 2>{(left - 0.5 * guessed) * std::min(pace, 1.0) * (1 - doubt),
                                 (left + guessed) * std::max(pace, 1.0) * (1 + doubt)};
}

void SyncProgressTracker::fill(double now, SyncProgressState& state) {
    const double time = activeAt(now);
    state.fraction    = fraction_;
    state.elapsed     = now - start_;
    state.elapsedText = formatClock(state.elapsed);
    state.activeTime  = time;
    state.newSamples  = std::move(pending_);
    pending_.clear();
    state.bytesText = counts_.bytesTotal > 0 ? formatByteProgress(counts_.bytesDone, counts_.bytesTotal) : "";
    state.itemsText = counts_.itemsTotal > 0
                          ? formatCount(std::min(counts_.itemsDone, counts_.itemsTotal)) + " of " +
                                formatCount(counts_.itemsTotal) + (counts_.itemsTotal == 1 ? " item" : " items")
                          : "";

    const bool done = counts_.itemsTotal > 0 && counts_.itemsDone >= counts_.itemsTotal &&
                      counts_.bytesDone >= counts_.bytesTotal;
    // Eases towards each estimate, so the text settles instead of flickering
    if (const auto estimate = remaining(now); estimate && !isHeld()) {
        if (!shown_) {
            shown_   = estimate;
            shownAt_ = time;
        } else if (time - shownAt_ >= 1) {
            for (size_t i = 0; i < 2; ++i) {
                const double expected = std::max((*shown_)[i] - (time - shownAt_), 0.0);
                (*shown_)[i]          = expected + 0.35 * ((*estimate)[i] - expected);
            }
            shownAt_ = time;
        }
    }
    state.timeText = done ? "Finishing up"
                     : shown_ ? formatRemaining((*shown_)[0], (*shown_)[1])
                              : "Estimating time remaining";

    // What it is doing, from what the last seconds were like
    state.operation = operation_;
    state.path      = path_;
    state.slow      = false;
    state.note.clear();
    const Mark last = marks_.empty() ? Mark{} : marks_.back(), from = before(last.time - 5);
    const double span = last.time - from.time, bytes = static_cast<double>(last.bytes - from.bytes);
    if (transfersFiles(operation_)) {
        const Mark just   = before(last.time - 2);
        const auto recent = static_cast<double>(last.items - just.items);
        if (last.bytes - bytesAtItem_ >= kLargeFile) state.operation = SyncOperation::CopyingLargeFile;
        else if (recent >= 3 && (last.bytes - just.bytes) / recent < kSmallFile)
            state.operation = SyncOperation::CopyingSmallFiles;
    }
    state.operationText = operationText(state.operation);
    if (isHeld() || done) return;
    const double quiet = time - lastProgress_;
    if (quiet >= kStalledAfter) {
        // Checking a large file reads it again without any count going up
        if (operation_ == SyncOperation::Checking) {
            state.note = "Large files take longer";
            return;
        }
        state.slow = true;
        state.note = "Stalled for " + std::to_string(static_cast<int>(quiet)) + " s, drive may be busy";
    } else if (transfersFiles(operation_) && span >= 4) {
        const double rate = bytes / span;
        if (state.operation == SyncOperation::CopyingSmallFiles) {
            if (rate < 0.5 * bestRate_ || rate < 10 * kMiB) state.note = "Small files copy more slowly";
        } else if (rate < 0.4 * bestRate_) {
            state.slow = true;
            state.note = "Slower, the drive may be busy";
        }
    }
}

std::string formatClock(double seconds) {
    const auto s = static_cast<long long>(std::max(seconds, 0.0));
    char text[48];
    if (s >= 3600) std::snprintf(text, sizeof(text), "%lld:%02lld:%02lld", s / 3600, s / 60 % 60, s % 60);
    else std::snprintf(text, sizeof(text), "%lld:%02lld", s / 60, s % 60);
    return text;
}

std::string formatCount(int64_t count) {
    std::string text = std::to_string(std::max<int64_t>(count, 0));
    for (int at = static_cast<int>(text.size()) - 3; at > 0; at -= 3) text.insert(static_cast<size_t>(at), ",");
    return text;
}

std::string formatByteProgress(int64_t done, int64_t total) {
    // Both in the total's unit, to compare at a glance
    const char* units[] = {"B", "KB", "MB", "GB", "TB"};
    double size         = static_cast<double>(std::max<int64_t>(total, 0));
    double part         = static_cast<double>(std::clamp<int64_t>(done, 0, std::max<int64_t>(total, 0)));
    int unit            = 0;
    for (; size >= 1024 && unit < 4; ++unit) {
        size /= 1024;
        part /= 1024;
    }
    char text[96];
    std::snprintf(text, sizeof(text), unit ? "%.1f of %.1f %s" : "%.0f of %.0f %s", part, size, units[unit]);
    return text;
}

std::string formatRemaining(double low, double high) {
    if (high < 10) return "A few seconds remaining";
    if (high < 50) return "Less than a minute remaining";
    if (low >= 48 * 3600.0) return "More than two days remaining";
    // Whole minutes, then coarser as they matter less
    const auto minutes = [](double seconds) {
        const double m    = seconds / 60;
        const double step = m < 10 ? 1 : m < 60 ? 5 : m < 240 ? 15 : 60;
        return std::max(static_cast<int>(std::lround(m / step) * step), 1);
    };
    const int from = minutes(low), to = std::max(minutes(high), from);
    const auto text = [](int m) {
        if (m < 60) return std::to_string(m) + " min";
        return std::to_string(m / 60) + " h" + (m % 60 ? " " + std::to_string(m % 60) + " min" : "");
    };
    std::string range;
    if (from == to) range = text(to);
    else if (to < 60) range = std::to_string(from) + "–" + text(to);
    else if (from % 60 == 0 && to % 60 == 0) range = std::to_string(from / 60) + "–" + text(to);
    else range = text(from) + " – " + text(to);
    return "About " + range + " remaining";
}

} // namespace unison
