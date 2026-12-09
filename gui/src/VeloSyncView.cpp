#include "VeloSyncView.h"

#include <velo/Icon.h>

#include <algorithm>
#include <cmath>
#include <sstream>
#include <string_view>

namespace unison {

namespace {

constexpr std::string_view kMainWindowMarkup = R"xaml(
<Window title="Unison" width="1260" height="780">
    <Menu bottomline="true">
        <MenuItem header="_File">
            <MenuItem id="mnuNewCfg" header="_New Configuration" shortcut="Ctrl+N" />
            <MenuItem id="mnuSaveCfg" header="_Save Configuration" shortcut="Ctrl+S" enabled="false" />
            <MenuItem id="mnuSaveCfgAs" header="Save Configuration _As..." shortcut="Ctrl+Shift+S" enabled="false" />
            <MenuItem id="mnuDelCfg" header="_Delete Configuration" enabled="false" />
            <Separator />
            <MenuItem id="mnuExit" header="E_xit" shortcut="Alt+F4" />
        </MenuItem>
        <MenuItem header="_Actions">
            <MenuItem id="mnuCompare" header="_Compare" shortcut="F5" enabled="false" />
            <MenuItem id="mnuSync" header="_Synchronize" shortcut="F9" enabled="false" />
            <MenuItem id="mnuAbort" header="_Abort" enabled="false" />
            <Separator />
            <MenuItem id="mnuLtoR" header="Copy _Left to Right" shortcut="Ctrl+Right" enabled="false" />
            <MenuItem id="mnuRtoL" header="Copy _Right to Left" shortcut="Ctrl+Left" enabled="false" />
            <MenuItem id="mnuMerge" header="_Merge" shortcut="Ctrl+M" enabled="false" />
            <MenuItem id="mnuSkip" header="_Exclude / Skip" shortcut="Ctrl+K" enabled="false" />
            <MenuItem id="mnuRevert" header="Re_vert to Default" shortcut="Ctrl+R" enabled="false" />
            <Separator />
            <MenuItem id="mnuDiff" header="Show _Diff..." shortcut="Ctrl+D" enabled="false" />
            <MenuItem id="mnuIgnorePath" header="_Ignore Path" shortcut="Ctrl+I" enabled="false" />
        </MenuItem>
        <MenuItem header="_Tools">
            <MenuItem id="mnuSettings" header="_Synchronization Settings..." shortcut="F8" />
            <MenuItem id="mnuFilters" header="_Filter Rules..." shortcut="F7" />
        </MenuItem>
        <MenuItem header="_View">
            <MenuItem header="_Theme">
                <MenuItem id="mnuThemeSys" header="_System" group="theme" checked="true" />
                <MenuItem id="mnuThemeLight" header="_Light" group="theme" />
                <MenuItem id="mnuThemeDark" header="_Dark" group="theme" />
            </MenuItem>
        </MenuItem>
    </Menu>
    <Grid rows="auto,*,auto" padding="10" rowspacing="8">
        <!-- Row 0: Prominent FreeFileSync-style Top Toolbar -->
        <Border row="0" background="card" borderbrush="card" cornerradius="6" padding="10,8">
            <Grid columns="auto,auto,auto,*,auto,auto,auto" columnspacing="8">
                <Button id="btnCompare" column="0" text="Compare" width="144" height="38" enabled="false"
                        valign="center" tooltip="Compare all configured folder pairs (F5)" />
                <IconButton id="btnSettings" column="1" iconsize="18" monochrome="true" valign="center"
                            tooltip="Synchronization settings (F8)" />
                <IconButton id="btnFilter" column="2" iconsize="18" monochrome="true" valign="center"
                            tooltip="Exclude and include filter rules (F7)" />
                <TextBox id="txtSearch" column="4" width="210" placeholder="Filter visible paths..." valign="center" />
                <Button id="btnSync" column="5" text="Synchronize" width="160" height="38" default="true"
                        enabled="false" valign="center" tooltip="Start synchronization (F9)" />
                <Button id="btnAbort" column="6" text="Abort" width="88" height="38" enabled="false"
                        valign="center" tooltip="Cancel active synchronization" />
            </Grid>
        </Border>

        <!-- Row 1: Left Sidebar (Configuration + Overview) | Resizable Splitter | Right Dual-Pane Workspace -->
        <Grid row="1" columns="245,auto,*" columnspacing="0">
            <!-- Left Sidebar -->
            <Grid column="0" rows="*,auto,*" rowspacing="0">
                <!-- Configuration Panel -->
                <Border row="0" background="card" borderbrush="card" cornerradius="6" padding="8">
                    <Grid rows="auto,*" rowspacing="6">
                        <Grid row="0" columns="*,auto,auto,auto,auto" columnspacing="2">
                            <Label column="0" text="Configuration" style="captionstrong" valign="center" />
                            <IconButton id="btnCfgNew" column="1" iconsize="15" monochrome="true" valign="center"
                                        tooltip="New configuration (Ctrl+N)" />
                            <IconButton id="btnCfgOpen" column="2" iconsize="15" monochrome="true" valign="center"
                                        tooltip="Refresh saved configurations" />
                            <IconButton id="btnCfgSave" column="3" iconsize="15" monochrome="true" valign="center"
                                        enabled="false" tooltip="Save configuration (Ctrl+S)" />
                            <IconButton id="btnCfgDelete" column="4" iconsize="15" monochrome="true" valign="center"
                                        enabled="false" tooltip="Delete selected configuration" />
                        </Grid>
                        <ListView id="lvConfigs" row="1" compact="true" singleselect="true" hscroll="disabled">
                            <ListViewColumn header="Saved Jobs" width="205" minwidth="100" />
                        </ListView>
                    </Grid>
                </Border>

                <GridSplitter row="1" resizedirection="rows" minsize="110" maxsize="440" />

                <!-- Overview Panel -->
                <Border row="2" background="card" borderbrush="card" cornerradius="6" padding="8">
                    <Grid rows="auto,*" rowspacing="6">
                        <Label row="0" text="Overview" style="captionstrong" valign="center" />
                        <ScrollViewer row="1" vscroll="auto" hscroll="auto">
                            <TreeView id="treeOverview" compact="true" />
                        </ScrollViewer>
                    </Grid>
                </Border>
            </Grid>

            <GridSplitter column="1" resizedirection="columns" minsize="170" maxsize="420" />

            <!-- Main Workspace: Folder Pairs + Parallel Dual-Pane File Lists -->
            <Grid column="2" rows="auto,*" rowspacing="8">
                <!-- Folder Selection Pairs -->
                <Border row="0" background="card" borderbrush="card" cornerradius="6" padding="8,6">
                    <StackPanel id="pnlPairs" orientation="vertical" padding="0" spacing="6" />
                </Border>

                <!-- Parallel Spreadsheet Panes + Central Checkbox/Arrow Column -->
                <Border row="1" background="card" borderbrush="card" cornerradius="6" padding="1">
                    <Grid columns="*,2,108,2,*" columnspacing="0">
                        <ListView id="lvLeft" column="0" compact="true" gridlines="true" vscroll="hidden"
                                  hscroll="auto">
                            <ListViewColumn header="Relative Path" width="145" minwidth="60" />
                            <ListViewColumn header="Left Name" width="165" minwidth="70" />
                            <ListViewColumn header="Size" width="76" minwidth="50" align="right" />
                            <ListViewColumn header="Modified" width="118" minwidth="70" />
                        </ListView>

                        <PaneDivider column="1" />

                        <ListView id="lvCenter" column="2" compact="true" gridlines="true" vscroll="hidden"
                                  hscroll="disabled">
                            <ListViewColumn header="Action" width="108" minwidth="96" align="center"
                                            resizable="false" />
                        </ListView>

                        <PaneDivider column="3" />

