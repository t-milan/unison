// The progress tracker against made-up syncs with a known duration.
#include "SyncProgress.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>

namespace {

int gPassed = 0, gFailed = 0;

void check(const char* name, bool cond) {
    if (cond) {
        ++gPassed;
    } else {
        ++gFailed;
        std::fprintf(stderr, "FAIL: %s\n", name);
    }
}

using namespace unison;

constexpr int64_t kMiB = 1024 * 1024;

// Bytes and items done over time, fed to a tracker 10 times a second
struct Run {
    SyncProgressTracker tracker;
    SyncProgressState state;
    double now = 1000; // Any start
    double begun = now;
    int64_t bytesTotal, itemsTotal;

    Run(int64_t bytes, int64_t items) : bytesTotal(bytes), itemsTotal(items) {
        tracker.start(now);
        tracker.setOperation(now, SyncOperation::Copying, "a");
        tracker.progress(now, {0, bytesTotal, 0, itemsTotal}, 0);
    }
    // done: bytes and items at a time since the start
    void until(double time, const std::function<std::pair<double, double>(double)>& done) {
        while (now - begun < time) {
            now += 0.1;
            const auto [bytes, items] = done(now - begun);
            tracker.progress(now, {static_cast<int64_t>(bytes), bytesTotal, static_cast<int64_t>(items), itemsTotal},
                             0.5);
            tracker.tick(now);
            tracker.fill(now, state);
        }
    }
};

} // namespace

