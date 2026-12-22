// The sync progress window, offscreen. With --snapshots <dir> it also saves
// what it looks like.
#include "VeloSyncView.h"

#include <velo/TimeChart.h>

#include <sdl_events.h>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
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
    if (gSnapshots.empty()) return;
    window.markDirty();
    window.application().processEvents();
    SDL_Surface* image = SDL_RenderReadPixels(SDL_GetRenderer(window.sdlWindow()), nullptr);
    SDL_SavePNG(image, (gSnapshots + "/" + name + ".png").c_str());
    SDL_DestroySurface(image);
}

// The mockup: large files, then thumbnails
SyncProgressState example() {
    SyncProgressState s;
    s.from          = "Projects";
    s.to            = "Backup SSD";
    s.fraction      = 0.68;
    s.timeText      = "About 3–5 min remaining";
    s.bytesText     = "34.0 of 50.0 GB";
    s.itemsText     = "8,240 of 12,000 items";
    s.elapsedText   = "8:12";
    s.operation     = SyncOperation::CopyingSmallFiles;
    s.operationText = "Copying small files";
    s.note          = "Small files copy more slowly";
    s.path          = "Textures/Thumbnails/oak_042.png";
    s.elapsed       = 492;
    s.canPause = s.canStop = true;
    for (int i = 0; i <= 984; ++i) {
        const double t = i * 0.5, wave = std::sin(i * 0.9) + std::sin(i * 0.37);
        const bool small = t > 470;
        s.newSamples.push_back({t, (small ? 4.2 + 0.4 * wave : 92 + 6 * wave) * 1024 * 1024,
                                small ? 210 + 14 * wave : 3 + wave});
    }
    s.activeTime = 492;
    return s;
}

std::string text(velo::Window& window, const char* id) { return window.getById<velo::Label>(id)->getText(); }

int height(velo::Window& window) {
    int w = 0, h = 0;
    SDL_GetWindowSize(window.sdlWindow(), &w, &h);
    return h;
}

