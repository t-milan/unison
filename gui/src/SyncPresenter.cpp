#include "SyncPresenter.h"

#include <algorithm>
#include <climits>
#include <string_view>
#include <map>
#include <memory>
#include <numeric>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace unison {

namespace {

std::string pairLabel(size_t index, size_t valid, size_t slots) {
    if (slots <= 1) return {};
    // Keep the number printed on the folder row even if an earlier row is incomplete.
    const auto suffix = valid == slots ? "/" + std::to_string(valid) : "";
    return "Pair " + std::to_string(index + 1) + suffix + "   ·   ";
}

char lowerAscii(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
}

// The query is folded once per filter change. Search UTF-8 paths without
// allocating and lowercasing a copy of each filename.
bool containsInsensitive(std::string_view haystack, std::string_view needle) {
    return needle.empty() || std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(),
        [](char c, char query) { return lowerAscii(c) == query; }) != haystack.end();
}

bool propertiesOnly(const ReconItem& item) {
    auto unchanged = [](const std::optional<ReplicaState>& side) {
        return side && (side->status == "unchanged" || side->status == "props_changed");
    };
    return unchanged(item.root1) && unchanged(item.root2);
}

// A rename or move is repeated on the other side, or undone, without copying.
bool isRename(const ReconItem& item) {
    return (item.direction == "left_to_right" && item.renamesToRight) ||
           (item.direction == "right_to_left" && item.renamesToLeft);
}

bool isDirItem(const ReconItem& item);

std::string newPathOf(const ReconItem& item);

// A folder that was renamed, whatever is to be done about it. Contents that did
// not change are listed only on request.
bool isRenamedFolder(const ReconItem& item) {
    return (item.renamesToRight || item.renamesToLeft) && isDirItem(item) &&
           (!item.changes.empty() || (item.root1 && !item.root1->children.empty()) || (item.root2 && !item.root2->children.empty()));
}

// Where a side has the item. The path of a renamed item is usually the old one.
std::string pathOn(const std::optional<ReplicaState>& side, const std::string& path) {
    return side && side->status == "moved_out" && !side->movedPath.empty() ? side->movedPath : path;
}

std::string newPathOf(const ReconItem& item) {
    return pathOn(item.root1 && item.root1->status == "moved_out" ? item.root1 : item.root2, item.path);
}

// The side where the folder was renamed, and where its contents changed
bool changedOnLeft(const ReconItem& item) { return item.root1 && item.root1->status == "moved_out"; }

// What syncing the folder does about one of the changes inside it
SyncActionIcon changeActionFor(const ReconItem& folder, const FolderChange& change) {
    const bool right = folder.direction == "left_to_right";
    const bool undo  = right != changedOnLeft(folder);
    if (change.status == (undo ? "created" : "deleted"))
        return right ? SyncActionIcon::DeleteRight : SyncActionIcon::DeleteLeft;
    if (change.status == (undo ? "deleted" : "created"))
        return right ? SyncActionIcon::CopyRight : SyncActionIcon::CopyLeft;
    if (change.status == "moved_out") return right ? SyncActionIcon::RenameRight : SyncActionIcon::RenameLeft;
    return right ? SyncActionIcon::UpdateRight : SyncActionIcon::UpdateLeft;
}

// A deletion, or a rename with deletions inside the folder
bool deletesSomething(const ReconItem& item) {
    return item.isDeletion || (isRename(item) && std::any_of(item.changes.begin(), item.changes.end(), [&](const auto& change) {
        const auto action = changeActionFor(item, change);
        return action == SyncActionIcon::DeleteLeft || action == SyncActionIcon::DeleteRight;
    }));
}

// The name of a change and of what it was renamed to
bool changeMatches(const FolderChange& change, const std::string& query) {
    return containsInsensitive(change.path, query) || containsInsensitive(change.movedPath, query);
}

// As the engine counts an action: the files, links and folders it covers
int64_t entryCount(const ReconItem& item) {
    if (item.direction == "merge" || propertiesOnly(item)) return 1;
    if (!item.changes.empty()) return item.entries;
    const bool right = item.direction == "left_to_right";
    const auto &from = right ? item.root1 : item.root2, &to = right ? item.root2 : item.root1;
    const auto& side = from && from->type != "absent" ? from : to;
    return std::max(side ? side->itemCount : 1, 1);
}

// Deleting this many files and folders in one sync needs a confirmation
constexpr int64_t kManyDeletions = 100;

// How many files and folders the action deletes. Not those it replaces.
int64_t deletedEntries(const ReconItem& item) {
    if (item.kind == "problem" || item.isConflict ||
        (item.direction != "left_to_right" && item.direction != "right_to_left")) return 0;
    if (item.isDeletion) return entryCount(item);
    int64_t count = 0;
    if (isRename(item)) {
        for (const auto& change : item.changes) {
            const auto inside = changeActionFor(item, change);
            if (inside == SyncActionIcon::DeleteLeft || inside == SyncActionIcon::DeleteRight)
                count += std::max(change.itemCount, 1);
        }
    }
    return count;
}

// Message boxes don't wrap. Keep both ends of a long path, and whole UTF-8 characters.
std::string shortenPath(const std::string& path, size_t limit = 80) {
    if (path.size() <= limit) return path;
    auto continues = [&](size_t at) { return at < path.size() && (static_cast<unsigned char>(path[at]) & 0xC0) == 0x80; };
    size_t head = limit / 3, tail = path.size() - (limit - head);
    while (head > 0 && continues(head)) --head;
    while (continues(tail)) ++tail;
    return path.substr(0, head) + "..." + path.substr(tail);
}

double toSeconds(std::chrono::steady_clock::time_point time) {
    return std::chrono::duration<double>(time.time_since_epoch()).count();
}

// Empty rows and the order of filter rules make no difference to a job
bool sameJob(std::vector<FolderPair> pairsA, SyncSettings a, std::vector<FolderPair> pairsB, SyncSettings b) {
    for (auto* pairs : {&pairsA, &pairsB})
        pairs->erase(std::remove(pairs->begin(), pairs->end(), FolderPair{}), pairs->end());
    for (auto* rules : {&a.ignorePatterns, &a.includePatterns, &b.ignorePatterns, &b.includePatterns})
        std::sort(rules->begin(), rules->end());
    return pairsA == pairsB && a == b;
}

// A folder's own name, or the drive for its root
std::string folderName(const std::string& path) {
    const auto end = path.find_last_not_of("/\\");
    if (end == std::string::npos) return path;
    const auto slash = path.find_last_of("/\\", end);
    const auto start = slash == std::string::npos ? 0 : slash + 1;
    return path.substr(start, end + 1 - start);
}

bool isDirItem(const ReconItem& item) {
    if (item.root1 && item.root1->type == "dir") return true;
    if (item.root2 && item.root2->type == "dir") return true;
    return item.fileType == "dir";
}

void splitRelPathView(std::string_view fullPath, std::string_view& dirOut, std::string_view& nameOut) {
    auto slash = fullPath.rfind('/');
    if (slash == std::string_view::npos) {
        dirOut  = {};
        nameOut = fullPath;
    } else {
        dirOut  = fullPath.substr(0, slash);
        nameOut = fullPath.substr(slash + 1);
    }
}

bool matchesFolderFilter(const ReconItem& item, const std::string& filter) {
    if (filter.empty()) return true;
    if (filter == "::files") {
        return item.path.find('/') == std::string::npos && !isDirItem(item);
    }
    if (item.path == filter) return true;
    if (item.path.size() > filter.size() && item.path.compare(0, filter.size(), filter) == 0 &&
        item.path[filter.size()] == '/') {
        return true;
    }
    return false;
}

bool searchMatchesChildren(const std::vector<DirChild>& kids, const std::string& needle) {
    for (const auto& c : kids) {
        if (containsInsensitive(c.name, needle)) return true;
        if (!c.children.empty() && searchMatchesChildren(c.children, needle)) return true;
    }
    return false;
}

void countDirChildrenRecursive(const std::vector<DirChild>& kids, int& dirsOut, int& filesOut, int64_t& bytesOut) {
    for (const auto& c : kids) {
        if (c.type == "dir") {
            ++dirsOut;
            countDirChildrenRecursive(c.children, dirsOut, filesOut, bytesOut);
        } else {
            ++filesOut;
            bytesOut += c.sizeBytes;
        }
    }
}

// How much of a folder the engine left out of its listing, at any depth. Its own
// count of what it left out takes a skipped subfolder for one item, and says
// nothing about the unchanged contents of a folder that changed.
int unlistedCount(const ReconItem& item, const ReplicaState& side) {
    // The rest of the folder is not affected
    if (side.type != "dir" || propertiesOnly(item)) return side.childrenTruncated;
    int dirs = 0, files = 0;
    int64_t bytes = 0;
    countDirChildrenRecursive(side.children, dirs, files, bytes);
    return std::max(side.itemCount - 1 - dirs - files, side.childrenTruncated);
}

int entriesIn(const DirChild& child) { return child.type == "dir" ? std::max(child.itemCount, 1) : 1; }

// What is missing from one level of a folder, with everything below it
int missingHere(int itemCount, const std::vector<DirChild>& kids) {
    int64_t count = itemCount - 1;
    for (const auto& child : kids) count -= entriesIn(child);
    return static_cast<int>(std::max<int64_t>(count, 0));
}
int missingHere(const DirChild& dir) { return dir.complete ? 0 : missingHere(dir.itemCount, dir.children); }

int missingBelow(const std::vector<DirChild>& kids) {
    int count = 0;
    for (const auto& child : kids)
        if (child.type == "dir") count += missingHere(child) + missingBelow(child.children);
    return count;
}

int missingHere(const ReconItem& item, const ReplicaState& side) {
    return side.complete ? 0 : std::max(unlistedCount(item, side) - missingBelow(side.children), 0);
}

// The side whose contents the review lists. After a rename the new name has
// nothing to list, so that is where the folder has its old one.
template <class Item> auto listedSide(Item& item) -> decltype(&*item.root1) {
    const bool left  = item.root1 && item.root1->type == "dir";
    const bool right = item.root2 && item.root2->type == "dir";
    if (left && !item.root1->children.empty()) return &*item.root1;
    if (right && !item.root2->children.empty()) return &*item.root2;
    if (left && (!right || item.root2->status == "moved_out")) return &*item.root1;
    return right ? &*item.root2 : nullptr;
}

// The folder at a path in the item
DirChild* findFolder(std::vector<DirChild>& kids, std::string_view path) {
    const auto slash = path.find('/');
    for (auto& child : kids) {
        if (child.name != path.substr(0, slash)) continue;
        return slash == std::string_view::npos ? &child : findFolder(child.children, path.substr(slash + 1));
    }
    return nullptr;
}

// Add a page to what is listed of a folder. The first one replaces what the
// comparison sent, which can have gaps, but keeps what is known further down.
template <class Folder> void addPage(Folder& folder, int offset, FolderPage page) {
    if (folder.loaded != offset) return;
    if (offset == 0) {
        std::unordered_map<std::string, DirChild*> known;
        for (auto& child : folder.children)
            if (child.type == "dir") known[child.name] = &child;
        for (auto& entry : page.entries) {
            const auto it = entry.type == "dir" ? known.find(entry.name) : known.end();
            if (it == known.end()) continue;
            entry.children = std::move(it->second->children);
            entry.loaded   = it->second->loaded;
            entry.complete = it->second->complete;
            entry.closed   = it->second->closed;
        }
        folder.children.clear();
    }
    folder.loaded += static_cast<int>(page.entries.size());
    folder.complete = page.entries.empty() || folder.loaded >= page.total;
    std::move(page.entries.begin(), page.entries.end(), std::back_inserter(folder.children));
}

struct TreeBuilder {
    std::string name;
    std::string key;
    bool isFilesGroup  = false;
    int itemCount      = 0;
    int64_t totalBytes = 0;
    std::map<std::string, TreeBuilder> children;

    OverviewNode build(int64_t rootTotalBytes) const {
        OverviewNode node;
        node.key          = key;
        node.name         = name;
        node.isFilesGroup = isFilesGroup;
        node.itemCount    = itemCount;
        node.totalBytes   = totalBytes;
        node.sizePercent  = (rootTotalBytes > 0)
                                ? (100.0 * static_cast<double>(totalBytes) / static_cast<double>(rootTotalBytes))
                                : 0.0;
        std::ostringstream oss;
        oss << name << "  (" << itemCount << (itemCount == 1 ? " item" : " items");
        if (totalBytes > 0) oss << ", " << formatBytes(totalBytes);
        oss << ")";
        node.label = oss.str();

        std::vector<const TreeBuilder*> sortedKids;
        sortedKids.reserve(children.size());
        for (const auto& [k, child] : children) {
            (void)k;
            sortedKids.push_back(&child);
        }
        std::sort(sortedKids.begin(), sortedKids.end(), [](const TreeBuilder* a, const TreeBuilder* b) {
            if (a->totalBytes != b->totalBytes) return a->totalBytes > b->totalBytes;
            return a->name < b->name;
        });
        for (const TreeBuilder* child : sortedKids) {
            node.children.push_back(child->build(rootTotalBytes));
        }
        return node;
    }
};

void addDirChildrenToTree(TreeBuilder& folderNode, const std::string& folderKey, const std::vector<DirChild>& kids) {
    for (const auto& c : kids) {
        if (c.type == "dir") {
            std::string subKey = folderKey.empty() ? c.name : (folderKey + "/" + c.name);
            auto& sub          = folderNode.children[c.name];
            if (sub.name.empty()) {
                sub.name = c.name;
                sub.key  = subKey;
            }
            int d = 0, f = 0;
            int64_t b = 0;
            countDirChildrenRecursive(c.children, d, f, b);
            sub.itemCount += std::max(1 + d + f, c.itemCount);
            sub.totalBytes += (b > 0 ? b : c.sizeBytes);
            addDirChildrenToTree(sub, subKey, c.children);
        }
    }
}

} // namespace

SyncPresenter::SyncPresenter(IEngineClient& engine, ISyncView& view, std::string initialProfile)
    : engine_(engine), view_(view) {
    pairs_.push_back(FolderPair{"", ""});
    settings_.ignorePatterns = defaultIgnorePatterns();
    wireEngineCallbacks(std::move(initialProfile));
    wireViewCallbacks();
    saved_ = {pairs_, settings_};

    view_.setFolderPairs(pairs_);
    view_.setSettings(settings_);
    view_.setOverviewTree(OverviewNode{"", "All folders", "All folders  (0 items)", false, 0, 0, 0.0, {}}, "");
    view_.setViewFilters(filters_, stats_);
    view_.setStatusText("Starting Unison engine...");
    view_.setProgress(0.0, false);
    updateCapabilities();
}

bool SyncPresenter::initialize(std::string& errorOut) {
    if (!engine_.start(errorOut)) {
        view_.setStatusText("Engine failed to start.");
        view_.showError("Unison Engine Error", errorOut);
        return false;
    }
    return true;
}

SyncPresenter::~SyncPresenter() { view_.setRows({}); }

void SyncPresenter::shutdown() { engine_.stop(); }