                        <ListView id="lvRight" column="4" compact="true" gridlines="true" vscroll="auto"
                                  hscroll="auto">
                            <ListViewColumn header="Relative Path" width="145" minwidth="60" />
                            <ListViewColumn header="Right Name" width="165" minwidth="70" />
                            <ListViewColumn header="Size" width="76" minwidth="50" align="right" />
                            <ListViewColumn header="Modified" width="118" minwidth="70" />
                        </ListView>
                    </Grid>
                </Border>
            </Grid>
        </Grid>

        <!-- Row 2: Bottom Toolbar (View Filters + Statistics + Progress) -->
        <Border row="2" background="card" borderbrush="card" cornerradius="6" padding="10,6">
            <Grid rows="auto,auto" rowspacing="6">
                <Grid row="0" columns="auto,*,auto" columnspacing="10">
                    <StackPanel column="0" orientation="horizontal" padding="0" spacing="6" valign="center">
                        <Button id="btnFilterLtoR" text="Left -> Right (0)" width="136" height="28" checkable="true"
                                checked="true" tooltip="Show/hide items propagating Left to Right" />
                        <Button id="btnFilterRtoL" text="Right -> Left (0)" width="136" height="28" checkable="true"
                                checked="true" tooltip="Show/hide items propagating Right to Left" />
                        <Button id="btnFilterConflict" text="Conflicts (0)" width="110" height="28" checkable="true"
                                checked="true" tooltip="Show/hide conflicts" />
                        <Button id="btnFilterDelete" text="Deletes (0)" width="104" height="28" checkable="true"
                                checked="true" tooltip="Show/hide deletions" />
                        <Button id="btnFilterExcluded" text="Excluded (0)" width="110" height="28" checkable="true"
                                checked="true" tooltip="Show/hide excluded/skipped items" />
                    </StackPanel>
                    <Label id="lblStats" column="2" text="0 items  |  0 B" style="captionstrong" valign="center" />
                </Grid>
                <Grid row="1" columns="*,auto" columnspacing="12">
                    <Label id="lblStatus" column="0" text="Starting Unison engine..." style="caption"
                           color="secondary" valign="center" />
                    <ProgressBar id="progressBar" column="1" width="220" height="8" valign="center" visible="false" />
                </Grid>
            </Grid>
        </Border>
    </Grid>
</Window>
)xaml";

constexpr std::string_view kSaveConfigDialogMarkup = R"xaml(
<Window title="Save Configuration" width="440" height="220" resizable="false">
    <Grid rows="auto,auto,*,auto" columns="100,*" padding="18" rowspacing="10" columnspacing="12">
        <Label row="0" column="0" text="Name:" valign="center" />
        <TextBox id="dlgCfgName" row="0" column="1" placeholder="e.g. work-docs" />
        <Label row="1" column="0" text="Label (opt.):" valign="center" />
        <TextBox id="dlgCfgLabel" row="1" column="1" placeholder="Optional description" />
        <StackPanel row="3" column="0" columnspan="2" orientation="horizontal" halign="right" padding="0" spacing="8">
            <Button id="dlgCfgCancel" text="Cancel" width="90" height="32" cancel="true" />
            <Button id="dlgCfgSave" text="Save" width="96" height="32" default="true" enabled="false" />
        </StackPanel>
    </Grid>
</Window>
)xaml";

constexpr std::string_view kSettingsDialogMarkup = R"xaml(
<Window title="Synchronization Settings" width="440" height="280" resizable="false">
    <Grid rows="auto,auto,auto,auto,*,auto" padding="20" rowspacing="10">
        <Label row="0" text="Safety and Reconciliation" style="bodystrong" />
        <CheckBox id="chkBigDel" row="1" text="Confirm before large deletions (root emptied)" checked="true" />
        <CheckBox id="chkConfirmMerge" row="2" text="Confirm merge results before committing" checked="false" />
        <CheckBox id="chkAutoAccept" row="3" text="Auto-accept non-conflicting actions" checked="false" />
        <StackPanel row="5" orientation="horizontal" halign="right" padding="0" spacing="8">
            <Button id="dlgSetCancel" text="Cancel" width="90" height="32" cancel="true" />
            <Button id="dlgSetOk" text="Apply" width="96" height="32" default="true" />
        </StackPanel>
    </Grid>
</Window>
)xaml";

constexpr std::string_view kFilterDialogMarkup = R"xaml(
<Window title="Filter Rules (Ignore Patterns)" width="520" height="360">
    <Grid rows="auto,auto,*,auto" padding="18" rowspacing="10">
        <Label row="0" text="Exclude patterns (Unison syntax, e.g. Name *.tmp, Name node_modules, Path build)"
               style="caption" color="secondary" wrap="true" />
        <Grid row="1" columns="*,auto" columnspacing="8">
            <TextBox id="dlgNewPattern" column="0" placeholder="Name *.tmp" />
            <Button id="dlgAddPattern" column="1" text="Add Rule" width="96" height="32" />
        </Grid>
        <Border row="2" background="card" borderbrush="card" cornerradius="6" padding="4">
            <ListView id="dlgPatternList" compact="true" singleselect="true" hscroll="disabled">
                <ListViewColumn header="Active Ignore Rules" width="440" />
            </ListView>
        </Border>
        <Grid row="3" columns="auto,*,auto,auto" columnspacing="8">
            <Button id="dlgRemovePattern" column="0" text="Remove Selected" width="140" height="32" enabled="false" />
            <Button id="dlgFiltCancel" column="2" text="Cancel" width="90" height="32" cancel="true" />
            <Button id="dlgFiltOk" column="3" text="Apply" width="96" height="32" default="true" />
        </Grid>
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

// Draw a crisp directional arrow inside rect
void drawThickLine(SDL_Renderer* r, int x1, int y1, int x2, int y2, int thickness) {
    for (int d = -(thickness / 2); d <= thickness / 2; ++d) {
        if (std::abs(x2 - x1) >= std::abs(y2 - y1)) {
            velo::drawLine(r, x1, y1 + d, x2, y2 + d);
        } else {
            velo::drawLine(r, x1 + d, y1, x2 + d, y2);
        }
    }
}

void drawArrowSymbol(SDL_Renderer* r, const SDL_Rect& box, bool right, bool doubleHead, SDL_Color color, float scale) {
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(r, color.r, color.g, color.b, color.a);
    const int cy   = box.y + box.h / 2;
    const int padX = velo::scaled(5, scale);
    const int head = velo::scaled(4, scale);
    const int xL   = box.x + padX;
    const int xR   = box.x + box.w - padX;
    const int th   = std::max(1, velo::scaled(2, scale));
    if (xR <= xL + head) return;

    drawThickLine(r, xL, cy, xR, cy, th);
    if (right || doubleHead) {
        drawThickLine(r, xR - head, cy - head, xR, cy, th);
        drawThickLine(r, xR - head, cy + head, xR, cy, th);
    }
    if (!right || doubleHead) {
        drawThickLine(r, xL + head, cy - head, xL, cy, th);
        drawThickLine(r, xL + head, cy + head, xL, cy, th);
    }
}

// Crisp vertical structural separator between the 3 main panes (Left | Action | Right)
class PaneDivider : public velo::Widget {
public:
    void render(velo::RenderContext& ctx) override {
        if (bounds.w <= 0 || bounds.h <= 0) return;
        const SDL_Color& col = ctx.theme.menuBarLine;
        SDL_SetRenderDrawBlendMode(ctx.renderer, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(ctx.renderer, col.r, col.g, col.b, col.a);
        velo::fillRect(ctx.renderer, bounds);
    }

protected:
    SDL_Point measureContent(const velo::LayoutContext& ctx, SDL_Point) override {
        return {velo::scaled(2, ctx.scale), 0};
    }
};

void registerPaneDivider() {
    static bool registered = false;
    if (registered) return;
    registered = true;
    velo::UIFactory::registerElement(
        "PaneDivider", [] { return std::make_unique<PaneDivider>(); }, velo::ElementContent::None);
}

} // namespace

VeloSyncView::VeloSyncView(velo::Application& app)
    : app_(app), window_((registerPaneDivider(), app.createWindow(kMainWindowMarkup))) {
    bindWidgets();
    wireEvents();
    configureDualPanes();
}

