// The problem and report dialogs, offscreen. With --snapshots <dir> it also
// saves what they look like.
#include "ReportDialogs.h"
#include "VeloSyncView.h"

#include <velo/ScrollViewer.h>

#include <sdl_events.h>

#include <cstdio>
#include <string>

namespace {

int gPassed = 0, gFailed = 0;
std::string gSnapshots;

void check(const char* name, bool cond) {
    if (cond) {
        ++gPassed;
    } else {
        ++gFailed;
        std::fprintf(stderr, "FAIL: %s\n", name);
    }
}

using namespace unison;

void snapshot(velo::Window& window, const char* name) {
    window.markDirty();
    window.application().processEvents();
    if (gSnapshots.empty()) return;
    SDL_Surface* image = SDL_RenderReadPixels(SDL_GetRenderer(window.sdlWindow()), nullptr);
    SDL_SavePNG(image, (gSnapshots + "/" + name + ".png").c_str());
    SDL_DestroySurface(image);
}

bool inside(velo::Window& window, const char* id) {
    int w = 0, h = 0;
    SDL_GetWindowSize(window.sdlWindow(), &w, &h);
    const auto& b = window.getById<velo::Widget>(id)->bounds;
    return b.w > 0 && b.h > 0 && b.x >= 0 && b.y >= 0 && b.x + b.w <= w && b.y + b.h <= h;
}

SyncReport example() {
    std::vector<ReconItem> items;
    const auto add = [&](int pair, const std::string& path, const char* status, const char* error = "") {
        ReconItem i;
        i.pairIndex = pair, i.path = path, i.kind = "different", i.direction = "left_to_right", i.fileType = "file";
        i.syncStatus = status, i.syncError = error;
        items.push_back(i);
    };
    for (int i = 0; i < 40; ++i) add(0, "done/" + std::to_string(i), "ok");
    for (int i = 0; i < 25; ++i)
        add(0, "A long folder name for this test/Another long folder name in it/Quarterly report " + std::to_string(i) +
                   " with a rather long name.docx", "failed", "Error in deleting:\nPermission denied [unlink(x)]");
    add(1, "budget.xlsx", "failed", "Destination updated during synchronization\nThe contents of file x have been modified\n");
    add(1, "later.txt", "");
    auto report = makeSyncReport(items, {{"C:/Users/me/Documents", "[Backup]:/Documents"}, {"C:/Users/me/Pictures", "E:/Pictures"}},
                                 {SyncReport::PairState::Finished, SyncReport::PairState::Interrupted}, false, std::nullopt);
    report.config = "Backup";
    report.recycled = 12;
    return report;
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--snapshots") gSnapshots = argv[2];
    for (const bool dark : {false, true}) {
        sdltest::AppFixture fx;
        fx.app.setTheme(dark ? velo::Theme::dark() : velo::Theme::light());
        VeloSyncView view(fx.app);
        auto& main   = view.window();
        auto* button = main.getById<velo::Button>("btnReport");
        check("no report yet", !button->isVisible() && !main.getById<velo::MenuItem>("mnuReport")->isEnabled());

        const auto report = example();
        view.setSyncReport(report, false);
        check("a quiet report only offers itself", button->isVisible() && !main.hasDialog());
        UiCapabilities busy;
        busy.busy = busy.canAbort = true;
        view.setCapabilities(busy);
        check("hidden while busy", !button->isVisible());
        view.setCapabilities({});
        check("back after a comparison", button->isVisible());
        button->click();
        check("the button opens it", main.hasDialog());
        fx.app.processEvents();
        snapshot(main, dark ? "main-dark" : "main");

        // A dialog of its own to look into
        auto& other  = fx.app.createWindow(velo::UIFactory::loadFromMarkup("<Window width=\"300\" height=\"200\" />"));
        auto& dialog = showReportDialog(other, report);
        snapshot(dialog, dark ? "report-dark" : "report");
        auto* scroll = dialog.getById<velo::ScrollViewer>("reportScroll");
        check("fits and scrolls", inside(dialog, "reportBin") && inside(dialog, "reportCopy") && inside(dialog, "reportClose") && inside(dialog, "reportTitle"));
        scroll->scrollTo(0, 100000, velo::ScrollViewer::Scroll::Jump);
        snapshot(dialog, dark ? "report-end-dark" : "report-end");
        dialog.getById<velo::Button>("reportCopy")->click();
        char* copied = SDL_GetClipboardText();
        check("copies all entries", std::string(copied) == report.toText() &&
              std::string(copied).find("report 24 with") != std::string::npos);
        SDL_free(copied);
        dialog.getById<velo::Button>("reportClose")->click();
        check("closes", !other.hasDialog());

        auto& problem = showProblemDialog(other, explainError(ErrorStage::Compare, "fatal",
            "Warning: the archives are locked by another running instance of unison.\nArchive lock in use: "
            "C:\\Users\\me\\.unison\\lkcc19f901a0df0712b58cf35273452565 on host PC\nFinish or close the other comparison."));
        snapshot(problem, dark ? "problem-dark" : "problem");
        check("problem fits", inside(problem, "problemClose") && inside(problem, "problemDetails") && inside(problem, "problemTitle"));
        problem.getById<velo::Button>("problemClose")->click();
        auto& plain = showProblemDialog(other, ErrorText{"Title", "It happened.", "", "Do this.", ""});
        fx.app.processEvents();
        check("nothing to copy without details", !plain.getById<velo::Button>("problemCopy")->isVisible());
    }
    std::printf("Report dialog tests: %d passed, %d failed\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
