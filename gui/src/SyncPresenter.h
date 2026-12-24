#pragma once

#include "IEngineClient.h"
#include "ISyncView.h"

#include <chrono>
#include <functional>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <tuple>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace unison {

class SyncPresenter {
public:
    SyncPresenter(IEngineClient& engine, ISyncView& view, std::string initialProfile = {});
    // Deferred review rows call back into the presenter. The view must outlive it.
    ~SyncPresenter();

    bool initialize(std::string& errorOut);
    void shutdown();

    // Inspection helpers for unit tests
    const std::vector<ProfileInfo>& configurations() const { return configs_; }
    const std::string& activeConfig() const { return activeConfig_; }
    const std::vector<FolderPair>& folderPairs() const { return pairs_; }
    const SyncSettings& settings() const { return settings_; }
    const std::vector<size_t>& visibleItemIndices() const { return visibleToAll_; }
    bool hasUnsavedChanges() const;
    const ViewStats& stats() const { return stats_; }
    const ViewFilterState& filters() const { return filters_; }
    bool isBusy() const { return state_ != BusyState::Idle || restartingEngine_; }
    void checkStall(std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());
    // Regularly while busy: updates the progress and looks for a stall
    void busyTick(std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());

private:
    enum class BusyState { Idle, Comparing, Syncing };

    void wireEngineCallbacks(std::string initialProfile);
    void wireViewCallbacks();

    void refreshConfigs(const std::string& compareName = {}, std::function<void()> then = {});
    void leaveJob(std::function<void()> then); // Runs it unless the user cancels to keep unsaved changes
    void updateTitle();
    bool mayClose(); // False after asking something. Closes later if the answer allows it.
    void requestClose();
    void newConfig();
    void selectConfig(const std::string& name, bool andCompare);
    void loadConfig(const ProfileInfo& cfg, bool andCompare);
    void saveCurrentConfig(std::function<void()> then = {});
    // An existing name other than the open job's is only replaced after asking
    void saveConfigAs(const std::string& name, const std::string& label, std::function<void()> then = {},
                      bool replace = false);
    void saveExclusion(const std::string& pattern);
    void deleteCurrentConfig();

    void addFolderPair();
    void removeFolderPair(size_t pairIndex);
    void swapFolderPair(size_t pairIndex);
    void setFolderPath(size_t pairIndex, bool isRight, const std::string& path);

    void runCompare();
    void comparePairStep(size_t stepIdx, std::vector<size_t> validPairIndices);
    void finishCompare(bool anyEqualUpdates);
    void invalidateComparison();
    void clearResults();
    void cancelCompare();
    void forceCancelCompare();

    void runSync();
    void startSync(bool deletionsConfirmed);
    // The folders to be deleted, as pair, index and side, and what is excluded in them
    using ExcludedCounts = std::map<std::tuple<int, int, bool>, ExcludedCount>;
    ExcludedCounts foldersToDelete() const;
    void countExcluded(std::shared_ptr<ExcludedCounts> counts, std::chrono::steady_clock::time_point deadline);
    void finishCounting(const ExcludedCounts& counts);
    bool askAboutDeletions(const ExcludedCounts& excluded);
    void showOnlyDeletions();
    void syncPairStep(size_t stepIdx, std::vector<size_t> validPairIndices, bool aborted = false);
    void failSync(const std::string& code, const std::string& message);
    void endSync(bool cancelled, std::optional<ErrorText> failure);
    void failCompare(const std::string& code, const std::string& message);
    void abortSync();
    void pauseSync(bool pause);
    void setHeld(); // Stops the progress clock while paused or asking
    void publishProgress(std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());
    void endProgress();

    void toggleItemCheck(size_t visibleRow);
    void cycleItemDirection(size_t visibleRow);
    void applyDirection(const std::vector<size_t>& visibleRows, const std::string& direction);
    void applyIgnore(size_t visibleRow, const std::string& mode);
    void requestDiff(size_t visibleRow);

    std::vector<size_t> validPairs() const;
    std::vector<std::string> buildPrefsList(const FolderPair& pair) const;

    void rebuildAll();
    void rebuildOverviewTree();
    void rebuildVisibleRows();
    bool isExpanded(const ReconItem& item) const;
    void toggleExpanded(size_t visibleRow);
    void loadFolder(size_t allIdx, const std::string& folder);
    void reopenForSearch();
    void computeStats();
    DualPaneRow makeDualPaneRow(const ReconItem& item, int indentDepth = 0) const;
    DualPaneRow makeChangeRow(const ReconItem& folder, const FolderChange& change, int indentDepth) const;
    DualPaneRow makeSubItemRow(const ReconItem& parent, const DirChild& child, const std::string& fullRelPath,
                               bool onLeft, bool onRight, int indentDepth) const;
    std::string formatSummaryBanner() const;
    void updateCapabilities();

