#include "VeloSyncView.h"

#include <string_view>

namespace unison {

namespace {

constexpr std::string_view kMainWindowMarkup = R"xaml(
<Window title="Unison" width="1080" height="720">
    <Menu bottomline="true">
        <MenuItem header="_Profile">
            <MenuItem id="mnuNewProf" header="_New Profile..." shortcut="Ctrl+N" />
            <MenuItem id="mnuOpenRoots" header="_Open Folders..." shortcut="Ctrl+O" />
            <MenuItem id="mnuDelProf" header="_Delete Profile" enabled="false" />
            <MenuItem id="mnuRefreshProf" header="_Refresh Profiles" />
            <Separator />
            <MenuItem id="mnuExit" header="E_xit" shortcut="Alt+F4" />
        </MenuItem>
        <MenuItem header="_Sync">
            <MenuItem id="mnuScan" header="_Rescan" shortcut="F5" enabled="false" />
            <MenuItem id="mnuSync" header="_Synchronize" shortcut="Ctrl+G" enabled="false" />
            <MenuItem id="mnuAbort" header="_Abort" enabled="false" />
        </MenuItem>
        <MenuItem header="_Actions">
            <MenuItem id="mnuLtoR" header="Propagate _Left to Right" shortcut="Ctrl+Right" enabled="false" />
            <MenuItem id="mnuRtoL" header="Propagate _Right to Left" shortcut="Ctrl+Left" enabled="false" />
            <MenuItem id="mnuMerge" header="_Merge" shortcut="Ctrl+M" enabled="false" />
            <MenuItem id="mnuSkip" header="_Skip" shortcut="Ctrl+K" enabled="false" />
            <MenuItem id="mnuRevert" header="Re_vert to Default" shortcut="Ctrl+R" enabled="false" />
            <Separator />
            <MenuItem id="mnuDiff" header="Show _Diff..." shortcut="Ctrl+D" enabled="false" />
            <MenuItem id="mnuIgnorePath" header="_Ignore Path" shortcut="Ctrl+I" enabled="false" />
        </MenuItem>
        <MenuItem header="_View">
            <MenuItem header="_Theme">
                <MenuItem id="mnuThemeSys" header="_System" group="theme" checked="true" />
                <MenuItem id="mnuThemeLight" header="_Light" group="theme" />
                <MenuItem id="mnuThemeDark" header="_Dark" group="theme" />
            </MenuItem>
        </MenuItem>
    </Menu>
    <Grid rows="auto,auto,*,auto,130,auto" padding="12" rowspacing="8">
        <!-- Row 0: Profile Bar & Primary Actions -->
        <Grid row="0" columns="auto,220,auto,auto,auto,auto,*,180,130" columnspacing="8">
            <Label column="0" text="Profile:" color="secondary" valign="center" />
            <ComboBox id="cmbProfile" column="1" placeholder="Select profile..." valign="center" />
            <Button id="btnNewProf" column="2" text="New..." width="76" height="32" valign="center"
                    tooltip="Create a new Unison profile (Ctrl+N)" />
            <Button id="btnScan" column="3" text="Rescan" width="84" height="32" valign="center" enabled="false"
                    tooltip="Detect updates in both replicas (F5)" />
            <Button id="btnSync" column="4" text="Sync" width="88" height="32" valign="center" default="true"
                    enabled="false" tooltip="Propagate planned updates (Ctrl+G)" />
            <Button id="btnAbort" column="5" text="Abort" width="76" height="32" valign="center" enabled="false"
                    tooltip="Cancel running synchronization" />
            <TextBox id="txtFilter" column="7" placeholder="Filter paths..." valign="center" />
            <ComboBox id="cmbFilter" column="8" selectedindex="0" valign="center">
                <Item text="All changes" />
                <Item text="Conflicts" />
                <Item text="Left to Right" />
                <Item text="Right to Left" />
                <Item text="Errors" />
            </ComboBox>
        </Grid>

