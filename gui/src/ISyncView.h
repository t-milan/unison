#pragma once

#include "ErrorText.h"
#include "SyncProgress.h"
#include "SyncReport.h"
#include "SyncTypes.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace unison {

enum class RowVisualKind {
    Normal,
    LeftToRight,
    RightToLeft,
    Delete,
    Merge,
    Rename,
    Conflict,
    Error,
    Done,
};

enum class SyncActionIcon {
    None,
    CopyRight,
    UpdateRight,
    RenameRight, // On the right, without copying
    DeleteRight,
    CopyLeft,
    UpdateLeft,
    RenameLeft,
    DeleteLeft,
    Merge,
    Conflict,
    Error,
    Excluded,
};

enum class CompareReason {
    Unknown,
    Equal,
    LeftOnly,
    RightOnly,
    DeletedLeft,
    DeletedRight,
    ModifiedLeft,
    ModifiedRight,
    RenamedLeft, // Or moved
    RenamedRight,
    Conflict,
    Error,
};

struct DualPaneRow {
    int engineIndex = -1;
    int pairIndex   = 0;

    int indentDepth       = 0;
    bool isFolderHeader   = false;
    bool isSubItem        = false;
    bool isSyntheticGroup = false;
    bool isEqual          = false;
    bool expandable       = false; // A renamed folder. Its contents can be listed
    bool expanded         = false;
    bool insideRename     = false; // Moves along with its folder, without an action of its own
    std::string folderNote;        // Shown after the folder's name, such as "12 files"
    std::string relPath;
    std::string leftPath, rightPath; // Where they differ from relPath after a rename

    std::string leftRelDir;
    std::string leftName;
    std::string leftType; // "file", "dir", "symlink", ""
    std::string leftSize;
    std::string leftDate;
    bool leftExists        = false;
    RowVisualKind leftTint = RowVisualKind::Normal;

    bool checked          = false;
    bool checkable        = true;
    bool forced           = false;
    CompareReason reason  = CompareReason::Unknown;
    SyncActionIcon action = SyncActionIcon::None;
    std::string actionText;

    std::string rightRelDir;
    std::string rightName;
    std::string rightType; // "file", "dir", "symlink", ""
    std::string rightSize;
    std::string rightDate;
    bool rightExists        = false;
    RowVisualKind rightTint = RowVisualKind::Normal;

    std::string statusText;
    std::string tooltip;
    bool dimmed = false;
};

// List cells and tooltips return string_views. Keep each requested row stable
// until the presenter replaces the list, even when another pane requests rows.
class ReviewRows {
public:
    ReviewRows() = default;
    ReviewRows(size_t capacity, std::function<DualPaneRow(size_t)> render)
        : render_(std::move(render)) { rows_.reserve(capacity); }

    size_t size() const { return rows_.size(); }
    void appendDeferred() { rows_.push_back(nullptr); }
    void append(DualPaneRow row) { rows_.push_back(std::make_unique<DualPaneRow>(std::move(row))); }

    const DualPaneRow& operator[](size_t i) const {
        auto& row = rows_[i];
        if (!row) row = std::make_unique<DualPaneRow>(render_(i));
        return *row;
    }

    // Only ordinary result rows are invalidated individually.
    void invalidate(size_t i) { rows_[i].reset(); }

private:
    std::function<DualPaneRow(size_t)> render_;
    mutable std::vector<std::unique_ptr<DualPaneRow>> rows_;
};

struct OverviewNode {
    std::string key;   // "" for All folders, "::files" for root-level files, otherwise relative folder prefix
    std::string name;  // Short display name ("All folders", "Files", "subfolder", ...)
    std::string label; // Full summary label including counts & size
    bool isFilesGroup  = false;
    int itemCount      = 0;
    int64_t totalBytes = 0;
    double sizePercent = 0.0; // 0..100
    std::vector<OverviewNode> children;
};

struct ViewFilterState {
    bool showLeftToRight = true;
    bool showRightToLeft = true;
    bool showConflicts   = true;
    bool showDeletes     = true;
    bool showExcluded    = true;
    bool showEqual       = false;
    std::string searchText;
    std::string folderFilter;
};

struct DestinationPlan {
    int added = 0;
    int replaced = 0;
    int properties = 0;
    int renamed = 0;
    int deleted = 0;
    Discards discards; // What becomes of the deleted and replaced files
};

struct ViewStats {
    DestinationPlan toLeft, toRight;
    int pairCount = 0;
    int merges = 0;
    int errors = 0;
    int hiddenActions = 0;
    int hiddenDeletes = 0;
    int equalSample = 0;
    int countLeftToRight = 0;
    int countRightToLeft = 0;
    int countConflicts   = 0;
    int countDeletes     = 0;
    int countExcluded    = 0;
    int countEqual       = 0;
    int64_t equalBytes   = 0;
    int totalItems       = 0;
    int activeItems      = 0;
    int64_t bytesToRight = 0;
    int64_t bytesToLeft  = 0;
    int64_t totalBytes   = 0;

    // Per-side breakdown for FreeFileSync-style footer bar
    int leftDirs      = 0;
    int leftFiles     = 0;
    int64_t leftBytes = 0;
    int rightDirs      = 0;
    int rightFiles     = 0;
    int64_t rightBytes = 0;
    int visibleRows    = 0;
    bool hasCompared   = false;
    bool foundArchives = false;
};

