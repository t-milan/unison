#pragma once

#include "IEngineClient.h"
#include "ISyncView.h"

#include <string>
#include <vector>

namespace unison {

class SyncPresenter {
public:
    SyncPresenter(IEngineClient& engine, ISyncView& view);

    bool initialize(std::string& errorOut);
    void shutdown();

    // Inspection helpers for unit tests
    const std::vector<ProfileInfo>& profiles() const { return profiles_; }
    const std::string& activeProfile() const { return activeProfile_; }
    const std::vector<size_t>& visibleItemIndices() const { return visibleToAll_; }
    const SyncSummary& summary() const { return summary_; }
    bool isBusy() const { return state_ != BusyState::Idle; }

private:
    enum class BusyState { Idle, Opening, Scanning, Syncing };

    void wireEngineCallbacks();
    void wireViewCallbacks();

    void refreshProfiles(const std::string& autoOpenName = {});
    void openProfile(const std::string& name);
    void openRoots(const std::string& root1, const std::string& root2);
    void createProfile(const std::string& name, const std::string& root1, const std::string& root2,
                       const std::string& label);
    void deleteCurrentProfile();
    void runScan();
    void runSync();
    void abortSync();
    void applyDirection(const std::vector<size_t>& visibleRows, const std::string& direction);
    void applyIgnore(size_t visibleRow, const std::string& mode);
    void requestDiff(size_t visibleRow);

    void rebuildVisibleRows();
    RowViewModel makeRowViewModel(const ReconItem& item) const;
    std::string formatDetails(const ReconItem& item) const;
    std::string formatSummaryBanner() const;
    void updateCapabilities();
    void updateDetailsForSelection();

    static std::string formatActionArrow(const ReconItem& item);
    static std::string formatItemStatus(const ReconItem& item);
    static RowVisualKind visualKindFor(const ReconItem& item);

    IEngineClient& engine_;
    ISyncView& view_;

    std::string engineVersion_;
    std::vector<ProfileInfo> profiles_;
    std::string activeProfile_;
    std::string root1_;
    std::string root2_;
    std::string root1Label_ = "Replica 1";
    std::string root2Label_ = "Replica 2";
    bool rootsOpen_         = false;
    bool hasScanned_        = false;

    BusyState state_ = BusyState::Idle;
    std::vector<ReconItem> allItems_;
    std::vector<size_t> visibleToAll_;
    std::vector<size_t> selectedVisibleRows_;
    SyncSummary summary_;

    std::string filterText_;
    FilterMode filterMode_ = FilterMode::All;
    int sortColumn_        = 0;
    bool sortAscending_    = true;
};

} // namespace unison
