#include "VeloSyncView.h"

#include "ReportDialogs.h"

#include <velo/Icon.h>

#include <algorithm>
#include <cmath>
#include <iomanip>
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
            <MenuItem id="mnuSkip" header="_Exclude Temporarily" shortcut="Ctrl+K" enabled="false" />
            <MenuItem id="mnuRevert" header="Re_vert to Default" shortcut="Ctrl+R" enabled="false" />
            <Separator />
            <MenuItem id="mnuDiff" header="Show _Diff..." shortcut="Ctrl+D" enabled="false" />
            <MenuItem id="mnuIgnorePath" header="_Ignore Path" shortcut="Ctrl+I" enabled="false" />
        </MenuItem>
        <MenuItem header="_Tools">
            <MenuItem id="mnuComparison" header="_Comparison Settings..." shortcut="F6" />
            <MenuItem id="mnuFilters" header="_Filter Rules..." shortcut="F7" />
            <MenuItem id="mnuSettings" header="_Synchronization Settings..." shortcut="F8" />
        </MenuItem>
        <MenuItem header="_View">
            <MenuItem id="mnuSearch" header="_Find path" shortcut="Ctrl+F" />
            <MenuItem id="mnuShowAll" header="Show all _changes" shortcut="Ctrl+Shift+F" />
            <MenuItem id="mnuReport" header="_Last sync..." enabled="false" />
            <Separator />
            <MenuItem header="_Theme">
                <MenuItem id="mnuThemeSys" header="_System" group="theme" checked="true" />
                <MenuItem id="mnuThemeLight" header="_Light" group="theme" />
                <MenuItem id="mnuThemeDark" header="_Dark" group="theme" />
            </MenuItem>
        </MenuItem>
    </Menu>
    <Grid rows="auto,*,auto" padding="10" rowspacing="8">
        <!-- Compare is the default during setup. Sync always requires an explicit action. -->
        <Border row="0" background="card" borderbrush="card" cornerradius="6" padding="10,8">
            <Grid columns="auto,auto,*,auto,auto,auto,auto" columnspacing="8">
                <Button id="btnCompare" column="0" text="Compare" width="138" height="38" enabled="false"
                        valign="center" tooltip="Compare all configured folder pairs (F5)" />
                <IconButton id="btnSettings" column="1" iconsize="18" monochrome="true" valign="center"
                            tooltip="Synchronization (F8) and comparison (F6) settings" />
                <IconButton id="btnFilter" column="3" iconsize="18" monochrome="true" valign="center"
                            tooltip="Exclude and include filter rules (F7)" />
                <Label id="lblModeBadge" column="2" text="Two-way" style="bodystrong"
                       valign="center" />
                <TextBox id="txtSearch" column="4" width="210" placeholder="Find a path   (Ctrl+F)" valign="center" />
                <Button id="btnSync" column="5" text="Synchronize" width="160" height="38"
                        enabled="false" valign="center" tooltip="Start synchronization (F9)" />
                <Button id="btnAbort" column="6" text="Cancel" width="100" height="38" enabled="false" visible="false"
                        valign="center" tooltip="Cancel active comparison or synchronization" />
            </Grid>
        </Border>

        <!-- Row 1: Left Sidebar (Configuration + Overview) | Resizable Splitter | Right Dual-Pane Workspace -->
        <Grid row="1" columns="318,auto,*" columnspacing="0">
            <!-- Left Sidebar -->
            <Grid column="0" rows="*,auto,*" rowspacing="0">
                <!-- Configuration Panel -->
                <Border row="0" background="card" borderbrush="card" cornerradius="6" padding="8">
                    <Grid rows="auto,*" rowspacing="6">
                        <StackPanel row="0" orientation="vertical" padding="0" spacing="6">
                        <Grid columns="*,auto,auto,auto,auto" columnspacing="2">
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
                        <Grid id="unsavedNotice" columns="*,auto" columnspacing="8" visible="false">
                            <Label column="0" text="Unsaved changes" style="bodystrong" valign="center" />
                            <Button id="btnSaveChanges" column="1" text="Save" width="64" height="28"
                                    tooltip="Save the folders and settings of this job (Ctrl+S)" />
                        </Grid>
                        </StackPanel>
                        <ListView id="lvConfigs" row="1" compact="true" singleselect="true" hscroll="disabled">
                            <ListViewColumn header="Saved Jobs" width="230" minwidth="100" />
                        </ListView>
                    </Grid>
                </Border>

                <GridSplitter row="1" resizedirection="rows" minsize="110" maxsize="440" />

                <!-- Overview: a tree of the folders with their share, items and size -->
                <Border row="2" background="card" borderbrush="card" cornerradius="6" padding="8">
                    <Grid rows="auto,*" rowspacing="6">
                        <Label row="0" text="Overview" style="captionstrong" valign="center" />
                        <ListView id="lvOverview" row="1" compact="true" singleselect="true" hscroll="auto">
                            <ListViewColumn header="Folder" width="144" minwidth="72" />
                            <ListViewColumn header="%" width="42" minwidth="38" align="center" />
                            <ListViewColumn header="Items" width="52" minwidth="32" align="right" />
                            <ListViewColumn header="Size" width="62" minwidth="44" align="right" />
                        </ListView>
                    </Grid>
                </Border>
            </Grid>

            <GridSplitter column="1" resizedirection="columns" minsize="200" maxsize="440" />

            <!-- Main Workspace: Folder Pairs + Parallel Dual-Pane File Lists + Per-Side Summary Footer -->
            <Grid column="2" rows="auto,*" rowspacing="8">
                <!-- Folder Selection Pairs -->
                <Border row="0" background="card" borderbrush="card" cornerradius="6" padding="8,6">
                    <StackPanel orientation="vertical" padding="0" spacing="6">
                        <StackPanel id="pnlPairs" orientation="vertical" padding="0" spacing="6" />
                        <Grid id="filterNotice" columns="*,auto" columnspacing="8" visible="false">
                            <Label id="filterMessage" column="0" text="" style="bodystrong" wrap="true" valign="center" />
                            <Button id="btnShowAll" column="1" text="Show all changes" height="32"
                                    tooltip="Clear search, folder selection and view filters (Ctrl+Shift+F)" />
                        </Grid>
                    </StackPanel>
                </Border>

                <!-- Parallel Spreadsheet Panes + Central Checkbox/Reason/Arrow Column + Footer Summary.
                     Every pane reserves a horizontal bar so the viewports, and their largest scroll
                     offsets, stay equal although only the right pane has a vertical bar. -->
                <Border row="1" background="card" borderbrush="card" cornerradius="6" padding="1">
                    <Grid rows="*,auto" rowspacing="0">
                        <Grid id="reviewPanes" row="0" columns="*,2,116,2,*" columnspacing="0">
                            <ListView id="lvLeft" column="0" compact="true" gridlines="true" vscroll="hidden"
                                      hscroll="visible">
                                <ListViewColumn header="Left folder" width="205" minwidth="90" />
                                <ListViewColumn header="Size" width="72" minwidth="50" align="right" />
                                <ListViewColumn header="Modified" width="126" minwidth="68" />
                            </ListView>

                            <PaneDivider column="1" />

                            <ListView id="lvCenter" column="2" compact="true" gridlines="true" vscroll="hidden"
                                      hscroll="visible">
                                <ListViewColumn header="Action" width="116" minwidth="104" align="center"
                                                resizable="false" />
                            </ListView>

                            <PaneDivider column="3" />

                            <ListView id="lvRight" column="4" compact="true" gridlines="true" vscroll="auto"
                                      hscroll="visible">
                                <ListViewColumn header="Right folder" width="205" minwidth="90" />
                                <ListViewColumn header="Size" width="72" minwidth="50" align="right" />
                                <ListViewColumn header="Modified" width="126" minwidth="68" />
                            </ListView>
                        </Grid>

                        <Border id="emptyPanel" row="0" background="card" padding="16">
                            <StackPanel valign="center" padding="0" spacing="6">
                                <Label id="emptyTitle" text="" style="subtitle" halign="center" wrap="true" />
                                <Label id="emptyHint" text="" color="secondary" halign="center" wrap="true" />
                                <StackPanel id="chooseFolders" orientation="horizontal" halign="center" padding="10" spacing="16">
                                    <Button id="chooseLeft" text="Choose left folder" width="192" height="44" />
                                    <Button id="chooseRight" text="Choose right folder" width="192" height="44" />
                                </StackPanel>
                            </StackPanel>
                        </Border>
                        <Border id="planFooter" row="1" background="card" borderbrush="card" padding="10,6">
                            <Grid columns="*,112,*" columnspacing="8">
                                <Label id="lblFooterLeft" column="0" text="" style="captionstrong" wrap="true"
                                       halign="center" valign="center" />
                                <Label id="lblFooterCenter" column="1" text="" style="captionstrong" color="secondary"
                                       halign="center" valign="center" />
                                <Label id="lblFooterRight" column="2" text="" style="captionstrong" wrap="true"
                                       halign="center" valign="center" />
                            </Grid>
                        </Border>
                    </Grid>
                </Border>
            </Grid>
        </Grid>

        <!-- Row 2: Polished Fluent Bottom Bar (Semantic Filter Chips + Transfer Summary + Status/Progress) -->
        <Border row="2" background="card" borderbrush="card" cornerradius="6" padding="10,7">
            <Grid rows="auto,auto,auto" rowspacing="6">
                <Grid row="0" columns="auto,*,auto" columnspacing="10">
                    <StackPanel column="0" orientation="horizontal" padding="0" spacing="6" valign="center">
                        <Label text="Show" style="captionstrong" valign="center" />
                        <FilterChip id="btnFilterLtoR" text="To Right" checked="true" count="0"
                                    color="#107C10" darkcolor="#6CCB5F" valign="center"
                                    tooltip="Show or hide copies and updates to the right folder" />
                        <FilterChip id="btnFilterRtoL" text="To Left" checked="true" count="0"
                                    color="#005FB8" darkcolor="#60CDFF" valign="center"
                                    tooltip="Show or hide copies and updates to the left folder" />
                        <FilterChip id="btnFilterConflict" text="Conflicts" checked="true" count="0"
                                    color="#B86000" darkcolor="#FCD228" valign="center"
                                    tooltip="Show or hide unresolved conflicts" />
                        <FilterChip id="btnFilterDelete" text="Deletes" checked="true" count="0"
                                    color="#C42B1C" darkcolor="#FF7882" valign="center"
                                    tooltip="Show or hide file and folder deletions" />
                        <FilterChip id="btnFilterExcluded" text="Skipped" checked="true" count="0"
                                    color="#5C6470" darkcolor="#A8B0BC" valign="center"
                                    tooltip="Show or hide skipped items and scan errors" />
                        <ChipDivider valign="center" />
                        <FilterChip id="btnFilterEqual" text="Matching" checked="false" count="0"
                                    color="#555C68" darkcolor="#9CA4B0" valign="center"
                                    tooltip="Show or hide identical matching files" />
                    </StackPanel>
                    <TransferSummary id="summaryStrip" column="2" valign="center" />
                </Grid>
                <HDivider row="1" />
                <Grid row="2" columns="auto,*,auto,auto,auto" columnspacing="8">
                    <SyncElapsed id="syncElapsed" column="0" valign="center" visible="false" />
                    <Label id="lblStatus" column="1" text="Starting Unison engine..." style="caption"
                           color="secondary" valign="center" />
                    <ProgressBar id="progressBar" column="2" width="180" height="8" valign="center" visible="false" />
                    <Button id="btnDetails" column="3" text="Details" width="72" height="24" valign="center" visible="false"
                            tooltip="Open the sync progress window" />
                    <Button id="btnReport" column="4" text="Last sync" width="84" height="24" valign="center"
                            visible="false" tooltip="What the last sync completed and what it did not" />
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
<Window title="Synchronization Settings" width="800" height="680" resizable="true">
    <Grid rows="*,auto" padding="16" rowspacing="12">
        <TabControl id="settingsTabs" row="0" tabstyle="selector">
            <!-- Comparison (F6) -->
            <TabItem header="Comparison (F6)">
                <ScrollViewer vscroll="auto" hscroll="disabled">
                <Grid rows="auto,auto,auto,*" padding="10" rowspacing="10">
                    <Border row="0" background="card" borderbrush="card" cornerradius="8" padding="14,12">
                        <Grid rows="auto,auto,auto,auto,auto,auto,auto">
                            <Grid row="0" columns="*,auto" columnspacing="6">
                                <Label column="0" text="How to compare files" style="bodystrong" valign="center" />
                                <InfoBadge id="infoCompareBy" column="1" valign="center" />
                            </Grid>
                            <RadioButton id="optCompareAuto" row="1" text="Automatic (recommended)" group="compareBy" />
                            <Label row="2" text="Reads a file only if it is new or its time or size changed since the last sync. The first comparison reads every file." style="caption" color="secondary" wrap="true"
                                   margin="30,0,0,6" />
                            <RadioButton id="optCompareTimeSize" row="3" text="Time and size" group="compareBy" />
                            <Label row="4" text="Like Automatic, but new files with the same time and size on both sides count as equal without being read, and files on one side only are not read until they are copied. Much faster for a first comparison of large folders that are already copies." style="caption" color="secondary" wrap="true"
                                   margin="30,0,0,6" />
                            <RadioButton id="optCompareContent" row="5" text="File content" group="compareBy" />
                            <Label row="6" text="Reads every file every time. Slow, but finds differences that time and size do not show, such as a damaged file." style="caption" color="secondary" wrap="true"
                                   margin="30,0,0,6" />
                        </Grid>
                    </Border>
                    <Border row="1" background="card" borderbrush="card" cornerradius="8" padding="14,12">
                        <Grid rows="auto,auto" rowspacing="6">
                            <Grid row="0" columns="*,150,auto" columnspacing="8">
                                <Label column="0" text="Ignore time shift (hours)" style="bodystrong" valign="center" />
                                <TextBox id="txtTimeShift" column="1" placeholder="None" valign="center" />
                                <InfoBadge id="infoTimeShift" column="2" valign="center" />
                            </Grid>
                            <Label id="lblTimeShift" row="1" text="" style="caption" color="secondary" wrap="true" />
                        </Grid>
                    </Border>
                    <Border row="2" background="card" borderbrush="card" cornerradius="8" padding="14,12">
                        <Grid rows="auto,auto,auto,auto" rowspacing="6">
                            <Label row="0" text="History and reading" style="bodystrong" />
                            <Grid row="1" columns="*,auto" columnspacing="6">
                                <CheckBox id="chkIgnoreArchives" column="0"
                                          text="Ignore saved Unison archive (treat as first-time sync)"
                                          checked="false" valign="center" />
                                <InfoBadge id="infoIgnoreArchives" column="1" valign="center" />
                            </Grid>
                            <Grid row="2" columns="*,auto" columnspacing="6">
                                <CheckBox id="chkOpenEachFile" column="0"
                                          text="Check each file directly when comparing (slower)"
                                          checked="false" valign="center" />
                                <InfoBadge id="infoOpenEachFile" column="1" valign="center" />
                            </Grid>
                            <Grid row="3" columns="*,auto" columnspacing="6">
                                <CheckBox id="chkParallelHash" column="0"
                                          text="Read separate drives and small SSD files in parallel"
                                          checked="true" valign="center" />
                                <InfoBadge id="infoParallelHash" column="1" valign="center" />
                            </Grid>
                        </Grid>
                    </Border>
                </Grid>
                </ScrollViewer>
            </TabItem>

            <!-- Filter (F7) -->
            <TabItem header="Filter (F7)">
                <Grid rows="*,auto" padding="10" rowspacing="10">
                    <!-- Main 2-column filter workspace: Left rules cards | Right size & time cards -->
                    <Grid row="0" columns="*,238" columnspacing="12">
                        <!-- Left column: Exclude (primary) + Include (override exclusions) -->
                        <Grid column="0" rows="*,176" rowspacing="10">
                            <!-- Card 1: Exclude Rules (ignore) -->
                            <Border row="0" background="card" borderbrush="card" cornerradius="8" padding="12,10">
                                <Grid rows="auto,auto,*,auto" rowspacing="8">
                                    <Grid row="0" columns="auto,auto,auto,*,auto,auto" columnspacing="8">
                                        <SectionBadge id="badgeExclude" column="0" valign="center" />
                                        <Label column="1" text="Exclude" style="bodystrong" valign="center" />
                                        <Label id="lblExcludeCount" column="2" text="0 rules" style="caption"
                                               color="secondary" valign="center" />
                                        <Button id="btnFilterExamples" column="4" text="Examples" width="82"
                                                height="26" valign="center"
                                                tooltip="Show filter pattern syntax examples" />
                                        <InfoBadge id="infoExclude" column="5" valign="center" />
                                    </Grid>
                                    <Grid row="1" columns="*,auto" columnspacing="8">
                                        <TextBox id="txtNewExclude" column="0"
                                                 placeholder="Add pattern (e.g. *.tmp, node_modules, \build\, or Name *.bak)" />
                                        <Button id="btnAddExclude" column="1" text="Add" width="76" height="32" />
                                    </Grid>
                                    <ListView id="lvExcludeRules" row="2" compact="true" gridlines="true"
                                              singleselect="true" hscroll="disabled">
                                        <ListViewColumn header="Excluded Patterns (click X on right to remove)"
                                                        width="460" minwidth="200" />
                                    </ListView>
                                    <StackPanel row="3" orientation="horizontal" padding="0" spacing="6"
                                                valign="center">
                                        <Label text="Presets" style="caption" color="secondary" valign="center" />
                                        <FilterChip id="chipPresetWinSys" text="Windows" color="#005FB8"
                                                    darkcolor="#60CDFF" valign="center"
                                                    tooltip="Exclude $RECYCLE.BIN, System Volume Information, pagefile.sys, hiberfil.sys, swapfile.sys" />
                                        <FilterChip id="chipPresetMeta" text="Metadata" color="#5C6470"
                                                    darkcolor="#A8B0BC" valign="center"
                                                    tooltip="Exclude Thumbs.db, desktop.ini, .DS_Store" />
                                        <FilterChip id="chipPresetTemp" text="Temp" color="#B86000"
                                                    darkcolor="#FCD228" valign="center"
                                                    tooltip="Exclude *.tmp, *.bak, ~$* Office lock files" />
                                        <FilterChip id="chipPresetDev" text="Dev" color="#6B4FBB"
                                                    darkcolor="#B69DF8" valign="center"
                                                    tooltip="Exclude node_modules, .git, __pycache__, target" />
                                    </StackPanel>
                                </Grid>
                            </Border>

                            <!-- Card 2: Include / Override Exclusions (ignorenot) -->
                            <Border row="1" background="card" borderbrush="card" cornerradius="8" padding="12,10">
                                <Grid rows="auto,auto,*" rowspacing="7">
                                    <Grid row="0" columns="auto,auto,auto,*,auto" columnspacing="8">
                                        <SectionBadge id="badgeInclude" column="0" valign="center" />
                                        <Label column="1" text="Include (Override Exclusions)" style="bodystrong"
                                               valign="center" />
                                        <Label id="lblIncludeCount" column="2" text="All non-excluded" style="caption"
                                               color="secondary" valign="center" />
                                        <InfoBadge id="infoInclude" column="4" valign="center" />
                                    </Grid>
                                    <Grid row="1" columns="*,auto" columnspacing="8">
                                        <TextBox id="txtNewInclude" column="0"
                                                 placeholder="Rescue from Exclude (e.g. important.log or *.pdf)" />
                                        <Button id="btnAddInclude" column="1" text="Add" width="76" height="32" />
                                    </Grid>
                                    <ListView id="lvIncludeRules" row="2" compact="true" gridlines="true"
                                              singleselect="true" hscroll="disabled">
                                        <ListViewColumn header="Always Include Rules (ignorenot)"
                                                        width="460" minwidth="200" />
                                    </ListView>
                                </Grid>
                            </Border>
                        </Grid>

                        <!-- Right column: File Size + Time Span + Active Summary -->
                        <Grid column="1" rows="auto,auto,*" rowspacing="10">
                            <!-- Card 3: File Size Filter -->
                            <Border row="0" background="card" borderbrush="card" cornerradius="8" padding="12,10">
                                <Grid rows="auto,auto,auto,auto,auto" rowspacing="6">
                                    <Grid row="0" columns="auto,*,auto" columnspacing="8">
                                        <SectionBadge id="badgeSize" column="0" valign="center" />
                                        <Label column="1" text="File Size" style="bodystrong" valign="center" />
                                        <InfoBadge id="infoFileSize" column="2" valign="center" />
                                    </Grid>
                                    <Label row="1" text="Minimum:" style="caption" color="secondary" />
                                    <Grid row="2" columns="*,92" columnspacing="6">
                                        <TextBox id="txtMinSize" column="0" placeholder="0" />
                                        <ComboBox id="cmbMinSizeUnit" column="1" />
                                    </Grid>
                                    <Label row="3" text="Maximum:" style="caption" color="secondary" />
                                    <Grid row="4" columns="*,92" columnspacing="6">
                                        <TextBox id="txtMaxSize" column="0" placeholder="0" />
                                        <ComboBox id="cmbMaxSizeUnit" column="1" />
                                    </Grid>
                                </Grid>
                            </Border>

                            <!-- Card 4: Time Span Filter -->
                            <Border row="1" background="card" borderbrush="card" cornerradius="8" padding="12,10">
                                <Grid rows="auto,auto,auto,auto" rowspacing="6">
                                    <Grid row="0" columns="auto,*,auto" columnspacing="8">
                                        <SectionBadge id="badgeTime" column="0" valign="center" />
                                        <Label column="1" text="Time Span" style="bodystrong" valign="center" />
                                        <InfoBadge id="infoTimeSpan" column="2" valign="center" />
                                    </Grid>
                                    <Label row="1" text="Modified within:" style="caption" color="secondary" />
                                    <ComboBox id="cmbTimeSpan" row="2" />
                                    <Grid row="3" columns="*,auto" columnspacing="8">
                                        <TextBox id="txtTimeDays" column="0" placeholder="7" />
                                        <Label column="1" text="days" style="caption" color="secondary"
                                               valign="center" />
                                    </Grid>
                                </Grid>
                            </Border>

                            <!-- Card 5: Live Active Filter Summary -->
                            <Border row="2" background="card" borderbrush="card" cornerradius="8" padding="12,10">
                                <Grid rows="auto,*" rowspacing="6">
                                    <Label row="0" text="Active Summary" style="captionstrong" color="secondary" />
                                    <Label id="lblFilterSummary" row="1" text="" style="caption" color="secondary"
                                           wrap="true" />
                                </Grid>
                            </Border>
                        </Grid>
                    </Grid>

                    <!-- Filter tab bottom utility row (Default / Clear) -->
                    <Grid row="1" columns="*,auto,auto" columnspacing="8">
                        <Label column="0"
                               text="Paths are relative to each folder pair. Supports *.ext, \folder\, or Unison syntax."
                               style="caption" color="secondary" valign="center" />
                        <Button id="btnFilterDefault" column="1" text="Default" width="90" height="30"
                                tooltip="Restore default Windows and OS system exclusions and reset size/time filters" />
                        <Button id="btnFilterClear" column="2" text="Clear" width="82" height="30"
                                tooltip="Clear all include, exclude, size, and time filters" />
                    </Grid>
                </Grid>
            </TabItem>

            <!-- Synchronization (F8) -->
            <TabItem header="Synchronization (F8)">
                <ScrollViewer vscroll="auto" hscroll="disabled">
                <Grid rows="auto,auto,auto,auto,*" padding="10" rowspacing="10">
                    <!-- Card 1: Mode -->
                    <Border row="0" background="card" borderbrush="card" cornerradius="8" padding="14,12">
                        <Grid rows="auto,auto,auto,auto" rowspacing="6">
                            <Grid row="0" columns="*,auto" columnspacing="6">
                                <Label column="0" text="Synchronization Mode" style="bodystrong" valign="center" />
                                <InfoBadge id="infoSyncMode" column="1" valign="center" />
                            </Grid>
                            <ComboBox id="cmbSyncMode" row="1" placeholder="Select synchronization mode" />
                            <Grid row="2" columns="*,auto" columnspacing="6">
                                <CheckBox id="chkSyncTimes" column="0" text="Synchronize file modification times"
                                          checked="true" valign="center" />
                                <InfoBadge id="infoSyncTimes" column="1" valign="center" />
                            </Grid>
                            <Grid row="3" columns="*,auto" columnspacing="6">
                                <CheckBox id="chkDetectMoves" column="0"
                                          text="Repeat renames and moves instead of copying again (experimental)"
                                          checked="false" valign="center" />
                                <InfoBadge id="infoDetectMoves" column="1" valign="center" />
                            </Grid>
                        </Grid>
                    </Border>

                    <!-- Card 2: Safety & Reconciliation -->
                    <Border row="1" background="card" borderbrush="card" cornerradius="8" padding="14,12">
                        <Grid rows="auto,auto,auto,auto,auto,auto" rowspacing="8">
                            <Label row="0" text="Safety and Reconciliation" style="bodystrong" />
                            <Grid row="4" columns="*,auto" columnspacing="6">
                                <CheckBox id="chkRecycle" column="0"
                                          text="Move deleted and replaced files to the Recycle Bin"
                                          checked="true" valign="center" />
                                <InfoBadge id="infoRecycle" column="1" valign="center" />
                            </Grid>
                            <Grid row="5" columns="auto,*,auto" columnspacing="8">
                                <Label column="0" text="If it can't take them:" valign="center" margin="28,0,0,0" />
                                <TextBox id="txtRecycleFolder" column="1" height="32"
                                         placeholder="Delete permanently, or choose a folder" />
                                <Button id="btnRecycleFolder" column="2" text="Browse" width="90" height="32" />
                            </Grid>
                            <Grid row="1" columns="*,auto" columnspacing="6">
                                <CheckBox id="chkBigDel" column="0"
                                          text="Confirm before large deletions"
                                          checked="true" valign="center" />
                                <InfoBadge id="infoBigDel" column="1" valign="center" />
                            </Grid>
                            <Grid row="2" columns="*,auto" columnspacing="6">
                                <CheckBox id="chkConfirmMerge" column="0"
                                          text="Confirm merge results before committing"
                                          checked="false" valign="center" />
                                <InfoBadge id="infoConfirmMerge" column="1" valign="center" />
                            </Grid>
                            <Grid row="3" columns="*,auto" columnspacing="6">
                                <CheckBox id="chkAutoAccept" column="0"
                                          text="Auto-accept non-conflicting actions"
                                          checked="false" valign="center" />
                                <InfoBadge id="infoAutoAccept" column="1" valign="center" />
                            </Grid>
                        </Grid>
                    </Border>

                    <!-- Card 3: Archive & Profiles Location -->
                    <Border row="2" background="card" borderbrush="card" cornerradius="8" padding="14,12">
                        <Grid rows="auto,auto" rowspacing="8">
                            <Grid row="0" columns="*,auto" columnspacing="6">
                                <Label column="0" text="Archive and Profiles Location" style="bodystrong"
                                       valign="center" />
                                <InfoBadge id="infoArchiveDir" column="1" valign="center" />
                            </Grid>
                            <Grid row="1" columns="*,auto" columnspacing="8">
                                <Border column="0" background="card" borderbrush="card" cornerradius="4" padding="8,6">
                                    <Label id="lblArchiveDir" text="(Connecting to engine...)" style="caption"
                                           color="secondary" valign="center" />
                                </Border>
                                <Button id="btnOpenArchiveDir" column="1" text="Open Folder" width="108" height="30"
                                        valign="center" />
                            </Grid>
                        </Grid>
                    </Border>

                    <!-- Card 4: Windows Security Exclusion Helper -->
                    <Border row="3" background="card" borderbrush="card" cornerradius="8" padding="14,12">
                        <Grid rows="auto,auto" rowspacing="8">
                            <Grid row="0" columns="*,auto" columnspacing="6">
                                <Label column="0" text="Windows Security Exclusion (Optional)" style="bodystrong"
                                       valign="center" />
                                <InfoBadge id="infoWinSecurity" column="1" valign="center" />
                            </Grid>
                            <Grid row="1" columns="*,auto,auto" columnspacing="8">
                                <Border column="0" background="card" borderbrush="card" cornerradius="4" padding="8,6">
                                    <Label id="lblEngineExe" text="(Engine path unavailable)" style="caption"
                                           color="secondary" valign="center" />
                                </Border>
                                <Button id="btnCopyEngineExe" column="1" text="Copy Path" width="96" height="30"
                                        valign="center" />
                                <Button id="btnOpenWinSecurity" column="2" text="Windows Security" width="136" height="30"
                                        valign="center" />
                            </Grid>
                        </Grid>
                    </Border>
                </Grid>
                </ScrollViewer>
            </TabItem>
        </TabControl>

        <!-- Shared Dialog Footer -->
        <StackPanel row="1" orientation="horizontal" halign="right" padding="0" spacing="8">
            <Button id="dlgSetCancel" text="Cancel" width="90" height="32" cancel="true" />
            <Button id="dlgSetOk" text="Apply" width="96" height="32" default="true" />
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