        <!-- Row 1: Active Roots Banner + Item Action Bar -->
        <Border row="1" background="card" borderbrush="card" cornerradius="6" padding="10,6">
            <Grid columns="*,auto" columnspacing="12">
                <Label id="lblRoots" column="0" text="Select or create a profile to begin." color="secondary"
                       style="caption" valign="center" />
                <StackPanel column="1" orientation="horizontal" padding="0" spacing="6" valign="center">
                    <Button id="btnLtoR" text="Left -> Right" width="106" height="28" enabled="false"
                            tooltip="Propagate selected items from Replica 1 to Replica 2" />
                    <Button id="btnRtoL" text="Right -> Left" width="106" height="28" enabled="false"
                            tooltip="Propagate selected items from Replica 2 to Replica 1" />
                    <Button id="btnMerge" text="Merge" width="68" height="28" enabled="false" />
                    <Button id="btnSkip" text="Skip" width="60" height="28" enabled="false" />
                    <Button id="btnRevert" text="Revert" width="68" height="28" enabled="false" />
                    <Button id="btnDiff" text="Diff..." width="68" height="28" enabled="false" />
                    <Button id="btnIgnore" text="Ignore" width="72" height="28" enabled="false" />
                </StackPanel>
            </Grid>
        </Border>

        <!-- Row 2: Reconciliation ListView -->
        <ListView id="lvItems" row="2" smoothscroll="true" compact="false">
            <ListViewColumn header="Path" width="380" minwidth="120" />
            <ListViewColumn header="Replica 1" width="125" minwidth="70" />
            <ListViewColumn header="Action" width="90" minwidth="64" align="center" />
            <ListViewColumn header="Replica 2" width="125" minwidth="70" />
            <ListViewColumn header="Size" width="95" minwidth="64" align="right" />
            <ListViewColumn header="Status" width="105" minwidth="64" />
            <ContextMenu>
                <MenuItem id="ctxLtoR" header="Propagate _Left to Right" />
                <MenuItem id="ctxRtoL" header="Propagate _Right to Left" />
                <MenuItem id="ctxMerge" header="_Merge" />
                <MenuItem id="ctxSkip" header="_Skip" />
                <MenuItem id="ctxRevert" header="Re_vert to Default" />
                <Separator />
                <MenuItem id="ctxDiff" header="Show _Diff..." />
                <Separator />
                <MenuItem id="ctxIgnorePath" header="Ignore this _path" />
                <MenuItem id="ctxIgnoreName" header="Ignore files with this _name" />
                <MenuItem id="ctxIgnoreExt" header="Ignore files with this _extension" />
            </ContextMenu>
        </ListView>

        <!-- Row 3: Resizable Splitter -->
        <GridSplitter row="3" resizedirection="rows" minsize="72" maxsize="340" />

        <!-- Row 4: Details Card -->
        <Border row="4" background="card" borderbrush="card" cornerradius="6" padding="10,8">
            <ScrollViewer vscroll="auto" hscroll="disabled">
                <Label id="lblDetails" text="No item selected." color="secondary" style="caption" wrap="true" />
            </ScrollViewer>
        </Border>

        <!-- Row 5: Status Bar & Progress -->
        <Grid row="5" columns="*,auto" columnspacing="12">
            <Label id="lblStatus" column="0" text="Starting Unison engine..." style="caption" color="secondary"
                   valign="center" />
            <ProgressBar id="progressBar" column="1" width="220" height="8" valign="center" visible="false" />
        </Grid>
    </Grid>
</Window>
)xaml";

constexpr std::string_view kNewProfileDialogMarkup = R"xaml(
<Window title="New Profile" width="520" height="330" resizable="false">
    <Grid rows="auto,auto,auto,auto,*,auto" columns="110,*" padding="20" rowspacing="10" columnspacing="12">
        <Label row="0" column="0" text="Profile name:" valign="center" />
        <TextBox id="dlgName" row="0" column="1" placeholder="e.g. work-docs" />

        <Label row="1" column="0" text="Replica 1:" valign="center" />
        <TextBox id="dlgRoot1" row="1" column="1" placeholder="C:\Users\you\Documents" />

        <Label row="2" column="0" text="Replica 2:" valign="center" />
        <TextBox id="dlgRoot2" row="2" column="1" placeholder="D:\Backup\Documents or ssh://host/path" />

