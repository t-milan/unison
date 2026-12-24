#pragma once

#include "SyncTypes.h"

#include <functional>
#include <string>
#include <vector>

namespace unison {

// Abstract async interface to the Unison IPC engine (ADR-0005).
// All callbacks are invoked on the UI thread.
class IEngineClient {
public:
    virtual ~IEngineClient() = default;

    // Lifecycle & event hooks
    std::function<void(const EngineReadyInfo&)> onReady;
    std::function<void(const std::string&)> onStatus;
    std::function<void(const std::string&)> onWarning;
    std::function<void(const ScanProgress&)> onScanProgress;
    std::function<void(const TransferProgress&)> onTransferProgress;
    std::function<void(const ItemDoneEvent&)> onItemDone;
    std::function<void(const PromptEvent&)> onPrompt;
    std::function<void(bool paused)> onSyncPaused;
    std::function<void(const std::string&)> onDisconnected;

    virtual bool start(std::string& errorOut) = 0;
    virtual void stop()                       = 0;
    virtual bool isRunning() const            = 0;

    using ErrorFn = std::function<void(const std::string& code, const std::string& message)>;

    virtual void listProfiles(std::function<void(std::vector<ProfileInfo>)> onOk, ErrorFn onErr) = 0;
    virtual void createProfile(const std::string& name, const std::string& root1, const std::string& root2,
                               const std::string& label, std::function<void(ProfileInfo)> onOk, ErrorFn onErr) = 0;
    // Without replace, a name already in use fails with the code "profile_exists"
    virtual void saveProfile(const ProfileInfo& profile, bool replace, std::function<void(ProfileInfo)> onOk,
                             ErrorFn onErr) = 0;
    virtual void deleteProfile(const std::string& name, std::function<void()> onOk, ErrorFn onErr) = 0;
    virtual void openProfile(const std::string& name, std::function<void(OpenProfileResult)> onOk, ErrorFn onErr) = 0;
    virtual void openRoots(const std::string& root1, const std::string& root2, const std::vector<std::string>& prefs,
                           std::function<void(OpenProfileResult)> onOk, ErrorFn onErr, int session = -1, bool keepSessions = false) = 0;
    virtual void selectSession(int session, std::function<void()> onOk, ErrorFn onErr) = 0;
    virtual void closeProfile(std::function<void()> onOk, ErrorFn onErr) = 0;
    virtual void scan(std::function<void(ScanResult)> onOk, ErrorFn onErr, const ScanFilterParams& filter = {}) = 0;
    virtual void setDirection(const std::vector<int>& indices, const std::string& direction,
                              std::function<void(DirectionResult)> onOk, ErrorFn onErr) = 0;
    virtual void ignoreItem(int index, const std::string& mode, std::function<void(IgnoreResult)> onOk,
                            ErrorFn onErr) = 0;
    virtual void ignorePath(const std::string& relPath, const std::string& mode, std::function<void(IgnoreResult)> onOk,
                            ErrorFn onErr) = 0;
    // One level of a folder in the item at index. Fails with "unknown_method" on earlier engines.
    virtual void listFolder(int index, bool left, const std::string& path, int offset, int limit,
                            std::function<void(FolderPage)> onOk, ErrorFn onErr) = 0;
    // For folders given by the index of their item and the side. One answer for each. Reads
    // the disk, for at most timeoutMs in all. Fails with "unknown_method" on earlier engines.
    struct FolderRef {
        int index;
        bool left;
    };
    virtual void countExcluded(const std::vector<FolderRef>& folders, int timeoutMs,
                               std::function<void(std::vector<ExcludedCount>)> onOk, ErrorFn onErr) = 0;
    virtual void diffItem(int index, std::function<void(DiffResult)> onOk, ErrorFn onErr) = 0;
    virtual void sync(bool confirmBigDeletes, std::function<void(SyncResult)> onOk, ErrorFn onErr) = 0;
    virtual void replyPrompt(int promptId, bool accept) = 0;
    virtual void abortSync()                            = 0;
    // Only while syncing. Takes effect once onSyncPaused reports it.
    virtual void pauseSync()  = 0;
    virtual void resumeSync() = 0;
};

} // namespace unison