int main() {
    check("clock", formatClock(4.9) == "0:04" && formatClock(492) == "8:12" && formatClock(3723) == "1:02:03");
    check("counts", formatCount(0) == "0" && formatCount(999) == "999" && formatCount(12000) == "12,000" &&
          formatCount(1234567) == "1,234,567");
    check("bytes share the total's unit",
          formatByteProgress(34 * 1024 * kMiB, 50 * 1024 * kMiB) == "34.0 of 50.0 GB" &&
          formatByteProgress(100 * kMiB, 2048 * kMiB) == "0.1 of 2.0 GB" && formatByteProgress(5, 900) == "5 of 900 B");
    check("short times", formatRemaining(1, 6) == "A few seconds remaining" &&
          formatRemaining(20, 45) == "Less than a minute remaining");
    check("range and single time", formatRemaining(180, 300) == "About 3–5 min remaining" &&
          formatRemaining(230, 250) == "About 4 min remaining");
    check("long times are rounder", formatRemaining(1500, 2100) == "About 25–35 min remaining" &&
          formatRemaining(3000, 4500) == "About 50 min – 1 h 15 min remaining" &&
          formatRemaining(5 * 3600, 7 * 3600) == "About 5–7 h remaining" &&
          formatRemaining(3600, 3600) == "About 1 h remaining");

    { // Steady copying: 10 MiB/s and 5 items/s for 300 s
        Run run(3000 * kMiB, 1500);
        const auto steady = [](double t) { return std::pair{t * 10 * kMiB, t * 5}; };
        run.until(2, steady);
        check("no estimate at first", run.state.timeText == "Estimating time remaining");
        run.until(60, steady);
        const auto left = run.tracker.remaining(run.now);
        check("steady estimate holds the truth", left && (*left)[0] < 240 && (*left)[1] > 240);
        check("steady estimate is tight", left && (*left)[1] - (*left)[0] < 80);
        double sum = 0;
        for (const auto& s : run.state.newSamples) sum += s.bytesPerSec;
        const auto text = run.state.timeText;
        check("steady text is about 4 minutes", text == "About 4 min remaining" || text == "About 3–5 min remaining" ||
              text == "About 4–5 min remaining");
        run.until(61, steady);
        run.until(299.99, steady);
        run.until(300.2, [](double) { return std::pair{3000.0 * kMiB, 1500.0}; });
        check("finishing up at the end", run.state.timeText == "Finishing up" && run.state.note.empty());
    }
    { // Speeds
        Run run(1000 * kMiB, 1000);
        double lastBytes = 0, lastItems = 0;
        int samples = 0;
        const auto steady = [](double t) { return std::pair{t * 4 * kMiB, t * 20}; };
        for (int i = 1; i <= 100; ++i) {
            run.until(i * 0.1, steady);
            for (const auto& s : run.state.newSamples) {
                lastBytes = s.bytesPerSec;
                lastItems = s.itemsPerSec;
                ++samples;
            }
        }
        check("two samples a second", samples >= 16 && samples <= 20);
        check("speeds are right", std::abs(lastBytes / kMiB - 4) < 0.3 && std::abs(lastItems - 20) < 2);
        check("small files are recognized", run.state.operation == SyncOperation::CopyingSmallFiles &&
              run.state.operationText == "Copying small files" && !run.state.note.empty() && !run.state.slow);
    }
    { // Large files first (100 s), a start on small ones, then 9,000 more at 100/s
        Run run(10000 * kMiB + 10000 * 1024, 10010);
        const auto mixed = [](double t) {
            const double small = std::max(t - 100, 0.0) * 100;
            return std::pair{std::min(t, 100.0) * 100 * kMiB + small * 1024, std::floor(std::min(t, 100.0) / 10) + small};
        };
        run.until(50, mixed);
        check("a large file is recognized", run.state.operation == SyncOperation::CopyingLargeFile);
        run.until(103, mixed);
        check("then small ones, at once", run.state.operation == SyncOperation::CopyingSmallFiles);
        run.until(110, mixed);
        const auto left = run.tracker.remaining(run.now);
        // By bytes alone nothing would be left; it takes 90 s
        check("small files left over are allowed for", left && (*left)[0] < 90 && (*left)[1] > 60);
        run.until(150, mixed);
        const auto later = run.tracker.remaining(run.now);
        check("and soon estimated well", later && (*later)[0] < 50 && (*later)[1] > 50 && (*later)[1] < 100);
    }
    { // A few large files and a check without progress, then 200,000 small ones
      // at 100/s. Taken from a real sync that was said to need 8 to 90 hours.
        Run run(30200 * kMiB, 200000);
        const auto real = [](double t) {
            const double large = std::min(t, 40.0) + std::clamp(t - 70, 0.0, 330.0);
            return std::pair{(large * 75 + std::max(t - 400, 0.0)) * kMiB,
                             std::floor(large / 5) + std::floor(std::max(t - 400, 0.0) * 100)};
        };
        const auto truth = [&] { return 400 + 199926 / 100.0 - (run.now - run.begun); };
        for (double at : {30.0, 69.0, 106.0, 300.0}) {
            if (at == 69) {
                run.until(40, real);
                run.tracker.setOperation(run.now, SyncOperation::Checking, "a");
            }
            run.until(at, real);
            const auto left = run.tracker.remaining(run.now);
            check("large files don't set the time of small ones", left && (*left)[0] < truth() && (*left)[1] > 0.5 * truth() &&
                  (*left)[1] < 5 * truth());
            if (at == 69) {
                check("checking a large file is not a stall", !run.state.slow && run.state.note == "Large files take longer");
                run.tracker.setOperation(run.now, SyncOperation::Copying, "a");
            }
        }
        run.until(430, real);
        const auto left = run.tracker.remaining(run.now);
        check("small files are soon estimated well", left && (*left)[0] < truth() && (*left)[1] > truth() && (*left)[1] < 2 * truth());
    }
    { // Small files that really are slow: 2 a second after a large one
        Run run(1000 * kMiB + 2000 * 1024, 2001);
        const auto slow = [](double t) {
            const double small = std::floor(std::max(t - 10, 0.0) * 2);
            return std::pair{std::min(t, 10.0) * 100 * kMiB + small * 1024, small + (t >= 10)};
        };
        run.until(200, slow); // 810 s left
        const auto left = run.tracker.remaining(run.now);
        check("slow small files are learned", left && (*left)[0] < 810 && (*left)[1] > 600 && (*left)[1] < 1600);
    }
    { // The drive slows to a tenth, then stops
        Run run(10000 * kMiB, 10);
        const auto slowing = [](double t) {
            return std::pair{(std::min(t, 40.0) * 50 + std::clamp(t - 40, 0.0, 20.0) * 5) * kMiB, 0.0};
        };
        run.until(39, slowing);
        const auto before = run.tracker.remaining(run.now);
        check("no reason while fast", run.state.note.empty());
        run.until(55, slowing);
        const auto after = run.tracker.remaining(run.now);
        check("slowdown is explained", run.state.slow && run.state.note.rfind("Slower, ", 0) == 0);
        check("slowdown widens the range",
              before && after && (*after)[1] / (*after)[0] > 1.5 * (*before)[1] / (*before)[0]);
        run.until(67, slowing);
        check("stall is explained", run.state.slow && run.state.note.rfind("Stalled for 6 s", 0) == 0);
    }
    { // A pause stops the clock of the samples, not the elapsed time
        Run run(3000 * kMiB, 300);
        const auto steady = [](double t) { return std::pair{t * 10 * kMiB, t}; };
        run.until(30, steady);
        const auto before = run.tracker.remaining(run.now);
        run.tracker.setHeld(run.now, true);
        run.now += 600;
        run.tracker.tick(run.now);
        run.tracker.fill(run.now, run.state);
        check("no samples or stall while paused", run.state.newSamples.empty() && run.state.note.empty());
        check("elapsed runs on while paused", run.state.elapsedText == "10:30");
        run.tracker.setHeld(run.now, false);
        const auto after = run.tracker.remaining(run.now);
        check("estimate ignores the pause", before && after && std::abs((*before)[0] - (*after)[0]) < 1e-6);
        check("sample clock ignores the pause", run.state.activeTime < 31);
    }
    { // One large file: no item finishes before the end
        Run run(1000 * kMiB, 1);
        run.until(20, [](double t) { return std::pair{t * 10 * kMiB, 0.0}; });
        const auto left = run.tracker.remaining(run.now);
        check("a single file gets an estimate", left && (*left)[0] < 80 && (*left)[1] > 80 && (*left)[1] < 120);
    }
    { // Deletions only: no bytes at all
        Run run(0, 1000);
        run.until(20, [](double t) { return std::pair{0.0, t * 10}; });
        const auto left = run.tracker.remaining(run.now);
        check("items alone give an estimate", left && (*left)[0] < 80 && (*left)[1] > 80);
        check("no byte text without bytes", run.state.bytesText.empty());
    }

    std::printf("Sync progress tests: %d passed, %d failed\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