        <Label row="3" column="0" text="Label (opt.):" valign="center" />
        <TextBox id="dlgLabel" row="3" column="1" placeholder="Optional description" />

        <StackPanel row="5" column="0" columnspan="2" orientation="horizontal" halign="right" padding="0" spacing="8">
            <Button id="dlgCancel" text="Cancel" width="96" height="34" cancel="true" />
            <Button id="dlgCreate" text="Create" width="104" height="34" default="true" enabled="false" />
        </StackPanel>
    </Grid>
</Window>
)xaml";

constexpr std::string_view kOpenRootsDialogMarkup = R"xaml(
<Window title="Open Folders" width="520" height="230" resizable="false">
    <Grid rows="auto,auto,*,auto" columns="110,*" padding="20" rowspacing="10" columnspacing="12">
        <Label row="0" column="0" text="Replica 1:" valign="center" />
        <TextBox id="dlgOpenRoot1" row="0" column="1" placeholder="C:\FolderA" />

        <Label row="1" column="0" text="Replica 2:" valign="center" />
        <TextBox id="dlgOpenRoot2" row="1" column="1" placeholder="C:\FolderB or ssh://host/path" />

        <StackPanel row="3" column="0" columnspan="2" orientation="horizontal" halign="right" padding="0" spacing="8">
            <Button id="dlgOpenCancel" text="Cancel" width="96" height="34" cancel="true" />
            <Button id="dlgOpenOk" text="Open" width="96" height="34" default="true" enabled="false" />
        </StackPanel>
    </Grid>
</Window>
)xaml";

constexpr std::string_view kDiffDialogMarkup = R"xaml(
<Window title="Differences" width="760" height="540">
    <Grid rows="*,auto" padding="14" rowspacing="10">
        <Border row="0" background="card" borderbrush="card" cornerradius="6" padding="10">
            <ScrollViewer vscroll="auto" hscroll="auto">
                <Label id="dlgDiffText" text="" style="caption" wrap="true" />
            </ScrollViewer>
        </Border>
        <StackPanel row="1" orientation="horizontal" halign="right" padding="0" spacing="8">
            <Button id="dlgDiffClose" text="Close" width="96" height="34" default="true" cancel="true" />
        </StackPanel>
    </Grid>
</Window>
)xaml";

} // namespace

VeloSyncView::VeloSyncView(velo::Application& app) : app_(app), window_((registerCustomWidgets(), app.createWindow(kMainWindowMarkup))) {
    bindWidgets();
    wireEvents();
}