    static CompareReason compareReasonFor(const ReconItem& item);
    static const char* compareReasonText(CompareReason reason);
    static SyncActionIcon actionIconFor(const ReconItem& item);
    static std::string actionTextFor(const ReconItem& item);
    static std::string statusTextFor(const ReconItem& item);
    static void splitRelPath(const std::string& fullPath, std::string& dirOut, std::string& nameOut);
    static bool itemIsExcluded(const ReconItem& item);

    struct VisibleRowRef {
        std::optional<size_t> allIdx;
        std::string syntheticFolderKey;
        std::string relPath;
        int indentDepth = 0;
        bool isSubItem  = false;
        std::optional<std::string> folder{}; // In the item, if this row opens or lists more of it
    };

    static uint64_t itemLookupKey(int pairIndex, int engineIndex) {
        return (static_cast<uint64_t>(static_cast<uint32_t>(pairIndex)) << 32) |
               static_cast<uint32_t>(engineIndex);
    }

    IEngineClient& engine_;
    ISyncView& view_;

    std::string engineVersion_;
    std::vector<ProfileInfo> configs_;
    std::string activeConfig_;
    std::string activeLabel_;
    bool blankDefault_ = false; // Don't auto-save exclusions until the user saves the pair.
    std::vector<FolderPair> pairs_;
    SyncSettings settings_;

    struct Job {
        std::vector<FolderPair> pairs;
        SyncSettings settings;
    };
    Job saved_; // As last loaded or saved
    uint64_t jobGeneration_ = 0; // Changes when another job replaces this one
    std::function<void()> afterSave_; // Waiting for the Save As dialog
    std::string title_;

    BusyState state_           = BusyState::Idle;
    bool abortRequested_       = false;
    bool closeAfterSync_       = false;
    bool restartingEngine_     = false;
    uint64_t compareGeneration_ = 0;
    std::chrono::steady_clock::time_point lastProgressAt_{};
    std::string lastActivity_;
    bool awaitingPrompt_ = false;
    std::string pairLabel_;
    std::vector<double> pairWork_;

    // What a pair's plan covers, and which way
    struct PairPlan {
        int64_t bytes = 0, entries = 0;
        bool toRight = false, toLeft = false;
    };
    std::vector<PairPlan> pairPlans_;
    std::vector<SyncReport::PairState> pairStates_; // Of the current sync
    int recycled_     = 0; // Old versions moved away in the current sync
    int keptInFolder_ = 0;
    SyncProgressTracker progress_;
    bool pauseRequested_ = false;
    bool paused_         = false; // The engine has stopped working
    std::function<void()> heldPair_; // The next pair, waiting for Resume
    bool hasCompared_          = false;
    bool hasScanResult_    = false;
    uint64_t reviewGeneration_ = 0;
    int pendingEdits_ = 0;
    bool loadingFolder_    = false;
    bool countingExcluded_ = false; // Before the question about deletions
    bool canCountExcluded_ = true;
    bool canListFolders_   = true; // Until an earlier engine says otherwise
    bool foundArchives_    = false;
    std::set<int> emptiedPairs_; // Pairs in which the engine found one side emptied
    bool deletionsConfirmed_ = false; // For the current sync, so the engine needn't ask
    int activeEnginePair_  = -1; // Which pairIndex is currently scanned & open in the engine

    std::vector<ReconItem> allItems_;
    std::vector<EqualItem> equalItems_;
    int equalCount_     = 0;
    int64_t equalBytes_ = 0;
    std::vector<size_t> visibleToAll_;
    std::vector<VisibleRowRef> visibleRowRefs_;
    std::map<std::pair<int, std::string>, bool> expanded_; // Renamed folders opened or closed by the user
    std::unordered_map<uint64_t, size_t> itemIndexMap_;
    std::vector<std::optional<size_t>> firstVisibleRow_;
    std::vector<size_t> selectedVisibleRows_;
    std::map<std::pair<int, std::string>, std::string> prevDirBeforeSkip_;
    std::map<std::pair<int, std::string>, std::string> multiPairOverrides_;

    ViewFilterState filters_;
    ViewStats stats_;
    int sortPane_       = 0; // 0 = left, 1 = center, 2 = right
    int sortColumn_     = 0;
    bool sortAscending_ = true;
};

} // namespace unison
