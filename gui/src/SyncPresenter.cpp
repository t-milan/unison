#include "SyncPresenter.h"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace unison {

namespace {

std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) out.push_back(static_cast<char>(std::tolower(c)));
    return out;
}

bool containsInsensitive(std::string_view haystack, std::string_view needle) {
    if (needle.empty()) return true;
    return toLowerAscii(haystack).find(toLowerAscii(needle)) != std::string::npos;
}

} // namespace

SyncPresenter::SyncPresenter(IEngineClient& engine, ISyncView& view) : engine_(engine), view_(view) {
    wireEngineCallbacks();
    wireViewCallbacks();
    view_.setWindowTitle("Unison");
    view_.setRootHeaders(root1Label_, root2Label_, "Select or create a profile to begin.");
    view_.setStatusText("Starting Unison engine...");
    view_.setProgress(0.0, false);
    view_.setDetailsText("No item selected.");
    updateCapabilities();
}

bool SyncPresenter::initialize(std::string& errorOut) {
    if (!engine_.start(errorOut)) {
        view_.setStatusText("Engine failed to start.");
        view_.showError("Unison Engine Error", errorOut);
        return false;
    }
    return true;
}

void SyncPresenter::shutdown() { engine_.stop(); }

void SyncPresenter::wireEngineCallbacks() {
    engine_.onReady = [this](const EngineReadyInfo& info) {
        engineVersion_ = info.unisonVersion;
        view_.setWindowTitle("Unison " + engineVersion_);
        view_.setStatusText("Ready — loading profiles...");
        refreshProfiles();
    };

    engine_.onStatus = [this](const std::string& msg) {
        if (!msg.empty()) view_.setStatusText(msg);
    };

    engine_.onWarning = [this](const std::string& msg) {
        if (!msg.empty()) view_.setStatusText("Warning: " + msg);
    };

    engine_.onScanProgress = [this](const std::string& path) {
        if (state_ == BusyState::Scanning) {
            view_.setStatusText(path.empty() ? "Scanning..." : ("Scanning: " + path));
        }
    };

    engine_.onTransferProgress = [this](const TransferProgress& p) {
        if (state_ != BusyState::Syncing) return;
        std::ostringstream oss;
        oss << "Syncing " << p.itemsDone << "/" << p.itemsTotal << " (" << static_cast<int>(p.percent) << "%) — "
            << formatBytes(p.bytesDone) << " / " << formatBytes(p.bytesTotal);
        if (p.rateBps > 0.0) {
            oss << "  (" << formatBytes(static_cast<int64_t>(p.rateBps)) << "/s";
            if (!p.eta.empty() && p.eta != "--:--") oss << ", ETA " << p.eta;
            oss << ")";
        }
        view_.setStatusText(oss.str());
        view_.setProgress(std::clamp(p.percent / 100.0, 0.0, 1.0), true);
    };

    engine_.onItemDone = [this](const ItemDoneEvent& ev) {
        if (ev.index >= 0 && static_cast<size_t>(ev.index) < allItems_.size()) {
            allItems_[ev.index].syncStatus = ev.status;
            allItems_[ev.index].syncError  = ev.error;
            for (size_t vis = 0; vis < visibleToAll_.size(); ++vis) {
                if (visibleToAll_[vis] == static_cast<size_t>(ev.index)) {
                    view_.updateRow(vis, makeRowViewModel(allItems_[ev.index]));
                    break;
                }
            }
            updateDetailsForSelection();
        }
    };

    engine_.onPrompt = [this](const PromptEvent& ev) {
        if (ev.kind == "confirm_big_deletes") {
            view_.showConfirmPrompt(ev.promptId, "Confirm Large Deletion", ev.message, "Delete Anyway", "Cancel Sync");
        } else if (ev.kind == "confirm_merge") {
            std::string title = ev.title.empty() ? "Confirm Merge Result" : ev.title;
            view_.showConfirmPrompt(ev.promptId, title, ev.message, "Commit Merge", "Discard");
        } else {
            view_.showConfirmPrompt(ev.promptId, "Confirm Action", ev.message, "Continue", "Cancel");
        }
    };

    engine_.onDisconnected = [this](const std::string& reason) {
        state_     = BusyState::Idle;
        rootsOpen_ = false;
        hasScanned_ = false;
        view_.setProgress(0.0, false);
        view_.setStatusText("Disconnected: " + reason);
        updateCapabilities();
    };
}