void SyncPresenter::wireEngineCallbacks(std::string initialProfile) {
    engine_.onReady = [this, initialProfile = std::move(initialProfile)](const EngineReadyInfo& info) {
        engineVersion_ = info.unisonVersion;
        view_.setArchiveDir(info.unisonDir);
        if (state_ == BusyState::Comparing) return; // Reconnected for a new comparison.
        if (restartingEngine_) {
            restartingEngine_ = false;
            view_.setStatusText("Comparison cancelled.");
            updateCapabilities();
            return;
        }
        updateTitle();
        view_.setStatusText("Ready — loading configurations...");
        refreshConfigs(initialProfile);
    };

    engine_.onStatus = [this](const std::string& msg) {
        // Scan events already describe these phases and include the entry count.
        if (msg.empty() || state_ == BusyState::Comparing || (isBusy() && abortRequested_)) return;
        if (state_ == BusyState::Syncing) {
            lastProgressAt_ = std::chrono::steady_clock::now();
            lastActivity_ = msg;
            const double now = toSeconds(lastProgressAt_);
            if (msg.rfind("Checking ", 0) == 0) progress_.setOperation(now, SyncOperation::Checking, msg.substr(9));
            else if (msg.rfind("Saving", 0) == 0) progress_.setOperation(now, SyncOperation::SavingHistory, "");
        }
        view_.setStatusText(isBusy() ? pairLabel_ + msg : msg);
    };

    engine_.onWarning = [this](const std::string& msg) {
        if (!msg.empty()) view_.setStatusText("Warning: " + msg);
    };

    engine_.onScanProgress = [this](const ScanProgress& p) {
        if (state_ != BusyState::Comparing || abortRequested_) return;
        lastProgressAt_ = std::chrono::steady_clock::now();
        std::ostringstream oss;
        if (p.phase == "loading") oss << "Loading sync history";
        else if (p.phase == "reconciling") oss << "Comparing changes";
        else if (p.phase == "saving") oss << "Saving sync history";
        else if (p.phase == "preparing") oss << "Preparing results";
        else oss << "Scanning";
        if (p.examined >= 0 && p.phase != "loading")
            oss << "   ·   " << p.examined << (p.examined == 1 ? " entry checked" : " entries checked");
        if (!p.root.empty() || !p.path.empty()) {
            oss << "   ·   " << p.root;
            if (!p.root.empty() && !p.path.empty() && p.root.back() != '/' && p.root.back() != '\\')
                oss << '/';
            oss << p.path;
        }
        lastActivity_ = oss.str();
        view_.setStatusText(pairLabel_ + lastActivity_);
    };

    engine_.onTransferProgress = [this](const TransferProgress& p) {
        if (state_ != BusyState::Syncing || abortRequested_ || activeEnginePair_ < 0) return;
        lastProgressAt_ = std::chrono::steady_clock::now();
        lastActivity_ = p.path.empty() ? "Synchronizing" : p.path;
        const double fraction = std::clamp(p.percent / 100.0, 0.0, 1.0);
        double overall = fraction;
        std::ostringstream oss;
        if (stats_.pairCount > 1) {
            const auto current = pairWork_.begin() + activeEnginePair_;
            const double before = std::accumulate(pairWork_.begin(), current, 0.0);
            const double total = std::accumulate(pairWork_.begin(), pairWork_.end(), 0.0);
            if (total > 0) overall = (before + *current * fraction) / total;
            oss << static_cast<int>(overall * 100) << "% overall   ·   ";
        }
        oss << pairLabel_ << "Sync " << static_cast<int>(fraction * 100) << "%   ·   " << p.itemsDone << "/"
            << p.itemsTotal << (p.itemsTotal == 1 ? " action" : " actions");
        if (p.bytesTotal > 0) oss << "   ·   " << formatBytes(p.bytesDone) << " / " << formatBytes(p.bytesTotal);
        if (p.rateBps > 0.0) {
            oss << "  (" << formatBytes(static_cast<int64_t>(p.rateBps)) << "/s";
            if (!p.eta.empty() && p.eta != "--:--") oss << ", ETA " << p.eta;
            oss << ")";
        }
        if (!p.path.empty()) oss << "   ·   " << p.path;
        view_.setStatusText(oss.str());
        view_.setProgress(overall, true);

        // Whole sync: the engine's figures for this pair, the plan's for the others
        SyncProgressTracker::Counts counts;
        const bool entries = p.entriesTotal > 0; // Not from an older engine
        counts.bytesDone = p.bytesDone;
        counts.bytesTotal = p.bytesTotal;
        counts.itemsDone = entries ? p.entriesDone : p.itemsDone;
        counts.itemsTotal = entries ? p.entriesTotal : p.itemsTotal;
        for (size_t i = 0; i < pairPlans_.size(); ++i) {
            const auto active = static_cast<size_t>(activeEnginePair_);
            if (i == active) continue;
            counts.bytesTotal += pairPlans_[i].bytes;
            counts.itemsTotal += pairPlans_[i].entries;
            if (i > active) continue;
            counts.bytesDone += pairPlans_[i].bytes;
            counts.itemsDone += pairPlans_[i].entries;
        }
        const double now = toSeconds(lastProgressAt_);
        progress_.progress(now, counts, overall);
        const auto it = itemIndexMap_.find(itemLookupKey(activeEnginePair_, p.index));
        auto operation = SyncOperation::Copying;
        if (it != itemIndexMap_.end() && it->second < allItems_.size()) {
            const auto& item = allItems_[it->second];
            const auto action = actionIconFor(item);
            if (action == SyncActionIcon::Merge) operation = SyncOperation::Merging;
            else if (item.isDeletion) operation = SyncOperation::Deleting;
            else if (isRename(item))
                operation = item.changes.empty() || p.entryPath.empty() || p.entryPath == item.path
                                ? SyncOperation::Renaming : SyncOperation::Copying;
            else if (propertiesOnly(item)) operation = SyncOperation::UpdatingDetails;
            else if (action == SyncActionIcon::UpdateLeft || action == SyncActionIcon::UpdateRight)
                operation = SyncOperation::Replacing;
        }
        progress_.setOperation(now, operation, p.entryPath.empty() ? p.path : p.entryPath);
    };

    engine_.onSyncPaused = [this](bool paused) {
        if (state_ != BusyState::Syncing) return;
        paused_ = paused;
        lastProgressAt_ = std::chrono::steady_clock::now();
        setHeld();
        publishProgress();
        if (!abortRequested_ && paused) view_.setStatusText(pairLabel_ + "Paused");
    };

    engine_.onItemDone = [this](const ItemDoneEvent& ev) {
        if (state_ == BusyState::Syncing && !abortRequested_) {
            lastProgressAt_ = std::chrono::steady_clock::now();
            lastActivity_ = ev.path;
        }
        auto it = itemIndexMap_.find(itemLookupKey(activeEnginePair_, ev.index));
        if (it == itemIndexMap_.end()) return;
        size_t i = it->second;
        if (i >= allItems_.size()) return;
        allItems_[i].syncStatus = ev.status;
        allItems_[i].syncError  = ev.error;

        if (i >= firstVisibleRow_.size() || !firstVisibleRow_[i]) return;
        const size_t vis = *firstVisibleRow_[i];
        // A folder's displayed children always immediately follow its main row.
        if (vis + 1 < visibleRowRefs_.size() && visibleRowRefs_[vis + 1].allIdx == i)
            rebuildVisibleRows();
        else
            view_.refreshRow(vis);
    };

    engine_.onPrompt = [this](const PromptEvent& ev) {
        awaitingPrompt_ = true;
        setHeld();
        publishProgress();
        if (ev.kind == "confirm_big_deletes") {
            view_.showConfirmPrompt(ev.promptId, "Confirm Large Deletion", ev.message, "Delete Anyway", "Cancel Sync");
        } else if (ev.kind == "confirm_merge") {
            std::string title = ev.title.empty() ? "Confirm Merge Result" : ev.title;
            view_.showConfirmPrompt(ev.promptId, title, ev.message, "Commit Merge", "Discard");
        } else {
            view_.showConfirmPrompt(ev.promptId, "Confirm Action", ev.message, "Continue", "Cancel");
        }
    };

    engine_.onDisconnected = [this](const std::string& reason) {
        ++compareGeneration_;
        state_            = BusyState::Idle;
        abortRequested_   = false;
        restartingEngine_ = false;
        hasCompared_      = false;
        activeEnginePair_ = -1;
        endProgress();
        (void)reason; // Whatever was running has reported it already
        view_.setStatusText("The sync engine stopped. Compare again (F5) to restart it.");
        updateCapabilities();
    };
}

void SyncPresenter::wireViewCallbacks() {
    view_.onNewConfig      = [this]() { newConfig(); };
    view_.onSelectConfig   = [this](const std::string& name, bool andCompare) { selectConfig(name, andCompare); };
    view_.onSaveConfig     = [this]() { saveCurrentConfig(); };
    view_.onSaveConfigAs   = [this](const std::string& name, const std::string& label) {
        saveConfigAs(name, label, std::exchange(afterSave_, nullptr));
    };
    view_.onSaveConfigCancelled = [this]() { afterSave_ = nullptr; };
    view_.onCloseRequested      = [this]() { return mayClose(); };
    view_.onDeleteConfig   = [this]() { deleteCurrentConfig(); };
    view_.onRefreshConfigs = [this]() { refreshConfigs(); };

    view_.onAddFolderPair    = [this]() { addFolderPair(); };
    view_.onRemoveFolderPair = [this](size_t idx) { removeFolderPair(idx); };
    view_.onSwapFolderPair   = [this](size_t idx) { swapFolderPair(idx); };
    view_.onFolderPathChanged = [this](size_t idx, bool isRight, const std::string& path) {
        setFolderPath(idx, isRight, path);
    };

    view_.onSettingsChanged = [this](const SyncSettings& s) {
        if (state_ != BusyState::Idle) return;
        invalidateComparison();
        settings_ = s;
        updateCapabilities();
        view_.setSettings(settings_);
        view_.setStatusText("Settings updated — click Compare to refresh.");
    };

    view_.onOverviewFolderSelected = [this](const std::string& key) {
        if (state_ != BusyState::Idle) return;
        filters_.folderFilter = key;
        reopenForSearch();
        rebuildVisibleRows();
        view_.setViewFilters(filters_, stats_);
    };

    view_.onCompare            = [this]() { runCompare(); };
    view_.onSync               = [this]() { runSync(); };
    view_.onAbort              = [this]() { abortSync(); };
    view_.onPause              = [this](bool pause) { pauseSync(pause); };
    view_.onBusyTick           = [this]() { busyTick(); };
    view_.onToggleItemCheck    = [this](size_t vis) { toggleItemCheck(vis); };
    view_.onCycleItemDirection = [this](size_t vis) { cycleItemDirection(vis); };
    view_.onToggleExpanded     = [this](size_t vis) { toggleExpanded(vis); };
    view_.onSetDirection       = [this](const std::vector<size_t>& rows, const std::string& dir) {
        applyDirection(rows, dir);
    };
    view_.onIgnoreItem = [this](size_t vis, const std::string& mode) { applyIgnore(vis, mode); };
    view_.onDiffItem   = [this](size_t vis) { requestDiff(vis); };

    view_.onFiltersChanged = [this](const ViewFilterState& f) {
        if (state_ != BusyState::Idle) return;
        const bool folderChanged = f.folderFilter != filters_.folderFilter;
        filters_ = f;
        if (folderChanged) rebuildOverviewTree();
        reopenForSearch();
        rebuildVisibleRows();
        view_.setViewFilters(filters_, stats_);
    };

    view_.onHeaderClicked = [this](int pane, int col) {
        if (state_ == BusyState::Comparing) return;
        if (sortPane_ == pane && sortColumn_ == col) {
            sortAscending_ = !sortAscending_;
        } else {
            sortPane_      = pane;
            sortColumn_    = col;
            sortAscending_ = true;
        }
        view_.setSortIndicator(sortPane_, sortColumn_, sortAscending_);
        rebuildVisibleRows();
        view_.setViewFilters(filters_, stats_);
    };

    view_.onSelectionChanged = [this](const std::vector<size_t>& rows) {
        selectedVisibleRows_ = rows;
        updateCapabilities();
    };

    view_.onPromptReply = [this](int promptId, bool accepted) {
        awaitingPrompt_ = false;
        lastProgressAt_ = std::chrono::steady_clock::now();
        setHeld();
        publishProgress();
        engine_.replyPrompt(promptId, accepted);
    };
}

bool SyncPresenter::hasUnsavedChanges() const {
    return !sameJob(pairs_, settings_, saved_.pairs, saved_.settings);
}

void SyncPresenter::leaveJob(std::function<void()> then) {
    if (!hasUnsavedChanges()) {
        then();
        return;
    }
    const std::string job = activeConfig_.empty() ? "this job" : "'" + activeConfig_ + "'";
    UnsavedPrompt prompt;
    prompt.canSave = !isBusy() && !validPairs().empty();
    if (prompt.canSave) {
        prompt.message = activeConfig_.empty()
            ? "This job hasn't been saved. Save it to use it again?"
            : "Save your changes to " + job + "?\nOtherwise it keeps its last saved folders and settings.";
    } else {
        prompt.message = "The changes to " + job + " haven't been saved.\n" +
            (isBusy() ? "They can't be saved while a comparison is running."
                      : "Saving needs both a left and a right folder.");
    }
    view_.askUnsaved(prompt, [this, then = std::move(then)](UnsavedChoice choice) {
        if (choice == UnsavedChoice::Save) saveCurrentConfig(then);
        else if (choice == UnsavedChoice::Discard) then();
    });
}

bool SyncPresenter::mayClose() {
    if (state_ == BusyState::Syncing) {
        if (closeAfterSync_) {
            view_.askConfirm("Still stopping the sync",
                             "Unison closes by itself once it is safe.\n"
                             "Closing now can interrupt a file or the saving of sync history.",
                             "Close now", "Wait", [this](bool now) {
                                 if (now) view_.closeWindow();
                             });
            return false;
        }
        view_.askConfirm("A sync is running",
                         "Stop the sync and close Unison?\n"
                         "Completed changes stay in place. Compare again later to do the rest.",
                         "Stop and close", "Keep syncing", [this](bool stop) {
                             if (!stop) return;
                             if (state_ != BusyState::Syncing) { // Finished meanwhile
                                 requestClose();
                                 return;
                             }
                             closeAfterSync_ = true;
                             abortSync();
                             if (state_ == BusyState::Syncing)
                                 view_.setStatusText("Stopping the sync safely, then closing...");
                         });
        return false;
    }
    if (!hasUnsavedChanges()) return true;
    leaveJob([this]() { view_.closeWindow(); });
    return false;
}

void SyncPresenter::requestClose() {
    if (mayClose()) view_.closeWindow();
}

void SyncPresenter::updateTitle() {
    const bool unsaved = hasUnsavedChanges();
    std::string title = !activeConfig_.empty() ? activeConfig_ : unsaved ? "New job" : "";
    if (unsaved) title += "*";
    title += (title.empty() ? "" : " — ") + std::string("veloUnison " VELOUNISON_VERSION);
    if (title == title_) return;
    title_ = std::move(title);
    view_.setWindowTitle(title_);
}

void SyncPresenter::refreshConfigs(const std::string& compareName, std::function<void()> then) {
    engine_.listProfiles(
        [this, compareName, then](std::vector<ProfileInfo> list) {
            configs_ = std::move(list);
            view_.setConfigurations(configs_, activeConfig_);
            if (!compareName.empty()) {
                selectConfig(compareName, true);
            } else if (configs_.empty()) {
                view_.setStatusText("Ready — choose two folders and click Compare, or save a configuration.");
            } else if (activeConfig_.empty()) {
                view_.setStatusText("Ready — " + std::to_string(configs_.size()) +
                                    (configs_.size() == 1 ? " saved configuration." : " saved configurations."));
            }
            updateCapabilities();
            if (then) then();
        },
        [this, then](const std::string&, const std::string& msg) {
            view_.setStatusText("Failed to load configurations: " + msg);
            view_.showError("Configuration Error", msg);
            if (then) then();
        });
}

void SyncPresenter::newConfig() {
    if (state_ != BusyState::Idle) return;
    if (hasUnsavedChanges()) {
        leaveJob([this]() {
            saved_ = {pairs_, settings_}; // Saved or given up
            newConfig();
        });
        return;
    }
    invalidateComparison();
    ++jobGeneration_;
    activeConfig_.clear();
    activeLabel_.clear();
    blankDefault_ = false;
    pairs_                   = {FolderPair{"", ""}};
    settings_                = SyncSettings{};
    settings_.ignorePatterns = defaultIgnorePatterns();
    saved_ = {pairs_, settings_};
    filters_ = {};

    view_.setConfigurations(configs_, "");
    view_.setFolderPairs(pairs_);
    view_.setSettings(settings_);
    rebuildAll();
    view_.setStatusText("New configuration — select folders and click Compare.");
    updateCapabilities();
}