std::shared_ptr<velo::Image> VeloSyncView::tryLoadIcon(const char* relativePath) const {
    try {
        return velo::loadIcon(relativePath);
    } catch (const std::exception&) {
        return nullptr;
    }
}

void VeloSyncView::bindWidgets() {
    btnCompare_  = window_.getById<velo::Button>("btnCompare");
    btnSettings_ = window_.getById<velo::IconButton>("btnSettings");
    btnFilter_   = window_.getById<velo::IconButton>("btnFilter");
    txtSearch_   = window_.getById<velo::TextBox>("txtSearch");
    btnSync_     = window_.getById<velo::Button>("btnSync");
    btnAbort_    = window_.getById<velo::Button>("btnAbort");

    btnCfgNew_    = window_.getById<velo::IconButton>("btnCfgNew");
    btnCfgOpen_   = window_.getById<velo::IconButton>("btnCfgOpen");
    btnCfgSave_   = window_.getById<velo::IconButton>("btnCfgSave");
    btnCfgDelete_ = window_.getById<velo::IconButton>("btnCfgDelete");
    lvConfigs_    = window_.getById<velo::ListView>("lvConfigs");
    treeOverview_ = window_.getById<velo::TreeView>("treeOverview");

    pnlPairs_ = window_.getById<velo::StackPanel>("pnlPairs");
    lvLeft_   = window_.getById<velo::ListView>("lvLeft");
    lvCenter_ = window_.getById<velo::ListView>("lvCenter");
    lvRight_  = window_.getById<velo::ListView>("lvRight");

    btnFilterLtoR_     = window_.getById<velo::Button>("btnFilterLtoR");
    btnFilterRtoL_     = window_.getById<velo::Button>("btnFilterRtoL");
    btnFilterConflict_ = window_.getById<velo::Button>("btnFilterConflict");
    btnFilterDelete_   = window_.getById<velo::Button>("btnFilterDelete");
    btnFilterExcluded_ = window_.getById<velo::Button>("btnFilterExcluded");
    lblStats_          = window_.getById<velo::Label>("lblStats");
    lblStatus_         = window_.getById<velo::Label>("lblStatus");
    progressBar_       = window_.getById<velo::ProgressBar>("progressBar");

    mnuNewCfg_     = window_.getById<velo::MenuItem>("mnuNewCfg");
    mnuSaveCfg_    = window_.getById<velo::MenuItem>("mnuSaveCfg");
    mnuSaveCfgAs_  = window_.getById<velo::MenuItem>("mnuSaveCfgAs");
    mnuDelCfg_     = window_.getById<velo::MenuItem>("mnuDelCfg");
    mnuExit_       = window_.getById<velo::MenuItem>("mnuExit");
    mnuCompare_    = window_.getById<velo::MenuItem>("mnuCompare");
    mnuSync_       = window_.getById<velo::MenuItem>("mnuSync");
    mnuAbort_      = window_.getById<velo::MenuItem>("mnuAbort");
    mnuLtoR_       = window_.getById<velo::MenuItem>("mnuLtoR");
    mnuRtoL_       = window_.getById<velo::MenuItem>("mnuRtoL");
    mnuMerge_      = window_.getById<velo::MenuItem>("mnuMerge");
    mnuSkip_       = window_.getById<velo::MenuItem>("mnuSkip");
    mnuRevert_     = window_.getById<velo::MenuItem>("mnuRevert");
    mnuDiff_       = window_.getById<velo::MenuItem>("mnuDiff");
    mnuIgnorePath_ = window_.getById<velo::MenuItem>("mnuIgnorePath");
    mnuSettings_   = window_.getById<velo::MenuItem>("mnuSettings");
    mnuFilters_    = window_.getById<velo::MenuItem>("mnuFilters");
    mnuThemeSys_   = window_.getById<velo::MenuItem>("mnuThemeSys");
    mnuThemeLight_ = window_.getById<velo::MenuItem>("mnuThemeLight");
    mnuThemeDark_  = window_.getById<velo::MenuItem>("mnuThemeDark");

    // Attach SVG icons gracefully (works even in headless tests run from arbitrary working directories)
    if (btnCompare_) {
        btnCompare_->setIcon(tryLoadIcon("icons/compare.svg"));
        btnCompare_->setIconSize(18);
        btnCompare_->setMonochromeIcon(true);
    }
    if (btnSync_) {
        btnSync_->setIcon(tryLoadIcon("icons/sync.svg"));
        btnSync_->setIconSize(18);
        btnSync_->setMonochromeIcon(true);
    }
    if (btnAbort_) {
        btnAbort_->setIcon(tryLoadIcon("icons/stop.svg"));
        btnAbort_->setIconSize(14);
        btnAbort_->setMonochromeIcon(true);
    }
    if (btnSettings_) btnSettings_->setIcon(tryLoadIcon("icons/settings.svg"));
    if (btnFilter_) btnFilter_->setIcon(tryLoadIcon("icons/filter.svg"));
    if (btnCfgNew_) btnCfgNew_->setIcon(tryLoadIcon("icons/new.svg"));
    if (btnCfgOpen_) btnCfgOpen_->setIcon(tryLoadIcon("icons/open.svg"));
    if (btnCfgSave_) btnCfgSave_->setIcon(tryLoadIcon("icons/save.svg"));
    if (btnCfgDelete_) btnCfgDelete_->setIcon(tryLoadIcon("icons/delete.svg"));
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
    auto confirmDeleteConfig = [this]() {
        velo::showMessageBox(window_, "Delete Configuration",
                             "Delete the selected configuration file from your Unison directory?",
                             {"Cancel", "Delete"}, [this](int choice) {
                                 if (choice == 1 && onDeleteConfig) onDeleteConfig();
                             });
    };

    // Top toolbar
    if (btnCompare_) btnCompare_->onClick = [this]() { if (onCompare) onCompare(); };
    if (mnuCompare_) mnuCompare_->onClick = [this]() { if (onCompare) onCompare(); };
    if (btnSync_) btnSync_->onClick = [this]() { if (onSync) onSync(); };
    if (mnuSync_) mnuSync_->onClick = [this]() { if (onSync) onSync(); };
    if (btnAbort_) btnAbort_->onClick = [this]() { if (onAbort) onAbort(); };
    if (mnuAbort_) mnuAbort_->onClick = [this]() { if (onAbort) onAbort(); };
    if (btnSettings_) btnSettings_->onClick = [this]() { openSettingsDialog(); };
    if (mnuSettings_) mnuSettings_->onClick = [this]() { openSettingsDialog(); };
    if (btnFilter_) btnFilter_->onClick = [this]() { openFilterDialog(); };
    if (mnuFilters_) mnuFilters_->onClick = [this]() { openFilterDialog(); };

    // Configuration panel & File menu
    if (btnCfgNew_) btnCfgNew_->onClick = [this]() { if (onNewConfig) onNewConfig(); };
    if (mnuNewCfg_) mnuNewCfg_->onClick = [this]() { if (onNewConfig) onNewConfig(); };
    if (btnCfgOpen_) btnCfgOpen_->onClick = [this]() { if (onRefreshConfigs) onRefreshConfigs(); };
    if (btnCfgSave_) btnCfgSave_->onClick = [this]() { if (onSaveConfig) onSaveConfig(); };
    if (mnuSaveCfg_) mnuSaveCfg_->onClick = [this]() { if (onSaveConfig) onSaveConfig(); };
    if (mnuSaveCfgAs_) mnuSaveCfgAs_->onClick = [this]() { showSaveConfigDialog(activeConfig_, ""); };
    if (btnCfgDelete_) btnCfgDelete_->onClick = confirmDeleteConfig;
    if (mnuDelCfg_) mnuDelCfg_->onClick = confirmDeleteConfig;
    if (mnuExit_) mnuExit_->onClick = [this]() { window_.close(); };

    // Action menu
    if (mnuLtoR_) mnuLtoR_->onClick = [fireDir]() { fireDir("left_to_right"); };
    if (mnuRtoL_) mnuRtoL_->onClick = [fireDir]() { fireDir("right_to_left"); };
    if (mnuMerge_) mnuMerge_->onClick = [fireDir]() { fireDir("merge"); };
    if (mnuSkip_) mnuSkip_->onClick = [fireDir]() { fireDir("skip"); };
    if (mnuRevert_) mnuRevert_->onClick = [fireDir]() { fireDir("revert"); };
    if (mnuDiff_) mnuDiff_->onClick = fireDiff;
    if (mnuIgnorePath_) mnuIgnorePath_->onClick = [fireIgnore]() { fireIgnore("path"); };

    // Theme menu
    if (mnuThemeSys_) mnuThemeSys_->onClick = [this]() { app_.followSystemTheme(); };
    if (mnuThemeLight_) mnuThemeLight_->onClick = [this]() { app_.setTheme(velo::Theme::light()); };
    if (mnuThemeDark_) mnuThemeDark_->onClick = [this]() { app_.setTheme(velo::Theme::dark()); };

    // Saved jobs list
    if (lvConfigs_) {
        lvConfigs_->cellText = [this](size_t row, int) -> std::string_view {
            if (row >= configs_.size()) return {};
            return configs_[row].name;
        };
        lvConfigs_->rowToolTip = [this](size_t row) -> std::string_view {
            if (row >= configs_.size()) return {};
            return configs_[row].label;
        };
        lvConfigs_->onSelectionChanged = [this]() {
            if (updatingConfigs_ || !onSelectConfig) return;
            const auto& ranges = lvConfigs_->selectedRanges();
            if (!ranges.empty() && ranges.front().first < configs_.size()) {
                onSelectConfig(configs_[ranges.front().first].name, false);
            }
        };
        lvConfigs_->onItemInvoked = [this](size_t row) {
            if (row < configs_.size() && onSelectConfig) {
                onSelectConfig(configs_[row].name, true);
            }
        };
    }

    // Overview folder tree
    if (treeOverview_) {
        treeOverview_->onSelectionChanged = [this]() {
            if (updatingOverview_ || !onOverviewFolderSelected) return;
            auto* sel = treeOverview_->selectedItem();
            if (!sel) return;
            auto it = overviewKeys_.find(sel);
            if (it != overviewKeys_.end()) onOverviewFolderSelected(it->second);
        };
    }

    // Search + bottom view filter toggle buttons
    auto emitFilters = [this]() {
        if (updatingFilters_ || !onFiltersChanged) return;
        ViewFilterState next = filters_;
        if (txtSearch_) next.searchText = txtSearch_->getText();
        if (btnFilterLtoR_) next.showLeftToRight = btnFilterLtoR_->isChecked();
        if (btnFilterRtoL_) next.showRightToLeft = btnFilterRtoL_->isChecked();
        if (btnFilterConflict_) next.showConflicts = btnFilterConflict_->isChecked();
        if (btnFilterDelete_) next.showDeletes = btnFilterDelete_->isChecked();
        if (btnFilterExcluded_) next.showExcluded = btnFilterExcluded_->isChecked();
        onFiltersChanged(next);
    };
    if (txtSearch_) txtSearch_->onTextChanged = emitFilters;
    if (btnFilterLtoR_) btnFilterLtoR_->onClick = emitFilters;
    if (btnFilterRtoL_) btnFilterRtoL_->onClick = emitFilters;
    if (btnFilterConflict_) btnFilterConflict_->onClick = emitFilters;
    if (btnFilterDelete_) btnFilterDelete_->onClick = emitFilters;
    if (btnFilterExcluded_) btnFilterExcluded_->onClick = emitFilters;

    // Drag-and-drop folders from OS Explorer onto path fields or left/right panes
    window_.onFileDropped = [this](const std::string& path, SDL_Point at) { handleFileDrop(path, at); };
}

