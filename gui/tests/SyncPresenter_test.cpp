#include "SyncPresenter.h"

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

    int listCalls   = 0;
    int scanCalls   = 0;
    int syncCalls   = 0;
    int abortCalls  = 0;
    int lastPromptId = -1;
    bool lastPromptAccepted = false;
    std::string lastDirRequested;
    std::vector<int> lastDirIndices;
    std::string lastIgnoreMode;
    int lastIgnoreIdx = -1;

    bool deferSync = false;
    std::function<void(SyncResult)> pendingSyncOk;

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
        ProfileInfo p{name, label, "", {root1, root2}};
        profiles.push_back(p);
        if (onOk) onOk(p);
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

    void openProfile(const std::string& name, std::function<void(OpenProfileResult)> onOk, ErrorFn onErr) override {
        for (const auto& p : profiles) {
            if (p.name == name) {
                OpenProfileResult res;
                res.profile    = name;
                res.root1      = p.roots.size() > 0 ? p.roots[0] : "";
                res.root2      = p.roots.size() > 1 ? p.roots[1] : "";
                res.root1Label = "left";
                res.root2Label = "right";
                if (onOk) onOk(res);
                return;
            }
        }
        if (onErr) onErr("not_found", "Profile not found");
    }

    void openRoots(const std::string& r1, const std::string& r2,
                   std::function<void(OpenProfileResult)> onOk, ErrorFn) override {
        OpenProfileResult res{"", r1, r2, "folderA", "folderB", false};
        if (onOk) onOk(res);
    }

    void closeProfile(std::function<void()> onOk, ErrorFn) override {
        if (onOk) onOk();
    }

    void scan(std::function<void(ScanResult)> onOk, ErrorFn) override {
        ++scanCalls;
        if (onOk) onOk(nextScan);
    }

    void setDirection(const std::vector<int>& indices, const std::string& direction,
                      std::function<void(DirectionResult)> onOk, ErrorFn) override {
        lastDirIndices   = indices;
        lastDirRequested = direction;
        for (int idx : indices) {
            if (idx >= 0 && static_cast<size_t>(idx) < nextScan.items.size()) {
                auto& item      = nextScan.items[idx];
                item.direction  = direction;
                item.isConflict = (direction == "conflict" || direction == "skip");
                item.forced     = true;
            }
        }
        nextScan.summary.updatesToDo = 0;
        nextScan.summary.skipped     = 0;
        for (const auto& it : nextScan.items) {
            if (it.isConflict || it.kind == "problem") ++nextScan.summary.skipped;
            else ++nextScan.summary.updatesToDo;
        }
        if (onOk) onOk(DirectionResult{static_cast<int>(indices.size()), nextScan.items, nextScan.summary});
    }

    void ignoreItem(int index, const std::string& mode, std::function<void(IgnoreResult)> onOk, ErrorFn) override {
        lastIgnoreIdx  = index;
        lastIgnoreMode = mode;
        std::vector<ReconItem> remaining;
        int newIdx = 0;
        for (auto item : nextScan.items) {
            if (item.index == index) continue;
            item.index = newIdx++;
            remaining.push_back(std::move(item));
        }
        nextScan.items = remaining;
        if (onOk) onOk(IgnoreResult{"Path {ignored}", true, nextScan.items, nextScan.summary});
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
    std::vector<ProfileInfo> profiles;
    std::string activeProfile;
    std::string leftHeader;
    std::string rightHeader;
    std::string banner;
    std::vector<RowViewModel> rows;
    int sortCol      = -1;
    bool sortAsc     = true;
    std::string details;
    std::string status;
    double progress      = 0.0;
    bool progressVisible = false;
    UiCapabilities caps;
    std::string lastError;
    std::string lastDiffTitle;
    std::string lastDiffText;
    int lastPromptId = -1;
    std::string lastPromptTitle;

    void setWindowTitle(const std::string& t) override { title = t; }
    void setProfiles(const std::vector<ProfileInfo>& p, const std::string& a) override {
        profiles      = p;
        activeProfile = a;
    }
    void setRootHeaders(const std::string& l, const std::string& r, const std::string& b) override {
        leftHeader  = l;
        rightHeader = r;
        banner      = b;
    }
    void setRows(std::vector<RowViewModel> r) override { rows = std::move(r); }
    void updateRow(size_t idx, RowViewModel r) override {
        if (idx < rows.size()) rows[idx] = std::move(r);
    }
    void setSortIndicator(int c, bool a) override {
        sortCol = c;
        sortAsc = a;
    }
    void setDetailsText(const std::string& t) override { details = t; }
    void setStatusText(const std::string& t) override { status = t; }
    void setProgress(double f, bool v) override {
        progress        = f;
        progressVisible = v;
    }
    void setCapabilities(const UiCapabilities& c) override { caps = c; }
    void showError(const std::string&, const std::string& m) override { lastError = m; }
    void showInfo(const std::string&, const std::string&) override {}
    void showDiffDialog(const std::string& t, const std::string& d) override {
        lastDiffTitle = t;
        lastDiffText  = d;
    }
    void showConfirmPrompt(int id, const std::string& t, const std::string&, const std::string&,
                           const std::string&) override {
        lastPromptId    = id;
        lastPromptTitle = t;
    }
};

ReconItem makeItem(int idx, const std::string& path, const std::string& dir, bool conflict, int64_t size) {
    ReconItem ri;
    ri.index            = idx;
    ri.path             = path;
    ri.displayPath      = path;
    ri.kind             = "different";
    ri.direction        = dir;
    ri.defaultDirection = dir;
    ri.isConflict       = conflict;
    ri.sizeBytes        = size;
    ri.root1Short       = "changed";
    ri.root2Short       = conflict ? "changed" : "";
    ri.root1            = ReplicaState{"file", "modified", "", size, 1, "props", {}};
    ri.root2            = ReplicaState{"file", conflict ? "modified" : "unchanged", "", size, 1, "props", {}};
    if (conflict) ri.conflictReason = "both modified";
    return ri;
}

} // namespace

