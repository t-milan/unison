// Engine messages in plain words, and what the report makes of a sync
#include "SyncReport.h"

#include <cstdio>
#include <string>

namespace {

int gPassed = 0, gFailed = 0;

void check(const std::string& name, bool cond) {
    if (cond) {
        ++gPassed;
    } else {
        ++gFailed;
        std::fprintf(stderr, "FAIL: %s\n", name.c_str());
    }
}

using namespace unison;

bool contains(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }

ReconItem item(int pair, const char* path, const char* status, const char* error = "") {
    ReconItem i;
    i.pairIndex  = pair;
    i.path       = path;
    i.kind       = "different";
    i.direction  = "left_to_right";
    i.fileType   = "file";
    i.syncStatus = status;
    i.syncError  = error;
    return i;
}

const char* kSourceChanged = "The source file C:/L/a.txt\nhas been modified during synchronization.  Transfer aborted.";

} // namespace

int main() {
    // Messages as the engine sent them, with shortened paths
    const struct {
        ErrorStage stage;
        const char* message;
        const char* title;
    } messages[] = {
        {ErrorStage::Compare, "Warning: the archives are locked by another running instance of unison.\nArchive lock in "
                              "use: C:\\u\\lkcc19 on host PC\nFinish or close the other comparison before retrying.",
         "already in use"},
        {ErrorStage::Compare, "Windows replica root C:/R is missing or no longer a directory. Restore the original "
                              "folder or reconnect the drive, then compare again.", "folder is missing"},
        {ErrorStage::Compare, "Windows replica root C:/R has been replaced. Restore the original folder or reconnect "
                              "the drive, then compare again.", "not the same folder"},
        {ErrorStage::Compare, "No mounted local drive has the label [Nope]. Connect the drive or check its name, then "
                              "compare again.", "not connected"},
        {ErrorStage::Compare, "Cannot find canonical name of Q:/x: unable to cd either to it (Q:/x: No such file or "
                              "directory)\nor to its parent Q:/\n(Q:/: No such file or directory)", "could not be opened"},
        {ErrorStage::Compare, "That's no good, the roots appear to be the same! Here's what I found:\nFirst root: C:/a\n"
                              "Second root: C:/a", "same folder"},
        {ErrorStage::Compare, "Archive file integrity check failed (BLAKE3 checksum mismatch): C:\\u\\arb6\nPreserve the "
                              "archives on both replicas and check for corruption before retrying.", "history is damaged"},
        {ErrorStage::Sync, "Error in writing:\nNo space left on device [write()]\nDisk full. Free space on the affected "
                           "drive, keep the archives and compare again. Completed changes may remain.", "disk is full"},
        {ErrorStage::Sync, "Error in copying:\nPermission denied [open(E:/x)]\nStorage or connection failure. Reconnect "
                           "the original drive or share, check both replicas and compare again.", "stopped responding"},
        {ErrorStage::Item, "Destination updated during synchronization\nThe contents of file a.txt have been modified\n",
         "Changed on the other side"},
        {ErrorStage::Item, kSourceChanged, "Changed after Compare"},
        {ErrorStage::Item, "Source file changed: a.txt", "Changed after Compare"},
        {ErrorStage::Item, "Cannot rename C:/R/.unison.a.txt.unison.tmp to C:/R/a.txt. Close any application using either "
                           "path, check write permissions and retry.\nPermission denied", "In use or not permitted"},
        {ErrorStage::Item, "Error in deleting:\nPermission denied [unlink(\\\\?\\C:\\R\\a.txt)]", "In use or not permitted"},
        {ErrorStage::Item, "Error in copying locally:\n\\\\?\\C:\\L\\a.txt: Permission denied", "In use or not permitted"},
        {ErrorStage::Item, "[root 1]: The filename 'd/bad.' is not allowed under Windows. Check for a reserved device "
                           "name, invalid character, trailing dot or space. Rename it and compare again.",
         "isn't allowed on Windows"},
        {ErrorStage::Item, "Filename collision: 'a' and 'A' match under the current case and Unicode rules. Rename one of "
                           "them and compare again.", "count as the same"},
    };
    for (const auto& m : messages) {
        const auto text = explainError(m.stage, "fatal", m.message);
        check(std::string("explains: ") + m.title, contains(text.title, m.title) && !text.happened.empty() &&
              !text.next.empty() && contains(text.toText(), text.detail.c_str()) && contains(m.message, text.detail.c_str()));
    }
    check("only a comparison promises that nothing changed",
          !explainError(ErrorStage::Compare, "", "x").effect.empty() && explainError(ErrorStage::Sync, "", "x").effect.empty());
    const auto odd = explainError(ErrorStage::Item, "", "Error in frobnicating:\nDisk full/Permission denied.txt is odd");
    check("a file name is no reason", odd.title == "Could not be synced" && contains(odd.detail, "frobnicating"));
    check("engine exit", contains(explainError(ErrorStage::Sync, "disconnected", "gone").title, "engine stopped"));

    ProfileInfo profile;
    profile.name = "work";
    check("a refusal without reasons mentions the engine", contains(explainProfile(profile).next, "engine is older"));
    profile.problems = {{"setting", 3, "path"}, {"value", 5, "times"}};
    auto refusal = explainProfile(profile);
    check("names the settings and lines", contains(refusal.happened, "work.prf") &&
          contains(refusal.detail, "Line 3: the setting \"path\"") && contains(refusal.detail, "Line 5: the value of \"times\""));
    profile.problems = {{"roots", 0, ""}};
    check("missing folder", contains(explainProfile(profile).title, "incomplete"));
    profile.problems = {{"file", 0, ""}, {"roots", 0, ""}};
    refusal = explainProfile(profile);
    check("unreadable file", contains(refusal.title, "can't be read") && !contains(refusal.detail, "left and one right"));

    using State   = SyncReport::PairState;
    using Outcome = SyncReport::Outcome;
    const std::vector<FolderPair> pairs{{"C:/A", "D:/A"}, {"", ""}, {"C:/B", "D:/B"}, {"C:/C", "D:/C"}};
    {
        std::vector<ReconItem> items{item(0, "a", "ok"), item(0, "b", "ok")};
        const auto r = makeSyncReport(items, {pairs[0]}, {State::Finished}, false, std::nullopt);
        check("no old versions", r.oldVersions().empty());
        auto kept = r;
        kept.recycled = 1, kept.keptInFolder = 2, kept.folder = "E:/Old";
        check("says where old versions are", contains(kept.toText(), "1 file or folder is in the Recycle Bin") &&
              contains(kept.toText(), "2 files or folders are in E:/Old."));
        check("explains a file in use", contains(explainError(ErrorStage::Item, "", "The old version of 'x' was left in "
              "place, because it couldn't be moved to the Recycle Bin: it is open in another program.").title, "in use"));
        check("explains other reasons", contains(explainError(ErrorStage::Item, "", "The old version of 'x' was left in "
              "place, because it couldn't be moved to the folder E:/Old.").title, "couldn't be kept"));
        check("complete", r.outcome == Outcome::Complete && !r.needsAttention() && r.summary() == "2 completed" &&
              r.issues.empty() && r.finished > 0);
    }
    {
        auto folder     = item(0, "photos", "failed", kSourceChanged);
        folder.fileType = "dir";
        auto conflict   = item(0, "c", "");
        conflict.direction = "conflict";
        conflict.isConflict = true;
        ReconItem bad;
        bad.kind = "problem", bad.path = "nul.txt", bad.direction = "error";
        bad.problem = "The filename 'nul.txt' is not allowed under Windows. Check for a reserved device name.";
        auto part  = item(0, "docs", "partial");
        part.root1 = ReplicaState{};
        part.root1->errors = {"cannot read docs/x"};
        std::vector<ReconItem> items{bad, item(0, "a", "ok"), item(0, "b", "failed", kSourceChanged),
                                     item(0, "d", "failed", "Source file changed: d"), folder, conflict, part};
        const auto r = makeSyncReport(items, {pairs[0]}, {State::Finished}, false, std::nullopt);
        const auto& p = r.pairs.at(0);
        check("counts", p.completed == 1 && p.failed == 3 && p.partial == 1 && p.skipped == 1 && p.unreadable == 1 &&
              p.notDone == 0 && r.outcome == Outcome::Incomplete && r.needsAttention());
        check("grouped by reason, scan errors last", r.issues.size() == 4 && r.issues[0].entries.size() == 2 &&
              r.issues[0].entries[1].path == "d" && r.issues[3].entries[0].path == "nul.txt");
        check("a folder may be partly copied", contains(r.issues[1].text.happened, "may have been copied") &&
              !contains(r.issues[0].text.happened, "may have been copied"));
        const auto text = r.toText();
        check("text has paths and engine messages", contains(text, "- photos") && contains(text, "C:/L/a.txt") &&
              contains(text, "cannot read docs/x") && contains(text, "C:/A  |  D:/A"));
    }
    {
        std::vector<ReconItem> items{item(0, "a", "ok"), item(2, "b", "ok"), item(2, "c", ""), item(3, "d", "")};
        auto r = makeSyncReport(items, pairs, {State::Finished, State::NotReached, State::Interrupted, State::NotReached},
                                false, explainError(ErrorStage::Sync, "disconnected", "gone"));
        check("a stop separates unknown from never started", r.outcome == Outcome::Failed && r.pairs.size() == 3 &&
              r.pairs[1].number == 3 && r.pairs[1].completed == 1 && r.pairs[1].unknown == 1 && r.pairs[2].notDone == 1 &&
              contains(r.pairs[2].text(), "Not started"));
        check("rows of unstarted work are marked, unknown ones not",
              items[3].syncStatus == "not_done" && items[2].syncStatus.empty());
    }
    {
        std::vector<ReconItem> items{item(0, "a", "ok"), item(0, "b", "failed", "Aborted by user request"),
                                     item(0, "c", "")};
        const auto r = makeSyncReport(items, {pairs[0]}, {State::Finished}, true, std::nullopt);
        check("cancelled work is not a failure", r.outcome == Outcome::Cancelled && r.pairs[0].notDone == 2 &&
              r.pairs[0].failed == 0 && !r.needsAttention() && items[1].syncStatus == "not_done");
    }

    std::printf("SyncReport tests: %d passed, %d failed\n", gPassed, gFailed);
    return gFailed == 0 ? 0 : 1;
}