void VeloSyncView::bindWidgets() {
    cmbProfile_  = window_.getById<velo::ComboBox>("cmbProfile");
    btnNewProf_  = window_.getById<velo::Button>("btnNewProf");
    btnScan_     = window_.getById<velo::Button>("btnScan");
    btnSync_     = window_.getById<velo::Button>("btnSync");
    btnAbort_    = window_.getById<velo::Button>("btnAbort");
    txtFilter_   = window_.getById<velo::TextBox>("txtFilter");
    cmbFilter_   = window_.getById<velo::ComboBox>("cmbFilter");
    lblRoots_    = window_.getById<velo::Label>("lblRoots");
    btnLtoR_     = window_.getById<velo::Button>("btnLtoR");
    btnRtoL_     = window_.getById<velo::Button>("btnRtoL");
    btnMerge_    = window_.getById<velo::Button>("btnMerge");
    btnSkip_     = window_.getById<velo::Button>("btnSkip");
    btnRevert_   = window_.getById<velo::Button>("btnRevert");
    btnDiff_     = window_.getById<velo::Button>("btnDiff");
    btnIgnore_   = window_.getById<velo::Button>("btnIgnore");
    lvItems_     = window_.getById<velo::ListView>("lvItems");
    lblDetails_  = window_.getById<velo::Label>("lblDetails");
    lblStatus_   = window_.getById<velo::Label>("lblStatus");
    progressBar_ = window_.getById<ProgressBar>("progressBar");

    mnuNewProf_     = window_.getById<velo::MenuItem>("mnuNewProf");
    mnuOpenRoots_   = window_.getById<velo::MenuItem>("mnuOpenRoots");
    mnuDelProf_     = window_.getById<velo::MenuItem>("mnuDelProf");
    mnuRefreshProf_ = window_.getById<velo::MenuItem>("mnuRefreshProf");
    mnuExit_        = window_.getById<velo::MenuItem>("mnuExit");
    mnuScan_        = window_.getById<velo::MenuItem>("mnuScan");
    mnuSync_        = window_.getById<velo::MenuItem>("mnuSync");
    mnuAbort_       = window_.getById<velo::MenuItem>("mnuAbort");
    mnuLtoR_        = window_.getById<velo::MenuItem>("mnuLtoR");
    mnuRtoL_        = window_.getById<velo::MenuItem>("mnuRtoL");
    mnuMerge_       = window_.getById<velo::MenuItem>("mnuMerge");
    mnuSkip_        = window_.getById<velo::MenuItem>("mnuSkip");
    mnuRevert_      = window_.getById<velo::MenuItem>("mnuRevert");
    mnuDiff_        = window_.getById<velo::MenuItem>("mnuDiff");
    mnuIgnorePath_  = window_.getById<velo::MenuItem>("mnuIgnorePath");
    mnuThemeSys_    = window_.getById<velo::MenuItem>("mnuThemeSys");
    mnuThemeLight_  = window_.getById<velo::MenuItem>("mnuThemeLight");
    mnuThemeDark_   = window_.getById<velo::MenuItem>("mnuThemeDark");

    ctxLtoR_       = window_.getById<velo::MenuItem>("ctxLtoR");
    ctxRtoL_       = window_.getById<velo::MenuItem>("ctxRtoL");
    ctxMerge_      = window_.getById<velo::MenuItem>("ctxMerge");
    ctxSkip_       = window_.getById<velo::MenuItem>("ctxSkip");
    ctxRevert_     = window_.getById<velo::MenuItem>("ctxRevert");
    ctxDiff_       = window_.getById<velo::MenuItem>("ctxDiff");
    ctxIgnorePath_ = window_.getById<velo::MenuItem>("ctxIgnorePath");
    ctxIgnoreName_ = window_.getById<velo::MenuItem>("ctxIgnoreName");
    ctxIgnoreExt_  = window_.getById<velo::MenuItem>("ctxIgnoreExt");
}