void VeloSyncView::configureDualPanes() {
    auto attachContextMenu = [this](velo::ListView* lv) {
        if (!lv) return;
        auto menu = std::make_unique<velo::ContextMenu>();
        auto add  = [&](const char* hdr, std::function<void()> fn) {
            auto item     = std::make_unique<velo::MenuItem>(hdr);
            item->onClick = std::move(fn);
            menu->addItem(std::move(item));
        };
        auto fireDir = [this](const char* dir) {
            auto sel = selectedVisibleRows();
            if (!sel.empty() && onSetDirection) onSetDirection(sel, dir);
        };
        add("Copy _Left to Right", [fireDir]() { fireDir("left_to_right"); });
        add("Copy _Right to Left", [fireDir]() { fireDir("right_to_left"); });
        add("_Merge", [fireDir]() { fireDir("merge"); });
        add("_Exclude / Skip", [fireDir]() { fireDir("skip"); });
        add("Re_vert to Default", [fireDir]() { fireDir("revert"); });
        menu->addItem(velo::MenuItem::separator());
        add("Show _Diff...", [this]() {
            if (auto r = primarySelectedRow(); r && onDiffItem) onDiffItem(*r);
        });
        menu->addItem(velo::MenuItem::separator());
        add("Ignore this _path", [this]() {
            if (auto r = primarySelectedRow(); r && onIgnoreItem) onIgnoreItem(*r, "path");
        });
        add("Ignore files with this _name", [this]() {
            if (auto r = primarySelectedRow(); r && onIgnoreItem) onIgnoreItem(*r, "name");
        });
        add("Ignore files with this _extension", [this]() {
            if (auto r = primarySelectedRow(); r && onIgnoreItem) onIgnoreItem(*r, "ext");
        });
        lv->setContextMenu(std::move(menu));
    };

    attachContextMenu(lvLeft_);
    attachContextMenu(lvCenter_);
    attachContextMenu(lvRight_);

    // Left spreadsheet pane
    if (lvLeft_) {
        lvLeft_->cellText = [this](size_t row, int col) -> std::string_view {
            if (row >= rows_.size() || !rows_[row].leftExists) return {};
            const auto& r = rows_[row];
            switch (col) {
            case 0: return r.leftRelDir;
            case 1: return r.leftName;
            case 2: return r.leftSize;
            case 3: return r.leftDate;
            default: return {};
            }
        };
        lvLeft_->cellStyle = [this](size_t row, int) {
            velo::ListView::CellStyle st;
            if (row < rows_.size()) {
                const auto& r = rows_[row];
                st.dimmed     = r.dimmed || !r.leftExists;
                if (r.leftExists && r.leftTint != RowVisualKind::Normal) {
                    st.background = tintForKind(r.leftTint);
                }
            }
            return st;
        };
        lvLeft_->rowToolTip = [this](size_t row) -> std::string_view {
            return row < rows_.size() ? std::string_view(rows_[row].tooltip) : std::string_view{};
        };
        lvLeft_->onScrolled         = [this]() { syncScrollFrom(lvLeft_); };
        lvLeft_->onSelectionChanged = [this]() { syncSelectionFrom(lvLeft_); };
        lvLeft_->onHeaderClicked    = [this](int col) { if (onHeaderClicked) onHeaderClicked(0, col); };
        lvLeft_->onItemInvoked      = [this](size_t row) { if (onDiffItem) onDiffItem(row); };
    }

    // Center interactive Checkbox + Colored Directional Arrow pane
    if (lvCenter_) {
        lvCenter_->cellRender = [this](const velo::ListView::CellDraw& draw) {
            return renderCenterActionCell(draw);
        };
        lvCenter_->rowToolTip = [this](size_t row) -> std::string_view {
            return row < rows_.size() ? std::string_view(rows_[row].tooltip) : std::string_view{};
        };
        lvCenter_->onItemPressed = [this](const velo::ListView::ItemPress& press) {
            if (press.row >= rows_.size()) return false;
            SDL_Rect cell = lvCenter_->cellRect(press.row, 0);
            int splitX    = cell.x + (cell.w * 36) / 100;
            if (press.at.x < splitX) {
                if (onToggleItemCheck) onToggleItemCheck(press.row);
            } else {
                if (onCycleItemDirection) onCycleItemDirection(press.row);
            }
            return true;
        };
        lvCenter_->onScrolled         = [this]() { syncScrollFrom(lvCenter_); };
        lvCenter_->onSelectionChanged = [this]() { syncSelectionFrom(lvCenter_); };
        lvCenter_->onHeaderClicked    = [this](int col) { if (onHeaderClicked) onHeaderClicked(1, col); };
    }

    // Right spreadsheet pane (owns single shared vertical scrollbar)
    if (lvRight_) {
        lvRight_->cellText = [this](size_t row, int col) -> std::string_view {
            if (row >= rows_.size() || !rows_[row].rightExists) return {};
            const auto& r = rows_[row];
            switch (col) {
            case 0: return r.rightRelDir;
            case 1: return r.rightName;
            case 2: return r.rightSize;
            case 3: return r.rightDate;
            default: return {};
            }
        };
        lvRight_->cellStyle = [this](size_t row, int) {
            velo::ListView::CellStyle st;
            if (row < rows_.size()) {
                const auto& r = rows_[row];
                st.dimmed     = r.dimmed || !r.rightExists;
                if (r.rightExists && r.rightTint != RowVisualKind::Normal) {
                    st.background = tintForKind(r.rightTint);
                }
            }
            return st;
        };
        lvRight_->rowToolTip = [this](size_t row) -> std::string_view {
            return row < rows_.size() ? std::string_view(rows_[row].tooltip) : std::string_view{};
        };
        lvRight_->onScrolled         = [this]() { syncScrollFrom(lvRight_); };
        lvRight_->onSelectionChanged = [this]() { syncSelectionFrom(lvRight_); };
        lvRight_->onHeaderClicked    = [this](int col) { if (onHeaderClicked) onHeaderClicked(2, col); };
        lvRight_->onItemInvoked      = [this](size_t row) { if (onDiffItem) onDiffItem(row); };
    }
}

