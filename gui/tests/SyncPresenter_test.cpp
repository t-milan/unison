#include "SyncPresenter.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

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
    int lastPromptId        = -1;
    bool lastPromptAccepted = false;
    std::string lastDirRequested;
    std::vector<int> lastDirIndices;

    bool deferScan = false;
    std::function<void(ScanResult)> pendingScanOk;
    bool deferSync = false;
    std::function<void(SyncResult)> pendingSyncOk;
    std::string lastIgnoredPath;
    std::string lastIgnoredMode;
    std::vector<std::string> lastOpenPrefs;
    ScanFilterParams lastScanFilter;

    bool start(std::string&) override {
        running = true;
        return true;
    }
    void stop() override { running = false; }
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

    void saveProfile(const ProfileInfo& prof, std::function<void(ProfileInfo)> onOk, ErrorFn) override {
        ++saveCalls;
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
        if (onOk) onOk(OpenProfileResult{"", r1, r2, "left", "right", false});
    }

    void selectSession(int, std::function<void()> onOk, ErrorFn) override { onOk(); }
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
                }
            }
        }
        if (onOk) onOk(DirectionResult{static_cast<int>(indices.size()), nextScan.items, nextScan.summary});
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

    void diffItem(int, std::function<void(DiffResult)> onOk, ErrorFn) override {
        if (onOk) onOk(nextDiff);
    }

    void sync(bool, std::function<void(SyncResult)> onOk, ErrorFn) override {
        ++syncCalls;
        if (deferSync) {
            pendingSyncOk = std::move(onOk);
            return;
        }
        if (onOk) onOk(nextSync);
    }

    void replyPrompt(int promptId, bool accept) override {
        lastPromptId       = promptId;
        lastPromptAccepted = accept;
    }

    void abortSync() override { ++abortCalls; }
};

class FakeSyncView : public ISyncView {
public:
    std::string title;
    std::string archiveDir;
    std::vector<ProfileInfo> configs;
    std::string activeConfig;
    std::vector<FolderPair> pairs;
    SyncSettings settings;
    OverviewNode overview;
    std::string selectedOverview;
    std::vector<DualPaneRow> rows;
    ViewFilterState filters;
    ViewStats stats;
    std::string status;
    double progress      = 0.0;
    bool progressVisible = false;
    UiCapabilities caps;
    std::string lastError;
    std::string lastDiffTitle;
    int lastPromptId = -1;
    bool askedSaveAs = false;

    void setWindowTitle(const std::string& t) override { title = t; }
    void setArchiveDir(const std::string& p) override { archiveDir = p; }
    void setConfigurations(const std::vector<ProfileInfo>& c, const std::string& a) override {
        configs      = c;
        activeConfig = a;
    }
    void setFolderPairs(const std::vector<FolderPair>& p) override { pairs = p; }
    void setSettings(const SyncSettings& s) override { settings = s; }
    void setOverviewTree(const OverviewNode& r, const std::string& sel) override {
        overview         = r;
        selectedOverview = sel;
    }
    void setRows(std::vector<DualPaneRow> r) override { rows = std::move(r); }
    void updateRow(size_t idx, DualPaneRow r) override {
        if (idx < rows.size()) rows[idx] = std::move(r);
    }
    void setSortIndicator(int, int, bool) override {}
    void setViewFilters(const ViewFilterState& f, const ViewStats& st) override {
        filters = f;
        stats   = st;
    }
    void setStatusText(const std::string& t) override { status = t; }
    void setProgress(double f, bool v) override {
        progress        = f;
        progressVisible = v;
    }
    void setCapabilities(const UiCapabilities& c) override { caps = c; }
    void showError(const std::string&, const std::string& msg) override { lastError = msg; }
    void showInfo(const std::string&, const std::string&) override {}
    void showDiffDialog(const std::string& t, const std::string&) override { lastDiffTitle = t; }
    void showSaveConfigDialog(const std::string&, const std::string&) override { askedSaveAs = true; }
    void showConfirmPrompt(int id, const std::string&, const std::string&, const std::string&,
                           const std::string&) override {
        lastPromptId = id;
    }
};