void VeloSyncView::wireEvents() {
    auto fireDir = [this](const char* dir) {
        if (onSetDirection) {
            auto sel = selectedVisibleRows();
            if (!sel.empty()) onSetDirection(sel, dir);
        }
    };
    auto fireIgnore = [this](const char* mode) {
        if (onIgnoreItem) {
            if (auto row = primarySelectedRow()) onIgnoreItem(*row, mode);
        }
    };
    auto fireDiff = [this]() {
        if (onDiffItem) {
            if (auto row = primarySelectedRow()) onDiffItem(*row);
        }
    };

    if (cmbProfile_) {
        cmbProfile_->onSelectionChanged = [this]() {
            if (updatingProfileCombo_) return;
            int idx = cmbProfile_->selectedIndex();
            if (idx >= 0 && static_cast<size_t>(idx) < profiles_.size() && onProfileSelected) {
                onProfileSelected(profiles_[idx].name);
            }
        };
    }

    if (btnNewProf_) btnNewProf_->onClick = [this]() { openNewProfileDialog(); };
    if (mnuNewProf_) mnuNewProf_->onClick = [this]() { openNewProfileDialog(); };
    if (mnuOpenRoots_) mnuOpenRoots_->onClick = [this]() { openRootsDialog(); };
    if (mnuDelProf_) {
        mnuDelProf_->onClick = [this]() {
            velo::showMessageBox(window_, "Delete Profile",
                                 "Delete the currently open profile file from your Unison directory?",
                                 {"Delete", "Cancel"}, [this](int choice) {
                                     if (choice == 0 && onDeleteProfile) onDeleteProfile();
                                 });
        };
    }
    if (mnuRefreshProf_) mnuRefreshProf_->onClick = [this]() { if (onRefreshProfiles) onRefreshProfiles(); };
    if (mnuExit_) mnuExit_->onClick = [this]() { window_.close(); };

    if (btnScan_) btnScan_->onClick = [this]() { if (onScan) onScan(); };
    if (mnuScan_) mnuScan_->onClick = [this]() { if (onScan) onScan(); };
    if (btnSync_) btnSync_->onClick = [this]() { if (onSync) onSync(); };
    if (mnuSync_) mnuSync_->onClick = [this]() { if (onSync) onSync(); };
    if (btnAbort_) btnAbort_->onClick = [this]() { if (onAbort) onAbort(); };
    if (mnuAbort_) mnuAbort_->onClick = [this]() { if (onAbort) onAbort(); };

    if (btnLtoR_) btnLtoR_->onClick = [fireDir]() { fireDir("left_to_right"); };
    if (mnuLtoR_) mnuLtoR_->onClick = [fireDir]() { fireDir("left_to_right"); };
    if (ctxLtoR_) ctxLtoR_->onClick = [fireDir]() { fireDir("left_to_right"); };

    if (btnRtoL_) btnRtoL_->onClick = [fireDir]() { fireDir("right_to_left"); };
    if (mnuRtoL_) mnuRtoL_->onClick = [fireDir]() { fireDir("right_to_left"); };
    if (ctxRtoL_) ctxRtoL_->onClick = [fireDir]() { fireDir("right_to_left"); };

    if (btnMerge_) btnMerge_->onClick = [fireDir]() { fireDir("merge"); };
    if (mnuMerge_) mnuMerge_->onClick = [fireDir]() { fireDir("merge"); };
    if (ctxMerge_) ctxMerge_->onClick = [fireDir]() { fireDir("merge"); };

    if (btnSkip_) btnSkip_->onClick = [fireDir]() { fireDir("skip"); };
    if (mnuSkip_) mnuSkip_->onClick = [fireDir]() { fireDir("skip"); };
    if (ctxSkip_) ctxSkip_->onClick = [fireDir]() { fireDir("skip"); };

    if (btnRevert_) btnRevert_->onClick = [fireDir]() { fireDir("revert"); };
    if (mnuRevert_) mnuRevert_->onClick = [fireDir]() { fireDir("revert"); };
    if (ctxRevert_) ctxRevert_->onClick = [fireDir]() { fireDir("revert"); };

    if (btnDiff_) btnDiff_->onClick = [fireDiff]() { fireDiff(); };
    if (mnuDiff_) mnuDiff_->onClick = [fireDiff]() { fireDiff(); };
    if (ctxDiff_) ctxDiff_->onClick = [fireDiff]() { fireDiff(); };

    if (btnIgnore_) btnIgnore_->onClick = [fireIgnore]() { fireIgnore("path"); };
    if (mnuIgnorePath_) mnuIgnorePath_->onClick = [fireIgnore]() { fireIgnore("path"); };
    if (ctxIgnorePath_) ctxIgnorePath_->onClick = [fireIgnore]() { fireIgnore("path"); };
    if (ctxIgnoreName_) ctxIgnoreName_->onClick = [fireIgnore]() { fireIgnore("name"); };
    if (ctxIgnoreExt_) ctxIgnoreExt_->onClick = [fireIgnore]() { fireIgnore("ext"); };

    if (txtFilter_) {
        txtFilter_->onTextChanged = [this]() {
            if (onFilterTextChanged) onFilterTextChanged(txtFilter_->getText());
        };
    }
    if (cmbFilter_) {
        cmbFilter_->onSelectionChanged = [this]() {
            if (!onFilterModeChanged) return;
            int idx = cmbFilter_->selectedIndex();
            FilterMode mode = FilterMode::All;
            if (idx == 1) mode = FilterMode::Conflicts;
            else if (idx == 2) mode = FilterMode::LeftToRight;
            else if (idx == 3) mode = FilterMode::RightToLeft;
            else if (idx == 4) mode = FilterMode::Errors;
            onFilterModeChanged(mode);
        };
    }

    if (mnuThemeSys_) mnuThemeSys_->onClick = [this]() { app_.followSystemTheme(); };
    if (mnuThemeLight_) mnuThemeLight_->onClick = [this]() { app_.setTheme(velo::Theme::light()); };
    if (mnuThemeDark_) mnuThemeDark_->onClick = [this]() { app_.setTheme(velo::Theme::dark()); };

    if (lvItems_) {
        lvItems_->cellText = [this](size_t row, int col) -> std::string_view {
            if (row >= rows_.size()) return {};
            const auto& r = rows_[row];
            switch (col) {
            case 0: return r.path;
            case 1: return r.root1Text;
            case 2: return r.actionText;
            case 3: return r.root2Text;
            case 4: return r.sizeText;
            case 5: return r.statusText;
            default: return {};
            }
        };
        lvItems_->rowStyle = [this](size_t row) -> velo::ListView::RowStyle {
            velo::ListView::RowStyle st;
            if (row >= rows_.size()) return st;
            const auto& r = rows_[row];
            st.dimmed     = r.dimmed;
            if (!r.dimmed && r.kind != RowVisualKind::Normal) {
                st.color = colorForKind(r.kind);
            }
            return st;
        };
        lvItems_->rowToolTip = [this](size_t row) -> std::string_view {
            if (row >= rows_.size()) return {};
            return rows_[row].tooltip;
        };
        lvItems_->onSelectionChanged = [this]() {
            if (onSelectionChanged) onSelectionChanged(selectedVisibleRows());
        };
        lvItems_->onHeaderClicked = [this](int col) {
            if (onHeaderClicked) onHeaderClicked(col);
        };
        lvItems_->onItemInvoked = [this](size_t row) {
            if (onDiffItem) onDiffItem(row);
        };
    }
}

