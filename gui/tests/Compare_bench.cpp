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
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#endif

using namespace unison;
using Clock = std::chrono::steady_clock;

static double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

static void require(bool ok, const std::string& why) {
    if (!ok) throw std::runtime_error(why);
}

struct EngineUsage {
    unsigned long long peakBytes = 0, peakPrivateBytes = 0;
    double userMs = 0, kernelMs = 0;
    unsigned long long reads = 0, writes = 0, others = 0;
};

// Read the engine's counters while it is still running. It is this
// process's only child whose image name matches the engine path.
static EngineUsage engineUsage(const std::string& enginePath) {
    EngineUsage usage;
#ifdef _WIN32
    std::string image = enginePath.substr(enginePath.find_last_of("/\\") + 1);
    std::wstring wide(image.size() + 1, L'\0');
    wide.resize(MultiByteToWideChar(CP_UTF8, 0, image.c_str(), -1, wide.data(), static_cast<int>(wide.size())));
    require(!wide.empty(), "Bad engine name");
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    require(snap != INVALID_HANDLE_VALUE, "No process snapshot");
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    DWORD pid = 0;
    int matches = 0;
    for (BOOL ok = Process32FirstW(snap, &entry); ok; ok = Process32NextW(snap, &entry))
        if (entry.th32ParentProcessID == GetCurrentProcessId() && _wcsicmp(entry.szExeFile, wide.c_str()) == 0) {
            pid = entry.th32ProcessID;
            ++matches;
        }
    CloseHandle(snap);
    require(matches == 1, "Expected one engine process named " + image);
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    require(process != nullptr, "Cannot open the engine process");
    PROCESS_MEMORY_COUNTERS memory{};
    FILETIME created, exited, kernel, user;
    IO_COUNTERS io{};
    bool ok = GetProcessMemoryInfo(process, &memory, sizeof(memory)) &&
              GetProcessIoCounters(process, &io) &&
              GetProcessTimes(process, &created, &exited, &kernel, &user);
    CloseHandle(process);
    require(ok, "Cannot read engine counters");
    auto ms = [](FILETIME t) {
        return (static_cast<unsigned long long>(t.dwHighDateTime) << 32 | t.dwLowDateTime) / 1e4;
    };
    usage = {memory.PeakWorkingSetSize, memory.PeakPagefileUsage, ms(user), ms(kernel),
             io.ReadOperationCount, io.WriteOperationCount, io.OtherOperationCount};
#endif
    return usage;
}

int main(int argc, char** argv) try {
    require(argc >= 7 && std::getenv("UNISON"), "Run through test/bench_compare.py");
    // Automatic sends no preference, so engines without parallelhash still run.
    auto parallel = ParallelReads::Automatic;
    long long fileSize = 32;
    for (int i = 7; i < argc; ++i) {
        const std::string option = argv[i];
        if (option == "--parallel-reads" && i + 1 < argc) {
            const std::string mode = argv[++i];
            require(mode == "on" || mode == "off" || mode == "auto", "Unknown parallel read mode " + mode);
            parallel = mode == "on" ? ParallelReads::Forced : mode == "off" ? ParallelReads::Off : ParallelReads::Automatic;
        }
        else if (option == "--file-size" && i + 1 < argc) fileSize = std::stoll(argv[++i]);
        else throw std::runtime_error("Unknown option " + option);
    }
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
    if (parallel != ParallelReads::Automatic) {
        auto settings = presenter.settings();
        settings.parallelReads = parallel;
        view.onSettingsChanged(settings);
    }
    auto firstPage = [&] {
        for (size_t i = 0; i < std::min<size_t>(64, view.rows.size()); ++i)
            if (view.rows[i].relPath.empty()) throw std::runtime_error("Empty row");
    };
    const EngineUsage before = engineUsage(argv[1]);
    auto start = Clock::now();
    view.onCompare();
    // The Python harness enforces its own per-run timeout.
    require(ui.waitUntil([&] { return !presenter.isBusy(); }, 24 * 3600 * 1000), "Compare timed out");
    firstPage();
    double compare = elapsed(start);
    double present = elapsed(callbackStart);
    require(view.lastError.empty(), view.lastError);
    require(view.stats.hasCompared && view.stats.foundArchives == !initial &&
            view.stats.totalItems == changed && view.stats.countLeftToRight == changed &&
            view.stats.countEqual == files - changed && view.stats.equalBytes == fileSize * (files - changed),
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
    const EngineUsage usage = engineUsage(argv[1]);
    // Leave one item out and take it back. The stand-in engine of --client-only
    // has no directions to change. Not part of the counters above.
    double edit = 0, editPresent = 0;
    if (changed && std::string(argv[6]) != "client") {
        size_t row = view.rows.size() / 2;
        while (view.rows[row].isSyntheticGroup) ++row;
        auto apply = [&](const char* direction, int excluded) {
            start = Clock::now();
            view.onSetDirection({row}, direction);
            require(ui.waitUntil([&] { return view.stats.countExcluded == excluded || !view.lastError.empty(); }),
                    "Edit timed out");
            firstPage();
            edit = elapsed(start);
            editPresent = elapsed(callbackStart);
            require(view.lastError.empty() && view.rows[row].checked == !excluded &&
                    view.stats.countLeftToRight == changed - excluded, "Unexpected edit");
        };
        apply("skip", 1);
        const double skip = edit, skipPresent = editPresent;
        apply("revert", 0);
        edit = skip;
        editPresent = skipPresent;
    }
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
                "\"restore_ms\":%.3f,\"sort_ms\":%.3f,\"edit_ms\":%.3f,\"edit_present_ms\":%.3f,\"peak_bytes\":%llu,"
                "\"engine_peak_bytes\":%llu,\"engine_peak_private_bytes\":%llu,"
                "\"engine_user_ms\":%.1f,\"engine_kernel_ms\":%.1f,"
                "\"engine_reads\":%llu,\"engine_writes\":%llu,\"engine_other_io\":%llu}\n",
                compare, present, search, restore, sort, edit, editPresent, static_cast<unsigned long long>(peak),
                usage.peakBytes, usage.peakPrivateBytes, usage.userMs, usage.kernelMs,
                usage.reads - before.reads, usage.writes - before.writes, usage.others - before.others);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
