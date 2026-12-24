#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <optional>
#include <string>
#include <tuple>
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

inline std::vector<std::string> windowsSystemIgnorePatterns() {
    return {
        "Name $RECYCLE.BIN",
        "Name System Volume Information",
        "Name pagefile.sys",
        "Name hiberfil.sys",
        "Name swapfile.sys",
        "Name DumpStack.log.tmp",
    };
}

inline std::vector<std::string> osMetadataIgnorePatterns() {
    return {
        "Name Thumbs.db",
        "Name desktop.ini",
        "Name .DS_Store",
    };
}

inline std::vector<std::string> tempFilesIgnorePatterns() {
    return {
        "Name *.tmp",
        "Name *.bak",
        "Name ~$*",
    };
}

inline std::vector<std::string> devArtifactsIgnorePatterns() {
    return {
        "Name node_modules",
        "Name .git",
        "Name __pycache__",
        "Name target",
    };
}

inline std::vector<std::string> defaultIgnorePatterns() {
    auto out  = windowsSystemIgnorePatterns();
    auto meta = osMetadataIgnorePatterns();
    out.insert(out.end(), meta.begin(), meta.end());
    return out;
}

enum class SizeUnit { None, Bytes, KB, MB, GB };

inline std::string sizeUnitToString(SizeUnit u) {
    switch (u) {
    case SizeUnit::Bytes: return "bytes";
    case SizeUnit::KB:    return "kb";
    case SizeUnit::MB:    return "mb";
    case SizeUnit::GB:    return "gb";
    case SizeUnit::None:
    default:              return "none";
    }
}

inline SizeUnit sizeUnitFromString(const std::string& s) {
    if (s == "bytes") return SizeUnit::Bytes;
    if (s == "kb") return SizeUnit::KB;
    if (s == "mb") return SizeUnit::MB;
    if (s == "gb") return SizeUnit::GB;
    return SizeUnit::None;
}

inline std::optional<int64_t> sizeFilterToBytes(int64_t value, SizeUnit unit) {
    if (unit == SizeUnit::None || value < 0) return std::nullopt;
    switch (unit) {
    case SizeUnit::Bytes: return value;
    case SizeUnit::KB:    return value * 1024LL;
    case SizeUnit::MB:    return value * 1024LL * 1024LL;
    case SizeUnit::GB:    return value * 1024LL * 1024LL * 1024LL;
    case SizeUnit::None:
    default:              return std::nullopt;
    }
}

enum class TimeSpanKind { None, Today, ThisWeek, ThisMonth, ThisYear, LastDays };

inline std::string timeSpanKindToString(TimeSpanKind k) {
    switch (k) {
    case TimeSpanKind::Today:     return "today";
    case TimeSpanKind::ThisWeek:  return "this_week";
    case TimeSpanKind::ThisMonth: return "this_month";
    case TimeSpanKind::ThisYear:  return "this_year";
    case TimeSpanKind::LastDays:  return "last_days";
    case TimeSpanKind::None:
    default:                      return "none";
    }
}

inline TimeSpanKind timeSpanKindFromString(const std::string& s) {
    if (s == "today") return TimeSpanKind::Today;
    if (s == "this_week") return TimeSpanKind::ThisWeek;
    if (s == "this_month") return TimeSpanKind::ThisMonth;
    if (s == "this_year") return TimeSpanKind::ThisYear;
    if (s == "last_days") return TimeSpanKind::LastDays;
    return TimeSpanKind::None;
}

