#include "SyncPresenter.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <memory>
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

bool startsWithFolder(const std::string& path, const std::string& prefix) {
    if (prefix.empty()) return true;
    if (path == prefix) return true;
    if (path.size() > prefix.size() && path.compare(0, prefix.size(), prefix) == 0 && path[prefix.size()] == '/') {
        return true;
    }
    return false;
}

struct TreeBuilder {
    std::string name;
    std::string key;
    int itemCount      = 0;
    int64_t totalBytes = 0;
    std::map<std::string, TreeBuilder> children;

    OverviewNode build() const {
        OverviewNode node;
        node.key        = key;
        node.itemCount  = itemCount;
        node.totalBytes = totalBytes;
        std::ostringstream oss;
        oss << name << "  (" << itemCount << (itemCount == 1 ? " item" : " items");
        if (totalBytes > 0) oss << ", " << formatBytes(totalBytes);
        oss << ")";
        node.label = oss.str();
        for (const auto& [k, child] : children) {
            (void)k;
            node.children.push_back(child.build());
        }
        return node;
    }
};

} // namespace

SyncPresenter::SyncPresenter(IEngineClient& engine, ISyncView& view) : engine_(engine), view_(view) {
    pairs_.push_back(FolderPair{"", ""});
    wireEngineCallbacks();
    wireViewCallbacks();

    view_.setWindowTitle("Unison");
    view_.setFolderPairs(pairs_);
    view_.setSettings(settings_);
    view_.setOverviewTree(OverviewNode{"", "All folders  (0 items)", 0, 0, {}}, "");
    view_.setViewFilters(filters_, stats_);
    view_.setStatusText("Starting Unison engine...");
    view_.setProgress(0.0, false);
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
        view_.setStatusText("Ready — loading configurations...");
        refreshConfigs();
    };

    engine_.onStatus = [this](const std::string& msg) {
        if (!msg.empty()) view_.setStatusText(msg);
    };

    engine_.onWarning = [this](const std::string& msg) {
        if (!msg.empty()) view_.setStatusText("Warning: " + msg);
    };

    engine_.onScanProgress = [this](const std::string& path) {
        if (state_ == BusyState::Comparing) {
            view_.setStatusText(path.empty() ? "Comparing..." : ("Comparing: " + path));
        }
    };

    engine_.onTransferProgress = [this](const TransferProgress& p) {
        if (state_ != BusyState::Syncing) return;
        std::ostringstream oss;
        oss << "Synchronizing " << p.itemsDone << "/" << p.itemsTotal << " (" << static_cast<int>(p.percent)
            << "%) — " << formatBytes(p.bytesDone) << " / " << formatBytes(p.bytesTotal);
        if (p.rateBps > 0.0) {
            oss << "  (" << formatBytes(static_cast<int64_t>(p.rateBps)) << "/s";
            if (!p.eta.empty() && p.eta != "--:--") oss << ", ETA " << p.eta;
            oss << ")";
        }
        view_.setStatusText(oss.str());
        view_.setProgress(std::clamp(p.percent / 100.0, 0.0, 1.0), true);
    };

    engine_.onItemDone = [this](const ItemDoneEvent& ev) {
        for (size_t i = 0; i < allItems_.size(); ++i) {
            if (allItems_[i].pairIndex == activeEnginePair_ && allItems_[i].index == ev.index) {
                allItems_[i].syncStatus = ev.status;
                allItems_[i].syncError  = ev.error;
                for (size_t vis = 0; vis < visibleToAll_.size(); ++vis) {
                    if (visibleToAll_[vis] == i) {
                        view_.updateRow(vis, makeDualPaneRow(allItems_[i]));
                        break;
                    }
                }
                break;
            }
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
        state_            = BusyState::Idle;
        hasCompared_      = false;
        activeEnginePair_ = -1;
        view_.setProgress(0.0, false);
        view_.setStatusText("Disconnected: " + reason);
        updateCapabilities();
    };
}