SDL_Color VeloSyncView::colorForKind(RowVisualKind kind) const {
    const bool dark = window_.theme().isDark;
    switch (kind) {
    case RowVisualKind::LeftToRight:
        return dark ? SDL_Color{108, 203, 95, 255} : SDL_Color{16, 124, 16, 255};
    case RowVisualKind::RightToLeft:
        return dark ? SDL_Color{96, 205, 255, 255} : SDL_Color{0, 95, 184, 255};
    case RowVisualKind::Merge:
        return dark ? SDL_Color{76, 194, 176, 255} : SDL_Color{0, 130, 114, 255};
    case RowVisualKind::Conflict:
        return dark ? SDL_Color{252, 225, 0, 255} : SDL_Color{184, 96, 0, 255};
    case RowVisualKind::Error:
        return dark ? SDL_Color{255, 153, 164, 255} : SDL_Color{196, 43, 28, 255};
    case RowVisualKind::Done:
    case RowVisualKind::Normal:
    default:
        return window_.theme().textPrimary;
    }
}

std::vector<size_t> VeloSyncView::selectedVisibleRows() const {
    std::vector<size_t> out;
    if (!lvItems_) return out;
    for (const auto& range : lvItems_->selectedRanges()) {
        for (size_t r = range.first; r <= range.last && r < rows_.size(); ++r) {
            out.push_back(r);
        }
    }
    return out;
}

std::optional<size_t> VeloSyncView::primarySelectedRow() const {
    if (!lvItems_) return std::nullopt;
    if (auto ctx = lvItems_->contextRow(); ctx && *ctx < rows_.size()) return ctx;
    auto sel = selectedVisibleRows();
    if (!sel.empty()) return sel.front();
    return std::nullopt;
}

void VeloSyncView::setWindowTitle(const std::string& title) { window_.setTitle(title); }

void VeloSyncView::setProfiles(const std::vector<ProfileInfo>& profiles, const std::string& active) {
    profiles_ = profiles;
    if (!cmbProfile_) return;
    updatingProfileCombo_ = true;
    std::vector<std::string> labels;
    labels.reserve(profiles_.size());
    int activeIdx = -1;
    for (size_t i = 0; i < profiles_.size(); ++i) {
        std::string item = profiles_[i].name;
        if (!profiles_[i].label.empty()) item += " — " + profiles_[i].label;
        labels.push_back(std::move(item));
        if (!active.empty() && profiles_[i].name == active) activeIdx = static_cast<int>(i);
    }
    cmbProfile_->setItems(std::move(labels));
    cmbProfile_->setSelectedIndex(activeIdx);
    updatingProfileCombo_ = false;
}

