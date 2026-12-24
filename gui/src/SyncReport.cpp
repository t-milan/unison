#include "SyncReport.h"

#include <algorithm>
#include <sstream>

namespace unison {

namespace {

std::string counted(int n, const char* what) { return std::to_string(n) + " " + what; }

std::string join(const std::vector<std::string>& parts, const char* separator) {
    std::string out;
    for (const auto& part : parts) out += (out.empty() ? "" : separator) + part;
    return out;
}

std::vector<std::string> countTexts(int completed, int partial, int failed, int notDone, int unknown, int skipped,
                                    int unreadable) {
    std::vector<std::string> parts{counted(completed, "completed")};
    if (partial) parts.push_back(counted(partial, "partly completed"));
    if (failed) parts.push_back(counted(failed, "failed"));
    if (notDone) parts.push_back(counted(notDone, "not done"));
    if (unknown) parts.push_back(counted(unknown, "not confirmed"));
    if (skipped) parts.push_back(counted(skipped, "skipped"));
    if (unreadable) parts.push_back(counted(unreadable, "could not be compared"));
    return parts;
}

bool isFolder(const ReconItem& item) {
    return item.fileType == "dir" || (item.root1 && item.root1->type == "dir") ||
           (item.root2 && item.root2->type == "dir");
}

} // namespace

std::string SyncReport::Pair::text() const {
    if (state == PairState::NotReached && planned() > 0) return "Not started   ·   " + counted(notDone, "not done");
    if (planned() == 0 && skipped == 0 && unreadable == 0) return "No changes";
    return join(countTexts(completed, partial, failed, notDone, unknown, skipped, unreadable), "   ·   ");
}

int SyncReport::total(int Pair::*count) const {
    int sum = 0;
    for (const auto& pair : pairs) sum += pair.*count;
    return sum;
}

std::string SyncReport::title() const {
    switch (outcome) {
    case Outcome::Cancelled:  return "Sync cancelled";
    case Outcome::Failed:     return "Sync stopped";
    case Outcome::Incomplete: return "Sync incomplete";
    case Outcome::Complete:   break;
    }
    return "Sync complete";
}

std::string SyncReport::summary() const {
    return join(countTexts(total(&Pair::completed), total(&Pair::partial), total(&Pair::failed), total(&Pair::notDone),
                           total(&Pair::unknown), total(&Pair::skipped), total(&Pair::unreadable)),
                "   ·   ");
}

std::string SyncReport::oldVersions() const {
    if (!recycled && !keptInFolder) return {};
    const auto items = [](int n) { return n == 1 ? "1 file or folder is in " : std::to_string(n) + " files or folders are in "; };
    std::string text;
    if (recycled) text = items(recycled) + "the Recycle Bin. Restore from there puts them back in their place.";
    if (keptInFolder) text += (text.empty() ? "" : "\n") + items(keptInFolder) + folder + ".";
    return text + "\nIf the job mirrors one side to the other, put them back on the side it copies from. On the other "
                  "side, the next sync would remove them again.";
}

std::string SyncReport::toText() const {
    std::ostringstream out;
    out << title() << "\n";
    if (!config.empty()) out << "Configuration: " << config << "\n";
    if (finished) out << "Finished: " << formatTimestamp(static_cast<double>(finished)) << "\n";
    out << summary() << "\n";
    if (failure) out << "\n" << failure->toText();
    out << "\nFolders\n";
    for (const auto& pair : pairs)
        out << pair.number << ". " << pair.folders.left << "  |  " << pair.folders.right << "\n   " << pair.text()
            << "\n";
    if (const auto old = oldVersions(); !old.empty()) out << "\nDeleted and replaced files\n" << old << "\n";
    for (const auto& issue : issues) {
        out << "\n" << issue.text.title << " (" << issue.entries.size() << ")\n" << issue.text.happened << "\n"
            << issue.text.next << "\n";
        for (const auto& entry : issue.entries) {
            out << "- ";
            if (pairs.size() > 1) out << "[" << entry.pair << "] ";
            out << entry.path << "\n";
            std::istringstream lines(entry.detail);
            for (std::string line; std::getline(lines, line);)
                if (!line.empty()) out << "    " << line << "\n";
        }
    }
    if (!program.empty()) out << "\n" << program << "\n";
    return out.str();
}

SyncReport makeSyncReport(std::vector<ReconItem>& items, const std::vector<FolderPair>& pairs,
                          const std::vector<SyncReport::PairState>& states, bool cancelled,
                          std::optional<ErrorText> failure) {
    using PairState = SyncReport::PairState;
    SyncReport report;
    report.finished = std::time(nullptr);
    report.failure  = std::move(failure);

    std::vector<size_t> position(pairs.size(), pairs.size());
    for (size_t i = 0; i < pairs.size(); ++i) {
        if (pairs[i].left.empty() || pairs[i].right.empty()) continue;
        position[i] = report.pairs.size();
        SyncReport::Pair pair;
        pair.number  = i + 1;
        pair.folders = pairs[i];
        if (i < states.size()) pair.state = states[i];
        report.pairs.push_back(std::move(pair));
    }

    const auto add = [&report](ErrorText text, const ReconItem& item, bool folder) {
        SyncReport::Entry entry{static_cast<size_t>(item.pairIndex) + 1, item.path.empty() ? "(whole folder)" : item.path,
                                std::move(text.detail)};
        text.detail.clear();
        // The engine keeps the files of a folder that did copy
        if (folder) text.happened += " Other files in the folder may have been copied.";
        auto it = std::find_if(report.issues.begin(), report.issues.end(), [&](const auto& issue) {
            return issue.text.title == text.title && issue.text.happened == text.happened;
        });
        if (it == report.issues.end()) it = report.issues.insert(it, {std::move(text), {}});
        it->entries.push_back(std::move(entry));
    };

    std::vector<const ReconItem*> unreadable;
    for (auto& item : items) {
        const auto index = static_cast<size_t>(item.pairIndex);
        if (item.pairIndex < 0 || index >= position.size() || position[index] == pairs.size()) continue;
        auto& pair = report.pairs[position[index]];
        if (item.kind == "problem") {
            ++pair.unreadable;
            unreadable.push_back(&item);
        } else if (item.syncStatus == "ok") {
            ++pair.completed;
        } else if (item.syncStatus == "partial") {
            ++pair.partial;
            ErrorText text;
            text.title    = "Partly completed";
            text.happened = "Compare could not read some items in these folders. The rest was synced.";
            text.next     = "Compare again to see which items are left.";
            for (const auto* side : {&item.root1, &item.root2})
                if (*side)
                    for (const auto& error : (*side)->errors) text.detail += (text.detail.empty() ? "" : "\n") + error;
            add(std::move(text), item, false);
        } else if (item.syncStatus == "failed") {
            auto text = explainError(ErrorStage::Item, "", item.syncError);
            if (cancelled && (item.syncError == "Aborted" || item.syncError == "Aborted by user request")) {
                ++pair.notDone;
                item.syncStatus = "not_done";
            } else {
                ++pair.failed;
                add(std::move(text), item, isFolder(item) && !item.isDeletion);
            }
        } else if (item.isConflict || item.direction == "conflict") {
            ++pair.skipped;
        } else if (pair.state == PairState::Interrupted) {
            ++pair.unknown;
        } else {
            ++pair.notDone;
            item.syncStatus = "not_done";
        }
    }
    // After the failures of the sync itself
    for (const auto* item : unreadable) add(explainError(ErrorStage::Item, "", item->problem), *item, false);

    const int undone = report.total(&SyncReport::Pair::failed) + report.total(&SyncReport::Pair::partial) +
                       report.total(&SyncReport::Pair::notDone) + report.total(&SyncReport::Pair::unknown);
    report.outcome = report.failure ? SyncReport::Outcome::Failed
                     : cancelled    ? SyncReport::Outcome::Cancelled
                     : undone       ? SyncReport::Outcome::Incomplete
                                    : SyncReport::Outcome::Complete;
    return report;
}

} // namespace unison