void SyncPresenter::selectConfig(const std::string& name, bool andCompare) {
    if (state_ != BusyState::Idle || name.empty()) return;
    for (const auto& cfg : configs_) {
        if (cfg.name == name) {
            if (!cfg.guiCompatible) {
                view_.setConfigurations(configs_, activeConfig_);
                view_.showProblem(explainProfile(cfg));
                return;
            }
            if (!hasUnsavedChanges()) {
                loadConfig(ProfileInfo(cfg), andCompare);
                return;
            }
            view_.setConfigurations(configs_, activeConfig_); // Still the open one
            if (name == activeConfig_) { // Double-clicking it compares with the changes
                if (andCompare && !validPairs().empty()) runCompare();
                return;
            }
            leaveJob([this, name, andCompare]() {
                for (const auto& c : configs_) {
                    if (c.name != name) continue;
                    loadConfig(ProfileInfo(c), andCompare);
                    return;
                }
            });
            return;
        }
    }
}

void SyncPresenter::loadConfig(const ProfileInfo& cfg, bool andCompare) {
    if (state_ != BusyState::Idle) return;
    invalidateComparison();
    ++jobGeneration_;
    activeConfig_ = cfg.name;
    activeLabel_  = cfg.label;
    blankDefault_ = cfg.isBlankDefault();
    pairs_        = cfg.pairs;
    if (pairs_.empty() && cfg.roots.size() >= 2) {
        pairs_.push_back(FolderPair{cfg.roots[0], cfg.roots[1]});
    }
    if (pairs_.empty()) pairs_.push_back(FolderPair{"", ""});
    settings_ = cfg.settings;
    if (blankDefault_) settings_.ignorePatterns = defaultIgnorePatterns();
    saved_   = {pairs_, settings_};
    filters_ = {};

    view_.setConfigurations(configs_, activeConfig_);
    view_.setFolderPairs(pairs_);
    view_.setSettings(settings_);
    rebuildAll();
    view_.setStatusText(blankDefault_
        ? "Choose two folders. Save (Ctrl+S) to use them as your default pair."
        : "Loaded configuration '" + activeConfig_ + "'.");
    updateCapabilities();
    if (andCompare && !validPairs().empty()) runCompare();
}

void SyncPresenter::saveCurrentConfig(std::function<void()> then) {
    if (state_ != BusyState::Idle) return;
    if (validPairs().empty()) {
        view_.showError("Save Configuration", "Enter at least one complete Left and Right folder pair before saving.");
        return;
    }
    if (activeConfig_.empty()) {
        afterSave_ = std::move(then);
        view_.showSaveConfigDialog("", activeLabel_);
        return;
    }
    saveConfigAs(activeConfig_, activeLabel_, std::move(then));
}

void SyncPresenter::saveConfigAs(const std::string& name, const std::string& label, std::function<void()> then,
                                 bool replace) {
    if (state_ != BusyState::Idle || name.empty()) return;
    auto vp = validPairs();
    if (vp.empty()) {
        view_.showError("Save Configuration", "Enter at least one complete Left and Right folder pair before saving.");
        return;
    }
    ProfileInfo prof;
    prof.guiCompatible = true;
    prof.name     = name;
    prof.label    = label;
    prof.settings = settings_;
    for (size_t idx : vp) prof.pairs.push_back(pairs_[idx]);
    prof.roots = {prof.pairs[0].left, prof.pairs[0].right};

    engine_.saveProfile(
        prof, replace || name == activeConfig_,
        [this, then, job = Job{pairs_, settings_}, generation = jobGeneration_](ProfileInfo saved) {
            if (generation == jobGeneration_) {
                activeConfig_ = saved.name;
                activeLabel_  = saved.label;
                blankDefault_ = false;
                saved_        = job;
                updateCapabilities();
            }
            view_.setStatusText("Saved configuration '" + saved.name + "'.");
            refreshConfigs({}, then);
        },
        [this, name, label, then](const std::string& code, const std::string& msg) {
            if (code != "profile_exists") {
                view_.showError("Save Configuration Failed", msg);
                return;
            }
            view_.askConfirm("Replace saved job?",
                             "A job named '" + name + "' already exists.\n"
                             "Replacing it discards its folders and settings.",
                             "Replace", "Choose another name", [this, name, label, then](bool accepted) {
                                 if (accepted) {
                                     saveConfigAs(name, label, then, true);
                                 } else {
                                     afterSave_ = then;
                                     view_.showSaveConfigDialog(name, label);
                                 }
                             });
        });
}

// Adds only this rule to the saved job. Other unsaved changes stay unsaved.
void SyncPresenter::saveExclusion(const std::string& pattern) {
    auto& rules = saved_.settings.ignorePatterns;
    const bool added = !pattern.empty() && std::find(rules.begin(), rules.end(), pattern) == rules.end();
    if (added) rules.push_back(pattern);
    ProfileInfo prof;
    prof.guiCompatible = true;
    prof.name     = activeConfig_;
    prof.label    = activeLabel_;
    prof.settings = saved_.settings;
    for (const auto& pair : saved_.pairs)
        if (!pair.left.empty() && !pair.right.empty()) prof.pairs.push_back(pair);
    if (prof.pairs.empty()) return;
    prof.roots = {prof.pairs[0].left, prof.pairs[0].right};
    engine_.saveProfile(
        prof, true,
        [this](ProfileInfo saved) {
            for (auto& c : configs_) {
                if (c.name == saved.name) {
                    c = saved;
                    break;
                }
            }
            view_.setConfigurations(configs_, activeConfig_);
        },
        [this, pattern, added, generation = jobGeneration_](const std::string&, const std::string& message) {
            if (added && generation == jobGeneration_) {
                auto& rules = saved_.settings.ignorePatterns;
                rules.erase(std::remove(rules.begin(), rules.end(), pattern), rules.end());
                updateCapabilities();
            }
            view_.showError("Filter not saved", "The exclusion applies to this session only. " + message);
        });
}

void SyncPresenter::deleteCurrentConfig() {
    if (state_ != BusyState::Idle || activeConfig_.empty()) return;
    std::string target = activeConfig_;
    engine_.closeProfile(
        [this, target]() {
            clearResults();
            updateCapabilities();
            engine_.deleteProfile(
                target,
                [this, target]() {
                    ++jobGeneration_;
                    activeConfig_.clear();
                    activeLabel_.clear();
                    blankDefault_ = false;
                    saved_ = {pairs_, settings_}; // Deleted on purpose, so don't ask to save what is left
                    view_.setStatusText("Deleted configuration '" + target + "'.");
                    refreshConfigs();
                },
                [this](const std::string&, const std::string& msg) {
                    view_.showError("Delete Configuration Failed", msg);
                    refreshConfigs();
                });
        },
        [this](const std::string&, const std::string& msg) { view_.showError("Close Failed", msg); });
}

void SyncPresenter::addFolderPair() {
    if (state_ != BusyState::Idle || pairs_.size() >= 8) return;
    invalidateComparison();
    pairs_.push_back(FolderPair{"", ""});
    view_.setFolderPairs(pairs_);
    updateCapabilities();
}

void SyncPresenter::removeFolderPair(size_t pairIndex) {
    if (state_ != BusyState::Idle || pairs_.size() <= 1 || pairIndex >= pairs_.size()) return;
    invalidateComparison();
    pairs_.erase(pairs_.begin() + static_cast<ptrdiff_t>(pairIndex));
    view_.setFolderPairs(pairs_);
    updateCapabilities();
}

void SyncPresenter::swapFolderPair(size_t pairIndex) {
    if (state_ != BusyState::Idle || pairIndex >= pairs_.size()) return;
    invalidateComparison();
    std::swap(pairs_[pairIndex].left, pairs_[pairIndex].right);
    view_.setFolderPairs(pairs_);
    updateCapabilities();
}

void SyncPresenter::setFolderPath(size_t pairIndex, bool isRight, const std::string& path) {
    if (state_ != BusyState::Idle || pairIndex >= pairs_.size()) return;
    invalidateComparison();
    if (isRight) pairs_[pairIndex].right = path;
    else pairs_[pairIndex].left = path;
    updateCapabilities();
}

std::vector<size_t> SyncPresenter::validPairs() const {
    std::vector<size_t> out;
    for (size_t i = 0; i < pairs_.size(); ++i) {
        if (!pairs_[i].left.empty() && !pairs_[i].right.empty()) out.push_back(i);
    }
    return out;
}

std::vector<std::string> SyncPresenter::buildPrefsList(const FolderPair& pair) const {
    std::vector<std::string> prefs;
    for (const auto& pat : settings_.ignorePatterns) {
        if (!pat.empty()) prefs.push_back("ignore = " + pat);
    }
    for (const auto& pat : settings_.includePatterns) {
        if (!pat.empty()) prefs.push_back("ignorenot = " + pat);
    }
    prefs.push_back(settings_.confirmBigDeletes ? "confirmbigdel = true" : "confirmbigdel = false");
    prefs.push_back(settings_.confirmMerge ? "confirmmerge = true" : "confirmmerge = false");
    prefs.push_back(settings_.autoAccept ? "auto = true" : "auto = false");
    prefs.push_back(settings_.syncTimes ? "times = true" : "times = false");
    if (settings_.ignoreArchives) {
        prefs.push_back("ignorearchives = true");
    }
    if (settings_.openEachFile) {
        prefs.push_back("openeachfile = true");
    }
    if (settings_.compareBy == CompareBy::TimeSize) prefs.push_back("matchbytime = true");
    // Update modes never delete, and would refuse a rename instead of copying
    if (settings_.detectMoves && settings_.syncMode != SyncMode::UpdateLeft &&
        settings_.syncMode != SyncMode::UpdateRight)
        prefs.push_back("moves-experimental = true");
    if (settings_.recycleBin) {
        prefs.push_back("recyclebin = true");
        if (!settings_.recycleFolder.empty()) prefs.push_back("recyclefolder = " + settings_.recycleFolder);
    }
    if (settings_.compareBy == CompareBy::Content) prefs.push_back("fastcheck = false");
    if (!settings_.timeShift.empty()) prefs.push_back("timeshift = " + settings_.timeShift);
    if (settings_.parallelReads != ParallelReads::Automatic)
        prefs.push_back("parallelhash = " + parallelReadsToString(settings_.parallelReads));
    switch (settings_.syncMode) {
    case SyncMode::MirrorLeft:
        if (!pair.left.empty()) prefs.push_back("force = " + pair.left);
        break;
    case SyncMode::MirrorRight:
        if (!pair.right.empty()) prefs.push_back("force = " + pair.right);
        break;
    case SyncMode::UpdateLeft:
        if (!pair.left.empty()) prefs.push_back("force = " + pair.left);
        if (!pair.right.empty()) prefs.push_back("nodeletion = " + pair.right);
        break;
    case SyncMode::UpdateRight:
        if (!pair.right.empty()) prefs.push_back("force = " + pair.right);
        if (!pair.left.empty()) prefs.push_back("nodeletion = " + pair.left);
        break;
    case SyncMode::TwoWay:
    default:
        break;
    }
    return prefs;
}

void SyncPresenter::runCompare() {
    if (isBusy()) return;
    auto vp = validPairs();
    if (vp.empty()) {
        view_.showError("Compare", "Select both a Left and a Right folder before comparing.");
        return;
    }

    if (!engine_.isRunning()) {
        std::string err;
        if (!initialize(err)) return;
    }
    ++compareGeneration_;
    state_ = BusyState::Comparing;
    abortRequested_ = false;
    awaitingPrompt_ = false;
    clearResults();
    updateCapabilities();

    comparePairStep(0, std::move(vp));
}

void SyncPresenter::checkStall(std::chrono::steady_clock::time_point now) {
    if (!isBusy() || awaitingPrompt_ || paused_) return;
    const auto stalledSecs =
        std::chrono::duration_cast<std::chrono::seconds>(now - lastProgressAt_).count();
    if (stalledSecs < 5) return;
    if (restartingEngine_) {
        view_.setStatusText("Waiting for the engine to restart. Cancel to stop waiting.");
        return;
    }
    if (abortRequested_ && state_ == BusyState::Comparing) return;
    std::ostringstream oss;
    oss << pairLabel_;
    if (abortRequested_) oss << "Cancelling sync — waiting for a safe stopping point";
    else oss << "Still waiting for progress";
    oss << " (" << stalledSecs << "s)";
    if (!abortRequested_) oss << "   ·   Cancel to request a stop";
    if (!lastActivity_.empty()) oss << "   ·   Last update — " << lastActivity_;
    view_.setStatusText(oss.str());
}

void SyncPresenter::comparePairStep(size_t stepIdx, std::vector<size_t> validPairIndices) {
    if (abortRequested_) {
        cancelCompare();
        return;
    }
    if (stepIdx >= validPairIndices.size()) {
        finishCompare(false);
        return;
    }
    const uint64_t gen    = compareGeneration_;
    const size_t pairIdx  = validPairIndices[stepIdx];
    const FolderPair& fp  = pairs_[pairIdx];
    const auto prefs      = buildPrefsList(fp);
    const bool singlePair = (validPairIndices.size() == 1);
    pairLabel_ = pairLabel(pairIdx, validPairIndices.size(), pairs_.size());
    lastProgressAt_ = std::chrono::steady_clock::now();
    lastActivity_ = "Opening folders";
    view_.setStatusText(pairLabel_ + "Opening folders...");

    auto onOpened = [this, gen, stepIdx, pairIdx, singlePair, validPairIndices](OpenProfileResult opened) mutable {
        if (gen != compareGeneration_) return;
        if (abortRequested_) {
            cancelCompare();
            return;
        }
        view_.setResolvedFolders(pairIdx, opened.isRemote ? pairs_[pairIdx] : FolderPair{opened.root1, opened.root2});
        engine_.scan(
            [this, gen, stepIdx, pairIdx, singlePair, validPairIndices](ScanResult res) mutable {
                if (gen != compareGeneration_) return;
                if (res.aborted || abortRequested_) {
                    cancelCompare();
                    return;
                }
                if (res.foundArchives) foundArchives_ = true;
                if (!res.dangerousPaths.empty()) emptiedPairs_.insert(static_cast<int>(pairIdx));
                equalCount_ += res.equalCount;
                equalBytes_ += res.equalBytes;
                for (auto& eq : res.equalItems) eq.pairIndex = static_cast<int>(pairIdx);
                for (auto& item : res.items) item.pairIndex = static_cast<int>(pairIdx);
                if (stepIdx == 0) {
                    equalItems_ = std::move(res.equalItems);
                    allItems_ = std::move(res.items);
                } else {
                    for (auto& eq : res.equalItems) equalItems_.push_back(std::move(eq));
                    for (auto& item : res.items) allItems_.push_back(std::move(item));
                }
                if (singlePair) {
                    activeEnginePair_ = static_cast<int>(pairIdx);
                    finishCompare(res.anyEqualUpdates);
                } else {
                    comparePairStep(stepIdx + 1, std::move(validPairIndices));
                }
            },
            [this, gen](const std::string& code, const std::string& msg) {
                if (gen == compareGeneration_) failCompare(code, msg);
            },
            settings_.toScanFilter());
    };

    auto onOpenErr = [this, gen](const std::string& code, const std::string& msg) {
        if (gen == compareGeneration_) failCompare(code, msg);
    };

    engine_.openRoots(fp.left, fp.right, prefs, std::move(onOpened), std::move(onOpenErr),
                      singlePair ? -1 : static_cast<int>(pairIdx), stepIdx > 0);
}

void SyncPresenter::failCompare(const std::string& code, const std::string& message) {
    if (abortRequested_) {
        cancelCompare();
        return;
    }
    state_ = BusyState::Idle;
    invalidateComparison();
    updateCapabilities();
    auto problem = explainError(ErrorStage::Compare, code, message);
    view_.setStatusText("Compare stopped   ·   " + problem.title + ".");
    // With several pairs the message may not say which one
    if (!pairLabel_.empty()) problem.title = pairLabel_ + problem.title;
    view_.showProblem(problem);
}

void SyncPresenter::invalidateComparison() {
    ++compareGeneration_;
    engine_.closeProfile(nullptr, nullptr);
    if (hasScanResult_ || state_ != BusyState::Idle || activeEnginePair_ >= 0 || !allItems_.empty() || !equalItems_.empty()) {
        clearResults();
        view_.setStatusText("Folders changed. Compare again to review the new plan.");
    }
}

