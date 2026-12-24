#pragma once

#include "ISyncView.h"

namespace unison {

class FakeSyncView : public ISyncView {
public:
    std::string title;
    std::string archiveDir;
    std::vector<ProfileInfo> configs;
    std::string activeConfig;
    std::vector<FolderPair> pairs;
    std::vector<FolderPair> resolvedPairs;
    SyncSettings settings;
    OverviewNode overview;
    std::string selectedOverview;
    ReviewRows rows;
    ViewFilterState filters;
    ViewStats stats;
    std::string status;
    double progress      = 0.0;
    bool progressVisible = false;
    UiCapabilities caps;
    std::string lastError;
    std::string lastDiffTitle;
    int lastPromptId = -1;
    bool askedSaveAs = false;

    void setWindowTitle(const std::string& t) override { title = t; }
    void setArchiveDir(const std::string& p) override { archiveDir = p; }
    void setConfigurations(const std::vector<ProfileInfo>& c, const std::string& a) override {
        configs      = c;
        activeConfig = a;
    }
    void setFolderPairs(const std::vector<FolderPair>& p) override { resolvedPairs = pairs = p; }
    void setResolvedFolders(size_t i, FolderPair folders) override { resolvedPairs.at(i) = std::move(folders); }
    void setSettings(const SyncSettings& s) override { settings = s; }
    void setOverviewTree(OverviewNode r, const std::string& sel) override {
        overview         = std::move(r);
        selectedOverview = sel;
    }
    void setRows(ReviewRows r) override { rows = std::move(r); }
    void refreshRow(size_t idx) override {
        if (idx < rows.size()) rows.invalidate(idx);
    }
    void setSortIndicator(int, int, bool) override {}
    void setViewFilters(const ViewFilterState& f, const ViewStats& st) override {
        filters = f;
        stats   = st;
    }
    void setStatusText(const std::string& t) override { status = t; }
    void setProgress(double f, bool v) override {
        progress        = f;
        progressVisible = v;
    }
    std::optional<SyncProgressState> syncProgress;
    void setSyncProgress(const SyncProgressState* s) override {
        syncProgress = s ? std::optional<SyncProgressState>(*s) : std::nullopt;
    }
    void setCapabilities(const UiCapabilities& c) override { caps = c; }
    void showError(const std::string&, const std::string& msg) override { lastError = msg; }
    std::optional<ErrorText> problem;
    std::optional<SyncReport> report;
    int reportsShown = 0;
    void showProblem(const ErrorText& p) override {
        problem   = p;
        lastError = p.title;
    }
    void setSyncReport(const SyncReport& r, bool show) override {
        report = r;
        reportsShown += show;
    }
    void showInfo(const std::string&, const std::string&) override {}
    void showDiffDialog(const std::string& t, const std::string&) override { lastDiffTitle = t; }
    void showSaveConfigDialog(const std::string&, const std::string&) override { askedSaveAs = true; }
    void showConfirmPrompt(int id, const std::string&, const std::string&, const std::string&,
                           const std::string&) override {
        lastPromptId = id;
    }
    std::optional<UnsavedPrompt> unsavedPrompt;
    std::function<void(UnsavedChoice)> answerUnsaved;
    bool closed = false;
    void askUnsaved(const UnsavedPrompt& prompt, std::function<void(UnsavedChoice)> onChoice) override {
        unsavedPrompt = prompt;
        answerUnsaved = std::move(onChoice);
    }
    std::string question;
    std::function<void(bool)> answer;
    void askConfirm(const std::string& t, const std::string&, const std::string&, const std::string&,
                    std::function<void(bool)> onAnswer) override {
        question = t;
        answer   = std::move(onAnswer);
    }
    std::string deletionTitle, deletionMessage;
    std::function<void(DeletionChoice)> answerDeletions;
    void askDeletions(const std::string& t, const std::string& m, std::function<void(DeletionChoice)> onChoice) override {
        deletionTitle   = t;
        deletionMessage = m;
        answerDeletions = std::move(onChoice);
    }
    void closeWindow() override { closed = true; }
};

} // namespace unison
