#include "EngineProcess.h"
#include "SyncPresenter.h"
#include "VeloSyncView.h"

#include <velo/Application.h>

#include <SDL3/SDL_main.h>
#include <SDL3/SDL_messagebox.h>

#include <exception>
#include <string>

int main(int argc, char* argv[]) try {
    std::string enginePath;
    std::string initialProfile;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--engine" && i + 1 < argc) {
            enginePath = argv[++i];
        } else if (arg == "--profile" && i + 1 < argc) {
            initialProfile = argv[++i];
        }
    }
    if (enginePath.empty()) {
        enginePath = unison::EngineProcess::findDefaultExecutable(argc > 0 ? argv[0] : nullptr);
    }

    velo::Application app;
    unison::EngineProcess engine(enginePath, [&app](std::function<void()> fn) { app.post(std::move(fn)); });
    unison::VeloSyncView view(app);
    unison::SyncPresenter presenter(engine, view);

    if (!initialProfile.empty()) {
        auto prevReady = engine.onReady;
        engine.onReady = [prevReady, &view, initialProfile](const unison::EngineReadyInfo& info) {
            if (prevReady) prevReady(info);
            if (view.onSelectConfig) view.onSelectConfig(initialProfile, true);
        };
    }

    std::string err;
    presenter.initialize(err);

    int rc = app.run();
    presenter.shutdown();
    return rc;
} catch (const std::exception& e) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Unison", e.what(), nullptr);
    return 1;
}