void VeloSyncView::syncScrollFrom(velo::ListView* source) {
    if (syncingScroll_ || !source) return;
    syncingScroll_ = true;
    const int y    = source->offset().y;
    for (velo::ListView* lv : {lvLeft_, lvCenter_, lvRight_}) {
        if (lv && lv != source && lv->offset().y != y) {
            lv->scrollTo(lv->offset().x, y, velo::ScrollViewer::Scroll::Jump);
        }
    }
    syncingScroll_ = false;
}

void VeloSyncView::syncSelectionFrom(velo::ListView* source) {
    if (syncingSelection_ || !source) return;
    syncingSelection_  = true;
    const auto& ranges = source->selectedRanges();
    for (velo::ListView* lv : {lvLeft_, lvCenter_, lvRight_}) {
        if (lv && lv != source) {
            lv->setSelection(ranges);
            lv->setFocusedRow(source->focusedRow());
        }
    }
    syncingSelection_ = false;
    if (onSelectionChanged) onSelectionChanged(selectedVisibleRows());
}

bool VeloSyncView::renderCenterActionCell(const velo::ListView::CellDraw& draw) const {
    if (draw.row >= rows_.size()) return false;
    const DualPaneRow& r   = rows_[draw.row];
    SDL_Renderer* renderer = draw.ctx.renderer;
    const auto& theme      = draw.ctx.theme;
    const float sc         = draw.ctx.scale;
    const bool dark        = theme.isDark;
    const int cy           = draw.rect.y + draw.rect.h / 2;

    // 1. Left third: interactive Checkbox
    const int cbSize = velo::scaled(13, sc);
    const SDL_Rect cb{draw.rect.x + velo::scaled(8, sc), cy - cbSize / 2, cbSize, cbSize};
    if (r.checkable) {
        const int cbRad = velo::scaled(3, sc);
        if (r.checked) {
            SDL_Color fill = draw.enabled ? theme.accentNormal : theme.accentDisabled;
            velo::fillRoundedRect(renderer, cb, cbRad, fill);
            const int pad = velo::scaled(2, sc);
            velo::drawGlyph(renderer, velo::Glyph::CheckMark,
                            {cb.x + pad, cb.y + pad, cb.w - pad * 2, cb.h - pad * 2}, theme.accentText);
        } else {
            velo::fillRoundedRectWithBorder(renderer, cb, cbRad, theme.inputBg, theme.toggleBorder,
                                            std::max(1, velo::scaled(1, sc)));
        }
    }

    // 2. Right two-thirds: colored directional arrow pill
    const int pillX = cb.x + cb.w + velo::scaled(8, sc);
    const int pillW = std::max(velo::scaled(24, sc), (draw.rect.x + draw.rect.w - velo::scaled(6, sc)) - pillX);
    const int pillH = std::max(velo::scaled(14, sc), draw.rect.h - velo::scaled(4, sc));
    const SDL_Rect pill{pillX, cy - pillH / 2, pillW, pillH};
    const int pillRad = velo::scaled(3, sc);

    SDL_Color fg = theme.textSecondary;
    SDL_Color bg = {0, 0, 0, 0};
    switch (r.action) {
    case SyncActionIcon::CopyRight:
    case SyncActionIcon::UpdateRight:
        fg = dark ? SDL_Color{108, 203, 95, 255} : SDL_Color{16, 124, 16, 255};
        bg = dark ? SDL_Color{108, 203, 95, 36} : SDL_Color{16, 124, 16, 28};
        break;
    case SyncActionIcon::CopyLeft:
    case SyncActionIcon::UpdateLeft:
        fg = dark ? SDL_Color{96, 205, 255, 255} : SDL_Color{0, 95, 184, 255};
        bg = dark ? SDL_Color{96, 205, 255, 36} : SDL_Color{0, 95, 184, 28};
        break;
    case SyncActionIcon::DeleteRight:
    case SyncActionIcon::DeleteLeft:
    case SyncActionIcon::Error:
        fg = dark ? SDL_Color{255, 120, 130, 255} : SDL_Color{196, 43, 28, 255};
        bg = dark ? SDL_Color{255, 120, 130, 38} : SDL_Color{196, 43, 28, 28};
        break;
    case SyncActionIcon::Merge:
        fg = dark ? SDL_Color{76, 194, 176, 255} : SDL_Color{0, 130, 114, 255};
        bg = dark ? SDL_Color{76, 194, 176, 36} : SDL_Color{0, 130, 114, 28};
        break;
    case SyncActionIcon::Conflict:
        fg = dark ? SDL_Color{252, 210, 40, 255} : SDL_Color{184, 96, 0, 255};
        bg = dark ? SDL_Color{252, 210, 40, 38} : SDL_Color{184, 96, 0, 32};
        break;
    case SyncActionIcon::Excluded:
    case SyncActionIcon::None:
    default:
        fg = theme.textDisabled;
        bg = {0, 0, 0, 0};
        break;
    }

    if (r.dimmed) {
        fg.a = 120;
        bg.a = static_cast<Uint8>(bg.a / 2);
    }
    if (bg.a > 0) velo::fillRoundedRect(renderer, pill, pillRad, bg);

    switch (r.action) {
    case SyncActionIcon::CopyRight:
    case SyncActionIcon::UpdateRight:
        drawArrowSymbol(renderer, pill, true, false, fg, sc);
        break;
    case SyncActionIcon::CopyLeft:
    case SyncActionIcon::UpdateLeft:
        drawArrowSymbol(renderer, pill, false, false, fg, sc);
        break;
    case SyncActionIcon::DeleteRight: {
        SDL_Rect xBox{pill.x + velo::scaled(4, sc), cy - velo::scaled(4, sc), velo::scaled(8, sc), velo::scaled(8, sc)};
        velo::drawGlyph(renderer, velo::Glyph::Cross, xBox, fg);
        SDL_Rect arrBox{pill.x + velo::scaled(13, sc), pill.y, pill.w - velo::scaled(13, sc), pill.h};
        drawArrowSymbol(renderer, arrBox, true, false, fg, sc);
        break;
    }
    case SyncActionIcon::DeleteLeft: {
        SDL_Rect arrBox{pill.x, pill.y, pill.w - velo::scaled(13, sc), pill.h};
        drawArrowSymbol(renderer, arrBox, false, false, fg, sc);
        SDL_Rect xBox{pill.x + pill.w - velo::scaled(12, sc), cy - velo::scaled(4, sc), velo::scaled(8, sc),
                      velo::scaled(8, sc)};
        velo::drawGlyph(renderer, velo::Glyph::Cross, xBox, fg);
        break;
    }
    case SyncActionIcon::Merge:
        drawArrowSymbol(renderer, pill, true, true, fg, sc);
        break;
    case SyncActionIcon::Conflict:
    case SyncActionIcon::Error: {
        // Draw crisp centered '!' or '?' indicator bar + dot
        SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(renderer, fg.r, fg.g, fg.b, fg.a);
        const int cx = pill.x + pill.w / 2;
        const int w  = std::max(2, velo::scaled(2, sc));
        velo::fillRect(renderer, {cx - w / 2, pill.y + velo::scaled(2, sc), w, velo::scaled(6, sc)});
        velo::fillRect(renderer, {cx - w / 2, pill.y + velo::scaled(10, sc), w, std::max(2, velo::scaled(2, sc))});
        break;
    }
    case SyncActionIcon::Excluded:
    case SyncActionIcon::None:
    default: {
        SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(renderer, fg.r, fg.g, fg.b, fg.a);
        const int pad = velo::scaled(10, sc);
        const int off = velo::scaled(2, sc);
        if (pill.w > pad * 2) {
            velo::drawLine(renderer, pill.x + pad, cy - off, pill.x + pill.w - pad, cy - off);
            velo::drawLine(renderer, pill.x + pad, cy + off, pill.x + pill.w - pad, cy + off);
        }
        break;
    }
    }
    return true;
}

