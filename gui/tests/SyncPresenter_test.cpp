#include "SyncPresenter.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "FakeSyncView.h"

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

using namespace unison;

class FakeEngineClient : public IEngineClient {
public:
    bool running = false;
    std::vector<ProfileInfo> profiles;
    ScanResult nextScan;
    DiffResult nextDiff;
    SyncResult nextSync;

    int listCalls  = 0;
    int scanCalls  = 0;
    int syncCalls  = 0;
    int abortCalls = 0;
    int saveCalls  = 0;
    int startCalls = 0;
    int stopCalls  = 0;
    int lastPromptId        = -1;
    bool lastPromptAccepted = false;
    std::string lastDirRequested;
    std::vector<int> lastDirIndices;

    bool deferScan = false;
    std::function<void(ScanResult)> pendingScanOk;
    bool deferDirection = false;
    bool returnAllItems = false;
    std::function<void(DirectionResult)> pendingDirection;
    bool deferSync = false;
    std::function<void(SyncResult)> pendingSyncOk;
    ErrorFn pendingSyncError;
    std::string lastIgnoredPath;
    std::string lastIgnoredMode;
    std::vector<std::string> lastOpenPrefs;
    std::string resolvedRight;
    ScanFilterParams lastScanFilter;

    bool start(std::string&) override {
        ++startCalls;
        running = true;
        return true;
    }
    void stop() override {
        ++stopCalls;
        running = false;
    }
    bool isRunning() const override { return running; }

    void emitReady() {
        if (onReady) onReady(EngineReadyInfo{1, "2.54.0-fork", "C:/tmp/unison"});
    }

    void listProfiles(std::function<void(std::vector<ProfileInfo>)> onOk, ErrorFn) override {
        ++listCalls;
        if (onOk) onOk(profiles);
    }

    void createProfile(const std::string& name, const std::string& root1, const std::string& root2,
                       const std::string& label, std::function<void(ProfileInfo)> onOk, ErrorFn) override {
        ProfileInfo p;
        p.name  = name;
        p.label = label;
        p.roots = {root1, root2};
        p.pairs = {{root1, root2}};
        profiles.push_back(p);
        if (onOk) onOk(p);
    }

    bool failSave = false;
    void saveProfile(const ProfileInfo& prof, bool replace, std::function<void(ProfileInfo)> onOk,
                     ErrorFn onErr) override {
        if (!replace && std::any_of(profiles.begin(), profiles.end(),
                                    [&](const ProfileInfo& p) { return p.name == prof.name; })) {
            onErr("profile_exists", "Profile already exists: " + prof.name);
            return;
        }
        ++saveCalls;
        if (failSave) {
            onErr("io", "disk full");
            return;
        }
        bool replaced = false;
        for (auto& existing : profiles) {
            if (existing.name == prof.name) {
                existing = prof;
                replaced = true;
                break;
            }
        }
        if (!replaced) profiles.push_back(prof);
        if (onOk) onOk(prof);
    }

    void deleteProfile(const std::string& name, std::function<void()> onOk, ErrorFn) override {
        for (auto it = profiles.begin(); it != profiles.end(); ++it) {
            if (it->name == name) {
                profiles.erase(it);
                break;
            }
        }
        if (onOk) onOk();
    }

    void openProfile(const std::string& name, std::function<void(OpenProfileResult)> onOk, ErrorFn) override {
        if (onOk) onOk(OpenProfileResult{name, "C:/a", "C:/b", "a", "b", false});
    }

    void openRoots(const std::string& r1, const std::string& r2, const std::vector<std::string>& prefs,
                   std::function<void(OpenProfileResult)> onOk, ErrorFn, int, bool) override {
        lastOpenPrefs = prefs;
        if (onOk) onOk(OpenProfileResult{"", r1, resolvedRight.empty() ? r2 : resolvedRight, "left", "right", false});
    }

    void selectSession(int session, std::function<void()> onOk, ErrorFn) override {
        sessions.push_back(session);
        onOk();
    }
    void closeProfile(std::function<void()> onOk, ErrorFn) override {
        if (onOk) onOk();
    }

    void scan(std::function<void(ScanResult)> onOk, ErrorFn, const ScanFilterParams& flt = {}) override {
        ++scanCalls;
        lastScanFilter = flt;
        if (deferScan) {
            pendingScanOk = std::move(onOk);
            return;
        }
        if (onOk) onOk(nextScan);
    }

    void setDirection(const std::vector<int>& indices, const std::string& direction,
                      std::function<void(DirectionResult)> onOk, ErrorFn) override {
        lastDirIndices   = indices;
        lastDirRequested = direction;
        if (deferDirection) {
            pendingDirection = std::move(onOk);
            return;
        }
        std::vector<ReconItem> edited;
        for (int idx : indices) {
            if (idx >= 0 && static_cast<size_t>(idx) < nextScan.items.size()) {
                auto& item = nextScan.items[idx];
                if (direction == "revert") {
                    item.direction  = item.defaultDirection;
                    item.isConflict = (item.defaultDirection == "conflict");
                    item.forced     = false;
                } else if (direction == "skip") {
                    item.direction  = "conflict";
                    item.isConflict = true;
                    item.forced     = true;
                } else {
                    item.direction  = direction;
                    item.isConflict = false;
                    item.forced     = (direction != item.defaultDirection);
                    const auto& source = direction == "left_to_right" ? item.root1 : item.root2;
                    item.isDeletion    = source && source->type == "absent";
                }
                edited.push_back(item);
            }
        }
        // Earlier engines return every item
        if (onOk) onOk(DirectionResult{static_cast<int>(indices.size()),
                                       returnAllItems ? nextScan.items : edited, nextScan.summary});
    }

    void ignoreItem(int index, const std::string&, std::function<void(IgnoreResult)> onOk, ErrorFn) override {
        std::vector<ReconItem> rem;
        int n = 0;
        for (auto it : nextScan.items) {
            if (it.index == index) continue;
            it.index = n++;
            rem.push_back(std::move(it));
        }
        nextScan.items = rem;
        if (onOk) onOk(IgnoreResult{"Path {ignored}", true, nextScan.items, nextScan.summary, {}, 0, 0});
    }

    void ignorePath(const std::string& relPath, const std::string& mode, std::function<void(IgnoreResult)> onOk,
                    ErrorFn) override {
        lastIgnoredPath = relPath;
        lastIgnoredMode = mode;
        std::string pat = (mode == "ext") ? "Name {,.}*{.ico}" : ("Path {" + relPath + "}");
        if (onOk) {
            onOk(IgnoreResult{pat, false, nextScan.items, nextScan.summary, nextScan.equalItems, nextScan.equalCount,
                              nextScan.equalBytes});
        }
    }

    // Folders by "index/path"
    std::map<std::string, std::vector<DirChild>> folders;
    struct ListCall {
        int index;
        bool left;
        std::string path;
        int offset, limit;
    };
    std::vector<ListCall> listCalled;
    std::string listError;
    std::function<void()> pendingList;
    bool deferList = false;
    std::vector<int> sessions;
    void listFolder(int index, bool left, const std::string& path, int offset, int limit,
                    std::function<void(FolderPage)> onOk, ErrorFn onErr) override {
        listCalled.push_back({index, left, path, offset, limit});
        auto reply = [this, index, path, offset, limit, onOk, onErr]() {
            if (!listError.empty()) {
                onErr(listError, "refused");
                return;
            }
            const auto& all = folders[std::to_string(index) + "/" + path];
            FolderPage page;
            page.total = static_cast<int>(all.size());
            for (size_t i = offset; i < all.size() && i < static_cast<size_t>(offset + limit); ++i)
                page.entries.push_back(all[i]);
            onOk(std::move(page));
        };
        if (deferList) pendingList = reply;
        else reply();
    }
    std::map<int, ExcludedCount> excluded; // By index. Without an entry, none
    std::string excludedError;
    std::vector<size_t> excludedCalled;
    bool deferExcluded = false;
    std::function<void()> pendingExcluded;
    void countExcluded(const std::vector<FolderRef>& refs, int, std::function<void(std::vector<ExcludedCount>)> onOk,
                       ErrorFn onErr) override {
        excludedCalled.push_back(refs.size());
        auto reply = [this, refs, onOk, onErr]() {
            if (!excludedError.empty()) {
                onErr(excludedError, "refused");
                return;
            }
            std::vector<ExcludedCount> counts;
            for (const auto& ref : refs)
                counts.push_back(excluded.count(ref.index) ? excluded[ref.index] : ExcludedCount{0, true});
            onOk(std::move(counts));
        };
        if (deferExcluded) pendingExcluded = reply;
        else reply();
    }
    void diffItem(int, std::function<void(DiffResult)> onOk, ErrorFn) override {
        if (onOk) onOk(nextDiff);
    }

    std::vector<bool> syncConfirmed;
    void sync(bool confirmed, std::function<void(SyncResult)> onOk, ErrorFn onErr) override {
        ++syncCalls;
        syncConfirmed.push_back(confirmed);
        if (deferSync) {
            pendingSyncError = std::move(onErr);
            pendingSyncOk = std::move(onOk);
            return;
        }
        if (onOk) onOk(nextSync);
    }

    void replyPrompt(int promptId, bool accept) override {
        lastPromptId       = promptId;
        lastPromptAccepted = accept;
    }

    int pauseCalls = 0, resumeCalls = 0;
    void pauseSync() override { ++pauseCalls; }
    void resumeSync() override { ++resumeCalls; }
    void abortSync() override { ++abortCalls; }
};

ReconItem makeItem(int idx, const std::string& path, const std::string& dir, bool conflict, bool del, int64_t size,
                   bool hasLeft, bool hasRight) {
    ReconItem ri;
    ri.index            = idx;
    ri.path             = path;
    ri.kind             = "different";
    ri.direction        = dir;
    ri.defaultDirection = dir;
    ri.isConflict       = conflict;
    ri.isDeletion       = del;
    ri.sizeBytes        = size;
    if (hasLeft) ri.root1 = ReplicaState{"file", "modified", "", size, 1, 1733700000.0, "props", {}, {}, 0};
    else ri.root1 = ReplicaState{"absent", "unchanged", "", 0, 0, 0.0, "", {}, {}, 0};
    if (hasRight) ri.root2 = ReplicaState{"file", "modified", "", size, 1, 1733700000.0, "props", {}, {}, 0};
    else ri.root2 = ReplicaState{"absent", "unchanged", "", 0, 0, 0.0, "", {}, {}, 0};
    if (conflict) ri.conflictReason = "both modified";
    return ri;
}

} // namespace