void drawClippedText(const velo::RenderContext& ctx, TTF_Font* font, std::string_view text, SDL_Color color,
                     const SDL_Rect& rect, bool centerHoriz = false) {
    if (!font || text.empty() || rect.w <= 2 || rect.h <= 2) return;
    auto* eng = ctx.activeTextEngine();
    if (!eng) return;

    int tw = 0, th = 0;
    if (!eng->prepareScratch(font, font, text, color, tw, th)) return;

    const bool hadClip = SDL_RenderClipEnabled(ctx.renderer);
    SDL_Rect prevClip{};
    if (hadClip) SDL_GetRenderClipRect(ctx.renderer, &prevClip);

    SDL_Rect clip = rect;
    if (hadClip) {
        if (!SDL_GetRectIntersection(&prevClip, &rect, &clip)) return;
    }
    SDL_SetRenderClipRect(ctx.renderer, &clip);

    const int tx = centerHoriz ? (rect.x + (rect.w - tw) / 2) : rect.x;
    const int ty = rect.y + (rect.h - th) / 2;
    eng->drawScratch(font, font, text, color, tx, ty);

    SDL_SetRenderClipRect(ctx.renderer, hadClip ? &prevClip : nullptr);
}

SDL_Color renameColor(bool dark) { return dark ? SDL_Color{200, 160, 255, 255} : SDL_Color{112, 60, 176, 255}; }

void drawFilledArrow(SDL_Renderer* r, const SDL_Rect& box, bool right, SDL_Color color, float scale) {
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(r, color.r, color.g, color.b, color.a);
    const int cy   = box.y + box.h / 2;
    const int head = std::max(3, velo::scaled(4, scale));
    const int shH  = std::max(2, velo::scaled(3, scale));
    const int xL   = box.x;
    const int xR   = box.x + box.w;
    if (xR <= xL + head + 1) return;

    if (right) {
        velo::fillRect(r, {xL, cy - shH / 2, (xR - head) - xL + 1, shH});
        for (int i = 0; i <= head; ++i) {
            int halfH = head - i;
            velo::fillRect(r, {xR - head + i, cy - halfH, 1, halfH * 2 + 1});
        }
    } else {
        velo::fillRect(r, {xL + head, cy - shH / 2, xR - (xL + head), shH});
        for (int i = 0; i <= head; ++i) {
            int halfH = i;
            velo::fillRect(r, {xL + i, cy - halfH, 1, halfH * 2 + 1});
        }
    }
}

void drawPlusBadge(SDL_Renderer* r, int cx, int cy, int arm, int th, SDL_Color color) {
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(r, color.r, color.g, color.b, color.a);
    velo::fillRect(r, {cx - arm, cy - th / 2, arm * 2 + 1, th});
    velo::fillRect(r, {cx - th / 2, cy - arm, th, arm * 2 + 1});
}

void drawCompareReasonIcon(SDL_Renderer* r, const SDL_Rect& box, CompareReason reason, bool dark, float scale) {
    const int w   = std::max(4, velo::scaled(6, scale));
    const int h   = std::max(7, velo::scaled(9, scale));
    const int gap = std::max(2, velo::scaled(3, scale));
    const int cx  = box.x + box.w / 2;
    const int cy  = box.y + box.h / 2;
    const SDL_Rect rL{cx - gap / 2 - w, cy - h / 2, w, h};
    const SDL_Rect rR{cx + (gap + 1) / 2, cy - h / 2, w, h};

    const SDL_Color mutedFill   = dark ? SDL_Color{160, 165, 175, 130} : SDL_Color{120, 130, 145, 160};
    const SDL_Color ghostBorder = dark ? SDL_Color{120, 125, 135, 100} : SDL_Color{170, 175, 185, 160};
    const SDL_Color green       = dark ? SDL_Color{108, 203, 95, 255} : SDL_Color{16, 124, 16, 255};
    const SDL_Color blue        = dark ? SDL_Color{96, 205, 255, 255} : SDL_Color{0, 103, 192, 255};
    const SDL_Color red         = dark ? SDL_Color{255, 120, 130, 255} : SDL_Color{196, 43, 28, 255};
    const SDL_Color amber       = dark ? SDL_Color{252, 210, 40, 255} : SDL_Color{196, 110, 0, 255};

    auto drawDoc = [&](const SDL_Rect& rc, SDL_Color fill, bool hollow) {
        SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
        if (hollow) {
            SDL_SetRenderDrawColor(r, ghostBorder.r, ghostBorder.g, ghostBorder.b, ghostBorder.a);
            velo::drawRect(r, rc);
        } else {
            SDL_SetRenderDrawColor(r, fill.r, fill.g, fill.b, fill.a);
            velo::fillRect(r, rc);
        }
    };

    switch (reason) {
    case CompareReason::Equal:
        drawDoc(rL, mutedFill, false);
        drawDoc(rR, mutedFill, false);
        break;
    case CompareReason::LeftOnly:
        drawDoc(rL, green, false);
        drawDoc(rR, ghostBorder, true);
        break;
    case CompareReason::RightOnly:
        drawDoc(rL, ghostBorder, true);
        drawDoc(rR, blue, false);
        break;
    case CompareReason::DeletedLeft:
        velo::drawGlyph(r, velo::Glyph::Cross, rL, red);
        drawDoc(rR, mutedFill, false);
        break;
    case CompareReason::DeletedRight:
        drawDoc(rL, mutedFill, false);
        velo::drawGlyph(r, velo::Glyph::Cross, rR, red);
        break;
    case CompareReason::RenamedLeft:
        drawDoc(rL, renameColor(dark), false);
        drawDoc(rR, mutedFill, false);
        break;
    case CompareReason::ModifiedLeft:
        drawDoc(rL, green, false);
        drawDoc(rR, mutedFill, false);
        break;
    case CompareReason::RenamedRight:
        drawDoc(rL, mutedFill, false);
        drawDoc(rR, renameColor(dark), false);
        break;
    case CompareReason::ModifiedRight:
        drawDoc(rL, mutedFill, false);
        drawDoc(rR, blue, false);
        break;
    case CompareReason::Conflict:
        drawDoc(rL, amber, false);
        drawDoc(rR, amber, false);
        break;
    case CompareReason::Error:
        velo::drawGlyph(r, velo::Glyph::Cross, rL, red);
        velo::drawGlyph(r, velo::Glyph::Cross, rR, red);
        break;
    case CompareReason::Unknown:
    default:
        break;
    }
}