void SyncPresenter::wireViewCallbacks() {
    view_.onNewConfig      = [this]() { newConfig(); };
    view_.onSelectConfig   = [this](const std::string& name, bool andCompare) { selectConfig(name, andCompare); };
    view_.onSaveConfig     = [this]() { saveCurrentConfig(); };
    view_.onSaveConfigAs   = [this](const std::string& name, const std::string& label) { saveConfigAs(name, label); };
    view_.onDeleteConfig   = [this]() { deleteCurrentConfig(); };
    view_.onRefreshConfigs = [this]() { refreshConfigs(); };

    view_.onAddFolderPair    = [this]() { addFolderPair(); };
    view_.onRemoveFolderPair = [this](size_t idx) { removeFolderPair(idx); };
    view_.onFolderPathChanged = [this](size_t idx, bool isRight, const std::string& path) {
        setFolderPath(idx, isRight, path);
    };

    view_.onSettingsChanged = [this](const SyncSettings& s) {
        settings_ = s;
        view_.setSettings(settings_);
        view_.setStatusText("Settings updated — click Compare to refresh.");
    };

    view_.onOverviewFolderSelected = [this](const std::string& key) {
        filters_.folderFilter = key;
        rebuildVisibleRows();
        view_.setViewFilters(filters_, stats_);
    };

    view_.onCompare            = [this]() { runCompare(); };
    view_.onSync               = [this]() { runSync(); };
    view_.onAbort              = [this]() { abortSync(); };
    view_.onToggleItemCheck    = [this](size_t vis) { toggleItemCheck(vis); };
    view_.onCycleItemDirection = [this](size_t vis) { cycleItemDirection(vis); };
    view_.onSetDirection       = [this](const std::vector<size_t>& rows, const std::string& dir) {
        applyDirection(rows, dir);
    };
    view_.onIgnoreItem = [this](size_t vis, const std::string& mode) { applyIgnore(vis, mode); };
    view_.onDiffItem   = [this](size_t vis) { requestDiff(vis); };

    view_.onFiltersChanged = [this](const ViewFilterState& f) {
        filters_ = f;
        rebuildVisibleRows();
        view_.setViewFilters(filters_, stats_);
    };

    view_.onHeaderClicked = [this](int pane, int col) {
        if (sortPane_ == pane && sortColumn_ == col) {
            sortAscending_ = !sortAscending_;
        } else {
            sortPane_      = pane;
            sortColumn_    = col;
            sortAscending_ = true;
        }
        view_.setSortIndicator(sortPane_, sortColumn_, sortAscending_);
        rebuildVisibleRows();
    };

    view_.onSelectionChanged = [this](const std::vector<size_t>& rows) {
        selectedVisibleRows_ = rows;
        updateCapabilities();
    };

    view_.onPromptReply = [this](int promptId, bool accepted) { engine_.replyPrompt(promptId, accepted); };
}

void SyncPresenter::refreshConfigs(const std::string& selectName) {
    engine_.listProfiles(
        [this, selectName](std::vector<ProfileInfo> list) {
            configs_ = std::move(list);
            view_.setConfigurations(configs_, activeConfig_);
            if (!selectName.empty()) {
                selectConfig(selectName, false);
            } else if (configs_.empty()) {
                view_.setStatusText("Ready — choose two folders and click Compare, or save a configuration.");
            } else if (activeConfig_.empty()) {
                view_.setStatusText("Ready — " + std::to_string(configs_.size()) +
                                    (configs_.size() == 1 ? " saved configuration." : " saved configurations."));
            }
            updateCapabilities();
        },
        [this](const std::string&, const std::string& msg) {
            view_.setStatusText("Failed to load configurations: " + msg);
            view_.showError("Configuration Error", msg);
        });
}

void SyncPresenter::newConfig() {
    if (state_ != BusyState::Idle) return;
    activeConfig_.clear();
    activeLabel_.clear();
    pairs_    = {FolderPair{"", ""}};
    settings_ = SyncSettings{};
    allItems_.clear();
    visibleToAll_.clear();
    selectedVisibleRows_.clear();
    prevDirBeforeSkip_.clear();
    multiPairOverrides_.clear();
    filters_.folderFilter.clear();
    hasCompared_      = false;
    activeEnginePair_ = -1;

    view_.setConfigurations(configs_, "");
    view_.setFolderPairs(pairs_);
    view_.setSettings(settings_);
    view_.setWindowTitle(engineVersion_.empty() ? "Unison" : ("Unison " + engineVersion_));
    rebuildAll();
    view_.setStatusText("New configuration — select folders and click Compare.");
    updateCapabilities();
}

void SyncPresenter::selectConfig(const std::string& name, bool andCompare) {
    if (state_ != BusyState::Idle || name.empty()) return;
    for (const auto& cfg : configs_) {
        if (cfg.name == name) {
            activeConfig_ = cfg.name;
            activeLabel_  = cfg.label;
            pairs_        = cfg.pairs;
            if (pairs_.empty() && cfg.roots.size() >= 2) {
                pairs_.push_back(FolderPair{cfg.roots[0], cfg.roots[1]});
            }
            if (pairs_.empty()) pairs_.push_back(FolderPair{"", ""});
            settings_ = cfg.settings;
            allItems_.clear();
            visibleToAll_.clear();
            selectedVisibleRows_.clear();
            prevDirBeforeSkip_.clear();
            multiPairOverrides_.clear();
            filters_.folderFilter.clear();
            hasCompared_      = false;
            activeEnginePair_ = -1;

            view_.setConfigurations(configs_, activeConfig_);
            view_.setFolderPairs(pairs_);
            view_.setSettings(settings_);
            view_.setWindowTitle("Unison — " + activeConfig_);
            rebuildAll();
            view_.setStatusText("Loaded configuration '" + activeConfig_ + "'.");
            updateCapabilities();
            if (andCompare && !validPairs().empty()) {
                runCompare();
            }
            return;
        }
    }
}

