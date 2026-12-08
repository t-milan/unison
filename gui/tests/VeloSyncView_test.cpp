// Headless SDL offscreen UI tests for VeloSyncView + SyncPresenter.
// Uses SDL's "dummy" video driver so real VeloUI windows, layouts, widgets,
// menus, dialogs, and input events run cleanly in CI without a display.

#include "SyncPresenter.h"
#include "VeloSyncView.h"

#include <sdl_events.h>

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

class HeadlessFakeEngine : public IEngineClient {
public:
    bool running = false;
    std::vector<ProfileInfo> profiles;
    ScanResult scanRes;
    int syncCalls = 0;
    int scanCalls = 0;
    std::string lastDir;
    int lastPromptId   = -1;
    bool lastPromptAcc = false;

    bool start(std::string&) override {
        running = true;
        return true;
    }
    void stop() override { running = false; }
    bool isRunning() const override { return running; }

    void listProfiles(std::function<void(std::vector<ProfileInfo>)> onOk, ErrorFn) override {
        if (onOk) onOk(profiles);
    }
    void createProfile(const std::string& name, const std::string& r1, const std::string& r2,
                       const std::string& label, std::function<void(ProfileInfo)> onOk, ErrorFn) override {
        ProfileInfo p{name, label, "", {r1, r2}};
        profiles.push_back(p);
        if (onOk) onOk(p);
    }
    void deleteProfile(const std::string&, std::function<void()> onOk, ErrorFn) override {
        if (onOk) onOk();
    }
    void openProfile(const std::string& name, std::function<void(OpenProfileResult)> onOk, ErrorFn) override {
        if (onOk) onOk(OpenProfileResult{name, "C:/Left", "C:/Right", "Left", "Right", false});
    }
    void openRoots(const std::string& r1, const std::string& r2,
                   std::function<void(OpenProfileResult)> onOk, ErrorFn) override {
        if (onOk) onOk(OpenProfileResult{"", r1, r2, "FolderA", "FolderB", false});
    }
    void closeProfile(std::function<void()> onOk, ErrorFn) override {
        if (onOk) onOk();
    }
    void scan(std::function<void(ScanResult)> onOk, ErrorFn) override {
        ++scanCalls;
        if (onOk) onOk(scanRes);
    }
    void setDirection(const std::vector<int>& indices, const std::string& dir,
                      std::function<void(DirectionResult)> onOk, ErrorFn) override {
        lastDir = dir;
        for (int idx : indices) {
            if (idx >= 0 && static_cast<size_t>(idx) < scanRes.items.size()) {
                scanRes.items[idx].direction  = dir;
                scanRes.items[idx].isConflict = (dir == "conflict" || dir == "skip");
                scanRes.items[idx].forced     = true;
            }
        }
        scanRes.summary.updatesToDo = static_cast<int>(scanRes.items.size());
        scanRes.summary.skipped     = 0;
        if (onOk) onOk(DirectionResult{static_cast<int>(indices.size()), scanRes.items, scanRes.summary});
    }
    void ignoreItem(int, const std::string&, std::function<void(IgnoreResult)> onOk, ErrorFn) override {
        if (onOk) onOk(IgnoreResult{"Path {x}", true, scanRes.items, scanRes.summary});
    }
    void diffItem(int, std::function<void(DiffResult)> onOk, ErrorFn) override {
        if (onOk) onOk(DiffResult{"Diff README.md", "-old line\n+new line\n"});
    }
    void sync(bool, std::function<void(SyncResult)> onOk, ErrorFn) override {
        ++syncCalls;
        if (onOk) onOk(SyncResult{1, 0, {}, {}, 0, false, 0});
    }
    void replyPrompt(int pid, bool accept) override {
        lastPromptId  = pid;
        lastPromptAcc = accept;
    }
    void abortSync() override {}
};

} // namespace