void SyncPresenter::wireViewCallbacks() {
    view_.onProfileSelected = [this](const std::string& name) { openProfile(name); };
    view_.onCreateProfile   = [this](const std::string& name, const std::string& r1, const std::string& r2,
                                   const std::string& label) { createProfile(name, r1, r2, label); };
    view_.onOpenRoots       = [this](const std::string& r1, const std::string& r2) { openRoots(r1, r2); };
    view_.onDeleteProfile   = [this]() { deleteCurrentProfile(); };
    view_.onRefreshProfiles = [this]() { refreshProfiles(); };
    view_.onScan            = [this]() { runScan(); };
    view_.onSync            = [this]() { runSync(); };
    view_.onAbort           = [this]() { abortSync(); };
    view_.onSetDirection    = [this](const std::vector<size_t>& rows, const std::string& dir) {
        applyDirection(rows, dir);
    };
    view_.onIgnoreItem = [this](size_t row, const std::string& mode) { applyIgnore(row, mode); };
    view_.onDiffItem   = [this](size_t row) { requestDiff(row); };

    view_.onFilterTextChanged = [this](const std::string& text) {
        filterText_ = text;
        rebuildVisibleRows();
    };
    view_.onFilterModeChanged = [this](FilterMode mode) {
        filterMode_ = mode;
        rebuildVisibleRows();
    };
    view_.onHeaderClicked = [this](int col) {
        if (sortColumn_ == col) {
            sortAscending_ = !sortAscending_;
        } else {
            sortColumn_    = col;
            sortAscending_ = true;
        }
        view_.setSortIndicator(sortColumn_, sortAscending_);
        rebuildVisibleRows();
    };
    view_.onSelectionChanged = [this](const std::vector<size_t>& rows) {
        selectedVisibleRows_ = rows;
        updateCapabilities();
        updateDetailsForSelection();
    };
    view_.onPromptReply = [this](int promptId, bool accepted) { engine_.replyPrompt(promptId, accepted); };
}

void SyncPresenter::refreshProfiles(const std::string& autoOpenName) {
    engine_.listProfiles(
        [this, autoOpenName](std::vector<ProfileInfo> list) {
            profiles_ = std::move(list);
            view_.setProfiles(profiles_, activeProfile_);
            if (!autoOpenName.empty()) {
                openProfile(autoOpenName);
            } else if (profiles_.empty()) {
                view_.setStatusText("No profiles found. Create a profile or open two folders to sync.");
            } else if (!rootsOpen_) {
                view_.setStatusText("Ready — " + std::to_string(profiles_.size()) +
                                    (profiles_.size() == 1 ? " profile available." : " profiles available."));
            }
            updateCapabilities();
        },
        [this](const std::string&, const std::string& msg) {
            view_.setStatusText("Failed to list profiles: " + msg);
            view_.showError("Profile Error", msg);
        });
}

void SyncPresenter::createProfile(const std::string& name, const std::string& root1, const std::string& root2,
                                  const std::string& label) {
    if (state_ != BusyState::Idle) return;
    engine_.createProfile(
        name, root1, root2, label,
        [this](ProfileInfo created) {
            view_.setStatusText("Created profile '" + created.name + "'.");
            refreshProfiles(created.name);
        },
        [this](const std::string&, const std::string& msg) { view_.showError("Create Profile Failed", msg); });
}