struct UiCapabilities {
    bool reviewing        = false;
    bool canCompare       = false;
    bool canSync          = false;
    bool canAbort         = false;
    bool canActOnItems    = false;
    bool canDiff          = false;
    bool canSaveConfig    = false;
    bool canDeleteConfig  = false;
    bool busy             = false;
    bool unsaved          = false; // The job differs from its saved configuration
};

// Asked before unsaved changes would be lost
struct UnsavedPrompt {
    std::string message;
    bool canSave = true;
};
enum class UnsavedChoice { Save, Discard, Cancel };

// Asked before a sync that deletes a lot
enum class DeletionChoice { Review, Cancel, Delete };

// Pure View interface (no VeloUI / SDL types) so SyncPresenter can be unit-tested standalone.
class ISyncView {
public:
    virtual ~ISyncView() = default;

    // View updates pushed by Presenter
    virtual void setWindowTitle(const std::string& title)                                       = 0;
    virtual void setArchiveDir(const std::string& path)                                         = 0;
    virtual void setConfigurations(const std::vector<ProfileInfo>& configs,
                                   const std::string& activeName)                               = 0;
    virtual void setFolderPairs(const std::vector<FolderPair>& pairs)                           = 0;
    // Paths for Explorer belong to the comparison, never to the saved job.
    virtual void setResolvedFolders(size_t pairIndex, FolderPair folders) = 0;
    virtual void setSettings(const SyncSettings& settings)                                      = 0;
    virtual void setOverviewTree(OverviewNode root, const std::string& selectedKey)             = 0;
    virtual void setRows(ReviewRows rows)                                         = 0;
    virtual void refreshRow(size_t visibleIndex)                                = 0;
    virtual void setSortIndicator(int pane, int column, bool ascending)                         = 0;
    virtual void setViewFilters(const ViewFilterState& filters, const ViewStats& stats)         = 0;
    virtual void setStatusText(const std::string& text)                                         = 0;
    virtual void setProgress(double fraction, bool visible)                                     = 0;
    // While syncing, a few times a second; without a state once it is over
    virtual void setSyncProgress(const SyncProgressState* state)                                = 0;
    virtual void setCapabilities(const UiCapabilities& caps)                                    = 0;
    virtual void showError(const std::string& title, const std::string& message)                = 0;
    virtual void showProblem(const ErrorText& problem)                                          = 0;
    // The last sync's outcome stays available across comparisons. show opens it.
    virtual void setSyncReport(const SyncReport& report, bool show)                             = 0;
    virtual void showInfo(const std::string& title, const std::string& message)                 = 0;
    virtual void showDiffDialog(const std::string& title, const std::string& diffText)          = 0;
    virtual void showSaveConfigDialog(const std::string& suggestedName,
                                      const std::string& suggestedLabel)                        = 0;
    virtual void showConfirmPrompt(int promptId, const std::string& title, const std::string& message,
                                   const std::string& acceptLabel, const std::string& cancelLabel) = 0;

    virtual void askUnsaved(const UnsavedPrompt& prompt, std::function<void(UnsavedChoice)> onChoice) = 0;
    // Cancelling is the default and the answer if the question is dismissed
    virtual void askConfirm(const std::string& title, const std::string& message, const std::string& acceptLabel,
                            const std::string& cancelLabel, std::function<void(bool accepted)> onAnswer) = 0;
    // Reviewing is the default. Dismissing the question cancels.
    virtual void askDeletions(const std::string& title, const std::string& message,
                              std::function<void(DeletionChoice)> onChoice) = 0;
    virtual void closeWindow() = 0; // Without asking

    // User action callbacks wired by Presenter
    std::function<bool()> onCloseRequested; // False keeps the window open
    std::function<void()> onNewConfig;
    std::function<void(const std::string& name, bool andCompare)> onSelectConfig;
    std::function<void()> onSaveConfig;
    std::function<void(const std::string& name, const std::string& label)> onSaveConfigAs;
    std::function<void()> onSaveConfigCancelled; // showSaveConfigDialog() closed without saving
    std::function<void()> onDeleteConfig;
    std::function<void()> onRefreshConfigs;

    std::function<void()> onAddFolderPair;
    std::function<void(size_t pairIndex)> onRemoveFolderPair;
    std::function<void(size_t pairIndex)> onSwapFolderPair;
    std::function<void(size_t pairIndex, bool isRight, const std::string& path)> onFolderPathChanged;

    std::function<void(const SyncSettings& settings)> onSettingsChanged;
    std::function<void(const std::string& folderKey)> onOverviewFolderSelected;

    std::function<void()> onCompare;
    std::function<void()> onSync;
    std::function<void()> onAbort;
    std::function<void(bool paused)> onPause;
    std::function<void()> onBusyTick; // A few times a second while busy

    std::function<void(size_t visibleRow)> onToggleItemCheck;
    std::function<void(size_t visibleRow)> onCycleItemDirection;
    std::function<void(size_t visibleRow)> onToggleExpanded;
    std::function<void(const std::vector<size_t>& visibleRows, const std::string& direction)> onSetDirection;
    std::function<void(size_t visibleRow, const std::string& mode)> onIgnoreItem;
    std::function<void(size_t visibleRow)> onDiffItem;

    std::function<void(const ViewFilterState& filters)> onFiltersChanged;
    std::function<void(int pane, int column)> onHeaderClicked;
    std::function<void(const std::vector<size_t>& visibleRows)> onSelectionChanged;
    std::function<void(int promptId, bool accepted)> onPromptReply;
};

} // namespace unison
