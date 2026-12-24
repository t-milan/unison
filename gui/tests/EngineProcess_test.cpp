// Live end-to-end integration test: C++17 EngineProcess <-> OCaml `unison -ui ipc`.
// Exercises real process spawning, pipes, background reader thread, JSON framing,
// openRoots, scan, setDirection, sync, and clean shutdown against the real Unison binary.

#include "EngineProcess.h"
#include "ErrorText.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <string>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <mutex>
#include <unistd.h>
#endif

#include "UiQueue.h"

namespace {

int gPassed = 0;
int gFailed = 0;

void check(const char* name, bool cond) {
    if (cond) {
        ++gPassed;
    } else {
        ++gFailed;
        std::fprintf(stderr, "FAIL: %s\n", name);
    }
}

void writeFile(const std::filesystem::path& p, const std::string& content) {
    std::ofstream ofs(p, std::ios::binary);
    ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
}

std::string readFile(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

} // namespace

int main(int argc, char* argv[]) {
#ifdef _WIN32
    // Test child only. Keep stdout open, never drain stdin, and exit on
    // our own if a regression blocks the parent before it can stop us.
    if (argc == 3 && std::string(argv[1]) == "-ui" && std::string(argv[2]) == "ipc") {
        std::puts(R"({"event":"ready","data":{}})");
        std::fflush(stdout);
        if (std::getenv("VELO_TEST_INVALID_RESPONSE")) {
            char request[1024];
            if (std::fgets(request, sizeof(request), stdin)) {
                std::puts("{broken response}");
                std::fflush(stdout);
            }
        }
        Sleep(5000);
        return 0;
    }
#endif
    namespace fs = std::filesystem;
    std::string enginePath;
    bool explicitEngine = false;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--engine" && i + 1 < argc) {
            enginePath     = argv[++i];
            explicitEngine = true;
        }
    }
    if (enginePath.empty()) {
        enginePath = unison::EngineProcess::findDefaultExecutable(argc > 0 ? argv[0] : nullptr);
    }
    std::error_code ec;
    if (!fs::exists(enginePath, ec)) {
        if (explicitEngine) {
            std::fprintf(stderr, "FAIL: engine executable not found: %s\n", enginePath.c_str());
            return 1;
        }
        std::printf("SKIP: unison engine not built at %s\n", enginePath.c_str());
        return 0;
    }

    // Isolated temp UNISON dir and two test roots
    auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    fs::path tmp = fs::temp_directory_path() / ("unison_cpp_ipc_" + std::to_string(stamp));
    fs::path unisonHome = tmp / "unison_home";
    fs::path root1      = tmp / "root1";
    fs::path root2      = tmp / "root2";
    fs::create_directories(unisonHome);
    fs::create_directories(root1);
    fs::create_directories(root2);

    writeFile(root1 / "hello.txt", "from cpp test\n");
    writeFile(root2 / "world.txt", "from right root\n");

#ifdef _WIN32
    _putenv_s("UNISON", unisonHome.string().c_str());
#else
    setenv("UNISON", unisonHome.string().c_str(), 1);