void SyncPresenter::saveCurrentConfig() {
    if (state_ != BusyState::Idle) return;
    if (validPairs().empty()) {
        view_.showError("Save Configuration", "Enter at least one complete Left and Right folder pair before saving.");
        return;
    }
    if (activeConfig_.empty()) {
        view_.showSaveConfigDialog("", activeLabel_);
        return;
    }
    saveConfigAs(activeConfig_, activeLabel_);
}

void SyncPresenter::saveConfigAs(const std::string& name, const std::string& label) {
    if (state_ != BusyState::Idle || name.empty()) return;
    auto vp = validPairs();
    if (vp.empty()) {
        view_.showError("Save Configuration", "Enter at least one complete Left and Right folder pair before saving.");
        return;
    }
    ProfileInfo prof;
    prof.name     = name;
    prof.label    = label;
    prof.settings = settings_;
    for (size_t idx : vp) prof.pairs.push_back(pairs_[idx]);
    prof.roots = {prof.pairs[0].left, prof.pairs[0].right};

    engine_.saveProfile(
        prof,
        [this](ProfileInfo saved) {
            activeConfig_ = saved.name;
            activeLabel_  = saved.label;
            view_.setWindowTitle("Unison — " + activeConfig_);
            view_.setStatusText("Saved configuration '" + activeConfig_ + "'.");
            refreshConfigs(activeConfig_);
        },
        [this](const std::string&, const std::string& msg) { view_.showError("Save Configuration Failed", msg); });
}

void SyncPresenter::deleteCurrentConfig() {
    if (state_ != BusyState::Idle || activeConfig_.empty()) return;
    std::string target = activeConfig_;
    engine_.closeProfile(
        [this, target]() {
            activeEnginePair_ = -1;
            engine_.deleteProfile(
                target,
                [this, target]() {
                    activeConfig_.clear();
                    activeLabel_.clear();
                    view_.setStatusText("Deleted configuration '" + target + "'.");
                    refreshConfigs();
                },
                [this](const std::string&, const std::string& msg) {
                    view_.showError("Delete Configuration Failed", msg);
                    refreshConfigs();
                });
        },
        [this](const std::string&, const std::string& msg) { view_.showError("Close Failed", msg); });
}

void SyncPresenter::addFolderPair() {
    if (state_ != BusyState::Idle || pairs_.size() >= 8) return;
    pairs_.push_back(FolderPair{"", ""});
    view_.setFolderPairs(pairs_);
    updateCapabilities();
}

void SyncPresenter::removeFolderPair(size_t pairIndex) {
    if (state_ != BusyState::Idle || pairs_.size() <= 1 || pairIndex >= pairs_.size()) return;
    pairs_.erase(pairs_.begin() + static_cast<ptrdiff_t>(pairIndex));
    hasCompared_      = false;
    activeEnginePair_ = -1;
    view_.setFolderPairs(pairs_);
    updateCapabilities();
}

void SyncPresenter::setFolderPath(size_t pairIndex, bool isRight, const std::string& path) {
    if (pairIndex >= pairs_.size()) return;
    if (isRight) pairs_[pairIndex].right = path;
    else pairs_[pairIndex].left = path;
    hasCompared_      = false;
    activeEnginePair_ = -1;
    updateCapabilities();
}

std::vector<size_t> SyncPresenter::validPairs() const {
    std::vector<size_t> out;
    for (size_t i = 0; i < pairs_.size(); ++i) {
        if (!pairs_[i].left.empty() && !pairs_[i].right.empty()) out.push_back(i);
    }
    return out;
}

std::vector<std::string> SyncPresenter::buildPrefsList() const {
    std::vector<std::string> prefs;
    for (const auto& pat : settings_.ignorePatterns) {
        if (!pat.empty()) prefs.push_back("ignore = " + pat);
    }
    prefs.push_back(settings_.confirmBigDeletes ? "confirmbigdel = true" : "confirmbigdel = false");
    prefs.push_back(settings_.confirmMerge ? "confirmmerge = true" : "confirmmerge = false");
    prefs.push_back(settings_.autoAccept ? "auto = true" : "auto = false");
    return prefs;
}

void SyncPresenter::runCompare() {
    if (state_ != BusyState::Idle) return;
    auto vp = validPairs();
    if (vp.empty()) {
        view_.showError("Compare", "Select both a Left and a Right folder before comparing.");
        return;
    }

    state_            = BusyState::Comparing;
    hasCompared_      = false;
    activeEnginePair_ = -1;
    allItems_.clear();
    visibleToAll_.clear();
    selectedVisibleRows_.clear();
    prevDirBeforeSkip_.clear();
    multiPairOverrides_.clear();
    filters_.folderFilter.clear();
    view_.setRows({});
    view_.setProgress(0.0, false);
    view_.setStatusText("Comparing folders...");
    updateCapabilities();

    comparePairStep(0, std::move(vp));
}

