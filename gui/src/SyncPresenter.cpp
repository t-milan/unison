#include "SyncPresenter.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <memory>
#include <sstream>
#include <unordered_set>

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

bool isDirItem(const ReconItem& item) {
    if (item.root1 && item.root1->type == "dir") return true;
    if (item.root2 && item.root2->type == "dir") return true;
    return item.fileType == "dir";
}

void splitRelPathView(std::string_view fullPath, std::string_view& dirOut, std::string_view& nameOut) {
    auto slash = fullPath.rfind('/');
    if (slash == std::string_view::npos) {
        dirOut  = {};
        nameOut = fullPath;
    } else {
        dirOut  = fullPath.substr(0, slash);
        nameOut = fullPath.substr(slash + 1);
    }
}

bool matchesFolderFilter(const ReconItem& item, const std::string& filter) {
    if (filter.empty()) return true;
    if (filter == "::files") {
        return item.path.find('/') == std::string::npos && !isDirItem(item);
    }
    if (item.path == filter) return true;
    if (item.path.size() > filter.size() && item.path.compare(0, filter.size(), filter) == 0 &&
        item.path[filter.size()] == '/') {
        return true;
    }
    return false;
}

bool searchMatchesChildren(const std::vector<DirChild>& kids, const std::string& needle) {
    for (const auto& c : kids) {
        if (containsInsensitive(c.name, needle)) return true;
        if (!c.children.empty() && searchMatchesChildren(c.children, needle)) return true;
    }
    return false;
}

void countDirChildrenRecursive(const std::vector<DirChild>& kids, int& dirsOut, int& filesOut, int64_t& bytesOut) {
    for (const auto& c : kids) {
        if (c.type == "dir") {
            ++dirsOut;
            countDirChildrenRecursive(c.children, dirsOut, filesOut, bytesOut);
        } else {
            ++filesOut;
            bytesOut += c.sizeBytes;
        }
    }
}

struct TreeBuilder {
    std::string name;
    std::string key;
    bool isFilesGroup  = false;
    int itemCount      = 0;
    int64_t totalBytes = 0;
    std::map<std::string, TreeBuilder> children;

    OverviewNode build(int64_t rootTotalBytes) const {
        OverviewNode node;
        node.key          = key;
        node.name         = name;
        node.isFilesGroup = isFilesGroup;
        node.itemCount    = itemCount;
        node.totalBytes   = totalBytes;
        node.sizePercent  = (rootTotalBytes > 0)
                                ? (100.0 * static_cast<double>(totalBytes) / static_cast<double>(rootTotalBytes))
                                : 0.0;
        std::ostringstream oss;
        oss << name << "  (" << itemCount << (itemCount == 1 ? " item" : " items");
        if (totalBytes > 0) oss << ", " << formatBytes(totalBytes);
        oss << ")";
        node.label = oss.str();

        std::vector<const TreeBuilder*> sortedKids;
        sortedKids.reserve(children.size());
        for (const auto& [k, child] : children) {
            (void)k;
            sortedKids.push_back(&child);
        }
        std::sort(sortedKids.begin(), sortedKids.end(), [](const TreeBuilder* a, const TreeBuilder* b) {
            if (a->totalBytes != b->totalBytes) return a->totalBytes > b->totalBytes;
            return a->name < b->name;
        });
        for (const TreeBuilder* child : sortedKids) {
            node.children.push_back(child->build(rootTotalBytes));
        }
        return node;
    }
};

void addDirChildrenToTree(TreeBuilder& folderNode, const std::string& folderKey, const std::vector<DirChild>& kids) {
    for (const auto& c : kids) {
        if (c.type == "dir") {
            std::string subKey = folderKey.empty() ? c.name : (folderKey + "/" + c.name);
            auto& sub          = folderNode.children[c.name];
            if (sub.name.empty()) {
                sub.name = c.name;
                sub.key  = subKey;
            }
            int d = 0, f = 0;
            int64_t b = 0;
            countDirChildrenRecursive(c.children, d, f, b);
            sub.itemCount += 1 + d + f;
            sub.totalBytes += (b > 0 ? b : c.sizeBytes);
            addDirChildrenToTree(sub, subKey, c.children);
        }
    }
}

} // namespace