std::string formatSideFooter(int dirs, int files, int64_t bytes) {
    if (dirs == 0 && files == 0) return "0 items";
    std::ostringstream oss;
    if (dirs > 0) {
        oss << dirs << (dirs == 1 ? " folder" : " folders");
        if (files > 0) oss << ", ";
    }
    if (files > 0) {
        oss << files << (files == 1 ? " file" : " files");
    }
    if (bytes > 0) {
        oss << " (" << formatBytes(bytes) << ")";
    }
    return oss.str();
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

// Hoverable circled 'i' info icon that displays a detailed tooltip on hover
class InfoBadge : public velo::Widget {
public:
    void setIcon(std::shared_ptr<velo::Image> icon) { icon_ = std::move(icon); }

    bool handleEvent(const SDL_Event& e) override {
        if (e.type == SDL_EVENT_MOUSE_MOTION) {
            bool now = velo::contains(bounds, static_cast<int>(e.motion.x), static_cast<int>(e.motion.y));
            if (now != hovered_) {
                hovered_ = now;
                invalidate(false);
            }
        }
        return false;
    }

    void render(velo::RenderContext& ctx) override {
        if (bounds.w <= 0 || bounds.h <= 0) return;
        const float sc = ctx.scale;
        if (hovered_) {
            SDL_Color bg = ctx.theme.isDark ? SDL_Color{255, 255, 255, 22} : SDL_Color{0, 0, 0, 14};
            velo::fillRoundedRect(ctx.renderer, bounds, bounds.h / 2, bg);
        }
        const int sz = velo::scaled(15, sc);
        const SDL_Rect dst{bounds.x + (bounds.w - sz) / 2, bounds.y + (bounds.h - sz) / 2, sz, sz};
        const SDL_Color fg = hovered_ ? ctx.theme.accentNormal : ctx.theme.textSecondary;
        if (icon_) {
            icon_->drawMask(ctx.renderer, dst, fg);
        } else {
            // Fallback geometric 'i' if SVG wasn't loaded
            SDL_SetRenderDrawBlendMode(ctx.renderer, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(ctx.renderer, fg.r, fg.g, fg.b, fg.a);
            velo::drawRect(ctx.renderer, dst);
            const int cx = dst.x + dst.w / 2;
            const int w  = std::max(1, velo::scaled(2, sc));
            velo::fillRect(ctx.renderer, {cx - w / 2, dst.y + velo::scaled(3, sc), w, w});
            velo::fillRect(ctx.renderer, {cx - w / 2, dst.y + velo::scaled(7, sc), w, velo::scaled(5, sc)});
        }
    }

protected:
    SDL_Point measureContent(const velo::LayoutContext& ctx, SDL_Point) override {
        const int s = velo::scaled(22, ctx.scale);
        return {s, s};
    }

private:
    std::shared_ptr<velo::Image> icon_;
    bool hovered_ = false;
};

SDL_Color blendOver(SDL_Color bg, SDL_Color fg, float alpha) {
    auto ch = [alpha](Uint8 b, Uint8 f) -> Uint8 {
        long v = std::lround(static_cast<double>(b) * (1.0 - alpha) + static_cast<double>(f) * alpha);
        return static_cast<Uint8>(std::clamp(v, 0L, 255L));
    };
    return {ch(bg.r, fg.r), ch(bg.g, fg.g), ch(bg.b, fg.b), 255};
}

// Circular Fluent semantic icon badge used in Filter/Settings cards
class SectionBadge : public velo::Widget {
public:
    enum class Kind { Exclude, Include, Size, Time };

    void setKind(Kind k) {
        kind_ = k;
        invalidate(false);
    }

    void render(velo::RenderContext& ctx) override {
        if (bounds.w <= 0 || bounds.h <= 0) return;
        const float sc    = ctx.scale;
        const bool dark   = ctx.theme.isDark;
        const int sz      = std::min(bounds.w, bounds.h);
        const SDL_Rect r{bounds.x + (bounds.w - sz) / 2, bounds.y + (bounds.h - sz) / 2, sz, sz};

        SDL_Color accent;
        switch (kind_) {
        case Kind::Exclude: accent = dark ? SDL_Color{255, 120, 130, 255} : SDL_Color{196, 43, 28, 255}; break;
        case Kind::Include: accent = dark ? SDL_Color{108, 203, 95, 255} : SDL_Color{16, 124, 16, 255}; break;
        case Kind::Size:    accent = dark ? SDL_Color{96, 205, 255, 255} : SDL_Color{0, 95, 184, 255}; break;
        case Kind::Time:    accent = dark ? SDL_Color{252, 210, 40, 255} : SDL_Color{184, 96, 0, 255}; break;
        }
        const SDL_Color cardBase = dark ? SDL_Color{44, 44, 44, 255} : SDL_Color{255, 255, 255, 255};
        const SDL_Color fill     = blendOver(cardBase, accent, dark ? 0.22f : 0.14f);
        const SDL_Color bdr      = {accent.r, accent.g, accent.b, static_cast<Uint8>(dark ? 115 : 95)};
        velo::fillRoundedRectWithBorder(ctx.renderer, r, sz / 2, fill, bdr, std::max(1, velo::scaled(1, sc)));

        const int pad = velo::scaled(5, sc);
        const SDL_Rect inner{r.x + pad, r.y + pad, std::max(4, r.w - pad * 2), std::max(4, r.h - pad * 2)};
        SDL_SetRenderDrawBlendMode(ctx.renderer, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(ctx.renderer, accent.r, accent.g, accent.b, accent.a);

        switch (kind_) {
        case Kind::Exclude:
            velo::drawGlyph(ctx.renderer, velo::Glyph::Cross, inner, accent);
            break;
        case Kind::Include:
            velo::drawGlyph(ctx.renderer, velo::Glyph::CheckMark, inner, accent);
            break;
        case Kind::Size: {
            // Vertical double-headed arrow (min <-> max size)
            const int cx = inner.x + inner.w / 2;
            const int th = std::max(1, velo::scaled(2, sc));
            velo::fillRect(ctx.renderer, {cx - th / 2, inner.y + velo::scaled(2, sc), th,
                                          std::max(2, inner.h - velo::scaled(4, sc))});
            velo::drawLine(ctx.renderer, cx, inner.y, cx - velo::scaled(3, sc), inner.y + velo::scaled(3, sc));
            velo::drawLine(ctx.renderer, cx, inner.y, cx + velo::scaled(3, sc), inner.y + velo::scaled(3, sc));
            velo::drawLine(ctx.renderer, cx, inner.y + inner.h - 1, cx - velo::scaled(3, sc),
                           inner.y + inner.h - 1 - velo::scaled(3, sc));
            velo::drawLine(ctx.renderer, cx, inner.y + inner.h - 1, cx + velo::scaled(3, sc),
                           inner.y + inner.h - 1 - velo::scaled(3, sc));
            break;
        }
        case Kind::Time: {
            // Crisp clock hands inside circular badge
            const int cx = r.x + r.w / 2;
            const int cy = r.y + r.h / 2;
            const int th = std::max(1, velo::scaled(2, sc));
            velo::fillRect(ctx.renderer, {cx - th / 2, cy - velo::scaled(5, sc), th, velo::scaled(6, sc)});
            velo::fillRect(ctx.renderer, {cx, cy - th / 2, velo::scaled(4, sc), th});
            break;
        }
        }
    }

protected:
    SDL_Point measureContent(const velo::LayoutContext& ctx, SDL_Point) override {
        const int s = velo::scaled(22, ctx.scale);
        return {s, s};
    }

private:
    Kind kind_ = Kind::Exclude;
};

struct ParsedFilterRule {
    std::string tag;
    std::string display;
    SDL_Color lightTint;
    SDL_Color darkTint;
};

ParsedFilterRule describeFilterRule(const std::string& raw, bool isInclude) {
    auto unbrace = [](std::string s) {
        if (s.size() >= 2 && s.front() == '{' && s.back() == '}') s = s.substr(1, s.size() - 2);
        return s;
    };
    auto startsWith = [&](const char* p) {
        size_t n = std::char_traits<char>::length(p);
        return raw.size() >= n && raw.compare(0, n, p) == 0;
    };

    ParsedFilterRule out;
    if (isInclude) {
        out.lightTint = {16, 124, 16, 255};
        out.darkTint  = {108, 203, 95, 255};
    }
    if (startsWith("Name ")) {
        std::string body = raw.substr(5);
        // Detect extension patterns like "Name *.tmp" or "Name {,.}*{.JPG}"
        if (body.rfind("{,.}*{", 0) == 0 && !body.empty() && body.back() == '}') {
            out.tag     = "EXT";
            out.display = "*" + body.substr(6, body.size() - 7);
            if (!isInclude) {
                out.lightTint = {184, 96, 0, 255};
                out.darkTint  = {252, 210, 40, 255};
            }
        } else if (body.size() >= 3 && body[0] == '*' && body[1] == '.') {
            out.tag     = "EXT";
            out.display = body;
            if (!isInclude) {
                out.lightTint = {184, 96, 0, 255};
                out.darkTint  = {252, 210, 40, 255};
            }
        } else {
            out.tag     = "NAME";
            out.display = unbrace(body);
            if (!isInclude) {
                out.lightTint = {196, 43, 28, 255};
                out.darkTint  = {255, 120, 130, 255};
            }
        }
    } else if (startsWith("Path ")) {
        out.tag     = "PATH";
        out.display = unbrace(raw.substr(5));
        if (!isInclude) {
            out.lightTint = {0, 95, 184, 255};
            out.darkTint  = {96, 205, 255, 255};
        }
    } else if (startsWith("BelowPath ")) {
        out.tag     = "SUBTREE";
        out.display = unbrace(raw.substr(10));
        if (!isInclude) {
            out.lightTint = {0, 95, 184, 255};
            out.darkTint  = {96, 205, 255, 255};
        }
    } else if (startsWith("Regex ")) {
        out.tag     = "REGEX";
        out.display = raw.substr(6);
        if (!isInclude) {
            out.lightTint = {107, 79, 187, 255};
            out.darkTint  = {182, 157, 248, 255};
        }
    } else {
        out.tag     = "RULE";
        out.display = raw;
        if (!isInclude) {
            out.lightTint = {92, 100, 112, 255};
            out.darkTint  = {168, 176, 188, 255};
        }
    }
    return out;
}

bool renderFilterRuleCell(const velo::ListView::CellDraw& draw, const std::string& rawRule, bool isInclude) {
    const float sc       = draw.ctx.scale;
    const bool dark      = draw.ctx.theme.isDark;
    const auto parsed    = describeFilterRule(rawRule, isInclude);
    const SDL_Color tint = dark ? parsed.darkTint : parsed.lightTint;
    const SDL_Color base = dark ? SDL_Color{44, 44, 44, 255} : SDL_Color{255, 255, 255, 255};
    TTF_Font* font       = draw.ctx.captionFont ? draw.ctx.captionFont : draw.ctx.font;
    TTF_Font* tagFont    = (draw.ctx.styleFonts && draw.ctx.styleFonts(velo::TextStyle::CaptionStrong))
                               ? draw.ctx.styleFonts(velo::TextStyle::CaptionStrong)
                               : font;

    // 1. Semantic type pill (EXT / NAME / PATH / REGEX)
    const int tagW = velo::scaled(48, sc);
    const int tagH = std::max(velo::scaled(15, sc), draw.rect.h - velo::scaled(6, sc));
    const SDL_Rect tagRect{draw.rect.x + velo::scaled(6, sc), draw.rect.y + (draw.rect.h - tagH) / 2, tagW, tagH};
    const SDL_Color pillBg  = blendOver(base, tint, dark ? 0.22f : 0.13f);
    const SDL_Color pillBdr = {tint.r, tint.g, tint.b, static_cast<Uint8>(dark ? 110 : 85)};
    velo::fillRoundedRectWithBorder(draw.ctx.renderer, tagRect, velo::scaled(4, sc), pillBg, pillBdr,
                                    std::max(1, velo::scaled(1, sc)));
    drawClippedText(draw.ctx, tagFont, parsed.tag, tint, tagRect, true);

    // 2. Right-aligned inline remove 'X' button affordance
    const int rmBoxSz = velo::scaled(16, sc);
    const int rmX     = draw.rect.x + draw.rect.w - rmBoxSz - velo::scaled(6, sc);
    const SDL_Rect rmRect{rmX, draw.rect.y + (draw.rect.h - rmBoxSz) / 2, rmBoxSz, rmBoxSz};
    const int xPad = velo::scaled(4, sc);
    SDL_Color xCol = draw.ctx.theme.textSecondary;
    xCol.a         = draw.selected ? 220 : 145;
    velo::drawGlyph(draw.ctx.renderer, velo::Glyph::Cross,
                    {rmRect.x + xPad, rmRect.y + xPad, rmRect.w - xPad * 2, rmRect.h - xPad * 2}, xCol);

    // 3. Clean readable pattern text
    const int textX = tagRect.x + tagRect.w + velo::scaled(8, sc);
    const int textW = (rmRect.x - velo::scaled(6, sc)) - textX;
    if (textW > 4) {
        drawClippedText(draw.ctx, font, parsed.display, draw.ctx.theme.textPrimary,
                        {textX, draw.rect.y, textW, draw.rect.h}, false);
    }
    return true;
}

// Slim vertical hairline between filter chip groups
class ChipDivider : public velo::Widget {
public:
    void render(velo::RenderContext& ctx) override {
        if (bounds.w <= 0 || bounds.h <= 0) return;
        const int pad = velo::scaled(5, ctx.scale);
        const int cx  = bounds.x + bounds.w / 2;
        const SDL_Color& col = ctx.theme.menuBarLine;
        SDL_SetRenderDrawBlendMode(ctx.renderer, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(ctx.renderer, col.r, col.g, col.b, col.a);
        velo::fillRect(ctx.renderer, {cx, bounds.y + pad, std::max(1, velo::scaled(1, ctx.scale)),
                                      std::max(1, bounds.h - pad * 2)});
    }

protected:
    SDL_Point measureContent(const velo::LayoutContext& ctx, SDL_Point) override {
        return {velo::scaled(7, ctx.scale), velo::scaled(28, ctx.scale)};
    }
};

// Subtle 1 px horizontal hairline separator inside cards
class HDivider : public velo::Widget {
public:
    void render(velo::RenderContext& ctx) override {
        if (bounds.w <= 0 || bounds.h <= 0) return;
        SDL_Color col = ctx.theme.menuBarLine;
        col.a         = ctx.theme.isDark ? 90 : 120;
        SDL_SetRenderDrawBlendMode(ctx.renderer, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(ctx.renderer, col.r, col.g, col.b, col.a);
        velo::fillRect(ctx.renderer, {bounds.x, bounds.y, bounds.w, std::max(1, velo::scaled(1, ctx.scale))});
    }

protected:
    SDL_Point measureContent(const velo::LayoutContext& ctx, SDL_Point) override {
        return {0, std::max(1, velo::scaled(1, ctx.scale))};
    }
};

void openDirectoryInShell(const std::string& path) {
    if (path.empty()) return;
#ifdef _WIN32
    int needed = MultiByteToWideChar(CP_UTF8, 0, path.data(), static_cast<int>(path.size()), nullptr, 0);
    if (needed <= 0) return;
    std::wstring w(needed, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path.data(), static_cast<int>(path.size()), w.data(), needed);
    ShellExecuteW(nullptr, L"open", w.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#endif
}

void revealInExplorer(const std::string& rootDir, const std::string& relPath) {
    if (rootDir.empty()) return;
    std::string full = rootDir;
    std::replace(full.begin(), full.end(), '/', '\\');
    if (!relPath.empty()) {
        if (!full.empty() && full.back() != '\\' && full.back() != '/') full.push_back('\\');
        for (char c : relPath) full.push_back(c == '/' ? '\\' : c);
    }
#ifdef _WIN32
    std::string arg = "/select,\"" + full + "\"";
    int needed      = MultiByteToWideChar(CP_UTF8, 0, arg.data(), static_cast<int>(arg.size()), nullptr, 0);
    if (needed <= 0) return;
    std::wstring w(needed, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, arg.data(), static_cast<int>(arg.size()), w.data(), needed);
    ShellExecuteW(nullptr, L"open", L"explorer.exe", w.c_str(), nullptr, SW_SHOWNORMAL);
#else
    (void)full;
#endif
}

} // namespace

// A folder and all its children can be one planned action.
class TransferSummary : public velo::Widget {
public:
    void update(int activeItems, int64_t totalBytes) {
        std::string nextSel = std::to_string(activeItems) + (activeItems == 1 ? " action" : " actions");
        std::string nextBytes = formatBytes(totalBytes);
        if (nextSel != selText_ || nextBytes != bytesText_ || hasActive_ != (activeItems > 0)) {
            selText_   = std::move(nextSel);
            bytesText_ = std::move(nextBytes);
            hasActive_ = (activeItems > 0);
            invalidate(true);
        }
    }

    void render(velo::RenderContext& ctx) override {
        if (bounds.w <= 0 || bounds.h <= 0) return;
        const float sc    = ctx.scale;
        const auto& theme = ctx.theme;
        const bool dark   = theme.isDark;
        TTF_Font* regFont = ctx.captionFont ? ctx.captionFont : ctx.font;
        TTF_Font* strFont = (ctx.styleFonts && ctx.styleFonts(velo::TextStyle::CaptionStrong))
                                ? ctx.styleFonts(velo::TextStyle::CaptionStrong)
                                : regFont;

        const SDL_Color cardBase = dark ? SDL_Color{44, 44, 44, 255} : SDL_Color{255, 255, 255, 255};
        const SDL_Color pillFill =
            blendOver(cardBase, dark ? SDL_Color{255, 255, 255, 255} : SDL_Color{0, 0, 0, 255}, dark ? 0.05f : 0.03f);
        const SDL_Color pillBdr = dark ? SDL_Color{255, 255, 255, 28} : SDL_Color{0, 0, 0, 24};
        velo::fillRoundedRectWithBorder(ctx.renderer, bounds, velo::scaled(6, sc), pillFill, pillBdr,
                                        std::max(1, velo::scaled(1, sc)));

        int sw = 0, sh = 0, bw = 0, bh = 0;
        if (regFont) TTF_GetStringSize(regFont, selText_.data(), selText_.size(), &sw, &sh);
        if (strFont) TTF_GetStringSize(strFont, bytesText_.data(), bytesText_.size(), &bw, &bh);

        const int padX = velo::scaled(10, sc);
        const int gap  = velo::scaled(9, sc);
        const int xSel = bounds.x + padX;
        drawClippedText(ctx, regFont, selText_, theme.textSecondary, {xSel, bounds.y, sw + 2, bounds.h}, false);

        const int xDiv = xSel + sw + gap;
        const int padY = velo::scaled(6, sc);
        SDL_SetRenderDrawBlendMode(ctx.renderer, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(ctx.renderer, theme.menuBarLine.r, theme.menuBarLine.g, theme.menuBarLine.b,
                               theme.menuBarLine.a);
        velo::fillRect(ctx.renderer,
                       {xDiv, bounds.y + padY, std::max(1, velo::scaled(1, sc)), std::max(1, bounds.h - padY * 2)});

        const int xBytes = xDiv + gap;
        SDL_Color bytesCol = hasActive_ ? theme.textPrimary : theme.textSecondary;
        drawClippedText(ctx, strFont, bytesText_, bytesCol,
                        {xBytes, bounds.y, std::max(0, bounds.x + bounds.w - padX - xBytes), bounds.h}, false);
    }

protected:
    SDL_Point measureContent(const velo::LayoutContext& ctx, SDL_Point) override {
        const float sc    = ctx.scale;
        TTF_Font* regFont = ctx.chromeFont();
        TTF_Font* strFont = (ctx.styleFonts && ctx.styleFonts(velo::TextStyle::CaptionStrong))
                                ? ctx.styleFonts(velo::TextStyle::CaptionStrong)
                                : regFont;
        int sw = 0, sh = 0, bw = 0, bh = 0;
        if (regFont) TTF_GetStringSize(regFont, selText_.data(), selText_.size(), &sw, &sh);
        if (strFont) TTF_GetStringSize(strFont, bytesText_.data(), bytesText_.size(), &bw, &bh);
        const int totalW = velo::scaled(10, sc) * 2 + sw + velo::scaled(9, sc) * 2 + bw + velo::scaled(2, sc);
        return {totalW, velo::scaled(28, sc)};
    }

private:
    std::string selText_   = "0 items";
    std::string bytesText_ = "0 B";
    bool hasActive_        = false;
};

namespace {

// Keep time even when a single file or archive operation produces no events.
class SyncElapsed : public velo::Label {
public:
    SyncElapsed() : Label("") {
        setTextStyle(velo::TextStyle::CaptionStrong);
        setToolTip("Elapsed time across all folder pairs");
    }

    void setRunning(bool running) {
        setVisible(running);
        if (running) {
            start_ = SDL_GetTicks();
            tick(start_);
            startTicking();
        } else {
            next_ = 0;
        }
    }

    std::function<void()> onTick;

    Uint64 nextTick() const override { return next_; }
    bool tick(Uint64 now) override {
        const auto seconds = (now - start_) / 1000;
        next_ = now + 250; // More often than it changes: progress is sampled along with it
        std::ostringstream clock;
        clock << std::setfill('0');
        if (seconds >= 3600) clock << seconds / 3600 << ':';
        clock << std::setw(2) << seconds / 60 % 60 << ':' << std::setw(2) << seconds % 60;
        const bool changed = clock.str() != getText();
        if (changed) setText(clock.str());
        if (now > start_ && onTick) onTick();
        return changed;
    }

private:
    Uint64 start_ = 0, next_ = 0;
};

void registerCustomWidgets() {
    static bool registered = false;
    if (registered) return;
    registered = true;
    velo::UIFactory::registerElement(
        "SyncElapsed", [] { return std::make_unique<SyncElapsed>(); }, velo::ElementContent::None);
    velo::UIFactory::registerElement(
        "PaneDivider", [] { return std::make_unique<PaneDivider>(); }, velo::ElementContent::None);
    velo::UIFactory::registerElement(
        "InfoBadge", [] { return std::make_unique<InfoBadge>(); }, velo::ElementContent::None);
    velo::UIFactory::registerElement(
        "ChipDivider", [] { return std::make_unique<ChipDivider>(); }, velo::ElementContent::None);
    velo::UIFactory::registerElement(
        "HDivider", [] { return std::make_unique<HDivider>(); }, velo::ElementContent::None);
    velo::UIFactory::registerElement(
        "TransferSummary", [] { return std::make_unique<TransferSummary>(); }, velo::ElementContent::None);
    velo::UIFactory::registerElement(
        "SectionBadge", [] { return std::make_unique<SectionBadge>(); }, velo::ElementContent::None);
}

} // namespace

VeloSyncView::VeloSyncView(velo::Application& app)
    : app_(app), window_((registerCustomWidgets(), app.createWindow(kMainWindowMarkup))) {
    bindWidgets();
    wireEvents();
    configureDualPanes();
    configureOverviewList();
    updateModeIndicators();
}

std::shared_ptr<velo::Image> VeloSyncView::tryLoadIcon(const char* relativePath) const {
    try {
        return velo::loadIcon(relativePath);
    } catch (const std::exception&) {
        return nullptr;
    }
}

void VeloSyncView::bindWidgets() {
    btnCompare_   = window_.getById<velo::Button>("btnCompare");
    btnSettings_  = window_.getById<velo::IconButton>("btnSettings");
    btnFilter_    = window_.getById<velo::IconButton>("btnFilter");
    lblModeBadge_ = window_.getById<velo::Label>("lblModeBadge");
    txtSearch_    = window_.getById<velo::TextBox>("txtSearch");
    btnSync_      = window_.getById<velo::Button>("btnSync");
    btnAbort_     = window_.getById<velo::Button>("btnAbort");

    btnCfgNew_    = window_.getById<velo::IconButton>("btnCfgNew");
    btnCfgOpen_   = window_.getById<velo::IconButton>("btnCfgOpen");
    btnCfgSave_   = window_.getById<velo::IconButton>("btnCfgSave");
    btnCfgDelete_ = window_.getById<velo::IconButton>("btnCfgDelete");
    lvConfigs_    = window_.getById<velo::ListView>("lvConfigs");
    lvOverview_   = window_.getById<velo::ListView>("lvOverview");

    pnlPairs_        = window_.getById<velo::StackPanel>("pnlPairs");
    lvLeft_          = window_.getById<velo::ListView>("lvLeft");
    lvCenter_        = window_.getById<velo::ListView>("lvCenter");
    lvRight_         = window_.getById<velo::ListView>("lvRight");
    lblFooterLeft_   = window_.getById<velo::Label>("lblFooterLeft");
    lblFooterCenter_ = window_.getById<velo::Label>("lblFooterCenter");
    lblFooterRight_  = window_.getById<velo::Label>("lblFooterRight");
    unsavedNotice_   = window_.getById<velo::Grid>("unsavedNotice");
    btnSaveChanges_  = window_.getById<velo::Button>("btnSaveChanges");
    emptyPanel_      = window_.getById<velo::Border>("emptyPanel");
    emptyTitle_      = window_.getById<velo::Label>("emptyTitle");
    emptyHint_       = window_.getById<velo::Label>("emptyHint");
    planFooter_      = window_.getById<velo::Border>("planFooter");
    filterNotice_    = window_.getById<velo::Grid>("filterNotice");
    filterMessage_   = window_.getById<velo::Label>("filterMessage");
    btnShowAll_      = window_.getById<velo::Button>("btnShowAll");

    btnFilterLtoR_     = window_.getById<velo::FilterChip>("btnFilterLtoR");
    btnFilterRtoL_     = window_.getById<velo::FilterChip>("btnFilterRtoL");
    btnFilterConflict_ = window_.getById<velo::FilterChip>("btnFilterConflict");
    btnFilterDelete_   = window_.getById<velo::FilterChip>("btnFilterDelete");
    btnFilterExcluded_ = window_.getById<velo::FilterChip>("btnFilterExcluded");
    btnFilterEqual_    = window_.getById<velo::FilterChip>("btnFilterEqual");
    summaryStrip_      = window_.getById<TransferSummary>("summaryStrip");
    lblStatus_         = window_.getById<velo::Label>("lblStatus");
    progressBar_       = window_.getById<velo::ProgressBar>("progressBar");
    btnDetails_        = window_.getById<velo::Button>("btnDetails");
    btnReport_         = window_.getById<velo::Button>("btnReport");

    if (btnFilterLtoR_) {
        btnFilterLtoR_->iconRender = [](velo::RenderContext& ctx, const SDL_Rect& r, SDL_Color col) {
            drawFilledArrow(ctx.renderer, r, true, col, ctx.scale * 0.9f);
        };
    }
    if (btnFilterRtoL_) {
        btnFilterRtoL_->iconRender = [](velo::RenderContext& ctx, const SDL_Rect& r, SDL_Color col) {
            drawFilledArrow(ctx.renderer, r, false, col, ctx.scale * 0.9f);
        };
    }
    if (btnFilterConflict_) {
        btnFilterConflict_->iconRender = [](velo::RenderContext& ctx, const SDL_Rect& r, SDL_Color col) {
            SDL_SetRenderDrawBlendMode(ctx.renderer, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(ctx.renderer, col.r, col.g, col.b, col.a);
            const int cx = r.x + r.w / 2;
            const int w  = std::max(2, velo::scaled(2, ctx.scale));
            velo::fillRect(ctx.renderer, {cx - w / 2, r.y + velo::scaled(1, ctx.scale), w, velo::scaled(6, ctx.scale)});
            velo::fillRect(ctx.renderer, {cx - w / 2, r.y + velo::scaled(9, ctx.scale), w, w});
        };
    }
    if (btnFilterDelete_) {
        btnFilterDelete_->iconRender = [](velo::RenderContext& ctx, const SDL_Rect& r, SDL_Color col) {
            const int p = velo::scaled(2, ctx.scale);
            velo::drawGlyph(ctx.renderer, velo::Glyph::Cross, {r.x + p, r.y + p, r.w - p * 2, r.h - p * 2}, col);
        };
    }
    if (btnFilterExcluded_) {
        btnFilterExcluded_->iconRender = [](velo::RenderContext& ctx, const SDL_Rect& r, SDL_Color col) {
            const int p = velo::scaled(1, ctx.scale);
            SDL_Rect ring{r.x + p, r.y + p, r.w - p * 2, r.h - p * 2};
            velo::strokeRoundedRect(ctx.renderer, ring, ring.w / 2, col, std::max(1, velo::scaled(1, ctx.scale)));
            SDL_SetRenderDrawBlendMode(ctx.renderer, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(ctx.renderer, col.r, col.g, col.b, col.a);
            velo::drawLine(ctx.renderer, ring.x + velo::scaled(2, ctx.scale),
                           ring.y + ring.h - velo::scaled(3, ctx.scale),
                           ring.x + ring.w - velo::scaled(3, ctx.scale), ring.y + velo::scaled(2, ctx.scale));
        };
    }
    if (btnFilterEqual_) {
        btnFilterEqual_->iconRender = [](velo::RenderContext& ctx, const SDL_Rect& r, SDL_Color col) {
            SDL_SetRenderDrawBlendMode(ctx.renderer, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(ctx.renderer, col.r, col.g, col.b, col.a);
            const int cy  = r.y + r.h / 2;
            const int th  = std::max(1, velo::scaled(2, ctx.scale));
            const int off = velo::scaled(2, ctx.scale);
            const int pad = velo::scaled(1, ctx.scale);
            velo::fillRect(ctx.renderer, {r.x + pad, cy - off - th / 2, r.w - pad * 2, th});
            velo::fillRect(ctx.renderer, {r.x + pad, cy + off - th / 2, r.w - pad * 2, th});
        };
    }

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
    mnuComparison_ = window_.getById<velo::MenuItem>("mnuComparison");
    mnuReport_     = window_.getById<velo::MenuItem>("mnuReport");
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
    for (const char* id : {"chooseLeft", "chooseRight"}) {
        auto* button = window_.getById<velo::Button>(id);
        button->setIcon(tryLoadIcon("icons/folder.svg"));
        button->setMonochromeIcon(true);
    }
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
    if (btnSync_) btnSync_->onClick = [this]() { requestSync(); };
    if (mnuSync_) mnuSync_->onClick = [this]() { requestSync(); };
    btnShowAll_->onClick = [this]() { showAllChanges(); };
    window_.getById<velo::Button>("chooseLeft")->onClick = [this]() {
        if (!pairWidgets_.empty()) pairWidgets_.front().btnBrowseL->click();
    };
    window_.getById<velo::Button>("chooseRight")->onClick = [this]() {
        if (!pairWidgets_.empty()) pairWidgets_.front().btnBrowseR->click();
    };
    window_.getById<velo::MenuItem>("mnuShowAll")->onClick = btnShowAll_->onClick;
    window_.getById<velo::MenuItem>("mnuSearch")->onClick = [this]() {
        if (window_.setFocus(txtSearch_)) txtSearch_->selectAll();
    };
    window_.onKeyDown = [this](const SDL_KeyboardEvent& key) {
        if (key.key != SDLK_ESCAPE || window_.focusedWidget() != txtSearch_) return false;
        if (!busy_ && onFiltersChanged && !filters_.searchText.empty()) {
            auto next = filters_;
            next.searchText.clear();
            onFiltersChanged(next);
        }
        return true;
    };
    if (btnAbort_) btnAbort_->onClick = [this]() { if (onAbort) onAbort(); };
    if (mnuAbort_) mnuAbort_->onClick = [this]() { if (onAbort) onAbort(); };
    if (auto* elapsed = window_.getById<SyncElapsed>("syncElapsed")) {
        elapsed->onTick = [this]() { if (onBusyTick) onBusyTick(); };
    }
    btnDetails_->onClick = [this]() {
        progressWindow_.open();
        btnDetails_->setVisible(false);
    };
    progressWindow_.onPause  = [this](bool pause) { if (onPause) onPause(pause); };
    progressWindow_.onStop   = [this]() { if (onAbort) onAbort(); };
    progressWindow_.onClosed = [this]() { btnDetails_->setVisible(window_.isOpen()); };
    window_.onClosed         = [this]() {
        closed_ = true;
        progressWindow_.update(nullptr);
    };
    if (btnSettings_) btnSettings_->onClick = [this]() { openSettingsDialog(); };
    if (mnuSettings_) mnuSettings_->onClick = [this]() { openSettingsDialog(); };
    if (btnFilter_) btnFilter_->onClick = [this]() { openFilterDialog(); };
    if (mnuFilters_) mnuFilters_->onClick = [this]() { openFilterDialog(); };
    if (mnuComparison_) mnuComparison_->onClick = [this]() { openComparisonDialog(); };

    // Configuration panel & File menu
    if (btnCfgNew_) btnCfgNew_->onClick = [this]() { if (onNewConfig) onNewConfig(); };
    if (mnuNewCfg_) mnuNewCfg_->onClick = [this]() { if (onNewConfig) onNewConfig(); };
    if (btnCfgOpen_) btnCfgOpen_->onClick = [this]() { if (onRefreshConfigs) onRefreshConfigs(); };
    if (btnCfgSave_) btnCfgSave_->onClick = [this]() { if (onSaveConfig) onSaveConfig(); };
    btnSaveChanges_->onClick = btnCfgSave_->onClick;
    if (mnuSaveCfg_) mnuSaveCfg_->onClick = [this]() { if (onSaveConfig) onSaveConfig(); };
    if (mnuSaveCfgAs_) mnuSaveCfgAs_->onClick = [this]() { showSaveConfigDialog(activeConfig_, ""); };
    if (btnCfgDelete_) btnCfgDelete_->onClick = confirmDeleteConfig;
    if (mnuDelCfg_) mnuDelCfg_->onClick = confirmDeleteConfig;
    if (mnuExit_) mnuExit_->onClick = [this]() { if (window_.onCloseRequested()) window_.close(); };
    window_.onCloseRequested = [this]() { return !onCloseRequested || onCloseRequested(); };

    // Action menu
    if (mnuLtoR_) mnuLtoR_->onClick = [fireDir]() { fireDir("left_to_right"); };
    if (mnuRtoL_) mnuRtoL_->onClick = [fireDir]() { fireDir("right_to_left"); };
    if (mnuMerge_) mnuMerge_->onClick = [fireDir]() { fireDir("merge"); };
    if (mnuSkip_) mnuSkip_->onClick = [fireDir]() { fireDir("skip"); };
    if (mnuRevert_) mnuRevert_->onClick = [fireDir]() { fireDir("revert"); };
    if (mnuDiff_) mnuDiff_->onClick = fireDiff;
    if (mnuIgnorePath_) mnuIgnorePath_->onClick = [fireIgnore]() { fireIgnore("path"); };

    btnReport_->onClick = [this]() { openReport(); };
    mnuReport_->onClick = [this]() { openReport(); };

    // Theme menu
    if (mnuThemeSys_) mnuThemeSys_->onClick = [this]() { app_.followSystemTheme(); };
    if (mnuThemeLight_) mnuThemeLight_->onClick = [this]() { app_.setTheme(velo::Theme::light()); };
    if (mnuThemeDark_) mnuThemeDark_->onClick = [this]() { app_.setTheme(velo::Theme::dark()); };

    // Saved jobs list
    if (lvConfigs_) {
        lvConfigs_->cellText = [this](size_t row, int) -> std::string_view {
            if (row >= configs_.size()) return {};
            if (!caps_.unsaved || configs_[row].name != activeConfig_) return configs_[row].name;
            markedConfig_ = activeConfig_ + "*";
            return markedConfig_;
        };
        lvConfigs_->rowToolTip = [this](size_t row) -> std::string_view {
            if (row >= configs_.size()) return {};
            if (!configs_[row].guiCompatible) return "Command line only. Select it to see why.";
            if (configs_[row].isBlankDefault()) return "Empty default configuration. Choose two folders to get started.";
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

    // Overview folder selection handled in configureOverviewList()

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
        if (btnFilterEqual_) next.showEqual = btnFilterEqual_->isChecked();
        onFiltersChanged(next);
    };
    if (txtSearch_) txtSearch_->onTextChanged = emitFilters;
    if (btnFilterLtoR_) btnFilterLtoR_->onClick = emitFilters;
    if (btnFilterRtoL_) btnFilterRtoL_->onClick = emitFilters;
    if (btnFilterConflict_) btnFilterConflict_->onClick = emitFilters;
    if (btnFilterDelete_) btnFilterDelete_->onClick = emitFilters;
    if (btnFilterExcluded_) btnFilterExcluded_->onClick = emitFilters;
    if (btnFilterEqual_) btnFilterEqual_->onClick = emitFilters;

    // Drag-and-drop folders from OS Explorer onto path fields or left/right panes
    window_.onFileDropped = [this](const std::string& path, SDL_Point at) { handleFileDrop(path, at); };
}

void VeloSyncView::configureDualPanes() {
    auto attachContextMenu = [this](velo::ListView* lv) {
        if (!lv) return;
        auto menu = std::make_unique<velo::ContextMenu>();
        auto add  = [&](const char* hdr, std::function<void()> fn) -> velo::MenuItem* {
            auto item     = std::make_unique<velo::MenuItem>(hdr);
            item->onClick = std::move(fn);
            return menu->addItem(std::move(item));
        };
        auto fireDir = [this](const char* dir) {
            auto sel = selectedVisibleRows();
            if (!sel.empty() && onSetDirection) onSetDirection(sel, dir);
        };

        auto* miLtoR   = add("Copy _Left to Right", [fireDir]() { fireDir("left_to_right"); });
        auto* miRtoL   = add("Copy _Right to Left", [fireDir]() { fireDir("right_to_left"); });
        auto* miMerge  = add("_Merge", [fireDir]() { fireDir("merge"); });
        auto* miRevert = add("Re_vert to Default", [fireDir]() { fireDir("revert"); });
        menu->addItem(velo::MenuItem::separator());

        auto excludeFilterItem = std::make_unique<velo::MenuItem>("Exclude via _filter");
        excludeFilterItem->setIcon(tryLoadIcon("icons/filter.svg"));
        excludeFilterItem->setIconMonochrome(true);
        auto* miExcludeFilter = menu->addItem(std::move(excludeFilterItem));

        auto* miExcludeTemp = add("Exclude _temporarily", [this, lv]() {
            auto sel = selectedVisibleRows();
            if (sel.size() > 1 && onSetDirection) {
                bool anyChecked = false;
                for (size_t r : sel) {
                    if (r < rows_.size() && rows_[r].checkable && rows_[r].checked) {
                        anyChecked = true;
                        break;
                    }
                }
                onSetDirection(sel, anyChecked ? "skip" : "revert");
            } else if (auto r = lv->contextRow() ? lv->contextRow() : primarySelectedRow(); r && onToggleItemCheck) {
                onToggleItemCheck(*r);
            }
        });
        miExcludeTemp->setShortcut("Ctrl+K");

        menu->addItem(velo::MenuItem::separator());
        auto* miDiff = add("Show _Diff...", [this, lv]() {
            if (auto r = lv->contextRow() ? lv->contextRow() : primarySelectedRow(); r && onDiffItem) onDiffItem(*r);
        });
        menu->addItem(velo::MenuItem::separator());
        auto* miRevealL = add("Reveal in Explorer (Left)", [this, lv]() {
            if (auto r = lv->contextRow() ? lv->contextRow() : primarySelectedRow(); r && *r < rows_.size()) {
                const auto& row = rows_[*r];
                if (row.pairIndex >= 0 && static_cast<size_t>(row.pairIndex) < pairs_.size()) {
                    revealInExplorer(resolvedPairs_[row.pairIndex].left, row.leftPath.empty() ? row.relPath : row.leftPath);
                }
            }
        });
        auto* miRevealR = add("Reveal in Explorer (Right)", [this, lv]() {
            if (auto r = lv->contextRow() ? lv->contextRow() : primarySelectedRow(); r && *r < rows_.size()) {
                const auto& row = rows_[*r];
                if (row.pairIndex >= 0 && static_cast<size_t>(row.pairIndex) < pairs_.size()) {
                    revealInExplorer(resolvedPairs_[row.pairIndex].right, row.rightPath.empty() ? row.relPath : row.rightPath);
                }
            }
        });
        auto* miCopyPath = add("Copy Relative Path", [this, lv]() {
            if (auto r = lv->contextRow() ? lv->contextRow() : primarySelectedRow();
                r && *r < rows_.size() && !rows_[*r].relPath.empty()) {
                SDL_SetClipboardText(rows_[*r].relPath.c_str());
            }
        });

        menu->onOpening = [this, lv, miLtoR, miRtoL, miMerge, miRevert, miExcludeFilter, miExcludeTemp, miDiff,
                           miRevealL, miRevealR, miCopyPath](velo::Widget&) {
            auto rOpt = lv->contextRow();
            if (!rOpt || *rOpt >= rows_.size()) rOpt = primarySelectedRow();
            const bool hasRow    = rOpt.has_value() && *rOpt < rows_.size();
            const DualPaneRow* r = hasRow ? &rows_[*rOpt] : nullptr;
            const bool isFolder  = r && (r->isFolderHeader || r->leftType == "dir" || r->rightType == "dir");
            const bool canAct    = caps_.reviewing && !busy_ && r && !r->isEqual && r->checkable;
            const bool canDir    = canAct && !r->isSyntheticGroup;
            const bool canDiff   = canAct && !isFolder && r->leftExists && r->rightExists && stats_.pairCount == 1;

            miLtoR->setEnabled(canDir);
            miRtoL->setEnabled(canDir);
            miMerge->setEnabled(canDir);
            miRevert->setEnabled(canAct);

            miExcludeTemp->setEnabled(canAct);
            if (r && r->checkable && !r->checked) {
                miExcludeTemp->setHeader("Include _temporarily");
            } else {
                miExcludeTemp->setHeader("Exclude _temporarily");
            }

            // Build FreeFileSync-style concrete filter choices for the right-clicked item
            std::vector<std::unique_ptr<velo::MenuItem>> filterChoices;
            if (caps_.reviewing && !busy_ && r && !r->relPath.empty()) {
                const size_t rowIdx      = *rOpt;
                const std::string rel    = r->relPath;
                size_t slash             = rel.rfind('/');
                std::string baseName     = (slash == std::string::npos) ? rel : rel.substr(slash + 1);
                std::string winRel       = rel;
                for (char& ch : winRel) {
                    if (ch == '/') ch = '\\';
                }

                // 1. Extension filter — ONLY for files that actually have an extension (never folders)
                if (!isFolder && !baseName.empty()) {
                    size_t dot = baseName.rfind('.');
                    if (dot != std::string::npos && dot > 0 && dot + 1 < baseName.size()) {
                        std::string ext = baseName.substr(dot);
                        auto mi         = std::make_unique<velo::MenuItem>("");
                        mi->setText("*" + ext);
                        mi->onClick = [this, rowIdx]() {
                            if (onIgnoreItem) onIgnoreItem(rowIdx, "ext");
                        };
                        filterChoices.push_back(std::move(mi));
                    }
                }

                // 2. Match any file/folder with this name anywhere
                if (!baseName.empty()) {
                    auto mi = std::make_unique<velo::MenuItem>("");
                    mi->setText(isFolder ? ("*\\" + baseName + "\\") : ("*\\" + baseName));
                    mi->onClick = [this, rowIdx]() {
                        if (onIgnoreItem) onIgnoreItem(rowIdx, "name");
                    };
                    filterChoices.push_back(std::move(mi));
                }

                // 3. Match this exact relative path
                {
                    auto mi = std::make_unique<velo::MenuItem>("");
                    mi->setText(isFolder ? ("\\" + winRel + "\\") : ("\\" + winRel));
                    mi->onClick = [this, rowIdx]() {
                        if (onIgnoreItem) onIgnoreItem(rowIdx, "path");
                    };
                    filterChoices.push_back(std::move(mi));
                }
            }
            miExcludeFilter->setItems(std::move(filterChoices));
            miExcludeFilter->setEnabled(miExcludeFilter->hasSubmenu());

            miDiff->setEnabled(canDiff);
            miRevealL->setEnabled(r && r->leftExists);
            miRevealR->setEnabled(r && r->rightExists);
            miCopyPath->setEnabled(r && !r->relPath.empty());
        };

        lv->setContextMenu(std::move(menu));
    };

    attachContextMenu(lvLeft_);
    attachContextMenu(lvCenter_);
    attachContextMenu(lvRight_);

    // Left spreadsheet pane (Col 0 = grouped Relative Path w/ icon, Col 1 = Size, Col 2 = Modified)
    if (lvLeft_) {
        lvLeft_->cellText = [this](size_t row, int col) -> std::string_view {
            if (row >= rows_.size() || !rows_[row].leftExists) return {};
            const auto& r = rows_[row];
            switch (col) {
            case 0: return r.leftName;
            case 1: return r.leftSize;
            case 2: return r.leftDate;
            default: return {};
            }
        };
        lvLeft_->cellRender = [this](const velo::ListView::CellDraw& draw) {
            if (draw.column == 0) return renderPathCell(draw, true);
            return false;
        };
        lvLeft_->cellStyle = [this](size_t row, int) {
            velo::ListView::CellStyle st;
            if (row < rows_.size()) {
                const auto& r = rows_[row];
                st.dimmed     = r.dimmed || !r.leftExists;
                if (r.isFolderHeader && r.leftTint != RowVisualKind::Rename) {
                    const bool dark = window_.theme().isDark;
                    st.background   = dark ? SDL_Color{255, 255, 255, 16} : SDL_Color{0, 0, 0, 12};
                } else if (r.leftExists && r.leftTint != RowVisualKind::Normal) {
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
        lvLeft_->onItemInvoked      = [this](size_t row) {
            if (row < rows_.size() && rows_[row].expandable) toggleExpanded(row);
            else if (onDiffItem) onDiffItem(row);
        };
        lvLeft_->onItemPressed      = [this](const velo::ListView::ItemPress& press) {
            if (press.column != 0 || press.row >= rows_.size() || !rows_[press.row].expandable) return false;
            const SDL_Rect cell  = lvLeft_->cellRect(press.row, 0);
            const SDL_Rect arrow = expanderRect(rows_[press.row], cell, window_.scale());
            if (press.at.x < cell.x || press.at.x >= arrow.x + arrow.w) return false;
            toggleExpanded(press.row);
            return true;
        };
    }

    // Center interactive Checkbox + Comparison Reason + Colored Directional Arrow pane
    if (lvCenter_) {
        lvCenter_->cellRender = [this](const velo::ListView::CellDraw& draw) {
            return renderCenterActionCell(draw);
        };
        lvCenter_->cellStyle = [this](size_t row, int) {
            velo::ListView::CellStyle st;
            if (row < rows_.size() && rows_[row].isFolderHeader) {
                const bool dark = window_.theme().isDark;
                st.background   = dark ? SDL_Color{255, 255, 255, 16} : SDL_Color{0, 0, 0, 12};
            }
            return st;
        };
        lvCenter_->rowToolTip = [this](size_t row) -> std::string_view {
            return row < rows_.size() ? std::string_view(rows_[row].tooltip) : std::string_view{};
        };
        lvCenter_->onItemPressed = [this](const velo::ListView::ItemPress& press) {
            if (press.row >= rows_.size() || rows_[press.row].insideRename ||
                (rows_[press.row].isSubItem && !rows_[press.row].checkable)) return false;
            SDL_Rect cell = lvCenter_->cellRect(press.row, 0);
            int splitX    = cell.x + (cell.w * 28) / 100;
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
            case 0: return r.rightName;
            case 1: return r.rightSize;
            case 2: return r.rightDate;
            default: return {};
            }
        };
        lvRight_->cellRender = [this](const velo::ListView::CellDraw& draw) {
            if (draw.column == 0) return renderPathCell(draw, false);
            return false;
        };
        lvRight_->cellStyle = [this](size_t row, int) {
            velo::ListView::CellStyle st;
            if (row < rows_.size()) {
                const auto& r = rows_[row];
                st.dimmed     = r.dimmed || !r.rightExists;
                if (r.isFolderHeader && r.rightTint != RowVisualKind::Rename) {
                    const bool dark = window_.theme().isDark;
                    st.background   = dark ? SDL_Color{255, 255, 255, 16} : SDL_Color{0, 0, 0, 12};
                } else if (r.rightExists && r.rightTint != RowVisualKind::Normal) {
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
        lvRight_->onItemInvoked      = [this](size_t row) {
            if (row < rows_.size() && rows_[row].expandable) toggleExpanded(row);
            else if (onDiffItem) onDiffItem(row);
        };
        lvRight_->onItemPressed      = [this](const velo::ListView::ItemPress& press) {
            if (press.column != 0 || press.row >= rows_.size() || !rows_[press.row].expandable) return false;
            const SDL_Rect cell  = lvRight_->cellRect(press.row, 0);
            const SDL_Rect arrow = expanderRect(rows_[press.row], cell, window_.scale());
            if (press.at.x < cell.x || press.at.x >= arrow.x + arrow.w) return false;
            toggleExpanded(press.row);
            return true;
        };
    }
}

void VeloSyncView::configureOverviewList() {
    if (!lvOverview_) return;
    lvOverview_->cellText = [this](size_t row, int col) -> std::string_view {
        if (row >= overviewRows_.size()) return {};
        const auto& o = overviewRows_[row];
        switch (col) {
        case 0: return o.name;
        case 1: return o.pctText;
        case 2: return o.itemsText;
        case 3: return o.sizeText;
        default: return {};
        }
    };
    lvOverview_->rowIcon = [this](size_t row, int) -> std::shared_ptr<const velo::Image> {
        if (row >= overviewRows_.size()) return nullptr;
        return overviewRows_[row].isFilesGroup ? shellIcons_.genericFileIcon() : shellIcons_.folderIcon();
    };
    lvOverview_->rowNode = [this](size_t row) {
        velo::ListView::RowNode node;
        if (row >= overviewRows_.size()) return node;
        node.level      = overviewRows_[row].depth;
        node.expandable = overviewRows_[row].expandable;
        node.expanded   = overviewRows_[row].expanded;
        return node;
    };
    lvOverview_->onExpandRequested = [this](size_t row, bool expand) {
        if (row < overviewRows_.size()) expandOverviewFolder(std::string(overviewRows_[row].key), expand);
    };
    lvOverview_->cellRender = [this](const velo::ListView::CellDraw& draw) {
        return draw.column == 1 && renderOverviewCell(draw);
    };
    lvOverview_->rowToolTip = [this](size_t row) -> std::string_view {
        if (row >= overviewRows_.size()) return {};
        return overviewRows_[row].toolTip;
    };
    lvOverview_->onSelectionChanged = [this]() {
        const auto& ranges = lvOverview_->selectedRanges();
        if (ranges.empty() || ranges.front().first >= overviewRows_.size()) return;
        overviewSelected_ = overviewRows_[ranges.front().first].key;
        if (onOverviewFolderSelected) onOverviewFolderSelected(std::string(overviewSelected_));
    };
}

void VeloSyncView::updateModeIndicators() {
    if (lblModeBadge_) {
        std::string txt = syncModeLabel(settings_.syncMode);
        if (settings_.compareBy == CompareBy::TimeSize) txt += "  |  Time and size";
        else if (settings_.compareBy == CompareBy::Content) txt += "  |  File content";
        if (!settings_.timeShift.empty()) txt += "  |  Time shift " + settings_.timeShift;
        if (!settings_.syncTimes) txt += "  |  No timestamps";
        if (settings_.ignoreArchives) txt += "  |  No archive";
        if (settings_.openEachFile) txt += "  |  Each file checked";
        if (settings_.parallelReads == ParallelReads::Off) txt += "  |  No parallel reads";
        else if (settings_.parallelReads == ParallelReads::Forced) txt += "  |  Parallel reads forced";
        if (settings_.hasSizeFilter()) txt += "  |  Size filter";
        if (settings_.hasTimeFilter()) txt += "  |  Time filter";
        lblModeBadge_->setText(txt);
    }
    if (btnSync_) {
        std::string tip = std::string("Start synchronization (F9) — ") + syncModeLabel(settings_.syncMode);
        btnSync_->setToolTip(tip);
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

SDL_Rect VeloSyncView::expanderRect(const DualPaneRow& row, const SDL_Rect& cell, float scale) const {
    const bool numberPair = pairs_.size() > 1 && !row.isSyntheticGroup;
    return {cell.x + velo::scaled(3 + row.indentDepth * 18 + (numberPair ? 22 : 0), scale), cell.y,
            velo::scaled(16, scale), cell.h};
}

void VeloSyncView::toggleExpanded(size_t row) {
    if (!onToggleExpanded) return;
    const int y = lvRight_ ? lvRight_->offset().y : 0;
    onToggleExpanded(row); // Replaces the rows. This one keeps its place
    if (row >= rows_.size()) return;
    syncingSelection_ = true;
    for (velo::ListView* lv : {lvLeft_, lvCenter_, lvRight_}) {
        if (!lv) continue;
        lv->setSelection({{row, row}});
        lv->setFocusedRow(row);
    }
    syncingSelection_ = false;
    if (lvRight_) lvRight_->scrollTo(lvRight_->offset().x, y, velo::ScrollViewer::Scroll::Jump);
    syncScrollFrom(lvRight_);
    if (onSelectionChanged) onSelectionChanged(selectedVisibleRows());
}

bool VeloSyncView::renderPathCell(const velo::ListView::CellDraw& draw, bool isLeft) const {
    if (draw.row >= rows_.size()) return false;
    const DualPaneRow& r = rows_[draw.row];
    const float sc       = draw.ctx.scale;
    const int iconPx     = velo::scaled(15, sc);
    const bool numberPair = pairs_.size() > 1 && !r.isSyntheticGroup;
    const int indentPx   = velo::scaled(6 + r.indentDepth * 18 + (numberPair ? 22 : 0), sc);
    const int cy         = draw.rect.y + draw.rect.h / 2;

    const bool exists            = isLeft ? r.leftExists : r.rightExists;
    const bool otherExists       = isLeft ? r.rightExists : r.leftExists;
    const std::string& name      = isLeft ? r.leftName : r.rightName;
    const std::string& type      = isLeft ? r.leftType : r.rightType;
    const std::string& otherName = isLeft ? r.rightName : r.leftName;
    const std::string& otherType = isLeft ? r.rightType : r.leftType;

    // Draw crisp native file/folder icon (or faint ghost icon on empty target side like FreeFileSync)
    int iconX = draw.rect.x + indentPx;
    if (r.expandable) {
        const SDL_Rect arrow = expanderRect(r, draw.rect, sc);
        const int size       = velo::scaled(10, sc);
        velo::drawGlyph(draw.ctx.renderer, r.expanded ? velo::Glyph::ChevronDown : velo::Glyph::ChevronRight,
                        {arrow.x + (arrow.w - size) / 2, cy - size / 2, size, size}, draw.ctx.theme.textSecondary);
        iconX = arrow.x + arrow.w;
    }
    const SDL_Rect iconRect{iconX, cy - iconPx / 2, iconPx, iconPx};

    if (exists) {
        if (numberPair) {
            const SDL_Rect slot{draw.rect.x, draw.rect.y, velo::scaled(26, sc), draw.rect.h};
            drawClippedText(draw.ctx, draw.ctx.captionFont, "#" + std::to_string(r.pairIndex + 1),
                            draw.ctx.theme.textSecondary, slot, true);
        }
        if (auto img = shellIcons_.iconFor(type, name)) {
            img->draw(draw.ctx.renderer, iconRect, r.dimmed ? 120 : 255);
        }
        TTF_Font* font = nullptr;
        if (r.isFolderHeader && draw.ctx.styleFonts) {
            font = draw.ctx.styleFonts(velo::TextStyle::CaptionStrong);
        }
        if (!font) font = draw.ctx.captionFont ? draw.ctx.captionFont : draw.ctx.font;

        SDL_Color textColor = (r.dimmed || !draw.enabled) ? draw.ctx.theme.textDisabled : draw.ctx.theme.textPrimary;
        const int textX     = iconX + iconPx + velo::scaled(5, sc);
        const int textW     = (draw.rect.x + draw.rect.w - velo::scaled(4, sc)) - textX;
        if (textW > 4) {
            drawClippedText(draw.ctx, font, name, textColor, {textX, draw.rect.y, textW, draw.rect.h}, false);
        }
        int nameW = 0, nameH = 0;
        if (!r.folderNote.empty() && TTF_GetStringSize(font, name.data(), name.size(), &nameW, &nameH)) {
            const int gap = velo::scaled(8, sc);
            drawClippedText(draw.ctx, draw.ctx.captionFont ? draw.ctx.captionFont : font, r.folderNote,
                            r.dimmed ? draw.ctx.theme.textDisabled : draw.ctx.theme.textSecondary,
                            {textX + nameW + gap, draw.rect.y, textW - nameW - gap, draw.rect.h}, false);
        }
    } else if (otherExists) {
        // Faint ghost placeholder icon aligned horizontally with the opposite side
        if (auto img = shellIcons_.iconFor(otherType, otherName)) {
            img->draw(draw.ctx.renderer, iconRect, 68);
        }
    }
    return true;
}

bool VeloSyncView::renderOverviewCell(const velo::ListView::CellDraw& draw) const {
    if (draw.row >= overviewRows_.size()) return false;
    const OverviewRow& o = overviewRows_[draw.row];
    const float sc       = draw.ctx.scale;
    const auto& theme    = draw.ctx.theme;
    const bool dark      = theme.isDark;
    TTF_Font* font       = draw.ctx.captionFont ? draw.ctx.captionFont : draw.ctx.font;

    // FreeFileSync-style inline percentage bar
    const int padX = velo::scaled(3, sc);
    const int padY = velo::scaled(2, sc);
    const SDL_Rect bar{draw.rect.x + padX, draw.rect.y + padY, std::max(4, draw.rect.w - padX * 2),
                       std::max(4, draw.rect.h - padY * 2)};
    SDL_SetRenderDrawBlendMode(draw.ctx.renderer, SDL_BLENDMODE_BLEND);
    SDL_Color trackBg  = dark ? SDL_Color{255, 255, 255, 16} : SDL_Color{0, 0, 0, 10};
    SDL_Color trackBdr = dark ? SDL_Color{255, 255, 255, 40} : SDL_Color{0, 0, 0, 32};
    velo::fillRoundedRectWithBorder(draw.ctx.renderer, bar, velo::scaled(2, sc), trackBg, trackBdr, 1);

    int fillW = static_cast<int>(std::round(static_cast<double>(bar.w - 2) * std::clamp(o.sizePercent / 100.0, 0.0, 1.0)));
    if (fillW > 0) {
        SDL_Color fillCol = dark ? SDL_Color{96, 165, 250, 130} : SDL_Color{146, 168, 240, 185};
        SDL_SetRenderDrawColor(draw.ctx.renderer, fillCol.r, fillCol.g, fillCol.b, fillCol.a);
        velo::fillRect(draw.ctx.renderer, {bar.x + 1, bar.y + 1, fillW, std::max(1, bar.h - 2)});
    }
    drawClippedText(draw.ctx, font, o.pctText, theme.textPrimary, bar, true);
    return true;
}

bool VeloSyncView::renderCenterActionCell(const velo::ListView::CellDraw& draw) const {
    if (draw.row >= rows_.size()) return false;
    const DualPaneRow& r   = rows_[draw.row];
    SDL_Renderer* renderer = draw.ctx.renderer;
    const auto& theme      = draw.ctx.theme;
    const float sc         = draw.ctx.scale;
    const bool dark        = theme.isDark;
    const int cy           = draw.rect.y + draw.rect.h / 2;

    // Once the engine releases the comparison, these rows are read-only.
    if (!caps_.reviewing && !r.isEqual) {
        if (r.isSyntheticGroup || r.statusText.empty()) return true;
        std::string_view result = r.statusText;
        if (result == "Sync" || result == "Delete" || result == "Rename") result = "Not confirmed";
        if (result == "Excluded") result = "Skipped";
        const bool failed = result == "Failed" || result == "Partial" || result == "Error";
        const SDL_Color color = failed ? (dark ? SDL_Color{255, 120, 130, 255} : SDL_Color{196, 43, 28, 255})
                                      : theme.textPrimary;
        drawClippedText(draw.ctx, draw.ctx.captionFont, result, color, draw.rect, true);
        return true;
    }

    if (r.insideRename) return true; // The folder's own row has the action

    // 1. Left slot: interactive Checkbox
    const int cbSize = velo::scaled(13, sc);
    const SDL_Rect cb{draw.rect.x + velo::scaled(7, sc), cy - cbSize / 2, cbSize, cbSize};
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

    // Synthetic folder group headers only show the group toggle checkbox
    if (r.isSyntheticGroup) return true;

    // 2. Middle slot: Comparison Reason micro-icon (shows WHY the item differs)
    const int reasonX = cb.x + cb.w + velo::scaled(5, sc);
    // A rename says so instead, and needs the room for it
    const bool rename = r.action == SyncActionIcon::RenameRight || r.action == SyncActionIcon::RenameLeft;
    const int reasonW = rename ? 0 : velo::scaled(22, sc);
    if (!rename) drawCompareReasonIcon(renderer, {reasonX, draw.rect.y, reasonW, draw.rect.h}, r.reason, dark, sc);

    // 3. Right slot: Chunky FreeFileSync-style Sync Action pill
    const int pillX   = reasonX + reasonW + velo::scaled(5, sc);
    const int pillW   = std::max(velo::scaled(32, sc), (draw.rect.x + draw.rect.w - velo::scaled(6, sc)) - pillX);
    const int pillH   = std::max(velo::scaled(14, sc), draw.rect.h - velo::scaled(4, sc));
    const SDL_Rect pill{pillX, cy - pillH / 2, pillW, pillH};
    const int pillRad = velo::scaled(3, sc);

    SDL_Color fg = theme.textSecondary;
    SDL_Color bg = {0, 0, 0, 0};
    switch (r.action) {
    case SyncActionIcon::CopyRight:
    case SyncActionIcon::UpdateRight:
        fg = dark ? SDL_Color{108, 203, 95, 255} : SDL_Color{16, 124, 16, 255};
        bg = dark ? SDL_Color{108, 203, 95, 42} : SDL_Color{16, 124, 16, 30};
        break;
    case SyncActionIcon::CopyLeft:
    case SyncActionIcon::UpdateLeft:
        fg = dark ? SDL_Color{96, 205, 255, 255} : SDL_Color{0, 95, 184, 255};
        bg = dark ? SDL_Color{96, 205, 255, 42} : SDL_Color{0, 95, 184, 30};
        break;
    case SyncActionIcon::RenameRight:
    case SyncActionIcon::RenameLeft:
        fg   = renameColor(dark);
        bg   = fg;
        bg.a = dark ? 44 : 30;
        break;
    case SyncActionIcon::DeleteRight:
    case SyncActionIcon::DeleteLeft:
    case SyncActionIcon::Error:
        fg = dark ? SDL_Color{255, 120, 130, 255} : SDL_Color{196, 43, 28, 255};
        bg = dark ? SDL_Color{255, 120, 130, 44} : SDL_Color{196, 43, 28, 30};
        break;
    case SyncActionIcon::Merge:
        fg = dark ? SDL_Color{76, 194, 176, 255} : SDL_Color{0, 130, 114, 255};
        bg = dark ? SDL_Color{76, 194, 176, 42} : SDL_Color{0, 130, 114, 30};
        break;
    case SyncActionIcon::Conflict:
        fg = dark ? SDL_Color{252, 210, 40, 255} : SDL_Color{184, 96, 0, 255};
        bg = dark ? SDL_Color{252, 210, 40, 44} : SDL_Color{184, 96, 0, 34};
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

    const int padX = velo::scaled(6, sc);
    const int plusArm = std::max(2, velo::scaled(3, sc));
    const int plusTh  = std::max(1, velo::scaled(2, sc));
    switch (r.action) {
    case SyncActionIcon::CopyRight:
        drawPlusBadge(renderer, pill.x + padX + plusArm, cy, plusArm, plusTh, fg);
        drawFilledArrow(renderer,
                        {pill.x + padX + plusArm * 2 + velo::scaled(4, sc), pill.y,
                         pill.w - padX * 2 - plusArm * 2 - velo::scaled(4, sc), pill.h},
                        true, fg, sc);
        break;
    case SyncActionIcon::UpdateRight:
        drawFilledArrow(renderer, {pill.x + padX, pill.y, pill.w - padX * 2, pill.h}, true, fg, sc);
        break;
    case SyncActionIcon::CopyLeft:
        drawFilledArrow(renderer,
                        {pill.x + padX, pill.y, pill.w - padX * 2 - plusArm * 2 - velo::scaled(4, sc), pill.h}, false,
                        fg, sc);
        drawPlusBadge(renderer, pill.x + pill.w - padX - plusArm, cy, plusArm, plusTh, fg);
        break;
    case SyncActionIcon::UpdateLeft:
        drawFilledArrow(renderer, {pill.x + padX, pill.y, pill.w - padX * 2, pill.h}, false, fg, sc);
        break;
    case SyncActionIcon::RenameRight:
    case SyncActionIcon::RenameLeft: {
        const bool right  = r.action == SyncActionIcon::RenameRight;
        const int arrowW  = velo::scaled(14, sc);
        const SDL_Rect at{right ? pill.x + pill.w - padX - arrowW : pill.x + padX, pill.y, arrowW, pill.h};
        const int textX = right ? pill.x + velo::scaled(2, sc) : at.x + at.w;
        const int textR = right ? at.x : pill.x + pill.w - velo::scaled(2, sc);
        drawClippedText(draw.ctx, draw.ctx.captionFont, "Rename", fg, {textX, pill.y, textR - textX, pill.h}, true);
        drawFilledArrow(renderer, at, right, fg, sc);
        break;
    }
    case SyncActionIcon::DeleteRight: {
        SDL_Rect xBox{pill.x + padX, cy - velo::scaled(4, sc), velo::scaled(8, sc), velo::scaled(8, sc)};
        velo::drawGlyph(renderer, velo::Glyph::Cross, xBox, fg);
        drawFilledArrow(renderer,
                        {pill.x + padX + velo::scaled(11, sc), pill.y, pill.w - padX * 2 - velo::scaled(11, sc),
                         pill.h},
                        true, fg, sc);
        break;
    }
    case SyncActionIcon::DeleteLeft: {
        drawFilledArrow(renderer,
                        {pill.x + padX, pill.y, pill.w - padX * 2 - velo::scaled(11, sc), pill.h}, false, fg, sc);
        SDL_Rect xBox{pill.x + pill.w - padX - velo::scaled(8, sc), cy - velo::scaled(4, sc), velo::scaled(8, sc),
                      velo::scaled(8, sc)};
        velo::drawGlyph(renderer, velo::Glyph::Cross, xBox, fg);
        break;
    }
    case SyncActionIcon::Merge: {
        int halfW = (pill.w - padX * 2) / 2;
        drawFilledArrow(renderer, {pill.x + padX, pill.y, halfW, pill.h}, false, fg, sc);
        drawFilledArrow(renderer, {pill.x + padX + halfW, pill.y, halfW, pill.h}, true, fg, sc);
        break;
    }
    case SyncActionIcon::Conflict:
    case SyncActionIcon::Error:
        drawClippedText(draw.ctx, draw.ctx.captionFont, r.statusText, fg, pill, true);
        break;
    case SyncActionIcon::Excluded:
    case SyncActionIcon::None:
    default: {
        SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(renderer, fg.r, fg.g, fg.b, fg.a);
        const int pad = velo::scaled(14, sc);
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
    case RowVisualKind::Rename: {
        SDL_Color tint = renameColor(dark);
        tint.a         = dark ? 30 : 22;
        return tint;
    }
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
    auto swapIcon   = tryLoadIcon("icons/swap.svg");
    auto folderIcon = tryLoadIcon("icons/folder.svg");

    for (size_t i = 0; i < pairs_.size(); ++i) {
        auto rowGrid = std::make_unique<velo::Grid>();
        rowGrid->setColumns({
            velo::GridLength::autoSize(),
            velo::GridLength::star(1),
            velo::GridLength::autoSize(),
            velo::GridLength::autoSize(),
            velo::GridLength::star(1),
            velo::GridLength::autoSize(),
            velo::GridLength::autoSize(),
        });
        rowGrid->setRows({velo::GridLength::autoSize()});
        rowGrid->setColumnSpacing(6);

        PairRowWidgets pw;
        pw.rowContainer = rowGrid.get();

        if (pairs_.size() > 1) {
            auto number = std::make_unique<velo::Label>("#" + std::to_string(i + 1));
            number->setTextStyle(velo::TextStyle::CaptionStrong);
            number->setCell({0, 6, 1, 1});
            rowGrid->addChild(std::move(number));
        }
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
        txtLeft->setToolTip(R"(Enter a folder such as D:\test or use its drive label, e.g. [Storage]:\test)");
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

        // Col 3: Swap Left <-> Right button
        auto btnSwap = std::make_unique<velo::IconButton>(swapIcon);
        btnSwap->setIconSize(14);
        btnSwap->setMonochrome(true);
        btnSwap->setVAlign(velo::Align::Center);
        btnSwap->setCell({0, 3, 1, 1});
        btnSwap->setEnabled(!busy_);
        btnSwap->setToolTip("Swap Left and Right folders");
        btnSwap->onClick = [this, i]() {
            app_.post([this, i]() {
                if (onSwapFolderPair) onSwapFolderPair(i);
            });
        };
        pw.btnSwap = btnSwap.get();
        rowGrid->addChild(std::move(btnSwap));

        // Col 4: Right path field
        auto txtRight = std::make_unique<velo::TextBox>(pairs_[i].right);
        txtRight->setPlaceholder("Drag & drop or enter Right folder...");
        txtRight->setToolTip(R"(Enter a folder such as D:\test or use its drive label, e.g. [Storage]:\test)");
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
    // The empty workspace has the same two drop targets as the review panes.
    const auto area = emptyPanel_->bounds;
    const bool empty = emptyPanel_->isVisible() && velo::contains(area, at.x, at.y);
    if (empty ? at.x < area.x + area.w / 2 : velo::contains(lvLeft_->bounds, at.x, at.y)) {
        pairWidgets_[0].txtLeft->setText(path);
        pairs_[0].left = path;
        if (onFolderPathChanged) onFolderPathChanged(0, false, path);
    } else if (empty || velo::contains(lvRight_->bounds, at.x, at.y)) {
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

void VeloSyncView::setArchiveDir(const std::string& path) {
    archiveDir_ = path;
    progressWindow_.setPreferencesDir(path);
    if (lblFooterCenter_ && !archiveDir_.empty()) {
        lblFooterCenter_->setToolTip("Unison archive and profiles directory:\n" + archiveDir_);
    }
}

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
    resolvedPairs_ = pairs_;
    rebuildFolderPairWidgets();
}

void VeloSyncView::setResolvedFolders(size_t pairIndex, FolderPair folders) {
    resolvedPairs_.at(pairIndex) = std::move(folders);
}

void VeloSyncView::setSettings(const SyncSettings& settings) {
    settings_ = settings;
    updateModeIndicators();
}

void VeloSyncView::addOverviewRows(const OverviewNode& node, int depth) {
    OverviewRow row;
    row.key          = node.key;
    row.name         = node.name.empty() ? node.label : node.name;
    row.itemsText    = std::to_string(node.itemCount);
    row.sizeText     = node.totalBytes > 0 ? formatBytes(node.totalBytes) : "0 B";
    row.toolTip      = (node.key.empty() || node.isFilesGroup ? row.name : node.key) + "\n" + row.itemsText +
                  (node.itemCount == 1 ? " item, " : " items, ") + row.sizeText;
    row.depth        = depth;
    row.sizePercent  = node.sizePercent;
    row.isFilesGroup = node.isFilesGroup;
    row.expandable   = !node.children.empty();
    row.expanded     = row.expandable && overviewExpanded_.count(node.key) > 0;
    if (node.sizePercent <= 0.0) {
        row.pctText = "0%";
    } else if (node.sizePercent < 1.0) {
        row.pctText = "<1%";
    } else {
        row.pctText = std::to_string(static_cast<int>(std::round(node.sizePercent))) + "%";
    }
    const bool expanded = row.expanded;
    overviewRows_.push_back(std::move(row));
    if (!expanded) return;
    for (const auto& child : node.children) addOverviewRows(child, depth + 1);
}

void VeloSyncView::showOverviewRows(bool reveal) {
    if (!lvOverview_) return;
    overviewRows_.clear();
    addOverviewRows(overviewTree_, 0);
    lvOverview_->setItemCount(overviewRows_.size()); // Keeps the scroll position, not the selection
    for (size_t i = 0; i < overviewRows_.size(); ++i) {
        if (overviewRows_[i].key != overviewSelected_) continue;
        if (reveal) {
            lvOverview_->selectRow(i);
        } else {
            lvOverview_->setSelection({{i, i}});
            lvOverview_->setFocusedRow(i);
        }
        break;
    }
}

void VeloSyncView::expandOverviewFolder(const std::string& key, bool expand) {
    if (expand) {
        overviewExpanded_.insert(key);
    } else {
        overviewExpanded_.erase(key);
    }
    // Collapsing over the selected folder selects the collapsed one, as Explorer does
    const bool hides = !expand && (key.empty() ? !overviewSelected_.empty() : overviewSelected_.rfind(key + "/", 0) == 0);
    if (hides) overviewSelected_ = key;
    showOverviewRows(false);
    if (hides && onOverviewFolderSelected) onOverviewFolderSelected(key);
}

void VeloSyncView::setOverviewTree(OverviewNode root, const std::string& selectedKey) {
    overviewTree_    = std::move(root);
    const bool moved = selectedKey != overviewSelected_;
    if (moved) {
        // Selected from elsewhere: the folders it is in open up to show it
        overviewSelected_ = selectedKey;
        if (!selectedKey.empty()) overviewExpanded_.insert("");
        for (size_t slash = selectedKey.find('/'); slash != std::string::npos; slash = selectedKey.find('/', slash + 1)) {
            overviewExpanded_.insert(selectedKey.substr(0, slash));
        }
    }
    showOverviewRows(moved);
}

void VeloSyncView::setRows(ReviewRows rows) {
    rows_ = std::move(rows);
    if (closed_) return; // The presenter clears the rows when it goes, after the widgets
    syncingSelection_ = true;
    if (lvLeft_) lvLeft_->setItemCount(rows_.size());
    if (lvCenter_) lvCenter_->setItemCount(rows_.size());
    if (lvRight_) lvRight_->setItemCount(rows_.size());
    syncingSelection_ = false;
}

void VeloSyncView::refreshRow(size_t visibleIndex) {
    if (visibleIndex >= rows_.size()) return;
    rows_.invalidate(visibleIndex);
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
    stats_           = stats;
    updatingFilters_ = true;
    if (txtSearch_->getText() != filters.searchText) txtSearch_->setText(filters.searchText);
    if (btnFilterLtoR_) {
        btnFilterLtoR_->setChecked(filters.showLeftToRight);
        btnFilterLtoR_->setCount(stats.countLeftToRight);
    }
    if (btnFilterRtoL_) {
        btnFilterRtoL_->setChecked(filters.showRightToLeft);
        btnFilterRtoL_->setCount(stats.countRightToLeft);
    }
    if (btnFilterConflict_) {
        btnFilterConflict_->setChecked(filters.showConflicts);
        btnFilterConflict_->setCount(stats.countConflicts);
    }
    if (btnFilterDelete_) {
        btnFilterDelete_->setChecked(filters.showDeletes);
        btnFilterDelete_->setCount(stats.countDeletes);
    }
    if (btnFilterExcluded_) {
        btnFilterExcluded_->setChecked(filters.showExcluded);
        btnFilterExcluded_->setCount(stats.countExcluded);
    }
    if (btnFilterEqual_) {
        btnFilterEqual_->setChecked(filters.showEqual);
        btnFilterEqual_->setCount(stats.countEqual);
    }
    updatingFilters_ = false;
    summaryStrip_->update(stats.activeItems, stats.totalBytes);
    summaryStrip_->setToolTip("Planned actions across all pairs. A folder can include multiple files.");
    auto direction = [](const char* label, const DestinationPlan& plan, int64_t bytes) {
        std::ostringstream line;
        line << label;
        if (!plan.added && !plan.replaced && !plan.deleted && !plan.properties && !plan.renamed) {
            line << "   ·   No changes";
        } else {
            if (plan.added) line << "   ·   " << plan.added << " new";
            if (plan.replaced) line << "   ·   " << plan.replaced << (plan.replaced == 1 ? " replacement" : " replacements");
            if (plan.renamed) line << "   ·   " << plan.renamed << (plan.renamed == 1 ? " rename" : " renames");
            if (plan.properties) line << "   ·   " << plan.properties << " metadata";
            if (plan.deleted) line << "   ·   " << plan.deleted << (plan.deleted == 1 ? " deletion" : " deletions");
            line << "   ·   " << formatBytes(bytes);
            if (plan.discards.bin) line << "   ·   " << plan.discards.bin << " to the Recycle Bin";
            if (plan.discards.folder) line << "   ·   " << plan.discards.folder << " kept in a folder";
            if (plan.discards.permanent) line << "   ·   " << plan.discards.permanent << " deleted permanently";
        }
        return line.str();
    };
    lblFooterLeft_->setText(direction("To left", stats.toLeft, stats.bytesToLeft));
    lblFooterRight_->setText(direction("To right", stats.toRight, stats.bytesToRight));
    lblFooterLeft_->setToolTip("Left side of differences: " + formatSideFooter(stats.leftDirs, stats.leftFiles, stats.leftBytes));
    lblFooterRight_->setToolTip("Right side of differences: " + formatSideFooter(stats.rightDirs, stats.rightFiles, stats.rightBytes));
    lblFooterCenter_->setText(stats.pairCount > 1 ? std::to_string(stats.pairCount) + " pairs" : "Sync plan");
    updateReview();
}

void VeloSyncView::updateReview() {
    const bool empty = stats_.visibleRows == 0;
    const bool plan = stats_.hasCompared && stats_.totalItems > 0;
    const bool results = plan && !caps_.reviewing;
    const bool filtered = !filters_.searchText.empty() || !filters_.folderFilter.empty() ||
        !filters_.showLeftToRight || !filters_.showRightToLeft || !filters_.showDeletes ||
        !filters_.showConflicts || !filters_.showExcluded;
    const bool sampled = filters_.showEqual && stats_.equalSample < stats_.countEqual;
    window_.getById<velo::Grid>("reviewPanes")->setVisible(!empty);
    emptyPanel_->setVisible(empty);
    planFooter_->setVisible(plan && !results);
    summaryStrip_->setVisible(plan && !results);
    btnCompare_->setDefault(caps_.canCompare && !caps_.reviewing && filters_.searchText.empty());
    window_.getById<velo::StackPanel>("chooseFolders")->setVisible(
        !stats_.hasCompared && !caps_.canCompare && !busy_ && pairs_.size() == 1);
    filterNotice_->setVisible(filtered || sampled);
    btnShowAll_->setVisible(filtered);
    if (filtered || sampled) {
        std::string msg;
        if (stats_.hiddenActions && !results) {
            msg = std::to_string(stats_.hiddenActions) +
                (stats_.hiddenActions == 1 ? " action hidden" : " actions hidden");
            if (stats_.hiddenDeletes)
                msg += " (" + std::to_string(stats_.hiddenDeletes) + (stats_.hiddenDeletes == 1 ? " deletion)" : " deletions)");
            msg += caps_.canSync ? "   ·   Still included in sync" : "   ·   Included in the plan";
        } else if (filtered) {
            msg = "Filtered view   ·   " + std::to_string(stats_.visibleRows) +
                (stats_.visibleRows == 1 ? " row" : " rows");
        }
        if (sampled) {
            if (!msg.empty()) msg += "   ·   ";
            msg += "Matching file sample: " + std::to_string(stats_.equalSample) + " of " + std::to_string(stats_.countEqual);
        }
        filterMessage_->setText(msg);
    }

    if (!empty) return;
    auto explain = [this](const std::string& title, const std::string& hint) {
        emptyTitle_->setText(title);
        emptyHint_->setText(hint);
    };
    if (caps_.busy) {
        explain(stats_.hasCompared ? "Synchronizing folders" : "Comparing folders",
                "You can cancel from the toolbar.");
    } else if (!stats_.hasCompared) {
        if (caps_.canCompare)
            explain("Ready to compare", "Choose Compare (F5) to preview changes before anything is copied or deleted.");
        else
            explain("Choose two folders", "Drop a folder on each side or browse for them. Compare previews changes before you sync.");
    } else if (plan || (filters_.showEqual && filtered)) {
        explain("No results in this view", "Show all changes to clear the search and view filters.");
    } else {
        explain("No differences found", stats_.countEqual
            ? "Select Matching below to inspect files that are the same on both sides."
            : "No changes are needed for the current comparison rules.");
    }
}

void VeloSyncView::showAllChanges() {
    if (!onFiltersChanged || busy_) return;
    ViewFilterState all;
    all.showEqual = filters_.showEqual;
    onFiltersChanged(all);
}

void VeloSyncView::requestSync() {
    if (!caps_.canSync || !onSync) return;
    if (!stats_.hiddenActions) {
        onSync();
        return;
    }
    std::string message = filterMessage_->getText() + "\n";
    message += stats_.activeItems == 1 ? "Sync will apply the hidden action."
        : "Sync will apply all " + std::to_string(stats_.activeItems) + " planned actions.";
    message += "\nTo skip an action, show all changes and uncheck it first.";
    velo::showMessageBox(window_, "Review hidden changes", message,
        {"Show all changes", "Cancel", "Sync all"}, [this](int choice) {
            if (choice == 0) showAllChanges();
            if (choice == 2 && caps_.canSync && onSync) onSync();
        });
}

void VeloSyncView::setStatusText(const std::string& text) {
    if (lblStatus_) {
        lblStatus_->setText(text);
        lblStatus_->setToolTip(text);
    }
}

void VeloSyncView::setProgress(double fraction, bool visible) {
    if (!progressBar_) return;
    progressBar_->setVisible(visible);
    progressBar_->setValue(fraction);
}

void VeloSyncView::setSyncProgress(const SyncProgressState* state) {
    if (!window_.isOpen()) return;
    progressWindow_.update(state);
    if (!state) btnDetails_->setVisible(false);
}

velo::Window& VeloSyncView::dialogParent() {
    velo::Window* progress = progressWindow_.window();
    return progress ? *progress : window_;
}

void VeloSyncView::setCapabilities(const UiCapabilities& caps) {
    if (busy_ != caps.busy) window_.getById<SyncElapsed>("syncElapsed")->setRunning(caps.busy);
    busy_      = caps.busy;
    auto setEn = [](velo::Widget* w, bool en) {
        if (w) w->setEnabled(en);
    };
    setEn(btnCompare_, caps.canCompare);
    setEn(mnuCompare_, caps.canCompare);
    setEn(btnSync_, caps.canSync);
    setEn(mnuSync_, caps.canSync);
    setEn(btnAbort_, caps.canAbort);
    btnAbort_->setVisible(caps.canAbort);
    btnSync_->setVisible(!caps.canAbort);
    btnSync_->setChecked(caps.canSync);
    const bool marked = caps_.unsaved != caps.unsaved;
    caps_ = caps;
    unsavedNotice_->setVisible(caps.unsaved);
    btnSaveChanges_->setEnabled(caps.canSaveConfig);
    if (marked && !configs_.empty()) lvConfigs_->refreshRows(0, configs_.size() - 1); // Keeps the selection
    updateReview();
    btnReport_->setVisible(report_ && !caps.busy);
    setEn(mnuReport_, report_ && !caps.busy);
    setEn(txtSearch_, !caps.busy);
    setEn(lvOverview_, !caps.busy);
    setEn(btnFilterLtoR_, !caps.busy);
    setEn(btnFilterRtoL_, !caps.busy);
    setEn(btnFilterConflict_, !caps.busy);
    setEn(btnFilterDelete_, !caps.busy);
    setEn(btnFilterExcluded_, !caps.busy);
    setEn(btnFilterEqual_, !caps.busy);
    setEn(btnShowAll_, !caps.busy);
    setEn(mnuAbort_, caps.canAbort);

    setEn(btnSettings_, !caps.busy);
    setEn(btnFilter_, !caps.busy);
    setEn(mnuSettings_, !caps.busy);
    setEn(mnuFilters_, !caps.busy);
    setEn(mnuComparison_, !caps.busy);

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
        setEn(pw.btnSwap, !caps.busy);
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
    velo::showMessageBox(dialogParent(), title, message, {"OK"});
}

void VeloSyncView::showProblem(const ErrorText& problem) { showProblemDialog(dialogParent(), problem); }

void VeloSyncView::setSyncReport(const SyncReport& report, bool show) {
    report_ = report;
    btnReport_->setVisible(!busy_);
    mnuReport_->setEnabled(!busy_);
    if (show) openReport();
}

void VeloSyncView::openReport() {
    if (report_ && window_.isOpen()) showReportDialog(window_, *report_);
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
        auto saving  = std::make_shared<bool>(false);
        dlg.onClosed = [this, saving]() {
            if (!*saving && onSaveConfigCancelled) onSaveConfigCancelled();
        };
        btnSave->onClick = [this, &dlg, txtName, txtLabel, saving]() {
            std::string name  = txtName ? txtName->getText() : "";
            std::string label = txtLabel ? txtLabel->getText() : "";
            *saving = true;
            dlg.close();
            if (onSaveConfigAs) onSaveConfigAs(name, label);
        };
    }
}

// Tabs in the order of kSettingsDialogMarkup
void VeloSyncView::openComparisonDialog() { openUnifiedSettingsDialog(0); }

void VeloSyncView::openFilterDialog() { openUnifiedSettingsDialog(1); }

void VeloSyncView::openSettingsDialog() { openUnifiedSettingsDialog(2); }

velo::Window& VeloSyncView::openUnifiedSettingsDialog(int initialTab) {
    velo::Window& dlg = window_.openDialog(kSettingsDialogMarkup);
    if (auto* tabs = dlg.getById<velo::TabControl>("settingsTabs")) {
        tabs->setSelectedIndex(std::clamp(initialTab, 0, std::max(0, tabs->tabCount() - 1)));
    }

    // ---- Shared InfoBadges ----
    auto infoIcon = tryLoadIcon("icons/info.svg");
    auto wireInfo = [&](const char* id, const char* tip) {
        if (auto* badge = dlg.getById<InfoBadge>(id)) {
            badge->setIcon(infoIcon);
            badge->setToolTip(tip);
        }
    };
    if (auto* b = dlg.getById<SectionBadge>("badgeExclude")) b->setKind(SectionBadge::Kind::Exclude);
    if (auto* b = dlg.getById<SectionBadge>("badgeInclude")) b->setKind(SectionBadge::Kind::Include);
    if (auto* b = dlg.getById<SectionBadge>("badgeSize")) b->setKind(SectionBadge::Kind::Size);
    if (auto* b = dlg.getById<SectionBadge>("badgeTime")) b->setKind(SectionBadge::Kind::Time);

    wireInfo(
        "infoExclude",
        "Files and folders matching any Exclude rule are completely skipped during comparison and sync.\n\n"
        "You can enter simple patterns like '*.tmp', 'node_modules', or '\\build\\', or full Unison rules "
        "('Name ...', 'Path ...', 'BelowPath ...', 'Regex ...').\n\n"
        "Click the X on the right of any rule to remove it.");

    wireInfo(
        "infoInclude",
        "Overrides Exclude rules (Unison's 'ignorenot' preference).\n\n"
        "By default, Unison includes everything that does not match an Exclude rule. Add rules here to rescue specific "
        "files from a broader Exclude rule (for example, exclude '*.log' above and include 'important.log' here).\n\n"
        "Note: If a parent folder is excluded, Unison skips descending into it even if a child matches an Include rule.");

    wireInfo(
        "infoFileSize",
        "Restricts comparison and synchronization to files within the selected minimum and/or maximum file size.\n\n"
        "Applies to files only — folders are still traversed so matching files inside them are found.");

    wireInfo(
        "infoTimeSpan",
        "Restricts comparison and synchronization to files modified within the chosen time window.\n\n"
        "Applies to files only — folders are still traversed so recently modified files inside them are found.");

    wireInfo(
        "infoSyncMode",
        "Controls how changes propagate between Left and Right:\n"
        "- Two-way: Tracks changes on both sides using Unison's saved archive. Edits and deletions propagate both ways.\n"
        "- Mirror (L -> R / R -> L): Makes the target an exact copy of the source, including deleting extra files on the target.\n"
        "- Update (L -> R / R -> L): Copies new and modified files to the target without ever deleting anything on the target.");

    wireInfo(
        "infoSyncTimes",
        "Copies each file's last-modified timestamp alongside its contents (enabled by default).\n\n"
        "Why it exists: Preserves original file dates for photos, documents, backups, and interoperability with other sync tools. "
        "You would only uncheck this in specialized cases such as source trees built with 'make', where newly synced files should receive the current time to trigger rebuilds.");

    wireInfo(
        "infoCompareBy",
        "Unison remembers each file from the last sync, so Automatic is quick after the first comparison.\n\n"
        "Time and size trusts new files that look the same on both sides ('matchbytime = true'). If two of them do differ, "
        "Compare won't show it, and a later change to one replaces the other. Run File content once to check them.\n\n"
        "File content is Unison's 'fastcheck = false' preference.\n\n"
        "With every method, Sync checks a file again before replacing it. For an unread file it can only check the time, size and attributes.");

    wireInfo(
        "infoDetectMoves",
        "If you renamed or moved a file or folder since the last sync, Unison does the same on the other side "
        "('moves-experimental' preference).\n\n"
        "If a renamed folder also changed, it is renamed first. Then only the changes inside are synchronized. At least half of "
        "it must be the same. Otherwise, or if it was moved into a new folder, it is copied again and the old one is deleted, "
        "as without this setting.\n\n"
        "Compare shows each rename for review. This has no effect in the Update modes, which never delete.");

    wireInfo(
        "infoRecycle",
        "Files and folders that Sync deletes, and the old versions of files that it replaces, go to the Recycle Bin of "
        "their drive ('recyclebin' preference). Restore them there as usual.\n\n"
        "Windows removes the oldest ones when the bin is full, and until then they take up space.\n\n"
        "Network drives and most USB sticks have no Recycle Bin, and it doesn't take very large files. Compare shows how "
        "many files that concerns. They are deleted permanently, unless you choose a folder for them here "
        "('recyclefolder'). It must exist outside the folders you synchronize, and you empty it yourself.");

    wireInfo(
        "infoTimeShift",
        "Treats modification times that differ by exactly this much as equal, in either direction ('timeshift' preference).\n\n"
        "Useful if every file in a folder seems to differ by an hour, for example after a daylight saving change on a FAT32 "
        "USB drive, or if a camera stored local time. The times themselves are left as they are. "
        "Files of a different size are still differences.");

    wireInfo(
        "infoIgnoreArchives",
        "Ignores Unison's stored sync history for this comparison (Unison's 'ignorearchives = true' preference).\n\n"
        "Implications: Treats both folders like a first-time sync — files present on only one side are copied instead of deleted, "
        "and every file's content is re-checked rather than using fast incremental scanning. "
        "Helpful when merging folders without propagating past deletions, but slower on large trees.");

    wireInfo(
        "infoOpenEachFile",
        "Opens every file to read its size and modification time during Compare (Unison's 'openeachfile = true' preference).\n\n"
        "By default, Compare reads these details from the folder listing, which is several times faster. "
        "Windows can leave a listing out of date in two cases: a file with several hard links that was changed through another name, "
        "and a file that a program is still writing. Turn this on if your folders contain hard-linked files that change. "
        "Files are always checked again before Sync replaces them.");

    wireInfo(
        "infoParallelHash",
        "Compare can read both folders at once when Windows confirms they are on separate physical drives. "
        "Otherwise it scans one folder at a time. Each hard drive normally reads one file at a time.\n\n"
        "On SSDs, Compare can also read up to four new files of up to 1 MiB at once. "
        "Checking each file directly disables this SSD optimization.\n\n"
        "Turn this off to read one file at a time across both folders. Sync checks stay sequential.");

    wireInfo(
        "infoBigDel",
        "Asks once before a sync that would delete 100 or more files and folders, or if one of the folders was emptied since the last sync "
        "(Unison's 'confirmbigdel' preference).\n\n"
        "Why it exists: Protects against accidentally wiping a replica if an external drive, network share, or mount point is temporarily disconnected.");

    wireInfo(
        "infoConfirmMerge",
        "Pauses after running an external merge tool so you can review and approve the merged output before Unison commits it to both replicas.");

    wireInfo(
        "infoAutoAccept",
        "Automatically accepts Unison's default recommended direction for all non-conflicting changes ('auto = true'). Conflicts still require your decision.");

    wireInfo(
        "infoArchiveDir",
        "Unison stores two things in this directory:\n"
        "- Sync archives (ar* files): Compact snapshots of the last synced state of each folder pair, used for fast scans and two-way deletion/conflict detection.\n"
        "- Saved configurations (.prf files): Your saved job definitions and filter rules.\n\n"
        "To change where Unison stores archives, set the UNISON environment variable before launching.");

    wireInfo(
        "infoWinSecurity",
        "Adding unison.exe as a Process exclusion in Windows Security can speed up first comparisons and syncing of many small files or binaries, and prevents antivirus scans from stalling file reads.\n\n"
        "Why a Process exclusion: unison.exe only copies bytes and never executes synced files, so Windows Security will still scan any file when you open or run it with another app.\n\n"
        "How to add it:\n"
        "1. Click Copy Path.\n"
        "2. Click Windows Security -> Virus & threat protection -> Manage settings -> Exclusions.\n"
        "3. Choose Add an exclusion -> Process, then paste the copied path.");

    // ---- Filter widgets ----
    auto* lblExclCount     = dlg.getById<velo::Label>("lblExcludeCount");
    auto* txtNewExcl       = dlg.getById<velo::TextBox>("txtNewExclude");
    auto* btnAddExcl       = dlg.getById<velo::Button>("btnAddExclude");
    auto* lvExcl           = dlg.getById<velo::ListView>("lvExcludeRules");
    auto* btnExamples      = dlg.getById<velo::Button>("btnFilterExamples");
    auto* chipWinSys       = dlg.getById<velo::FilterChip>("chipPresetWinSys");
    auto* chipMeta         = dlg.getById<velo::FilterChip>("chipPresetMeta");
    auto* chipTemp         = dlg.getById<velo::FilterChip>("chipPresetTemp");
    auto* chipDev          = dlg.getById<velo::FilterChip>("chipPresetDev");

    auto* lblInclCount     = dlg.getById<velo::Label>("lblIncludeCount");
    auto* txtNewIncl       = dlg.getById<velo::TextBox>("txtNewInclude");
    auto* btnAddIncl       = dlg.getById<velo::Button>("btnAddInclude");
    auto* lvIncl           = dlg.getById<velo::ListView>("lvIncludeRules");

    auto* txtMinSize       = dlg.getById<velo::TextBox>("txtMinSize");
    auto* cmbMinSizeUnit   = dlg.getById<velo::ComboBox>("cmbMinSizeUnit");
    auto* txtMaxSize       = dlg.getById<velo::TextBox>("txtMaxSize");
    auto* cmbMaxSizeUnit   = dlg.getById<velo::ComboBox>("cmbMaxSizeUnit");
    auto* cmbTimeSpan      = dlg.getById<velo::ComboBox>("cmbTimeSpan");
    auto* txtTimeDays      = dlg.getById<velo::TextBox>("txtTimeDays");
    auto* lblSummary       = dlg.getById<velo::Label>("lblFilterSummary");
    auto* btnFilterDefault = dlg.getById<velo::Button>("btnFilterDefault");
    auto* btnFilterClear   = dlg.getById<velo::Button>("btnFilterClear");

    struct FilterDraft {
        std::vector<std::string> excludes;
        std::vector<std::string> includes;
        int64_t minSizeValue      = 0;
        SizeUnit minSizeUnit      = SizeUnit::None;
        int64_t maxSizeValue      = 0;
        SizeUnit maxSizeUnit      = SizeUnit::None;
        TimeSpanKind timeSpanKind = TimeSpanKind::None;
        int timeSpanDays          = 7;
    };
    auto draft          = std::make_shared<FilterDraft>();
    draft->excludes     = settings_.ignorePatterns;
    draft->includes     = settings_.includePatterns;
    draft->minSizeValue = settings_.minSizeValue;
    draft->minSizeUnit  = settings_.minSizeUnit;
    draft->maxSizeValue = settings_.maxSizeValue;
    draft->maxSizeUnit  = settings_.maxSizeUnit;
    draft->timeSpanKind = settings_.timeSpanKind;
    draft->timeSpanDays = std::max(1, settings_.timeSpanDays);

    auto parsePositiveInt = [](const std::string& s, int64_t fallback) -> int64_t {
        if (s.empty()) return fallback;
        try {
            int64_t v = std::stoll(s);
            return v >= 0 ? v : fallback;
        } catch (...) {
            return fallback;
        }
    };

    auto sizeUnitToIdx = [](SizeUnit u) -> int {
        switch (u) {
        case SizeUnit::Bytes: return 1;
        case SizeUnit::KB:    return 2;
        case SizeUnit::MB:    return 3;
        case SizeUnit::GB:    return 4;
        case SizeUnit::None:
        default:              return 0;
        }
    };
    auto idxToSizeUnit = [](int idx) -> SizeUnit {
        switch (idx) {
        case 1:  return SizeUnit::Bytes;
        case 2:  return SizeUnit::KB;
        case 3:  return SizeUnit::MB;
        case 4:  return SizeUnit::GB;
        default: return SizeUnit::None;
        }
    };
    auto timeKindToIdx = [](TimeSpanKind k) -> int {
        switch (k) {
        case TimeSpanKind::Today:     return 1;
        case TimeSpanKind::ThisWeek:  return 2;
        case TimeSpanKind::ThisMonth: return 3;
        case TimeSpanKind::ThisYear:  return 4;
        case TimeSpanKind::LastDays:  return 5;
        case TimeSpanKind::None:
        default:                      return 0;
        }
    };
    auto idxToTimeKind = [](int idx) -> TimeSpanKind {
        switch (idx) {
        case 1:  return TimeSpanKind::Today;
        case 2:  return TimeSpanKind::ThisWeek;
        case 3:  return TimeSpanKind::ThisMonth;
        case 4:  return TimeSpanKind::ThisYear;
        case 5:  return TimeSpanKind::LastDays;
        default: return TimeSpanKind::None;
        }
    };

    auto presetActive = [draft](const std::vector<std::string>& preset) -> bool {
        for (const auto& p : preset) {
            if (std::find(draft->excludes.begin(), draft->excludes.end(), p) == draft->excludes.end()) return false;
        }
        return !preset.empty();
    };

    auto refreshFilterUI = [draft, lvExcl, lvIncl, lblExclCount, lblInclCount, chipWinSys, chipMeta, chipTemp, chipDev,
                            txtMinSize, txtMaxSize, txtTimeDays, lblSummary, presetActive]() {
        if (lvExcl) lvExcl->setItemCount(draft->excludes.size());
        if (lvIncl) lvIncl->setItemCount(draft->includes.size());
        if (lblExclCount) {
            lblExclCount->setText(std::to_string(draft->excludes.size()) +
                                  (draft->excludes.size() == 1 ? " rule" : " rules"));
        }
        if (lblInclCount) {
            lblInclCount->setText(draft->includes.empty()
                                      ? "All non-excluded"
                                      : (std::to_string(draft->includes.size()) +
                                         (draft->includes.size() == 1 ? " override" : " overrides")));
        }
        if (chipWinSys) chipWinSys->setChecked(presetActive(windowsSystemIgnorePatterns()));
        if (chipMeta) chipMeta->setChecked(presetActive(osMetadataIgnorePatterns()));
        if (chipTemp) chipTemp->setChecked(presetActive(tempFilesIgnorePatterns()));
        if (chipDev) chipDev->setChecked(presetActive(devArtifactsIgnorePatterns()));

        if (txtMinSize) txtMinSize->setEnabled(draft->minSizeUnit != SizeUnit::None);
        if (txtMaxSize) txtMaxSize->setEnabled(draft->maxSizeUnit != SizeUnit::None);
        if (txtTimeDays) txtTimeDays->setEnabled(draft->timeSpanKind == TimeSpanKind::LastDays);

        if (lblSummary) {
            std::ostringstream oss;
            oss << draft->excludes.size() << (draft->excludes.size() == 1 ? " exclude rule" : " exclude rules");
            if (!draft->includes.empty()) {
                oss << "\n" << draft->includes.size()
                    << (draft->includes.size() == 1 ? " include override" : " include overrides");
            }
            auto minB = sizeFilterToBytes(draft->minSizeValue, draft->minSizeUnit);
            auto maxB = sizeFilterToBytes(draft->maxSizeValue, draft->maxSizeUnit);
            if (minB || maxB) {
                oss << "\nSize: ";
                if (minB && maxB) oss << formatBytes(*minB) << " to " << formatBytes(*maxB);
                else if (minB) oss << ">= " << formatBytes(*minB);
                else oss << "<= " << formatBytes(*maxB);
            } else {
                oss << "\nSize: Any";
            }
            switch (draft->timeSpanKind) {
            case TimeSpanKind::Today:     oss << "\nModified: Today"; break;
            case TimeSpanKind::ThisWeek:  oss << "\nModified: This week"; break;
            case TimeSpanKind::ThisMonth: oss << "\nModified: This month"; break;
            case TimeSpanKind::ThisYear:  oss << "\nModified: This year"; break;
            case TimeSpanKind::LastDays:
                oss << "\nModified: Last " << draft->timeSpanDays << (draft->timeSpanDays == 1 ? " day" : " days");
                break;
            case TimeSpanKind::None:
            default:                      oss << "\nModified: Any date"; break;
            }
            lblSummary->setText(oss.str());
        }
    };

    auto wireRuleList = [refreshFilterUI](velo::ListView* lv, std::vector<std::string>* listPtr, bool isInclude) {
        if (!lv) return;
        lv->cellText = [listPtr](size_t row, int) -> std::string_view {
            return row < listPtr->size() ? std::string_view((*listPtr)[row]) : std::string_view{};
        };
        lv->cellRender = [listPtr, isInclude](const velo::ListView::CellDraw& draw) {
            if (draw.row >= listPtr->size()) return false;
            return renderFilterRuleCell(draw, (*listPtr)[draw.row], isInclude);
        };
        lv->rowToolTip = [listPtr](size_t row) -> std::string_view {
            return row < listPtr->size() ? std::string_view((*listPtr)[row]) : std::string_view{};
        };
        lv->onItemPressed = [lv, listPtr, refreshFilterUI](const velo::ListView::ItemPress& press) {
            if (press.row >= listPtr->size()) return false;
            SDL_Rect cell = lv->cellRect(press.row, 0);
            if (press.at.x >= cell.x + cell.w - 28) {
                listPtr->erase(listPtr->begin() + static_cast<ptrdiff_t>(press.row));
                lv->clearSelection();
                refreshFilterUI();
                return true;
            }
            return false;
        };
    };
    wireRuleList(lvExcl, &draft->excludes, false);
    wireRuleList(lvIncl, &draft->includes, true);

    if (btnAddExcl) {
        btnAddExcl->onClick = [txtNewExcl, draft, refreshFilterUI]() {
            if (!txtNewExcl) return;
            std::string pat = normalizeFilterRule(txtNewExcl->getText());
            if (!pat.empty() && std::find(draft->excludes.begin(), draft->excludes.end(), pat) == draft->excludes.end()) {
                draft->excludes.push_back(std::move(pat));
            }
            txtNewExcl->setText("");
            refreshFilterUI();
        };
    }
    if (btnAddIncl) {
        btnAddIncl->onClick = [txtNewIncl, draft, refreshFilterUI]() {
            if (!txtNewIncl) return;
            std::string pat = normalizeFilterRule(txtNewIncl->getText());
            if (!pat.empty() && std::find(draft->includes.begin(), draft->includes.end(), pat) == draft->includes.end()) {
                draft->includes.push_back(std::move(pat));
            }
            txtNewIncl->setText("");
            refreshFilterUI();
        };
    }

    auto wirePresetChip = [draft, refreshFilterUI](velo::FilterChip* chip, std::vector<std::string> patterns) {
        if (!chip) return;
        chip->onClick = [chip, draft, patterns = std::move(patterns), refreshFilterUI]() {
            if (chip->isChecked()) {
                for (const auto& p : patterns) {
                    if (std::find(draft->excludes.begin(), draft->excludes.end(), p) == draft->excludes.end()) {
                        draft->excludes.push_back(p);
                    }
                }
            } else {
                for (const auto& p : patterns) {
                    draft->excludes.erase(std::remove(draft->excludes.begin(), draft->excludes.end(), p),
                                          draft->excludes.end());
                }
            }
            refreshFilterUI();
        };
    };
    wirePresetChip(chipWinSys, windowsSystemIgnorePatterns());
    wirePresetChip(chipMeta, osMetadataIgnorePatterns());
    wirePresetChip(chipTemp, tempFilesIgnorePatterns());
    wirePresetChip(chipDev, devArtifactsIgnorePatterns());

    if (btnExamples) {
        btnExamples->onClick = [&dlg]() {
            velo::showMessageBox(
                dlg, "Filter Pattern Examples",
                "You can type simple wildcards/paths (auto-converted to Unison rules) or full Unison syntax:\n\n"
                "  *.tmp               Exclude all .tmp files everywhere (Name *.tmp)\n"
                "  thumbs.db           Exclude files named thumbs.db everywhere (Name thumbs.db)\n"
                "  node_modules        Exclude any folder named node_modules (Name node_modules)\n"
                "  \\build\\             Exclude the top-level 'build' folder (Path build)\n"
                "  docs/drafts         Exclude a specific relative subpath (Path docs/drafts)\n"
                "  Regex .*\\.bak$      Regular expression match on relative path\n\n"
                "Tip: Use 'Include (Override Exclusions)' to rescue specific files from an Exclude rule.",
                {"Got it"});
        };
    }

    const std::vector<std::string> sizeUnits = {"(None)", "Bytes", "KB", "MB", "GB"};
    if (cmbMinSizeUnit) {
        cmbMinSizeUnit->setItems(sizeUnits);
        cmbMinSizeUnit->setSelectedIndex(sizeUnitToIdx(draft->minSizeUnit));
        cmbMinSizeUnit->onSelectionChanged = [cmbMinSizeUnit, draft, idxToSizeUnit, refreshFilterUI]() {
            draft->minSizeUnit = idxToSizeUnit(cmbMinSizeUnit->selectedIndex());
            refreshFilterUI();
        };
    }
    if (cmbMaxSizeUnit) {
        cmbMaxSizeUnit->setItems(sizeUnits);
        cmbMaxSizeUnit->setSelectedIndex(sizeUnitToIdx(draft->maxSizeUnit));
        cmbMaxSizeUnit->onSelectionChanged = [cmbMaxSizeUnit, draft, idxToSizeUnit, refreshFilterUI]() {
            draft->maxSizeUnit = idxToSizeUnit(cmbMaxSizeUnit->selectedIndex());
            refreshFilterUI();
        };
    }
    if (txtMinSize) {
        txtMinSize->setText(std::to_string(draft->minSizeValue));
        txtMinSize->onTextChanged = [txtMinSize, draft, parsePositiveInt, refreshFilterUI]() {
            draft->minSizeValue = parsePositiveInt(txtMinSize->getText(), 0);
            refreshFilterUI();
        };
    }
    if (txtMaxSize) {
        txtMaxSize->setText(std::to_string(draft->maxSizeValue));
        txtMaxSize->onTextChanged = [txtMaxSize, draft, parsePositiveInt, refreshFilterUI]() {
            draft->maxSizeValue = parsePositiveInt(txtMaxSize->getText(), 0);
            refreshFilterUI();
        };
    }

    if (cmbTimeSpan) {
        cmbTimeSpan->setItems({"(None)", "Today", "This week", "This month", "This year", "Last X days"});
        cmbTimeSpan->setSelectedIndex(timeKindToIdx(draft->timeSpanKind));
        cmbTimeSpan->onSelectionChanged = [cmbTimeSpan, draft, idxToTimeKind, refreshFilterUI]() {
            draft->timeSpanKind = idxToTimeKind(cmbTimeSpan->selectedIndex());
            refreshFilterUI();
        };
    }
    if (txtTimeDays) {
        txtTimeDays->setText(std::to_string(draft->timeSpanDays));
        txtTimeDays->onTextChanged = [txtTimeDays, draft, parsePositiveInt, refreshFilterUI]() {
            draft->timeSpanDays = std::max(1, static_cast<int>(parsePositiveInt(txtTimeDays->getText(), 1)));
            refreshFilterUI();
        };
    }

    if (btnFilterDefault) {
        btnFilterDefault->onClick = [draft, cmbMinSizeUnit, cmbMaxSizeUnit, cmbTimeSpan, txtMinSize, txtMaxSize,
                                     txtTimeDays, refreshFilterUI]() {
            draft->excludes     = defaultIgnorePatterns();
            draft->includes.clear();
            draft->minSizeValue = 0;
            draft->minSizeUnit  = SizeUnit::None;
            draft->maxSizeValue = 0;
            draft->maxSizeUnit  = SizeUnit::None;
            draft->timeSpanKind = TimeSpanKind::None;
            draft->timeSpanDays = 7;
            if (cmbMinSizeUnit) cmbMinSizeUnit->setSelectedIndex(0);
            if (cmbMaxSizeUnit) cmbMaxSizeUnit->setSelectedIndex(0);
            if (cmbTimeSpan) cmbTimeSpan->setSelectedIndex(0);
            if (txtMinSize) txtMinSize->setText("0");
            if (txtMaxSize) txtMaxSize->setText("0");
            if (txtTimeDays) txtTimeDays->setText("7");
            refreshFilterUI();
        };
    }
    if (btnFilterClear) {
        btnFilterClear->onClick = [draft, cmbMinSizeUnit, cmbMaxSizeUnit, cmbTimeSpan, txtMinSize, txtMaxSize,
                                   txtTimeDays, refreshFilterUI]() {
            draft->excludes.clear();
            draft->includes.clear();
            draft->minSizeValue = 0;
            draft->minSizeUnit  = SizeUnit::None;
            draft->maxSizeValue = 0;
            draft->maxSizeUnit  = SizeUnit::None;
            draft->timeSpanKind = TimeSpanKind::None;
            draft->timeSpanDays = 7;
            if (cmbMinSizeUnit) cmbMinSizeUnit->setSelectedIndex(0);
            if (cmbMaxSizeUnit) cmbMaxSizeUnit->setSelectedIndex(0);
            if (cmbTimeSpan) cmbTimeSpan->setSelectedIndex(0);
            if (txtMinSize) txtMinSize->setText("0");
            if (txtMaxSize) txtMaxSize->setText("0");
            if (txtTimeDays) txtTimeDays->setText("7");
            refreshFilterUI();
        };
    }

    refreshFilterUI();

    // ---- Comparison and synchronization widgets ----
    auto* cmbSyncMode       = dlg.getById<velo::ComboBox>("cmbSyncMode");
    auto* chkSyncTimes      = dlg.getById<velo::CheckBox>("chkSyncTimes");
    auto* chkIgnoreArch     = dlg.getById<velo::CheckBox>("chkIgnoreArchives");
    auto* chkOpenEachFile   = dlg.getById<velo::CheckBox>("chkOpenEachFile");
    auto* chkParallelHash   = dlg.getById<velo::CheckBox>("chkParallelHash");
    auto* chkBigDel         = dlg.getById<velo::CheckBox>("chkBigDel");
    auto* chkMerge          = dlg.getById<velo::CheckBox>("chkConfirmMerge");
    auto* chkAuto           = dlg.getById<velo::CheckBox>("chkAutoAccept");
    auto* lblArchiveDir       = dlg.getById<velo::Label>("lblArchiveDir");
    auto* btnOpenArchiveDir   = dlg.getById<velo::Button>("btnOpenArchiveDir");
    auto* lblEngineExe        = dlg.getById<velo::Label>("lblEngineExe");
    auto* btnCopyEngineExe    = dlg.getById<velo::Button>("btnCopyEngineExe");
    auto* btnOpenWinSecurity  = dlg.getById<velo::Button>("btnOpenWinSecurity");
    auto* btnOk               = dlg.getById<velo::Button>("dlgSetOk");
    auto* btnCancel           = dlg.getById<velo::Button>("dlgSetCancel");

    if (cmbSyncMode) {
        cmbSyncMode->setItems({
            "Two-way (Unison stateful archive)",
            "Mirror (Left -> Right, exact copy)",
            "Mirror (Right -> Left, exact copy)",
            "Update (Left -> Right, no deletions)",
            "Update (Right -> Left, no deletions)",
        });
        int modeIdx = 0;
        switch (settings_.syncMode) {
        case SyncMode::MirrorLeft:  modeIdx = 1; break;
        case SyncMode::MirrorRight: modeIdx = 2; break;
        case SyncMode::UpdateLeft:  modeIdx = 3; break;
        case SyncMode::UpdateRight: modeIdx = 4; break;
        case SyncMode::TwoWay:
        default:                    modeIdx = 0; break;
        }
        cmbSyncMode->setSelectedIndex(modeIdx);
    }
    if (chkSyncTimes) chkSyncTimes->setChecked(settings_.syncTimes);
    if (chkIgnoreArch) chkIgnoreArch->setChecked(settings_.ignoreArchives);
    if (chkOpenEachFile) chkOpenEachFile->setChecked(settings_.openEachFile);
    auto* chkDetectMoves = dlg.getById<velo::CheckBox>("chkDetectMoves");
    chkDetectMoves->setChecked(settings_.detectMoves);
    auto* chkRecycle       = dlg.getById<velo::CheckBox>("chkRecycle");
    auto* txtRecycleFolder = dlg.getById<velo::TextBox>("txtRecycleFolder");
    auto* btnRecycleFolder = dlg.getById<velo::Button>("btnRecycleFolder");
    auto refreshRecycle    = [chkRecycle, txtRecycleFolder, btnRecycleFolder]() {
        txtRecycleFolder->setEnabled(chkRecycle->isChecked());
        btnRecycleFolder->setEnabled(chkRecycle->isChecked());
    };
    chkRecycle->setChecked(settings_.recycleBin);
    chkRecycle->onChanged = refreshRecycle;
    refreshRecycle();
    txtRecycleFolder->setText(settings_.recycleFolder);
    btnRecycleFolder->onClick = [&dlg, txtRecycleFolder]() {
        velo::openFolderDialog(dlg, [txtRecycleFolder](std::optional<std::string> chosen) {
            if (chosen) txtRecycleFolder->setText(*chosen);
        }, txtRecycleFolder->getText());
    };
    auto* optTimeSize  = dlg.getById<velo::RadioButton>("optCompareTimeSize");
    auto* optContent   = dlg.getById<velo::RadioButton>("optCompareContent");
    auto* txtTimeShift = dlg.getById<velo::TextBox>("txtTimeShift");
    auto* lblTimeShift = dlg.getById<velo::Label>("lblTimeShift");
    if (auto* chosen = settings_.compareBy == CompareBy::TimeSize  ? optTimeSize
                       : settings_.compareBy == CompareBy::Content ? optContent
                                                                   : dlg.getById<velo::RadioButton>("optCompareAuto"))
        chosen->setChecked(true);
    auto refreshTimeShift = [txtTimeShift, lblTimeShift]() {
        if (!txtTimeShift || !lblTimeShift) return;
        lblTimeShift->setText(isValidTimeShift(txtTimeShift->getText())
                                  ? "Times that differ by exactly this much count as equal. Example: 1 or 1, 4:30"
                                  : "Not a valid time shift. Enter hours, or hours and minutes, up to 24:00. "
                                    "Separate several with commas. Example: 1, 4:30");
    };
    if (txtTimeShift) {
        txtTimeShift->setText(settings_.timeShift);
        txtTimeShift->onTextChanged = refreshTimeShift;
    }
    refreshTimeShift();
    if (chkParallelHash)
        chkParallelHash->setChecked(settings_.parallelReads != ParallelReads::Off);
    if (chkBigDel) chkBigDel->setChecked(settings_.confirmBigDeletes);
    if (chkMerge) chkMerge->setChecked(settings_.confirmMerge);
    if (chkAuto) chkAuto->setChecked(settings_.autoAccept);

    if (lblArchiveDir) {
        lblArchiveDir->setText(archiveDir_.empty() ? "(Engine not ready)" : archiveDir_);
        if (!archiveDir_.empty()) lblArchiveDir->setToolTip(archiveDir_);
    }
    if (btnOpenArchiveDir) {
        btnOpenArchiveDir->setEnabled(!archiveDir_.empty());
        btnOpenArchiveDir->setToolTip("Open the Unison archive and profiles folder in File Explorer");
        btnOpenArchiveDir->onClick = [this]() { openDirectoryInShell(archiveDir_); };
    }
    if (lblEngineExe) {
        lblEngineExe->setText(engineExePath_.empty() ? "(Engine path unavailable)" : engineExePath_);
        if (!engineExePath_.empty()) lblEngineExe->setToolTip(engineExePath_);
    }
    if (btnCopyEngineExe) {
        btnCopyEngineExe->setEnabled(!engineExePath_.empty());
        btnCopyEngineExe->setToolTip("Copy the unison.exe path to the clipboard for adding a Process exclusion");
        btnCopyEngineExe->onClick = [this, btnCopyEngineExe]() {
            if (!engineExePath_.empty()) {
                SDL_SetClipboardText(engineExePath_.c_str());
                btnCopyEngineExe->setText("Copied!");
            }
        };
    }
    if (btnOpenWinSecurity) {
        btnOpenWinSecurity->setToolTip(
            "Open Windows Security (go to Virus & threat protection -> Manage settings -> Exclusions -> Add an exclusion -> Process)");
        btnOpenWinSecurity->onClick = []() { openDirectoryInShell("ms-settings:windowsdefender"); };
    }

    if (btnCancel) btnCancel->onClick = [&dlg]() { dlg.close(); };
    if (btnOk) {
        btnOk->onClick = [this, &dlg, draft, cmbSyncMode, chkSyncTimes, chkIgnoreArch, chkOpenEachFile, chkBigDel,
                          chkParallelHash, chkMerge, chkAuto, txtNewExcl, txtNewIncl, optTimeSize, optContent,
                          txtTimeShift, chkDetectMoves, chkRecycle, txtRecycleFolder]() {
            const std::string timeShift = txtTimeShift ? trimSpaces(txtTimeShift->getText()) : std::string();
            if (!isValidTimeShift(timeShift)) {
                // The text under the box says what is wrong
                if (auto* tabs = dlg.getById<velo::TabControl>("settingsTabs")) tabs->setSelectedIndex(0);
                return;
            }
            // If user typed a rule without clicking Add, capture it automatically so nothing is lost
            if (txtNewExcl && !txtNewExcl->getText().empty()) {
                std::string pat = normalizeFilterRule(txtNewExcl->getText());
                if (!pat.empty() &&
                    std::find(draft->excludes.begin(), draft->excludes.end(), pat) == draft->excludes.end()) {
                    draft->excludes.push_back(std::move(pat));
                }
            }
            if (txtNewIncl && !txtNewIncl->getText().empty()) {
                std::string pat = normalizeFilterRule(txtNewIncl->getText());
                if (!pat.empty() &&
                    std::find(draft->includes.begin(), draft->includes.end(), pat) == draft->includes.end()) {
                    draft->includes.push_back(std::move(pat));
                }
            }

            SyncSettings next = settings_;
            if (cmbSyncMode) {
                switch (cmbSyncMode->selectedIndex()) {
                case 1:  next.syncMode = SyncMode::MirrorLeft; break;
                case 2:  next.syncMode = SyncMode::MirrorRight; break;
                case 3:  next.syncMode = SyncMode::UpdateLeft; break;
                case 4:  next.syncMode = SyncMode::UpdateRight; break;
                default: next.syncMode = SyncMode::TwoWay; break;
                }
            }
            next.compareBy         = optTimeSize && optTimeSize->isChecked() ? CompareBy::TimeSize
                                     : optContent && optContent->isChecked() ? CompareBy::Content
                                                                             : CompareBy::Automatic;
            next.timeShift         = timeShift;
            next.detectMoves       = chkDetectMoves->isChecked();
            next.recycleBin        = chkRecycle->isChecked();
            next.recycleFolder     = trimSpaces(txtRecycleFolder->getText());
            next.syncTimes         = chkSyncTimes ? chkSyncTimes->isChecked() : true;
            next.ignoreArchives    = chkIgnoreArch ? chkIgnoreArch->isChecked() : false;
            next.openEachFile      = chkOpenEachFile ? chkOpenEachFile->isChecked() : false;
            // Unchecking turns parallel reads off. Checking keeps a forced
            // CLI setting and otherwise restores automatic detection.
            if (chkParallelHash && !chkParallelHash->isChecked())
                next.parallelReads = ParallelReads::Off;
            else if (next.parallelReads == ParallelReads::Off)
                next.parallelReads = ParallelReads::Automatic;
            next.confirmBigDeletes = chkBigDel ? chkBigDel->isChecked() : true;
            next.confirmMerge      = chkMerge ? chkMerge->isChecked() : false;
            next.autoAccept        = chkAuto ? chkAuto->isChecked() : false;
            next.ignorePatterns    = draft->excludes;
            next.includePatterns   = draft->includes;
            next.minSizeValue      = draft->minSizeValue;
            next.minSizeUnit       = draft->minSizeUnit;
            next.maxSizeValue      = draft->maxSizeValue;
            next.maxSizeUnit       = draft->maxSizeUnit;
            next.timeSpanKind      = draft->timeSpanKind;
            next.timeSpanDays      = draft->timeSpanDays;
            dlg.close();
            if (onSettingsChanged) onSettingsChanged(next);
        };
    }
    return dlg;
}

void VeloSyncView::showConfirmPrompt(int promptId, const std::string& title, const std::string& message,
                                     const std::string& acceptLabel, const std::string& cancelLabel) {
    // The sync waits for the answer, so not behind a minimized window
    velo::Window& parent = dialogParent();
    if (&parent != &window_) parent.bringToFront();
    velo::showMessageBox(parent, title, message, {cancelLabel, acceptLabel}, [this, promptId](int choice) {
        if (onPromptReply) onPromptReply(promptId, choice == 1);
    });
}

void VeloSyncView::askConfirm(const std::string& title, const std::string& message, const std::string& acceptLabel,
                              const std::string& cancelLabel, std::function<void(bool)> onAnswer) {
    questionBox_ = &velo::showMessageBox(window_, title, message, {cancelLabel, acceptLabel},
                                         [this, onAnswer = std::move(onAnswer)](int button) {
                                             questionBox_ = nullptr;
                                             onAnswer(button == 1);
                                         });
}

void VeloSyncView::askDeletions(const std::string& title, const std::string& message,
                                std::function<void(DeletionChoice)> onChoice) {
    questionBox_ = &velo::showMessageBox(window_, title, message, {"Review deletions", "Cancel", "Delete and sync"},
                                         [this, onChoice = std::move(onChoice)](int button) {
                                             questionBox_ = nullptr;
                                             onChoice(button == 0   ? DeletionChoice::Review
                                                      : button == 2 ? DeletionChoice::Delete
                                                                    : DeletionChoice::Cancel);
                                         });
}

void VeloSyncView::askUnsaved(const UnsavedPrompt& prompt, std::function<void(UnsavedChoice)> onChoice) {
    using C = UnsavedChoice;
    const auto choices = prompt.canSave ? std::vector<C>{C::Save, C::Discard, C::Cancel}
                                        : std::vector<C>{C::Cancel, C::Discard};
    const auto labels  = prompt.canSave ? std::vector<std::string>{"Save", "Don't save", "Cancel"}
                                        : std::vector<std::string>{"Cancel", "Discard changes"};
    questionBox_ = &velo::showMessageBox(window_, "Unsaved changes", prompt.message, labels,
                                        [this, choices, onChoice = std::move(onChoice)](int button) {
                                            questionBox_ = nullptr;
                                            onChoice(button < 0 ? C::Cancel : choices[static_cast<size_t>(button)]);
                                        });
}

} // namespace unison
