// Live end-to-end integration test: C++17 EngineProcess <-> OCaml `unison -ui ipc`.
// Exercises real process spawning, pipes, background reader thread, JSON framing,
// openRoots, scan, setDirection, sync, and clean shutdown against the real Unison binary.

#include "EngineProcess.h"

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

class UiQueue {
public:
    UiQueue() {
#ifdef _WIN32
        InitializeCriticalSection(&cs_);
#endif
    }
    ~UiQueue() {
#ifdef _WIN32
        DeleteCriticalSection(&cs_);
#endif
    }

    void post(std::function<void()> fn) {
#ifdef _WIN32
        EnterCriticalSection(&cs_);
        q_.push_back(std::move(fn));
        LeaveCriticalSection(&cs_);
#else
        std::lock_guard<std::mutex> lk(mu_);
        q_.push_back(std::move(fn));
#endif
    }

    bool waitUntil(const std::function<bool()>& pred, int timeoutMs = 10000) {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (std::chrono::steady_clock::now() < deadline) {
            std::function<void()> fn;
            {
#ifdef _WIN32
                EnterCriticalSection(&cs_);
                if (!q_.empty()) {
                    fn = std::move(q_.front());
                    q_.pop_front();
                }
                LeaveCriticalSection(&cs_);
#else
                std::lock_guard<std::mutex> lk(mu_);
                if (!q_.empty()) {
                    fn = std::move(q_.front());
                    q_.pop_front();
                }
#endif
            }
            if (fn) {
                fn();
                if (pred()) return true;
            } else {
                if (pred()) return true;
#ifdef _WIN32
                Sleep(5);
#else
                usleep(5000);
#endif
            }
        }
        return pred();
    }

private:
    std::deque<std::function<void()>> q_;
#ifdef _WIN32
    CRITICAL_SECTION cs_{};
#else
    std::mutex mu_;
#endif
};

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

    UiQueue ui;
    unison::EngineProcess engine(enginePath, [&ui](std::function<void()> fn) { ui.post(std::move(fn)); });

    bool gotReady = false;
    int protoVer  = 0;
    engine.onReady = [&](const unison::EngineReadyInfo& info) {
        gotReady = true;
        protoVer = info.protocolVersion;
    };

    std::string startErr;
    check("EngineProcess::start succeeds", engine.start(startErr));
    check("received ready event", ui.waitUntil([&] { return gotReady; }) && protoVer == 1);

    const auto roots = "root = " + root1.string() + "\nroot = " + root2.string() + "\n";
    writeFile(unisonHome / "simple.prf", roots);
    writeFile(unisonHome / "restricted.prf", roots + "path = hello.txt\n");
    bool listed = false, simple = false, restricted = false;
    engine.listProfiles([&](std::vector<unison::ProfileInfo> profiles) {
        for (const auto& profile : profiles) {
            if (profile.name == "simple") simple = profile.guiCompatible;
            if (profile.name == "restricted") restricted = !profile.guiCompatible;
        }
        listed = true;
    }, nullptr);
    check("profile compatibility reaches the GUI", ui.waitUntil([&] { return listed; }) && simple && restricted);

    // Open ad-hoc roots
    bool opened = false;
    engine.openRoots(
        root1.string(), root2.string(), {},
        [&](unison::OpenProfileResult res) {
            opened = !res.root1.empty() && !res.root2.empty();
        },
        [&](const std::string& code, const std::string& msg) {
            std::fprintf(stderr, "openRoots error: %s: %s\n", code.c_str(), msg.c_str());
        });
    check("openRoots succeeded", ui.waitUntil([&] { return opened; }));

    // Scan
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

    // Sync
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

    engine.stop();
    check("engine stopped cleanly", !engine.isRunning());

    fs::remove_all(tmp, ec);
    std::printf("C++ EngineProcess <-> OCaml IPC tests: %d passed, %d failed\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