SDL_Color VeloSyncView::tintForKind(RowVisualKind kind) const {
    const bool dark = window_.theme().isDark;
    switch (kind) {
    case RowVisualKind::LeftToRight:
        return dark ? SDL_Color{108, 203, 95, 22} : SDL_Color{16, 124, 16, 18};
    case RowVisualKind::RightToLeft:
        return dark ? SDL_Color{96, 205, 255, 22} : SDL_Color{0, 95, 184, 18};
    case RowVisualKind::Delete:
    case RowVisualKind::Error:
        return dark ? SDL_Color{255, 120, 130, 26} : SDL_Color{196, 43, 28, 20};
    case RowVisualKind::Conflict:
        return dark ? SDL_Color{252, 210, 40, 26} : SDL_Color{184, 96, 0, 22};
    case RowVisualKind::Merge:
        return dark ? SDL_Color{76, 194, 176, 24} : SDL_Color{0, 130, 114, 18};
    default:
        return {0, 0, 0, 0};
    }
}

void VeloSyncView::rebuildFolderPairWidgets() {
    if (!pnlPairs_) return;
    updatingPairs_ = true;
    for (const auto& pw : pairWidgets_) {
        if (pw.rowContainer) pnlPairs_->removeChild(*pw.rowContainer);
    }
    pairWidgets_.clear();

    auto plusIcon   = tryLoadIcon("icons/plus.svg");
    auto minusIcon  = tryLoadIcon("icons/minus.svg");
    auto folderIcon = tryLoadIcon("icons/folder.svg");

    for (size_t i = 0; i < pairs_.size(); ++i) {
        auto rowGrid = std::make_unique<velo::Grid>();
        rowGrid->setColumns({
            velo::GridLength::autoSize(),
            velo::GridLength::star(1),
            velo::GridLength::autoSize(),
            velo::GridLength::pixels(18),
            velo::GridLength::star(1),
            velo::GridLength::autoSize(),
        });
        rowGrid->setRows({velo::GridLength::autoSize()});
        rowGrid->setColumnSpacing(6);

        PairRowWidgets pw;
        pw.rowContainer = rowGrid.get();

        // Col 0: '+' on first row to add a pair, '-' on extra rows to remove
        auto btnPair = std::make_unique<velo::IconButton>(i == 0 ? plusIcon : minusIcon);
        btnPair->setIconSize(14);
        btnPair->setMonochrome(true);
        btnPair->setVAlign(velo::Align::Center);
        btnPair->setCell({0, 0, 1, 1});
        btnPair->setEnabled(!busy_);
        if (i == 0) {
            btnPair->id = "btnAddPair";
            btnPair->setToolTip("Add another folder pair");
            // Defer via app_.post() so rebuildFolderPairWidgets() never destroys
            // this button while its handleEvent() / click() is still on the stack.
            btnPair->onClick = [this]() {
                app_.post([this]() {
                    if (onAddFolderPair) onAddFolderPair();
                });
            };
        } else {
            btnPair->setToolTip("Remove this folder pair");
            btnPair->onClick = [this, i]() {
                app_.post([this, i]() {
                    if (onRemoveFolderPair) onRemoveFolderPair(i);
                });
            };
        }
        pw.btnPair = btnPair.get();
        rowGrid->addChild(std::move(btnPair));

        // Col 1: Left path field
        auto txtLeft = std::make_unique<velo::TextBox>(pairs_[i].left);
        txtLeft->setPlaceholder("Drag & drop or enter Left folder...");
        txtLeft->setCell({0, 1, 1, 1});
        txtLeft->setEnabled(!busy_);
        if (i == 0) txtLeft->id = "txtLeft0";
        velo::TextBox* rawLeft = txtLeft.get();
        txtLeft->onTextChanged = [this, i, rawLeft]() {
            if (updatingPairs_) return;
            if (i < pairs_.size()) pairs_[i].left = rawLeft->getText();
            if (onFolderPathChanged) onFolderPathChanged(i, false, rawLeft->getText());
        };
        pw.txtLeft = rawLeft;
        rowGrid->addChild(std::move(txtLeft));

        // Col 2: Browse Left
        auto btnBrowseL = std::make_unique<velo::Button>("Browse", 90, 32);
        btnBrowseL->setIcon(folderIcon);
        btnBrowseL->setIconSize(14);
        btnBrowseL->setMonochromeIcon(true);
        btnBrowseL->setCell({0, 2, 1, 1});
        btnBrowseL->setEnabled(!busy_);
        btnBrowseL->setToolTip("Choose Left folder");
        btnBrowseL->onClick = [this, i, rawLeft]() {
            std::string cur = rawLeft->getText();
            velo::openFolderDialog(window_, [this, i](std::optional<std::string> chosen) {
                if (!chosen || i >= pairWidgets_.size()) return;
                pairWidgets_[i].txtLeft->setText(*chosen);
                if (i < pairs_.size()) pairs_[i].left = *chosen;
                if (onFolderPathChanged) onFolderPathChanged(i, false, *chosen);
            }, cur);
        };
        pw.btnBrowseL = btnBrowseL.get();
        rowGrid->addChild(std::move(btnBrowseL));

        // Col 3: Separator indicator
        auto sep = std::make_unique<velo::Label>("<->", velo::Label::Tone::Secondary);
        sep->setTextStyle(velo::TextStyle::Caption);
        sep->setHAlign(velo::Align::Center);
        sep->setVAlign(velo::Align::Center);
        sep->setCell({0, 3, 1, 1});
        rowGrid->addChild(std::move(sep));

        // Col 4: Right path field
        auto txtRight = std::make_unique<velo::TextBox>(pairs_[i].right);
        txtRight->setPlaceholder("Drag & drop or enter Right folder...");
        txtRight->setCell({0, 4, 1, 1});
        txtRight->setEnabled(!busy_);
        if (i == 0) txtRight->id = "txtRight0";
        velo::TextBox* rawRight = txtRight.get();
        txtRight->onTextChanged = [this, i, rawRight]() {
            if (updatingPairs_) return;
            if (i < pairs_.size()) pairs_[i].right = rawRight->getText();
            if (onFolderPathChanged) onFolderPathChanged(i, true, rawRight->getText());
        };
        pw.txtRight = rawRight;
        rowGrid->addChild(std::move(txtRight));

        // Col 5: Browse Right
        auto btnBrowseR = std::make_unique<velo::Button>("Browse", 90, 32);
        btnBrowseR->setIcon(folderIcon);
        btnBrowseR->setIconSize(14);
        btnBrowseR->setMonochromeIcon(true);
        btnBrowseR->setCell({0, 5, 1, 1});
        btnBrowseR->setEnabled(!busy_);
        btnBrowseR->setToolTip("Choose Right folder");
        btnBrowseR->onClick = [this, i, rawRight]() {
            std::string cur = rawRight->getText();
            velo::openFolderDialog(window_, [this, i](std::optional<std::string> chosen) {
                if (!chosen || i >= pairWidgets_.size()) return;
                pairWidgets_[i].txtRight->setText(*chosen);
                if (i < pairs_.size()) pairs_[i].right = *chosen;
                if (onFolderPathChanged) onFolderPathChanged(i, true, *chosen);
            }, cur);
        };
        pw.btnBrowseR = btnBrowseR.get();
        rowGrid->addChild(std::move(btnBrowseR));

        pairWidgets_.push_back(pw);
        pnlPairs_->addChild(std::move(rowGrid));
    }

    updatingPairs_ = false;
}