#endif

    unison::UiQueue ui;
    unison::EngineProcess engine(enginePath, [&ui](std::function<void()> fn) { ui.post(std::move(fn)); });

    bool gotReady = false;
    int protoVer  = 0;
    engine.onReady = [&](const unison::EngineReadyInfo& info) {
        gotReady = true;
        protoVer = info.protocolVersion;
    };

    std::string startErr;
    check("EngineProcess::start succeeds", engine.start(startErr));
    check("received ready event", ui.waitUntil([&] { return gotReady; }) && protoVer == 2);

    const auto roots = "root = " + root1.string() + "\nroot = " + root2.string() + "\n";
    writeFile(unisonHome / "simple.prf", roots);
    writeFile(unisonHome / "restricted.prf", roots + "path = hello.txt\n");
    const std::string placeholder = "\n# Unison preferences file\n";
    writeFile(unisonHome / "default.prf", placeholder);
    bool blankDefault = false;
    bool listed = false, simple = false, restricted = false;
    engine.listProfiles([&](std::vector<unison::ProfileInfo> profiles) {
        for (const auto& profile : profiles) {
            if (profile.name == "simple") simple = profile.guiCompatible && profile.settings.recycleBin;
            if (profile.name == "restricted")
                restricted = !profile.guiCompatible && profile.problems.size() == 1 && profile.problems[0].line == 3 &&
                             unison::explainProfile(profile).detail.find("\"path\"") != std::string::npos;
            if (profile.name == "default") blankDefault = profile.isBlankDefault();
        }
        listed = true;
    }, nullptr);
    check("profile compatibility reaches the GUI", ui.waitUntil([&] { return listed; }) && simple && restricted);
    check("blank default is selectable without changing its file",
          blankDefault && readFile(unisonHome / "default.prf") == placeholder);

    unison::ProfileInfo serial;
    serial.name = "serial";
    serial.pairs = {{root1.string(), root2.string()}};
    serial.settings.parallelReads = unison::ParallelReads::Off;
    serial.settings.compareBy     = unison::CompareBy::TimeSize;
    serial.settings.timeShift     = "1, 4:30";
    serial.settings.detectMoves   = true;
    serial.settings.recycleBin    = false;
    serial.settings.recycleFolder = "E:\\Old files";
    bool saved = false;
    engine.saveProfile(serial, false, [&](unison::ProfileInfo info) {
        saved = info.settings.parallelReads == unison::ParallelReads::Off;
    }, nullptr);
    check("disabling parallel reads reaches the engine", ui.waitUntil([&] { return saved; }) &&
          readFile(unisonHome / "serial.prf").find("parallelhash = false") != std::string::npos);
    bool loaded = false;
    engine.listProfiles([&](std::vector<unison::ProfileInfo> profiles) {
        for (const auto& p : profiles)
            if (p.name == "serial")
                loaded = p.guiCompatible && p.settings.parallelReads == unison::ParallelReads::Off &&
                         p.settings.compareBy == unison::CompareBy::TimeSize && p.settings.timeShift == "1, 4:30" &&
                         p.settings.detectMoves && !p.settings.recycleBin &&
                         p.settings.recycleFolder == "E:\\Old files";
    }, nullptr);
    check("disabled parallel reads, comparison method and time shift reload", ui.waitUntil([&] { return loaded; }));

    std::string refusal;
    engine.saveProfile(serial, false, nullptr, [&](const std::string& code, const std::string&) { refusal = code; });
    check("a saved name isn't replaced unasked", ui.waitUntil([&] { return !refusal.empty(); }) &&
          refusal == "profile_exists");

    // Open ad-hoc roots
    bool opened = false;
    engine.openRoots(
        root1.string(), root2.string(), {"parallelhash = true"},
        [&](unison::OpenProfileResult res) {
            opened = !res.root1.empty() && !res.root2.empty();
        },
        [&](const std::string& code, const std::string& msg) {
            std::fprintf(stderr, "openRoots error: %s: %s\n", code.c_str(), msg.c_str());
        });
    check("openRoots succeeded", ui.waitUntil([&] { return opened; }));

    // Scan
    std::vector<unison::ScanProgress> progress;
    engine.onScanProgress = [&](const unison::ScanProgress& p) { progress.push_back(p); };
    bool scanned = false;
    unison::ScanResult scanRes;
    engine.scan(
        [&](unison::ScanResult r) {
            scanRes = std::move(r);
            scanned = true;
        },
        [&](const std::string& code, const std::string& msg) {
            std::fprintf(stderr, "scan error: %s: %s\n", code.c_str(), msg.c_str());
        });
    check("scan found 2 items with valid mtime",
          ui.waitUntil([&] { return scanned; }) && scanRes.items.size() == 2 &&
              ((scanRes.items[0].root1 && scanRes.items[0].root1->mtime > 0.0) ||
               (scanRes.items[0].root2 && scanRes.items[0].root2->mtime > 0.0)));

    check("scan reports phases, root and count before returning",
          progress.size() >= 4 && progress.front().phase == "loading" && progress.front().examined == 0 &&
          progress[1].phase == "scanning" && !progress[1].root.empty() &&
          progress.back().phase == "preparing" && progress.back().examined == 2);

    unison::DirectionResult edited;
    auto setDirection = [&](const std::string& direction) {
        edited = {};
        bool done = false;
        engine.setDirection({1}, direction, [&](unison::DirectionResult r) { edited = std::move(r); done = true; }, nullptr);
        return ui.waitUntil([&] { return done; }) && edited.items.size() == 1 && edited.items[0].index == 1 &&
               edited.items[0].path == scanRes.items[1].path;
    };
    check("changing a direction returns only that item", setDirection("skip") && edited.items[0].isConflict &&
          edited.items[0].forced && edited.summary.updatesToDo == 1);
    check("and so does reverting it", setDirection("revert") && !edited.items[0].forced &&
          edited.items[0].direction == scanRes.items[1].direction && edited.summary.updatesToDo == 2);

    // Sync
    unison::TransferProgress last;
    engine.onTransferProgress = [&](const unison::TransferProgress& p) { last = p; };
    bool synced = false;
    unison::SyncResult syncRes;
    engine.sync(
        false,
        [&](unison::SyncResult r) {
            syncRes = std::move(r);
            synced  = true;
        },
        [&](const std::string& code, const std::string& msg) {
            std::fprintf(stderr, "sync error: %s: %s\n", code.c_str(), msg.c_str());
        });
    check("sync succeeded with 2 transferred",
          ui.waitUntil([&] { return synced; }) && syncRes.exitCode == 0 && syncRes.transferred == 2);
    check("hello.txt synced to root2", readFile(root2 / "hello.txt") == "from cpp test\n");
    check("world.txt synced to root1", readFile(root1 / "world.txt") == "from right root\n");
    check("transfer reports active path and final pair progress",
          !last.path.empty() && last.itemsTotal == 2 && last.percent == 100.0);

    progress.clear();
    scanned = false;
    engine.scan([&](unison::ScanResult r) { scanned = !r.aborted && r.items.empty(); }, nullptr);
    check("unchanged rescan resets count and includes both replicas",
          ui.waitUntil([&] { return scanned; }) && !progress.empty() && progress.front().examined == 0 &&
          progress.back().examined == 4);

    // Pause during a real transfer. Asked for before Sync starts working, so
    // it takes effect before the first file whatever the drive's speed.
    fs::create_directories(root1 / "folder");
    for (int i = 0; i < 20; ++i) writeFile(root1 / "folder" / (std::to_string(i) + ".txt"), "small file");
    scanned = false;
    engine.scan([&](unison::ScanResult r) { scanned = r.items.size() == 1; }, nullptr);
    check("folder to copy found", ui.waitUntil([&] { return scanned; }));
    unison::FolderPage page;
    bool pageArrived = false;
    engine.listFolder(0, true, "", 5, 10, [&](unison::FolderPage p) { page = std::move(p); pageArrived = true; }, nullptr);
    check("folder listed in part", ui.waitUntil([&] { return pageArrived; }) && page.total == 20 && page.entries.size() == 10 &&
          page.entries[0].type == "file" && page.entries[0].sizeBytes == 10 && page.entries[0].status == "created");
    std::vector<unison::ExcludedCount> excluded;
    engine.countExcluded({{0, true}, {0, false}}, 2000,
                         [&](std::vector<unison::ExcludedCount> counts) { excluded = std::move(counts); }, nullptr);
    check("excluded files counted for each folder", ui.waitUntil([&] { return !excluded.empty(); }) && excluded.size() == 2 &&
          excluded[0].complete && !excluded[0].count && excluded[1].complete);
    std::string refused;
    engine.listFolder(0, false, "", 0, 10, nullptr, [&](const std::string& code, const std::string&) { refused = code; });
    check("nothing to list on the other side", ui.waitUntil([&] { return !refused.empty(); }) && refused == "invalid_params");
    std::vector<bool> pauses;
    engine.onSyncPaused = [&](bool paused) { pauses.push_back(paused); };
    synced = false;
    engine.sync(false, [&](unison::SyncResult r) { syncRes = std::move(r); synced = true; }, nullptr);
    engine.pauseSync();
    check("engine reports the pause", ui.waitUntil([&] { return !pauses.empty(); }) && pauses.front());
    ui.waitUntil([] { return false; }, 300);
    check("nothing is installed while paused", !synced && !fs::exists(root2 / "folder"));
    engine.resumeSync();
    check("sync finishes after resuming", ui.waitUntil([&] { return synced; }) && syncRes.exitCode == 0 &&
          pauses.size() == 2 && !pauses.back() && readFile(root2 / "folder" / "19.txt") == "small file");
    check("entries count the folder's contents", last.entriesTotal == 21 && last.entriesDone == 21 &&
          last.itemsTotal == 1 && last.entryPath.rfind("folder", 0) == 0);

    // A real failure of one file, in plain words
    writeFile(root1 / "hello.txt", "edited on the left\n");
    scanned = false;
    engine.scan([&](unison::ScanResult r) { scanned = r.items.size() == 1; }, nullptr);
    check("edit found", ui.waitUntil([&] { return scanned; }));
    writeFile(root2 / "hello.txt", "edited on the right after Compare\n");
    unison::ItemDoneEvent itemDone;
    engine.onItemDone = [&](const unison::ItemDoneEvent& e) { itemDone = e; };
    synced = false;
    engine.sync(false, [&](unison::SyncResult) { synced = true; }, nullptr);
    check("changed destination is explained", ui.waitUntil([&] { return synced; }) && itemDone.status == "failed" &&
          unison::explainError(unison::ErrorStage::Item, "", itemDone.error).title.find("other side") != std::string::npos &&
          readFile(root2 / "hello.txt") == "edited on the right after Compare\n");

    engine.stop();
    check("engine stopped cleanly", !engine.isRunning());

