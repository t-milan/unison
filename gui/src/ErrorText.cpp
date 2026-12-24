#include "ErrorText.h"

#include <algorithm>
#include <initializer_list>
#include <string_view>

namespace unison {

namespace {

struct Explanation {
    // Any of these in the engine's message. Whole phrases, since messages also
    // contain paths and a file can be called "Disk full".
    std::initializer_list<std::string_view> phrases;
    const char* title;
    const char* happened;
    const char* next;
};

// The first match counts. Storage failures come first, because the engine
// adds their text to the message of whatever it was doing.
const Explanation kExplanations[] = {
    {{"\nDisk full. Free space on the affected drive"},
     "The disk is full",
     "A drive ran out of space.",
     "Free some space on the destination drive, and on the drive with your user folder, which holds the sync "
     "history. Then compare again."},
    {{"\nStorage or connection failure. Reconnect the original", "Lost connection with the server"},
     "A drive or network folder stopped responding",
     "Windows could not read from or write to one of the folders. The drive may be unplugged, asleep or failing, or "
     "the network connection was lost.",
     "Reconnect the same drive or network folder, check that both folders open in File Explorer, then compare again."},
    {{"because it couldn't be moved to the Recycle Bin: it is open in another program"},
     "A file is in use",
     "The old version is open in another program, so it couldn't be moved to the Recycle Bin. Nothing was changed.",
     "Close the program that uses it, then compare again."},
    {{"was left in place, because it couldn't be moved to "},
     "An old version couldn't be kept",
     "The old version couldn't be moved to the Recycle Bin or to the folder you chose for it, so nothing was changed.",
     "The details below say why. Compare again to retry, or change what happens to deleted and replaced files in the "
     "settings (F8)."},
    {{"The folder for files that can't go to the Recycle Bin "},
     "The folder for deleted and replaced files can't be used",
     "It has to exist, with its full path, outside the folders you synchronize. Nothing was compared.",
     "Choose another folder in the settings (F8), or leave it empty."},
    {{"and its old version couldn't be put back"},
     "A replacement wasn't finished",
     "The old version was moved away, but the new one couldn't take its place.",
     "Compare again to finish it. The details below say where the old version is."},
    {{"the archives are locked by another running instance"},
     "These folders are already in use by another comparison",
     "Another veloUnison window or Unison command is comparing or syncing the same folders.",
     "Finish or close the other one, then compare again."},
    {{" is missing or no longer a directory. Restore the original folder"},
     "A folder is missing",
     "One of the folders from the last sync is no longer there. Treating it as empty could delete your files on the "
     "other side, so nothing was compared.",
     "Reconnect the drive or put the original folder back in the same place, then compare again."},
    {{" has been replaced. Restore the original folder"},
     "This is not the same folder as last time",
     "A different folder or drive is now in this place. Syncing it with the old history could delete files, so nothing "
     "was compared.",
     "Reconnect the original drive or put the original folder back. If you replaced it on purpose, see \"Folder "
     "identity and names\" in the user guide first."},
    {{" cannot be verified (", "reading replica directory ID"},
     "A folder could not be checked",
     "Windows did not confirm that this is the same folder as last time.",
     "Check that the drive is connected and the folder opens in File Explorer, then compare again."},
    {{"No mounted local drive has the label ["},
     "The drive is not connected",
     "No connected drive has the name given in the folder path.",
     "Connect the drive, or check its name in File Explorer, then compare again."},
    {{"More than one drive has the label ["},
     "Two drives have the same name",
     "The folder path names a drive, but more than one connected drive has that name.",
     "Disconnect the other drive or give one of them a different name, then compare again."},
    {{" changed since the folders were opened. Reconnect the original drive"},
     "The drive changed after Compare",
     "The drive named in the folder path is not the one that was compared.",
     "Reconnect the original drive, then compare again."},
    {{"Use a nonempty drive label and an absolute folder path"},
     "The folder path is incomplete",
     "A path that starts with a drive name also needs a folder.",
     "Write it like [Storage]:\\Photos."},
    {{"Cannot find canonical name of "},
     "A folder could not be opened",
     "One of the folders and the folder above it could not be found.",
     "Check the path for typing mistakes and that its drive is connected, then compare again."},
    {{"the roots appear to be the same!"},
     "Both sides are the same folder",
     "The left and right paths lead to one folder.",
     "Choose a different folder on one side."},
    {{"terminated in a dangerous state"},
     "An earlier sync was interrupted",
     "The previous sync stopped while it was replacing a file, and needs a manual check.",
     "Open the file named in the details below and follow its instructions before you compare again."},
    {{"An archive is missing for one replica", "Archive file integrity check failed", "Corrupted archive:",
      "Archive format mismatch", "Archive root mismatch", "The main archives belong to different commits",
      "Staged archives are missing", "Preserve the archives on both replicas before investigating"},
     "The sync history is damaged or incomplete",
     "The app remembers what both folders looked like after the last sync. That record is missing, damaged or from "
     "another version, so changes and deletions can't be told apart safely.",
     "Don't delete anything yet. Keep both folders as they are and see \"When an archive check stops comparison\" in "
     "the migration guide."},
    {{"Cannot use ignorecase = false."},
     "Windows can't tell these names apart",
     "This job treats capital and small letters as different, but one of the folders doesn't.",
     "Turn on case sensitivity for the folders on both sides, or use the default matching."},
    {{"Filename collision: '"},
     "Two names count as the same",
     "Two items in one folder have names that Windows can't keep apart.",
     "Keep both, but rename one of them, then compare again."},
    {{"' is not allowed under Windows. Check for a reserved"},
     "The name isn't allowed on Windows",
     "The name is reserved, contains a character Windows doesn't allow, or ends with a dot or space.",
     "Rename the item on the side where it exists, then compare again."},
    {{"' is not valid UTF-8."},
     "The name can't be read",
     "The name contains characters that can't be converted.",
     "Rename the item, then compare again."},
    {{"Aborted by user request"},
     "Cancelled before it finished",
     "The sync was cancelled while this item was being copied.",
     "Compare again to continue."},
    {{"Destination updated during synchronization", "' appeared after comparison. Compare again",
      "Could not check destination:"},
     "Changed on the other side after Compare",
     "The item that would have been replaced or deleted is newer than the comparison, so it was left alone.",
     "Compare again and check which version you want to keep."},
    {{"\nhas been modified during synchronization.", "\nhas been modified but the fast update detection",
      "\n not same as transferred file.", "Source file changed: ", "Source directory changed: ",
      "Source symbolic link changed: ", "' reappeared. Compare again", "Symbolic link changed at '",
      "the file keeps on changing"},
     "Changed after Compare",
     "The item was edited, moved or deleted after the comparison, so it was not copied.",
     "Close programs that are still saving to it, then compare again."},
    {{"Close any application using either path", "\nPermission denied [", ": Permission denied",
      "(code -32)", "(code -33)"},
     "In use or not permitted",
     "Windows did not allow the change. The item is probably open in another program, or you don't have permission "
     "to read or change it.",
     "Close programs that use the item. If that doesn't help, check its permissions. Then compare again."},
    {{"refusing to follow Windows junction or volume mount point"},
     "A linked folder can't be synced",
     "This folder is a Windows junction or mount point that leads somewhere else.",
     "Exclude it, or sync the folder it leads to as a separate pair."},
    {{"is marked 'follow' but its target is missing"},
     "A link leads nowhere",
     "The file or folder this link points to doesn't exist.",
     "Fix or remove the link, then compare again."},
    {{"Cannot create symlink \""},
     "A link could not be created",
     "Windows did not allow the app to create a symbolic link.",
     "Turn on Developer Mode in Windows settings, or exclude links from this job."},
    {{"was incorrectly transferred  (fingerprint mismatch"},
     "The copy didn't match the original",
     "A check after copying found a difference, so the copy was not used.",
     "Compare again. If this keeps happening, check the drive for errors."},
};

bool contains(std::string_view text, std::string_view phrase) { return text.find(phrase) != std::string_view::npos; }

std::string trimmed(const std::string& text) {
    const auto from = text.find_first_not_of(" \t\r\n");
    return from == std::string::npos ? "" : text.substr(from, text.find_last_not_of(" \t\r\n") + 1 - from);
}

} // namespace

std::string ErrorText::toText() const {
    std::string out = title;
    for (const auto* part : {&happened, &effect, &next})
        if (!part->empty()) out += "\n" + *part;
    if (!detail.empty()) out += "\n\nDetails:\n" + detail;
    return out + "\n";
}

ErrorText explainError(ErrorStage stage, const std::string& code, const std::string& message) {
    ErrorText out;
    out.detail = trimmed(message);
    if (stage == ErrorStage::Compare) out.effect = "Nothing in your folders was changed.";

    const Explanation* found = nullptr;
    for (const auto& e : kExplanations) {
        if (std::any_of(e.phrases.begin(), e.phrases.end(), [&](auto p) { return contains(message, p); })) {
            found = &e;
            break;
        }
    }
    if (code == "disconnected") {
        out.title    = "The sync engine stopped";
        out.happened = "The part of the app that compares and copies files closed unexpectedly.";
        out.next     = "Compare again to restart it. If it keeps happening, include the details below in a bug report.";
    } else if (found) {
        out.title    = found->title;
        out.happened = found->happened;
        out.next     = found->next;
    } else {
        out.title    = stage == ErrorStage::Compare ? "The folders could not be compared"
                       : stage == ErrorStage::Sync  ? "The sync stopped"
                                                    : "Could not be synced";
        out.happened = "The app has no simple explanation for this problem. The details below may help.";
        out.next     = "Compare again. If it keeps happening, include the details in a bug report.";
    }
    return out;
}

ErrorText explainProfile(const ProfileInfo& profile) {
    ErrorText out;
    out.title = "This job only works from the command line";
    out.next  = "Run it with the Unison command line, or create a new configuration here for the same folders.";

    bool folders = false, unreadable = false;
    for (const auto& p : profile.problems) {
        const std::string line = p.line > 0 ? "Line " + std::to_string(p.line) + ": " : "";
        std::string text;
        if (p.reason == "setting") text = "the setting \"" + p.setting + "\" is not available in the desktop app";
        else if (p.reason == "value") text = "the value of \"" + p.setting + "\" is empty or not supported here";
        else if (p.reason == "line") text = "this line is not supported in the desktop app";
        else if (p.reason == "pair") text = "a folder pair is incomplete", folders = true;
        else if (p.reason == "pairs") text = "It has more than eight folder pairs";
        else if (p.reason == "roots") text = "It does not have exactly one left and one right folder", folders = true;
        else if (p.reason == "file") text = "The file could not be read", unreadable = true;
        else text = "it is not supported in the desktop app";
        // Without its settings the rest follows
        if (unreadable) {
            out.detail = text;
            break;
        }
        out.detail += (out.detail.empty() ? "" : "\n") + line + text;
    }
    const std::string file = "\"" + profile.name + ".prf\"";
    if (profile.problems.empty()) {
        out.happened = file + " has settings the desktop app can't apply, or the engine is older than the app.";
        out.next += " If the engine is older, update both together.";
    } else if (unreadable) {
        out.title    = "This configuration can't be read";
        out.happened = file + " could not be opened.";
        out.next     = "Check that the file exists and you have permission to read it, then refresh the list.";
    } else if (folders && profile.problems.size() == 1) {
        out.title    = "This configuration is incomplete";
        out.happened = file + " does not name a complete pair of folders.";
        out.next     = "Complete the folders in the file, or create a new configuration here.";
    } else {
        out.happened = file + " has settings the desktop app can't apply. Opening it without them could sync the "
                              "wrong files, so it was not opened.";
    }
    out.effect = "The file was not changed.";
    return out;
}

} // namespace unison