void SyncPresenter::deleteCurrentProfile() {
    if (state_ != BusyState::Idle || activeProfile_.empty()) return;
    std::string target = activeProfile_;
    engine_.closeProfile(
        [this, target]() {
            rootsOpen_  = false;
            hasScanned_ = false;
            activeProfile_.clear();
            allItems_.clear();
            visibleToAll_.clear();
            selectedVisibleRows_.clear();
            summary_ = {};
            view_.setRows({});
            view_.setDetailsText("No item selected.");
            view_.setRootHeaders("Replica 1", "Replica 2", "Select or create a profile to begin.");
            engine_.deleteProfile(
                target,
                [this, target]() {
                    view_.setStatusText("Deleted profile '" + target + "'.");
                    refreshProfiles();
                },
                [this](const std::string&, const std::string& msg) {
                    view_.showError("Delete Profile Failed", msg);
                    refreshProfiles();
                });
        },
        [this](const std::string&, const std::string& msg) { view_.showError("Close Profile Failed", msg); });
}

void SyncPresenter::openProfile(const std::string& name) {
    if (state_ != BusyState::Idle || name.empty()) return;
    state_ = BusyState::Opening;
    view_.setStatusText("Opening profile '" + name + "'...");
    updateCapabilities();

    engine_.openProfile(
        name,
        [this](OpenProfileResult res) {
            activeProfile_ = res.profile;
            root1_         = res.root1;
            root2_         = res.root2;
            root1Label_    = res.root1Label.empty() ? "Replica 1" : res.root1Label;
            root2Label_    = res.root2Label.empty() ? "Replica 2" : res.root2Label;
            rootsOpen_     = true;
            hasScanned_    = false;
            allItems_.clear();
            visibleToAll_.clear();
            selectedVisibleRows_.clear();
            summary_ = {};
            view_.setProfiles(profiles_, activeProfile_);
            view_.setRootHeaders(root1Label_, root2Label_, root1_ + "  <->  " + root2_);
            view_.setWindowTitle("Unison — " + activeProfile_);
            view_.setRows({});
            state_ = BusyState::Idle;
            updateCapabilities();
            runScan();
        },
        [this](const std::string&, const std::string& msg) {
            state_ = BusyState::Idle;
            updateCapabilities();
            view_.setStatusText("Failed to open profile: " + msg);
            view_.showError("Open Profile Failed", msg);
        });
}

void SyncPresenter::openRoots(const std::string& root1, const std::string& root2) {
    if (state_ != BusyState::Idle || root1.empty() || root2.empty()) return;
    state_ = BusyState::Opening;
    view_.setStatusText("Connecting roots...");
    updateCapabilities();

    engine_.openRoots(
        root1, root2,
        [this](OpenProfileResult res) {
            activeProfile_.clear();
            root1_      = res.root1;
            root2_      = res.root2;
            root1Label_ = res.root1Label.empty() ? "Replica 1" : res.root1Label;
            root2Label_ = res.root2Label.empty() ? "Replica 2" : res.root2Label;
            rootsOpen_  = true;
            hasScanned_ = false;
            allItems_.clear();
            visibleToAll_.clear();
            selectedVisibleRows_.clear();
            summary_ = {};
            view_.setProfiles(profiles_, "");
            view_.setRootHeaders(root1Label_, root2Label_, root1_ + "  <->  " + root2_);
            view_.setWindowTitle("Unison — Ad-hoc Sync");
            view_.setRows({});
            state_ = BusyState::Idle;
            updateCapabilities();
            runScan();
        },
        [this](const std::string&, const std::string& msg) {
            state_ = BusyState::Idle;
            updateCapabilities();
            view_.setStatusText("Failed to open roots: " + msg);
            view_.showError("Open Roots Failed", msg);
        });
}

void SyncPresenter::runScan() {
    if (state_ != BusyState::Idle || !rootsOpen_) return;
    state_ = BusyState::Scanning;
    view_.setStatusText("Scanning replicas for changes...");
    view_.setProgress(0.0, false);
    updateCapabilities();

    engine_.scan(
        [this](ScanResult res) {
            state_      = BusyState::Idle;
            hasScanned_ = !res.items.empty();
            allItems_   = std::move(res.items);
            summary_    = res.summary;
            selectedVisibleRows_.clear();
            rebuildVisibleRows();
            if (allItems_.empty()) {
                view_.setStatusText(res.anyEqualUpdates
                                        ? "Replicas are in sync (changed identically since last sync)."
                                        : "Replicas are in sync — no differences found.");
            } else {
                view_.setStatusText(formatSummaryBanner());
            }
            updateCapabilities();
            updateDetailsForSelection();
        },
        [this](const std::string&, const std::string& msg) {
            state_ = BusyState::Idle;
            updateCapabilities();
            view_.setStatusText("Scan failed: " + msg);
            view_.showError("Scan Failed", msg);
        });
}

