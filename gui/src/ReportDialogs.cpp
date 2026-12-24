#include "ReportDialogs.h"

#include <velo/Border.h>
#include <velo/Document.h>
#include <velo/ScrollViewer.h>
#include <velo/Widgets.h>

#include <algorithm>
#include <memory>
#include <string_view>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>

namespace unison {

namespace {

// Of one reason. Copy report has them all.
constexpr size_t kShownEntries = 20;

constexpr std::string_view kProblemMarkup = R"xaml(
<Window title="Problem" width="520" height="auto" resizable="false">
    <StackPanel padding="20" spacing="10">
        <Label id="problemTitle" style="subtitle" wrap="true" />
        <Label id="problemHappened" wrap="true" />
        <Label id="problemEffect" wrap="true" />
        <Label id="problemNext" style="bodystrong" wrap="true" />
        <Border id="problemDetails" background="card" borderbrush="card" cornerradius="6" padding="10">
            <ScrollViewer height="96" vscroll="auto" hscroll="disabled">
                <Label id="problemDetail" style="caption" color="secondary" wrap="true" />
            </ScrollViewer>
        </Border>
        <StackPanel orientation="horizontal" halign="right" padding="0" spacing="8">
            <Button id="problemCopy" text="Copy details" width="120" height="32" />
            <Button id="problemClose" text="OK" width="96" height="32" default="true" cancel="true" />
        </StackPanel>
    </StackPanel>
</Window>
)xaml";

constexpr std::string_view kReportMarkup = R"xaml(
<Window title="Last sync" width="660" height="560">
    <Grid rows="auto,auto,*,auto" padding="20" rowspacing="8">
        <Label id="reportTitle" row="0" style="subtitle" />
        <Label id="reportSummary" row="1" color="secondary" wrap="true" />
        <Border row="2" background="card" borderbrush="card" cornerradius="6" padding="4">
            <ScrollViewer id="reportScroll" vscroll="auto" hscroll="disabled">
                <StackPanel id="reportBody" padding="12" spacing="4" />
            </ScrollViewer>
        </Border>
        <StackPanel row="3" orientation="horizontal" halign="right" padding="0" spacing="8" margin="0,6,0,0">
            <Button id="reportBin" text="Open Recycle Bin" width="150" height="32" />
            <Button id="reportCopy" text="Copy report" width="120" height="32"
                    tooltip="Copy the full report, with technical details" />
            <Button id="reportClose" text="Close" width="96" height="32" default="true" cancel="true" />
        </StackPanel>
    </Grid>
</Window>
)xaml";

void copyOnClick(velo::Button* button, std::string text) {
    button->onClick = [button, text = std::move(text)] {
        if (SDL_SetClipboardText(text.c_str())) button->setText("Copied");
    };
}

class Body {
public:
    explicit Body(velo::StackPanel& panel) : panel_(panel) {}

    velo::Label& add(const std::string& text, velo::TextStyle style = velo::TextStyle::Body,
                     velo::Label::Tone tone = velo::Label::Tone::Primary, bool wrap = true) {
        auto label = std::make_unique<velo::Label>(text, tone);
        label->setTextStyle(style);
        label->setWrap(wrap);
        auto& added = *label;
        panel_.addChild(std::move(label));
        return added;
    }
    void heading(const std::string& text) {
        add(text, velo::TextStyle::BodyStrong).setMargin({0, panel_.getChildren().size() > 1 ? 12 : 0, 0, 0});
    }

private:
    velo::StackPanel& panel_;
};

} // namespace

velo::Window& showProblemDialog(velo::Window& parent, const ErrorText& problem) {
    // Filled in before it opens, which is when it takes the height of its text
    auto document  = velo::UIFactory::loadFromMarkup(kProblemMarkup);
    const auto set = [&document](const char* id, const std::string& text) {
        auto* label = document.getById<velo::Label>(id);
        label->setText(text);
        label->setVisible(!text.empty());
    };
    set("problemTitle", problem.title);
    set("problemHappened", problem.happened);
    set("problemEffect", problem.effect);
    set("problemNext", problem.next);
    set("problemDetail", problem.detail);
    auto* copy = document.getById<velo::Button>("problemCopy");
    document.getById<velo::Border>("problemDetails")->setVisible(!problem.detail.empty());
    copy->setVisible(!problem.detail.empty());
    copyOnClick(copy, problem.toText());
    velo::Window& dialog = parent.openDialog(std::move(document));
    dialog.getById<velo::Button>("problemClose")->onClick = [&dialog] { dialog.close(); };
    return dialog;
}

velo::Window& showReportDialog(velo::Window& parent, const SyncReport& report) {
    using Tone  = velo::Label::Tone;
    using Style = velo::TextStyle;

    velo::Window& dialog = parent.openDialog(kReportMarkup);
    dialog.getById<velo::Label>("reportTitle")->setText(report.title());
    std::string about = formatTimestamp(static_cast<double>(report.finished));
    if (!report.config.empty()) about = report.config + "   ·   " + about;
    dialog.getById<velo::Label>("reportSummary")->setText(about + "\n" + report.summary());

    Body body(*dialog.getById<velo::StackPanel>("reportBody"));
    if (report.failure) {
        body.heading(report.failure->title);
        body.add(report.failure->happened);
        body.add(report.failure->effect);
        body.add(report.failure->next);
        body.add(report.failure->detail, Style::Caption, Tone::Secondary);
    }
    for (const auto& pair : report.pairs) {
        body.heading(report.pairs.size() > 1 ? "Pair " + std::to_string(pair.number) : "Folders");
        body.add(pair.folders.left + "   |   " + pair.folders.right, Style::Caption, Tone::Secondary);
        body.add(pair.text());
    }
    if (const auto old = report.oldVersions(); !old.empty()) {
        body.heading("Deleted and replaced files");
        body.add(old);
    }
    for (const auto& issue : report.issues) {
        body.heading(issue.text.title + "   (" + std::to_string(issue.entries.size()) + ")");
        body.add(issue.text.happened);
        body.add(issue.text.next);
        const size_t shown = std::min(issue.entries.size(), kShownEntries);
        for (size_t i = 0; i < shown; ++i) {
            const auto& entry = issue.entries[i];
            auto& label       = body.add(
                (report.pairs.size() > 1 ? "[" + std::to_string(entry.pair) + "]  " : "") + entry.path, Style::Caption,
                Tone::Secondary, false);
            label.setTrim(velo::Label::Trim::Middle);
            label.setToolTip(entry.path + (entry.detail.empty() ? "" : "\n" + entry.detail));
        }
        if (shown < issue.entries.size())
            body.add("and " + std::to_string(issue.entries.size() - shown) + " more. Copy report lists them all.",
                     Style::Caption, Tone::Secondary);
    }
    if (report.total(&SyncReport::Pair::unknown) > 0) {
        body.heading("Not confirmed");
        body.add("The sync stopped before it could say whether these actions finished. Comparing again shows what is "
                 "left to do.");
    }

    auto* bin = dialog.getById<velo::Button>("reportBin");
    bin->setVisible(report.recycled > 0);
    bin->onClick = [] { ShellExecuteW(nullptr, L"open", L"shell:RecycleBinFolder", nullptr, nullptr, SW_SHOWNORMAL); };
    copyOnClick(dialog.getById<velo::Button>("reportCopy"), report.toText());
    dialog.getById<velo::Button>("reportClose")->onClick = [&dialog] { dialog.close(); };
    return dialog;
}

} // namespace unison