void SyncPresenter::clearResults() {
    expanded_.clear();
    ++reviewGeneration_;
    pendingEdits_ = 0;
    loadingFolder_ = countingExcluded_ = false;
    hasCompared_ = false;
    hasScanResult_ = false;
    activeEnginePair_ = -1;
    foundArchives_ = false;
    emptiedPairs_.clear();
    allItems_.clear();
    equalItems_.clear();
    equalCount_ = 0;
    equalBytes_ = 0;
    selectedVisibleRows_.clear();
    prevDirBeforeSkip_.clear();
    multiPairOverrides_.clear();
    filters_.folderFilter.clear();
    view_.setProgress(0.0, false);
    rebuildAll();
}

void SyncPresenter::cancelCompare() {
    invalidateComparison();
    state_ = BusyState::Idle;
    abortRequested_ = false;
    view_.setStatusText("Comparison cancelled.");
    updateCapabilities();
}

void SyncPresenter::forceCancelCompare() {
    ++compareGeneration_;
    state_          = BusyState::Idle;
    abortRequested_ = false;
    clearResults();
    engine_.stop();
    lastProgressAt_ = std::chrono::steady_clock::now();
    std::string err;
    if (!engine_.start(err)) {
        restartingEngine_ = false;
        view_.setStatusText("Comparison stopped, but engine failed to restart: " + err);
        view_.showError("Unison Engine Error", err);
    } else {
        restartingEngine_ = true;
        view_.setStatusText("Stopping comparison and restarting engine...");
    }
    updateCapabilities();
}

void SyncPresenter::finishCompare(bool anyEqualUpdates) {
    state_         = BusyState::Idle;
    hasScanResult_ = true;
    hasCompared_   = !allItems_.empty();
    rebuildAll();
    if (allItems_.empty()) {
        std::string eqNote =
            equalCount_ > 0 ? (" (" + std::to_string(equalCount_) + (equalCount_ == 1 ? " matching file)" : " matching files)"))
                            : "";
        view_.setStatusText((anyEqualUpdates ? "Folders are in sync (changed identically since last sync)"
                                             : "Folders are in sync — no differences found") +
                            eqNote + ".");
    } else {
        view_.setStatusText(formatSummaryBanner());
    }
    updateCapabilities();
}

void SyncPresenter::runSync() {
    if (state_ != BusyState::Idle || !hasCompared_ || pendingEdits_ || countingExcluded_ || stats_.activeItems == 0) return;
    if (validPairs().empty()) return;
    if (!settings_.confirmBigDeletes) {
        startSync(false);
        return;
    }
    auto folders = std::make_shared<ExcludedCounts>(canCountExcluded_ ? foldersToDelete() : ExcludedCounts{});
    if (folders->empty()) {
        if (!askAboutDeletions(*folders)) startSync(false);
        return;
    }
    // Excluded files go with their folder, and only the disk knows them
    countingExcluded_ = true;
    updateCapabilities();
    view_.setStatusText("Looking for excluded files in the folders to be deleted...");
    countExcluded(std::move(folders), std::chrono::steady_clock::now() + std::chrono::seconds(2));
}

SyncPresenter::ExcludedCounts SyncPresenter::foldersToDelete() const {
    ExcludedCounts folders;
    for (const auto& item : allItems_) {
        if (!item.isDeletion || !deletedEntries(item)) continue;
        const bool left  = item.direction == "right_to_left";
        const auto& side = left ? item.root1 : item.root2;
        if (side && side->type == "dir") folders[{item.pairIndex, item.index, left}] = {};
    }
    return folders;
}

// One pair after the other. An empty answer for a pair leaves its folders incomplete.
void SyncPresenter::countExcluded(std::shared_ptr<ExcludedCounts> counts, std::chrono::steady_clock::time_point deadline) {
    using std::chrono::milliseconds;
    auto next = std::make_shared<std::function<void(int)>>();
    // Kept alive by the request in progress alone
    std::weak_ptr<std::function<void(int)>> self = next;
    *next = [this, counts, deadline, self, generation = reviewGeneration_](int from) {
        const auto keep  = self.lock();
        const auto first = counts->lower_bound({from, INT_MIN, false});
        const auto left  = std::chrono::duration_cast<milliseconds>(deadline - std::chrono::steady_clock::now()).count();
        if (first == counts->end() || left <= 0 || !canCountExcluded_) {
            finishCounting(*counts);
            return;
        }
        const int pair = std::get<0>(first->first);
        std::vector<IEngineClient::FolderRef> refs;
        for (auto it = first; it != counts->end() && std::get<0>(it->first) == pair; ++it)
            refs.push_back({std::get<1>(it->first), std::get<2>(it->first)});
        auto failed = [this, keep, pair, generation](const std::string& code, const std::string&) {
            if (generation != reviewGeneration_) return;
            if (code == "unknown_method") canCountExcluded_ = false;
            (*keep)(pair + 1);
        };
        auto count = [this, keep, pair, counts, refs, failed, generation, left]() {
            if (generation != reviewGeneration_) return;
            engine_.countExcluded(refs, static_cast<int>(left),
                [this, keep, pair, counts, generation](std::vector<ExcludedCount> found) {
                    if (generation != reviewGeneration_) return;
                    auto it = counts->lower_bound({pair, INT_MIN, false});
                    for (const auto& one : found) {
                        if (it == counts->end()) break;
                        (it++)->second = one;
                    }
                    (*keep)(pair + 1);
                },
                failed);
        };
        if (validPairs().size() == 1 && activeEnginePair_ == pair) count();
        else engine_.selectSession(pair, count, failed);
    };
    (*next)(0);
}

void SyncPresenter::finishCounting(const ExcludedCounts& counts) {
    countingExcluded_ = false;
    updateCapabilities();
    view_.setStatusText(formatSummaryBanner());
    if (state_ != BusyState::Idle || !hasCompared_) return;
    const auto now     = foldersToDelete();
    const auto sameKey = [](const auto& a, const auto& b) { return a.first == b.first; };
    if (pendingEdits_ || !std::equal(now.begin(), now.end(), counts.begin(), counts.end(), sameKey)) {
        view_.setStatusText("The plan has changed. Synchronize again when it is ready.");
        return;
    }
    if (!askAboutDeletions(canCountExcluded_ ? counts : ExcludedCounts{})) startSync(false);
}

// Before anything starts, so that cancelling keeps the review. The engine's own
// question comes later, once per pair, and only about emptied folders.
bool SyncPresenter::askAboutDeletions(const ExcludedCounts& excluded) {
    struct Deletion {
        int64_t count;
        int excluded;
        const ReconItem* item;
    };
    std::vector<Deletion> deletions;
    int64_t total = 0;
    bool emptied  = false;
    Discards discards;
    bool untracked = false; // Deleted without a word from the engine on where to
    int64_t allExcluded = 0;
    bool uncounted      = false;
    for (const auto& item : allItems_) {
        int64_t count = deletedEntries(item);
        if (count == 0) continue;
        int hidden = 0;
        if (const auto it = excluded.find({item.pairIndex, item.index, item.direction == "right_to_left"}); it != excluded.end()) {
            hidden    = it->second.count;
            uncounted = uncounted || !it->second.complete;
        }
        count += hidden;
        allExcluded += hidden;
        total += count;
        deletions.push_back({count, hidden, &item});
        emptied = emptied || emptiedPairs_.count(item.pairIndex) > 0;
        const auto& to = item.direction == "right_to_left" ? item.discardsLeft : item.discardsRight;
        discards.bin += to.bin;
        discards.folder += to.folder;
        discards.permanent += to.permanent;
        if (!to.bin && !to.folder && !to.permanent) untracked = true;
    }
    if (total < kManyDeletions && !emptied) return false;

    std::stable_sort(deletions.begin(), deletions.end(),
                     [](const Deletion& a, const Deletion& b) { return a.count > b.count; });
    std::string message;
    if (emptied)
        message = "One of the folders was emptied since the last sync. If you didn't expect that,\n"
                  "cancel and check that the right drive is connected.\n\n";
    constexpr size_t kShown = 5;
    int64_t others = total;
    for (size_t i = 0; i < std::min(deletions.size(), kShown); ++i) {
        const auto& [count, hidden, item] = deletions[i];
        const bool left  = item->direction == "right_to_left";
        const auto& pair = pairs_[static_cast<size_t>(item->pairIndex)];
        const auto& side = left ? item->root1 : item->root2;
        std::string path = left ? pair.left : pair.right;
        if (!item->path.empty()) {
            if (!path.empty() && path.back() != '/' && path.back() != '\\') path += '/';
            path += pathOn(side, item->path);
        }
        if (path.find("://") == std::string::npos) std::replace(path.begin(), path.end(), '/', '\\');
        message += shortenPath(path);
        std::string note = count > 1 ? formatCount(count) : "";
        if (isRename(*item)) note += note.empty() ? "in the renamed folder" : " in the renamed folder";
        else if (side && side->status != "unchanged") note += note.empty() ? "changed there" : ", changed there";
        if (hidden) note += ", " + formatCount(hidden) + " excluded";
        if (!note.empty()) message += "  (" + note + ")";
        message += "\n";
        others -= count;
    }
    if (others > 0) message += "and " + formatCount(others) + " more\n";

    const bool permanent = discards.permanent > 0 || untracked;
    const bool one       = total == 1;
    message += "\n";
    if (allExcluded)
        message += "This includes " + std::string(uncounted ? "at least " : "") + formatCount(allExcluded) +
                   (allExcluded == 1 ? " file or folder" : " files and folders") +
                   " that the job's rules exclude.\nThe review doesn't show them.\n\n";
    else if (uncounted)
        message += "Files that the job's rules exclude are deleted with their folder.\n"
                   "They couldn't all be counted.\n\n";
    if (permanent)
        message += discards.bin || discards.folder ? "Some of them are deleted permanently."
                   : one                            ? "It is deleted permanently."
                                                    : "They are deleted permanently.";
    else if (discards.bin && discards.folder)
        message += "They go to the Recycle Bin, or to the folder chosen in the settings.";
    else
        message += std::string(discards.bin ? (one ? "It goes" : "They go") : (one ? "It is moved" : "They are moved")) +
                   (discards.bin ? " to the Recycle Bin." : " to the folder chosen in the settings.");

    const std::string title = one && !uncounted ? "Delete 1 file or folder?" : "Delete " + std::string(uncounted ? "at least " : "") + formatCount(total) + " files and folders?";
    view_.askDeletions(title, message, [this, review = reviewGeneration_](DeletionChoice choice) {
        if (review != reviewGeneration_) return; // Another comparison
        if (choice == DeletionChoice::Review) showOnlyDeletions();
        else if (choice == DeletionChoice::Delete) startSync(true);
    });
    return true;
}

void SyncPresenter::showOnlyDeletions() {
    ViewFilterState deletions;
    deletions.showLeftToRight = deletions.showRightToLeft = false;
    deletions.showConflicts = deletions.showExcluded = false;
    view_.onFiltersChanged(deletions);
}

void SyncPresenter::startSync(bool deletionsConfirmed) {
    if (state_ != BusyState::Idle || !hasCompared_ || pendingEdits_ || stats_.activeItems == 0) return;
    auto vp = validPairs();
    if (vp.empty()) return;

    deletionsConfirmed_ = deletionsConfirmed;
    state_ = BusyState::Syncing;
    abortRequested_ = false;
    closeAfterSync_ = false;
    awaitingPrompt_ = false;
    lastProgressAt_ = std::chrono::steady_clock::now();
    lastActivity_ = "Starting synchronization";
    pairLabel_ = pairLabel(vp.front(), vp.size(), pairs_.size());
    view_.setStatusText("Starting synchronization...");
    view_.setProgress(0.0, true);
    pauseRequested_ = paused_ = false;
    heldPair_ = nullptr;
    pairStates_.assign(pairs_.size(), SyncReport::PairState::NotReached);
    recycled_ = keptInFolder_ = 0;
    progress_.start(toSeconds(lastProgressAt_));
    SyncProgressTracker::Counts counts;
    for (const auto& plan : pairPlans_) {
        counts.bytesTotal += plan.bytes;
        counts.itemsTotal += plan.entries;
    }
    progress_.progress(toSeconds(lastProgressAt_), counts, 0);
    updateCapabilities();

    // Fast path: single pair is already scanned & locked in the engine!
    if (vp.size() == 1 && activeEnginePair_ == static_cast<int>(vp[0])) {
        pairStates_[vp[0]] = SyncReport::PairState::Interrupted;
        engine_.sync(
            deletionsConfirmed_ || !settings_.confirmBigDeletes,
            [this, pair = vp[0]](SyncResult res) {
                pairStates_[pair] = SyncReport::PairState::Finished;
                recycled_ += res.recycled;
                keptInFolder_ += res.keptInFolder;
                endSync(res.aborted, std::nullopt);
            },
            [this](const std::string& code, const std::string& msg) { failSync(code, msg); });
        return;
    }

    // Select the original scans so item indices and direction choices stay paired.
    syncPairStep(0, std::move(vp));
}

void SyncPresenter::syncPairStep(size_t stepIdx, std::vector<size_t> validPairIndices, bool aborted) {
    if (abortRequested_ && stepIdx < validPairIndices.size()) aborted = true;
    if (stepIdx >= validPairIndices.size() || aborted) {
        endSync(aborted, std::nullopt);
        return;
    }
    const size_t pairIdx = validPairIndices[stepIdx];
    std::map<std::string, std::vector<int>> overrides;
    bool hasItems = false;
    for (const auto& item : allItems_) {
        if (item.pairIndex != static_cast<int>(pairIdx)) continue;
        hasItems = true;
        auto it = multiPairOverrides_.find({item.pairIndex, item.path});
        if (it != multiPairOverrides_.end()) overrides[it->second].push_back(item.index);
    }
    if (!hasItems) {
        pairStates_[pairIdx] = SyncReport::PairState::Finished;
        syncPairStep(stepIdx + 1, std::move(validPairIndices));
        return;
    }
    pairLabel_ = pairLabel(pairIdx, validPairIndices.size(), pairs_.size());
    lastProgressAt_ = std::chrono::steady_clock::now();
    lastActivity_ = "Starting synchronization";
    view_.setStatusText(pairLabel_ + "Starting synchronization...");
    auto fail = [this](const std::string& code, const std::string& msg) { failSync(code, msg); };
    auto sync = [this, stepIdx, validPairIndices, fail]() {
        if (abortRequested_) {
            syncPairStep(stepIdx, validPairIndices);
            return;
        }
        if (pauseRequested_) {
            // The previous pair finished before the pause reached it
            heldPair_ = [this, stepIdx, validPairIndices]() { syncPairStep(stepIdx, validPairIndices); };
            paused_ = true;
            setHeld();
            publishProgress();
            return;
        }
        const size_t pair = validPairIndices[stepIdx];
        pairStates_[pair] = SyncReport::PairState::Interrupted;
        engine_.sync(deletionsConfirmed_ || !settings_.confirmBigDeletes,
            [this, stepIdx, pair, validPairIndices](SyncResult res) mutable {
                pairStates_[pair] = SyncReport::PairState::Finished;
                recycled_ += res.recycled;
                keptInFolder_ += res.keptInFolder;
                syncPairStep(stepIdx + 1, std::move(validPairIndices), res.aborted);
            }, fail);
    };
    engine_.selectSession(static_cast<int>(pairIdx),
        [this, pairIdx, overrides, sync, fail]() {
            activeEnginePair_ = static_cast<int>(pairIdx);
            if (overrides.empty()) {
                sync();
                return;
            }
            auto remaining = std::make_shared<size_t>(overrides.size());
            for (const auto& [direction, indices] : overrides) {
                engine_.setDirection(indices, direction,
                    [remaining, sync](DirectionResult) {
                        if (*remaining && --*remaining == 0) sync();
                    },
                    [remaining, fail](const std::string& code, const std::string& msg) {
                        if (*remaining) {
                            *remaining = 0;
                            fail(code, msg);
                        }
                    });
            }
        }, fail);
}

void SyncPresenter::failSync(const std::string& code, const std::string& message) {
    endSync(abortRequested_, explainError(ErrorStage::Sync, code, message));
}

