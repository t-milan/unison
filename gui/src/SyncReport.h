#pragma once

#include "ErrorText.h"
#include "SyncTypes.h"

#include <ctime>
#include <optional>
#include <string>
#include <vector>

namespace unison {

// What became of a sync, kept until the next one. Counts are actions, as in
// the list: a copied folder is one.
struct SyncReport {
    enum class Outcome { Complete, Incomplete, Cancelled, Failed };

    enum class PairState {
        NotReached,  // The sync ended before this pair
        Interrupted, // It ended during this pair, without a result
        Finished,    // The engine returned a result
    };

    struct Pair {
        size_t number = 0; // As shown in the window, from 1
        FolderPair folders;
        PairState state = PairState::NotReached;
        int completed   = 0;
        int partial     = 0; // Folders without the items Compare could not read
        int failed      = 0;
        int notDone     = 0; // Not started, or cancelled halfway
        int unknown     = 0; // The engine stopped without reporting them
        int skipped     = 0; // Conflicts and actions the user left out
        int unreadable  = 0; // Compare could not read them

        int planned() const { return completed + partial + failed + notDone + unknown; }
        std::string text() const;
    };

    struct Entry {
        size_t pair = 0; // Pair::number
        std::string path;
        std::string detail; // The engine's message
    };

    // Everything that went wrong for one reason
    struct Issue {
        ErrorText text; // Without a detail; each entry has its own
        std::vector<Entry> entries;
    };

    std::string program; // Name and versions, for bug reports
    std::string config;  // Empty for an unsaved job
    std::time_t finished = 0;
    Outcome outcome      = Outcome::Complete;
    std::vector<Pair> pairs;
    std::vector<Issue> issues;
    std::optional<ErrorText> failure; // Why the whole sync stopped
    // Files and folders that were deleted or replaced
    int recycled     = 0; // In the Recycle Bin
    int keptInFolder = 0;
    std::string folder;

    std::string title() const;
    std::string summary() const; // One line
    // Worth interrupting the user for. A cancelled sync alone is not.
    bool needsAttention() const { return failure || !issues.empty() || total(&Pair::unknown) > 0; }
    int total(int Pair::*count) const;
    std::string oldVersions() const; // Where they are and how to get them back. Empty without any
    std::string toText() const; // All of it, to paste elsewhere
};

// Builds the report from the outcomes recorded in items, and marks the actions
// that were not done there too. states and pairs are indexed by pair.
SyncReport makeSyncReport(std::vector<ReconItem>& items, const std::vector<FolderPair>& pairs,
                          const std::vector<SyncReport::PairState>& states, bool cancelled,
                          std::optional<ErrorText> failure);

} // namespace unison
