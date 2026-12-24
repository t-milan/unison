// Headless SDL offscreen UI tests for the FreeFileSync-inspired dual-pane VeloSyncView.

#include "SyncPresenter.h"
#include "VeloSyncView.h"

#include <sdl_events.h>

#include <chrono>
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
    bool moveResult = false;
    int scanCalls = 0;
    int syncCalls = 0;
    std::string lastDir;

    bool start(std::string&) override {
        running = true;
        return true;
    }
    void stop() override { running = false; }
    bool isRunning() const override { return running; }

    void listProfiles(std::function<void(std::vector<ProfileInfo>)> onOk, ErrorFn) override {
        if (onOk) onOk(profiles);
    }
    void createProfile(const std::string& name, const std::string& r1, const std::string& r2, const std::string& label,
                       std::function<void(ProfileInfo)> onOk, ErrorFn) override {
        ProfileInfo p;
        p.name  = name;
        p.label = label;
        p.pairs = {{r1, r2}};
        profiles.push_back(p);
        if (onOk) onOk(p);
    }
    void saveProfile(const ProfileInfo& prof, bool, std::function<void(ProfileInfo)> onOk, ErrorFn) override {
        profiles.push_back(prof);
        if (onOk) onOk(prof);
    }
    void deleteProfile(const std::string&, std::function<void()> onOk, ErrorFn) override {
        if (onOk) onOk();
    }
    void openProfile(const std::string& name, std::function<void(OpenProfileResult)> onOk, ErrorFn) override {
        if (onOk) onOk(OpenProfileResult{name, "C:/L", "C:/R", "L", "R", false});
    }
    void openRoots(const std::string& r1, const std::string& r2, const std::vector<std::string>&,
                   std::function<void(OpenProfileResult)> onOk, ErrorFn, int, bool) override {
        if (onOk) onOk(OpenProfileResult{"", r1, r2, "L", "R", false});
    }
    void selectSession(int, std::function<void()> onOk, ErrorFn) override { onOk(); }
    void closeProfile(std::function<void()> onOk, ErrorFn) override {
        if (onOk) onOk();
    }
    void scan(std::function<void(ScanResult)> onOk, ErrorFn, const ScanFilterParams& = {}) override {
        ++scanCalls;
        if (onOk) {
            if (moveResult) onOk(std::move(scanRes));
            else onOk(scanRes);
        }
    }
    void setDirection(const std::vector<int>& indices, const std::string& dir,
                      std::function<void(DirectionResult)> onOk, ErrorFn) override {
        lastDir = dir;
        for (int idx : indices) {
            if (idx >= 0 && static_cast<size_t>(idx) < scanRes.items.size()) {
                auto& item = scanRes.items[idx];
                if (dir == "skip") {
                    item.direction  = "conflict";
                    item.isConflict = true;
                    item.forced     = true;
                } else {
                    item.direction  = dir;
                    item.isConflict = false;
                    item.forced     = (dir != item.defaultDirection);
                }
            }
        }
        if (onOk) onOk(DirectionResult{static_cast<int>(indices.size()), scanRes.items, scanRes.summary});
    }
    void ignoreItem(int, const std::string&, std::function<void(IgnoreResult)> onOk, ErrorFn) override {
        if (onOk) onOk(IgnoreResult{"Path {x}", true, scanRes.items, scanRes.summary, {}, 0, 0});
    }
    void ignorePath(const std::string& p, const std::string& mode, std::function<void(IgnoreResult)> onOk,
                    ErrorFn) override {
        lastIgnoredPath = p;
        lastIgnoredMode = mode;
        if (onOk) onOk(IgnoreResult{"Path {" + p + "}", false, scanRes.items, scanRes.summary, {}, 0, 0});
    }
    std::string lastIgnoredPath;
    std::string lastIgnoredMode;
    FolderPage folderPage;
    int listCalls = 0;
    void listFolder(int, bool, const std::string&, int, int, std::function<void(FolderPage)> onOk, ErrorFn) override {
        ++listCalls;
        onOk(folderPage);
    }
    void countExcluded(const std::vector<FolderRef>& folders, int, std::function<void(std::vector<ExcludedCount>)> onOk,
                       ErrorFn) override {
        onOk(std::vector<ExcludedCount>(folders.size(), ExcludedCount{0, true}));
    }
    void diffItem(int, std::function<void(DiffResult)> onOk, ErrorFn) override {
        if (onOk) onOk(DiffResult{"Diff", "-a\n+b\n"});
    }
    void sync(bool, std::function<void(SyncResult)> onOk, ErrorFn) override {
        ++syncCalls;
        if (onOk) onOk(SyncResult{static_cast<int>(scanRes.items.size()), 0, {}, {}, 0, false, 0});
    }
    void replyPrompt(int, bool) override {}
    void abortSync() override {}
    int pauseCalls = 0, resumeCalls = 0;
    void pauseSync() override { ++pauseCalls; }
    void resumeSync() override { ++resumeCalls; }
};