void SyncPresenter::endSync(bool cancelled, std::optional<ErrorText> failure) {
    state_            = BusyState::Idle;
    engine_.closeProfile(nullptr, nullptr);
    hasCompared_      = false;
    activeEnginePair_ = -1;
    endProgress();

    auto report   = makeSyncReport(allItems_, pairs_, pairStates_, cancelled, std::move(failure));
    report.config = activeConfig_;
    const std::string revision = VELOUNISON_REVISION;
    report.program = "veloUnison " VELOUNISON_VERSION + (revision.empty() ? "" : " (" + revision + ")") +
                     (engineVersion_.empty() ? "" : ", engine " + engineVersion_);
    report.recycled     = recycled_;
    report.keptInFolder = keptInFolder_;
    report.folder       = settings_.recycleFolder;
    if (report.failure) {
        const int done = report.total(&SyncReport::Pair::completed) + report.total(&SyncReport::Pair::partial);
        report.failure->effect = done == 0   ? "No change is known to have been completed."
                                 : done == 1 ? "One change was completed before this and stays in place."
                                             : std::to_string(done) +
                                                 " changes were completed before this and stay in place.";
    }
    view_.setStatusText(report.title() + "   ·   " + report.summary() +
                        "   ·   Compare again (F5) to check both sides.");
    rebuildVisibleRows(); // Actions that were not done say so
    updateCapabilities();
    const bool attention = report.needsAttention();
    view_.setSyncReport(report, attention);
    // A failure keeps the window open, or its report would never be seen
    if (std::exchange(closeAfterSync_, false) && !attention) requestClose();
}

void SyncPresenter::pauseSync(bool pause) {
    if (state_ != BusyState::Syncing || abortRequested_ || awaitingPrompt_ || pause == pauseRequested_) return;
    pauseRequested_ = pause;
    lastProgressAt_ = std::chrono::steady_clock::now();
    if (heldPair_) {
        paused_ = false;
        setHeld();
        std::exchange(heldPair_, nullptr)();
    } else if (pause) {
        engine_.pauseSync();
    } else {
        engine_.resumeSync();
    }
    view_.setStatusText(pairLabel_ + (pause ? "Pausing..." : "Resuming synchronization..."));
    publishProgress();
}

void SyncPresenter::setHeld() { progress_.setHeld(toSeconds(lastProgressAt_), paused_ || awaitingPrompt_); }

void SyncPresenter::busyTick(std::chrono::steady_clock::time_point now) {
    checkStall(now);
    publishProgress(now);
}

void SyncPresenter::publishProgress(std::chrono::steady_clock::time_point now) {
    if (state_ != BusyState::Syncing) return;
    const double seconds = toSeconds(now);
    progress_.tick(seconds);
    SyncProgressState state;
    progress_.fill(seconds, state);

    const auto valid = validPairs();
    size_t pair = activeEnginePair_ >= 0 ? static_cast<size_t>(activeEnginePair_) : valid.empty() ? 0 : valid.front();
    if (pair < pairs_.size() && pair < pairPlans_.size()) {
        const auto& plan = pairPlans_[pair];
        state.from = folderName(pairs_[pair].left);
        state.to = folderName(pairs_[pair].right);
        state.bothWays = plan.toLeft && plan.toRight;
        if (plan.toLeft && !plan.toRight) std::swap(state.from, state.to);
    }
    const auto step = std::find(valid.begin(), valid.end(), pair);
    if (valid.size() > 1 && step != valid.end())
        state.pairText = "Pair " + std::to_string(step - valid.begin() + 1) + " of " + std::to_string(valid.size());

    const auto show = [&state](SyncOperation operation, const char* text) {
        state.operation = operation;
        state.operationText = text;
        state.note.clear();
        state.slow = false;
    };
    if (state.operation == SyncOperation::SavingHistory && step != valid.end() && step + 1 == valid.end())
        state.timeText = "Finishing up";
    if (abortRequested_) {
        show(SyncOperation::Stopping, "Stopping…");
        state.note = "Finishing the current step safely";
        state.timeText = "Stopping";
    } else if (awaitingPrompt_) {
        show(SyncOperation::WaitingForAnswer, "Waiting for your answer");
    } else if (paused_ && pauseRequested_) {
        show(SyncOperation::Paused, "Paused");
    } else if (pauseRequested_) {
        show(SyncOperation::Pausing, "Pausing…");
        state.note = "Finishing the current step first";
    }
    state.paused = pauseRequested_;
    state.canStop = !abortRequested_;
    state.canPause = !abortRequested_ && !awaitingPrompt_;
    view_.setSyncProgress(&state);
}

void SyncPresenter::endProgress() {
    pauseRequested_ = paused_ = false;
    heldPair_ = nullptr;
    view_.setProgress(0.0, false);
    view_.setSyncProgress(nullptr);
}

void SyncPresenter::abortSync() {
    if (restartingEngine_) {
        engine_.stop();
        restartingEngine_ = false;
        view_.setStatusText("Engine stopped. Compare again to restart.");
        updateCapabilities();
        return;
    }
    if (state_ == BusyState::Idle) return;
    if (state_ == BusyState::Syncing) {
        if (abortRequested_) return;
        abortRequested_ = true;
        lastProgressAt_ = std::chrono::steady_clock::now();
        view_.setStatusText("Aborting synchronization...");
        engine_.abortSync();
        publishProgress();
        if (heldPair_) std::exchange(heldPair_, nullptr)();
    } else if (state_ == BusyState::Comparing) {
        if (!abortRequested_) {
            abortRequested_ = true;
            view_.setStatusText("Cancelling comparison... (click Cancel again to force stop)");
            engine_.abortSync();
        } else {
            forceCancelCompare();
        }
    }
}

void SyncPresenter::toggleItemCheck(size_t visibleRow) {
    if (state_ != BusyState::Idle || !hasCompared_ || visibleRow >= visibleRowRefs_.size()) return;
    const auto& ref = visibleRowRefs_[visibleRow];

    // Synthetic folder group header toggles all child items inside that folder at once
    if (!ref.allIdx && !ref.syntheticFolderKey.empty()) {
        std::vector<size_t> childVisRows;
        bool anyChecked = false;
        for (size_t r = 0; r < visibleRowRefs_.size(); ++r) {
            if (!visibleRowRefs_[r].allIdx) continue;
            const auto& it = allItems_[*visibleRowRefs_[r].allIdx];
            if (it.kind == "problem") continue;
            if (matchesFolderFilter(it, ref.syntheticFolderKey)) {
                childVisRows.push_back(r);
                if (!itemIsExcluded(it)) anyChecked = true;
            }
        }
        if (!childVisRows.empty()) {
            applyDirection(childVisRows, anyChecked ? "skip" : "revert");
        }
        return;
    }

    if (!ref.allIdx) return;
    const ReconItem& item = allItems_[*ref.allIdx];
    if (item.kind == "problem") return;

    const auto key = std::make_pair(item.pairIndex, item.path);
    if (!itemIsExcluded(item)) {
        prevDirBeforeSkip_[key] = item.direction;
        applyDirection({visibleRow}, "skip");
    } else {
        std::string target = "revert";
        if (auto it = prevDirBeforeSkip_.find(key); it != prevDirBeforeSkip_.end()) {
            target = it->second;
        } else if (item.defaultDirection == "conflict") {
            target = "left_to_right";
        }
        applyDirection({visibleRow}, target);
    }
}

void SyncPresenter::cycleItemDirection(size_t visibleRow) {
    if (state_ != BusyState::Idle || !hasCompared_ || visibleRow >= visibleRowRefs_.size()) return;
    const auto& ref = visibleRowRefs_[visibleRow];
    if (!ref.allIdx) return;
    const ReconItem& item = allItems_[*ref.allIdx];
    if (item.kind == "problem") return;

    std::string nextDir;
    if (item.direction == "left_to_right") nextDir = "right_to_left";
    else if (item.direction == "right_to_left") nextDir = "skip";
    else nextDir = "left_to_right";
    applyDirection({visibleRow}, nextDir);
}

void SyncPresenter::applyDirection(const std::vector<size_t>& visibleRows, const std::string& direction) {
    if (state_ != BusyState::Idle || !hasCompared_ || visibleRows.empty()) return;

    // Collect unique allItems_ indices referenced by visibleRows
    std::vector<size_t> uniqueAll;
    std::unordered_set<size_t> seenAll;
    seenAll.reserve(visibleRows.size());
    for (size_t vis : visibleRows) {
        if (vis >= visibleRowRefs_.size()) continue;
        const auto& ref = visibleRowRefs_[vis];
        if (ref.allIdx) {
            if (seenAll.insert(*ref.allIdx).second) {
                uniqueAll.push_back(*ref.allIdx);
            }
        } else if (!ref.syntheticFolderKey.empty()) {
            for (size_t idx : visibleToAll_) {
                if (matchesFolderFilter(allItems_[idx], ref.syntheticFolderKey) &&
                    seenAll.insert(idx).second) {
                    uniqueAll.push_back(idx);
                }
            }
        }
    }
    if (uniqueAll.empty()) return;

    // Single-pair active engine path: call engine set_direction directly
    if (activeEnginePair_ >= 0 && validPairs().size() == 1) {
        std::vector<int> indices;
        indices.reserve(uniqueAll.size());
        for (size_t idx : uniqueAll) indices.push_back(allItems_[idx].index);
        ++pendingEdits_;
        updateCapabilities();
        engine_.setDirection(
            indices, direction,
            [this, generation = reviewGeneration_](DirectionResult res) {
                if (generation != reviewGeneration_) return;
                --pendingEdits_;
                for (auto& item : res.items) {
                    item.pairIndex = activeEnginePair_;
                    const auto it = itemIndexMap_.find(itemLookupKey(item.pairIndex, item.index));
                    if (it == itemIndexMap_.end()) continue;
                    auto& old = allItems_[it->second];
                    if (old.listedOnRequest) { // The direction makes no difference to the contents
                        const auto keep = [](std::optional<ReplicaState>& from, std::optional<ReplicaState>& to) {
                            if (!from || !to) return;
                            to->children          = std::move(from->children);
                            to->childrenTruncated = from->childrenTruncated;
                            to->loaded            = from->loaded;
                            to->complete          = from->complete;
                        };
                        keep(old.root1, item.root1);
                        keep(old.root2, item.root2);
                        item.listedOnRequest = true;
                    }
                    old = std::move(item);
                }
                rebuildAll();
                view_.setStatusText(formatSummaryBanner());
                updateCapabilities();
            },
            [this, generation = reviewGeneration_](const std::string&, const std::string& msg) {
                if (generation != reviewGeneration_) return;
                --pendingEdits_;
                updateCapabilities();
                view_.showError("Action Failed", msg);
            });
        return;
    }

    // Multi-pair local override (re-applied when each pair syncs)
    for (size_t idx : uniqueAll) {
        ReconItem& item = allItems_[idx];
        if (item.kind == "problem") continue;
        std::string eff = (direction == "revert") ? item.defaultDirection : direction;
        if (eff == "skip") {
            item.direction  = "conflict";
            item.isConflict = true;
            item.forced     = (item.defaultDirection != "conflict");
        } else {
            item.direction  = eff;
            item.isConflict = (eff == "conflict");
            item.forced     = (eff != item.defaultDirection);
        }
        // Multi-pair edits are local until Sync. Mirror Common.isDeletion and
        // riLength here so reversing a copy immediately shows a deletion.
        const bool right = item.direction == "left_to_right";
        const auto& source = right ? item.root1 : item.root2;
        const auto& target = right ? item.root2 : item.root1;
        const bool directed = right || item.direction == "right_to_left";
        const bool rename = isRename(item);
        item.isDeletion = directed && !rename && source && source->type == "absent";
        item.sizeBytes = !directed || !rename ? 0 : right ? item.bytesToRight : item.bytesToLeft;
        if (directed && source && !rename && !propertiesOnly(item)) {
            item.sizeBytes = source->sizeBytes;
            if (target && target->status == "moved_in") item.sizeBytes += target->sizeBytes;
        }
        multiPairOverrides_[{item.pairIndex, item.path}] = direction;
    }
    rebuildAll();
    view_.setStatusText(formatSummaryBanner());
    updateCapabilities();
}

void SyncPresenter::applyIgnore(size_t visibleRow, const std::string& mode) {
    if (state_ != BusyState::Idle || !hasCompared_ || visibleRow >= visibleRowRefs_.size()) return;
    const auto& ref = visibleRowRefs_[visibleRow];
    const std::string targetPath = ref.allIdx && !ref.isSubItem ? allItems_[*ref.allIdx].path : ref.relPath;
    if (targetPath.empty()) return;

    const bool singleActivePair = (activeEnginePair_ >= 0 && validPairs().size() == 1);
    ++pendingEdits_;
    updateCapabilities();
    engine_.ignorePath(
        targetPath, mode,
        [this, singleActivePair, generation = reviewGeneration_](IgnoreResult res) {
            if (generation != reviewGeneration_) return;
            --pendingEdits_;
            if (!res.pattern.empty() &&
                std::find(settings_.ignorePatterns.begin(), settings_.ignorePatterns.end(), res.pattern) ==
                    settings_.ignorePatterns.end()) {
                settings_.ignorePatterns.push_back(res.pattern);
            }
            if (singleActivePair) {
                for (auto& it : res.items) it.pairIndex = activeEnginePair_;
                allItems_ = std::move(res.items);
                for (auto& eq : res.equalItems) eq.pairIndex = activeEnginePair_;
                equalItems_ = std::move(res.equalItems);
                equalCount_ = res.equalCount;
                equalBytes_ = res.equalBytes;
                hasCompared_ = !allItems_.empty();
                selectedVisibleRows_.clear();
                rebuildAll();
            }
            view_.setSettings(settings_);
            const bool autoSave = !activeConfig_.empty() && !blankDefault_;
            if (autoSave) saveExclusion(res.pattern);
            const std::string savedNote = autoSave ? "" : " (active for session)";
            if (singleActivePair) {
                view_.setStatusText("Excluded via filter '" + res.pattern + "'" + savedNote + " — " +
                                    formatSummaryBanner());
            } else {
                invalidateComparison();
                view_.setStatusText("Excluded via filter '" + res.pattern + "'" + savedNote +
                                    " — click Compare to refresh.");
            }
            updateCapabilities();
        },
        [this, generation = reviewGeneration_](const std::string&, const std::string& msg) {
            if (generation != reviewGeneration_) return;
            --pendingEdits_;
            updateCapabilities();
            view_.showError("Exclude Filter Failed", msg);
        });
}

void SyncPresenter::requestDiff(size_t visibleRow) {
    if (state_ != BusyState::Idle || !hasCompared_ || visibleRow >= visibleRowRefs_.size()) return;
    const auto& ref = visibleRowRefs_[visibleRow];
    if (!ref.allIdx) return;
    if (activeEnginePair_ < 0 || validPairs().size() != 1) {
        view_.showInfo("Diff", "Diff preview is available when comparing a single folder pair.");
        return;
    }
    int engineIdx = allItems_[*ref.allIdx].index;
    engine_.diffItem(
        engineIdx,
        [this](DiffResult res) {
            std::string title = res.title.empty() ? "File Differences" : res.title;
            std::string body  = res.text.empty() ? "(No textual differences)" : res.text;
            view_.showDiffDialog(title, body);
        },
        [this](const std::string&, const std::string& msg) { view_.showError("Diff Unavailable", msg); });
}

bool SyncPresenter::itemIsExcluded(const ReconItem& item) {
    return item.kind == "problem" || item.isConflict || item.direction == "conflict";
}