int main() {
    FakeEngineClient engine;
    FakeSyncView view;
    SyncPresenter presenter(engine, view);

    // 1. Startup & ready event lists profiles
    engine.profiles.push_back(ProfileInfo{"docs", "Docs", "", {"C:/a", "C:/b"}});
    std::string err;
    check("initialize succeeds", presenter.initialize(err));
    engine.emitReady();
    check("ready updated window title", view.title == "Unison 2.54.0-fork");
    check("ready listed profiles", engine.listCalls == 1 && view.profiles.size() == 1);

    // 2. Open profile triggers scan and populates rows
    engine.nextScan.items = {
        makeItem(0, "z_file.txt", "left_to_right", false, 200),
        makeItem(1, "a_conflict.txt", "conflict", true, 500),
        makeItem(2, "m_right.txt", "right_to_left", false, 50),
    };
    engine.nextScan.summary = {2, 1, 50, 200, 250};
    view.onProfileSelected("docs");
    check("openProfile triggered scan", engine.scanCalls == 1);
    check("3 rows populated sorted ascending by path",
          view.rows.size() == 3 && view.rows[0].path == "a_conflict.txt" && view.rows[2].path == "z_file.txt");
    check("conflict row has Conflict visual kind", view.rows[0].kind == RowVisualKind::Conflict);
    check("root headers updated", view.leftHeader == "left" && view.rightHeader == "right");
    check("sync button enabled when updatesToDo > 0", view.caps.canSync);

    // 3. Filtering by mode & text
    view.onFilterModeChanged(FilterMode::Conflicts);
    check("Conflicts filter shows only 1 row", view.rows.size() == 1 && view.rows[0].path == "a_conflict.txt");
    view.onFilterModeChanged(FilterMode::All);
    view.onFilterTextChanged("right");
    check("text filter matches substring case-insensitively",
          view.rows.size() == 1 && view.rows[0].path == "m_right.txt");
    view.onFilterTextChanged("");

    // 4. Sorting by size column (col 4)
    view.onHeaderClicked(4);
    check("sort by size ascending", view.sortCol == 4 && view.sortAsc && view.rows[0].path == "m_right.txt");
    view.onHeaderClicked(4);
    check("sort by size descending", view.sortCol == 4 && !view.sortAsc && view.rows[0].path == "a_conflict.txt");

    // 5. Selection updates details and capabilities, direction override updates engine index
    view.onSelectionChanged({0}); // visible row 0 is a_conflict.txt (engineIndex = 1)
    check("details show conflict reason", view.details.find("both modified") != std::string::npos);
    check("diff enabled for single selection", view.caps.canDiff && view.caps.canActOnItems);

    view.onSetDirection({0}, "left_to_right");
    check("setDirection mapped visible row 0 to engine index 1",
          engine.lastDirIndices.size() == 1 && engine.lastDirIndices[0] == 1 &&
              engine.lastDirRequested == "left_to_right");
    check("overridden row shows forced arrow ====>", view.rows[0].actionText == "====>");

    // 6. Diff dialog
    engine.nextDiff = {"Diff a_conflict.txt", "-old\n+new\n"};
    view.onDiffItem(0);
    check("diff dialog opened with content",
          view.lastDiffTitle == "Diff a_conflict.txt" && view.lastDiffText == "-old\n+new\n");

    // 7. Sync with deferred completion, live progress, item_done, confirm prompt, and abort
    engine.deferSync = true;
    view.onSync();
    check("during sync: busy & canAbort true, canSync false",
          presenter.isBusy() && view.caps.canAbort && !view.caps.canSync);

    TransferProgress tp;
    tp.itemsDone = 1;
    tp.itemsTotal = 3;
    tp.bytesDone = 200;
    tp.bytesTotal = 750;
    tp.percent = 33.3;
    tp.rateBps = 10240.0;
    tp.eta = "00:00:01";
    engine.onTransferProgress(tp);
    check("progress bar updated", view.progressVisible && view.progress > 0.3 && view.progress < 0.35);

    engine.onItemDone(ItemDoneEvent{1, "a_conflict.txt", "ok", ""});
    check("item_done dimmed completed row", view.rows[0].dimmed && view.rows[0].statusText == "Done");

    engine.onPrompt(PromptEvent{42, "confirm_big_deletes", "", "Root emptied", {""}});
    check("confirm_big_deletes showed prompt", view.lastPromptId == 42 && view.lastPromptTitle == "Confirm Large Deletion");
    view.onPromptReply(42, false);
    check("prompt reply forwarded to engine", engine.lastPromptId == 42 && !engine.lastPromptAccepted);

    view.onAbort();
    check("abort forwarded to engine", engine.abortCalls == 1);

    engine.pendingSyncOk(SyncResult{1, 0, {}, {}, 2, true, 1});
    check("after sync finishes: idle & canAbort false", !presenter.isBusy() && !view.caps.canAbort);

    // 8. Create & delete profile
    view.onCreateProfile("newprof", "C:/r1", "C:/r2", "New Label");
    check("createProfile opened newly created profile", presenter.activeProfile() == "newprof");
    view.onDeleteProfile();
    check("deleteProfile cleared active profile", presenter.activeProfile().empty());

    std::printf("SyncPresenter unit tests: %d passed, %d failed\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
