#pragma once

#include "IEngineClient.h"
#include "Json.h"

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <string>
#ifndef _WIN32
#include <mutex>
#include <thread>
#endif

namespace unison {

// Concrete out-of-process IPC client spawning `unison -ui ipc` over pipes.
// Reads JSON frames on a background thread and dispatches callbacks to the UI
// thread via the supplied `postToUi` function (typically velo::Application::post).
class EngineProcess : public IEngineClient {
public:
    using Dispatcher = std::function<void(std::function<void()>)>;

    EngineProcess(std::string executablePath, Dispatcher postToUi);
    ~EngineProcess() override;

    EngineProcess(const EngineProcess&)            = delete;
    EngineProcess& operator=(const EngineProcess&) = delete;

    bool start(std::string& errorOut) override;
    void stop() override;
    bool isRunning() const override { return running_.load(); }

    void listProfiles(std::function<void(std::vector<ProfileInfo>)> onOk, ErrorFn onErr) override;
    void createProfile(const std::string& name, const std::string& root1, const std::string& root2,
                       const std::string& label, std::function<void(ProfileInfo)> onOk, ErrorFn onErr) override;
    void saveProfile(const ProfileInfo& profile, bool replace, std::function<void(ProfileInfo)> onOk,
                     ErrorFn onErr) override;
    void deleteProfile(const std::string& name, std::function<void()> onOk, ErrorFn onErr) override;
    void openProfile(const std::string& name, std::function<void(OpenProfileResult)> onOk, ErrorFn onErr) override;
    void openRoots(const std::string& root1, const std::string& root2, const std::vector<std::string>& prefs,
                   std::function<void(OpenProfileResult)> onOk, ErrorFn onErr, int session = -1, bool keepSessions = false) override;
    void selectSession(int session, std::function<void()> onOk, ErrorFn onErr) override;
    void closeProfile(std::function<void()> onOk, ErrorFn onErr) override;
    void scan(std::function<void(ScanResult)> onOk, ErrorFn onErr, const ScanFilterParams& filter = {}) override;
    void setDirection(const std::vector<int>& indices, const std::string& direction,
                      std::function<void(DirectionResult)> onOk, ErrorFn onErr) override;
    void ignoreItem(int index, const std::string& mode, std::function<void(IgnoreResult)> onOk,
                    ErrorFn onErr) override;
    void ignorePath(const std::string& relPath, const std::string& mode, std::function<void(IgnoreResult)> onOk,
                    ErrorFn onErr) override;
    void listFolder(int index, bool left, const std::string& path, int offset, int limit,
                    std::function<void(FolderPage)> onOk, ErrorFn onErr) override;
    void countExcluded(const std::vector<FolderRef>& folders, int timeoutMs,
                       std::function<void(std::vector<ExcludedCount>)> onOk, ErrorFn onErr) override;
    void diffItem(int index, std::function<void(DiffResult)> onOk, ErrorFn onErr) override;
    void sync(bool confirmBigDeletes, std::function<void(SyncResult)> onOk, ErrorFn onErr) override;
    void replyPrompt(int promptId, bool accept) override;
    void abortSync() override;
    void pauseSync() override;
    void resumeSync() override;

    // Locate unison executable (explicit arg, beside GUI exe, local dune build, or PATH).
    static std::string findDefaultExecutable(const char* argv0);

private:
    struct PendingCall {
        std::function<void(const json::Value&)> onResult;
        std::function<void(json::Value&&)> onResultWorker;
        ErrorFn onError;
    };

    void sendRequest(const std::string& method, json::Object params,
                     std::function<void(const json::Value&)> onResult, ErrorFn onErr);
    void sendRequestWorker(const std::string& method, json::Object params,
                           std::function<void(json::Value&&)> onResultWorker, ErrorFn onErr);
    void sendCall(const std::string& method, json::Object params, PendingCall call);
    void writeLine(int64_t id, std::string line);
    void failWrite(int64_t id);
    void post(std::function<void()> fn);
    void readerLoop();
#ifdef _WIN32
    static unsigned long __stdcall winReaderEntry(void* param);
    static unsigned long __stdcall winWriterEntry(void* param);
    void writerLoop();
#endif
    bool handleLine(std::string_view line);
    void dispatchEvent(const std::string& name, const json::Value& data);
    void closeHandles();

    std::string exePath_;
    Dispatcher post_;
    std::shared_ptr<int> session_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stopping_{false};
    std::atomic<int64_t> nextId_{1};

    struct SyncPrimitives;
    std::unique_ptr<SyncPrimitives> sync_;
    std::map<int64_t, PendingCall> pending_;

#ifdef _WIN32
    void* processHandle_ = nullptr;
    void* stdinWrite_    = nullptr;
    void* stdoutRead_    = nullptr;
    void* readerThread_  = nullptr;
    void* writerThread_  = nullptr;
#else
    int childPid_   = -1;
    int stdinWrite_ = -1;
    int stdoutRead_ = -1;
#endif
};

} // namespace unison
