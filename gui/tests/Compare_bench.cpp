// Driven by test/bench_compare.py. Use the desktop pipeline up to the first
// page of review rows, without SDL rendering or a visible window.
#define NOMINMAX
#include "EngineProcess.h"
#include "FakeSyncView.h"
#include "SyncPresenter.h"
#include "UiQueue.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <unordered_set>
#ifdef _WIN32
#include <psapi.h>
#endif

using namespace unison;
using Clock = std::chrono::steady_clock;

static double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

static void require(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error(why);
}

int main(int argc, char** argv) try {
    require(argc == 7 && std::getenv("UNISON"), "Run through test/bench_compare.py");
    const int files = std::stoi(argv[4]);
    const int stride = std::stoi(argv[5]); // zero for identical replicas
    const int changed = stride ? (files + stride - 1) / stride : 0;
    const bool initial = std::string(argv[6]) == "initial";
    UiQueue ui;
    Clock::time_point callbackStart;
    EngineProcess engine(argv[1], [&](std::function<void()> fn) {
        ui.post([&, fn = std::move(fn)] {
            callbackStart = Clock::now();
            fn();
        });
    });
    FakeSyncView view;
    SyncPresenter presenter(engine, view);
    std::string err;
    require(presenter.initialize(err), err);
    require(ui.waitUntil([&] { return !view.archiveDir.empty() || !view.lastError.empty(); }), "No ready event");
    view.onFolderPathChanged(0, false, argv[2]);
    view.onFolderPathChanged(0, true, argv[3]);
    auto firstPage = [&] {
        for (size_t i = 0; i < std::min<size_t>(64, view.rows.size()); ++i)
            if (view.rows[i].relPath.empty()) throw std::runtime_error("Empty row");
    };
    auto start = Clock::now();
    view.onCompare();
    require(ui.waitUntil([&] { return !presenter.isBusy(); }, 900000), "Compare timed out");
    firstPage();
    double compare = elapsed(start);
    double present = elapsed(callbackStart);
    require(view.lastError.empty(), view.lastError);
    require(view.stats.hasCompared && view.stats.foundArchives == !initial &&
            view.stats.totalItems == changed && view.stats.countLeftToRight == changed &&
            view.stats.countEqual == files - changed && view.stats.equalBytes == 32LL * (files - changed),
            "Unexpected comparison: " + view.status);

    auto filter = view.filters;
    filter.searchText = "FILE-0000000.dat";
    start = Clock::now();
    view.onFiltersChanged(filter);
    firstPage();
    double search = elapsed(start);
    require(view.rows.size() == (changed ? 2u : 0u), "Unexpected search result");
    filter.searchText.clear();
    start = Clock::now();
    view.onFiltersChanged(filter);
    firstPage();
    double restore = elapsed(start);
    start = Clock::now();
    view.onHeaderClicked(0, 0);
    firstPage();
    double sort = elapsed(start);

    size_t peak = 0;
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS memory{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory)))
        peak = memory.PeakWorkingSetSize;
#endif
    // Walk the entire sorted result outside the interactive timings.
    int expected = changed;
    for (size_t i = 0; i < view.rows.size(); ++i) {
        const auto& row = view.rows[i];
        if (row.isSyntheticGroup) continue;
        char path[80];
        int index = --expected * stride;
        std::snprintf(path, sizeof(path), "folder-%05d/file-%07d.dat", index / 100, index);
        require(row.relPath == path && row.checked && row.action == SyncActionIcon::UpdateRight,
                "Wrong path, order or action: " + row.relPath);
    }
    require(expected == 0, "Missing results");
    presenter.shutdown();
    std::printf("{\"compare_ms\":%.3f,\"present_ms\":%.3f,\"search_ms\":%.3f,"
                "\"restore_ms\":%.3f,\"sort_ms\":%.3f,\"peak_bytes\":%llu}\n",
                compare, present, search, restore, sort, static_cast<unsigned long long>(peak));
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