inline std::optional<double> timeSpanToMinMtime(TimeSpanKind kind, int days, std::time_t now = std::time(nullptr)) {
    if (kind == TimeSpanKind::None) return std::nullopt;
    if (kind == TimeSpanKind::LastDays) {
        int d = days > 0 ? days : 1;
        return static_cast<double>(now) - static_cast<double>(d) * 86400.0;
    }
    std::tm lt{};
#ifdef _WIN32
    localtime_s(&lt, &now);
#else
    localtime_r(&now, &lt);
#endif
    lt.tm_hour  = 0;
    lt.tm_min   = 0;
    lt.tm_sec   = 0;
    lt.tm_isdst = -1;
    if (kind == TimeSpanKind::ThisWeek) {
        int sinceMon = (lt.tm_wday == 0) ? 6 : (lt.tm_wday - 1);
        lt.tm_mday -= sinceMon;
    } else if (kind == TimeSpanKind::ThisMonth) {
        lt.tm_mday = 1;
    } else if (kind == TimeSpanKind::ThisYear) {
        lt.tm_mon  = 0;
        lt.tm_mday = 1;
    }
    std::time_t threshold = std::mktime(&lt);
    if (threshold < 0) return std::nullopt;
    return static_cast<double>(threshold);
}

// Convert user-friendly glob or relative path input (e.g. "*.tmp", "*\thumbs.db", "\build\")
// into valid Unison predicate syntax while leaving explicit Name/Path/BelowPath/Regex rules intact.
inline std::string normalizeFilterRule(const std::string& raw) {
    size_t start = 0;
    while (start < raw.size() && (raw[start] == ' ' || raw[start] == '\t' || raw[start] == '\r' || raw[start] == '\n'))
        ++start;
    size_t end = raw.size();
    while (end > start && (raw[end - 1] == ' ' || raw[end - 1] == '\t' || raw[end - 1] == '\r' || raw[end - 1] == '\n'))
        --end;
    if (start >= end) return {};
    std::string s = raw.substr(start, end - start);

    auto startsWith = [&](const char* prefix) {
        size_t n = std::char_traits<char>::length(prefix);
        return s.size() >= n && s.compare(0, n, prefix) == 0;
    };
    if (startsWith("Name ") || startsWith("Path ") || startsWith("BelowPath ") || startsWith("Regex ")) {
        return s;
    }

    // Normalize backslashes to forward slashes
    std::string norm = s;
    for (char& c : norm) {
        if (c == '\\') c = '/';
    }
    // FreeFileSync "*\name" or "*/name" -> "Name name"
    if (norm.size() > 2 && norm[0] == '*' && norm[1] == '/') {
        std::string rest = norm.substr(2);
        while (!rest.empty() && rest.back() == '/') rest.pop_back();
        return rest.empty() ? std::string{} : ("Name " + rest);
    }
    // Leading slash "\System Volume Information\" or containing "/" -> "Path ..."
    bool hadLeadingSlash = (!norm.empty() && norm.front() == '/');
    while (!norm.empty() && norm.front() == '/') norm.erase(norm.begin());
    while (!norm.empty() && norm.back() == '/') norm.pop_back();
    if (norm.empty()) return {};
    if (hadLeadingSlash || norm.find('/') != std::string::npos) {
        return "Path " + norm;
    }
    return "Name " + norm;
}

// Automatic can overlap two verified independent disks and also read
// several small new files at once on a volume reporting no seek penalty.
// Forced is CLI-only. The desktop keeps it but offers Automatic and Off.
enum class ParallelReads { Automatic, Off, Forced };

inline std::string parallelReadsToString(ParallelReads p) {
    switch (p) {
    case ParallelReads::Off:    return "false";
    case ParallelReads::Forced: return "true";
    case ParallelReads::Automatic:
    default:                    return "default";
    }
}

inline ParallelReads parallelReadsFromString(const std::string& s) {
    if (s == "false") return ParallelReads::Off;
    if (s == "true") return ParallelReads::Forced;
    return ParallelReads::Automatic;
}

// How Compare decides that two files are equal, see the engine's matchbytime
// and fastcheck preferences
enum class CompareBy { Automatic, TimeSize, Content };

inline std::string compareByToString(CompareBy c) {
    switch (c) {
    case CompareBy::TimeSize: return "time_size";
    case CompareBy::Content:  return "content";
    case CompareBy::Automatic:
    default:                  return "automatic";
    }
}

inline CompareBy compareByFromString(const std::string& s) {
    if (s == "time_size") return CompareBy::TimeSize;
    if (s == "content") return CompareBy::Content;
    return CompareBy::Automatic;
}