void VeloSyncView::setRootHeaders(const std::string& leftLabel, const std::string& rightLabel,
                                  const std::string& rootsBanner) {
    if (lvItems_) {
        if (auto* c1 = lvItems_->column(1)) c1->setHeader(leftLabel);
        if (auto* c3 = lvItems_->column(3)) c3->setHeader(rightLabel);
    }
    if (lblRoots_) lblRoots_->setText(rootsBanner);
}

void VeloSyncView::setRows(std::vector<RowViewModel> rows) {
    rows_ = std::move(rows);
    if (lvItems_) {
        lvItems_->setItemCount(rows_.size());
    }
}

void VeloSyncView::updateRow(size_t visibleIndex, RowViewModel row) {
    if (visibleIndex >= rows_.size()) return;
    rows_[visibleIndex] = std::move(row);
    if (lvItems_) lvItems_->refreshRow(visibleIndex);
}

void VeloSyncView::setSortIndicator(int column, bool ascending) {
    if (lvItems_) lvItems_->setSortIndicator(column, ascending);
}

void VeloSyncView::setDetailsText(const std::string& text) {
    if (lblDetails_) lblDetails_->setText(text);
}

void VeloSyncView::setStatusText(const std::string& text) {
    if (lblStatus_) lblStatus_->setText(text);
}

void VeloSyncView::setProgress(double fraction, bool visible) {
    if (!progressBar_) return;
    progressBar_->setVisible(visible);
    progressBar_->setValue(fraction);
}

void VeloSyncView::setCapabilities(const UiCapabilities& caps) {
    auto setEn = [](velo::Widget* w, bool en) {
        if (w) w->setEnabled(en);
    };
    setEn(cmbProfile_, !caps.busy);
    setEn(btnNewProf_, !caps.busy);
    setEn(mnuNewProf_, !caps.busy);
    setEn(mnuOpenRoots_, !caps.busy);
    setEn(mnuDelProf_, caps.canDeleteProfile);
    setEn(mnuRefreshProf_, !caps.busy);
    setEn(btnScan_, caps.canScan);
    setEn(mnuScan_, caps.canScan);
    setEn(btnSync_, caps.canSync);
    setEn(mnuSync_, caps.canSync);
    setEn(btnAbort_, caps.canAbort);
    setEn(mnuAbort_, caps.canAbort);

    setEn(btnLtoR_, caps.canActOnItems);
    setEn(btnRtoL_, caps.canActOnItems);
    setEn(btnMerge_, caps.canActOnItems);
    setEn(btnSkip_, caps.canActOnItems);
    setEn(btnRevert_, caps.canActOnItems);
    setEn(btnDiff_, caps.canDiff);
    setEn(btnIgnore_, caps.canDiff);

    setEn(mnuLtoR_, caps.canActOnItems);
    setEn(mnuRtoL_, caps.canActOnItems);
    setEn(mnuMerge_, caps.canActOnItems);
    setEn(mnuSkip_, caps.canActOnItems);
    setEn(mnuRevert_, caps.canActOnItems);
    setEn(mnuDiff_, caps.canDiff);
    setEn(mnuIgnorePath_, caps.canDiff);

    setEn(ctxLtoR_, caps.canActOnItems);
    setEn(ctxRtoL_, caps.canActOnItems);
    setEn(ctxMerge_, caps.canActOnItems);
    setEn(ctxSkip_, caps.canActOnItems);
    setEn(ctxRevert_, caps.canActOnItems);
    setEn(ctxDiff_, caps.canDiff);
    setEn(ctxIgnorePath_, caps.canDiff);
    setEn(ctxIgnoreName_, caps.canDiff);
    setEn(ctxIgnoreExt_, caps.canDiff);
}

void VeloSyncView::showError(const std::string& title, const std::string& message) {
    velo::showMessageBox(window_, title, message, {"OK"});
}