void SyncPresenter::runSync() {
    if (state_ != BusyState::Idle || !hasScanned_ || allItems_.empty()) return;
    state_ = BusyState::Syncing;
    view_.setStatusText("Starting synchronization...");
    view_.setProgress(0.0, true);
    updateCapabilities();

    engine_.sync(
        false,
        [this](SyncResult res) {
            state_      = BusyState::Idle;
            hasScanned_ = false;
            view_.setProgress(res.aborted ? 0.0 : 1.0, !res.aborted);

            std::ostringstream oss;
            if (res.aborted) {
                oss << "Synchronization cancelled (" << res.transferred << " transferred, " << res.notStarted
                    << " not started).";
            } else if (!res.failed.empty()) {
                oss << "Synchronization incomplete: " << res.transferred << " transferred, " << res.skipped
                    << " skipped, " << res.failed.size() << " failed.";
            } else {
                oss << "Synchronization complete: " << res.transferred << " transferred, " << res.skipped
                    << " skipped, 0 failed.";
            }
            view_.setStatusText(oss.str());
            updateCapabilities();
        },
        [this](const std::string&, const std::string& msg) {
            state_      = BusyState::Idle;
            hasScanned_ = false;
            view_.setProgress(0.0, false);
            view_.setStatusText("Synchronization failed: " + msg);
            updateCapabilities();
            view_.showError("Synchronization Failed", msg);
        });
}

void SyncPresenter::abortSync() {
    if (state_ != BusyState::Syncing) return;
    view_.setStatusText("Aborting synchronization...");
    engine_.abortSync();
}

void SyncPresenter::applyDirection(const std::vector<size_t>& visibleRows, const std::string& direction) {
    if (state_ != BusyState::Idle || !hasScanned_ || visibleRows.empty()) return;
    std::vector<int> indices;
    indices.reserve(visibleRows.size());
    for (size_t vis : visibleRows) {
        if (vis < visibleToAll_.size()) {
            indices.push_back(allItems_[visibleToAll_[vis]].index);
        }
    }
    if (indices.empty()) return;

    engine_.setDirection(
        indices, direction,
        [this](DirectionResult res) {
            allItems_ = std::move(res.items);
            summary_  = res.summary;
            rebuildVisibleRows();
            view_.setStatusText(formatSummaryBanner());
            updateCapabilities();
            updateDetailsForSelection();
        },
        [this](const std::string&, const std::string& msg) { view_.showError("Action Failed", msg); });
}

void SyncPresenter::applyIgnore(size_t visibleRow, const std::string& mode) {
    if (state_ != BusyState::Idle || !hasScanned_ || visibleRow >= visibleToAll_.size()) return;
    int engineIdx = allItems_[visibleToAll_[visibleRow]].index;
    engine_.ignoreItem(
        engineIdx, mode,
        [this](IgnoreResult res) {
            allItems_   = std::move(res.items);
            summary_    = res.summary;
            hasScanned_ = !allItems_.empty();
            selectedVisibleRows_.clear();
            rebuildVisibleRows();
            view_.setStatusText("Ignored (" + res.pattern + ") — " + formatSummaryBanner());
            updateCapabilities();
            updateDetailsForSelection();
        },
        [this](const std::string&, const std::string& msg) { view_.showError("Ignore Failed", msg); });
}

void SyncPresenter::requestDiff(size_t visibleRow) {
    if (state_ != BusyState::Idle || !hasScanned_ || visibleRow >= visibleToAll_.size()) return;
    int engineIdx = allItems_[visibleToAll_[visibleRow]].index;
    engine_.diffItem(
        engineIdx,
        [this](DiffResult res) {
            std::string title = res.title.empty() ? "File Differences" : res.title;
            std::string body  = res.text.empty() ? "(No textual differences)" : res.text;
            view_.showDiffDialog(title, body);
        },
        [this](const std::string&, const std::string& msg) { view_.showError("Diff Unavailable", msg); });
}

