#pragma once

#include "ISyncView.h"
#include "ProgressBar.h"

#include <velo/Application.h>
#include <velo/Border.h>
#include <velo/ComboBox.h>
#include <velo/Grid.h>
#include <velo/GridSplitter.h>
#include <velo/ListView.h>
#include <velo/Menu.h>
#include <velo/MessageBox.h>
#include <velo/ScrollViewer.h>
#include <velo/TextBox.h>
#include <velo/Widgets.h>

#include <string>
#include <vector>

namespace unison {

class VeloSyncView : public ISyncView {
public:
    explicit VeloSyncView(velo::Application& app);

    velo::Window& window() { return window_; }

    // ISyncView implementation
    void setWindowTitle(const std::string& title) override;
    void setProfiles(const std::vector<ProfileInfo>& profiles, const std::string& active) override;
    void setRootHeaders(const std::string& leftLabel, const std::string& rightLabel,
                        const std::string& rootsBanner) override;
    void setRows(std::vector<RowViewModel> rows) override;
    void updateRow(size_t visibleIndex, RowViewModel row) override;
    void setSortIndicator(int column, bool ascending) override;
    void setDetailsText(const std::string& text) override;
    void setStatusText(const std::string& text) override;
    void setProgress(double fraction, bool visible) override;
    void setCapabilities(const UiCapabilities& caps) override;
    void showError(const std::string& title, const std::string& message) override;
    void showInfo(const std::string& title, const std::string& message) override;
    void showDiffDialog(const std::string& title, const std::string& diffText) override;
    void showConfirmPrompt(int promptId, const std::string& title, const std::string& message,
                           const std::string& acceptLabel, const std::string& cancelLabel) override;

    void openNewProfileDialog();
    void openRootsDialog();

private:
    void bindWidgets();
    void wireEvents();
    std::vector<size_t> selectedVisibleRows() const;
    std::optional<size_t> primarySelectedRow() const;
    SDL_Color colorForKind(RowVisualKind kind) const;

    velo::Application& app_;
    velo::Window& window_;

    std::vector<ProfileInfo> profiles_;
    std::vector<RowViewModel> rows_;
    bool updatingProfileCombo_ = false;

    // Main controls
    velo::ComboBox* cmbProfile_ = nullptr;
    velo::Button* btnNewProf_   = nullptr;
    velo::Button* btnScan_      = nullptr;
    velo::Button* btnSync_      = nullptr;
    velo::Button* btnAbort_     = nullptr;
    velo::TextBox* txtFilter_   = nullptr;
    velo::ComboBox* cmbFilter_  = nullptr;

    velo::Label* lblRoots_    = nullptr;
    velo::Button* btnLtoR_    = nullptr;
    velo::Button* btnRtoL_    = nullptr;
    velo::Button* btnMerge_   = nullptr;
    velo::Button* btnSkip_    = nullptr;
    velo::Button* btnRevert_  = nullptr;
    velo::Button* btnDiff_    = nullptr;
    velo::Button* btnIgnore_  = nullptr;

    velo::ListView* lvItems_   = nullptr;
    velo::Label* lblDetails_   = nullptr;
    velo::Label* lblStatus_    = nullptr;
    ProgressBar* progressBar_  = nullptr;

    // Menu items
    velo::MenuItem* mnuNewProf_     = nullptr;
    velo::MenuItem* mnuOpenRoots_   = nullptr;
    velo::MenuItem* mnuDelProf_     = nullptr;
    velo::MenuItem* mnuRefreshProf_ = nullptr;
    velo::MenuItem* mnuExit_        = nullptr;
    velo::MenuItem* mnuScan_        = nullptr;
    velo::MenuItem* mnuSync_        = nullptr;
    velo::MenuItem* mnuAbort_       = nullptr;
    velo::MenuItem* mnuLtoR_        = nullptr;
    velo::MenuItem* mnuRtoL_        = nullptr;
    velo::MenuItem* mnuMerge_       = nullptr;
    velo::MenuItem* mnuSkip_        = nullptr;
    velo::MenuItem* mnuRevert_      = nullptr;
    velo::MenuItem* mnuDiff_        = nullptr;
    velo::MenuItem* mnuIgnorePath_  = nullptr;
    velo::MenuItem* mnuThemeSys_    = nullptr;
    velo::MenuItem* mnuThemeLight_  = nullptr;
    velo::MenuItem* mnuThemeDark_   = nullptr;

    // Context menu items
    velo::MenuItem* ctxLtoR_       = nullptr;
    velo::MenuItem* ctxRtoL_       = nullptr;
    velo::MenuItem* ctxMerge_      = nullptr;
    velo::MenuItem* ctxSkip_       = nullptr;
    velo::MenuItem* ctxRevert_     = nullptr;
    velo::MenuItem* ctxDiff_       = nullptr;
    velo::MenuItem* ctxIgnorePath_ = nullptr;
    velo::MenuItem* ctxIgnoreName_ = nullptr;
    velo::MenuItem* ctxIgnoreExt_  = nullptr;
};

} // namespace unison