// Every visible widget lies inside the window
bool fits(velo::Window& window) {
    int w = 0, h = 0;
    SDL_GetWindowSize(window.sdlWindow(), &w, &h);
    for (const char* id : {"to", "time", "percent", "items", "note", "path", "span", "transfer", "itemSpeed", "pause",
                           "stop", "elapsed"}) {
        auto* widget = window.getById<velo::Widget>(id);
        const auto& b = widget->bounds;
        if (widget->isVisible() && (b.x < 0 || b.y < 0 || b.x + b.w > w || b.y + b.h > h)) {
            std::fprintf(stderr, "%s is outside: %d,%d %dx%d in %dx%d\n", id, b.x, b.y, b.w, b.h, w, h);
            return false;
        }
    }
    return true;
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--snapshots") gSnapshots = argv[2];
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / ("velounison-progress-" + std::to_string(SDL_GetPerformanceCounter()));
    fs::create_directories(dir);
    const auto file = dir / "veloUnison-desktop.json";

    {
        sdltest::AppFixture fx;
        fx.app.setTheme(velo::Theme::light());
        VeloSyncView view(fx.app);
        view.setArchiveDir(dir.u8string());
        auto& main    = view.window();
        auto* details = main.getById<velo::Button>("btnDetails");
        int stops = 0, pauses = 0;
        bool pausedTo = false;
        view.onAbort  = [&] { ++stops; };
        view.onPause  = [&](bool pause) { ++pauses; pausedTo = pause; };

        auto state    = example();
        auto early    = state;
        early.elapsed = 0.3;
        early.newSamples.clear();
        view.setSyncProgress(&early);
        check("a very short sync opens no window", !view.progressWindow());
        view.setSyncProgress(&state);
        fx.app.processEvents();
        check("a longer one does", view.progressWindow() && !details->isVisible());
        velo::Window* window = view.progressWindow();
        auto* transfer       = window->getById<velo::TimeChart>("transfer");
        auto* items          = window->getById<velo::TimeChart>("itemSpeed");
        check("texts", text(*window, "time") == state.timeText && text(*window, "percent") == "68%" &&
              text(*window, "bytes") == state.bytesText && text(*window, "items") == state.itemsText &&
              text(*window, "elapsed") == "8:12" && text(*window, "operation") == "Copying small files");
        check("path is spaced out, whole in the tooltip",
              text(*window, "path") == "Textures / Thumbnails / oak_042.png" &&
              window->getById<velo::Label>("path")->toolTip() == state.path);
        check("current speeds", text(*window, "transferNow").find(" MB/s") != std::string::npos &&
              text(*window, "itemsNow").find(" items/s") != std::string::npos);
        check("everything fits", fits(*window));
        snapshot(*window, "light");

        // Both charts over one time axis, with one mark
        check("charts line up", transfer->plotArea().x == items->plotArea().x &&
              transfer->plotArea().w == items->plotArea().w && transfer->points().size() == 985);
        const auto plot = transfer->plotArea();
        sdltest::mouseMove(*window, plot.x + plot.w * 3 / 4, plot.y + 10);
        fx.app.processEvents();
        check("hovering marks both charts", transfer->hoveredPoint() && items->hoveredPoint() &&
              transfer->hoveredPoint()->time == items->hoveredPoint()->time);
        snapshot(*window, "hover");
        sdltest::mouseMove(*window, 5, 5);
        fx.app.processEvents();

        // Time windows
        auto* span = window->getById<velo::ComboBox>("span");
        window->setFocus(span);
        sdltest::tap(*window, SDLK_DOWN);
        fx.app.processEvents();
        check("five minutes", transfer->timeSpan() == 300 && items->timeSpan() == 300);
        sdltest::tap(*window, SDLK_DOWN);
        fx.app.processEvents();
        check("entire session", transfer->timeSpan() == 0 && std::abs(items->visibleSpan() - 492) < 1);
        snapshot(*window, "session");

        // Collapsing
        const int tall = height(*window);
        sdltest::clickCenter(*window, "toggle");
        fx.app.processEvents();
        const int low = height(*window);
        check("collapsing shrinks the window", !transfer->isVisible() && !span->isVisible() && low == tall - SyncProgressWindow::kChartsHeight);
        check("collapsed fits", fits(*window));
        snapshot(*window, "collapsed");
        check("choices are saved", DesktopPreferences::load(dir.u8string()).performanceSeconds == 0 &&
              !DesktopPreferences::load(dir.u8string()).performanceExpanded);

        // Closing it leaves the sync alone; Details brings it back with its past
        SDL_Event close{};
        close.type            = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
        close.window.windowID = sdltest::idOf(*window);
        SDL_PushEvent(&close);
        fx.app.processEvents();
        check("closing hides it and offers Details", !view.progressWindow() && details->isVisible() && !stops);
        state.newSamples = {{492.5, 5 * 1024 * 1024, 100}};
        view.setSyncProgress(&state);
        fx.app.processEvents();
        check("it stays closed", !view.progressWindow());
        sdltest::clickCenter(main, "btnDetails");
        fx.app.processEvents();
        window = view.progressWindow();
        check("Details opens it", window && !details->isVisible());
        transfer = window->getById<velo::TimeChart>("transfer");
        check("with the whole history, collapsed as before", transfer->points().size() == 986 &&
              !transfer->isVisible() && height(*window) == low && transfer->timeSpan() == 0);
        sdltest::clickCenter(*window, "toggle");
        fx.app.processEvents();
        check("expanding restores the height", height(*window) == tall && fits(*window));

        // Buttons
        sdltest::clickCenter(*window, "pause");
        fx.app.processEvents();
        check("pause", pauses == 1 && pausedTo);
        state.newSamples.clear();
        state.paused        = true;
        state.operation     = SyncOperation::Paused;
        state.operationText = "Paused";
        state.note.clear();
        view.setSyncProgress(&state);
        fx.app.processEvents();
        check("becomes Resume", window->getById<velo::Button>("pause")->getText() == "Resume" &&
              text(*window, "transferNow") == "–");
        snapshot(*window, "paused");
        sdltest::clickCenter(*window, "pause");
        fx.app.processEvents();
        check("resume", pauses == 2 && !pausedTo);
        sdltest::clickCenter(*window, "stop");
        fx.app.processEvents();
        check("stop", stops == 1);

        // Slow, long names and path, dark, 150%
        fx.app.setTheme(velo::Theme::dark());
        state               = example();
        state.newSamples.clear();
        state.from          = "A folder with quite a long name of its own";
        state.to            = "E:";
        state.pairText      = "Pair 2 of 3";
        state.timeText      = "About 1 h 15 min – 2 h 30 min remaining";
        state.path          = "Library/" + std::string(90, 'x') + "/holiday.jpg";
        state.operation     = SyncOperation::CopyingLargeFile;
        state.operationText = "Copying a large file";
        state.note          = "Stalled for 125 s, drive may be busy";
        state.slow          = true;
        view.setSyncProgress(&state);
        fx.app.processEvents();
        check("long texts fit", fits(*window) && !window->getById<velo::Label>("time")->shownText().empty());
        const auto shown = window->getById<velo::Label>("path")->shownText();
        check("a cut path keeps the file name", shown.size() < 100 && shown.rfind("holiday.jpg") == shown.size() - 11);
        check("the reason fits", window->getById<velo::Label>("note")->shownText() == state.note);
        snapshot(*window, "dark");
        fx.app.setScaleFactor(1.5f);
        fx.app.processEvents();
        check("fits at 150%", fits(*window));
        snapshot(*window, "dark150");
        fx.app.setScaleFactor(1.0f);

        // A question belongs to the window in front, and the end closes it
        view.showConfirmPrompt(3, "Question", "Really?", "Yes", "No");
        fx.app.processEvents();
        check("questions open over it", window->hasDialog() && !main.hasDialog());
        view.setSyncProgress(nullptr);
        fx.app.processEvents();
        check("the end of the sync closes it", !view.progressWindow() && !details->isVisible());
        view.setSyncProgress(&state);
        fx.app.processEvents();
        check("the next sync starts with empty charts", view.progressWindow() &&
              view.progressWindow()->getById<velo::TimeChart>("transfer")->points().empty());
        main.close();
        fx.app.processEvents();
        check("closing the main window closes it too", !view.progressWindow());
    }
    {
        // Damaged preferences, and settings of a newer version
        std::ofstream(file, std::ios::trunc) << "{ not json";
        check("damaged preferences are ignored", DesktopPreferences::load(dir.u8string()).performanceExpanded);
        std::ofstream(file, std::ios::trunc) << R"({"later": 5, "performanceSeconds": 77})";
        auto prefs = DesktopPreferences::load(dir.u8string());
        check("unknown time spans are ignored", prefs.performanceSeconds == 60);
        prefs.performanceExpanded = false;
        prefs.save(dir.u8string());
        std::ifstream in(file);
        const std::string saved((std::istreambuf_iterator<char>(in)), {});
        check("saving keeps other settings", saved.find("\"later\"") != std::string::npos &&
              saved.find("false") != std::string::npos);
    }
    fs::remove_all(dir);

    std::printf("Sync progress window tests: %d passed, %d failed\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