OverviewNode overviewFolder(const std::string& key, int64_t bytes, std::vector<OverviewNode> children = {}) {
    const size_t slash = key.rfind('/');
    OverviewNode node;
    node.key         = key;
    node.name        = key.empty() ? "All folders" : slash == std::string::npos ? key : key.substr(slash + 1);
    node.itemCount   = 1;
    node.totalBytes  = bytes;
    node.sizePercent = static_cast<double>(bytes) / 10.0;
    node.children    = std::move(children);
    return node;
}

// The Overview's folders expand and collapse, and stay so while the tree is rebuilt
void testOverviewTree() {
    sdltest::AppFixture fx;
    VeloSyncView view(fx.app);
    auto& win  = view.window();
    auto& list = *win.getById<velo::ListView>("lvOverview");
    std::string picked;
    int picks                     = 0;
    view.onOverviewFolderSelected = [&](const std::string& key) {
        picked = key;
        ++picks;
    };
    auto tree = [](int64_t photos) {
        return overviewFolder("", 1000, {overviewFolder("photos", photos,
                                                        {overviewFolder("photos/2025", 300, {overviewFolder("photos/2025/may", 100)}),
                                                         overviewFolder("photos/2026", 200)}),
                                         overviewFolder("photos-raw", 100)});
    };
    auto names = [&] {
        std::string out;
        for (size_t row = 0; row < list.itemCount(); ++row) out += std::string(list.cellText(row, 0)) + ";";
        return out;
    };
    auto chevron = [&](size_t row) {
        const SDL_Rect at = list.chevronRect(row);
        sdltest::click(win, at.x + at.w / 2, at.y + at.h / 2);
        fx.app.processEvents();
    };
    UiCapabilities idle;
    idle.canCompare = true;
    view.setCapabilities(idle);
    view.setOverviewTree(tree(500), "");
    fx.app.processEvents();
    check("overview starts with the top folders", names() == "All folders;photos;photos-raw;" && list.isSelected(0));
    check("overview shows share, items and size", list.cellText(1, 1) == "50%" && list.cellText(1, 2) == "1" &&
          list.cellText(1, 3) == "500 B" && list.rowToolTip(1) == "photos\n1 item, 500 B");
    check("only folders with folders have a chevron", list.chevronRect(1).w > 0 && list.chevronRect(2).w == 0);

    chevron(1);
    check("expanding a folder keeps the selection", names() == "All folders;photos;2025;2026;photos-raw;" &&
          list.isSelected(0) && picks == 0);
    chevron(2);
    const SDL_Rect may = list.rowRect(3);
    sdltest::click(win, may.x + 80, may.y + may.h / 2);
    fx.app.processEvents();
    check("a nested folder is selected by its path", picked == "photos/2025/may" && picks == 1);

    view.setOverviewTree(tree(400), "photos/2025/may");
    fx.app.processEvents();
    check("a rebuilt tree keeps its open folders and selection",
          names() == "All folders;photos;2025;may;2026;photos-raw;" && list.isSelected(3) &&
              list.cellText(1, 1) == "40%" && picks == 1);

    chevron(1);
    check("collapsing over the selected folder selects the collapsed one",
          names() == "All folders;photos;photos-raw;" && list.isSelected(1) && picked == "photos" && picks == 2);
    chevron(1);
    check("folders inside stay as they were", names() == "All folders;photos;2025;may;2026;photos-raw;");

    view.setOverviewTree(tree(400), "photos-raw");
    chevron(1);
    check("a folder with a similar name isn't inside", list.isSelected(2) && picked == "photos" && picks == 2);
    view.setOverviewTree(tree(400), "photos/2025/may");
    fx.app.processEvents();
    check("a folder selected from elsewhere is shown", list.itemCount() == 6 && list.isSelected(3) && picks == 2);

    win.setFocus(&list);
    sdltest::tap(win, SDLK_LEFT);
    sdltest::tap(win, SDLK_LEFT);
    fx.app.processEvents();
    check("Left goes up a folder, then collapses it", picked == "photos/2025" && names() == "All folders;photos;2025;2026;photos-raw;");

    UiCapabilities busy;
    busy.busy = busy.canAbort = true;
    view.setCapabilities(busy);
    fx.app.processEvents();
    chevron(1);
    check("overview stays as it is while busy", list.itemCount() == 5);
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) testOverviewTree();
    sdltest::AppFixture fx;
    HeadlessFakeEngine engine;
    VeloSyncView view(fx.app);
    SyncPresenter presenter(engine, view);
    velo::Window& win = view.window();

    ProfileInfo job;
    job.guiCompatible = true;
    job.name  = "work";
    job.label = "Work Docs";
    job.pairs = {{"C:/Left", "C:/Right"}};
    engine.profiles.push_back(job);

    // Optional stress run isolates review costs from disk and JSON parsing.
    const bool large = argc == 2 && std::string(argv[1]) == "--large-review";
    engine.moveResult = large;
    const int files = large ? 100000 : 60;
    engine.scanRes.items.reserve(files);
    for (int i = 0; i < files; ++i) {
        ReconItem it;
        it.index            = i;
        it.path             = (i < 30 ? "docs/file_" : "media/pic_") + std::to_string(i) + ".txt";
        if (large) {
            char path[64];
            std::snprintf(path, sizeof(path), "folder-%04d/file-%05d.txt", i / 100, i);
            it.path = path;
        }
        it.kind             = "different";
        it.direction        = (i == 0) ? "conflict" : ((i % 2 == 0) ? "left_to_right" : "right_to_left");
        it.defaultDirection = it.direction;
        it.isConflict       = (i == 0);
        it.sizeBytes        = 512 + i * 10;
        it.root1            = ReplicaState{"file", "modified", "", it.sizeBytes, 1, 1733700000.0, "props", {}, {}, 0};
        it.root2            = ReplicaState{"file", "modified", "", it.sizeBytes, 1, 1733700000.0, "props", {}, {}, 0};
        engine.scanRes.items.push_back(it);
    }

    std::string err;
    check("presenter initialized", presenter.initialize(err));
    engine.onReady(EngineReadyInfo{1, "2.54.0-fork", "C:/tmp"});
    fx.app.processEvents();

    auto* btnCompare  = win.getById<velo::Button>("btnCompare");
    auto* btnSync     = win.getById<velo::Button>("btnSync");
    auto* btnSettings = win.getById<velo::IconButton>("btnSettings");
    auto* lvConfigs   = win.getById<velo::ListView>("lvConfigs");
    auto* lvOverview  = win.getById<velo::ListView>("lvOverview");
    auto* lvLeft      = win.getById<velo::ListView>("lvLeft");
    auto* lvCenter    = win.getById<velo::ListView>("lvCenter");
    auto* lvRight     = win.getById<velo::ListView>("lvRight");
    auto* btnFiltLtoR = win.getById<velo::FilterChip>("btnFilterLtoR");
    auto* btnFiltEq   = win.getById<velo::FilterChip>("btnFilterEqual");
    check("all key dual-pane widgets exist",
          btnCompare && btnSync && btnSettings && lvConfigs && lvOverview && lvLeft && lvCenter && lvRight &&
              btnFiltLtoR && btnFiltEq);
    check("Configuration panel lists 1 saved job", lvConfigs->itemCount() == 1);

    // The empty comparison still accepts drops on the two respective sides.
    auto* empty = win.getById<velo::Border>("emptyPanel");
    auto* title = win.getById<velo::Label>("emptyTitle");
    auto* search = win.getById<velo::TextBox>("txtSearch");
    auto* notice = win.getById<velo::Label>("filterMessage");
    check("initial view guides folder selection", empty->isVisible() && title->getText() == "Choose two folders");
    if (win.onFileDropped) {
        const auto area = empty->bounds;
        win.onFileDropped("C:/DroppedLeft", {area.x + 20, area.y + 20});
        win.onFileDropped("C:/DroppedRight", {area.x + area.w - 20, area.y + 20});
    }
    fx.app.processEvents();
    check("drag-and-drop populated pair 0 paths",
          presenter.folderPairs()[0].left == "C:/DroppedLeft" &&
              presenter.folderPairs()[0].right == "C:/DroppedRight");
    check("Compare button enabled after folder drop", btnCompare->isEnabled());
    check("Compare is primary during setup", btnCompare->isDefault() && title->getText() == "Ready to compare");

    auto* elapsed = win.getById<velo::Label>("syncElapsed");
    auto* status = win.getById<velo::Label>("lblStatus");
    UiCapabilities busy;
    busy.busy = busy.canAbort = true;
    view.setCapabilities(busy);
    view.setStatusText("Scanning   ·   42 entries checked   ·   C:/test/" + std::string(400, 'a'));
    view.setProgress(0.5, true);
    fx.app.processEvents();
    check("busy clock and progress bar have room beside a long path",
          elapsed->isVisible() && elapsed->nextTick() && elapsed->bounds.w > 0 &&
          status->toolTip() == status->getText() && status->bounds.w > 0 &&
          status->bounds.x + status->bounds.w <= win.getById<velo::ProgressBar>("progressBar")->bounds.x);
    elapsed->tick(elapsed->nextTick() + 3661000);
    view.setCapabilities(busy);
    check("clock advances without IPC and survives a busy refresh", elapsed->getText() == "1:01:01");
    view.setProgress(0.0, false);
    UiCapabilities idle;
    idle.canCompare = true;
    view.setCapabilities(idle);
    check("idle stops the clock", !elapsed->isVisible() && !elapsed->nextTick());

    if (large) {
        auto measure = [&](auto action) {
            auto start = std::chrono::steady_clock::now();
            action();
            fx.app.processEvents();
            return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        };
        const size_t rows = files + files / 100;
        double present = measure([&] { view.onCompare(); });
        check("large comparison", lvLeft->itemCount() == rows && lvCenter->itemCount() == rows &&
              lvRight->itemCount() == rows && lvLeft->cellText(1, 0) == "file-00000.txt");
        double jump = measure([&] { lvRight->scrollTo(0, 1000000, velo::ScrollViewer::Scroll::Jump); });
        check("large scroll keeps the panes aligned", lvLeft->offset().y == 1000000 &&
              lvLeft->offset().y == lvRight->offset().y && lvCenter->offset().y == lvRight->offset().y);
        check("last result on both sides", lvLeft->cellText(rows - 1, 0) == "file-99999.txt" &&
              lvRight->cellText(rows - 1, 0) == "file-99999.txt");
        lvRight->scrollTo(0, 10000000, velo::ScrollViewer::Scroll::Jump);
        fx.app.processEvents();
        check("large list end keeps the panes aligned", lvRight->offset().y > 1000000 &&
              lvLeft->offset().y == lvRight->offset().y && lvCenter->offset().y == lvRight->offset().y);
        auto filter = presenter.filters();
        filter.searchText = "FiLE-50000";
        double search = measure([&] { view.onFiltersChanged(filter); });
        check("one search result", lvLeft->itemCount() == 2 && lvLeft->cellText(1, 0) == "file-50000.txt");
        filter.searchText.clear();
        double restore = measure([&] { view.onFiltersChanged(filter); });
        double sort = measure([&] { view.onHeaderClicked(0, 0); });
        check("reversed groups", lvLeft->itemCount() == rows && lvRight->cellText(1, 0) == "file-99999.txt" &&
              lvLeft->cellText(rows - 1, 0) == "file-00000.txt");
        std::printf("{\"files\":%d,\"present_ms\":%.3f,\"jump_ms\":%.3f,\"search_ms\":%.3f,"
                    "\"restore_ms\":%.3f,\"sort_ms\":%.3f}\n", files, present, jump, search, restore, sort);
        return gFailed == 0 ? 0 : 1;
    }

    // 2. Click Compare -> populates all 3 parallel panes (60 files + 2 folder headers = 62 rows) & Overview ListView
    sdltest::clickCenter(win, "btnCompare");
    fx.app.processEvents();
    check("Compare triggered scan", engine.scanCalls == 1);
    check("all 3 parallel ListViews show 62 aligned grouped rows",
          lvLeft->itemCount() == 62 && lvCenter->itemCount() == 62 && lvRight->itemCount() == 62);
    check("Overview ListView populated with root + 2 folders", lvOverview->itemCount() == 3);
    check("Synchronize button enabled", btnSync->isEnabled());
    check("review replaces setup without making Sync the Enter action",
          !empty->isVisible() && !btnCompare->isDefault() && !btnSync->isDefault());
    check("destination plan counts replacements",
          win.getById<velo::Label>("lblFooterRight")->getText().find("29 replacements") != std::string::npos);
    sdltest::tap(win, SDLK_F, SDL_KMOD_CTRL);
    fx.app.processEvents();
    check("Ctrl+F focuses path search", win.focusedWidget() == search);
    sdltest::press(win, SDLK_M);
    sdltest::typeText(win, "missing.txt");
    sdltest::key(win, SDLK_M, false);
    fx.app.processEvents();
    check("empty search explains hidden work", title->getText() == "No results in this view" &&
          notice->isVisible() && notice->getText().find("59 actions hidden") != std::string::npos);
    sdltest::tap(win, SDLK_RETURN);
    fx.app.processEvents();
    check("Enter in search does not sync", !win.hasDialog() && !engine.syncCalls);
    sdltest::tap(win, SDLK_ESCAPE);
    fx.app.processEvents();
    check("Escape restores all paths", search->getText().empty() && lvLeft->itemCount() == 62);

    // 3. Synchronized vertical scrolling across all 3 panes
    lvRight->scrollTo(0, 180, velo::ScrollViewer::Scroll::Jump);
    fx.app.processEvents();
    check("vertical scroll pixel-locked across Left, Center, Right",
          lvRight->offset().y > 0 && lvLeft->offset().y == lvRight->offset().y &&
              lvCenter->offset().y == lvRight->offset().y);
    // Only the right pane has a vertical bar. Equal viewport heights keep the last rows aligned.
    lvRight->scrollTo(0, 1000000, velo::ScrollViewer::Scroll::Jump);
    fx.app.processEvents();
    check("list end pixel-locked across Left, Center, Right",
          lvRight->offset().y > 180 && lvLeft->offset().y == lvRight->offset().y &&
              lvCenter->offset().y == lvRight->offset().y);
    lvRight->scrollTo(0, 0, velo::ScrollViewer::Scroll::Jump);
    fx.app.processEvents();

    // 4. Synchronized row selection across all 3 panes (row 2 is first non-conflict file under 'docs')
    SDL_Rect r2 = lvLeft->rowRect(2);
    sdltest::click(win, r2.x + 20, r2.y + r2.h / 2);
    fx.app.processEvents();
    check("selecting row 2 on Left selected row 2 on Center and Right",
          lvLeft->isSelected(2) && lvCenter->isSelected(2) && lvRight->isSelected(2));

    // 5. Clicking checkbox slot of Center cell toggles exclude (skip)
    SDL_Rect c2 = lvCenter->cellRect(2, 0);
    sdltest::click(win, c2.x + 12, c2.y + c2.h / 2);
    fx.app.processEvents();
    check("clicking center checkbox toggled skip", engine.lastDir == "skip");

    // 6. Clicking arrow slot of Center cell cycles direction
    sdltest::click(win, c2.x + c2.w - 16, c2.y + c2.h / 2);
    fx.app.processEvents();
    check("clicking center arrow cycled direction to left_to_right", engine.lastDir == "left_to_right");

    // 7. Bottom view filter toggle button hides Left->Right rows
    sdltest::clickCenter(win, "btnFilterLtoR");
    fx.app.processEvents();
    check("toggling Left->Right filter reduced visible rows", lvLeft->itemCount() < 62);
    view.onOverviewFolderSelected("docs");
    fx.app.processEvents();
    sdltest::clickCenter(win, "btnShowAll");
    fx.app.processEvents();
    check("show all resets folder, chips and hidden count", lvLeft->itemCount() == 62 &&
          lvOverview->isSelected(0) && btnFiltLtoR->isChecked() && !notice->isVisible() &&
          presenter.stats().hiddenActions == 0);

    // 8. Click Synchronize
    sdltest::clickCenter(win, "btnSync");
    fx.app.processEvents();
    check("clicking Synchronize ran engine sync", engine.syncCalls == 1);
    check("completed comparison hides the plan", !win.getById<velo::Border>("planFooter")->isVisible() &&
          !btnSync->isEnabled() && btnCompare->isDefault());

    // 9. Add & remove multiple folder pairs via '+' and '-' buttons (regression test for deferred rebuild)
    for (int expected = 2; expected <= 4; ++expected) {
        if (auto* btnAdd = view.addPairButton()) {
            sdltest::click(win, btnAdd->bounds.x + btnAdd->bounds.w / 2, btnAdd->bounds.y + btnAdd->bounds.h / 2);
        }
        fx.app.processEvents();
        fx.app.processEvents();
        check("clicking '+' added folder pair safely", presenter.folderPairs().size() == static_cast<size_t>(expected));
    }
    if (auto* btnRem = view.removePairButton(2)) {
        sdltest::click(win, btnRem->bounds.x + btnRem->bounds.w / 2, btnRem->bounds.y + btnRem->bounds.h / 2);
    }
    fx.app.processEvents();
    fx.app.processEvents();
    check("clicking '-' removed folder pair safely", presenter.folderPairs().size() == 3);
    check("pair changes cleared the old review", lvLeft->itemCount() == 0 && empty->isVisible());
    view.onCompare();
    fx.app.processEvents();

    // 10. Context menu Exclude via filter submenu adapts to file (3 choices incl. *.ext) vs folder (2 choices, no ext)
    if (auto* cm = lvLeft->contextMenu(); cm && cm->onOpening) {
        // Row 0 is synthetic folder header "docs"
        lvLeft->selectRow(0);
        cm->onOpening(*lvLeft);
        const velo::MenuItem* exclSub = nullptr;
        for (const auto& item : cm->items()) {
            if (item->getText() == "Exclude via filter") {
                exclSub = item.get();
                break;
            }
        }
        check("context menu has Exclude via filter submenu", exclSub != nullptr);
        if (exclSub) {
            check("folder row shows 2 filter choices (no extension option)",
                  exclSub->items().size() == 2 && exclSub->items()[0]->getText() == "*\\docs\\" &&
                      exclSub->items()[1]->getText() == "\\docs\\");
        }
        // Row 2 is file "docs/file_01.txt" (or similar .txt file)
        lvLeft->selectRow(2);
        cm->onOpening(*lvLeft);
        if (exclSub) {
            check("file row shows 3 filter choices starting with *.txt",
                  exclSub->items().size() == 3 && exclSub->items()[0]->getText() == "*.txt");
        }
    }

    engine.scanRes.items.clear();
    engine.scanRes.equalCount = 2;
    engine.scanRes.equalItems = {EqualItem{0, "same.txt", "file", 50, 0}};
    view.onCompare();
    fx.app.processEvents();
    check("matching comparison explains next step", title->getText() == "No differences found" && !btnSync->isEnabled());
    sdltest::clickCenter(win, "btnFilterEqual");
    fx.app.processEvents();
    check("matching sample disclosed", lvLeft->itemCount() == 1 && notice->isVisible() &&
          notice->getText().find("1 of 2") != std::string::npos);

    // 11. Unified Settings & Filter modal dialog opens on each of its tabs
    auto& settingsDialog = view.openUnifiedSettingsDialog(0);
    fx.app.processEvents();
    auto* parallel = settingsDialog.getById<velo::CheckBox>("chkParallelHash");
    auto* apply = settingsDialog.getById<velo::Button>("dlgSetOk");
    check("automatic parallel reads are on and the comparison tab fits",
          parallel && parallel->isVisible() && parallel->isChecked() && parallel->bounds.h > 0 &&
          parallel->bounds.y + parallel->bounds.h <= apply->bounds.y);
    if (argc == 3 && std::string(argv[1]) == "--snapshots") {
        SDL_Surface* s = SDL_RenderReadPixels(SDL_GetRenderer(settingsDialog.sdlWindow()), nullptr);
        SDL_SavePNG(s, (std::string(argv[2]) + "/comparison.png").c_str());
        SDL_DestroySurface(s);
    }
    check("automatic comparison is the default",
          settingsDialog.getById<velo::RadioButton>("optCompareAuto")->isChecked());
    sdltest::clickCenter(settingsDialog, "optCompareTimeSize");
    settingsDialog.getById<velo::TextBox>("txtTimeShift")->setText("90");
    sdltest::clickCenter(settingsDialog, "dlgSetOk");
    fx.app.processEvents();
    check("an invalid time shift keeps the settings open",
          win.hasDialog() && presenter.settings().compareBy == CompareBy::Automatic);
    settingsDialog.getById<velo::TextBox>("txtTimeShift")->setText(" 1, 4:30 ");
    sdltest::clickCenter(settingsDialog, "chkParallelHash");
    sdltest::clickCenter(settingsDialog, "chkOpenEachFile");
    fx.app.processEvents();
    check("direct metadata checks still allow choosing independent drive reads",
          !parallel->isChecked() && parallel->isEnabled());
    sdltest::clickCenter(settingsDialog, "chkOpenEachFile");
    settingsDialog.getById<velo::TabControl>("settingsTabs")->setSelectedIndex(2);
    fx.app.processEvents();
    sdltest::clickCenter(settingsDialog, "chkDetectMoves");
    fx.app.processEvents();
    auto* binFolder = settingsDialog.getById<velo::TextBox>("txtRecycleFolder");
    check("the Recycle Bin is on, with nothing for the rest",
          settingsDialog.getById<velo::CheckBox>("chkRecycle")->isChecked() && binFolder->isEnabled() &&
              binFolder->getText().empty());
    sdltest::clickCenter(settingsDialog, "chkRecycle");
    fx.app.processEvents();
    check("the folder is only for the Recycle Bin", !binFolder->isEnabled());
    sdltest::clickCenter(settingsDialog, "chkRecycle");
    fx.app.processEvents();
    binFolder->setText("E:/Old");
    fx.app.processEvents();
    if (argc == 3 && std::string(argv[1]) == "--snapshots") {
        SDL_Surface* s = SDL_RenderReadPixels(SDL_GetRenderer(settingsDialog.sdlWindow()), nullptr);
        SDL_SavePNG(s, (std::string(argv[2]) + "/synchronization.png").c_str());
        SDL_DestroySurface(s);
    }
    sdltest::clickCenter(settingsDialog, "dlgSetOk");
    fx.app.processEvents();
    check("Apply disables parallel reads",
          presenter.settings().parallelReads == ParallelReads::Off && !win.hasDialog());
    check("Apply sets the comparison method and time shift",
          presenter.settings().compareBy == CompareBy::TimeSize && presenter.settings().timeShift == "1, 4:30" &&
          presenter.settings().detectMoves && presenter.settings().recycleBin &&
              presenter.settings().recycleFolder == "E:/Old" &&
          win.getById<velo::Label>("lblModeBadge")->getText().find("Time and size  |  Time shift 1, 4:30") !=
              std::string::npos);
    sdltest::clickCenter(win, "btnFilter");
    fx.app.processEvents();
    check("Filter button opened unified Settings modal dialog", win.hasDialog());
    fx.app.setTheme(velo::Theme::dark());
    fx.app.processEvents();
    check("dark theme applied with modern Filter dialog open", win.theme().isDark);
    fx.app.setTheme(velo::Theme::light());
    fx.app.processEvents();
    check("light theme restored", !win.theme().isDark);

    // Exercise the toolbar guard in a separate window, without a real transfer.
    HeadlessFakeEngine guardedEngine;
    VeloSyncView guarded(fx.app);
    SyncPresenter guardedPresenter(guardedEngine, guarded);
    guarded.onFolderPathChanged(0, false, "C:/Left");
    guarded.onFolderPathChanged(0, true, "C:/Right");
    ReconItem deletion;
    deletion.kind = "different";
    deletion.path = "gone";
    deletion.direction = "left_to_right";
    deletion.isDeletion = true;
    guardedEngine.scanRes.items = {deletion};
    guarded.onCompare();
    auto filters = guardedPresenter.filters();
    filters.showDeletes = false;
    guarded.onFiltersChanged(filters);
    fx.app.processEvents();
    check("hidden deletion identified", guarded.window().getById<velo::Label>("filterMessage")
          ->getText().find("1 deletion") != std::string::npos);
    sdltest::clickCenter(guarded.window(), "btnSync");
    fx.app.processEvents();
    check("toolbar requires review of hidden deletion", guarded.window().hasDialog() && !guardedEngine.syncCalls);

    // Each way out of the question about many deletions
    {
        HeadlessFakeEngine deleteEngine;
        VeloSyncView deletes(fx.app);
        SyncPresenter deletePresenter(deleteEngine, deletes);
        velo::Window& w = deletes.window();
        deletes.onFolderPathChanged(0, false, "C:/Left");
        deletes.onFolderPathChanged(0, true, "C:/Right");
        ReconItem many = deletion;
        many.root1.emplace();
        many.root1->type = "absent";
        many.root1->status = "deleted";
        many.root2.emplace();
        many.root2->type = "dir";
        many.root2->status = "unchanged";
        many.root2->itemCount = 304;
        deleteEngine.scanRes.items = {many};
        auto ask = [&]() {
            deletes.onCompare();
            fx.app.processEvents();
            sdltest::clickCenter(w, "btnSync");
            fx.app.processEvents();
            return w.hasDialog() && deletes.questionBox() && !deleteEngine.syncCalls;
        };
        auto choose = [&](const char* button) {
            if (deletes.questionBox()) sdltest::clickCenter(*deletes.questionBox(), button);
            fx.app.processEvents();
        };
        // The arrow of the last row lists the folder
        deletes.onCompare();
        fx.app.processEvents();
        for (int i = 0; i < 303; ++i) deleteEngine.folderPage.entries.push_back(DirChild{"f" + std::to_string(i), "file", 1, 1, 0.0, {}});
        deleteEngine.folderPage.total = 303;
        auto* files = w.getById<velo::ListView>("lvRight");
        check("unlisted items are one row", files->itemCount() == 2 && files->cellText(1, 0) == "303 items, not listed");
        const SDL_Rect more = files->cellRect(1, 0);
        sdltest::click(w, more.x + static_cast<int>(30 * w.scale()), more.y + more.h / 2);
        fx.app.processEvents();
        check("clicking its arrow lists them", deleteEngine.listCalls == 1 && files->itemCount() == 304 &&
              files->cellText(1, 0) == "f0");

        check("many deletions ask", ask());
        choose("button1");
        check("Cancel doesn't sync", !w.hasDialog() && !deleteEngine.syncCalls);
        check("and asks again", ask());
        choose("button0");
        check("Review filters the list", !w.hasDialog() && !deleteEngine.syncCalls &&
              !deletePresenter.filters().showLeftToRight && deletePresenter.filters().showDeletes);
        check("Sync asks after the review", ask());
        choose("button2");
        check("Delete and sync starts it", !w.hasDialog() && deleteEngine.syncCalls == 1);
    }

    // A renamed folder opens with its arrow, a double-click or Enter
    {
        HeadlessFakeEngine renameEngine;
        VeloSyncView renames(fx.app);
        SyncPresenter renamePresenter(renameEngine, renames);
        velo::Window& w = renames.window();
        renames.onFolderPathChanged(0, false, "C:/Left");
        renames.onFolderPathChanged(0, true, "C:/Right");
        ReconItem folder;
        folder.kind = "different";
        folder.path = "Old";
        folder.direction = folder.defaultDirection = "left_to_right";
        folder.renamesToRight = folder.renamesToLeft = true;
        folder.root1.emplace();
        folder.root1->type = "dir";
        folder.root1->status = "moved_out";
        folder.root1->movedPath = "New";
        folder.root2.emplace();
        folder.root2->type = "dir";
        folder.root2->status = "unchanged";
        DirChild file;
        file.name = "a.txt";
        file.type = "file";
        folder.root2->children = {file, file};
        renameEngine.scanRes.items = {folder};
        renames.onCompare();
        fx.app.processEvents();
        auto* left   = w.getById<velo::ListView>("lvLeft");
        auto* center = w.getById<velo::ListView>("lvCenter");
        check("a renamed folder starts closed", left->itemCount() == 1 && left->cellText(0, 0) == "New");
        const SDL_Rect cell = left->cellRect(0, 0);
        const auto arrow = [&] { sdltest::click(w, cell.x + 11, cell.y + cell.h / 2); fx.app.processEvents(); };
        arrow();
        check("its arrow opens it in every pane", left->itemCount() == 3 && center->itemCount() == 3 &&
              !center->selectedRanges().empty() && center->selectedRanges().front() == velo::RowRange{0, 0});
        const SDL_Rect inside = center->cellRect(1, 0);
        sdltest::click(w, inside.x + inside.w - 20, inside.y + inside.h / 2);
        fx.app.processEvents();
        check("clicking beside a file inside changes nothing", renamePresenter.stats().toRight.renamed == 1);
        arrow();
        check("and closes it", left->itemCount() == 1 && center->itemCount() == 1);
        left->onItemInvoked(0);
        check("so does Enter", left->itemCount() == 3);
        const SDL_Rect action = center->cellRect(0, 0);
        sdltest::click(w, action.x + action.w - 20, action.y + action.h / 2);
        fx.app.processEvents();
        check("clicking Rename still changes the direction", renamePresenter.stats().toRight.renamed == 0);
    }

    // Unsaved changes: the marker, the prompt and closing
    {
        HeadlessFakeEngine jobEngine;
        for (const char* name : {"first", "second"}) {
            ProfileInfo job;
            job.name = name;
            job.guiCompatible = true;
            job.pairs = {{"C:/Left", "C:/Right"}};
            jobEngine.profiles.push_back(job);
        }
        VeloSyncView jobs(fx.app);
        SyncPresenter jobPresenter(jobEngine, jobs);
        velo::Window& w = jobs.window();
        auto* list   = w.getById<velo::ListView>("lvConfigs");
        auto* notice = w.getById<velo::Grid>("unsavedNotice");
        jobEngine.onReady(EngineReadyInfo{1, "2.54.0-fork", "C:/tmp/unison"});
        jobs.onSelectConfig("first", false);
        fx.app.processEvents();
        check("saved job is not marked", !notice->isVisible() && list->cellText(0, 0) == "first");
        velo::Window& unchanged = jobs.openUnifiedSettingsDialog(0);
        fx.app.processEvents();
        sdltest::clickCenter(unchanged, "dlgSetOk");
        fx.app.processEvents();
        check("applying unchanged settings leaves no mark", !w.hasDialog() && !notice->isVisible());

        jobs.onFolderPathChanged(0, false, "C:/Other");
        fx.app.processEvents();
        check("unsaved job is marked", notice->isVisible() && list->cellText(0, 0) == "first*" &&
              list->cellText(1, 0) == "second" && !list->selectedRanges().empty());
        const SDL_Rect other = list->cellRect(1, 0);
        sdltest::click(w, other.x + other.w / 2, other.y + other.h / 2);
        fx.app.processEvents();
        const auto selected = list->selectedRanges();
        check("choosing another job asks and keeps the open one selected", w.hasDialog() &&
              jobPresenter.activeConfig() == "first" && !selected.empty() && selected.front().first == 0);
        if (jobs.questionBox()) sdltest::clickCenter(*jobs.questionBox(), "button2");
        fx.app.processEvents();
        check("Cancel keeps the job and its changes", !w.hasDialog() && notice->isVisible());
        sdltest::clickCenter(w, "btnSaveChanges");
        fx.app.processEvents();
        check("Save clears the mark", !notice->isVisible() && list->cellText(0, 0) == "first");
        jobs.onFolderPathChanged(0, false, "C:/Third");
        w.getById<velo::MenuItem>("mnuExit")->onClick();
        fx.app.processEvents();
        check("Exit asks before closing", w.isOpen() && w.hasDialog());
        if (jobs.questionBox()) sdltest::clickCenter(*jobs.questionBox(), "button1");
        fx.app.processEvents();
        check("Don't save closes the window", jobs.isClosed());
    }

    std::printf("Headless dual-pane VeloSyncView UI tests: %d passed, %d failed\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