void SyncPresenter::comparePairStep(size_t stepIdx, std::vector<size_t> validPairIndices) {
    if (stepIdx >= validPairIndices.size()) {
        finishCompare(false);
        return;
    }
    const size_t pairIdx  = validPairIndices[stepIdx];
    const FolderPair& fp  = pairs_[pairIdx];
    const auto prefs      = buildPrefsList();
    const bool singlePair = (validPairIndices.size() == 1);

    auto onOpened = [this, stepIdx, pairIdx, singlePair, validPairIndices](OpenProfileResult) mutable {
        engine_.scan(
            [this, stepIdx, pairIdx, singlePair, validPairIndices](ScanResult res) mutable {
                for (auto& item : res.items) {
                    item.pairIndex = static_cast<int>(pairIdx);
                    allItems_.push_back(std::move(item));
                }
                if (singlePair) {
                    activeEnginePair_ = static_cast<int>(pairIdx);
                    finishCompare(res.anyEqualUpdates);
                } else {
                    comparePairStep(stepIdx + 1, std::move(validPairIndices));
                }
            },
            [this](const std::string&, const std::string& msg) {
                state_ = BusyState::Idle;
                updateCapabilities();
                view_.setStatusText("Compare failed: " + msg);
                view_.showError("Compare Failed", msg);
            });
    };

    auto onOpenErr = [this](const std::string&, const std::string& msg) {
        state_ = BusyState::Idle;
        updateCapabilities();
        view_.setStatusText("Failed to open folders: " + msg);
        view_.showError("Open Folders Failed", msg);
    };

    engine_.openRoots(fp.left, fp.right, prefs, std::move(onOpened), std::move(onOpenErr));
}

void SyncPresenter::finishCompare(bool anyEqualUpdates) {
    state_       = BusyState::Idle;
    hasCompared_ = !allItems_.empty();
    rebuildAll();
    if (allItems_.empty()) {
        view_.setStatusText(anyEqualUpdates ? "Folders are in sync (changed identically since last sync)."
                                            : "Folders are in sync — no differences found.");
    } else {
        view_.setStatusText(formatSummaryBanner());
    }
    updateCapabilities();
}

void SyncPresenter::runSync() {
    if (state_ != BusyState::Idle || !hasCompared_ || stats_.activeItems == 0) return;
    auto vp = validPairs();
    if (vp.empty()) return;

    state_ = BusyState::Syncing;
    view_.setStatusText("Starting synchronization...");
    view_.setProgress(0.0, true);
    updateCapabilities();

    // Fast path: single pair is already scanned & locked in the engine!
    if (vp.size() == 1 && activeEnginePair_ == static_cast<int>(vp[0])) {
        engine_.sync(
            !settings_.confirmBigDeletes,
            [this](SyncResult res) { finishSync(res); },
            [this](const std::string&, const std::string& msg) {
                state_            = BusyState::Idle;
                hasCompared_      = false;
                activeEnginePair_ = -1;
                view_.setProgress(0.0, false);
                view_.setStatusText("Synchronization failed: " + msg);
                updateCapabilities();
                view_.showError("Synchronization Failed", msg);
            });
        return;
    }

    // Multi-pair sequential sync: re-open each pair, scan, apply overrides, and sync.
    syncPairStep(0, std::move(vp), SyncResult{});
}

void SyncPresenter::syncPairStep(size_t stepIdx, std::vector<size_t> validPairIndices, SyncResult accum) {
    if (stepIdx >= validPairIndices.size() || accum.aborted) {
        finishSync(accum);
        return;
    }
    const size_t pairIdx = validPairIndices[stepIdx];
    const FolderPair& fp = pairs_[pairIdx];
    const auto prefs     = buildPrefsList();

    engine_.openRoots(
        fp.left, fp.right, prefs,
        [this, stepIdx, pairIdx, validPairIndices, accum](OpenProfileResult) mutable {
            activeEnginePair_ = static_cast<int>(pairIdx);
            engine_.scan(
                [this, stepIdx, pairIdx, validPairIndices, accum](ScanResult res) mutable {
                    // Re-apply any per-item overrides recorded for this pair before syncing
                    std::map<std::string, std::vector<int>> dirBuckets;
                    for (const auto& item : res.items) {
                        auto it = multiPairOverrides_.find({static_cast<int>(pairIdx), item.path});
                        if (it != multiPairOverrides_.end()) {
                            dirBuckets[it->second].push_back(item.index);
                        }
                    }
                    auto doPairSync = [this, stepIdx, validPairIndices, accum]() mutable {
                        engine_.sync(
                            !settings_.confirmBigDeletes,
                            [this, stepIdx, validPairIndices, accum](SyncResult r) mutable {
                                accum.transferred += r.transferred;
                                accum.skipped += r.skipped;
                                accum.notStarted += r.notStarted;
                                accum.aborted = accum.aborted || r.aborted;
                                accum.exitCode = std::max(accum.exitCode, r.exitCode);
                                accum.failed.insert(accum.failed.end(), r.failed.begin(), r.failed.end());
                                accum.partial.insert(accum.partial.end(), r.partial.begin(), r.partial.end());
                                syncPairStep(stepIdx + 1, std::move(validPairIndices), std::move(accum));
                            },
                            [this](const std::string&, const std::string& msg) {
                                state_ = BusyState::Idle;
                                view_.setProgress(0.0, false);
                                view_.setStatusText("Synchronization failed: " + msg);
                                updateCapabilities();
                                view_.showError("Synchronization Failed", msg);
                            });
                    };

                    if (dirBuckets.empty()) {
                        doPairSync();
                        return;
                    }
                    // Apply each direction override bucket sequentially before syncing
                    auto remaining = std::make_shared<size_t>(dirBuckets.size());
                    for (auto& [dir, idxs] : dirBuckets) {
                        engine_.setDirection(
                            idxs, dir,
                            [remaining, doPairSync](DirectionResult) mutable {
                                if (--(*remaining) == 0) doPairSync();
                            },
                            [remaining, doPairSync](const std::string&, const std::string&) mutable {
                                if (--(*remaining) == 0) doPairSync();
                            });
                    }
                },
                [this](const std::string&, const std::string& msg) {
                    state_ = BusyState::Idle;
                    view_.setProgress(0.0, false);
                    view_.showError("Synchronization Scan Failed", msg);
                    updateCapabilities();
                });
        },
        [this](const std::string&, const std::string& msg) {
            state_ = BusyState::Idle;
            view_.setProgress(0.0, false);
            view_.showError("Synchronization Open Failed", msg);
            updateCapabilities();
        });
}