int main() {
    sdltest::AppFixture fx;
    HeadlessFakeEngine engine;
    VeloSyncView view(fx.app);
    SyncPresenter presenter(engine, view);
    velo::Window& win = view.window();

    // Seed fake engine with a profile and two items
    engine.profiles.push_back(ProfileInfo{"work", "Work Docs", "", {"C:/Left", "C:/Right"}});
    ReconItem item0;
    item0.index            = 0;
    item0.path             = "README.md";
    item0.displayPath      = "README.md";
    item0.kind             = "different";
    item0.direction        = "conflict";
    item0.defaultDirection = "conflict";
    item0.isConflict       = true;
    item0.conflictReason   = "modified on both sides";
    item0.sizeBytes        = 4096;
    item0.root1Short       = "changed";
    item0.root2Short       = "changed";
    item0.root1            = ReplicaState{"file", "modified", "", 4096, 1, "len=4096", {}};
    item0.root2            = ReplicaState{"file", "modified", "", 4096, 1, "len=4096", {}};

    ReconItem item1;
    item1.index            = 1;
    item1.path             = "notes.txt";
    item1.displayPath      = "notes.txt";
    item1.kind             = "different";
    item1.direction        = "left_to_right";
    item1.defaultDirection = "left_to_right";
    item1.sizeBytes        = 128;
    item1.root1Short       = "new file";
    item1.root2Short       = "";

    engine.scanRes.items   = {item0, item1};
    engine.scanRes.summary = {1, 1, 0, 128, 128};

    std::string err;
    check("presenter initialized", presenter.initialize(err));
    engine.onReady(EngineReadyInfo{1, "2.54.0-fork", "C:/tmp"});
    fx.app.processEvents();

    auto* lvItems = win.getById<velo::ListView>("lvItems");
    auto* btnSync = win.getById<velo::Button>("btnSync");
    auto* btnLtoR = win.getById<velo::Button>("btnLtoR");
    auto* lblDet  = win.getById<velo::Label>("lblDetails");
    auto* txtFilt = win.getById<velo::TextBox>("txtFilter");
    check("key widgets found in markup", lvItems && btnSync && btnLtoR && lblDet && txtFilt);

    // Select profile -> triggers scan -> ListView shows 2 rows
    view.onProfileSelected("work");
    fx.app.processEvents();
    check("ListView populated with 2 rows", lvItems->itemCount() == 2);
    check("column 1 header updated to Left", lvItems->column(1)->header() == "Left");
    check("Sync button enabled", btnSync->isEnabled());

    // Click row 0 (README.md) in the ListView
    SDL_Rect row0 = lvItems->rowRect(0);
    check("row 0 laid out with positive size", row0.w > 0 && row0.h > 0);
    sdltest::click(win, row0.x + 20, row0.y + row0.h / 2);
    fx.app.processEvents();
    check("row 0 selected via click", lvItems->selectedCount() == 1 && lvItems->isSelected(0));
    check("Left -> Right button enabled after selection", btnLtoR->isEnabled());
    check("details label updated with conflict reason",
          lblDet->getText().find("modified on both sides") != std::string::npos);

    // Click "Left -> Right" button to resolve conflict
    sdltest::clickCenter(win, "btnLtoR");
    fx.app.processEvents();
    check("clicking btnLtoR sent left_to_right to engine", engine.lastDir == "left_to_right");

    // Filter rows via TextBox
    txtFilt->setText("notes");
    if (txtFilt->onTextChanged) txtFilt->onTextChanged();
    fx.app.processEvents();
    check("filter reduced ListView to 1 matching row", lvItems->itemCount() == 1);
    txtFilt->setText("");
    if (txtFilt->onTextChanged) txtFilt->onTextChanged();
    fx.app.processEvents();
    check("clearing filter restored 2 rows", lvItems->itemCount() == 2);

    // Click Sync button on main window
    sdltest::clickCenter(win, "btnSync");
    fx.app.processEvents();
    check("clicking btnSync invoked engine sync", engine.syncCalls == 1);

    // Open New Profile modal dialog by clicking btnNewProf
    sdltest::clickCenter(win, "btnNewProf");
    fx.app.processEvents();
    check("New Profile modal dialog opened", win.hasDialog());

    // Theme switching works cleanly headless
    fx.app.setTheme(velo::Theme::dark());
    fx.app.processEvents();
    check("dark theme applied", win.theme().isDark);
    fx.app.setTheme(velo::Theme::light());
    fx.app.processEvents();
    check("light theme restored", !win.theme().isDark);

    std::printf("Headless VeloSyncView UI tests: %d passed, %d failed\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