#ifdef _WIN32
    using Clock = std::chrono::steady_clock;
    std::atomic<int> posted{0};
    unison::EngineProcess stalled(fs::absolute(argv[0]).string(), [&](std::function<void()> fn) {
        ui.post(std::move(fn));
        ++posted;
    });
    int readyCount = 0;
    stalled.onReady = [&](const unison::EngineReadyInfo&) { ++readyCount; };
    check("start unresponsive child", stalled.start(startErr));
    for (int i = 0; i < 400 && !posted.load(); ++i) Sleep(5);
    check("old ready event queued", posted.load() == 1);
    const auto startTime = Clock::now();
    stalled.openRoots("left", "right", {std::string(256 * 1024, 'x')}, nullptr, nullptr);
    stalled.abortSync();
    check("full stdin pipe does not block UI requests", Clock::now() - startTime < std::chrono::seconds(2));
    stalled.stop();
    check("shutdown joins blocked pipe threads", Clock::now() - startTime < std::chrono::seconds(4));
    ui.waitUntil([] { return true; });
    check("queued ready discarded after stop", readyCount == 0);
    check("restart after blocked pipes", stalled.start(startErr));
    check("old engine callbacks discarded on restart",
          ui.waitUntil([&] { return posted.load() >= 2 && readyCount >= 1; }) && readyCount == 1);
    stalled.stop();

    _putenv_s("VELO_TEST_INVALID_RESPONSE", "1");
    check("start child with broken response", stalled.start(startErr));
    _putenv_s("VELO_TEST_INVALID_RESPONSE", "");
    bool disconnected = false, failed = false;
    stalled.onDisconnected = [&](const std::string&) { disconnected = true; };
    stalled.scan(nullptr, [&](const std::string&, const std::string&) { failed = true; });
    check("malformed response releases pending scan",
          ui.waitUntil([&] { return disconnected; }, 3000) && failed && !stalled.isRunning());
    stalled.stop();
#endif

    fs::remove_all(tmp, ec);
    std::printf("C++ EngineProcess <-> OCaml IPC tests: %d passed, %d failed\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