void SyncPresenter::finishSync(const SyncResult& res) {
    state_            = BusyState::Idle;
    hasCompared_      = false;
    activeEnginePair_ = -1;
    view_.setProgress(res.aborted ? 0.0 : 1.0, !res.aborted);

    std::ostringstream oss;
    if (res.aborted) {
        oss << "Synchronization cancelled (" << res.transferred << " transferred, " << res.notStarted
            << " not started).";
    } else if (!res.failed.empty()) {
        oss << "Synchronization incomplete: " << res.transferred << " transferred, " << res.skipped << " skipped, "
            << res.failed.size() << " failed.";
    } else {
        oss << "Synchronization complete: " << res.transferred << " transferred, " << res.skipped
            << " skipped, 0 failed.";
    }
    view_.setStatusText(oss.str());
    updateCapabilities();
}

void SyncPresenter::abortSync() {
    if (state_ != BusyState::Syncing) return;
    view_.setStatusText("Aborting synchronization...");
    engine_.abortSync();
}

void SyncPresenter::toggleItemCheck(size_t visibleRow) {
    if (state_ != BusyState::Idle || !hasCompared_ || visibleRow >= visibleToAll_.size()) return;
    const ReconItem& item = allItems_[visibleToAll_[visibleRow]];
    if (item.kind == "problem") return;

    const auto key = std::make_pair(item.pairIndex, item.path);
    if (!itemIsExcluded(item)) {
        prevDirBeforeSkip_[key] = item.direction;
        applyDirection({visibleRow}, "skip");
    } else {
        std::string target = "revert";
        if (auto it = prevDirBeforeSkip_.find(key); it != prevDirBeforeSkip_.end()) {
            target = it->second;
        } else if (item.defaultDirection == "conflict") {
            target = "left_to_right";
        }
        applyDirection({visibleRow}, target);
    }
}

void SyncPresenter::cycleItemDirection(size_t visibleRow) {
    if (state_ != BusyState::Idle || !hasCompared_ || visibleRow >= visibleToAll_.size()) return;
    const ReconItem& item = allItems_[visibleToAll_[visibleRow]];
    if (item.kind == "problem") return;

    std::string nextDir;
    if (item.direction == "left_to_right") nextDir = "right_to_left";
    else if (item.direction == "right_to_left") nextDir = "skip";
    else nextDir = "left_to_right";
    applyDirection({visibleRow}, nextDir);
}

void SyncPresenter::applyDirection(const std::vector<size_t>& visibleRows, const std::string& direction) {
    if (state_ != BusyState::Idle || !hasCompared_ || visibleRows.empty()) return;

    // Single-pair active engine path: call engine set_direction directly
    if (activeEnginePair_ >= 0 && validPairs().size() == 1) {
        std::vector<int> indices;
        for (size_t vis : visibleRows) {
            if (vis < visibleToAll_.size()) indices.push_back(allItems_[visibleToAll_[vis]].index);
        }
        if (indices.empty()) return;
        engine_.setDirection(
            indices, direction,
            [this](DirectionResult res) {
                for (auto& item : res.items) item.pairIndex = activeEnginePair_;
                allItems_ = std::move(res.items);
                rebuildAll();
                view_.setStatusText(formatSummaryBanner());
                updateCapabilities();
            },
            [this](const std::string&, const std::string& msg) { view_.showError("Action Failed", msg); });
        return;
    }

    // Multi-pair local override (re-applied when each pair syncs)
    for (size_t vis : visibleRows) {
        if (vis >= visibleToAll_.size()) continue;
        ReconItem& item = allItems_[visibleToAll_[vis]];
        if (item.kind == "problem") continue;
        std::string eff = (direction == "revert") ? item.defaultDirection : direction;
        if (eff == "skip") {
            item.direction  = "conflict";
            item.isConflict = true;
            item.forced     = (item.defaultDirection != "conflict");
        } else {
            item.direction  = eff;
            item.isConflict = (eff == "conflict");
            item.forced     = (eff != item.defaultDirection);
        }
        multiPairOverrides_[{item.pairIndex, item.path}] = direction;
    }
    rebuildAll();
    view_.setStatusText(formatSummaryBanner());
    updateCapabilities();
}