int main() {
    FakeEngineClient engine;
    FakeSyncView view;
    SyncPresenter presenter(engine, view);

    // 1. Startup loads saved configurations
    ProfileInfo saved;
    saved.name  = "work";
    saved.guiCompatible = true;
    saved.label = "Work Docs";
    saved.pairs = {{"C:/Left", "C:/Right"}};
    engine.profiles.push_back(saved);
    ProfileInfo restricted = saved;
    restricted.name = "restricted";
    restricted.guiCompatible = false;
    engine.profiles.push_back(restricted);

    std::string err;
    check("initialize succeeds", presenter.initialize(err));
    engine.emitReady();
    check("ready updated title", view.title == "veloUnison " VELOUNISON_VERSION);
    check("ready populated archive directory", view.archiveDir == "C:/tmp/unison");
    check("saved configurations listed", view.configs.size() == 2 && view.configs[0].name == "work");
    check("compare initially disabled with empty paths", !view.caps.canCompare);
    {
        FakeEngineClient startup;
        startup.profiles = engine.profiles;
        FakeSyncView startupView;
        SyncPresenter fromShortcut(startup, startupView, "work");
        startup.emitReady();
        check("startup profile compares after loading jobs",
              startupView.activeConfig == "work" && startup.scanCalls == 1);
    }
    view.onSelectConfig("restricted", true);
    check("CLI-only profile cannot be run as unrestricted roots",
          !view.caps.canCompare && engine.scanCalls == 0 && view.activeConfig.empty() &&
          view.lastError.find("command line") != std::string::npos);
    view.lastError.clear();

    {
        FakeEngineClient blankEngine;
        ProfileInfo empty;
        empty.name = "default";
        empty.guiCompatible = true;
        blankEngine.profiles = {saved, empty};
        FakeSyncView blankView;
        SyncPresenter blankPresenter(blankEngine, blankView);
        blankEngine.emitReady();
        blankView.onSelectConfig("work", false);
        blankView.onSelectConfig("default", true);
        check("blank default clears old paths and waits for a pair",
              blankView.activeConfig == "default" && blankView.lastError.empty() &&
              blankView.pairs == std::vector<FolderPair>{{"", ""}} &&
              blankView.settings.ignorePatterns == defaultIgnorePatterns() &&
              !blankView.caps.canCompare && !blankView.caps.canSaveConfig &&
              blankEngine.scanCalls == 0 && blankEngine.saveCalls == 0);
        blankView.onFolderPathChanged(0, false, "C:/Left");
        blankView.onFolderPathChanged(0, true, R"([Storage]\:\Right)");
        blankEngine.resolvedRight = "D:/Right";
        blankEngine.nextScan.items = {makeItem(0, "a", "left_to_right", false, false, 42, true, false)};
        blankView.onCompare();
        check("Explorer uses the drive resolved for review", blankView.resolvedPairs[0].right == "D:/Right");
        blankView.onIgnoreItem(0, "path");
        check("exclusion leaves blank default untouched before explicit save", blankEngine.saveCalls == 0);
        blankView.onSaveConfig();
        check("explicit save configures default", blankEngine.saveCalls == 1 &&
              blankEngine.profiles[1].pairs[0].right == R"([Storage]\:\Right)" &&
              blankEngine.profiles[1].pairs == blankPresenter.folderPairs());
        blankView.onIgnoreItem(0, "path");
        check("saved default resumes normal auto-save", blankEngine.saveCalls == 2);
        blankEngine.profiles[1] = empty;
        blankEngine.profiles[1].guiCompatible = false;
        blankView.onRefreshConfigs();
        blankView.onSelectConfig("work", false);
        blankView.onSelectConfig("default", true);
        check("name and missing roots alone never bypass compatibility",
              !blankView.lastError.empty() && blankView.activeConfig == "work");
    }

    // 2. Selecting config populates folder pair & enables Compare
    view.onSelectConfig("work", false);
    check("selecting config populated folder pair",
          view.pairs.size() == 1 && view.pairs[0].left == "C:/Left" && view.pairs[0].right == "C:/Right");
    check("canCompare enabled", view.caps.canCompare);

    // 3. Compare populates grouped dual-pane rows, Overview folder hierarchy, and bottom view stats
    engine.nextScan.items = {
        makeItem(0, "docs/guide.md", "left_to_right", false, false, 1024, true, false),
        makeItem(1, "docs/conflict.txt", "conflict", true, false, 2048, true, true),
        makeItem(2, "images/logo.png", "right_to_left", false, false, 4096, false, true),
    };
    view.onCompare();
    check("compare ran scan", engine.scanCalls == 1);
    // 2 synthetic folder header rows ("docs", "images") + 3 file rows = 5 rows
    check("5 grouped dual-pane rows populated (2 folder headers + 3 files)", view.rows.size() == 5);
    check("row 0 is 'docs' folder header", view.rows[0].isFolderHeader && view.rows[0].leftName == "docs");
    check("conflict row unchecked with Conflict icon",
          view.rows[1].leftName == "conflict.txt" && view.rows[1].indentDepth == 1 && !view.rows[1].checked &&
              view.rows[1].action == SyncActionIcon::Conflict);
    check("left-only file absent on right pane",
          view.rows[2].leftName == "guide.md" && !view.rows[2].rightExists && view.rows[2].checked);
    check("overview tree built root + images + docs sorted by size desc",
          view.overview.itemCount == 3 && view.overview.children.size() == 2 &&
              view.overview.children[0].name == "images" && view.overview.children[1].name == "docs");
    check("view stats counted 1 L->R, 1 R->L, 1 conflict",
          view.stats.countLeftToRight == 1 && view.stats.countRightToLeft == 1 && view.stats.countConflicts == 1);

    // 4. Overview folder selection scopes dual-pane rows
    view.onOverviewFolderSelected("docs");
    check("selecting 'docs' in Overview filtered to 3 rows (header + 2 files)", view.rows.size() == 3);
    check("overview hides one action without changing the plan",
          view.stats.hiddenActions == 1 && view.stats.toLeft.added == 1 && view.stats.toRight.added == 1 &&
          view.stats.bytesToLeft == 4096 && view.stats.bytesToRight == 1024 && view.stats.totalBytes == 5120);
    view.onOverviewFolderSelected("");
    check("selecting root in Overview restored 5 rows", view.rows.size() == 5);

    // 5. Bottom view filter toggles
    auto f = view.filters;
    f.showLeftToRight = false;
    view.onFiltersChanged(f);
    check("disabling Left->Right filter hid guide.md", view.rows.size() == 4);
    f.showLeftToRight = true;
    view.onFiltersChanged(f);
    check("re-enabling Left->Right filter restored 5 rows", view.rows.size() == 5);

    // 6. Central column checkbox toggle (exclude then restore) & arrow cycle
    view.onToggleItemCheck(2); // guide.md (L->R) -> exclude
    check("unchecking guide.md sent skip", engine.lastDirRequested == "skip");
    check("guide.md now unchecked/excluded", !view.rows[2].checked && view.rows[2].action == SyncActionIcon::Excluded);
    check("skipped work removed from plan", view.stats.countExcluded == 1 && !view.stats.toRight.added &&
          view.stats.totalBytes == 4096);
    view.onToggleItemCheck(2); // restore previous L->R
    check("re-checking guide.md restored left_to_right", engine.lastDirRequested == "left_to_right" && view.rows[2].checked);

    engine.returnAllItems = true;
    view.onToggleItemCheck(2);
    check("an earlier engine's whole list is merged too", !view.rows[2].checked && view.rows.size() == 5 &&
          view.stats.countExcluded == 1);
    view.onToggleItemCheck(2);
    engine.returnAllItems = false;

    view.onCycleItemDirection(1); // conflict.txt -> left_to_right
    check("cycling conflict arrow set left_to_right", engine.lastDirRequested == "left_to_right");

    // 6b. Expanding a new directory ReconItem shows folder header + indented subfiles + Overview entry
    ReconItem dirItem;
    dirItem.index            = 0;
    dirItem.path             = "subfolder";
    dirItem.kind             = "different";
    dirItem.direction        = "left_to_right";
    dirItem.defaultDirection = "left_to_right";
    dirItem.sizeBytes        = 6748;
    dirItem.fileType         = "dir";
    ReplicaState dirL{"dir", "created", "", 6748, 3, 1733700000.0, "dir", {}, {}, 0};
    dirL.children.push_back(DirChild{"lightning.ico", "file", 2462, 1, 1733700000.0, {}});
    dirL.children.push_back(DirChild{"tom_32.ico", "file", 4286, 1, 1733700000.0, {}});
    dirItem.root1 = std::move(dirL);
    dirItem.root2 = ReplicaState{"absent", "unchanged", "", 0, 0, 0.0, "", {}, {}, 0};
    ReconItem rootFile = makeItem(1, "bee1.png", "right_to_left", false, false, 10000, false, true);
    engine.nextScan.items = {dirItem, rootFile};
    view.onCompare();
    check("new dir expanded to root file + folder header + 2 subfiles (4 rows)", view.rows.size() == 4);
    check("root file listed first before folder", view.rows[0].rightName == "bee1.png" && !view.rows[0].isFolderHeader);
    check("folder header followed by indented subfiles",
          view.rows[1].isFolderHeader && view.rows[1].leftName == "subfolder" && view.rows[2].isSubItem &&
              view.rows[2].indentDepth == 1 && view.rows[2].leftName == "lightning.ico");
    check("Overview includes Files bucket and top-level subfolder",
          view.overview.children.size() == 2 && view.overview.children[0].isFilesGroup &&
              view.overview.children[1].name == "subfolder" && view.overview.children[1].itemCount == 3);
    view.onOverviewFolderSelected("::files");
    check("selecting Files in Overview shows only root file", view.rows.size() == 1);
    check("folder copy counts once regardless of children", view.stats.hiddenActions == 1 &&
          view.stats.activeItems == 2 && view.stats.toRight.added == 1);
    view.onOverviewFolderSelected("");
    f = view.filters;
    f.searchText = "lightning";
    view.onFiltersChanged(f);
    check("matching child reveals the whole folder action", view.stats.hiddenActions == 1 && view.rows.size() == 3);
    view.onFiltersChanged({});

    // Folders that the engine lists only in part, with the numbers it sends
    {
        FakeSyncView v;
        FakeEngineClient e;
        SyncPresenter p(e, v);
        e.emitReady();
        v.onFolderPathChanged(0, false, "C:/L");
        v.onFolderPathChanged(0, true, "C:/R");
        const DirChild file{"f.txt", "file", 1, 1, 1733700000.0, {}};
        auto folder = [&](int index, const char* path, int itemCount, size_t listed, int truncated) {
            ReconItem item;
            item.index            = index;
            item.path             = path;
            item.kind             = "different";
            item.direction        = "left_to_right";
            item.defaultDirection = "left_to_right";
            item.isDeletion       = true;
            item.root1 = ReplicaState{"absent", "deleted", "", 0, 0, 0.0, "", {}, {}, 0};
            item.root2 = ReplicaState{"dir", "unchanged", "", itemCount - 1, itemCount, 1733700000.0, "", {},
                                      std::vector<DirChild>(listed, file), truncated};
            return item;
        };
        auto compare = [&](ReconItem item) {
            e.nextScan.items = {std::move(item)};
            v.onCompare();
        };
        auto last = [&]() { return v.rows.size() ? v.rows[v.rows.size() - 1].rightName : std::string(); };

        compare(folder(0, "a", 6001, 4999, 1001));
        check("a long folder counts what is not listed", v.rows.size() == 5001 && last() == "... 1,001 more items");
        check("Overview counts all of it",
              v.overview.itemCount == 6001 && v.overview.totalBytes == 6000 && v.stats.rightFiles == 6000 &&
                  v.stats.rightBytes == 6000);

        compare(folder(0, "b", 304, 0, 3));
        check("skipped subfolders count with their contents",
              v.rows.size() == 2 && last() == "303 items, not listed" && v.overview.itemCount == 304);

        auto edited = folder(0, "c", 51, 1, 0);
        edited.root2->status = "modified";
        compare(edited);
        check("a changed folder counts its unchanged contents",
              v.rows.size() == 3 && last() == "... 49 more items" && v.overview.itemCount == 51 &&
                  v.stats.rightFiles == 50);

        compare(folder(0, "d", 3, 1, 0));
        check("one more item", last() == "... 1 more item");
        compare(folder(0, "d", 2, 0, 0));
        check("one item, not listed", last() == "1 item, not listed");
        compare(folder(0, "d", 3, 2, 0));
        check("a complete folder has no such row", v.rows.size() == 3 && last() == "f.txt");
        compare(folder(0, "d", 1, 0, 0));
        check("nor does an empty one", v.rows.size() == 1);

        auto properties = folder(0, "e", 500, 0, 0);
        properties.isDeletion = false;
        properties.root1 = properties.root2;
        properties.root1->status = "props_changed";
        compare(properties);
        check("a change of the folder's own properties lists nothing else", v.rows.size() == 1);

        auto renamed = folder(0, "g", 304, 0, 3);
        renamed.isDeletion = false;
        renamed.root1 = renamed.root2;
        renamed.root1->status    = "moved_out";
        renamed.root1->movedPath = "h";
        renamed.root1->children = renamed.root2->children = {file};
        renamed.root1->childrenTruncated = renamed.root2->childrenTruncated = 2;
        renamed.renamesToRight = renamed.renamesToLeft = true;
        compare(renamed);
        check("a renamed folder's note counts everything", v.rows.size() == 1 && v.rows[0].folderNote == "303 items");
        v.onToggleExpanded(0);
        check("and so does its last row", v.rows.size() == 3 && last() == "... 302 more items");
    }

    // Listing the rest of a folder
    {
        FakeSyncView v;
        FakeEngineClient e;
        SyncPresenter p(e, v);
        e.emitReady();
        v.onFolderPathChanged(0, false, "C:/L");
        v.onFolderPathChanged(0, true, "C:/R");
        auto file = [](const std::string& name) { return DirChild{name, "file", 1, 1, 0.0, {}}; };
        auto dir = [](const std::string& name, int count) { return DirChild{name, "dir", count - 1, count, 0.0, {}}; };
        auto files = [&](int from, int to) {
            std::vector<DirChild> l;
            for (int i = from; i < to; ++i) l.push_back(file("f" + std::to_string(i)));
            return l;
        };
        auto deleted = [&](int index, const std::string& path, int count, std::vector<DirChild> listed) {
            auto item = makeItem(index, path, "left_to_right", false, true, 0, false, true);
            item.root1->status = "deleted";
            item.root2 = ReplicaState{"dir", "unchanged", "", count - 1, count, 0.0, "", {}, std::move(listed), 0};
            return item;
        };
        auto name = [&](size_t row) { return row < v.rows.size() ? v.rows[row].rightName : std::string("none"); };
        auto lastRow = [&]() { return v.rows.size() - 1; };

        // Two pages. The first asks for at least what is there already.
        e.nextScan.items    = {deleted(0, "x/a", 2501, files(0, 700))};
        e.folders["0/"]     = files(0, 2500);
        v.onCompare();
        check("the last row opens", v.rows.size() == 702 && name(701) == "... 1,800 more items" && v.rows[701].expandable);
        v.onToggleExpanded(701);
        check("the first page replaces the sample", e.listCalled.size() == 1 && e.listCalled[0].offset == 0 &&
              e.listCalled[0].limit == 1700 && !e.listCalled[0].left && e.listCalled[0].path.empty() &&
              v.rows.size() == 1702 && name(1701) == "... 800 more items" && name(1700) == "f1699");
        check("the totals stay", v.overview.itemCount == 2501 && v.stats.rightFiles == 2500 && v.stats.activeItems == 1);
        v.onToggleExpanded(lastRow());
        check("the next page completes it", e.listCalled[1].offset == 1700 && v.rows.size() == 2501 && name(2500) == "f2499");
        v.onSetDirection({0}, "right_to_left");
        check("a new direction keeps the listing", v.rows.size() == 2501 && v.rows[0].action == SyncActionIcon::CopyLeft);
        v.onCompare();
        check("a new comparison starts over", v.rows.size() == 702);

        // Folders below: nothing listed, listed in part, changed there
        auto part = dir("part", 11);
        part.children = files(0, 4);
        e.listCalled.clear();
        e.nextScan.items      = {deleted(0, "b", 324, {part})};
        auto edited = file("edited"), added = file("added");
        edited.status = "modified";
        added.status  = "created";
        e.folders["0/"]       = {dir("part", 11), dir("sub", 301), added, edited, file("z")};
        e.folders["0/part"]   = files(0, 10);
        e.folders["0/sub"]    = {dir("deep", 300)};
        e.folders["0/sub/deep"] = files(0, 299);
        e.folders["0/sub/deep"].resize(299);
        e.nextScan.items[0].root2->itemCount = 1 + 11 + 301 + 3;
        v.onCompare();
        check("each folder counts what it is missing", v.rows.size() == 8 && name(6) == "... 6 more items" &&
              v.rows[6].indentDepth == 2 && name(7) == "... 304 more items" && v.rows[7].indentDepth == 1);
        v.onToggleExpanded(7);
        check("listing one level keeps what is known below", v.rows.size() == 11 && name(2) == "f0" &&
              name(6) == "... 6 more items" && name(7) == "sub" && v.rows[7].expandable && !v.rows[7].expanded &&
              v.rows[7].folderNote == "300 items" && name(10) == "z");
        check("changes there are marked", v.rows[8].folderNote == "new" && v.rows[9].folderNote == "changed" &&
              v.rows[10].folderNote.empty());
        v.onToggleExpanded(6);
        check("the partial one is completed", e.listCalled.back().path == "part" && v.rows.size() == 16);
        const size_t sub = 12;
        check("which moves the next folder down", name(sub) == "sub");
        v.onToggleExpanded(sub);
        check("a subfolder opens", e.listCalled.back().path == "sub" && v.rows[sub].expanded && name(sub + 1) == "deep");
        v.onToggleExpanded(sub + 1);
        check("and the one inside it", e.listCalled.back().path == "sub/deep" && v.rows.size() == 16 + 1 + 299);
        check("the total still holds", v.overview.itemCount == 316 && v.stats.rightDirs + v.stats.rightFiles == 316);
        const size_t calls = e.listCalled.size();
        v.onToggleExpanded(sub);
        check("closing needs no request", v.rows.size() == 16 && !v.rows[sub].expanded && e.listCalled.size() == calls);
        auto search = v.filters;
        search.searchText = "f298";
        v.onFiltersChanged(search);
        check("search looks into closed folders", v.rows.size() == 16 + 1 + 299);
        v.onFiltersChanged({});
        v.onToggleExpanded(sub);
        check("opening again neither", v.rows.size() == 16 + 1 + 299 && e.listCalled.size() == calls);

        // One request at a time, and none that could reach another item
        e.nextScan.items = {deleted(0, "a", 101, {})};
        e.folders["0/"]  = files(0, 100);
        v.onCompare();
        e.listCalled.clear();
        e.deferList = true;
        v.onToggleExpanded(1);
        v.onToggleExpanded(1);
        check("one request at a time", e.listCalled.size() == 1);
        auto late = e.pendingList;
        v.onCompare();
        late();
        check("a late page is dropped", v.rows.size() == 2 && name(1) == "100 items, not listed");
        e.deferList = false;
        v.onToggleExpanded(1);
        check("and doesn't block the next", v.rows.size() == 101);

        v.onCompare();
        e.listCalled.clear();
        e.deferDirection = true;
        v.onSetDirection({0}, "right_to_left");
        v.onToggleExpanded(1);
        check("not while an edit is pending", e.listCalled.empty());
        e.deferDirection = false;

        // Something the engine can't count for us must not ask forever
        e.nextScan.items = {deleted(0, "a", 101, {})};
        e.folders["0/"].clear();
        v.onCompare();
        v.onToggleExpanded(1);
        check("an empty answer ends the listing", v.rows.size() == 1);

        // Failures
        e.folders["0/"] = files(0, 100);
        v.onCompare();
        e.listError = "transient";
        v.onToggleExpanded(1);
        check("a failure is shown and can be retried", v.lastError == "refused" && v.rows[1].expandable);
        e.listError = "unknown_method";
        v.onToggleExpanded(1);
        check("an earlier engine leaves the count", !v.rows[1].expandable && name(1) == "100 items, not listed" &&
              v.status.find("can't list") != std::string::npos);
    }
    {
        FakeSyncView v;
        FakeEngineClient e;
        SyncPresenter p(e, v);
        e.emitReady();
        v.onFolderPathChanged(0, false, "C:/L");
        v.onFolderPathChanged(0, true, "C:/R");
        v.onAddFolderPair();
        v.onFolderPathChanged(1, false, "C:/L2");
        v.onFolderPathChanged(1, true, "C:/R2");
        auto item = makeItem(0, "a", "left_to_right", false, false, 0, true, false);
        item.root1 = ReplicaState{"dir", "created", "", 2, 3, 0.0, "", {}, {}, 0};
        e.nextScan.items = {item};
        e.folders["0/"]  = {DirChild{"one", "file", 1, 1, 0.0, {}}, DirChild{"two", "file", 1, 1, 0.0, {}}};
        v.onCompare();
        check("one folder in each pair", v.rows.size() == 4 && v.rows[3].pairIndex == 1);
        e.sessions.clear();
        v.onToggleExpanded(3);
        check("the pair's own comparison is asked", e.sessions == std::vector<int>{1} && e.listCalled.back().left &&
              v.rows.size() == 5 && v.rows[4].leftName == "two" && v.rows[4].pairIndex == 1);
        v.onSync();
        check("Sync still starts with the first pair", e.sessions == std::vector<int>({1, 0, 1}) && e.syncCalls == 2);
    }

    // A sync that deletes a lot asks once before it starts
    {
        FakeSyncView v;
        FakeEngineClient e;
        SyncPresenter p(e, v);
        e.emitReady();
        v.onFolderPathChanged(0, false, "C:/L");
        v.onFolderPathChanged(0, true, "E:/Photos/");
        auto deletion = [&](int index, const std::string& path, int entries, bool right = true) {
            auto item = makeItem(index, path, right ? "left_to_right" : "right_to_left", false, true, 0, !right, right);
            auto& side = right ? item.root2 : item.root1;
            side->type      = entries > 1 ? "dir" : "file";
            side->status    = "unchanged";
            side->itemCount = entries;
            (right ? item.root1 : item.root2)->status = "deleted";
            (right ? item.discardsRight : item.discardsLeft).bin = 1;
            return item;
        };
        auto compare = [&](std::vector<ReconItem> items) {
            e.nextScan.items = std::move(items);
            v.onCompare();
            v.deletionTitle.clear();
            v.deletionMessage.clear();
            e.syncConfirmed.clear();
        };
        auto says = [&](const char* text) { return v.deletionMessage.find(text) != std::string::npos; };

        compare({deletion(0, "a", 99)});
        v.onSync();
        check("99 deletions don't ask", v.deletionTitle.empty() && e.syncConfirmed == std::vector<bool>{false});

        auto edited = deletion(1, "c/d", 51);
        edited.root2->status = "modified";
        auto copy = makeItem(2, "new.txt", "left_to_right", false, false, 10, true, false);
        compare({deletion(0, "a", 6001), edited, copy});
        v.onSync();
        check("many deletions ask before anything starts",
              v.deletionTitle == "Delete 6,052 files and folders?" && e.syncConfirmed.empty() && !p.isBusy());
        check("the question names folders and what becomes of them",
              says("E:\\Photos\\a  (6,001)\n") && says("E:\\Photos\\c\\d  (51, changed there)\n") && !says("new.txt") &&
                  !says("more") && says("They go to the Recycle Bin."));
        v.answerDeletions(DeletionChoice::Cancel);
        check("Cancel keeps the review", e.syncConfirmed.empty() && v.caps.canSync && v.stats.activeItems == 3);
        v.onSync();
        v.answerDeletions(DeletionChoice::Review);
        check("Review shows only the deletions", e.syncConfirmed.empty() && v.stats.hiddenActions == 1 &&
                                                     v.stats.hiddenDeletes == 0 && v.caps.canSync);
        v.onSync();
        v.answerDeletions(DeletionChoice::Delete);
        check("accepting syncs, and the engine needn't ask again", e.syncConfirmed == std::vector<bool>{true});
        v.onFiltersChanged({});

        // The answer to a question about an earlier comparison
        compare({deletion(0, "a", 200)});
        v.onSync();
        const auto late = v.answerDeletions;
        v.onCompare();
        late(DeletionChoice::Delete);
        check("a late answer doesn't sync another comparison", e.syncConfirmed.empty());

        // A skipped deletion doesn't count, a reversed copy does
        compare({deletion(0, "a", 200)});
        v.onSetDirection({0}, "skip");
        check("nothing left to sync", !v.caps.canSync && v.deletionTitle.empty());
        auto created = deletion(0, "b", 150);
        created.isDeletion = false;
        created.direction = created.defaultDirection = "right_to_left";
        created.root2->status = "created";
        compare({created});
        v.onSync();
        check("copying a folder doesn't ask", v.deletionTitle.empty() && e.syncConfirmed.size() == 1);
        compare({created});
        v.onSetDirection({0}, "left_to_right");
        v.onSync();
        check("turning the copy into a deletion does", v.deletionTitle == "Delete 150 files and folders?");

        // Many single files, on the left
        std::vector<ReconItem> files;
        for (int i = 0; i < 100; ++i) {
            files.push_back(deletion(i, "f" + std::to_string(i), 1, false));
            files.back().discardsLeft = {0, 0, i == 0 ? 0 : 1};
        }
        compare(files);
        v.onSync();
        check("files are counted beyond the first five", says("C:\\L\\f0\n") && says("C:\\L\\f4\n") && !says("f5") &&
                                                             says("and 95 more\n") && says("They are deleted permanently."));
        files[1].discardsLeft = {1, 0, 0};
        compare(files);
        v.onSync();
        check("mixed destinations are said to be so", says("Some of them are deleted permanently."));

        // Deletions inside a renamed folder
        auto renamed = makeItem(0, "Old", "left_to_right", false, false, 0, true, true);
        renamed.root1->type = renamed.root2->type = "dir";
        renamed.root1->status    = "moved_out";
        renamed.root1->movedPath = "New";
        renamed.root2->status    = "unchanged";
        renamed.renamesToRight   = true;
        FolderChange gone;
        gone.path      = "sub";
        gone.status    = "deleted";
        gone.type      = "dir";
        gone.itemCount = 120;
        renamed.changes            = {gone};
        renamed.discardsRight.bin = 1;
        compare({renamed});
        v.onSync();
        check("deletions in a renamed folder count", v.deletionTitle == "Delete 120 files and folders?" &&
                                                         says("(120 in the renamed folder)"));

        // Long paths keep whole characters
        std::string deep;
        for (int i = 0; i < 40; ++i) deep += "\xC3\xA9\xE6\x97\xA5";
        compare({deletion(0, deep + "/end", 200)});
        v.onSync();
        const auto line = v.deletionMessage.substr(0, v.deletionMessage.find("  ("));
        const auto cut  = line.find("...");
        check("a long path is shortened between characters",
              line.size() <= 90 && line.compare(line.size() - 4, 4, "\\end") == 0 && cut != std::string::npos &&
                  (static_cast<unsigned char>(line[cut + 3]) & 0xC0) != 0x80 && line.compare(0, 9, "E:\\Photos") == 0);

        // An emptied folder asks whatever the number
        e.nextScan.dangerousPaths = {""};
        compare({deletion(0, "a", 1)});
        v.onSync();
        check("an emptied folder asks", v.deletionTitle == "Delete 1 file or folder?" && says("was emptied since the last sync") &&
                                             says("It goes to the Recycle Bin."));
        v.answerDeletions(DeletionChoice::Delete);
        check("once", e.syncConfirmed == std::vector<bool>{true});
        e.nextScan.dangerousPaths.clear();
        compare({deletion(0, "a", 1)});
        v.onSync();
        check("the next comparison forgets it", v.deletionTitle.empty());

        // Files that the rules exclude count, although the review doesn't show them
        e.excluded[0] = {12, true};
        compare({deletion(0, "a", 90), deletion(1, "b", 5)});
        v.onSync();
        check("excluded files count", v.deletionTitle == "Delete 107 files and folders?" &&
              says("E:\\Photos\\a  (102, 12 excluded)\n") && says("E:\\Photos\\b  (5)\n") &&
              says("This includes 12 files and folders that the job's rules exclude."));
        e.excluded[0] = {12, false};
        compare({deletion(0, "a", 90)});
        v.onSync();
        check("a count cut short says so", v.deletionTitle == "Delete at least 102 files and folders?" && says("at least 12 files"));
        e.excluded[0] = {0, false};
        compare({deletion(0, "a", 200)});
        v.onSync();
        check("even with nothing found yet", v.deletionTitle == "Delete at least 200 files and folders?" &&
              says("couldn't all be counted"));
        compare({deletion(0, "a", 50)});
        v.onSync();
        check("but that alone doesn't ask", v.deletionTitle.empty() && e.syncConfirmed.size() == 1);
        e.excluded.clear();
        e.excludedCalled.clear();
        compare({deletion(0, "f", 1), deletion(1, "x", 5, false), makeItem(2, "n", "left_to_right", false, false, 1, true, false)});
        v.onSync();
        check("only folders are looked into", e.excludedCalled == std::vector<size_t>{1} && e.syncConfirmed.size() == 1);

        // While the engine is still looking
        e.deferExcluded = true;
        e.excluded[0]   = {300, true};
        compare({deletion(0, "a", 5)});
        v.onSync();
        const size_t looking = e.excludedCalled.size();
        v.onSync();
        check("Sync waits for the count", e.excludedCalled.size() == looking && !v.caps.canSync && e.syncConfirmed.empty() &&
              v.status.find("excluded files") != std::string::npos);
        e.pendingExcluded();
        check("then asks", v.deletionTitle == "Delete 305 files and folders?" && v.caps.canSync);
        compare({deletion(0, "a", 5)});
        v.onSync();
        v.onSetDirection({0}, "skip");
        e.pendingExcluded();
        check("a changed plan has to be confirmed again", v.deletionTitle.empty() && e.syncConfirmed.empty() &&
              v.status.find("plan has changed") != std::string::npos);
        compare({deletion(0, "a", 5)});
        v.onSync();
        const auto lateCount = e.pendingExcluded;
        v.onCompare();
        lateCount();
        check("a late count is dropped", v.deletionTitle.empty() && e.syncConfirmed.empty() && v.caps.canSync);
        e.deferExcluded = false;
        e.excluded.clear();

        e.excludedError = "transient";
        compare({deletion(0, "a", 200)});
        v.onSync();
        check("a failed count is not taken for none", says("couldn't all be counted"));

        // Two pairs, 60 each
        e.excludedError.clear();
        e.excluded[0] = {1, true};
        v.onAddFolderPair();
        v.onFolderPathChanged(1, false, "C:/L2");
        v.onFolderPathChanged(1, true, "//nas/share");
        compare({deletion(0, "a", 60)});
        v.onSync();
        check("pairs count together", v.deletionTitle == "Delete 122 files and folders?" &&
                                          says("E:\\Photos\\a  (61, 1 excluded)") &&
                                          says("\\\\nas\\share\\a  (61, 1 excluded)"));
        v.answerDeletions(DeletionChoice::Delete);
        check("one answer covers both", e.syncConfirmed == std::vector<bool>({true, true}));

        e.excludedError = "unknown_method";
        e.excludedCalled.clear();
        compare({deletion(0, "a", 60)});
        v.onSync();
        check("an earlier engine asks as before", v.deletionTitle == "Delete 120 files and folders?" && !says("exclude"));
        v.answerDeletions(DeletionChoice::Cancel);
        v.onSync();
        check("and isn't asked again", e.excludedCalled.size() == 1);
        e.excludedCalled.clear();

        auto settings = v.settings;
        settings.confirmBigDeletes = false;
        v.onSettingsChanged(settings);
        compare({deletion(0, "a", 6001)});
        v.onSync();
        check("turned off, nothing asks", v.deletionTitle.empty() && e.syncConfirmed == std::vector<bool>({true, true}));
    }

    // 6c. Equal items hidden by default, shown when showEqual toggled on; Swap pair swaps Left & Right
    engine.nextScan.equalItems = {EqualItem{0, "same.png", "file", 4096, 1733700000.0}};
    engine.nextScan.equalCount = 1;
    engine.nextScan.equalBytes = 4096;
    view.onCompare();
    check("equal item counted in stats while hidden by default",
          view.stats.countEqual == 1 && view.rows.size() == 4);
    auto feq      = view.filters;
    feq.showEqual = true;
    view.onFiltersChanged(feq);
    check("enabling showEqual appended matching file row",
          view.rows.size() == 5 && view.rows[4].isEqual && view.rows[4].leftName == "same.png");
    feq.showEqual = false;
    view.onFiltersChanged(feq);

    view.onSwapFolderPair(0);
    check("swapping clears obsolete data and disables sync", !view.stats.hasCompared && !view.caps.canSync &&
          !view.rows.size() && !view.stats.activeItems && !view.overview.itemCount);
    check("swapFolderPair exchanged Left and Right paths",
          view.pairs[0].left == "C:/Right" && view.pairs[0].right == "C:/Left");
    view.onSwapFolderPair(0);

    // 7. Add & remove extra folder pair + Save configuration
    view.onAddFolderPair();
    check("added second folder pair", view.pairs.size() == 2);
    view.onFolderPathChanged(1, false, "C:/ExtraL");
    view.onFolderPathChanged(1, true, "C:/ExtraR");
    view.onSaveConfig();
    check("saveConfig persisted multi-pair configuration",
          engine.saveCalls == 1 && engine.profiles[0].pairs.size() == 2);
    const int scansBeforePairs = engine.scanCalls;
    const int syncsBeforePairs = engine.syncCalls;
    view.onCompare();
    check("plan totals both pairs", view.stats.pairCount == 2 && view.stats.activeItems == 4 &&
          view.stats.bytesToRight == 13496 && view.stats.bytesToLeft == 20000 && !view.stats.hiddenActions);
    view.onSetDirection({0}, "left_to_right");
    check("reversing one copy previews a deletion on the right", view.stats.toRight.deleted == 1 &&
          view.stats.toLeft.added == 1 && view.stats.bytesToLeft == 10000 && view.stats.bytesToRight == 13496 &&
          view.stats.countLeftToRight == 2 && view.rows[0].action == SyncActionIcon::DeleteRight);
    f = view.filters;
    f.showDeletes = false;
    view.onFiltersChanged(f);
    check("hidden deletion included exactly once", view.stats.hiddenActions == 1 && view.stats.hiddenDeletes == 1);
    view.onFiltersChanged({});
    view.onSetDirection({0}, "revert");
    check("revert restores directional bytes and deletes", view.stats.bytesToLeft == 20000 &&
          !view.stats.countDeletes && !view.stats.hiddenActions);
    engine.deferSync = true;
    view.onSync();
    TransferProgress halfway{0, "docs/test", 0, 0, 1, 2, 8374, 16748, 50.0, 0, ""};
    engine.onTransferProgress(halfway);
    check("pair one contributes half its weight", view.status.find("25% overall") != std::string::npos &&
          view.status.find("Pair 1/2") != std::string::npos && view.progress == 0.25);
    auto finishFirst = std::move(engine.pendingSyncOk);
    SyncResult moved = engine.nextSync;
    moved.recycled     = 3;
    moved.keptInFolder = 1;
    finishFirst(moved);
    engine.onTransferProgress(halfway);
    check("pair two continues overall progress", view.status.find("75% overall") != std::string::npos &&
          view.status.find("Pair 2/2") != std::string::npos && view.progress == 0.75);
    engine.pendingSyncOk(moved);
    check("the report adds up what both pairs kept",
          view.report && view.report->recycled == 6 && view.report->keptInFolder == 2);
    check("two-pair Compare and Sync scan once per pair",
          engine.scanCalls == scansBeforePairs + 2 && engine.syncCalls == syncsBeforePairs + 2);
    view.onCompare();
    view.onSetDirection({0}, "left_to_right");
    view.onSync();
    engine.onTransferProgress(halfway);
    check("overall progress weights revised bytes and includes deletion work",
          view.progress == 3375.0 / 23500.0);
    view.onAbort();
    engine.pendingSyncOk(engine.nextSync);
    check("abort between pairs prevents starting the next one", engine.syncCalls == syncsBeforePairs + 3 &&
          !presenter.isBusy() && view.status.find("Sync cancelled") != std::string::npos);
    view.onRemoveFolderPair(1);
    check("removed second folder pair", view.pairs.size() == 1);

    // 8. Re-compare single pair, run Sync with progress, prompt, and Abort
    view.onCompare();
    engine.deferSync = true;
    view.onSync();
    check("during sync: busy & canAbort", presenter.isBusy() && view.caps.canAbort && !view.caps.canSync);
    engine.onItemDone(ItemDoneEvent{1, "bee1.png", "ok", ""});
    check("unseen row reads status at first display", view.rows[0].statusText == "Done");
    engine.onItemDone(ItemDoneEvent{1, "bee1.png", "failed", "locked"});
    check("displayed row refreshes in place", view.rows[0].statusText == "Failed" &&
          view.rows[0].tooltip.find("locked") != std::string::npos);
    check("tooltip describes both sides", view.rows[0].tooltip.find("\nLeft: ") != std::string::npos &&
          view.rows[0].tooltip.find("\nRight: ") != std::string::npos);
    engine.onItemDone(ItemDoneEvent{0, "subfolder", "ok", ""});
    check("completed folder refreshes children and preserves other statuses",
          view.rows[2].statusText == "Done" && view.rows[0].statusText == "Failed");
    engine.onTransferProgress(TransferProgress{0, "docs/guide.md", 512, 1024, 1, 2, 512, 5120, 50.0, 10000.0, "00:00:01"});
    check("progress bar updated to 50%", view.progressVisible && view.progress > 0.49 && view.progress < 0.51);
    check("sync shows the path, rate and ETA", view.status.find("docs/guide.md") != std::string::npos &&
          view.status.find("/s") != std::string::npos && view.status.find("ETA 00:00:01") != std::string::npos);
    const auto later = [] { return std::chrono::steady_clock::now() + std::chrono::seconds(7); };
    presenter.checkStall(later());
    check("quiet sync shows last reported file and preserves progress",
          view.status.find("Still waiting") != std::string::npos &&
          view.status.find("docs/guide.md") != std::string::npos && view.progress == 0.5);
    engine.onStatus("Saving synchronizer state");
    check("sync status clears wait message", view.status.find("Still waiting") == std::string::npos);
    engine.onPrompt(PromptEvent{9, "confirm_big_deletes", "", "Emptied", {""}});
    presenter.checkStall(later());
    check("time awaiting confirmation does not count as a stall", view.status.find("Still waiting") == std::string::npos);
    check("confirm prompt shown", view.lastPromptId == 9);
    view.onPromptReply(9, false);
    check("prompt reply forwarded", engine.lastPromptId == 9 && !engine.lastPromptAccepted);
    view.onAbort();
    engine.onTransferProgress(halfway);
    check("abort forwarded and remains visible", engine.abortCalls == 2 && view.status == "Aborting synchronization...");
    presenter.checkStall(later());
    check("slow sync cancellation explains wait", view.status.find("safe stopping point") != std::string::npos);
    SyncResult stopped{1, 0, {}, {}, 1, true, 1};
    stopped.recycled     = 2;
    stopped.keptInFolder = 1;
    engine.pendingSyncOk(stopped);
    check("a report names the program and engine", view.report &&
          view.report->toText().find("veloUnison " VELOUNISON_VERSION) != std::string::npos &&
          view.report->toText().find("engine 2.54.0-fork") != std::string::npos);
    check("a single pair reports what it kept, also when cancelled",
          view.report && view.report->recycled == 2 && view.report->keptInFolder == 1);
    check("sync ended cleanly", !presenter.isBusy() && !view.caps.reviewing && !view.progressVisible &&
          view.status.find("Sync cancelled") == 0 && view.report && view.report->pairs[0].completed == 1);
    const int shownForFailure = view.reportsShown;
    check("a failed item opens the report", view.report->pairs[0].failed == 1 && shownForFailure == 1 &&
          view.report->issues.size() == 1 && view.report->issues[0].entries[0].detail == "locked");
    view.onCompare();
    check("the report survives a comparison", view.report->pairs[0].failed == 1 && view.reportsShown == shownForFailure);
    view.onSync();
    engine.onItemDone(ItemDoneEvent{0, "subfolder", "ok", ""});
    engine.pendingSyncError("fatal", "Error in x:\nDisk full. Free space on the affected drive, keep the archives.");
    check("a stopped sync explains itself in the report only", view.report->failure &&
          view.report->failure->title == "The disk is full" && view.reportsShown == shownForFailure + 1 &&
          view.report->failure->effect.find("One change") == 0 && view.report->pairs[0].unknown == 1 &&
          !presenter.isBusy() && !view.caps.reviewing && view.rows.size() > 0);

    // 9. New configuration prompts Save As when saving unnamed config, and initializes default OS exclusions
    view.onNewConfig();
    if (view.caps.unsaved) view.answerUnsaved(UnsavedChoice::Discard);
    bool hasRecycleIgnore = std::find(presenter.settings().ignorePatterns.begin(),
                                      presenter.settings().ignorePatterns.end(),
                                      "Name $RECYCLE.BIN") != presenter.settings().ignorePatterns.end();
    bool hasSviIgnore     = std::find(presenter.settings().ignorePatterns.begin(),
                                      presenter.settings().ignorePatterns.end(),
                                      "Name System Volume Information") != presenter.settings().ignorePatterns.end();
    check("new config pre-populates default Windows system exclusions", hasRecycleIgnore && hasSviIgnore);
    view.onFolderPathChanged(0, false, "C:/NewL");
    view.onFolderPathChanged(0, true, "C:/NewR");
    view.onSaveConfig();
    check("saving unnamed config opened Save As dialog", view.askedSaveAs);

    // 10. Abort during Compare cancels cleanly without error dialog
    engine.deferScan = true;
    view.lastError.clear();
    view.onCompare();
    check("during compare: busy & canAbort enabled", presenter.isBusy() && view.caps.canAbort && !view.caps.canCompare);
    engine.onScanProgress({"scanning", "C:/NewL", "dir/a.txt", 1234});
    check("compare shows live work without a guessed percentage",
          view.status.find("1234 entries checked") != std::string::npos &&
          view.status.find("C:/NewL/dir/a.txt") != std::string::npos && !view.progressVisible);
    engine.onScanProgress({"reconciling", "", "", 2356});
    engine.onStatus("Reconciling changes");
    check("generic status preserves phase and count", view.status.find("Comparing changes") != std::string::npos &&
          view.status.find("2356 entries checked") != std::string::npos);
    engine.onScanProgress({"preparing", "", "", 2356});
    check("result preparation clears the old path", view.status.find("Preparing results") != std::string::npos &&
          view.status.find("dir/a.txt") == std::string::npos);
    int prevAborts = engine.abortCalls;
    view.onAbort();
    check("abort during compare forwarded to engine", engine.abortCalls == prevAborts + 1);
    engine.onScanProgress({"scanning", "", "delayed", 3000});
    engine.onStatus("Looking for changes");
    check("late progress leaves cancellation visible", view.status.rfind("Cancelling comparison...", 0) == 0);
    ScanResult abortedScan;
    abortedScan.aborted = true;
    engine.pendingScanOk(abortedScan);
    engine.deferScan = false;
    check("aborted compare returned cleanly to Idle with no error popup",
          !presenter.isBusy() && !view.caps.canAbort && view.lastError.empty() &&
              view.status == "Comparison cancelled.");

    // 11. Exclude via filter on an expanded directory sub-item uses exact child relPath & auto-saves active config
    view.onSelectConfig("work", false);
    if (view.caps.unsaved) view.answerUnsaved(UnsavedChoice::Discard);
    if (view.pairs.size() > 1) view.onRemoveFolderPair(1);
    check("parallel reads default to automatic", presenter.settings().parallelReads == ParallelReads::Automatic);
    auto mentionsParallel = [&] {
        return std::any_of(engine.lastOpenPrefs.begin(), engine.lastOpenPrefs.end(),
                           [](const std::string& p) { return p.rfind("parallelhash", 0) == 0; });
    };
    view.onCompare();
    check("automatic parallel reads leave the engine default", !mentionsParallel());
    auto serial = presenter.settings();
    serial.parallelReads = ParallelReads::Off;
    view.onSettingsChanged(serial);
    view.onCompare();
    check("Compare can disable parallel reads", std::find(engine.lastOpenPrefs.begin(), engine.lastOpenPrefs.end(),
          "parallelhash = false") != engine.lastOpenPrefs.end());
    view.onSaveConfig();
    int prevSaves = engine.saveCalls;
    size_t subRow = 0;
    for (size_t r = 0; r < view.rows.size(); ++r) {
        if (view.rows[r].isSubItem && view.rows[r].leftName == "lightning.ico") {
            subRow = r;
            break;
        }
    }
    view.onIgnoreItem(subRow, "ext");
    check("exclude via filter on sub-item sent exact child relPath",
          engine.lastIgnoredPath == "subfolder/lightning.ico" && engine.lastIgnoredMode == "ext");
    check("exclude via filter persisted to active saved config", engine.saveCalls == prevSaves + 1);
    check("auto-save preserves disabled parallel reads",
          engine.profiles[0].settings.parallelReads == ParallelReads::Off);
    // Result rows keep only an item index. Exclusions must still use the item's path.
    for (const char* want : {"bee1.png", "subfolder"}) {
        size_t row = view.rows.size();
        for (size_t r = 0; r < view.rows.size(); ++r)
            if (!view.rows[r].isSubItem && view.rows[r].relPath == want) row = r;
        engine.lastIgnoredPath.clear();
        if (row < view.rows.size()) view.onIgnoreItem(row, "path");
        check("exclude via filter on a result row sent its path", engine.lastIgnoredPath == want);
    }

    // 12. Friendly filter rule normalization + includePatterns (ignorenot) + size/time scan filters
    check("normalizeFilterRule converts *.tmp to Name *.tmp", normalizeFilterRule("*.tmp") == "Name *.tmp");
    check("normalizeFilterRule converts *\\thumbs.db to Name thumbs.db",
          normalizeFilterRule("*\\thumbs.db") == "Name thumbs.db");
    check("normalizeFilterRule converts \\build\\ to Path build", normalizeFilterRule("\\build\\") == "Path build");
    check("normalizeFilterRule preserves explicit Regex rule", normalizeFilterRule("Regex .*\\.bak") == "Regex .*\\.bak");

    SyncSettings filtSet        = presenter.settings();
    filtSet.includePatterns     = {"Name important.log"};
    filtSet.minSizeValue        = 4;
    filtSet.minSizeUnit         = SizeUnit::KB;
    filtSet.maxSizeValue        = 2;
    filtSet.maxSizeUnit         = SizeUnit::MB;
    filtSet.timeSpanKind        = TimeSpanKind::LastDays;
    filtSet.timeSpanDays        = 10;
    view.onSettingsChanged(filtSet);
    view.onCompare();
    bool sentIgnoreNot = std::find(engine.lastOpenPrefs.begin(), engine.lastOpenPrefs.end(),
                                   "ignorenot = Name important.log") != engine.lastOpenPrefs.end();
    check("includePatterns forwarded as ignorenot pref", sentIgnoreNot);
    check("size and time filters forwarded to engine scan",
          engine.lastScanFilter.minSizeBytes == 4096 && engine.lastScanFilter.maxSizeBytes == 2 * 1024 * 1024 &&
              engine.lastScanFilter.minMtime.has_value());

    auto sentPref = [&](const char* pref) {
        return std::find(engine.lastOpenPrefs.begin(), engine.lastOpenPrefs.end(), pref) != engine.lastOpenPrefs.end();
    };
    check("directory listings are trusted by default", !sentPref("openeachfile = true"));
    SyncSettings eachFile = presenter.settings();
    eachFile.openEachFile = true;
    view.onSettingsChanged(eachFile);
    view.onCompare();
    check("openEachFile forwarded as openeachfile pref", sentPref("openeachfile = true"));
    check("automatic comparison sends no method", !sentPref("matchbytime = true") && !sentPref("fastcheck = false"));
    eachFile.compareBy = CompareBy::TimeSize;
    eachFile.timeShift = "1, 4:30";
    view.onSettingsChanged(eachFile);
    view.onCompare();
    check("time and size forwarded with the time shift",
          sentPref("matchbytime = true") && !sentPref("fastcheck = false") && sentPref("timeshift = 1, 4:30"));
    eachFile.compareBy = CompareBy::Content;
    eachFile.timeShift.clear();
    view.onSettingsChanged(eachFile);
    view.onCompare();
    check("file content forwarded alone", sentPref("fastcheck = false") && !sentPref("matchbytime = true"));
    check("the Recycle Bin is used by default", sentPref("recyclebin = true"));
    eachFile.recycleFolder = "E:\\Old";
    view.onSettingsChanged(eachFile);
    view.onCompare();
    check("with the folder for the rest", sentPref("recyclefolder = E:\\Old"));
    eachFile.recycleBin = false;
    view.onSettingsChanged(eachFile);
    view.onCompare();
    check("off sends neither", !sentPref("recyclebin = true") && !sentPref("recyclefolder = E:\\Old"));
    eachFile.recycleBin = true;
    eachFile.recycleFolder.clear();
    check("renames are copied by default", !sentPref("moves-experimental = true"));
    eachFile.detectMoves = true;
    view.onSettingsChanged(eachFile);
    view.onCompare();
    check("detecting renames is forwarded", sentPref("moves-experimental = true"));
    eachFile.syncMode = SyncMode::UpdateLeft;
    view.onSettingsChanged(eachFile);
    view.onCompare();
    check("but not to a mode that never deletes", !sentPref("moves-experimental = true"));
    eachFile.syncMode    = SyncMode::TwoWay;
    eachFile.detectMoves = false;
    view.onSettingsChanged(eachFile);
    bool shifts = true;
    for (const char* good : {"", " ", "1", "24", "0:30", "1, 4:30", "24:00"}) shifts = shifts && isValidTimeShift(good);
    for (const char* bad : {"0", "25", "24:01", "1:60", "1:5", "-1", "1,", ",", "1;2", "x", "1:", ":30", "123"})
        shifts = shifts && !isValidTimeShift(bad);
    check("time shift syntax", shifts);

    auto metadata = makeItem(1, "date", "right_to_left", false, false, 0, true, true);
    metadata.root1->status = "unchanged";
    metadata.root2->status = "props_changed";
    ReconItem problem;
    problem.kind = "problem";
    problem.path = "blocked";
    problem.index = 3;
    engine.nextScan.items = {makeItem(0, "changed", "right_to_left", false, false, 42, true, true),
                             metadata, makeItem(2, "merge", "merge", false, false, 0, true, true), problem};
    view.onCompare();
    check("metadata, merges and errors distinct from replacements", view.stats.toLeft.replaced == 1 &&
          view.stats.toLeft.properties == 1 && view.stats.merges == 1 && view.stats.errors == 1 &&
          view.stats.activeItems == 3 && view.stats.totalBytes == 42);
    view.onSaveConfig();
    check("saving preserves review decisions", view.caps.canSync && view.rows.size() == 4);
    engine.deferDirection = true;
    const int beforeEdit = engine.syncCalls;
    view.onSetDirection({1}, "skip");
    view.onSync();
    check("sync waits for pending review edit", !view.caps.canSync && engine.syncCalls == beforeEdit);
    view.onSwapFolderPair(0);
    engine.pendingDirection(DirectionResult{1, engine.nextScan.items, {}});
    check("late edit cannot restore an obsolete plan", !view.stats.hasCompared && !view.rows.size());

    // 13. Second Cancel during Compare force-stops and restarts a hung engine; Sync stays cooperative
    view.onSelectConfig("work", false);
    if (view.caps.unsaved) view.answerUnsaved(UnsavedChoice::Discard);
    const auto savedPairs = presenter.folderPairs();
    engine.deferScan      = true;
    view.onCompare();
    const int abortsBefore = engine.abortCalls;
    const int stopsBefore  = engine.stopCalls;
    const int startsBefore = engine.startCalls;
    view.onAbort();
    check("first Compare cancel is cooperative",
          engine.abortCalls == abortsBefore + 1 && engine.stopCalls == stopsBefore &&
              view.status.find("force stop") != std::string::npos);
    auto staleScanCb = engine.pendingScanOk;
    view.onAbort();
    check("second Compare cancel stops and restarts engine",
          engine.stopCalls == stopsBefore + 1 && engine.startCalls == startsBefore + 1 &&
              presenter.isBusy() && !view.caps.canCompare);
    // A late scan result posted before stop() must be ignored.
    if (staleScanCb) staleScanCb(engine.nextScan);
    check("stale scan callback after force-cancel is ignored", !view.stats.hasCompared && !view.rows.size());
    engine.emitReady();
    check("engine ready after force-cancel restores idle state and active config",
          !presenter.isBusy() && view.caps.canCompare && view.status == "Comparison cancelled." &&
              presenter.activeConfig() == "work" && presenter.folderPairs().size() == savedPairs.size());

    // Sync cancel stays strictly cooperative even on repeated clicks
    engine.deferScan = false;
    view.onCompare();
    engine.deferSync = true;
    view.onSync();
    const int syncStopsBefore = engine.stopCalls;
    view.onAbort();
    view.onAbort();
    check("repeated Sync cancel does not force-kill engine", engine.stopCalls == syncStopsBefore);
    engine.deferSync = false;
    SyncResult abortedSync;
    abortedSync.aborted = true;
    if (engine.pendingSyncOk) engine.pendingSyncOk(abortedSync);

    // 14. Compare stall hint appears after 5s of no scan progress and clears when progress resumes
    engine.deferScan = true;
    view.onCompare();
    engine.onScanProgress({"scanning", "C:/Work", "deep/keygen", 42});
    const auto t0 = std::chrono::steady_clock::now();
    presenter.checkStall(t0 + std::chrono::seconds(3));
    check("no stall warning before 5s", view.status.find("Still waiting") == std::string::npos);
    presenter.checkStall(t0 + std::chrono::seconds(7));
    check("stall warning shows path and elapsed seconds after 5s",
          view.status.find("C:/Work/deep/keygen") != std::string::npos &&
              view.status.find("42 entries checked") != std::string::npos &&
              view.status.find("7s") != std::string::npos &&
              view.status.find("Cancel") != std::string::npos);
    engine.onScanProgress({"scanning", "C:/Work", "deep/next.txt", 43});
    check("new scan progress clears stall warning",
          view.status.find("Still waiting") == std::string::npos &&
              view.status.find("deep/next.txt") != std::string::npos);
    view.onAbort();
    presenter.checkStall(t0 + std::chrono::seconds(20));
    check("stall check does not overwrite cancelling message",
          view.status.rfind("Cancelling comparison...", 0) == 0);
    engine.deferScan = false;
    if (engine.pendingScanOk) {
        ScanResult abortedScan2;
        abortedScan2.aborted = true;
        engine.pendingScanOk(abortedScan2);
    }

    engine.deferScan = true;
    view.onCompare();
    view.onAbort();
    view.onAbort();
    presenter.checkStall(later());
    check("stuck restart can be cancelled", view.caps.canAbort && view.status.find("restart") != std::string::npos);
    view.onAbort();
    check("cancelling restart restores Compare", !engine.running && view.caps.canCompare);
    view.onCompare();
    engine.emitReady();
    check("Compare reconnects with the existing folders", engine.running && presenter.isBusy() &&
          presenter.folderPairs().size() == savedPairs.size());

    // Progress window: whole-sync totals, pausing, and a pause between pairs
    {
        FakeEngineClient e;
        FakeSyncView v;
        SyncPresenter p(e, v);
        e.running = true;
        v.onFolderPathChanged(0, false, "C:/Work/Projects");
        v.onFolderPathChanged(0, true, "E:/");
        v.onAddFolderPair();
        v.onFolderPathChanged(1, false, "C:/Photos/");
        v.onFolderPathChanged(1, true, "E:/Photos");
        ReconItem folder;
        folder.kind      = "different";
        folder.path      = "art";
        folder.direction = "left_to_right";
        folder.sizeBytes = 4000;
        folder.root1     = ReplicaState{"dir", "created", "", 4000, 5, 0, "", {}, {}, 0};
        folder.root2     = ReplicaState{"absent", "unchanged", "", 0, 0, 0, "", {}, {}, 0};
        ReconItem gone = folder;
        gone.index      = 1;
        gone.path       = "old";
        gone.isDeletion = true;
        gone.sizeBytes  = 0;
        gone.root1      = ReplicaState{"absent", "deleted", "", 0, 0, 0, "", {}, {}, 0};
        gone.root2      = ReplicaState{"dir", "unchanged", "", 900, 3, 0, "", {}, {}, 0};
        e.nextScan.items = {folder, gone};
        v.onCompare();
        e.deferSync = true;
        v.onSync();
        const auto soon = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
        p.busyTick(soon);
        check("progress starts with the plan of every pair", v.syncProgress &&
              v.syncProgress->itemsText == "0 of 16 items" && v.syncProgress->bytesText == "0.0 of 7.8 KB" &&
              v.syncProgress->pairText == "Pair 1 of 2" && v.syncProgress->canPause && v.syncProgress->canStop);
        check("progress names the folders", v.syncProgress->from == "Projects" && v.syncProgress->to == "E:" &&
              !v.syncProgress->bothWays);

        TransferProgress t{0, "art", 0, 4000, 0, 2, 1000, 4000, 25.0, 0, ""};
        t.entryPath    = "art/small/oak.png";
        t.entriesDone  = 2;
        t.entriesTotal = 8;
        e.onTransferProgress(t);
        p.busyTick(soon);
        check("progress shows the file inside the folder", v.syncProgress->path == "art/small/oak.png" &&
              v.syncProgress->itemsText == "2 of 16 items" &&
              v.syncProgress->operation == SyncOperation::Copying);
        t.index = 1;
        t.entryPath = "old";
        e.onTransferProgress(t);
        p.busyTick(soon);
        check("progress tells deleting from copying", v.syncProgress->operation == SyncOperation::Deleting);
        e.onStatus("Saving synchronizer state");
        p.busyTick(soon);
        check("first pair is not the finish", v.syncProgress->operation == SyncOperation::SavingHistory &&
              v.syncProgress->timeText != "Finishing up");

        v.onPause(true);
        v.onPause(true);
        check("pause asks once and waits for the engine", e.pauseCalls == 1 && v.syncProgress->paused &&
              v.syncProgress->operation == SyncOperation::Pausing);
        e.onSyncPaused(true);
        check("engine confirms the pause", v.syncProgress->operation == SyncOperation::Paused);
        p.checkStall(std::chrono::steady_clock::now() + std::chrono::seconds(60));
        check("a pause is no stall", v.status.find("Still waiting") == std::string::npos);
        v.onPause(false);
        e.onSyncPaused(false);
        check("resume continues", e.resumeCalls == 1 && !v.syncProgress->paused &&
              v.syncProgress->operation != SyncOperation::Paused);

        e.onPrompt(PromptEvent{7, "confirm_merge", "", "?", {}});
        check("no pausing during a question", !v.syncProgress->canPause &&
              v.syncProgress->operation == SyncOperation::WaitingForAnswer);
        v.onPause(true);
        check("a pause during a question is ignored", e.pauseCalls == 1);
        v.onPromptReply(7, true);

        v.onPause(true); // The first pair finishes before it arrives
        const int calls = e.syncCalls;
        std::exchange(e.pendingSyncOk, nullptr)(SyncResult{});
        check("pause holds the next pair", e.syncCalls == calls && v.syncProgress &&
              v.syncProgress->operation == SyncOperation::Paused && v.syncProgress->pairText == "Pair 2 of 2");
        v.onPause(false);
        check("resume starts the held pair", e.syncCalls == calls + 1 && !v.syncProgress->paused);
        e.onTransferProgress(t);
        p.busyTick(soon);
        check("second pair adds to the first", v.syncProgress->itemsText == "10 of 16 items");
        std::exchange(e.pendingSyncOk, nullptr)(SyncResult{});
        check("progress ends with the sync", !v.syncProgress && !p.isBusy());

        v.onCompare();
        v.onSync();
        v.onPause(true);
        std::exchange(e.pendingSyncOk, nullptr)(SyncResult{});
        v.onAbort();
        check("stop works while the next pair is held", !p.isBusy() && !v.syncProgress &&
              v.status.rfind("Sync cancelled", 0) == 0);
    }

    // Unsaved changes
    {
        FakeEngineClient e;
        for (const char* name : {"A", "B"}) {
            ProfileInfo job;
            job.name = name;
            job.guiCompatible = true;
            job.pairs = {{std::string("C:/") + name, "D:/x"}};
            job.settings.ignorePatterns = {"Name one", "Name two"};
            e.profiles.push_back(job);
        }
        e.nextScan.items = {makeItem(0, "a", "left_to_right", false, false, 42, true, false)};
        FakeSyncView v;
        SyncPresenter p(e, v);
        e.emitReady();
        check("an untouched window closes at once", v.onCloseRequested() && !v.unsavedPrompt && !v.caps.unsaved);
        v.onSelectConfig("A", false);
        check("a loaded job is saved", !v.caps.unsaved && v.title == "A — veloUnison " VELOUNISON_VERSION);
        v.onAddFolderPair();
        auto reordered = p.settings();
        std::swap(reordered.ignorePatterns[0], reordered.ignorePatterns[1]);
        v.onSettingsChanged(reordered);
        check("an empty row and rule order are not changes", !v.caps.unsaved);

        auto timeSize = p.settings();
        timeSize.compareBy = CompareBy::TimeSize;
        v.onSettingsChanged(timeSize);
        check("a changed setting is marked", v.caps.unsaved && v.title == "A* — veloUnison " VELOUNISON_VERSION);
        v.onSelectConfig("A", true);
        check("double-clicking the open job compares with its changes", !v.unsavedPrompt && e.scanCalls == 1 &&
              p.settings().compareBy == CompareBy::TimeSize && v.caps.unsaved);
        v.onIgnoreItem(0, "path");
        check("an exclusion is saved without the other changes", e.saveCalls == 1 && v.caps.unsaved &&
              e.profiles[0].settings.compareBy == CompareBy::Automatic &&
              e.profiles[0].settings.ignorePatterns.back() == "Path {a}");

        v.onSelectConfig("B", false);
        check("switching asks first", v.unsavedPrompt && v.unsavedPrompt->canSave && v.activeConfig == "A");
        v.answerUnsaved(UnsavedChoice::Cancel);
        check("Cancel stays with the changes", v.activeConfig == "A" && v.caps.unsaved && e.saveCalls == 1);
        v.onSelectConfig("B", false);
        e.failSave = true;
        v.answerUnsaved(UnsavedChoice::Save);
        check("a failed save doesn't switch", v.activeConfig == "A" && v.caps.unsaved && v.lastError == "disk full");
        e.failSave = false;
        v.onSelectConfig("B", false);
        v.answerUnsaved(UnsavedChoice::Save);
        check("Save saves and switches", v.activeConfig == "B" && !v.caps.unsaved && v.title == "B — veloUnison " VELOUNISON_VERSION &&
              e.profiles[0].settings.compareBy == CompareBy::TimeSize && e.profiles[1].pairs[0].left == "C:/B");

        v.onSwapFolderPair(0);
        check("changed folders are marked", v.caps.unsaved);
        v.onSwapFolderPair(0);
        check("changing them back clears the mark", !v.caps.unsaved && v.title == "B — veloUnison " VELOUNISON_VERSION);
        v.onSwapFolderPair(0);
        const int saves = e.saveCalls;
        v.onSelectConfig("A", false);
        v.answerUnsaved(UnsavedChoice::Discard);
        check("Don't save switches without saving", v.activeConfig == "A" && e.saveCalls == saves &&
              p.settings().compareBy == CompareBy::TimeSize && e.profiles[1].pairs[0].left == "C:/B");

        v.onFolderPathChanged(0, false, "");
        v.unsavedPrompt.reset();
        check("closing asks, and can't save half a pair", !v.onCloseRequested() && v.unsavedPrompt &&
              !v.unsavedPrompt->canSave && !v.closed);
        v.onNewConfig();
        v.answerUnsaved(UnsavedChoice::Discard);
        check("new job after giving up changes", v.activeConfig.empty() && !v.caps.unsaved && v.pairs[0].left.empty());

        v.onFolderPathChanged(0, false, "C:/n");
        v.onFolderPathChanged(0, true, "D:/n");
        check("a new job is marked", v.caps.unsaved && v.title == "New job* — veloUnison " VELOUNISON_VERSION);
        v.onCloseRequested();
        v.answerUnsaved(UnsavedChoice::Save);
        check("saving a new job asks for a name", v.askedSaveAs && !v.closed);
        v.onSaveConfigCancelled();
        v.onSaveConfigAs("C", "");
        check("a later save doesn't close the window", !v.closed && p.activeConfig() == "C" && !v.caps.unsaved);
        v.onSwapFolderPair(0);
        v.onCloseRequested();
        v.answerUnsaved(UnsavedChoice::Save);
        check("Save closes once saved", v.closed && e.profiles[2].pairs[0].left == "D:/n");

        v.onSwapFolderPair(0);
        e.deferScan = true;
        v.onCompare();
        v.onCloseRequested();
        check("can't save while comparing", !v.unsavedPrompt->canSave);
        v.onAbort();
        std::exchange(e.pendingScanOk, nullptr)(ScanResult{});
        v.onDeleteConfig();
        check("a deleted job isn't offered for saving", !v.caps.unsaved && v.onCloseRequested());
    }

    // Replacing another job, and closing during a sync
    {
        FakeEngineClient e;
        for (const char* name : {"A", "B"}) {
            ProfileInfo job;
            job.name = name;
            job.guiCompatible = true;
            job.pairs = {{std::string("C:/") + name, "D:/x"}};
            e.profiles.push_back(job);
        }
        e.nextScan.items = {makeItem(0, "a", "left_to_right", false, false, 42, true, false)};
        FakeSyncView v;
        SyncPresenter p(e, v);
        e.emitReady();
        v.onSelectConfig("A", false);
        v.onSaveConfigAs("A", "");
        v.onSaveConfigAs("new", "");
        check("the open job and new names save without asking", v.question.empty() && e.saveCalls == 2);
        v.onSaveConfigAs("B", "");
        check("another job's name asks first", v.question == "Replace saved job?" && e.saveCalls == 2 &&
              p.activeConfig() == "new" && e.profiles[1].pairs[0].left == "C:/B");
        v.answer(false);
        check("declining asks for another name", v.askedSaveAs && e.profiles[1].pairs[0].left == "C:/B");
        v.onSaveConfigCancelled();
        v.onSwapFolderPair(0);
        v.onNewConfig();
        v.answerUnsaved(UnsavedChoice::Discard);
        v.onFolderPathChanged(0, false, "C:/n");
        v.onFolderPathChanged(0, true, "D:/n");
        v.onCloseRequested();
        v.answerUnsaved(UnsavedChoice::Save);
        v.onSaveConfigAs("B", "");
        v.answer(false);
        v.onSaveConfigAs("B", "");
        check("the window waits for the answer", !v.closed);
        v.answer(true);
        check("replacing finishes the close that asked to save", v.closed && e.profiles[1].pairs[0].left == "C:/n");

        v.closed = false;
        e.deferSync = true;
        v.onCompare();
        v.onSync();
        const int aborts = e.abortCalls;
        check("closing during a sync asks", !v.onCloseRequested() && v.question == "A sync is running" && !v.closed);
        v.answer(false);
        check("Keep syncing changes nothing", p.isBusy() && e.abortCalls == aborts);
        v.onCloseRequested();
        v.answer(true);
        check("the window stays until the sync has stopped", !v.closed && e.abortCalls == aborts + 1 && p.isBusy());
        check("closing again offers not to wait", !v.onCloseRequested() && v.question == "Still stopping the sync");
        v.answer(false);
        SyncResult stopped;
        stopped.aborted = true;
        std::exchange(e.pendingSyncOk, nullptr)(stopped);
        check("then it closes", v.closed && !p.isBusy());

        v.closed = false;
        v.onCompare();
        v.onSync();
        v.onCloseRequested();
        std::exchange(e.pendingSyncOk, nullptr)(SyncResult{});
        check("a sync that finishes doesn't close the window", !v.closed);
        v.answer(true);
        check("answering afterwards closes it", v.closed);

        v.closed = false;
        const int shown = v.reportsShown;
        v.onCompare();
        v.onSync();
        v.onCloseRequested();
        v.answer(true);
        e.pendingSyncError("io", "disk full");
        check("a failure keeps the window open for its report", !v.closed && v.reportsShown == shown + 1);
        v.onCompare();
        v.onSync();
        std::exchange(e.pendingSyncOk, nullptr)(stopped);
        check("a later stop doesn't close it", !v.closed);

        auto s = p.settings();
        s.syncTimes = !s.syncTimes;
        v.onSettingsChanged(s);
        v.onCompare();
        v.onSync();
        v.onCloseRequested();
        v.answer(true);
        v.unsavedPrompt.reset();
        std::exchange(e.pendingSyncOk, nullptr)(stopped);
        check("unsaved changes are asked about once stopped", !v.closed && v.unsavedPrompt && v.unsavedPrompt->canSave);
    }

    // A rename is one action that copies nothing, in either direction
    {
        FakeEngineClient e;
        FakeSyncView v;
        SyncPresenter p(e, v);
        std::string err;
        p.initialize(err);
        v.onFolderPathChanged(0, false, "C:/L");
        v.onFolderPathChanged(0, true, "C:/R");
        auto moved = makeItem(0, "trip/Photos", "left_to_right", false, false, 0, true, true);
        moved.root1->type = moved.root2->type = "dir";
        moved.root1->status    = "moved_out";
        moved.root1->movedPath = "trip/Pictures";
        moved.root2->status    = "unchanged";
        moved.root1->sizeBytes = moved.root2->sizeBytes = 5000;
        moved.renamesToRight = moved.renamesToLeft = true;
        DirChild deep, photo;
        deep.name  = "2024";
        deep.type  = "dir";
        photo.name = "one.jpg";
        photo.type = "file";
        deep.children = {photo, photo};
        moved.root2->children = {deep, photo};
        // Also edited on the right, so the rename has to be copied
        auto copied = makeItem(1, "b", "left_to_right", false, false, 70, true, true);
        copied.root1->status    = "moved_in";
        copied.root1->movedPath = "a";
        e.nextScan.items = {moved, copied};
        v.onCompare();
        check("a rename is counted apart and copies nothing",
              v.stats.toRight.renamed == 1 && v.stats.bytesToRight == 70 && v.stats.countDeletes == 0);
        const size_t at = v.rows[0].relPath == "b" ? 1 : 0;
        const DualPaneRow shown = v.rows[at], other = v.rows[1 - at];
        const auto* row = &shown;
        check("each side shows its own name",
              row->leftPath == "trip/Pictures" && row->rightPath.empty() && row->relPath == "trip/Photos" &&
                  row->leftName == "trip/Pictures" && row->statusText == "Rename");
        check("the tooltip names both", row->tooltip.find("trip/Photos  →  trip/Pictures") != std::string::npos &&
                                            row->tooltip.find("Nothing is copied") != std::string::npos);
        check("a rename that copies doesn't claim otherwise",
              other.relPath == "b" && other.statusText == "Sync" &&
                  other.tooltip.find("Nothing is copied") == std::string::npos);
        check("a renamed folder is one closed row", v.rows.size() == 2 && row->expandable && !row->expanded &&
                                                       row->folderNote == "3 files" && !other.expandable);
        check("and says Rename in its own colour", row->action == SyncActionIcon::RenameRight &&
                                                       row->leftTint == RowVisualKind::Rename &&
                                                       row->rightTint == RowVisualKind::Rename);
        v.onToggleExpanded(at);
        check("opening it lists its contents without actions",
              v.rows.size() == 6 && v.rows[at].expanded && v.rows[at + 1].insideRename && v.rows[at + 1].dimmed &&
                  v.rows[at + 1].action == SyncActionIcon::None && v.rows[at + 1].leftPath == "trip/Pictures/2024");
        v.onToggleItemCheck(at);
        check("skipping it keeps it open and its contents quiet",
              v.rows.size() == 6 && !v.rows[at].checked && v.rows[at + 1].insideRename);
        v.onToggleItemCheck(at);
        v.onToggleExpanded(at + 1);
        check("a file inside has nothing to open", v.rows.size() == 6);
        v.onToggleExpanded(at);
        check("closing it", v.rows.size() == 2 && v.rows[at].checked);
        ViewFilterState f;
        f.searchText = "one.jpg";
        v.onFiltersChanged(f);
        check("searching for a file inside opens it", v.rows.size() == 5 && v.rows[0].expanded);
        v.onToggleExpanded(0);
        check("but it can still be closed", v.rows.size() == 1);
        v.onToggleExpanded(0);
        v.onToggleExpanded(0);
        f.searchText = "pictures";
        v.onFiltersChanged(f);
        check("search finds the new name", v.rows.size() == 1 && v.rows[0].relPath == "trip/Photos");
        v.onSetDirection({0}, "right_to_left");
        check("undoing a rename isn't a deletion",
              v.stats.toLeft.renamed == 1 && v.stats.countDeletes == 0 && v.stats.bytesToLeft == 0 &&
                  v.rows[0].action == SyncActionIcon::RenameLeft);
        v.onCompare();
        check("a new comparison starts closed", !v.rows[0].expanded);
    }

    // A folder that was renamed and also changed is one action. It lists only the changes
    {
        FakeEngineClient e;
        FakeSyncView v;
        SyncPresenter p(e, v);
        std::string err;
        p.initialize(err);
        v.onFolderPathChanged(0, false, "C:/L");
        v.onFolderPathChanged(0, true, "C:/R");
        auto moved = makeItem(0, "Old", "left_to_right", false, false, 30, true, true);
        moved.root1->type = moved.root2->type = "dir";
        moved.root1->status    = "moved_out";
        moved.root1->movedPath = "New";
        moved.root2->status    = "unchanged";
        moved.renamesToRight = moved.renamesToLeft = true;
        moved.bytesToRight = 30;
        moved.bytesToLeft  = 20;
        moved.entries      = 5;
        moved.discardsRight = {2, 0, 1};
        moved.discardsLeft  = {1, 0, 0};
        DirChild same;
        same.name = "same.jpg";
        same.type = "file";
        moved.root2->children = {same, same, same};
        const auto change = [](const char* path, const char* status, const char* movedPath = "") {
            FolderChange c;
            c.path      = path;
            c.status    = status;
            c.movedPath = movedPath;
            c.type      = "file";
            c.sizeBytes = 10;
            return c;
        };
        moved.changes = {change("a.txt", "modified"), change("gone.txt", "deleted"), change("new.txt", "created"),
                         change("sub", "moved_out", "sub2"), change("sub2/b.txt", "modified")};
        moved.changes.back().oldPath = "sub/b.txt";
        e.nextScan.items = {moved};
        v.onCompare();
        check("changes in a renamed folder are listed at once", v.rows.size() == 6 && v.rows[0].expanded &&
              v.rows[0].action == SyncActionIcon::RenameRight && v.rows[0].folderNote == "3 files, 5 changes");
        check("each says what will happen", v.rows[1].action == SyncActionIcon::UpdateRight &&
              v.rows[2].action == SyncActionIcon::DeleteRight && v.rows[3].action == SyncActionIcon::CopyRight &&
              v.rows[4].action == SyncActionIcon::RenameRight);
        check("a deleted file is only shown where it still is", !v.rows[2].leftExists && v.rows[2].rightExists &&
              v.rows[2].rightTint == RowVisualKind::Delete && v.rows[2].reason == CompareReason::DeletedLeft);
        check("each side has its own path", v.rows[5].relPath == "New/sub2/b.txt" && v.rows[5].leftPath.empty() &&
              v.rows[5].rightPath == "Old/sub/b.txt" && v.rows[4].leftName == "sub2" && v.rows[4].rightName == "sub");
        check("the plan includes them", v.stats.toRight.renamed == 2 && v.stats.toRight.replaced == 2 &&
              v.stats.toRight.added == 1 && v.stats.toRight.deleted == 1 && v.stats.bytesToRight == 30 &&
              v.stats.activeItems == 1);
        check("the plan says where old versions go", v.stats.toRight.discards.bin == 2 &&
              v.stats.toRight.discards.permanent == 1 && v.stats.toLeft.discards.bin == 0 &&
              v.rows[0].tooltip.find("It is deleted permanently") != std::string::npos);
        check("a deletion inside is counted under Deletes", v.stats.countDeletes == 1);
        ViewFilterState only;
        only.showLeftToRight = only.showRightToLeft = false;
        v.onFiltersChanged(only);
        check("and found there", v.rows.size() == 6 && v.stats.hiddenDeletes == 0);
        v.onFiltersChanged({});
        check("the tooltip doesn't say that nothing is copied",
              v.rows[0].tooltip.find("Nothing is copied") == std::string::npos);
        ViewFilterState f;
        f.searchText = "sub2/b";
        v.onFiltersChanged(f);
        check("search finds a change", v.rows.size() == 6);
        f.searchText = "same.jpg";
        v.onFiltersChanged(f);
        check("searching for an unchanged file lists it too", v.rows.size() == 9 && v.rows[6].insideRename);
        f.searchText.clear();
        v.onFiltersChanged(f);
        v.onToggleExpanded(0);
        check("it can be closed", v.rows.size() == 1);
        v.onToggleExpanded(0);
        v.onToggleItemCheck(0);
        check("skipping it skips the changes", v.rows.size() == 6 && v.rows[1].action == SyncActionIcon::None &&
              v.rows[1].dimmed && v.stats.activeItems == 0);
        v.onToggleItemCheck(0);
        v.onSetDirection({0}, "right_to_left");
        check("undoing it undoes the changes", v.rows[0].action == SyncActionIcon::RenameLeft &&
              v.rows[1].action == SyncActionIcon::UpdateLeft && v.rows[2].action == SyncActionIcon::CopyLeft &&
              v.rows[3].action == SyncActionIcon::DeleteLeft && v.rows[3].leftTint == RowVisualKind::Delete);
    }

    std::printf("SyncPresenter unit tests: %d passed, %d failed\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
