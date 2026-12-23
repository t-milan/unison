#pragma once

#include "ErrorText.h"
#include "SyncReport.h"

#include <velo/Window.h>

namespace unison {

// A problem in plain words, with the engine's message below and a button to copy it
velo::Window& showProblemDialog(velo::Window& parent, const ErrorText& problem);

// What a sync completed and what it did not, by folder pair and by reason
velo::Window& showReportDialog(velo::Window& parent, const SyncReport& report);

} // namespace unison
