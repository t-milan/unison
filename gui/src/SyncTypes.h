#pragma once

#include <cstdint>
#include <cstdio>
#include <ctime>
#include <optional>
#include <string>
#include <vector>

namespace unison {

struct FolderPair {
    std::string left;
    std::string right;

    bool operator==(const FolderPair& o) const { return left == o.left && right == o.right; }
    bool operator!=(const FolderPair& o) const { return !(*this == o); }
};

enum class SyncMode {
    TwoWay,
    MirrorLeft,
    MirrorRight,
    UpdateLeft,
    UpdateRight,
};

inline std::string syncModeToString(SyncMode m) {
    switch (m) {
    case SyncMode::MirrorLeft:  return "mirror_left";
    case SyncMode::MirrorRight: return "mirror_right";
    case SyncMode::UpdateLeft:  return "update_left";
    case SyncMode::UpdateRight: return "update_right";
    case SyncMode::TwoWay:
    default:                    return "two_way";
    }
}

inline SyncMode syncModeFromString(const std::string& s) {
    if (s == "mirror_left") return SyncMode::MirrorLeft;
    if (s == "mirror_right") return SyncMode::MirrorRight;
    if (s == "update_left") return SyncMode::UpdateLeft;
    if (s == "update_right") return SyncMode::UpdateRight;
    return SyncMode::TwoWay;
}

inline const char* syncModeLabel(SyncMode m) {
    switch (m) {
    case SyncMode::MirrorLeft:  return "Mirror  L -> R";
    case SyncMode::MirrorRight: return "Mirror  R -> L";
    case SyncMode::UpdateLeft:  return "Update  L -> R";
    case SyncMode::UpdateRight: return "Update  R -> L";
    case SyncMode::TwoWay:
    default:                    return "Two-way";
    }
}

inline std::vector<std::string> defaultIgnorePatterns() {
    return {
        "Name $RECYCLE.BIN",
        "Name System Volume Information",
        "Name pagefile.sys",
        "Name hiberfil.sys",
        "Name swapfile.sys",
        "Name DumpStack.log.tmp",
        "Name Thumbs.db",
        "Name desktop.ini",
        "Name .DS_Store",
    };
}

struct SyncSettings {
    SyncMode syncMode      = SyncMode::TwoWay;
    bool confirmBigDeletes = true;
    bool confirmMerge      = false;
    bool autoAccept        = false;
    bool syncTimes         = true;
    bool ignoreArchives    = false;
    std::vector<std::string> ignorePatterns;
};

struct ProfileInfo {
    std::string name;
    std::string label;
    std::string key;
    std::vector<std::string> roots;
    std::vector<FolderPair> pairs;
    SyncSettings settings;
};

struct OpenProfileResult {
    std::string profile;
    std::string root1;
    std::string root2;
    std::string root1Label;
    std::string root2Label;
    bool isRemote = false;
};

struct DirChild {
    std::string name;
    std::string type; // "file", "dir", "symlink"
    int64_t sizeBytes = 0;
    int itemCount     = 0;
    double mtime      = 0.0;
    std::vector<DirChild> children;
};

struct ReplicaState {
    std::string type;       // "file", "dir", "symlink", "absent"
    std::string status;     // "unchanged", "created", "modified", "props_changed", "deleted", "moved_out", "moved_in"
    std::string movedPath;
    int64_t sizeBytes = 0;
    int itemCount     = 0;
    double mtime      = 0.0;
    std::string details;
    std::vector<std::string> errors;
    std::vector<DirChild> children;
    int childrenTruncated = 0;
};

struct ReconItem {
    int index     = 0;
    int pairIndex = 0;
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
    int updatesToDo      = 0;
    int skipped          = 0;
    int64_t bytesToRoot1 = 0;
    int64_t bytesToRoot2 = 0;
    int64_t totalBytes   = 0;
};

struct EqualItem {
    int pairIndex = 0;
    std::string path;
    std::string type; // "file", "symlink"
    int64_t sizeBytes = 0;
    double mtime      = 0.0;
};

struct ScanResult {
    std::vector<ReconItem> items;
    SyncSummary summary;
    bool anyEqualUpdates = false;
    std::vector<std::string> dangerousPaths;
    bool foundArchives = true;
    std::vector<EqualItem> equalItems;
    int equalCount     = 0;
    int64_t equalBytes = 0;
    bool aborted       = false;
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
    std::vector<EqualItem> equalItems;
    int equalCount     = 0;
    int64_t equalBytes = 0;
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

inline std::string formatTimestamp(double epochSec) {
    if (epochSec <= 0.0) return {};
    std::time_t tt = static_cast<std::time_t>(epochSec);
    std::tm tmBuf{};
#ifdef _WIN32
    if (localtime_s(&tmBuf, &tt) != 0) return {};
#else
    if (!localtime_r(&tt, &tmBuf)) return {};
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tmBuf);
    return buf;
}

} // namespace unison