void VeloSyncView::handleFileDrop(const std::string& path, SDL_Point at) {
    if (busy_ || pairWidgets_.empty()) return;
    // 1. Direct hit on any Left or Right path TextBox
    for (size_t i = 0; i < pairWidgets_.size(); ++i) {
        if (pairWidgets_[i].txtLeft && velo::contains(pairWidgets_[i].txtLeft->bounds, at.x, at.y)) {
            pairWidgets_[i].txtLeft->setText(path);
            if (i < pairs_.size()) pairs_[i].left = path;
            if (onFolderPathChanged) onFolderPathChanged(i, false, path);
            return;
        }
        if (pairWidgets_[i].txtRight && velo::contains(pairWidgets_[i].txtRight->bounds, at.x, at.y)) {
            pairWidgets_[i].txtRight->setText(path);
            if (i < pairs_.size()) pairs_[i].right = path;
            if (onFolderPathChanged) onFolderPathChanged(i, true, path);
            return;
        }
    }
    // 2. Drop onto left or right file pane updates Pair 0's corresponding side
    if (lvLeft_ && velo::contains(lvLeft_->bounds, at.x, at.y)) {
        pairWidgets_[0].txtLeft->setText(path);
        pairs_[0].left = path;
        if (onFolderPathChanged) onFolderPathChanged(0, false, path);
    } else if (lvRight_ && velo::contains(lvRight_->bounds, at.x, at.y)) {
        pairWidgets_[0].txtRight->setText(path);
        pairs_[0].right = path;
        if (onFolderPathChanged) onFolderPathChanged(0, true, path);
    }
}

std::vector<size_t> VeloSyncView::selectedVisibleRows() const {
    std::vector<size_t> out;
    if (!lvLeft_) return out;
    for (const auto& range : lvLeft_->selectedRanges()) {
        for (size_t r = range.first; r <= range.last && r < rows_.size(); ++r) out.push_back(r);
    }
    return out;
}

std::optional<size_t> VeloSyncView::primarySelectedRow() const {
    for (velo::ListView* lv : {lvLeft_, lvCenter_, lvRight_}) {
        if (lv) {
            if (auto ctx = lv->contextRow(); ctx && *ctx < rows_.size()) return ctx;
        }
    }
    auto sel = selectedVisibleRows();
    if (!sel.empty()) return sel.front();
    return std::nullopt;
}

void VeloSyncView::setWindowTitle(const std::string& title) { window_.setTitle(title); }

void VeloSyncView::setConfigurations(const std::vector<ProfileInfo>& configs, const std::string& activeName) {
    configs_      = configs;
    activeConfig_ = activeName;
    if (!lvConfigs_) return;
    updatingConfigs_ = true;
    lvConfigs_->setItemCount(configs_.size());
    lvConfigs_->clearSelection();
    for (size_t i = 0; i < configs_.size(); ++i) {
        if (!activeName.empty() && configs_[i].name == activeName) {
            lvConfigs_->selectRow(i);
            break;
        }
    }
    updatingConfigs_ = false;
}

void VeloSyncView::setFolderPairs(const std::vector<FolderPair>& pairs) {
    pairs_ = pairs.empty() ? std::vector<FolderPair>{{"", ""}} : pairs;
    rebuildFolderPairWidgets();
}

void VeloSyncView::setSettings(const SyncSettings& settings) { settings_ = settings; }

void VeloSyncView::populateOverviewChildren(velo::TreeViewItem& parent, const OverviewNode& node,
                                            const std::string& selectedKey, velo::TreeViewItem*& outSelected) {
    for (const auto& child : node.children) {
        velo::TreeViewItem& item = parent.addItem(child.label);
        item.setExpanded(true);
        overviewKeys_[&item] = child.key;
        if (child.key == selectedKey) outSelected = &item;
        populateOverviewChildren(item, child, selectedKey, outSelected);
    }
}

void VeloSyncView::setOverviewTree(const OverviewNode& root, const std::string& selectedKey) {
    if (!treeOverview_) return;
    updatingOverview_ = true;
    overviewKeys_.clear();
    treeOverview_->clearItems();
    velo::TreeViewItem& rootItem = treeOverview_->addItem(root.label);
    rootItem.setBold(true);
    rootItem.setExpanded(true);
    overviewKeys_[&rootItem]    = root.key;
    velo::TreeViewItem* toSelect = (root.key == selectedKey) ? &rootItem : nullptr;
    populateOverviewChildren(rootItem, root, selectedKey, toSelect);
    if (toSelect) treeOverview_->setSelectedItem(toSelect);
    updatingOverview_ = false;
}

void VeloSyncView::setRows(std::vector<DualPaneRow> rows) {
    rows_ = std::move(rows);
    syncingSelection_ = true;
    if (lvLeft_) lvLeft_->setItemCount(rows_.size());
    if (lvCenter_) lvCenter_->setItemCount(rows_.size());
    if (lvRight_) lvRight_->setItemCount(rows_.size());
    syncingSelection_ = false;
}

void VeloSyncView::updateRow(size_t visibleIndex, DualPaneRow row) {
    if (visibleIndex >= rows_.size()) return;
    rows_[visibleIndex] = std::move(row);
    if (lvLeft_) lvLeft_->refreshRow(visibleIndex);
    if (lvCenter_) lvCenter_->refreshRow(visibleIndex);
    if (lvRight_) lvRight_->refreshRow(visibleIndex);
}

void VeloSyncView::setSortIndicator(int pane, int column, bool ascending) {
    if (lvLeft_) lvLeft_->setSortIndicator(pane == 0 ? column : -1, ascending);
    if (lvCenter_) lvCenter_->setSortIndicator(pane == 1 ? column : -1, ascending);
    if (lvRight_) lvRight_->setSortIndicator(pane == 2 ? column : -1, ascending);
}

