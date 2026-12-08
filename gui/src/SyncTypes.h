#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace unison {

struct ProfileInfo {
    std::string name;
    std::string label;
    std::string key;
    std::vector<std::string> roots;
};

struct OpenProfileResult {
    std::string profile;
    std::string root1;
    std::string root2;
    std::string root1Label;
    std::string root2Label;
    bool isRemote = false;
};

struct ReplicaState {
    std::string type;       // "file", "dir", "symlink", "absent"
    std::string status;     // "unchanged", "created", "modified", "props_changed", "deleted", "moved_out", "moved_in"
    std::string movedPath;
    int64_t sizeBytes = 0;
    int itemCount     = 0;
    std::string details;
    std::vector<std::string> errors;
};

struct ReconItem {
    int index = 0;
    std::string path;
    std::string path2;
    std::string displayPath;
    std::string kind;             // "different" or "problem"
    std::string problem;
    std::string direction;        // "left_to_right", "right_to_left", "merge", "conflict", "error"
    std::string defaultDirection;
    std::string conflictReason;
    bool isConflict = false;
    bool isDeletion = false;
    bool forced     = false;
    bool partial    = false;
    int64_t sizeBytes = 0;
    std::string fileType;
    std::string root1Short;
    std::string root2Short;
    std::optional<ReplicaState> root1;
    std::optional<ReplicaState> root2;

    // Runtime sync outcome for display after/during sync
    std::string syncStatus; // "", "ok", "partial", "failed"
    std::string syncError;
};

struct SyncSummary {
    int updatesToDo     = 0;
    int skipped         = 0;
    int64_t bytesToRoot1 = 0;
    int64_t bytesToRoot2 = 0;
    int64_t totalBytes   = 0;
};

struct ScanResult {
    std::vector<ReconItem> items;
    SyncSummary summary;
    bool anyEqualUpdates = false;
    std::vector<std::string> dangerousPaths;
    bool foundArchives = true;
};

struct DirectionResult {
    int changed = 0;
    std::vector<ReconItem> items;
    SyncSummary summary;
};

struct IgnoreResult {
    std::string pattern;
    bool persisted = false;
    std::vector<ReconItem> items;
    SyncSummary summary;
};

struct DiffResult {
    std::string title;
    std::string text;
};

struct TransferProgress {
    int index          = 0;
    std::string path;
    int64_t itemBytes  = 0;
    int64_t itemTotal  = 0;
    int itemsDone      = 0;
    int itemsTotal     = 0;
    int64_t bytesDone  = 0;
    int64_t bytesTotal = 0;
    double percent     = 0.0;
    double rateBps     = 0.0;
    std::string eta;
};

struct ItemDoneEvent {
    int index = 0;
    std::string path;
    std::string status; // "ok", "partial", "failed"
    std::string error;
};

struct PromptEvent {
    int promptId = 0;
    std::string kind; // "confirm_big_deletes" or "confirm_merge"
    std::string title;
    std::string message;
    std::vector<std::string> paths;
};

struct FailedItem {
    std::string path;
    std::string error;
};

struct SyncResult {
    int transferred = 0;
    int skipped     = 0;
    std::vector<FailedItem> failed;
    std::vector<std::string> partial;
    int notStarted = 0;
    bool aborted   = false;
    int exitCode   = 0;
};

struct EngineReadyInfo {
    int protocolVersion = 1;
    std::string unisonVersion;
    std::string unisonDir;
};

inline std::string formatBytes(int64_t bytes) {
    if (bytes < 0) bytes = 0;
    char buf[64];
    if (bytes < 1024) {
        std::snprintf(buf, sizeof(buf), "%lld B", static_cast<long long>(bytes));
    } else if (bytes < 1024LL * 1024) {
        std::snprintf(buf, sizeof(buf), "%.1f KB", static_cast<double>(bytes) / 1024.0);
    } else if (bytes < 1024LL * 1024 * 1024) {
        std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else {
        std::snprintf(buf, sizeof(buf), "%.2f GB", static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
    }
    return buf;
}

} // namespace unison