void VeloSyncView::showInfo(const std::string& title, const std::string& message) {
    velo::showMessageBox(window_, title, message, {"OK"});
}

void VeloSyncView::showDiffDialog(const std::string& title, const std::string& diffText) {
    velo::Window& dlg = window_.openDialog(kDiffDialogMarkup);
    dlg.setTitle(title);
    if (auto* lbl = dlg.getById<velo::Label>("dlgDiffText")) lbl->setText(diffText);
    if (auto* btn = dlg.getById<velo::Button>("dlgDiffClose")) {
        btn->onClick = [&dlg]() { dlg.close(); };
    }
}

void VeloSyncView::showConfirmPrompt(int promptId, const std::string& title, const std::string& message,
                                     const std::string& acceptLabel, const std::string& cancelLabel) {
    velo::showMessageBox(window_, title, message, {cancelLabel, acceptLabel}, [this, promptId](int choice) {
        if (onPromptReply) onPromptReply(promptId, choice == 1);
    });
}

void VeloSyncView::openNewProfileDialog() {
    velo::Window& dlg = window_.openDialog(kNewProfileDialogMarkup);
    auto* txtName     = dlg.getById<velo::TextBox>("dlgName");
    auto* txtR1       = dlg.getById<velo::TextBox>("dlgRoot1");
    auto* txtR2       = dlg.getById<velo::TextBox>("dlgRoot2");
    auto* txtLabel    = dlg.getById<velo::TextBox>("dlgLabel");
    auto* btnCreate   = dlg.getById<velo::Button>("dlgCreate");
    auto* btnCancel   = dlg.getById<velo::Button>("dlgCancel");

    auto validate = [txtName, txtR1, txtR2, btnCreate]() {
        bool ok = txtName && txtR1 && txtR2 && !txtName->getText().empty() && !txtR1->getText().empty() &&
                  !txtR2->getText().empty();
        if (btnCreate) btnCreate->setEnabled(ok);
    };
    if (txtName) txtName->onTextChanged = validate;
    if (txtR1) txtR1->onTextChanged = validate;
    if (txtR2) txtR2->onTextChanged = validate;
    if (btnCancel) btnCancel->onClick = [&dlg]() { dlg.close(); };
    if (btnCreate) {
        btnCreate->onClick = [this, &dlg, txtName, txtR1, txtR2, txtLabel]() {
            std::string name  = txtName ? txtName->getText() : "";
            std::string r1    = txtR1 ? txtR1->getText() : "";
            std::string r2    = txtR2 ? txtR2->getText() : "";
            std::string label = txtLabel ? txtLabel->getText() : "";
            dlg.close();
            if (onCreateProfile) onCreateProfile(name, r1, r2, label);
        };
    }
}

void VeloSyncView::openRootsDialog() {
    velo::Window& dlg = window_.openDialog(kOpenRootsDialogMarkup);
    auto* txtR1       = dlg.getById<velo::TextBox>("dlgOpenRoot1");
    auto* txtR2       = dlg.getById<velo::TextBox>("dlgOpenRoot2");
    auto* btnOk       = dlg.getById<velo::Button>("dlgOpenOk");
    auto* btnCancel   = dlg.getById<velo::Button>("dlgOpenCancel");

    auto validate = [txtR1, txtR2, btnOk]() {
        bool ok = txtR1 && txtR2 && !txtR1->getText().empty() && !txtR2->getText().empty();
        if (btnOk) btnOk->setEnabled(ok);
    };
    if (txtR1) txtR1->onTextChanged = validate;
    if (txtR2) txtR2->onTextChanged = validate;
    if (btnCancel) btnCancel->onClick = [&dlg]() { dlg.close(); };
    if (btnOk) {
        btnOk->onClick = [this, &dlg, txtR1, txtR2]() {
            std::string r1 = txtR1 ? txtR1->getText() : "";
            std::string r2 = txtR2 ? txtR2->getText() : "";
            dlg.close();
            if (onOpenRoots) onOpenRoots(r1, r2);
        };
    }
}

} // namespace unison