void SyncPresenter::applyIgnore(size_t visibleRow, const std::string& mode) {
    if (state_ != BusyState::Idle || !hasCompared_ || visibleRow >= visibleToAll_.size()) return;
    const ReconItem& item = allItems_[visibleToAll_[visibleRow]];
    if (activeEnginePair_ >= 0 && validPairs().size() == 1) {
        engine_.ignoreItem(
            item.index, mode,
            [this](IgnoreResult res) {
                if (!res.pattern.empty()) settings_.ignorePatterns.push_back(res.pattern);
                for (auto& it : res.items) it.pairIndex = activeEnginePair_;
                allItems_   = std::move(res.items);
                hasCompared_ = !allItems_.empty();
                selectedVisibleRows_.clear();
                view_.setSettings(settings_);
                rebuildAll();
                view_.setStatusText("Added filter '" + res.pattern + "' — " + formatSummaryBanner());
                updateCapabilities();
            },
            [this](const std::string&, const std::string& msg) { view_.showError("Ignore Failed", msg); });
    }
}

void SyncPresenter::requestDiff(size_t visibleRow) {
    if (state_ != BusyState::Idle || !hasCompared_ || visibleRow >= visibleToAll_.size()) return;
    if (activeEnginePair_ < 0 || validPairs().size() != 1) {
        view_.showInfo("Diff", "Diff preview is available when comparing a single folder pair.");
        return;
    }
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

bool SyncPresenter::itemIsExcluded(const ReconItem& item) {
    return item.kind == "problem" || item.isConflict || item.direction == "conflict";
}

void SyncPresenter::computeStats() {
    ViewStats st;
    st.totalItems = static_cast<int>(allItems_.size());
    for (const auto& item : allItems_) {
        if (item.kind == "problem") {
            ++st.countExcluded;
            continue;
        }
        if (item.isConflict) {
            if (item.forced) ++st.countExcluded;
            else ++st.countConflicts;
            continue;
        }
        ++st.activeItems;
        if (item.isDeletion) ++st.countDeletes;
        if (item.direction == "left_to_right") {
            ++st.countLeftToRight;
            st.bytesToRight += item.sizeBytes;
            st.totalBytes += item.sizeBytes;
        } else if (item.direction == "right_to_left") {
            ++st.countRightToLeft;
            st.bytesToLeft += item.sizeBytes;
            st.totalBytes += item.sizeBytes;
        }
    }
    stats_ = st;
}

void SyncPresenter::rebuildAll() {
    computeStats();
    rebuildOverviewTree();
    rebuildVisibleRows();
    view_.setViewFilters(filters_, stats_);
}

void SyncPresenter::rebuildOverviewTree() {
    TreeBuilder root;
    root.name = "All folders";
    root.key  = "";

    for (const auto& item : allItems_) {
        int64_t sz = item.sizeBytes;
        if (sz == 0) {
            if (item.root1 && item.root1->sizeBytes > 0) sz = item.root1->sizeBytes;
            else if (item.root2 && item.root2->sizeBytes > 0) sz = item.root2->sizeBytes;
        }
        root.itemCount += 1;
        root.totalBytes += sz;

        std::string dir, name;
        splitRelPath(item.path, dir, name);
        if (dir.empty()) continue;

        TreeBuilder* cur = &root;
        std::string accum;
        size_t pos = 0;
        while (pos < dir.size()) {
            size_t slash    = dir.find('/', pos);
            std::string seg = (slash == std::string::npos) ? dir.substr(pos) : dir.substr(pos, slash - pos);
            if (!seg.empty()) {
                accum       = accum.empty() ? seg : (accum + "/" + seg);
                auto& child = cur->children[seg];
                if (child.name.empty()) {
                    child.name = seg;
                    child.key  = accum;
                }
                child.itemCount += 1;
                child.totalBytes += sz;
                cur = &child;
            }
            if (slash == std::string::npos) break;
            pos = slash + 1;
        }
    }

    view_.setOverviewTree(root.build(), filters_.folderFilter);
}

void SyncPresenter::rebuildVisibleRows() {
    visibleToAll_.clear();
    for (size_t i = 0; i < allItems_.size(); ++i) {
        const auto& item = allItems_[i];

        // Overview folder filter
        if (!startsWithFolder(item.path, filters_.folderFilter)) continue;

        // Text search filter
        if (!filters_.searchText.empty() && !containsInsensitive(item.path, filters_.searchText)) continue;

        // Bottom view filter toggles
        bool catShown = true;
        if (item.kind == "problem") {
            catShown = filters_.showExcluded || filters_.showConflicts;
        } else if (item.isConflict && !item.forced) {
            catShown = filters_.showConflicts;
        } else if (item.isConflict && item.forced) {
            catShown = filters_.showExcluded;
        } else if (item.isDeletion) {
            catShown = filters_.showDeletes;
        } else if (item.direction == "left_to_right") {
            catShown = filters_.showLeftToRight;
        } else if (item.direction == "right_to_left") {
            catShown = filters_.showRightToLeft;
        }
        if (!catShown) continue;

        visibleToAll_.push_back(i);
    }

    auto cmp = [this](size_t a, size_t b) {
        const auto& ia = allItems_[a];
        const auto& ib = allItems_[b];
        int diff       = 0;
        if (sortPane_ == 1) {
            diff = ia.direction.compare(ib.direction);
        } else {
            const bool isRight = (sortPane_ == 2);
            const auto& sideA  = isRight ? ia.root2 : ia.root1;
            const auto& sideB  = isRight ? ib.root2 : ib.root1;
            std::string da, na, db, nb;
            splitRelPath(ia.path, da, na);
            splitRelPath(ib.path, db, nb);
            switch (sortColumn_) {
            case 0: diff = da.compare(db); if (diff == 0) diff = na.compare(nb); break;
            case 1: diff = na.compare(nb); break;
            case 2: {
                int64_t sa = sideA ? sideA->sizeBytes : -1;
                int64_t sb = sideB ? sideB->sizeBytes : -1;
                diff       = (sa < sb) ? -1 : (sa > sb ? 1 : 0);
                break;
            }
            case 3: {
                double ta = sideA ? sideA->mtime : 0.0;
                double tb = sideB ? sideB->mtime : 0.0;
                diff      = (ta < tb) ? -1 : (ta > tb ? 1 : 0);
                break;
            }
            default: diff = ia.path.compare(ib.path); break;
            }
        }
        if (diff == 0) diff = ia.pairIndex - ib.pairIndex;
        if (diff == 0) diff = ia.index - ib.index;
        return sortAscending_ ? (diff < 0) : (diff > 0);
    };
    std::stable_sort(visibleToAll_.begin(), visibleToAll_.end(), cmp);

    std::vector<DualPaneRow> rows;
    rows.reserve(visibleToAll_.size());
    for (size_t idx : visibleToAll_) rows.push_back(makeDualPaneRow(allItems_[idx]));
    view_.setRows(std::move(rows));
}

void SyncPresenter::splitRelPath(const std::string& fullPath, std::string& dirOut, std::string& nameOut) {
    size_t slash = fullPath.rfind('/');
    if (slash == std::string::npos) {
        dirOut.clear();
        nameOut = fullPath;
    } else {
        dirOut  = fullPath.substr(0, slash);
        nameOut = fullPath.substr(slash + 1);
    }
}

SyncActionIcon SyncPresenter::actionIconFor(const ReconItem& item) {
    if (item.kind == "problem") return SyncActionIcon::Error;
    if (item.isConflict) return item.forced ? SyncActionIcon::Excluded : SyncActionIcon::Conflict;
    if (item.direction == "merge") return SyncActionIcon::Merge;
    if (item.direction == "left_to_right") {
        if (item.isDeletion) return SyncActionIcon::DeleteRight;
        if (item.root2 && item.root2->type != "absent") return SyncActionIcon::UpdateRight;
        return SyncActionIcon::CopyRight;
    }
    if (item.direction == "right_to_left") {
        if (item.isDeletion) return SyncActionIcon::DeleteLeft;
        if (item.root1 && item.root1->type != "absent") return SyncActionIcon::UpdateLeft;
        return SyncActionIcon::CopyLeft;
    }
    return SyncActionIcon::Excluded;
}

std::string SyncPresenter::actionTextFor(const ReconItem& item) {
    switch (actionIconFor(item)) {
    case SyncActionIcon::CopyRight:   return "->";
    case SyncActionIcon::UpdateRight: return "=>";
    case SyncActionIcon::DeleteRight: return "x->";
    case SyncActionIcon::CopyLeft:    return "<-";
    case SyncActionIcon::UpdateLeft:  return "<=";
    case SyncActionIcon::DeleteLeft:  return "<-x";
    case SyncActionIcon::Merge:       return "<->";
    case SyncActionIcon::Conflict:    return "?";
    case SyncActionIcon::Error:       return "!";
    case SyncActionIcon::Excluded:
    default:                          return "=";
    }
}

std::string SyncPresenter::statusTextFor(const ReconItem& item) {
    if (item.syncStatus == "ok") return "Done";
    if (item.syncStatus == "partial") return "Partial";
    if (item.syncStatus == "failed") return "Failed";
    if (item.kind == "problem") return "Error";
    if (item.isConflict) return item.forced ? "Excluded" : "Conflict";
    if (item.isDeletion) return "Delete";
    return "Sync";
}

DualPaneRow SyncPresenter::makeDualPaneRow(const ReconItem& item) const {
    DualPaneRow row;
    row.engineIndex = item.index;
    row.pairIndex   = item.pairIndex;

    std::string dir, name;
    splitRelPath(item.path, dir, name);
    if (pairs_.size() > 1) {
        std::string prefix = "[#" + std::to_string(item.pairIndex + 1) + "]";
        dir                = dir.empty() ? prefix : (prefix + " " + dir);
    }

    auto fillSide = [&](const std::optional<ReplicaState>& rs, std::string& outDir, std::string& outName,
                        std::string& outSize, std::string& outDate, bool& exists, RowVisualKind& tint, bool isLeft) {
        if (!rs || rs->type == "absent") {
            exists = false;
            outDir.clear();
            outName.clear();
            outSize.clear();
            outDate.clear();
            tint = RowVisualKind::Normal;
            return;
        }
        exists  = true;
        outDir  = dir;
        outName = (rs->type == "dir") ? (name + "/") : name;
        outSize = (rs->type == "file") ? formatBytes(rs->sizeBytes) : (rs->type == "dir" ? "<DIR>" : "<LINK>");
        outDate = formatTimestamp(rs->mtime);

        if (item.syncStatus == "failed" || !rs->errors.empty()) {
            tint = RowVisualKind::Error;
        } else if (item.isConflict && !item.forced) {
            tint = RowVisualKind::Conflict;
        } else if (item.isDeletion && ((isLeft && item.direction == "right_to_left") ||
                                       (!isLeft && item.direction == "left_to_right"))) {
            tint = RowVisualKind::Delete;
        } else if (rs->status == "created" || rs->status == "modified") {
            tint = isLeft ? RowVisualKind::LeftToRight : RowVisualKind::RightToLeft;
        } else {
            tint = RowVisualKind::Normal;
        }
    };

    fillSide(item.root1, row.leftRelDir, row.leftName, row.leftSize, row.leftDate, row.leftExists, row.leftTint, true);
    fillSide(item.root2, row.rightRelDir, row.rightName, row.rightSize, row.rightDate, row.rightExists, row.rightTint,
             false);

    if (item.kind == "problem") {
        row.leftExists  = true;
        row.leftRelDir  = dir;
        row.leftName    = name;
        row.leftTint    = RowVisualKind::Error;
        row.rightTint   = RowVisualKind::Error;
        row.checkable   = false;
        row.checked     = false;
    } else {
        row.checkable = true;
        row.checked   = !itemIsExcluded(item);
    }

    row.forced     = item.forced;
    row.action     = actionIconFor(item);
    row.actionText = actionTextFor(item);
    row.statusText = statusTextFor(item);
    row.dimmed     = (item.syncStatus == "ok");

    std::ostringstream tip;
    tip << item.path;
    if (!item.problem.empty()) tip << "\nError: " << item.problem;
    if (!item.conflictReason.empty()) tip << "\nConflict: " << item.conflictReason;
    if (!item.syncError.empty()) tip << "\nSync failed: " << item.syncError;
    if (item.root1 && !item.root1->details.empty()) tip << "\nLeft: " << item.root1->status << " — " << item.root1->details;
    if (item.root2 && !item.root2->details.empty()) tip << "\nRight: " << item.root2->status << " — " << item.root2->details;
    row.tooltip = tip.str();
    return row;
}

std::string SyncPresenter::formatSummaryBanner() const {
    std::ostringstream oss;
    oss << stats_.activeItems << " of " << stats_.totalItems << " items selected";
    if (stats_.countLeftToRight > 0 || stats_.countRightToLeft > 0) {
        oss << " (" << stats_.countLeftToRight << " ->, " << stats_.countRightToLeft << " <-";
        if (stats_.countConflicts > 0) oss << ", " << stats_.countConflicts << " conflict";
        oss << ")";
    } else if (stats_.countConflicts > 0) {
        oss << " (" << stats_.countConflicts << " conflicts)";
    }
    if (stats_.totalBytes > 0) {
        oss << "  |  Total: " << formatBytes(stats_.totalBytes);
    }
    return oss.str();
}

void SyncPresenter::updateCapabilities() {
    UiCapabilities caps;
    caps.busy            = (state_ != BusyState::Idle);
    caps.canCompare      = (state_ == BusyState::Idle && !validPairs().empty());
    caps.canSync         = (state_ == BusyState::Idle && hasCompared_ && stats_.activeItems > 0);
    caps.canAbort        = (state_ == BusyState::Syncing);
    caps.canActOnItems   = (state_ == BusyState::Idle && hasCompared_ && !selectedVisibleRows_.empty());
    caps.canDiff         = (state_ == BusyState::Idle && hasCompared_ && selectedVisibleRows_.size() == 1);
    caps.canSaveConfig   = (state_ == BusyState::Idle && !validPairs().empty());
    caps.canDeleteConfig = (state_ == BusyState::Idle && !activeConfig_.empty());
    view_.setCapabilities(caps);
}

} // namespace unison