void VeloSyncView::setViewFilters(const ViewFilterState& filters, const ViewStats& stats) {
    filters_         = filters;
    updatingFilters_ = true;
    if (btnFilterLtoR_) {
        btnFilterLtoR_->setChecked(filters.showLeftToRight);
        btnFilterLtoR_->setText("Left -> Right (" + std::to_string(stats.countLeftToRight) + ")");
    }
    if (btnFilterRtoL_) {
        btnFilterRtoL_->setChecked(filters.showRightToLeft);
        btnFilterRtoL_->setText("Right -> Left (" + std::to_string(stats.countRightToLeft) + ")");
    }
    if (btnFilterConflict_) {
        btnFilterConflict_->setChecked(filters.showConflicts);
        btnFilterConflict_->setText("Conflicts (" + std::to_string(stats.countConflicts) + ")");
    }
    if (btnFilterDelete_) {
        btnFilterDelete_->setChecked(filters.showDeletes);
        btnFilterDelete_->setText("Deletes (" + std::to_string(stats.countDeletes) + ")");
    }
    if (btnFilterExcluded_) {
        btnFilterExcluded_->setChecked(filters.showExcluded);
        btnFilterExcluded_->setText("Excluded (" + std::to_string(stats.countExcluded) + ")");
    }
    if (lblStats_) {
        std::ostringstream oss;
        oss << stats.activeItems << " / " << stats.totalItems << " items  |  Transfer: "
            << formatBytes(stats.totalBytes);
        lblStats_->setText(oss.str());
    }
    updatingFilters_ = false;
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
    busy_      = caps.busy;
    auto setEn = [](velo::Widget* w, bool en) {
        if (w) w->setEnabled(en);
    };
    setEn(btnCompare_, caps.canCompare);
    setEn(mnuCompare_, caps.canCompare);
    setEn(btnSync_, caps.canSync);
    setEn(mnuSync_, caps.canSync);
    setEn(btnAbort_, caps.canAbort);
    setEn(mnuAbort_, caps.canAbort);

    setEn(btnSettings_, !caps.busy);
    setEn(btnFilter_, !caps.busy);
    setEn(mnuSettings_, !caps.busy);
    setEn(mnuFilters_, !caps.busy);

    setEn(btnCfgNew_, !caps.busy);
    setEn(mnuNewCfg_, !caps.busy);
    setEn(btnCfgOpen_, !caps.busy);
    setEn(btnCfgSave_, caps.canSaveConfig);
    setEn(mnuSaveCfg_, caps.canSaveConfig);
    setEn(mnuSaveCfgAs_, caps.canSaveConfig);
    setEn(btnCfgDelete_, caps.canDeleteConfig);
    setEn(mnuDelCfg_, caps.canDeleteConfig);
    setEn(lvConfigs_, !caps.busy);

    for (auto& pw : pairWidgets_) {
        setEn(pw.txtLeft, !caps.busy);
        setEn(pw.txtRight, !caps.busy);
        setEn(pw.btnBrowseL, !caps.busy);
        setEn(pw.btnBrowseR, !caps.busy);
        setEn(pw.btnPair, !caps.busy);
    }

    setEn(mnuLtoR_, caps.canActOnItems);
    setEn(mnuRtoL_, caps.canActOnItems);
    setEn(mnuMerge_, caps.canActOnItems);
    setEn(mnuSkip_, caps.canActOnItems);
    setEn(mnuRevert_, caps.canActOnItems);
    setEn(mnuDiff_, caps.canDiff);
    setEn(mnuIgnorePath_, caps.canDiff);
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

void VeloSyncView::showSaveConfigDialog(const std::string& suggestedName, const std::string& suggestedLabel) {
    velo::Window& dlg = window_.openDialog(kSaveConfigDialogMarkup);
    auto* txtName     = dlg.getById<velo::TextBox>("dlgCfgName");
    auto* txtLabel    = dlg.getById<velo::TextBox>("dlgCfgLabel");
    auto* btnSave     = dlg.getById<velo::Button>("dlgCfgSave");
    auto* btnCancel   = dlg.getById<velo::Button>("dlgCfgCancel");

    if (txtName) txtName->setText(suggestedName);
    if (txtLabel) txtLabel->setText(suggestedLabel);
    auto validate = [txtName, btnSave]() {
        if (btnSave) btnSave->setEnabled(txtName && !txtName->getText().empty());
    };
    validate();
    if (txtName) txtName->onTextChanged = validate;
    if (btnCancel) btnCancel->onClick = [&dlg]() { dlg.close(); };
    if (btnSave) {
        btnSave->onClick = [this, &dlg, txtName, txtLabel]() {
            std::string name  = txtName ? txtName->getText() : "";
            std::string label = txtLabel ? txtLabel->getText() : "";
            dlg.close();
            if (onSaveConfigAs) onSaveConfigAs(name, label);
        };
    }
}

void VeloSyncView::openSettingsDialog() {
    velo::Window& dlg = window_.openDialog(kSettingsDialogMarkup);
    auto* chkBigDel   = dlg.getById<velo::CheckBox>("chkBigDel");
    auto* chkMerge    = dlg.getById<velo::CheckBox>("chkConfirmMerge");
    auto* chkAuto     = dlg.getById<velo::CheckBox>("chkAutoAccept");
    auto* btnOk       = dlg.getById<velo::Button>("dlgSetOk");
    auto* btnCancel   = dlg.getById<velo::Button>("dlgSetCancel");

    if (chkBigDel) chkBigDel->setChecked(settings_.confirmBigDeletes);
    if (chkMerge) chkMerge->setChecked(settings_.confirmMerge);
    if (chkAuto) chkAuto->setChecked(settings_.autoAccept);
    if (btnCancel) btnCancel->onClick = [&dlg]() { dlg.close(); };
    if (btnOk) {
        btnOk->onClick = [this, &dlg, chkBigDel, chkMerge, chkAuto]() {
            SyncSettings next       = settings_;
            next.confirmBigDeletes  = chkBigDel ? chkBigDel->isChecked() : true;
            next.confirmMerge       = chkMerge ? chkMerge->isChecked() : false;
            next.autoAccept         = chkAuto ? chkAuto->isChecked() : false;
            dlg.close();
            if (onSettingsChanged) onSettingsChanged(next);
        };
    }
}

void VeloSyncView::openFilterDialog() {
    velo::Window& dlg = window_.openDialog(kFilterDialogMarkup);
    auto* txtNew      = dlg.getById<velo::TextBox>("dlgNewPattern");
    auto* btnAdd      = dlg.getById<velo::Button>("dlgAddPattern");
    auto* lvPatterns  = dlg.getById<velo::ListView>("dlgPatternList");
    auto* btnRemove   = dlg.getById<velo::Button>("dlgRemovePattern");
    auto* btnOk       = dlg.getById<velo::Button>("dlgFiltOk");
    auto* btnCancel   = dlg.getById<velo::Button>("dlgFiltCancel");

    auto patterns = std::make_shared<std::vector<std::string>>(settings_.ignorePatterns);
    if (lvPatterns) {
        lvPatterns->cellText = [patterns](size_t row, int) -> std::string_view {
            return row < patterns->size() ? std::string_view((*patterns)[row]) : std::string_view{};
        };
        lvPatterns->setItemCount(patterns->size());
        lvPatterns->onSelectionChanged = [lvPatterns, btnRemove]() {
            if (btnRemove) btnRemove->setEnabled(lvPatterns->selectedCount() > 0);
        };
    }
    if (btnAdd) {
        btnAdd->onClick = [txtNew, lvPatterns, patterns]() {
            if (!txtNew || txtNew->getText().empty()) return;
            patterns->push_back(txtNew->getText());
            txtNew->setText("");
            if (lvPatterns) lvPatterns->setItemCount(patterns->size());
        };
    }
    if (btnRemove) {
        btnRemove->onClick = [lvPatterns, btnRemove, patterns]() {
            if (!lvPatterns || lvPatterns->selectedRanges().empty()) return;
            size_t idx = lvPatterns->selectedRanges().front().first;
            if (idx < patterns->size()) {
                patterns->erase(patterns->begin() + static_cast<ptrdiff_t>(idx));
                lvPatterns->setItemCount(patterns->size());
                btnRemove->setEnabled(false);
            }
        };
    }
    if (btnCancel) btnCancel->onClick = [&dlg]() { dlg.close(); };
    if (btnOk) {
        btnOk->onClick = [this, &dlg, patterns]() {
            SyncSettings next   = settings_;
            next.ignorePatterns = *patterns;
            dlg.close();
            if (onSettingsChanged) onSettingsChanged(next);
        };
    }
}

void VeloSyncView::showConfirmPrompt(int promptId, const std::string& title, const std::string& message,
                                     const std::string& acceptLabel, const std::string& cancelLabel) {
    velo::showMessageBox(window_, title, message, {cancelLabel, acceptLabel}, [this, promptId](int choice) {
        if (onPromptReply) onPromptReply(promptId, choice == 1);
    });
}

} // namespace unison