void SyncPresenter::computeStats() {
    pairWork_.assign(pairs_.size(), 0.0);
    pairPlans_.assign(pairs_.size(), {});
    ViewStats st;
    st.totalItems    = static_cast<int>(allItems_.size());
    st.countEqual    = equalCount_;
    st.equalSample   = static_cast<int>(equalItems_.size());
    st.equalBytes    = equalBytes_;
    st.hasCompared   = hasScanResult_;
    st.foundArchives = foundArchives_;
    st.pairCount     = hasScanResult_ ? static_cast<int>(validPairs().size()) : 0;

    auto tallySide = [](const ReconItem& item, const std::optional<ReplicaState>& rs, int& dirs, int& files,
                        int64_t& bytes) {
        if (!rs || rs->type == "absent") return;
        if (rs->type == "dir") {
            ++dirs;
            if (!rs->children.empty()) {
                int64_t listed = 0;
                countDirChildrenRecursive(rs->children, dirs, files, listed);
                const int unlisted = unlistedCount(item, *rs);
                files += unlisted;
                bytes += unlisted > 0 ? std::max(rs->sizeBytes, listed) : listed;
            } else {
                if (rs->itemCount > 1) files += (rs->itemCount - 1);
                bytes += rs->sizeBytes;
            }
        } else {
            ++files;
            bytes += rs->sizeBytes;
        }
    };

    for (const auto& item : allItems_) {
        tallySide(item, item.root1, st.leftDirs, st.leftFiles, st.leftBytes);
        tallySide(item, item.root2, st.rightDirs, st.rightFiles, st.rightBytes);

        const auto action = actionIconFor(item);
        switch (action) {
        case SyncActionIcon::Error: ++st.errors; ++st.countExcluded; continue;
        case SyncActionIcon::Excluded: ++st.countExcluded; continue;
        case SyncActionIcon::Conflict: ++st.countConflicts; continue;
        default: break;
        }
        ++st.activeItems;
        // Match Session.propagate's one unit per action plus planned bytes.
        ++pairWork_[item.pairIndex];
        auto& plan = pairPlans_[item.pairIndex];
        plan.entries += entryCount(item);
        if (action == SyncActionIcon::Merge) {
            plan.toLeft = plan.toRight = true;
            ++st.merges;
            continue;
        }
        const bool right = item.direction == "left_to_right";
        auto& dest = right ? st.toRight : st.toLeft;
        (right ? plan.toRight : plan.toLeft) = true;
        const auto& discards = right ? item.discardsRight : item.discardsLeft;
        dest.discards.bin += discards.bin;
        dest.discards.folder += discards.folder;
        dest.discards.permanent += discards.permanent;
        if (item.isDeletion) {
            ++dest.deleted;
            ++st.countDeletes;
            continue;
        }
        // Direction chips and Deletes are mutually exclusive in the view, except
        // for a renamed folder with deletions inside, which counts for both.
        if (deletesSomething(item)) ++st.countDeletes;
        ++(right ? st.countLeftToRight : st.countRightToLeft);
        (right ? st.bytesToRight : st.bytesToLeft) += item.sizeBytes;
        st.totalBytes += item.sizeBytes;
        pairWork_[item.pairIndex] += item.sizeBytes;
        plan.bytes += item.sizeBytes;
        if (isRename(item)) {
            ++dest.renamed;
            for (const auto& change : item.changes) {
                switch (changeActionFor(item, change)) {
                case SyncActionIcon::CopyLeft:
                case SyncActionIcon::CopyRight: ++dest.added; break;
                case SyncActionIcon::DeleteLeft:
                case SyncActionIcon::DeleteRight: ++dest.deleted; break;
                case SyncActionIcon::RenameLeft:
                case SyncActionIcon::RenameRight: ++dest.renamed; break;
                default: ++(change.status == "props_changed" ? dest.properties : dest.replaced);
                }
            }
        }
        else if (action == SyncActionIcon::CopyLeft || action == SyncActionIcon::CopyRight) ++dest.added;
        else if (propertiesOnly(item)) ++dest.properties;
        else ++dest.replaced;
    }
    stats_ = st;
}

void SyncPresenter::rebuildAll() {
    itemIndexMap_.clear();
    itemIndexMap_.reserve(allItems_.size());
    for (size_t i = 0; i < allItems_.size(); ++i) {
        itemIndexMap_[itemLookupKey(allItems_[i].pairIndex, allItems_[i].index)] = i;
    }
    computeStats();
    rebuildOverviewTree();
    rebuildVisibleRows();
    view_.setViewFilters(filters_, stats_);
}

void SyncPresenter::rebuildOverviewTree() {
    TreeBuilder root;
    root.name = "All folders";
    root.key  = "";

    TreeBuilder rootFiles;
    rootFiles.name         = "Files";
    rootFiles.key          = "::files";
    rootFiles.isFilesGroup = true;

    for (const auto& item : allItems_) {
        int64_t sz = item.sizeBytes;
        if (sz == 0) {
            if (item.root1 && item.root1->sizeBytes > 0) sz = item.root1->sizeBytes;
            else if (item.root2 && item.root2->sizeBytes > 0) sz = item.root2->sizeBytes;
        }
        int subCount = 1;
        const std::vector<DirChild>* kids = nullptr;
        if (isDirItem(item)) {
            const ReplicaState* side = nullptr;
            if (item.root1 && item.root1->type == "dir" && !item.root1->children.empty()) {
                side = &*item.root1;
            } else if (item.root2 && item.root2->type == "dir" && !item.root2->children.empty()) {
                side = &*item.root2;
            }
            if (side) kids = &side->children;
            if (kids) {
                int d = 0, f = 0;
                int64_t b = 0;
                countDirChildrenRecursive(*kids, d, f, b);
                const int unlisted = unlistedCount(item, *side);
                subCount = 1 + d + f + unlisted;
                if (unlisted > 0) sz = std::max(side->sizeBytes, b);
                else if (b > 0) sz = b;
            } else if (item.root1 && item.root1->itemCount > 1) {
                subCount = item.root1->itemCount;
            } else if (item.root2 && item.root2->itemCount > 1) {
                subCount = item.root2->itemCount;
            }
        }

        root.itemCount += subCount;
        root.totalBytes += sz;

        std::string dir, name;
        splitRelPath(item.path, dir, name);

        if (isDirItem(item)) {
            // A directory ReconItem itself belongs as a folder node (even at top level!)
            TreeBuilder* cur = &root;
            std::string accum;
            size_t pos = 0;
            while (pos < item.path.size()) {
                size_t slash    = item.path.find('/', pos);
                std::string seg = (slash == std::string::npos) ? item.path.substr(pos) : item.path.substr(pos, slash - pos);
                if (!seg.empty()) {
                    accum       = accum.empty() ? seg : (accum + "/" + seg);
                    auto& child = cur->children[seg];
                    if (child.name.empty()) {
                        child.name = seg;
                        child.key  = accum;
                    }
                    child.itemCount += subCount;
                    child.totalBytes += sz;
                    cur = &child;
                }
                if (slash == std::string::npos) break;
                pos = slash + 1;
            }
            if (kids) addDirChildrenToTree(*cur, accum, *kids);
            continue;
        }

        if (dir.empty()) {
            // Root-level loose file -> aggregate into "Files" bucket like FreeFileSync
            rootFiles.itemCount += 1;
            rootFiles.totalBytes += sz;
            continue;
        }

        TreeBuilder* cur = &root;
        std::string accum;
        size_t pos = 0;
        while (pos < dir.size()) {
            size_t slash    = dir.find('/', pos);
            std::string seg = (slash == std::string::npos) ? dir.substr(pos) : dir.substr(pos, slash - pos);
            if (!seg.empty()) {
                accum       = accum.empty() ? seg : (accum + "/" + seg);
                auto& child = cur->children[seg];
                if (child.name.empty()) {
                    child.name = seg;
                    child.key  = accum;
                }
                child.itemCount += 1;
                child.totalBytes += sz;
                cur = &child;
            }
            if (slash == std::string::npos) break;
            pos = slash + 1;
        }
    }

    if (rootFiles.itemCount > 0) {
        root.children["\x01Files"] = std::move(rootFiles);
    }

    view_.setOverviewTree(root.build(root.totalBytes), filters_.folderFilter);
}

bool SyncPresenter::isExpanded(const ReconItem& item) const {
    if (!isRenamedFolder(item)) return true;
    if (const auto it = expanded_.find({item.pairIndex, item.path}); it != expanded_.end()) return it->second;
    if (!item.changes.empty()) return true; // A deletion must not be hidden
    // Show what was looked for inside it
    const auto& folder = filters_.folderFilter;
    if (folder.size() > item.path.size() && folder.compare(0, item.path.size(), item.path) == 0 &&
        folder[item.path.size()] == '/') return true;
    if (filters_.searchText.empty()) return false;
    std::string query = filters_.searchText;
    std::transform(query.begin(), query.end(), query.begin(), lowerAscii);
    if (containsInsensitive(item.path, query)) return false;
    for (const auto* side : {&item.root1, &item.root2})
        if (*side && containsInsensitive((*side)->movedPath, query)) return false;
    return true;
}

// What is looked for next may be in a folder that was closed before
void SyncPresenter::reopenForSearch() {
    for (auto it = expanded_.begin(); it != expanded_.end();) it = it->second ? std::next(it) : expanded_.erase(it);
}

void SyncPresenter::toggleExpanded(size_t visibleRow) {
    if (visibleRow >= visibleRowRefs_.size()) return;
    const auto& ref = visibleRowRefs_[visibleRow];
    if (!ref.allIdx) return;
    if (ref.folder) {
        const bool more = ref.relPath.empty();
        const auto side = listedSide(allItems_[*ref.allIdx]);
        DirChild* dir   = side && !more ? findFolder(side->children, *ref.folder) : nullptr;
        if (dir && !dir->children.empty()) {
            dir->closed = !dir->closed;
            rebuildVisibleRows();
        } else {
            loadFolder(*ref.allIdx, std::string(*ref.folder));
        }
        return;
    }
    if (ref.isSubItem) return;
    const auto& item = allItems_[*ref.allIdx];
    if (!isRenamedFolder(item)) return;
    expanded_[{item.pairIndex, item.path}] = !isExpanded(item);
    rebuildVisibleRows();
}

// The next page of a folder in an item. An empty path is the item itself.
void SyncPresenter::loadFolder(size_t allIdx, const std::string& folder) {
    // Excluding an item renumbers the others, so not before the engine has answered
    if (state_ != BusyState::Idle || !hasCompared_ || pendingEdits_ || loadingFolder_ || !canListFolders_) return;
    auto& item      = allItems_[allIdx];
    const auto side = listedSide(item);
    if (!side) return;
    const DirChild* dir = folder.empty() ? nullptr : findFolder(side->children, folder);
    if (!folder.empty() && !dir) return;

    constexpr int kPage   = 1000;
    constexpr int kLimit  = 10000; // The engine takes no more
    const bool left       = item.root1 && side == &*item.root1;
    const int offset      = dir ? dir->loaded : side->loaded;
    const size_t listed   = dir ? dir->children.size() : side->children.size();
    const int limit       = offset ? kPage : static_cast<int>(std::min<size_t>(listed + kPage, kLimit));
    const uint64_t key    = itemLookupKey(item.pairIndex, item.index);
    const auto generation = reviewGeneration_;
    loadingFolder_        = true;

    auto failed = [this, generation](const std::string& code, const std::string& msg) {
        if (generation != reviewGeneration_) return;
        loadingFolder_ = false;
        if (code != "unknown_method") {
            view_.showError("Folder contents unavailable", msg);
            return;
        }
        canListFolders_ = false;
        rebuildVisibleRows();
        view_.setStatusText("This version of the sync engine can't list the rest of a folder.");
    };
    auto list = [this, generation, key, left, folder, offset, limit, failed, index = item.index]() {
        if (generation != reviewGeneration_) return;
        engine_.listFolder(index, left, folder, offset, limit,
            [this, generation, key, left, folder, offset](FolderPage page) {
                if (generation != reviewGeneration_) return;
                loadingFolder_ = false;
                const auto it  = itemIndexMap_.find(key);
                if (it == itemIndexMap_.end()) return;
                auto& item = allItems_[it->second];
                auto& root = left ? item.root1 : item.root2;
                if (!root) return;
                if (folder.empty()) {
                    addPage(*root, offset, std::move(page));
                } else if (DirChild* dir = findFolder(root->children, folder)) {
                    addPage(*dir, offset, std::move(page));
                }
                root->childrenTruncated = 0; // The item count says it better
                item.listedOnRequest    = true;
                rebuildAll();
            },
            failed);
    };
    if (validPairs().size() == 1 && activeEnginePair_ == item.pairIndex) list();
    else engine_.selectSession(item.pairIndex, list, failed); // Sync selects each pair by itself
}

