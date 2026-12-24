#pragma once

#include "ISyncView.h"
#include "ShellIconCache.h"
#include "SyncProgressWindow.h"

#include <velo/Application.h>
#include <velo/Border.h>
#include <velo/ComboBox.h>
#include <velo/FilterChip.h>
#include <velo/Grid.h>
#include <velo/GridSplitter.h>
#include <velo/IconButton.h>
#include <velo/Image.h>
#include <velo/ListView.h>
#include <velo/Menu.h>
#include <velo/MessageBox.h>
#include <velo/ProgressBar.h>
#include <velo/ScrollViewer.h>
#include <velo/TabControl.h>
#include <velo/TextBox.h>
#include <velo/ToggleButton.h>
#include <velo/Widgets.h>

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace unison {

class TransferSummary;

class VeloSyncView : public ISyncView {
public:
    explicit VeloSyncView(velo::Application& app);

    velo::Window& window() { return window_; }
    velo::Widget* addPairButton() const { return pairWidgets_.empty() ? nullptr : pairWidgets_[0].btnPair; }
    velo::Widget* removePairButton(size_t pairIndex) const {
        return (pairIndex > 0 && pairIndex < pairWidgets_.size()) ? pairWidgets_[pairIndex].btnPair : nullptr;
    }

    // ISyncView implementation
    void setWindowTitle(const std::string& title) override;
    void setArchiveDir(const std::string& path) override;
    void setEngineExecutablePath(const std::string& path) { engineExePath_ = path; }
    void setConfigurations(const std::vector<ProfileInfo>& configs, const std::string& activeName) override;
    void setFolderPairs(const std::vector<FolderPair>& pairs) override;
    void setResolvedFolders(size_t pairIndex, FolderPair folders) override;
    void setSettings(const SyncSettings& settings) override;
    void setOverviewTree(OverviewNode root, const std::string& selectedKey) override;
    void setRows(ReviewRows rows) override;
    void refreshRow(size_t visibleIndex) override;
    void setSortIndicator(int pane, int column, bool ascending) override;
    void setViewFilters(const ViewFilterState& filters, const ViewStats& stats) override;
    void setStatusText(const std::string& text) override;
    void setProgress(double fraction, bool visible) override;
    void setSyncProgress(const SyncProgressState* state) override;
    void setCapabilities(const UiCapabilities& caps) override;
    velo::Window* progressWindow() const { return progressWindow_.window(); } // Null while closed
    void showError(const std::string& title, const std::string& message) override;
    void showProblem(const ErrorText& problem) override;
    void setSyncReport(const SyncReport& report, bool show) override;
    void showInfo(const std::string& title, const std::string& message) override;
    void showDiffDialog(const std::string& title, const std::string& diffText) override;
    void showSaveConfigDialog(const std::string& suggestedName, const std::string& suggestedLabel) override;
    void showConfirmPrompt(int promptId, const std::string& title, const std::string& message,
                           const std::string& acceptLabel, const std::string& cancelLabel) override;
    void askUnsaved(const UnsavedPrompt& prompt, std::function<void(UnsavedChoice)> onChoice) override;
    void askConfirm(const std::string& title, const std::string& message, const std::string& acceptLabel,
                    const std::string& cancelLabel, std::function<void(bool)> onAnswer) override;
    void askDeletions(const std::string& title, const std::string& message,
                      std::function<void(DeletionChoice)> onChoice) override;
    void closeWindow() override { window_.close(); }
    bool isClosed() const { return closed_; }
    velo::Window* questionBox() const { return questionBox_; } // Null while closed

    void openSettingsDialog();
    void openFilterDialog();
    void openComparisonDialog();
    velo::Window& openUnifiedSettingsDialog(int initialTab);

private:
    struct PairRowWidgets {
        velo::Widget* rowContainer = nullptr;
        velo::TextBox* txtLeft     = nullptr;
        velo::TextBox* txtRight    = nullptr;
        velo::Button* btnBrowseL   = nullptr;
        velo::IconButton* btnSwap  = nullptr;
        velo::Button* btnBrowseR   = nullptr;
        velo::IconButton* btnPair  = nullptr;
    };

    // A folder that shows in the Overview: those under collapsed ones have no row
    struct OverviewRow {
        std::string key;
        std::string name;
        std::string toolTip;
        std::string itemsText;
        std::string sizeText;
        std::string pctText;
        int depth          = 0;
        double sizePercent = 0.0;
        bool isFilesGroup  = false;
        bool expandable    = false;
        bool expanded      = false;
    };

    void bindWidgets();
    void wireEvents();
    void configureDualPanes();
    void configureOverviewList();
    void rebuildFolderPairWidgets();
    void syncScrollFrom(velo::ListView* source);
    void syncSelectionFrom(velo::ListView* source);
    void handleFileDrop(const std::string& path, SDL_Point at);
    void addOverviewRows(const OverviewNode& node, int depth);
    void showOverviewRows(bool reveal); // Scrolls to the selected folder only with reveal
    void expandOverviewFolder(const std::string& key, bool expand);
    void updateModeIndicators();
    void updateReview();
    void showAllChanges();
    void requestSync();
    void openReport();
    velo::Window& dialogParent(); // For messages: the progress window if open

    bool renderPathCell(const velo::ListView::CellDraw& draw, bool isLeft) const;
    SDL_Rect expanderRect(const DualPaneRow& row, const SDL_Rect& cell, float scale) const;
    void toggleExpanded(size_t row);
    bool renderCenterActionCell(const velo::ListView::CellDraw& draw) const;
    bool renderOverviewCell(const velo::ListView::CellDraw& draw) const;
    SDL_Color tintForKind(RowVisualKind kind) const;
    std::shared_ptr<velo::Image> tryLoadIcon(const char* relativePath) const;

    std::vector<size_t> selectedVisibleRows() const;
    std::optional<size_t> primarySelectedRow() const;

    velo::Application& app_;
    velo::Window& window_;
    SyncProgressWindow progressWindow_{app_, window_};
    mutable ShellIconCache shellIcons_;

    std::vector<ProfileInfo> configs_;
    std::string activeConfig_;
    std::string archiveDir_;
    std::string engineExePath_;
    std::vector<FolderPair> pairs_;
    std::vector<FolderPair> resolvedPairs_;
    SyncSettings settings_;
    ViewFilterState filters_;
    ViewStats stats_;
    UiCapabilities caps_;
    std::optional<SyncReport> report_; // Of the last sync
    ReviewRows rows_;
    std::vector<PairRowWidgets> pairWidgets_;
    OverviewNode overviewTree_;
    std::vector<OverviewRow> overviewRows_;
    std::set<std::string> overviewExpanded_ = {""}; // Keys; kept while the tree is rebuilt. At first only the top level.
    std::string overviewSelected_;                  // The selected folder's key

    bool syncingScroll_    = false;
    bool syncingSelection_ = false;
    bool updatingPairs_    = false;
    bool updatingFilters_  = false;
    bool updatingConfigs_  = false;
    bool busy_             = false;
    bool closed_           = false; // The window and its widgets go soon after

    // Top toolbar
    velo::Button* btnCompare_      = nullptr;
    velo::IconButton* btnSettings_ = nullptr;
    velo::IconButton* btnFilter_   = nullptr;
    velo::Label* lblModeBadge_     = nullptr;
    velo::TextBox* txtSearch_      = nullptr;
    velo::Button* btnSync_         = nullptr;
    velo::Button* btnAbort_        = nullptr;

    // Left sidebar: Configuration + Overview
    velo::IconButton* btnCfgNew_    = nullptr;
    velo::IconButton* btnCfgOpen_   = nullptr;
    velo::IconButton* btnCfgSave_   = nullptr;
    velo::IconButton* btnCfgDelete_ = nullptr;
    velo::ListView* lvConfigs_      = nullptr;
    velo::Grid* unsavedNotice_      = nullptr;
    velo::Window* questionBox_      = nullptr;
    velo::Button* btnSaveChanges_   = nullptr;
    mutable std::string markedConfig_; // The open job's text while unsaved
    velo::ListView* lvOverview_     = nullptr;

    // Right workspace: Folder pairs + 3-pane spreadsheet + per-side footer
    velo::StackPanel* pnlPairs_  = nullptr;
    velo::ListView* lvLeft_      = nullptr;
    velo::ListView* lvCenter_    = nullptr;
    velo::ListView* lvRight_     = nullptr;
    velo::Label* lblFooterLeft_   = nullptr;
    velo::Label* lblFooterCenter_ = nullptr;
    velo::Label* lblFooterRight_  = nullptr;
    velo::Border* emptyPanel_     = nullptr;
    velo::Label* emptyTitle_      = nullptr;
    velo::Label* emptyHint_       = nullptr;
    velo::Grid* filterNotice_     = nullptr;
    velo::Label* filterMessage_   = nullptr;
    velo::Button* btnShowAll_     = nullptr;
    velo::Border* planFooter_     = nullptr;

    // Bottom bar: Semantic Fluent filter chips + transfer summary + status/progress
    velo::FilterChip* btnFilterLtoR_     = nullptr;
    velo::FilterChip* btnFilterRtoL_     = nullptr;
    velo::FilterChip* btnFilterConflict_ = nullptr;
    velo::FilterChip* btnFilterDelete_   = nullptr;
    velo::FilterChip* btnFilterExcluded_ = nullptr;
    velo::FilterChip* btnFilterEqual_    = nullptr;
    TransferSummary* summaryStrip_       = nullptr;
    velo::Label* lblStatus_        = nullptr;
    velo::ProgressBar* progressBar_ = nullptr;
    velo::Button* btnDetails_      = nullptr;
    velo::Button* btnReport_       = nullptr;

    // Menu items
    velo::MenuItem* mnuNewCfg_     = nullptr;
    velo::MenuItem* mnuSaveCfg_    = nullptr;
    velo::MenuItem* mnuSaveCfgAs_  = nullptr;
    velo::MenuItem* mnuDelCfg_     = nullptr;
    velo::MenuItem* mnuExit_       = nullptr;
    velo::MenuItem* mnuCompare_    = nullptr;
    velo::MenuItem* mnuSync_       = nullptr;
    velo::MenuItem* mnuAbort_      = nullptr;
    velo::MenuItem* mnuLtoR_       = nullptr;
    velo::MenuItem* mnuRtoL_       = nullptr;
    velo::MenuItem* mnuMerge_      = nullptr;
    velo::MenuItem* mnuSkip_       = nullptr;
    velo::MenuItem* mnuRevert_     = nullptr;
    velo::MenuItem* mnuDiff_       = nullptr;
    velo::MenuItem* mnuIgnorePath_ = nullptr;
    velo::MenuItem* mnuSettings_   = nullptr;
    velo::MenuItem* mnuFilters_    = nullptr;
    velo::MenuItem* mnuComparison_ = nullptr;
    velo::MenuItem* mnuReport_     = nullptr;
    velo::MenuItem* mnuThemeSys_   = nullptr;
    velo::MenuItem* mnuThemeLight_ = nullptr;
    velo::MenuItem* mnuThemeDark_  = nullptr;
};

} // namespace unison