ReconItem makeItem(int idx, const std::string& path, const std::string& dir, bool conflict, bool del, int64_t size,
                   bool hasLeft, bool hasRight) {
    ReconItem ri;
    ri.index            = idx;
    ri.path             = path;
    ri.displayPath      = path;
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
    check("ready updated title", view.title == "Unison 2.54.0-fork");
    check("ready populated archive directory", view.archiveDir == "C:/tmp/unison");
    check("saved configurations listed", view.configs.size() == 2 && view.configs[0].name == "work");
    check("compare initially disabled with empty paths", !view.caps.canCompare);
    view.onSelectConfig("restricted", true);
    check("CLI-only profile cannot be run as unrestricted roots",
          !view.caps.canCompare && engine.scanCalls == 0 && view.activeConfig.empty() &&
          view.lastError.find("CLI") != std::string::npos);
    view.lastError.clear();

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
    view.onToggleItemCheck(2); // restore previous L->R
    check("re-checking guide.md restored left_to_right", engine.lastDirRequested == "left_to_right" && view.rows[2].checked);

    view.onCycleItemDirection(1); // conflict.txt -> left_to_right
    check("cycling conflict arrow set left_to_right", engine.lastDirRequested == "left_to_right");

    // 6b. Expanding a new directory ReconItem shows folder header + indented subfiles + Overview entry
    ReconItem dirItem;
    dirItem.index            = 0;
    dirItem.path             = "subfolder";
    dirItem.displayPath      = "subfolder";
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
    view.onOverviewFolderSelected("");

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
          view.rows.size() == 5 && view.rows.back().isEqual && view.rows.back().leftName == "same.png");
    feq.showEqual = false;
    view.onFiltersChanged(feq);

    view.onSwapFolderPair(0);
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
    view.onSync();
    check("two-pair Compare and Sync scan once per pair",
          engine.scanCalls == scansBeforePairs + 2 && engine.syncCalls == syncsBeforePairs + 2);
    view.onRemoveFolderPair(1);
    check("removed second folder pair", view.pairs.size() == 1);

    // 8. Re-compare single pair, run Sync with progress, prompt, and Abort
    view.onCompare();
    engine.deferSync = true;
    view.onSync();
    check("during sync: busy & canAbort", presenter.isBusy() && view.caps.canAbort && !view.caps.canSync);
    engine.onTransferProgress(TransferProgress{0, "docs/guide.md", 512, 1024, 1, 2, 512, 5120, 50.0, 10000.0, "00:00:01"});
    check("progress bar updated to 50%", view.progressVisible && view.progress > 0.49 && view.progress < 0.51);
    engine.onPrompt(PromptEvent{9, "confirm_big_deletes", "", "Emptied", {""}});
    check("confirm prompt shown", view.lastPromptId == 9);
    view.onPromptReply(9, false);
    check("prompt reply forwarded", engine.lastPromptId == 9 && !engine.lastPromptAccepted);
    view.onAbort();
    check("abort forwarded", engine.abortCalls == 1);
    engine.pendingSyncOk(SyncResult{1, 0, {}, {}, 1, true, 1});
    check("sync ended cleanly", !presenter.isBusy());

    // 9. New configuration prompts Save As when saving unnamed config, and initializes default OS exclusions
    view.onNewConfig();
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
    int prevAborts = engine.abortCalls;
    view.onAbort();
    check("abort during compare forwarded to engine", engine.abortCalls == prevAborts + 1);
    ScanResult abortedScan;
    abortedScan.aborted = true;
    engine.pendingScanOk(abortedScan);
    engine.deferScan = false;
    check("aborted compare returned cleanly to Idle with no error popup",
          !presenter.isBusy() && !view.caps.canAbort && view.lastError.empty() &&
              view.status == "Comparison cancelled.");

    // 11. Exclude via filter on an expanded directory sub-item uses exact child relPath & auto-saves active config
    view.onSelectConfig("work", false);
    if (view.pairs.size() > 1) view.onRemoveFolderPair(1);
    view.onCompare();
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

    std::printf("SyncPresenter unit tests: %d passed, %d failed\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