void SyncPresenter::rebuildVisibleRows() {
    // ListView::setItemCount clears the selection, even for a same-size sort.
    if (!selectedVisibleRows_.empty()) {
        selectedVisibleRows_.clear();
        updateCapabilities();
    }
    std::string query = filters_.searchText;
    std::transform(query.begin(), query.end(), query.begin(), lowerAscii);
    visibleToAll_.clear();
    visibleRowRefs_.clear();
    stats_.hiddenActions = stats_.activeItems;
    stats_.hiddenDeletes = stats_.countDeletes;

    for (size_t i = 0; i < allItems_.size(); ++i) {
        const auto& item = allItems_[i];

        // A nested overview entry may belong to one indivisible folder action.
        const auto& folder = filters_.folderFilter;
        if (!matchesFolderFilter(item, folder) &&
            !(isDirItem(item) && folder.size() > item.path.size() &&
              folder.compare(0, item.path.size(), item.path) == 0 && folder[item.path.size()] == '/')) continue;

        // Text search filter (matches item path or any expanded child filename)
        if (!query.empty()) {
            bool match = containsInsensitive(item.path, query);
            for (const auto* side : {&item.root1, &item.root2})
                match = match || (*side && containsInsensitive((*side)->movedPath, query));
            if (!match && item.root1 && searchMatchesChildren(item.root1->children, query)) match = true;
            if (!match && item.root2 && searchMatchesChildren(item.root2->children, query)) match = true;
            for (const auto& change : item.changes) match = match || changeMatches(change, query);
            if (!match) continue;
        }

        // Bottom view filter toggles
        bool catShown = true;
        if (item.kind == "problem") {
            catShown = filters_.showExcluded || filters_.showConflicts;
        } else if (item.isConflict && !item.forced) {
            catShown = filters_.showConflicts;
        } else if (item.isConflict && item.forced) {
            catShown = filters_.showExcluded;
        } else if (item.isDeletion) {
            catShown = filters_.showDeletes;
        } else if (item.direction == "left_to_right") {
            catShown = filters_.showLeftToRight;
        } else if (item.direction == "right_to_left") {
            catShown = filters_.showRightToLeft;
        }
        if (!item.isDeletion && filters_.showDeletes && deletesSomething(item)) catShown = true;
        if (!catShown) continue;

        if (!itemIsExcluded(item)) {
            --stats_.hiddenActions;
            if (deletesSomething(item)) --stats_.hiddenDeletes;
        }
        visibleToAll_.push_back(i);
    }

    const bool groupedPathMode = (sortPane_ != 1 && sortColumn_ == 0);

    auto cmp = [this](size_t a, size_t b) {
        const auto& ia = allItems_[a];
        const auto& ib = allItems_[b];
        int diff       = 0;
        if (sortPane_ == 1) {
            diff = ia.direction.compare(ib.direction);
        } else {
            const bool isRight = (sortPane_ == 2);
            const auto& sideA  = isRight ? ia.root2 : ia.root1;
            const auto& sideB  = isRight ? ib.root2 : ib.root1;
            switch (sortColumn_) {
            case 0: {
                // FreeFileSync-style path ordering: root loose files first, then folders alphabetically
                std::string_view da, na, db, nb;
                splitRelPathView(ia.path, da, na);
                splitRelPathView(ib.path, db, nb);
                const bool dirA      = isDirItem(ia);
                const bool dirB      = isDirItem(ib);
                const bool rootFileA = da.empty() && !dirA;
                const bool rootFileB = db.empty() && !dirB;
                if (rootFileA != rootFileB) {
                    diff = rootFileA ? -1 : 1;
                } else {
                    std::string_view grpA = dirA ? std::string_view(ia.path) : da;
                    std::string_view grpB = dirB ? std::string_view(ib.path) : db;
                    diff                  = grpA.compare(grpB);
                    if (diff == 0) diff = na.compare(nb);
                }
                break;
            }
            case 1: {
                int64_t sa = sideA ? sideA->sizeBytes : -1;
                int64_t sb = sideB ? sideB->sizeBytes : -1;
                diff       = (sa < sb) ? -1 : (sa > sb ? 1 : 0);
                break;
            }
            case 2: {
                double ta = sideA ? sideA->mtime : 0.0;
                double tb = sideB ? sideB->mtime : 0.0;
                diff      = (ta < tb) ? -1 : (ta > tb ? 1 : 0);
                break;
            }
            default: diff = ia.path.compare(ib.path); break;
            }
        }
        if (diff == 0) diff = ia.pairIndex - ib.pairIndex;
        if (diff == 0) diff = ia.index - ib.index;
        return sortAscending_ ? (diff < 0) : (diff > 0);
    };
    // Filtered subsequences often already have the requested path order.
    // Pair and engine indices break ties, so reversing is also unambiguous.
    if (!std::is_sorted(visibleToAll_.begin(), visibleToAll_.end(), cmp)) {
        if (std::is_sorted(visibleToAll_.rbegin(), visibleToAll_.rend(), cmp))
            std::reverse(visibleToAll_.begin(), visibleToAll_.end());
        else
            std::stable_sort(visibleToAll_.begin(), visibleToAll_.end(), cmp);
    }

    firstVisibleRow_.assign(allItems_.size(), std::nullopt);
    visibleRowRefs_.reserve(visibleToAll_.size());
    ReviewRows rows(visibleToAll_.size(), [this](size_t vis) {
        const auto& ref = visibleRowRefs_[vis];
        return makeDualPaneRow(allItems_[*ref.allIdx], ref.indentDepth);
    });

    // Update synthetic folder headers' checked state in O(N * depth) instead of O(G * N).
    std::unordered_set<std::string_view> checkedFolders;
    if (groupedPathMode) for (size_t idx : visibleToAll_) {
        const auto& item = allItems_[idx];
        if (itemIsExcluded(item)) continue;
        std::string_view p(item.path);
        if (isDirItem(item)) checkedFolders.insert(p);
        while (true) {
            auto slash = p.rfind('/');
            if (slash == std::string_view::npos) break;
            p = p.substr(0, slash);
            if (!checkedFolders.insert(p).second) break;
        }
    }

    std::string activeSyntheticFolder;

    // A change of the folder's own properties leaves its contents alone
    auto canList = [this](const ReconItem& item) { return hasCompared_ && canListFolders_ && !propertiesOnly(item); };

    // The last row of a folder that isn't listed completely. Opening it lists more.
    auto appendMissing = [&](size_t allIdx, const ReconItem& item, std::optional<std::string> folder, int count,
                             const char* kind, bool onLeft, bool onRight, int depth) {
        if (count <= 0) return;
        DualPaneRow more;
        more.engineIndex  = item.index;
        more.pairIndex    = item.pairIndex;
        more.indentDepth  = depth;
        more.isSubItem    = true;
        more.checkable    = false;
        more.dimmed       = true;
        more.insideRename = isRenamedFolder(item);
        const std::string number = formatCount(count);
        const std::string plural = count == 1 ? "" : "s";
        const std::string text   = std::string_view(kind) == "unlisted" ? number + " item" + plural + ", not listed"
                                 : std::string_view(kind) == "changes"  ? "... " + number + " more change" + plural
                                                                        : "... " + number + " more item" + plural;
        if (onLeft) {
            more.leftExists = true;
            more.leftName   = text;
        }
        if (onRight) {
            more.rightExists = true;
            more.rightName   = text;
        }
        VisibleRowRef ref{allIdx, {}, {}, depth, true};
        if (folder && canList(item)) {
            more.expandable = true;
            more.tooltip    = "Open this row to list more of the folder.";
            ref.folder      = std::move(folder);
        }
        rows.append(std::move(more));
        visibleRowRefs_.push_back(std::move(ref));
    };

    // Search selects whole actions. A matching child must not conceal its
    // siblings, which are copied or deleted with the same folder.
    auto emitDirChildren = [&](auto& self, size_t parentAllIdx, const ReconItem& parent,
                               const std::vector<DirChild>& kids, const std::string& parentRelPath, bool onLeft,
                               bool onRight, int depth) -> void {
        for (const auto& child : kids) {
            std::string childPath = parentRelPath.empty() ? child.name : (parentRelPath + "/" + child.name);
            auto row = makeSubItemRow(parent, child, childPath, onLeft, onRight, depth);
            VisibleRowRef ref{parentAllIdx, {}, childPath, depth, true};
            if (child.type != "dir") {
                rows.append(std::move(row));
                visibleRowRefs_.push_back(std::move(ref));
                continue;
            }
            const std::string inside = childPath.substr(parent.path.empty() ? 0 : parent.path.size() + 1);
            const int missing = missingHere(child);
            const bool listed = !child.children.empty();
            const bool open   = listed && (!child.closed || !query.empty());
            if (child.loaded || (!listed && missing && canList(parent))) {
                row.expandable = true;
                row.expanded   = open;
                ref.folder     = inside;
            }
            if (!open && child.itemCount > 1)
                row.folderNote = formatCount(child.itemCount - 1) + (child.itemCount == 2 ? " item" : " items") +
                                 (row.folderNote.empty() ? "" : ", " + row.folderNote);
            rows.append(std::move(row));
            visibleRowRefs_.push_back(std::move(ref));
            if (!open) continue;
            self(self, parentAllIdx, parent, child.children, childPath, onLeft, onRight, depth + 1);
            appendMissing(parentAllIdx, parent, inside, missing, "", onLeft, onRight, depth + 1);
        }
    };

    for (size_t idx : visibleToAll_) {
        const auto& item = allItems_[idx];
        std::string_view dir, name;
        splitRelPathView(item.path, dir, name);

        int baseIndent = 0;
        if (groupedPathMode && !isDirItem(item) && !dir.empty()) {
            if (dir != activeSyntheticFolder) {
                activeSyntheticFolder = dir;
                DualPaneRow grp;
                grp.engineIndex      = -1;
                grp.pairIndex        = item.pairIndex;
                grp.indentDepth      = 0;
                grp.isFolderHeader   = true;
                grp.isSyntheticGroup = true;
                grp.relPath          = dir;
                grp.leftName         = dir;
                grp.rightName        = dir;
                grp.leftType         = "dir";
                grp.rightType        = "dir";
                grp.leftExists       = true;
                grp.rightExists      = true;
                grp.checkable        = true;
                grp.checked          = checkedFolders.count(dir) > 0;
                grp.action           = SyncActionIcon::None;
                grp.tooltip          = activeSyntheticFolder + "  (folder group — click checkbox to toggle all items inside)";
                rows.append(std::move(grp));
                visibleRowRefs_.push_back(VisibleRowRef{std::nullopt, activeSyntheticFolder, activeSyntheticFolder});
            }
            baseIndent = 1;
        } else if (isDirItem(item)) {
            activeSyntheticFolder = item.path;
        }

        firstVisibleRow_[idx] = rows.size();
        rows.appendDeferred();
        visibleRowRefs_.push_back(VisibleRowRef{idx, {}, {}, baseIndent, false});

        // Expand recursive children for directory ReconItems (new or deleted folders)
        if (isDirItem(item) && isExpanded(item)) {
            bool onLeft  = item.root1 && item.root1->type == "dir";
            bool onRight = item.root2 && item.root2->type == "dir";
            for (const auto& change : item.changes) {
                rows.append(makeChangeRow(item, change, baseIndent + 1));
                visibleRowRefs_.push_back(VisibleRowRef{idx, {}, rows[rows.size() - 1].relPath, baseIndent + 1, true});
            }
            // The rest of the folder only matters if something in it was looked for
            const bool changesOnly = !item.changes.empty() && (isRename(item) || itemIsExcluded(item)) &&
                (query.empty() || containsInsensitive(item.path, query) || containsInsensitive(newPathOf(item), query) ||
                 std::any_of(item.changes.begin(), item.changes.end(),
                             [&](const auto& change) { return changeMatches(change, query); }));
            if (changesOnly) {
                appendMissing(idx, item, std::nullopt, item.changesTruncated, "changes", onLeft, onRight, baseIndent + 1);
            } else if (const auto side = listedSide(item)) {
                emitDirChildren(emitDirChildren, idx, item, side->children, item.path, onLeft, onRight, baseIndent + 1);
                appendMissing(idx, item, std::string(), missingHere(item, *side),
                              side->children.empty() ? "unlisted" : "", onLeft, onRight, baseIndent + 1);
            }
        }
    }

    // Optionally append unchanged/equal files when the Equal (=) filter is enabled
    if (filters_.showEqual && !equalItems_.empty()) {
        std::string activeEqFolder;
        for (const auto& eq : equalItems_) {
            // Apply overview folder filter
            if (!filters_.folderFilter.empty()) {
                if (filters_.folderFilter == "::files") {
                    if (eq.path.find('/') != std::string::npos) continue;
                } else {
                    const std::string& f = filters_.folderFilter;
                    if (eq.path != f && !(eq.path.size() > f.size() && eq.path.compare(0, f.size(), f) == 0 &&
                                          eq.path[f.size()] == '/')) {
                        continue;
                    }
                }
            }
            if (!query.empty() && !containsInsensitive(eq.path, query)) continue;

            std::string dir, name;
            splitRelPath(eq.path, dir, name);
            int indent = 0;
            if (groupedPathMode && !dir.empty()) {
                if (dir != activeEqFolder) {
                    activeEqFolder = dir;
                    DualPaneRow grp;
                    grp.engineIndex      = -1;
                    grp.pairIndex        = eq.pairIndex;
                    grp.indentDepth      = 0;
                    grp.isFolderHeader   = true;
                    grp.isSyntheticGroup = true;
                    grp.isEqual          = true;
                    grp.relPath          = dir;
                    grp.leftName         = dir;
                    grp.rightName        = dir;
                    grp.leftType         = "dir";
                    grp.rightType        = "dir";
                    grp.leftExists       = true;
                    grp.rightExists      = true;
                    grp.checkable        = false;
                    grp.dimmed           = true;
                    grp.reason           = CompareReason::Equal;
                    grp.action           = SyncActionIcon::None;
                    grp.tooltip          = activeEqFolder + "  (matching folder)";
                    rows.append(std::move(grp));
                    visibleRowRefs_.push_back(VisibleRowRef{std::nullopt, {}, dir});
                }
                indent = 1;
            }

            DualPaneRow eqRow;
            eqRow.engineIndex = -1;
            eqRow.pairIndex   = eq.pairIndex;
            eqRow.indentDepth = indent;
            eqRow.isEqual     = true;
            eqRow.relPath     = eq.path;
            eqRow.leftExists  = true;
            eqRow.rightExists = true;
            eqRow.leftName    = name;
            eqRow.rightName   = name;
            eqRow.leftType    = eq.type;
            eqRow.rightType   = eq.type;
            std::string sz    = (eq.type == "file") ? formatBytes(eq.sizeBytes) : "<LINK>";
            std::string dt    = formatTimestamp(eq.mtime);
            eqRow.leftSize    = sz;
            eqRow.rightSize   = sz;
            eqRow.leftDate    = dt;
            eqRow.rightDate   = dt;
            eqRow.checkable   = false;
            eqRow.checked     = false;
            eqRow.dimmed      = true;
            eqRow.reason      = CompareReason::Equal;
            eqRow.action      = SyncActionIcon::None;
            eqRow.actionText  = "=";
            eqRow.statusText  = "Equal";
            eqRow.tooltip     = eq.path + "\nIdentical on both sides (unchanged)";
            rows.append(std::move(eqRow));
            visibleRowRefs_.push_back(VisibleRowRef{std::nullopt, {}, eq.path});
        }
    }

    stats_.visibleRows = static_cast<int>(rows.size());
    view_.setRows(std::move(rows));
}

void SyncPresenter::splitRelPath(const std::string& fullPath, std::string& dirOut, std::string& nameOut) {
    size_t slash = fullPath.rfind('/');
    if (slash == std::string::npos) {
        dirOut.clear();
        nameOut = fullPath;
    } else {
        dirOut  = fullPath.substr(0, slash);
        nameOut = fullPath.substr(slash + 1);
    }
}

CompareReason SyncPresenter::compareReasonFor(const ReconItem& item) {
    if (item.kind == "problem") return CompareReason::Error;
    if (item.isConflict && !item.forced) return CompareReason::Conflict;
    const auto moved = [](const std::optional<ReplicaState>& s) {
        return s && (s->status == "moved_out" || s->status == "moved_in");
    };
    if (moved(item.root1)) return CompareReason::RenamedLeft;
    if (moved(item.root2)) return CompareReason::RenamedRight;
    const bool hasL = item.root1 && item.root1->type != "absent";
    const bool hasR = item.root2 && item.root2->type != "absent";
    if (!hasL && hasR) {
        if (item.root1 && item.root1->status == "deleted") return CompareReason::DeletedLeft;
        return CompareReason::RightOnly;
    }
    if (hasL && !hasR) {
        if (item.root2 && item.root2->status == "deleted") return CompareReason::DeletedRight;
        return CompareReason::LeftOnly;
    }
    if (hasL && hasR) {
        if (item.root1->status == "modified" || item.root1->status == "props_changed") return CompareReason::ModifiedLeft;
        if (item.root2->status == "modified" || item.root2->status == "props_changed") return CompareReason::ModifiedRight;
    }
    return CompareReason::Unknown;
}

const char* SyncPresenter::compareReasonText(CompareReason reason) {
    switch (reason) {
    case CompareReason::Equal:         return "Identical on both sides";
    case CompareReason::LeftOnly:      return "Only on Left (new)";
    case CompareReason::RightOnly:     return "Only on Right (new)";
    case CompareReason::DeletedLeft:   return "Deleted on Left since last sync";
    case CompareReason::DeletedRight:  return "Deleted on Right since last sync";
    case CompareReason::RenamedLeft:   return "Renamed or moved on Left";
    case CompareReason::RenamedRight:  return "Renamed or moved on Right";
    case CompareReason::ModifiedLeft:  return "Modified on Left";
    case CompareReason::ModifiedRight: return "Modified on Right";
    case CompareReason::Conflict:      return "Modified on both sides (conflict)";
    case CompareReason::Error:         return "Error scanning path";
    case CompareReason::Unknown:
    default:                           return "Difference detected";
    }
}

SyncActionIcon SyncPresenter::actionIconFor(const ReconItem& item) {
    if (item.kind == "problem") return SyncActionIcon::Error;
    if (item.isConflict) return item.forced ? SyncActionIcon::Excluded : SyncActionIcon::Conflict;
    if (item.direction == "merge") return SyncActionIcon::Merge;
    if (item.direction == "left_to_right") {
        if (item.isDeletion) return SyncActionIcon::DeleteRight;
        if (isRename(item)) return SyncActionIcon::RenameRight;
        if (item.root2 && item.root2->type != "absent") return SyncActionIcon::UpdateRight;
        return SyncActionIcon::CopyRight;
    }
    if (item.direction == "right_to_left") {
        if (item.isDeletion) return SyncActionIcon::DeleteLeft;
        if (isRename(item)) return SyncActionIcon::RenameLeft;
        if (item.root1 && item.root1->type != "absent") return SyncActionIcon::UpdateLeft;
        return SyncActionIcon::CopyLeft;
    }
    return SyncActionIcon::Excluded;
}

std::string SyncPresenter::actionTextFor(const ReconItem& item) {
    switch (actionIconFor(item)) {
    case SyncActionIcon::CopyRight:   return "->";
    case SyncActionIcon::UpdateRight: return "=>";
    case SyncActionIcon::RenameRight: return "r->";
    case SyncActionIcon::DeleteRight: return "x->";
    case SyncActionIcon::CopyLeft:    return "<-";
    case SyncActionIcon::UpdateLeft:  return "<=";
    case SyncActionIcon::RenameLeft:  return "<-r";
    case SyncActionIcon::DeleteLeft:  return "<-x";
    case SyncActionIcon::Merge:       return "<->";
    case SyncActionIcon::Conflict:    return "?";
    case SyncActionIcon::Error:       return "!";
    case SyncActionIcon::Excluded:
    default:                          return "=";
    }
}

std::string SyncPresenter::statusTextFor(const ReconItem& item) {
    if (item.syncStatus == "ok") return "Done";
    if (item.syncStatus == "partial") return "Partial";
    if (item.syncStatus == "failed") return "Failed";
    if (item.syncStatus == "not_done") return "Not done";
    if (item.kind == "problem") return "Error";
    if (item.isConflict) return item.forced ? "Excluded" : "Conflict";
    if (item.isDeletion) return "Delete";
    if (isRename(item)) return "Rename";
    return "Sync";
}

