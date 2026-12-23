#pragma once

#include "SyncTypes.h"

#include <string>

namespace unison {

// An engine message in the words of someone who doesn't know Unison. The
// message itself stays in detail, for bug reports.
struct ErrorText {
    std::string title;    // Short, without a full stop
    std::string happened;
    std::string effect;   // On the user's files; empty if the caller has to say
    std::string next;     // What to do
    std::string detail;

    std::string toText() const; // To paste into a bug report
};

enum class ErrorStage {
    Compare, // Opening or comparing folders, which changes nothing in them
    Sync,    // The whole sync stopped
    Item,    // One file or folder; the sync went on
};

// code is the engine's error code, empty for an item's error
ErrorText explainError(ErrorStage stage, const std::string& code, const std::string& message);

// Why the desktop cannot open a CLI-only configuration, and what to do
ErrorText explainProfile(const ProfileInfo& profile);

} // namespace unison