inline std::string trimSpaces(const std::string& s) {
    const auto first = s.find_first_not_of(" \t");
    return first == std::string::npos ? std::string() : s.substr(first, s.find_last_not_of(" \t") - first + 1);
}

// The engine's rule for timeshift: hours or h:mm, comma-separated, 0:01 to 24:00
inline bool isValidTimeShift(const std::string& text) {
    if (trimSpaces(text).empty()) return true;
    const auto digits = [](const std::string& s) {
        return !s.empty() && s.find_first_not_of("0123456789") == std::string::npos;
    };
    for (size_t at = 0; at <= text.size();) {
        const size_t comma      = std::min(text.find(',', at), text.size());
        const std::string entry = trimSpaces(text.substr(at, comma - at));
        const size_t colon      = entry.find(':');
        const std::string h     = entry.substr(0, colon);
        const std::string m     = colon == std::string::npos ? "00" : entry.substr(colon + 1);
        if (!digits(h) || !digits(m) || h.size() > 2 || m.size() != 2) return false;
        const int minutes = std::stoi(h) * 60 + std::stoi(m);
        if (std::stoi(m) > 59 || minutes == 0 || minutes > 24 * 60) return false;
        at = comma + 1;
    }
    return true;
}

struct ScanFilterParams {
    std::optional<int64_t> minSizeBytes;
    std::optional<int64_t> maxSizeBytes;
    std::optional<double> minMtime;
};

struct SyncSettings {
    SyncMode syncMode      = SyncMode::TwoWay;
    bool confirmBigDeletes = true;
    bool confirmMerge      = false;
    bool autoAccept        = false;
    bool syncTimes         = true;
    bool ignoreArchives    = false;
    bool openEachFile      = false;
    CompareBy compareBy    = CompareBy::Automatic;
    bool detectMoves       = false; // The engine's moves-experimental preference
    bool recycleBin        = true;  // Keep what is deleted or replaced in the Recycle Bin
    std::string recycleFolder;      // For what the Recycle Bin can't take. Empty deletes it permanently
    std::string timeShift; // Such as "1, 4:30". Empty for none.
    ParallelReads parallelReads = ParallelReads::Automatic;
    std::vector<std::string> ignorePatterns;
    std::vector<std::string> includePatterns;
    int64_t minSizeValue      = 0;
    SizeUnit minSizeUnit      = SizeUnit::None;
    int64_t maxSizeValue      = 0;
    SizeUnit maxSizeUnit      = SizeUnit::None;
    TimeSpanKind timeSpanKind = TimeSpanKind::None;
    int timeSpanDays          = 7;

    ScanFilterParams toScanFilter() const {
        return ScanFilterParams{
            sizeFilterToBytes(minSizeValue, minSizeUnit),
            sizeFilterToBytes(maxSizeValue, maxSizeUnit),
            timeSpanToMinMtime(timeSpanKind, timeSpanDays),
        };
    }

    bool hasSizeFilter() const { return minSizeUnit != SizeUnit::None || maxSizeUnit != SizeUnit::None; }
    bool hasTimeFilter() const { return timeSpanKind != TimeSpanKind::None; }

    // Everything a saved job keeps. Add new settings here, or changing them
    // won't count as an unsaved change.
    bool operator==(const SyncSettings& o) const {
        const auto fields = [](const SyncSettings& s) {
            return std::tie(s.syncMode, s.confirmBigDeletes, s.confirmMerge, s.autoAccept, s.syncTimes,
                            s.ignoreArchives, s.openEachFile, s.compareBy, s.detectMoves, s.recycleBin, s.recycleFolder, s.timeShift, s.parallelReads,
                            s.ignorePatterns, s.includePatterns, s.minSizeValue, s.minSizeUnit, s.maxSizeValue,
                            s.maxSizeUnit, s.timeSpanKind, s.timeSpanDays);
        };
        return fields(*this) == fields(o);
    }
};