void SyncPresenter::rebuildVisibleRows() {
    visibleToAll_.clear();
    for (size_t i = 0; i < allItems_.size(); ++i) {
        const auto& item = allItems_[i];
        bool modeOk      = true;
        switch (filterMode_) {
        case FilterMode::All: modeOk = true; break;
        case FilterMode::Conflicts: modeOk = item.isConflict; break;
        case FilterMode::LeftToRight: modeOk = (item.direction == "left_to_right"); break;
        case FilterMode::RightToLeft: modeOk = (item.direction == "right_to_left"); break;
        case FilterMode::Errors: modeOk = (item.kind == "problem" || item.partial || item.syncStatus == "failed"); break;
        }
        if (!modeOk) continue;
        if (!containsInsensitive(item.displayPath, filterText_) && !containsInsensitive(item.path, filterText_)) {
            continue;
        }
        visibleToAll_.push_back(i);
    }

    auto cmp = [this](size_t a, size_t b) {
        const auto& ia = allItems_[a];
        const auto& ib = allItems_[b];
        int diff       = 0;
        switch (sortColumn_) {
        case 0: diff = ia.path.compare(ib.path); break;
        case 1: diff = ia.root1Short.compare(ib.root1Short); break;
        case 2: diff = ia.direction.compare(ib.direction); break;
        case 3: diff = ia.root2Short.compare(ib.root2Short); break;
        case 4: diff = (ia.sizeBytes < ib.sizeBytes) ? -1 : (ia.sizeBytes > ib.sizeBytes ? 1 : 0); break;
        case 5: diff = formatItemStatus(ia).compare(formatItemStatus(ib)); break;
        default: diff = ia.path.compare(ib.path); break;
        }
        if (diff == 0) diff = ia.index - ib.index;
        return sortAscending_ ? (diff < 0) : (diff > 0);
    };
    std::stable_sort(visibleToAll_.begin(), visibleToAll_.end(), cmp);

    std::vector<RowViewModel> rows;
    rows.reserve(visibleToAll_.size());
    for (size_t idx : visibleToAll_) {
        rows.push_back(makeRowViewModel(allItems_[idx]));
    }
    view_.setRows(std::move(rows));
}

std::string SyncPresenter::formatActionArrow(const ReconItem& item) {
    if (item.kind == "problem") return "error";
    if (item.direction == "left_to_right") return item.forced ? "====>" : (item.partial ? "--?->" : "---->");
    if (item.direction == "right_to_left") return item.forced ? "<====" : (item.partial ? "<-?--" : "<----");
    if (item.direction == "merge") return item.forced ? "<=M=>" : "<-M->";
    return item.forced ? "<=?=>" : "<-?->";
}

std::string SyncPresenter::formatItemStatus(const ReconItem& item) {
    if (item.syncStatus == "ok") return "Done";
    if (item.syncStatus == "partial") return "Partial";
    if (item.syncStatus == "failed") return "Failed";
    if (item.kind == "problem") return "Error";
    if (item.isConflict) return "Conflict";
    if (item.forced) return "Override";
    if (item.isDeletion) return "Delete";
    return "Ready";
}

RowVisualKind SyncPresenter::visualKindFor(const ReconItem& item) {
    if (item.syncStatus == "ok") return RowVisualKind::Done;
    if (item.syncStatus == "failed" || item.kind == "problem") return RowVisualKind::Error;
    if (item.isConflict) return RowVisualKind::Conflict;
    if (item.direction == "left_to_right") return RowVisualKind::LeftToRight;
    if (item.direction == "right_to_left") return RowVisualKind::RightToLeft;
    if (item.direction == "merge") return RowVisualKind::Merge;
    return RowVisualKind::Normal;
}

