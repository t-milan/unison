#pragma once

#include "SyncTypes.h"

#include <functional>
#include <string>
#include <vector>

namespace unison {

enum class FilterMode {
    All = 0,
    Conflicts,
    LeftToRight,
    RightToLeft,
    Errors,
};

enum class RowVisualKind {
    Normal,
    LeftToRight,
    RightToLeft,
    Merge,
    Conflict,
    Error,
    Done,
};

struct RowViewModel {
    int engineIndex = 0;
    std::string path;
    std::string root1Text;
    std::string actionText;
    std::string root2Text;
    std::string sizeText;
    std::string statusText;
    std::string tooltip;
    RowVisualKind kind = RowVisualKind::Normal;
    bool dimmed        = false;
};

struct UiCapabilities {
    bool canScan          = false;
    bool canSync          = false;
    bool canAbort         = false;
    bool canActOnItems    = false;
    bool canDiff          = false;
    bool canDeleteProfile = false;
    bool busy             = false;
};

// Pure View interface (no VeloUI / SDL types) so SyncPresenter can be unit-tested standalone.
class ISyncView {
public:
    virtual ~ISyncView() = default;

    // View updates pushed by Presenter
    virtual void setWindowTitle(const std::string& title)                                       = 0;
    virtual void setProfiles(const std::vector<ProfileInfo>& profiles, const std::string& active) = 0;
    virtual void setRootHeaders(const std::string& leftLabel, const std::string& rightLabel,
                                const std::string& rootsBanner)                                 = 0;
    virtual void setRows(std::vector<RowViewModel> rows)                                        = 0;
    virtual void updateRow(size_t visibleIndex, RowViewModel row)                               = 0;
    virtual void setSortIndicator(int column, bool ascending)                                   = 0;
    virtual void setDetailsText(const std::string& text)                                        = 0;
    virtual void setStatusText(const std::string& text)                                         = 0;
    virtual void setProgress(double fraction, bool visible)                                     = 0;
    virtual void setCapabilities(const UiCapabilities& caps)                                    = 0;
    virtual void showError(const std::string& title, const std::string& message)                = 0;
    virtual void showInfo(const std::string& title, const std::string& message)                 = 0;
    virtual void showDiffDialog(const std::string& title, const std::string& diffText)          = 0;
    virtual void showConfirmPrompt(int promptId, const std::string& title, const std::string& message,
                                   const std::string& acceptLabel, const std::string& cancelLabel) = 0;

    // User action callbacks wired by Presenter
    std::function<void(const std::string& profileName)> onProfileSelected;
    std::function<void(const std::string& name, const std::string& root1, const std::string& root2,
                       const std::string& label)>
        onCreateProfile;
    std::function<void(const std::string& root1, const std::string& root2)> onOpenRoots;
    std::function<void()> onDeleteProfile;
    std::function<void()> onRefreshProfiles;
    std::function<void()> onScan;
    std::function<void()> onSync;
    std::function<void()> onAbort;
    std::function<void(const std::vector<size_t>& visibleRows, const std::string& direction)> onSetDirection;
    std::function<void(size_t visibleRow, const std::string& mode)> onIgnoreItem;
    std::function<void(size_t visibleRow)> onDiffItem;
    std::function<void(const std::string& text)> onFilterTextChanged;
    std::function<void(FilterMode mode)> onFilterModeChanged;
    std::function<void(int column)> onHeaderClicked;
    std::function<void(const std::vector<size_t>& visibleRows)> onSelectionChanged;
    std::function<void(int promptId, bool accepted)> onPromptReply;
};

} // namespace unison