// Why the desktop cannot open a profile, see ADR-0005
struct ProfileProblem {
    std::string reason;
    int line = 0; // 0 for the whole file
    std::string setting;
};

struct ProfileInfo {
    std::string name;
    std::string label;
    std::string key;
    std::vector<std::string> roots;
    std::vector<FolderPair> pairs;
    SyncSettings settings;
    bool guiCompatible = false;
    std::vector<ProfileProblem> problems; // Empty from an older engine

    bool isBlankDefault() const {
        return guiCompatible && name == "default" && roots.empty() && pairs.empty();
    }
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
    std::string status{};  // "created", "modified" or "props_changed", if listed on request
    int loaded    = 0;     // How many children were listed on request, from the first one on
    bool complete = false; // And that was all of them
    bool closed   = false; // By the user, after listing them
};

// Files and folders in a folder that the job's rules exclude, so that the
// review doesn't show them
struct ExcludedCount {
    int count     = 0;
    bool complete = false; // Otherwise there can be more
};

// Part of one level of a folder, listed on request
struct FolderPage {
    std::vector<DirChild> entries;
    int total = 0; // In this level
};

struct ReplicaState {
    std::string type;       // "file", "dir", "symlink", "absent"
    std::string status;     // "unchanged", "created", "modified", "props_changed", "deleted", "moved_out", "moved_in"
    std::string movedPath;
    int64_t sizeBytes = 0;
    int itemCount     = 0;
    double mtime      = 0.0;
    std::string attributes; // permissions and other synchronized properties
    std::vector<std::string> errors;
    std::vector<DirChild> children;
    int childrenTruncated = 0;
    int loaded            = 0; // As in DirChild
    bool complete         = false;
};

// What else changed in a renamed folder. Paths are inside the folder.
struct FolderChange {
    std::string path;      // Under the folder's new name
    std::string oldPath;   // Under its old name, if it differs because of another rename
    std::string movedPath; // If this was itself renamed
    std::string status;    // As in ReplicaState, on the side that changed
    std::string type;
    int64_t sizeBytes    = 0;
    int64_t oldSizeBytes = 0;
    int itemCount        = 0;
    double mtime         = 0.0;
    double oldMtime      = 0.0;
};

// Where the files and folders go that an action deletes or replaces
struct Discards {
    int bin       = 0; // The Recycle Bin
    int folder    = 0; // The folder chosen in the settings
    int permanent = 0; // Nowhere
};

struct ReconItem {
    int index     = 0;
    int pairIndex = 0;
    std::string path;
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
    bool renamesToRight = false; // Syncing in this direction only renames, and copies nothing
    bool renamesToLeft  = false;
    // A renamed folder that also changed is renamed first. Then only these are synchronized
    std::vector<FolderChange> changes;
    int changesTruncated = 0;
    int64_t bytesToRight = 0;
    int64_t bytesToLeft  = 0;
    int entries          = 0; // The rename and what the changes cover
    Discards discardsRight;   // If synchronized to the right. Zero with the Recycle Bin turned off
    Discards discardsLeft;
    std::string fileType;
    std::optional<ReplicaState> root1;
    std::optional<ReplicaState> root2;
    bool listedOnRequest = false; // More of the folder than the comparison sent

    // Runtime sync outcome for display after/during sync
    std::string syncStatus; // "", "ok", "partial", "failed", or "not_done" once the sync is over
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
    std::vector<ReconItem> items; // The items asked for. All of them from earlier engines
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

struct ScanProgress {
    std::string phase;
    std::string root;
    std::string path;
    int64_t examined = -1; // Older engines only send a path.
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
    // Files, links and folders, unlike items, which count actions. entryPath is
    // the one being copied, perhaps inside the folder at path.
    std::string entryPath = {};
    int entriesDone  = 0;
    int entriesTotal = 0;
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
    int notStarted   = 0;
    bool aborted     = false;
    int exitCode     = 0;
    int recycled     = 0; // Files and folders moved to the Recycle Bin
    int keptInFolder = 0; // Or to the chosen folder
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