RowViewModel SyncPresenter::makeRowViewModel(const ReconItem& item) const {
    RowViewModel vm;
    vm.engineIndex = item.index;
    vm.path        = item.displayPath.empty() ? item.path : item.displayPath;
    vm.root1Text   = item.root1Short.empty() ? (item.root1 ? item.root1->status : "") : item.root1Short;
    vm.actionText  = formatActionArrow(item);
    vm.root2Text   = item.root2Short.empty() ? (item.root2 ? item.root2->status : "") : item.root2Short;
    vm.sizeText    = item.sizeBytes > 0 ? formatBytes(item.sizeBytes) : "";
    vm.statusText  = formatItemStatus(item);
    vm.kind        = visualKindFor(item);
    vm.dimmed      = (item.syncStatus == "ok");
    if (!item.syncError.empty()) {
        vm.tooltip = "Failed: " + item.syncError;
    } else if (!item.problem.empty()) {
        vm.tooltip = item.problem;
    } else if (!item.conflictReason.empty()) {
        vm.tooltip = "Conflict: " + item.conflictReason;
    }
    return vm;
}

std::string SyncPresenter::formatDetails(const ReconItem& item) const {
    std::ostringstream oss;
    oss << item.path;
    if (item.kind == "problem") {
        oss << "\nError: " << item.problem;
        return oss.str();
    }
    if (item.root1) {
        oss << "\n" << root1Label_ << ": " << item.root1->status << " (" << item.root1->type << ")";
        if (!item.root1->details.empty()) oss << "  " << item.root1->details;
        for (const auto& e : item.root1->errors) oss << "\n  [root 1 error] " << e;
    }
    if (item.root2) {
        oss << "\n" << root2Label_ << ": " << item.root2->status << " (" << item.root2->type << ")";
        if (!item.root2->details.empty()) oss << "  " << item.root2->details;
        for (const auto& e : item.root2->errors) oss << "\n  [root 2 error] " << e;
    }
    if (!item.conflictReason.empty()) oss << "\nConflict: " << item.conflictReason;
    if (!item.syncError.empty()) oss << "\nSync failure: " << item.syncError;
    return oss.str();
}

std::string SyncPresenter::formatSummaryBanner() const {
    std::ostringstream oss;
    oss << allItems_.size() << (allItems_.size() == 1 ? " change" : " changes") << " — " << summary_.updatesToDo
        << " to sync, " << summary_.skipped << " skipped";
    if (summary_.totalBytes > 0) {
        oss << " (" << formatBytes(summary_.totalBytes) << " total)";
    }
    return oss.str();
}

void SyncPresenter::updateCapabilities() {
    UiCapabilities caps;
    caps.busy             = (state_ != BusyState::Idle);
    caps.canScan          = (state_ == BusyState::Idle && rootsOpen_);
    caps.canSync          = (state_ == BusyState::Idle && hasScanned_ && summary_.updatesToDo > 0);
    caps.canAbort         = (state_ == BusyState::Syncing);
    caps.canActOnItems    = (state_ == BusyState::Idle && hasScanned_ && !selectedVisibleRows_.empty());
    caps.canDiff          = (state_ == BusyState::Idle && hasScanned_ && selectedVisibleRows_.size() == 1);
    caps.canDeleteProfile = (state_ == BusyState::Idle && !activeProfile_.empty());
    view_.setCapabilities(caps);
}

void SyncPresenter::updateDetailsForSelection() {
    if (selectedVisibleRows_.empty()) {
        view_.setDetailsText(allItems_.empty() ? "No changes." : "Select an item to inspect replica details.");
        return;
    }
    if (selectedVisibleRows_.size() == 1) {
        size_t vis = selectedVisibleRows_[0];
        if (vis < visibleToAll_.size()) {
            view_.setDetailsText(formatDetails(allItems_[visibleToAll_[vis]]));
            return;
        }
    }
    int64_t selBytes = 0;
    for (size_t vis : selectedVisibleRows_) {
        if (vis < visibleToAll_.size()) selBytes += allItems_[visibleToAll_[vis]].sizeBytes;
    }
    std::ostringstream oss;
    oss << selectedVisibleRows_.size() << " items selected";
    if (selBytes > 0) oss << " (" << formatBytes(selBytes) << ")";
    view_.setDetailsText(oss.str());
}

} // namespace unison