DualPaneRow SyncPresenter::makeDualPaneRow(const ReconItem& item, int indentDepth) const {
    DualPaneRow row;
    row.engineIndex    = item.index;
    row.pairIndex      = item.pairIndex;
    row.indentDepth    = indentDepth;
    row.isFolderHeader = isDirItem(item);
    row.relPath        = item.path;
    row.reason         = compareReasonFor(item);

    std::string dir, name;
    splitRelPath(item.path, dir, name);
    const std::string displayName = row.isFolderHeader ? item.path : name;
    if (pairs_.size() > 1) {
        std::string prefix = "[#" + std::to_string(item.pairIndex + 1) + "]";
        dir                = dir.empty() ? prefix : (prefix + " " + dir);
    }

    auto fillSide = [&](const std::optional<ReplicaState>& rs, std::string& outDir, std::string& outName,
                        std::string& outType, std::string& outSize, std::string& outDate, bool& exists,
                        RowVisualKind& tint, bool isLeft) {
        if (!rs || rs->type == "absent") {
            exists = false;
            outDir.clear();
            outName.clear();
            outType.clear();
            outSize.clear();
            outDate.clear();
            tint = RowVisualKind::Normal;
            return;
        }
        exists  = true;
        outDir  = dir;
        outType = rs->type;
        outName = displayName;
        if (const std::string path = pathOn(rs, item.path); path != item.path) {
            (isLeft ? row.leftPath : row.rightPath) = path;
            splitRelPath(path, outDir, outName);
            if (row.isFolderHeader) outName = path;
            if (pairs_.size() > 1) {
                const std::string prefix = "[#" + std::to_string(item.pairIndex + 1) + "]";
                outDir                   = outDir.empty() ? prefix : (prefix + " " + outDir);
            }
        }
        if (rs->type == "file") {
            outSize = formatBytes(rs->sizeBytes);
        } else if (rs->type == "dir") {
            // FreeFileSync leaves Size empty on folder headers when subfiles are listed underneath
            outSize = rs->children.empty() ? "<DIR>" : "";
        } else {
            outSize = "<LINK>";
        }
        outDate = (rs->type == "dir" && !rs->children.empty()) ? "" : formatTimestamp(rs->mtime);

        if (item.syncStatus == "failed" || !rs->errors.empty()) {
            tint = RowVisualKind::Error;
        } else if (item.isConflict && !item.forced) {
            tint = RowVisualKind::Conflict;
        } else if (isRename(item) || ((item.renamesToRight || item.renamesToLeft) && itemIsExcluded(item))) {
            tint = RowVisualKind::Rename;
        } else if (item.isDeletion && ((isLeft && item.direction == "right_to_left") ||
                                       (!isLeft && item.direction == "left_to_right"))) {
            tint = RowVisualKind::Delete;
        } else if (rs->status == "created" || rs->status == "modified" || rs->status == "moved_out" ||
                   rs->status == "moved_in") {
            tint = isLeft ? RowVisualKind::LeftToRight : RowVisualKind::RightToLeft;
        } else {
            tint = RowVisualKind::Normal;
        }
    };

    fillSide(item.root1, row.leftRelDir, row.leftName, row.leftType, row.leftSize, row.leftDate, row.leftExists,
             row.leftTint, true);
    fillSide(item.root2, row.rightRelDir, row.rightName, row.rightType, row.rightSize, row.rightDate, row.rightExists,
             row.rightTint, false);

    if (item.kind == "problem") {
        row.leftExists  = true;
        row.leftRelDir  = dir;
        row.leftName    = name;
        row.leftType    = "file";
        row.leftTint    = RowVisualKind::Error;
        row.rightTint   = RowVisualKind::Error;
        row.checkable   = false;
        row.checked     = false;
    } else {
        row.checkable = true;
        row.checked   = !itemIsExcluded(item);
    }

    if (isRenamedFolder(item)) {
        row.expandable = true;
        row.expanded   = isExpanded(item);
        const auto& side = item.root1 && !item.root1->children.empty() ? *item.root1 : *item.root2;
        int dirs = 0, files = 0;
        int64_t bytes = 0;
        countDirChildrenRecursive(side.children, dirs, files, bytes);
        const bool all  = unlistedCount(item, side) == 0;
        const int count = all ? files : side.itemCount - 1;
        row.folderNote  = formatCount(count) + (all ? " file" : " item") + (count == 1 ? "" : "s");
        if (const auto changes = static_cast<int>(item.changes.size()) + item.changesTruncated)
            row.folderNote += ", " + formatCount(changes) + (changes == 1 ? " change" : " changes");
        if (row.leftExists) {
            row.leftSize = formatBytes(side.sizeBytes);
            row.leftDate = formatTimestamp(item.root1->mtime);
        }
        if (row.rightExists) {
            row.rightSize = formatBytes(side.sizeBytes);
            row.rightDate = formatTimestamp(item.root2->mtime);
        }
    }

    row.forced     = item.forced;
    row.action     = actionIconFor(item);
    row.actionText = actionTextFor(item);
    row.statusText = statusTextFor(item);
    row.dimmed     = (item.syncStatus == "ok");

    std::ostringstream tip;
    tip << item.path << "\n" << compareReasonText(row.reason);
    const auto explain = [&tip](const char* label, const std::string& message) {
        const auto text = explainError(ErrorStage::Item, "", message);
        tip << "\n" << label << ": " << text.title << "\n" << text.next << "\n" << text.detail;
    };
    for (const auto* side : {&item.root1, &item.root2}) {
        if (!*side || (*side)->movedPath.empty()) continue;
        const bool out = (*side)->status == "moved_out";
        tip << "\n" << (out ? item.path : (*side)->movedPath) << "  →  " << (out ? (*side)->movedPath : item.path);
    }
    if (isRename(item) && item.changes.empty()) tip << "\nRenamed on the other side. Nothing is copied.";
    else if (isRename(item)) tip << "\nRenamed on the other side. Then only the changes inside are synchronized.";
    if (row.action != SyncActionIcon::Conflict && row.action != SyncActionIcon::Excluded) {
        const auto& old = item.direction == "right_to_left" ? item.discardsLeft : item.discardsRight;
        if (old.bin) tip << "\nWhat it deletes or replaces goes to the Recycle Bin.";
        if (old.folder) tip << "\nThe Recycle Bin can't take what it deletes or replaces. It is kept in "
                            << settings_.recycleFolder << ".";
        if (old.permanent) tip << "\nThe Recycle Bin can't take what it deletes or replaces. It is deleted permanently.";
    }
    if (!item.problem.empty()) explain("Error", item.problem);
    if (!item.conflictReason.empty()) tip << "\nConflict: " << item.conflictReason;
    if (!item.syncError.empty()) explain("Sync failed", item.syncError);
    auto describeSide = [&](const char* side, const std::optional<ReplicaState>& rs) {
        if (!rs) return;
        const bool moved = rs->status == "moved_out" || rs->status == "moved_in";
        tip << "\n" << side << ": " << (moved ? "renamed or moved" : rs->status);
        if (rs->type == "absent") return;
        tip << " — modified on " << formatTimestamp(rs->mtime) << ", " << formatBytes(rs->sizeBytes);
        if (!rs->attributes.empty()) tip << ", " << rs->attributes;
    };
    describeSide("Left", item.root1);
    describeSide("Right", item.root2);
    row.tooltip = tip.str();
    return row;
}

DualPaneRow SyncPresenter::makeChangeRow(const ReconItem& folder, const FolderChange& change, int indentDepth) const {
    DualPaneRow row;
    row.engineIndex    = folder.index;
    row.pairIndex      = folder.pairIndex;
    row.indentDepth    = indentDepth;
    row.isFolderHeader = change.type == "dir";
    row.isSubItem      = true;
    row.checkable      = false; // It goes with the folder
    row.forced         = folder.forced;
    row.dimmed         = folder.syncStatus == "ok" || itemIsExcluded(folder);

    const bool left      = changedOnLeft(folder); // The side with the new state
    const bool moved     = change.status == "moved_out";
    const auto& newName  = moved ? change.movedPath : change.path;
    const auto& oldName  = change.oldPath.empty() ? change.path : change.oldPath;
    row.relPath          = newPathOf(folder) + "/" + newName;
    (left ? row.rightPath : row.leftPath) = folder.path + "/" + oldName;

    row.action = itemIsExcluded(folder) ? SyncActionIcon::None : changeActionFor(folder, change);
    const bool deletes = row.action == SyncActionIcon::DeleteLeft || row.action == SyncActionIcon::DeleteRight;
    if (change.status == "created") row.reason = left ? CompareReason::LeftOnly : CompareReason::RightOnly;
    else if (change.status == "deleted") row.reason = left ? CompareReason::DeletedLeft : CompareReason::DeletedRight;
    else if (moved) row.reason = left ? CompareReason::RenamedLeft : CompareReason::RenamedRight;
    else row.reason = left ? CompareReason::ModifiedLeft : CompareReason::ModifiedRight;
    if (folder.syncStatus.empty()) {
        if (!itemIsExcluded(folder))
            row.statusText = deletes ? "Delete" : moved ? "Rename" : "Sync";
    } else if (folder.syncStatus != "failed") { // Otherwise only the engine's message says which
        row.statusText = statusTextFor(folder);
    }

    const auto fill = [&](bool onLeft, const std::string& name, int64_t bytes, double mtime, RowVisualKind tint) {
        const bool dir   = change.type == "dir";
        std::string size = change.type == "symlink" ? "<LINK>" : formatBytes(bytes);
        std::string date = formatTimestamp(mtime);
        (onLeft ? row.leftExists : row.rightExists) = true;
        (onLeft ? row.leftName : row.rightName)     = name;
        (onLeft ? row.leftType : row.rightType)     = change.type;
        (onLeft ? row.leftSize : row.rightSize)     = std::move(size);
        (onLeft ? row.leftDate : row.rightDate)     = dir ? "" : std::move(date);
        (onLeft ? row.leftTint : row.rightTint)     = tint;
    };
    const bool toRight = folder.direction == "left_to_right";
    const auto tintOn  = [&](bool onLeft, bool isNew) {
        if (row.dimmed) return RowVisualKind::Normal;
        if (deletes) return onLeft != toRight ? RowVisualKind::Delete : RowVisualKind::Normal;
        if (moved) return RowVisualKind::Rename;
        if (!isNew && change.status != "deleted") return RowVisualKind::Normal;
        return onLeft ? RowVisualKind::LeftToRight : RowVisualKind::RightToLeft;
    };
    if (change.status != "deleted") fill(left, newName, change.sizeBytes, change.mtime, tintOn(left, true));
    if (change.status == "deleted") fill(!left, oldName, change.sizeBytes, change.mtime, tintOn(!left, false));
    else if (change.status != "created") fill(!left, oldName, change.oldSizeBytes, change.oldMtime, tintOn(!left, false));

    if (row.isFolderHeader && change.itemCount > 1)
        row.folderNote = formatCount(change.itemCount - 1) + (change.itemCount == 2 ? " item" : " items");
    row.tooltip = row.relPath + "\n" + compareReasonText(row.reason) + "\nPart of the renamed folder '" +
                  newPathOf(folder) + "'. It is synchronized after the rename.";
    return row;
}

DualPaneRow SyncPresenter::makeSubItemRow(const ReconItem& parent, const DirChild& child,
                                          const std::string& fullRelPath, bool onLeft, bool onRight,
                                          int indentDepth) const {
    DualPaneRow row;
    row.engineIndex    = parent.index;
    row.pairIndex      = parent.pairIndex;
    row.indentDepth    = indentDepth;
    row.isFolderHeader = (child.type == "dir");
    row.isSubItem      = true;
    row.relPath        = fullRelPath;
    if (fullRelPath.size() > parent.path.size()) {
        const auto below = fullRelPath.substr(parent.path.size());
        if (pathOn(parent.root1, parent.path) != parent.path) row.leftPath = pathOn(parent.root1, parent.path) + below;
        if (pathOn(parent.root2, parent.path) != parent.path) row.rightPath = pathOn(parent.root2, parent.path) + below;
    }
    row.reason         = compareReasonFor(parent);
    row.checkable      = true;
    row.checked        = !itemIsExcluded(parent);
    row.forced         = parent.forced;
    row.action         = actionIconFor(parent);
    row.actionText     = actionTextFor(parent);
    row.statusText     = statusTextFor(parent);
    row.dimmed         = (parent.syncStatus == "ok");
    // Unless the folder is to be copied instead, nothing happens to its contents
    row.insideRename   = isRenamedFolder(parent) && (isRename(parent) || itemIsExcluded(parent));
    if (row.insideRename) {
        row.dimmed = true;
        row.reason = CompareReason::Unknown;
        row.action = SyncActionIcon::None;
        row.actionText.clear();
        row.statusText.clear();
    }

    std::string sz   = (child.type == "file") ? formatBytes(child.sizeBytes) : (child.type == "dir" ? "" : "<LINK>");
    std::string date = (child.type == "dir") ? "" : formatTimestamp(child.mtime);

    RowVisualKind sideTint = RowVisualKind::Normal;
    if (row.insideRename) sideTint = RowVisualKind::Normal;
    else if (parent.syncStatus == "failed") sideTint = RowVisualKind::Error;
    else if (parent.isConflict && !parent.forced) sideTint = RowVisualKind::Conflict;
    else if (parent.isDeletion) sideTint = RowVisualKind::Delete;
    else sideTint = onLeft ? RowVisualKind::LeftToRight : RowVisualKind::RightToLeft;

    if (onLeft) {
        row.leftExists = true;
        row.leftName   = child.name;
        row.leftType   = child.type;
        row.leftSize   = sz;
        row.leftDate   = date;
        row.leftTint   = sideTint;
    }
    if (onRight) {
        row.rightExists = true;
        row.rightName   = child.name;
        row.rightType   = child.type;
        row.rightSize   = sz;
        row.rightDate   = date;
        row.rightTint   = sideTint;
    }

    // What the deletion would lose of the work on this side
    if (parent.isDeletion && !child.status.empty()) row.folderNote = child.status == "created" ? "new" : "changed";

    std::ostringstream tip;
    tip << fullRelPath << "\nPart of folder '" << parent.path << "' (" << compareReasonText(compareReasonFor(parent)) << ")";
    if (row.insideRename && parent.changes.empty()) tip << "\nNothing inside this folder changed.";
    if (child.type == "file") tip << "\nSize: " << sz;
    row.tooltip = tip.str();
    return row;
}

std::string SyncPresenter::formatSummaryBanner() const {
    std::ostringstream oss;
    if (stats_.activeItems) {
        const int permanent = stats_.toLeft.discards.permanent + stats_.toRight.discards.permanent;
        if (permanent)
            oss << permanent << (permanent == 1 ? " old version" : " old versions")
                << " can't go to the Recycle Bin and will be deleted permanently. To keep "
                << (permanent == 1 ? "it" : "them") << ", choose a folder in the settings (F8).";
        else
            oss << "Review the arrows before synchronizing. Uncheck an action to skip it.";
    } else if (stats_.countConflicts) {
        oss << "Choose a direction for each conflict or leave it unchecked.";
    } else {
        oss << "No actions selected.";
    }
    if (stats_.merges) oss << "   Merges: " << stats_.merges;
    if (stats_.countConflicts) oss << "   Unresolved conflicts: " << stats_.countConflicts;
    if (stats_.countExcluded) oss << "   Skipped: " << stats_.countExcluded;
    if (stats_.errors) oss << " (including " << stats_.errors << (stats_.errors == 1 ? " error)" : " errors)");
    return oss.str();
}

void SyncPresenter::updateCapabilities() {
    UiCapabilities caps;
    const bool ready     = (state_ == BusyState::Idle && !restartingEngine_);
    caps.reviewing       = hasCompared_;
    caps.busy            = !ready;
    caps.canCompare      = (ready && !validPairs().empty());
    caps.canSync         = (ready && hasCompared_ && !pendingEdits_ && !countingExcluded_ && stats_.activeItems > 0);
    caps.canAbort        = caps.busy;
    caps.canActOnItems   = (ready && hasCompared_ && !selectedVisibleRows_.empty());
    caps.canDiff         = (ready && hasCompared_ && selectedVisibleRows_.size() == 1);
    caps.canSaveConfig   = (ready && !validPairs().empty());
    caps.canDeleteConfig = (ready && !activeConfig_.empty());
    caps.unsaved         = hasUnsavedChanges();
    view_.setCapabilities(caps);
    updateTitle();
}

} // namespace unison