SyncPresenter::SyncPresenter(IEngineClient& engine, ISyncView& view) : engine_(engine), view_(view) {
    pairs_.push_back(FolderPair{"", ""});
    settings_.ignorePatterns = defaultIgnorePatterns();
    wireEngineCallbacks();
    wireViewCallbacks();

    view_.setWindowTitle("Unison");
    view_.setFolderPairs(pairs_);
    view_.setSettings(settings_);
    view_.setOverviewTree(OverviewNode{"", "All folders", "All folders  (0 items)", false, 0, 0, 0.0, {}}, "");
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
        view_.setArchiveDir(info.unisonDir);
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
        auto it = itemIndexMap_.find(itemLookupKey(activeEnginePair_, ev.index));
        if (it == itemIndexMap_.end()) return;
        size_t i = it->second;
        if (i >= allItems_.size()) return;
        allItems_[i].syncStatus = ev.status;
        allItems_[i].syncError  = ev.error;

        auto visIt = allIdxToVisRows_.find(i);
        if (visIt == allIdxToVisRows_.end() || visIt->second.empty()) return;

        bool hasSubItems = false;
        for (size_t vis : visIt->second) {
            if (vis < visibleRowRefs_.size() && visibleRowRefs_[vis].isSubItem) {
                hasSubItems = true;
                break;
            }
        }
        if (hasSubItems) {
            rebuildVisibleRows();
        } else {
            for (size_t vis : visIt->second) {
                if (vis < visibleRowRefs_.size()) {
                    view_.updateRow(vis, makeDualPaneRow(allItems_[i], visibleRowRefs_[vis].indentDepth));
                }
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
    view_.onSwapFolderPair   = [this](size_t idx) { swapFolderPair(idx); };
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
    pairs_                   = {FolderPair{"", ""}};
    settings_                = SyncSettings{};
    settings_.ignorePatterns = defaultIgnorePatterns();
    allItems_.clear();
    equalItems_.clear();
    equalCount_ = 0;
    equalBytes_ = 0;
    visibleToAll_.clear();
    visibleRowRefs_.clear();
    selectedVisibleRows_.clear();
    prevDirBeforeSkip_.clear();
    multiPairOverrides_.clear();
    filters_.folderFilter.clear();
    hasCompared_      = false;
    hasScanResult_    = false;
    foundArchives_    = false;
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
            equalItems_.clear();
            equalCount_ = 0;
            equalBytes_ = 0;
            visibleToAll_.clear();
            visibleRowRefs_.clear();
            selectedVisibleRows_.clear();
            prevDirBeforeSkip_.clear();
            multiPairOverrides_.clear();
            filters_.folderFilter.clear();
            hasCompared_      = false;
            hasScanResult_    = false;
            foundArchives_    = false;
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

void SyncPresenter::persistActiveConfigQuietly() {
    if (activeConfig_.empty()) return;
    auto vp = validPairs();
    if (vp.empty()) return;
    ProfileInfo prof;
    prof.name     = activeConfig_;
    prof.label    = activeLabel_;
    prof.settings = settings_;
    for (size_t idx : vp) prof.pairs.push_back(pairs_[idx]);
    prof.roots = {prof.pairs[0].left, prof.pairs[0].right};
    engine_.saveProfile(
        prof,
        [this](ProfileInfo saved) {
            for (auto& c : configs_) {
                if (c.name == saved.name) {
                    c = saved;
                    break;
                }
            }
            view_.setConfigurations(configs_, activeConfig_);
        },
        nullptr);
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
    hasScanResult_    = false;
    activeEnginePair_ = -1;
    view_.setFolderPairs(pairs_);
    updateCapabilities();
}

void SyncPresenter::swapFolderPair(size_t pairIndex) {
    if (state_ != BusyState::Idle || pairIndex >= pairs_.size()) return;
    std::swap(pairs_[pairIndex].left, pairs_[pairIndex].right);
    hasCompared_      = false;
    hasScanResult_    = false;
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

std::vector<std::string> SyncPresenter::buildPrefsList(const FolderPair& pair) const {
    std::vector<std::string> prefs;
    for (const auto& pat : settings_.ignorePatterns) {
        if (!pat.empty()) prefs.push_back("ignore = " + pat);
    }
    for (const auto& pat : settings_.includePatterns) {
        if (!pat.empty()) prefs.push_back("ignorenot = " + pat);
    }
    prefs.push_back(settings_.confirmBigDeletes ? "confirmbigdel = true" : "confirmbigdel = false");
    prefs.push_back(settings_.confirmMerge ? "confirmmerge = true" : "confirmmerge = false");
    prefs.push_back(settings_.autoAccept ? "auto = true" : "auto = false");
    prefs.push_back(settings_.syncTimes ? "times = true" : "times = false");
    if (settings_.ignoreArchives) {
        prefs.push_back("ignorearchives = true");
    }
    switch (settings_.syncMode) {
    case SyncMode::MirrorLeft:
        if (!pair.left.empty()) prefs.push_back("force = " + pair.left);
        break;
    case SyncMode::MirrorRight:
        if (!pair.right.empty()) prefs.push_back("force = " + pair.right);
        break;
    case SyncMode::UpdateLeft:
        if (!pair.left.empty()) prefs.push_back("force = " + pair.left);
        if (!pair.right.empty()) prefs.push_back("nodeletion = " + pair.right);
        break;
    case SyncMode::UpdateRight:
        if (!pair.right.empty()) prefs.push_back("force = " + pair.right);
        if (!pair.left.empty()) prefs.push_back("nodeletion = " + pair.left);
        break;
    case SyncMode::TwoWay:
    default:
        break;
    }
    return prefs;
}

void SyncPresenter::runCompare() {
    if (state_ != BusyState::Idle) return;
    auto vp = validPairs();
    if (vp.empty()) {
        view_.showError("Compare", "Select both a Left and a Right folder before comparing.");
        return;
    }

    state_                 = BusyState::Comparing;
    compareAbortRequested_ = false;
    hasCompared_           = false;
    hasScanResult_    = false;
    foundArchives_    = false;
    activeEnginePair_ = -1;
    allItems_.clear();
    equalItems_.clear();
    equalCount_ = 0;
    equalBytes_ = 0;
    visibleToAll_.clear();
    visibleRowRefs_.clear();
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
    if (compareAbortRequested_) {
        cancelCompare();
        return;
    }
    if (stepIdx >= validPairIndices.size()) {
        finishCompare(false);
        return;
    }
    const size_t pairIdx  = validPairIndices[stepIdx];
    const FolderPair& fp  = pairs_[pairIdx];
    const auto prefs      = buildPrefsList(fp);
    const bool singlePair = (validPairIndices.size() == 1);

    auto onOpened = [this, stepIdx, pairIdx, singlePair, validPairIndices](OpenProfileResult) mutable {
        if (compareAbortRequested_) {
            cancelCompare();
            return;
        }
        engine_.scan(
            [this, stepIdx, pairIdx, singlePair, validPairIndices](ScanResult res) mutable {
                if (res.aborted || compareAbortRequested_) {
                    cancelCompare();
                    return;
                }
                if (res.foundArchives) foundArchives_ = true;
                equalCount_ += res.equalCount;
                equalBytes_ += res.equalBytes;
                for (auto& eq : res.equalItems) {
                    eq.pairIndex = static_cast<int>(pairIdx);
                    equalItems_.push_back(std::move(eq));
                }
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
                if (compareAbortRequested_) {
                    cancelCompare();
                    return;
                }
                state_ = BusyState::Idle;
                updateCapabilities();
                view_.setStatusText("Compare failed: " + msg);
                view_.showError("Compare Failed", msg);
            },
            settings_.toScanFilter());
    };

    auto onOpenErr = [this](const std::string&, const std::string& msg) {
        if (compareAbortRequested_) {
            cancelCompare();
            return;
        }
        state_ = BusyState::Idle;
        updateCapabilities();
        view_.setStatusText("Failed to open folders: " + msg);
        view_.showError("Open Folders Failed", msg);
    };

    engine_.openRoots(fp.left, fp.right, prefs, std::move(onOpened), std::move(onOpenErr));
}

void SyncPresenter::cancelCompare() {
    state_                 = BusyState::Idle;
    compareAbortRequested_ = false;
    hasCompared_           = false;
    hasScanResult_         = false;
    foundArchives_         = false;
    activeEnginePair_      = -1;
    allItems_.clear();
    equalItems_.clear();
    equalCount_ = 0;
    equalBytes_ = 0;
    visibleToAll_.clear();
    visibleRowRefs_.clear();
    selectedVisibleRows_.clear();
    view_.setProgress(0.0, false);
    rebuildAll();
    view_.setStatusText("Comparison cancelled.");
    updateCapabilities();
}

void SyncPresenter::finishCompare(bool anyEqualUpdates) {
    state_         = BusyState::Idle;
    hasScanResult_ = true;
    hasCompared_   = !allItems_.empty();
    rebuildAll();
    if (allItems_.empty()) {
        std::string eqNote =
            equalCount_ > 0 ? (" (" + std::to_string(equalCount_) + (equalCount_ == 1 ? " matching file)" : " matching files)"))
                            : "";
        view_.setStatusText((anyEqualUpdates ? "Folders are in sync (changed identically since last sync)"
                                             : "Folders are in sync — no differences found") +
                            eqNote + ".");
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
    const auto prefs     = buildPrefsList(fp);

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
                },
                settings_.toScanFilter());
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
    if (state_ == BusyState::Syncing) {
        view_.setStatusText("Aborting synchronization...");
        engine_.abortSync();
    } else if (state_ == BusyState::Comparing) {
        compareAbortRequested_ = true;
        view_.setStatusText("Cancelling comparison...");
        engine_.abortSync();
    }
}

void SyncPresenter::toggleItemCheck(size_t visibleRow) {
    if (state_ != BusyState::Idle || !hasCompared_ || visibleRow >= visibleRowRefs_.size()) return;
    const auto& ref = visibleRowRefs_[visibleRow];

    // Synthetic folder group header toggles all child items inside that folder at once
    if (!ref.allIdx && !ref.syntheticFolderKey.empty()) {
        std::vector<size_t> childVisRows;
        bool anyChecked = false;
        for (size_t r = 0; r < visibleRowRefs_.size(); ++r) {
            if (!visibleRowRefs_[r].allIdx) continue;
            const auto& it = allItems_[*visibleRowRefs_[r].allIdx];
            if (it.kind == "problem") continue;
            if (matchesFolderFilter(it, ref.syntheticFolderKey)) {
                childVisRows.push_back(r);
                if (!itemIsExcluded(it)) anyChecked = true;
            }
        }
        if (!childVisRows.empty()) {
            applyDirection(childVisRows, anyChecked ? "skip" : "revert");
        }
        return;
    }

    if (!ref.allIdx) return;
    const ReconItem& item = allItems_[*ref.allIdx];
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
    if (state_ != BusyState::Idle || !hasCompared_ || visibleRow >= visibleRowRefs_.size()) return;
    const auto& ref = visibleRowRefs_[visibleRow];
    if (!ref.allIdx) return;
    const ReconItem& item = allItems_[*ref.allIdx];
    if (item.kind == "problem") return;

    std::string nextDir;
    if (item.direction == "left_to_right") nextDir = "right_to_left";
    else if (item.direction == "right_to_left") nextDir = "skip";
    else nextDir = "left_to_right";
    applyDirection({visibleRow}, nextDir);
}

void SyncPresenter::applyDirection(const std::vector<size_t>& visibleRows, const std::string& direction) {
    if (state_ != BusyState::Idle || !hasCompared_ || visibleRows.empty()) return;

    // Collect unique allItems_ indices referenced by visibleRows
    std::vector<size_t> uniqueAll;
    std::unordered_set<size_t> seenAll;
    seenAll.reserve(visibleRows.size());
    for (size_t vis : visibleRows) {
        if (vis >= visibleRowRefs_.size()) continue;
        const auto& ref = visibleRowRefs_[vis];
        if (ref.allIdx) {
            if (seenAll.insert(*ref.allIdx).second) {
                uniqueAll.push_back(*ref.allIdx);
            }
        } else if (!ref.syntheticFolderKey.empty()) {
            for (size_t idx : visibleToAll_) {
                if (matchesFolderFilter(allItems_[idx], ref.syntheticFolderKey) &&
                    seenAll.insert(idx).second) {
                    uniqueAll.push_back(idx);
                }
            }
        }
    }
    if (uniqueAll.empty()) return;

    // Single-pair active engine path: call engine set_direction directly
    if (activeEnginePair_ >= 0 && validPairs().size() == 1) {
        std::vector<int> indices;
        indices.reserve(uniqueAll.size());
        for (size_t idx : uniqueAll) indices.push_back(allItems_[idx].index);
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
    for (size_t idx : uniqueAll) {
        ReconItem& item = allItems_[idx];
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
    if (state_ != BusyState::Idle || visibleRow >= visibleRowRefs_.size()) return;
    const auto& ref = visibleRowRefs_[visibleRow];
    if (ref.relPath.empty()) return;

    const bool singleActivePair = (activeEnginePair_ >= 0 && validPairs().size() == 1);
    const std::string targetPath = ref.relPath;
    engine_.ignorePath(
        targetPath, mode,
        [this, singleActivePair](IgnoreResult res) {
            if (!res.pattern.empty() &&
                std::find(settings_.ignorePatterns.begin(), settings_.ignorePatterns.end(), res.pattern) ==
                    settings_.ignorePatterns.end()) {
                settings_.ignorePatterns.push_back(res.pattern);
            }
            if (singleActivePair) {
                for (auto& it : res.items) it.pairIndex = activeEnginePair_;
                allItems_ = std::move(res.items);
                for (auto& eq : res.equalItems) eq.pairIndex = activeEnginePair_;
                equalItems_ = std::move(res.equalItems);
                equalCount_ = res.equalCount;
                equalBytes_ = res.equalBytes;
                hasCompared_ = !allItems_.empty();
                selectedVisibleRows_.clear();
                rebuildAll();
            }
            view_.setSettings(settings_);
            std::string savedNote;
            if (!activeConfig_.empty()) {
                persistActiveConfigQuietly();
                savedNote = " (saved to '" + activeConfig_ + "')";
            } else {
                savedNote = " (active for session)";
            }
            if (singleActivePair) {
                view_.setStatusText("Excluded via filter '" + res.pattern + "'" + savedNote + " — " +
                                    formatSummaryBanner());
            } else {
                view_.setStatusText("Excluded via filter '" + res.pattern + "'" + savedNote +
                                    " — click Compare to refresh.");
            }
            updateCapabilities();
        },
        [this](const std::string&, const std::string& msg) { view_.showError("Exclude Filter Failed", msg); });
}

void SyncPresenter::requestDiff(size_t visibleRow) {
    if (state_ != BusyState::Idle || !hasCompared_ || visibleRow >= visibleRowRefs_.size()) return;
    const auto& ref = visibleRowRefs_[visibleRow];
    if (!ref.allIdx) return;
    if (activeEnginePair_ < 0 || validPairs().size() != 1) {
        view_.showInfo("Diff", "Diff preview is available when comparing a single folder pair.");
        return;
    }
    int engineIdx = allItems_[*ref.allIdx].index;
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
    st.totalItems    = static_cast<int>(allItems_.size());
    st.countEqual    = equalCount_;
    st.equalBytes    = equalBytes_;
    st.hasCompared   = hasScanResult_;
    st.foundArchives = foundArchives_;

    auto tallySide = [](const std::optional<ReplicaState>& rs, int& dirs, int& files, int64_t& bytes) {
        if (!rs || rs->type == "absent") return;
        if (rs->type == "dir") {
            ++dirs;
            if (!rs->children.empty()) {
                countDirChildrenRecursive(rs->children, dirs, files, bytes);
            } else {
                if (rs->itemCount > 1) files += (rs->itemCount - 1);
                bytes += rs->sizeBytes;
            }
        } else {
            ++files;
            bytes += rs->sizeBytes;
        }
    };

    for (const auto& item : allItems_) {
        tallySide(item.root1, st.leftDirs, st.leftFiles, st.leftBytes);
        tallySide(item.root2, st.rightDirs, st.rightFiles, st.rightBytes);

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

    TreeBuilder rootFiles;
    rootFiles.name         = "Files";
    rootFiles.key          = "::files";
    rootFiles.isFilesGroup = true;

    for (const auto& item : allItems_) {
        int64_t sz = item.sizeBytes;
        if (sz == 0) {
            if (item.root1 && item.root1->sizeBytes > 0) sz = item.root1->sizeBytes;
            else if (item.root2 && item.root2->sizeBytes > 0) sz = item.root2->sizeBytes;
        }
        int subCount = 1;
        const std::vector<DirChild>* kids = nullptr;
        if (isDirItem(item)) {
            if (item.root1 && item.root1->type == "dir" && !item.root1->children.empty()) {
                kids = &item.root1->children;
            } else if (item.root2 && item.root2->type == "dir" && !item.root2->children.empty()) {
                kids = &item.root2->children;
            }
            if (kids) {
                int d = 0, f = 0;
                int64_t b = 0;
                countDirChildrenRecursive(*kids, d, f, b);
                subCount = 1 + d + f;
                if (b > 0) sz = b;
            } else if (item.root1 && item.root1->itemCount > 1) {
                subCount = item.root1->itemCount;
            } else if (item.root2 && item.root2->itemCount > 1) {
                subCount = item.root2->itemCount;
            }
        }

        root.itemCount += subCount;
        root.totalBytes += sz;

        std::string dir, name;
        splitRelPath(item.path, dir, name);

        if (isDirItem(item)) {
            // A directory ReconItem itself belongs as a folder node (even at top level!)
            TreeBuilder* cur = &root;
            std::string accum;
            size_t pos = 0;
            while (pos < item.path.size()) {
                size_t slash    = item.path.find('/', pos);
                std::string seg = (slash == std::string::npos) ? item.path.substr(pos) : item.path.substr(pos, slash - pos);
                if (!seg.empty()) {
                    accum       = accum.empty() ? seg : (accum + "/" + seg);
                    auto& child = cur->children[seg];
                    if (child.name.empty()) {
                        child.name = seg;
                        child.key  = accum;
                    }
                    child.itemCount += subCount;
                    child.totalBytes += sz;
                    cur = &child;
                }
                if (slash == std::string::npos) break;
                pos = slash + 1;
            }
            if (kids) addDirChildrenToTree(*cur, accum, *kids);
            continue;
        }

        if (dir.empty()) {
            // Root-level loose file -> aggregate into "Files" bucket like FreeFileSync
            rootFiles.itemCount += 1;
            rootFiles.totalBytes += sz;
            continue;
        }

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

    if (rootFiles.itemCount > 0) {
        root.children["\x01Files"] = std::move(rootFiles);
    }

    view_.setOverviewTree(root.build(root.totalBytes), filters_.folderFilter);
}

void SyncPresenter::rebuildVisibleRows() {
    visibleToAll_.clear();
    visibleRowRefs_.clear();

    for (size_t i = 0; i < allItems_.size(); ++i) {
        const auto& item = allItems_[i];

        // Overview folder filter
        if (!matchesFolderFilter(item, filters_.folderFilter)) continue;

        // Text search filter (matches item path or any expanded child filename)
        if (!filters_.searchText.empty()) {
            bool match = containsInsensitive(item.path, filters_.searchText);
            if (!match && item.root1 && searchMatchesChildren(item.root1->children, filters_.searchText)) match = true;
            if (!match && item.root2 && searchMatchesChildren(item.root2->children, filters_.searchText)) match = true;
            if (!match) continue;
        }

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

    const bool groupedPathMode = (sortPane_ != 1 && sortColumn_ == 0);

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
            switch (sortColumn_) {
            case 0: {
                // FreeFileSync-style path ordering: root loose files first, then folders alphabetically
                std::string_view da, na, db, nb;
                splitRelPathView(ia.path, da, na);
                splitRelPathView(ib.path, db, nb);
                const bool dirA      = isDirItem(ia);
                const bool dirB      = isDirItem(ib);
                const bool rootFileA = da.empty() && !dirA;
                const bool rootFileB = db.empty() && !dirB;
                if (rootFileA != rootFileB) {
                    diff = rootFileA ? -1 : 1;
                } else {
                    std::string_view grpA = dirA ? std::string_view(ia.path) : da;
                    std::string_view grpB = dirB ? std::string_view(ib.path) : db;
                    diff                  = grpA.compare(grpB);
                    if (diff == 0) diff = na.compare(nb);
                }
                break;
            }
            case 1: {
                int64_t sa = sideA ? sideA->sizeBytes : -1;
                int64_t sb = sideB ? sideB->sizeBytes : -1;
                diff       = (sa < sb) ? -1 : (sa > sb ? 1 : 0);
                break;
            }
            case 2: {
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

    itemIndexMap_.clear();
    itemIndexMap_.reserve(allItems_.size());
    for (size_t i = 0; i < allItems_.size(); ++i) {
        itemIndexMap_[itemLookupKey(allItems_[i].pairIndex, allItems_[i].index)] = i;
    }
    allIdxToVisRows_.clear();
    allIdxToVisRows_.reserve(visibleToAll_.size());

    std::vector<DualPaneRow> rows;
    rows.reserve(visibleToAll_.size() * 2);

    std::string activeSyntheticFolder;

    auto emitDirChildren = [&](auto& self, size_t parentAllIdx, const ReconItem& parent,
                               const std::vector<DirChild>& kids, const std::string& parentRelPath, bool onLeft,
                               bool onRight, int depth) -> void {
        for (const auto& child : kids) {
            std::string childPath = parentRelPath.empty() ? child.name : (parentRelPath + "/" + child.name);
            bool selfMatches      = filters_.searchText.empty() || containsInsensitive(childPath, filters_.searchText) ||
                               containsInsensitive(parent.path, filters_.searchText);
            bool childSubMatches = !child.children.empty() && searchMatchesChildren(child.children, filters_.searchText);
            if (!selfMatches && !childSubMatches) continue;

            size_t visIdx = rows.size();
            rows.push_back(makeSubItemRow(parent, child, childPath, onLeft, onRight, depth));
            visibleRowRefs_.push_back(VisibleRowRef{parentAllIdx, {}, childPath, depth, true});
            allIdxToVisRows_[parentAllIdx].push_back(visIdx);

            if (child.type == "dir" && !child.children.empty()) {
                self(self, parentAllIdx, parent, child.children, childPath, onLeft, onRight, depth + 1);
            }
        }
    };

    for (size_t idx : visibleToAll_) {
        const auto& item = allItems_[idx];
        std::string dir, name;
        splitRelPath(item.path, dir, name);

        int baseIndent = 0;
        if (groupedPathMode && !isDirItem(item) && !dir.empty()) {
            if (dir != activeSyntheticFolder) {
                activeSyntheticFolder = dir;
                DualPaneRow grp;
                grp.engineIndex      = -1;
                grp.pairIndex        = item.pairIndex;
                grp.indentDepth      = 0;
                grp.isFolderHeader   = true;
                grp.isSyntheticGroup = true;
                grp.relPath          = dir;
                grp.leftName         = dir;
                grp.rightName        = dir;
                grp.leftType         = "dir";
                grp.rightType        = "dir";
                grp.leftExists       = true;
                grp.rightExists      = true;
                grp.checkable        = true;
                grp.checked          = !itemIsExcluded(item);
                grp.action           = SyncActionIcon::None;
                grp.tooltip          = dir + "  (folder group — click checkbox to toggle all items inside)";
                rows.push_back(std::move(grp));
                visibleRowRefs_.push_back(VisibleRowRef{std::nullopt, dir, dir, 0, false});
            }
            baseIndent = 1;
        } else if (isDirItem(item)) {
            activeSyntheticFolder = item.path;
        }

        size_t mainVisIdx = rows.size();
        DualPaneRow mainRow = makeDualPaneRow(item, baseIndent);
        rows.push_back(std::move(mainRow));
        visibleRowRefs_.push_back(VisibleRowRef{idx, {}, item.path, baseIndent, false});
        allIdxToVisRows_[idx].push_back(mainVisIdx);

        // Expand recursive children for directory ReconItems (new or deleted folders)
        if (isDirItem(item)) {
            bool onLeft  = item.root1 && item.root1->type == "dir";
            bool onRight = item.root2 && item.root2->type == "dir";
            const std::vector<DirChild>* kids = nullptr;
            int truncated                     = 0;
            if (onLeft && !item.root1->children.empty()) {
                kids      = &item.root1->children;
                truncated = item.root1->childrenTruncated;
            } else if (onRight && !item.root2->children.empty()) {
                kids      = &item.root2->children;
                truncated = item.root2->childrenTruncated;
            }
            if (kids && !kids->empty()) {
                emitDirChildren(emitDirChildren, idx, item, *kids, item.path, onLeft, onRight, baseIndent + 1);
            }
            if (truncated > 0) {
                size_t moreVisIdx = rows.size();
                DualPaneRow more;
                more.engineIndex = item.index;
                more.pairIndex   = item.pairIndex;
                more.indentDepth = baseIndent + 1;
                more.isSubItem   = true;
                more.checkable   = false;
                more.dimmed      = true;
                std::string msg  = "... " + std::to_string(truncated) + " more items";
                if (onLeft) {
                    more.leftExists = true;
                    more.leftName   = msg;
                }
                if (onRight) {
                    more.rightExists = true;
                    more.rightName   = msg;
                }
                rows.push_back(std::move(more));
                visibleRowRefs_.push_back(VisibleRowRef{idx, {}, {}, baseIndent + 1, true});
                allIdxToVisRows_[idx].push_back(moreVisIdx);
            }
        }
    }

    // Update synthetic folder headers' checked state in O(N * depth) instead of O(G * N).
    std::unordered_set<std::string_view> checkedFolders;
    checkedFolders.reserve(visibleToAll_.size());
    for (size_t idx : visibleToAll_) {
        const auto& item = allItems_[idx];
        if (itemIsExcluded(item)) continue;
        std::string_view p(item.path);
        checkedFolders.insert(p);
        while (true) {
            auto slash = p.rfind('/');
            if (slash == std::string_view::npos) break;
            p = p.substr(0, slash);
            if (!checkedFolders.insert(p).second) break;
        }
    }
    for (size_t r = 0; r < rows.size(); ++r) {
        if (!rows[r].isSyntheticGroup) continue;
        rows[r].checked = checkedFolders.count(visibleRowRefs_[r].syntheticFolderKey) > 0;
    }

    // Optionally append unchanged/equal files when the Equal (=) filter is enabled
    if (filters_.showEqual && !equalItems_.empty()) {
        std::string activeEqFolder;
        for (const auto& eq : equalItems_) {
            // Apply overview folder filter
            if (!filters_.folderFilter.empty()) {
                if (filters_.folderFilter == "::files") {
                    if (eq.path.find('/') != std::string::npos) continue;
                } else {
                    const std::string& f = filters_.folderFilter;
                    if (eq.path != f && !(eq.path.size() > f.size() && eq.path.compare(0, f.size(), f) == 0 &&
                                          eq.path[f.size()] == '/')) {
                        continue;
                    }
                }
            }
            if (!filters_.searchText.empty() && !containsInsensitive(eq.path, filters_.searchText)) continue;

            std::string dir, name;
            splitRelPath(eq.path, dir, name);
            int indent = 0;
            if (groupedPathMode && !dir.empty()) {
                if (dir != activeEqFolder) {
                    activeEqFolder = dir;
                    DualPaneRow grp;
                    grp.engineIndex      = -1;
                    grp.pairIndex        = eq.pairIndex;
                    grp.indentDepth      = 0;
                    grp.isFolderHeader   = true;
                    grp.isSyntheticGroup = true;
                    grp.isEqual          = true;
                    grp.relPath          = dir;
                    grp.leftName         = dir;
                    grp.rightName        = dir;
                    grp.leftType         = "dir";
                    grp.rightType        = "dir";
                    grp.leftExists       = true;
                    grp.rightExists      = true;
                    grp.checkable        = false;
                    grp.dimmed           = true;
                    grp.reason           = CompareReason::Equal;
                    grp.action           = SyncActionIcon::None;
                    grp.tooltip          = dir + "  (matching folder)";
                    rows.push_back(std::move(grp));
                    visibleRowRefs_.push_back(VisibleRowRef{std::nullopt, {}, dir});
                }
                indent = 1;
            }

            DualPaneRow eqRow;
            eqRow.engineIndex = -1;
            eqRow.pairIndex   = eq.pairIndex;
            eqRow.indentDepth = indent;
            eqRow.isEqual     = true;
            eqRow.relPath     = eq.path;
            eqRow.leftExists  = true;
            eqRow.rightExists = true;
            eqRow.leftName    = name;
            eqRow.rightName   = name;
            eqRow.leftType    = eq.type;
            eqRow.rightType   = eq.type;
            std::string sz    = (eq.type == "file") ? formatBytes(eq.sizeBytes) : "<LINK>";
            std::string dt    = formatTimestamp(eq.mtime);
            eqRow.leftSize    = sz;
            eqRow.rightSize   = sz;
            eqRow.leftDate    = dt;
            eqRow.rightDate   = dt;
            eqRow.checkable   = false;
            eqRow.checked     = false;
            eqRow.dimmed      = true;
            eqRow.reason      = CompareReason::Equal;
            eqRow.action      = SyncActionIcon::None;
            eqRow.actionText  = "=";
            eqRow.statusText  = "Equal";
            eqRow.tooltip     = eq.path + "\nIdentical on both sides (unchanged)";
            rows.push_back(std::move(eqRow));
            visibleRowRefs_.push_back(VisibleRowRef{std::nullopt, {}, eq.path});
        }
    }

    stats_.visibleRows = static_cast<int>(rows.size());
    stats_.totalRows   = stats_.visibleRows + (filters_.showEqual ? 0 : equalCount_);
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

CompareReason SyncPresenter::compareReasonFor(const ReconItem& item) {
    if (item.kind == "problem") return CompareReason::Error;
    if (item.isConflict && !item.forced) return CompareReason::Conflict;
    const bool hasL = item.root1 && item.root1->type != "absent";
    const bool hasR = item.root2 && item.root2->type != "absent";
    if (!hasL && hasR) {
        if (item.root1 && item.root1->status == "deleted") return CompareReason::DeletedLeft;
        return CompareReason::RightOnly;
    }
    if (hasL && !hasR) {
        if (item.root2 && item.root2->status == "deleted") return CompareReason::DeletedRight;
        return CompareReason::LeftOnly;
    }
    if (hasL && hasR) {
        if (item.root1->status == "modified" || item.root1->status == "props_changed") return CompareReason::ModifiedLeft;
        if (item.root2->status == "modified" || item.root2->status == "props_changed") return CompareReason::ModifiedRight;
    }
    return CompareReason::Unknown;
}

const char* SyncPresenter::compareReasonText(CompareReason reason) {
    switch (reason) {
    case CompareReason::Equal:         return "Identical on both sides";
    case CompareReason::LeftOnly:      return "Only on Left (new)";
    case CompareReason::RightOnly:     return "Only on Right (new)";
    case CompareReason::DeletedLeft:   return "Deleted on Left since last sync";
    case CompareReason::DeletedRight:  return "Deleted on Right since last sync";
    case CompareReason::ModifiedLeft:  return "Modified on Left";
    case CompareReason::ModifiedRight: return "Modified on Right";
    case CompareReason::Conflict:      return "Modified on both sides (conflict)";
    case CompareReason::Error:         return "Error scanning path";
    case CompareReason::Unknown:
    default:                           return "Difference detected";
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

DualPaneRow SyncPresenter::makeDualPaneRow(const ReconItem& item, int indentDepth) const {
    DualPaneRow row;
    row.engineIndex    = item.index;
    row.pairIndex      = item.pairIndex;
    row.indentDepth    = indentDepth;
    row.isFolderHeader = isDirItem(item);
    row.relPath        = item.path;
    row.reason         = compareReasonFor(item);

    std::string dir, name;
    splitRelPath(item.path, dir, name);
    const std::string displayName = row.isFolderHeader ? item.path : name;
    if (pairs_.size() > 1) {
        std::string prefix = "[#" + std::to_string(item.pairIndex + 1) + "]";
        dir                = dir.empty() ? prefix : (prefix + " " + dir);
    }

    auto fillSide = [&](const std::optional<ReplicaState>& rs, std::string& outDir, std::string& outName,
                        std::string& outType, std::string& outSize, std::string& outDate, bool& exists,
                        RowVisualKind& tint, bool isLeft) {
        if (!rs || rs->type == "absent") {
            exists = false;
            outDir.clear();
            outName.clear();
            outType.clear();
            outSize.clear();
            outDate.clear();
            tint = RowVisualKind::Normal;
            return;
        }
        exists  = true;
        outDir  = dir;
        outType = rs->type;
        outName = displayName;
        if (rs->type == "file") {
            outSize = formatBytes(rs->sizeBytes);
        } else if (rs->type == "dir") {
            // FreeFileSync leaves Size empty on folder headers when subfiles are listed underneath
            outSize = rs->children.empty() ? "<DIR>" : "";
        } else {
            outSize = "<LINK>";
        }
        outDate = (rs->type == "dir" && !rs->children.empty()) ? "" : formatTimestamp(rs->mtime);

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

    fillSide(item.root1, row.leftRelDir, row.leftName, row.leftType, row.leftSize, row.leftDate, row.leftExists,
             row.leftTint, true);
    fillSide(item.root2, row.rightRelDir, row.rightName, row.rightType, row.rightSize, row.rightDate, row.rightExists,
             row.rightTint, false);

    if (item.kind == "problem") {
        row.leftExists  = true;
        row.leftRelDir  = dir;
        row.leftName    = name;
        row.leftType    = "file";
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
    tip << item.path << "\n" << compareReasonText(row.reason);
    if (!item.problem.empty()) tip << "\nError: " << item.problem;
    if (!item.conflictReason.empty()) tip << "\nConflict: " << item.conflictReason;
    if (!item.syncError.empty()) tip << "\nSync failed: " << item.syncError;
    if (item.root1 && !item.root1->details.empty()) tip << "\nLeft: " << item.root1->status << " — " << item.root1->details;
    if (item.root2 && !item.root2->details.empty()) tip << "\nRight: " << item.root2->status << " — " << item.root2->details;
    row.tooltip = tip.str();
    return row;
}

DualPaneRow SyncPresenter::makeSubItemRow(const ReconItem& parent, const DirChild& child,
                                          const std::string& fullRelPath, bool onLeft, bool onRight,
                                          int indentDepth) const {
    DualPaneRow row;
    row.engineIndex    = parent.index;
    row.pairIndex      = parent.pairIndex;
    row.indentDepth    = indentDepth;
    row.isFolderHeader = (child.type == "dir");
    row.isSubItem      = true;
    row.relPath        = fullRelPath;
    row.reason         = compareReasonFor(parent);
    row.checkable      = true;
    row.checked        = !itemIsExcluded(parent);
    row.forced         = parent.forced;
    row.action         = actionIconFor(parent);
    row.actionText     = actionTextFor(parent);
    row.statusText     = statusTextFor(parent);
    row.dimmed         = (parent.syncStatus == "ok");

    std::string sz   = (child.type == "file") ? formatBytes(child.sizeBytes) : (child.type == "dir" ? "" : "<LINK>");
    std::string date = (child.type == "dir") ? "" : formatTimestamp(child.mtime);

    RowVisualKind sideTint = RowVisualKind::Normal;
    if (parent.syncStatus == "failed") sideTint = RowVisualKind::Error;
    else if (parent.isConflict && !parent.forced) sideTint = RowVisualKind::Conflict;
    else if (parent.isDeletion) sideTint = RowVisualKind::Delete;
    else sideTint = onLeft ? RowVisualKind::LeftToRight : RowVisualKind::RightToLeft;

    if (onLeft) {
        row.leftExists = true;
        row.leftName   = child.name;
        row.leftType   = child.type;
        row.leftSize   = sz;
        row.leftDate   = date;
        row.leftTint   = sideTint;
    }
    if (onRight) {
        row.rightExists = true;
        row.rightName   = child.name;
        row.rightType   = child.type;
        row.rightSize   = sz;
        row.rightDate   = date;
        row.rightTint   = sideTint;
    }

    std::ostringstream tip;
    tip << fullRelPath << "\nPart of folder '" << parent.path << "' (" << compareReasonText(row.reason) << ")";
    if (child.type == "file") tip << "\nSize: " << sz;
    row.tooltip = tip.str();
    return row;
}

std::string SyncPresenter::formatSummaryBanner() const {
    std::ostringstream oss;
    if (stats_.activeItems > 0) {
        oss << "Ready to synchronize — " << stats_.activeItems
            << (stats_.activeItems == 1 ? " action queued" : " actions queued");
        if (stats_.countConflicts > 0) {
            oss << ", " << stats_.countConflicts << (stats_.countConflicts == 1 ? " conflict" : " conflicts");
        }
    } else if (stats_.countConflicts > 0) {
        oss << stats_.countConflicts
            << (stats_.countConflicts == 1 ? " conflict requires resolution" : " conflicts require resolution");
    } else {
        oss << "No active actions selected";
    }
    if (hasScanResult_) {
        oss << (foundArchives_ ? "  •  Unison archive active" : "  •  First-time comparison (no archive)");
    }
    return oss.str();
}

void SyncPresenter::updateCapabilities() {
    UiCapabilities caps;
    caps.busy            = (state_ != BusyState::Idle);
    caps.canCompare      = (state_ == BusyState::Idle && !validPairs().empty());
    caps.canSync         = (state_ == BusyState::Idle && hasCompared_ && stats_.activeItems > 0);
    caps.canAbort        = (state_ == BusyState::Comparing || state_ == BusyState::Syncing);
    caps.canActOnItems   = (state_ == BusyState::Idle && hasCompared_ && !selectedVisibleRows_.empty());
    caps.canDiff         = (state_ == BusyState::Idle && hasCompared_ && selectedVisibleRows_.size() == 1);
    caps.canSaveConfig   = (state_ == BusyState::Idle && !validPairs().empty());
    caps.canDeleteConfig = (state_ == BusyState::Idle && !activeConfig_.empty());
    view_.setCapabilities(caps);
}

} // namespace unison
