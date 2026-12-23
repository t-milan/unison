#include "SyncProgressWindow.h"

#include <velo/Border.h>
#include <velo/ComboBox.h>
#include <velo/Document.h>
#include <velo/Grid.h>
#include <velo/Icon.h>
#include <velo/ProgressBar.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>
#include <memory>

namespace unison {

namespace {

constexpr double kMiB         = 1024.0 * 1024.0;
constexpr SDL_Color kGreen    = {16, 124, 16, 255}, kGreenDark = {108, 203, 95, 255};
constexpr SDL_Color kBlue     = {0, 95, 184, 255}, kBlueDark = {96, 205, 255, 255};
constexpr SDL_Color kAmber    = {157, 93, 0, 255}, kAmberDark = {252, 225, 0, 255};
constexpr SDL_Color kGray     = {110, 110, 110, 255}, kGrayDark = {160, 160, 160, 255};

constexpr std::string_view kMarkup = R"xaml(
<Window title="Folder sync" width="480" height="auto" resizable="false">
    <Grid rows="auto,auto,auto,auto,auto,auto,auto,auto,auto" padding="20">
        <Grid row="0" columns="auto,auto,auto,auto,auto,*,auto" columnspacing="8">
            <Glyph id="fromIcon" column="0" valign="center" />
            <Label id="from" column="1" valign="center" />
            <Label id="arrow" column="2" color="secondary" valign="center" margin="2,0" />
            <Glyph id="toIcon" column="3" valign="center" />
            <Label id="to" column="4" valign="center" />
            <Label id="pair" column="6" style="caption" color="secondary" valign="center" />
        </Grid>
        <Grid row="1" columns="*,auto" columnspacing="12" margin="0,8,0,8">
            <Label id="time" column="0" style="subtitle" trim="end" valign="center" />
            <Label id="percent" column="1" style="subtitle" valign="center" />
        </Grid>
        <ProgressBar id="progress" row="2" height="12" />
        <Grid row="3" columns="*,auto" margin="0,6,0,12">
            <Label id="bytes" column="0" />
            <Label id="items" column="1" />
        </Grid>
        <Border id="card" row="4" cornerradius="6" padding="14,9">
            <Grid columns="auto,*" columnspacing="14">
                <Glyph id="operationIcon" column="0" valign="center" />
                <Grid column="1" rows="auto,auto">
                    <Grid row="0" columns="auto,*" columnspacing="10">
                        <Label id="operation" column="0" style="bodystrong" />
                        <Label id="note" column="1" style="caption" trim="end" valign="center" />
                    </Grid>
                    <Label id="path" row="1" style="caption" color="secondary" trim="middle" />
                </Grid>
            </Grid>
        </Border>
        <Grid row="5" columns="auto,*,auto" margin="0,10,0,0" height="32">
            <SectionToggle id="toggle" column="0" valign="center" tooltip="Show or hide the speed charts" />
            <ComboBox id="span" column="2" width="160" valign="center" tooltip="Time shown in both charts">
                <Item text="Last 60 seconds" />
                <Item text="Last 5 minutes" />
                <Item text="Entire session" />
            </ComboBox>
        </Grid>
        <Grid id="charts" row="6" rows="auto,104,auto,*">
            <Grid row="0" columns="*,auto" margin="0,8,0,0">
                <Label column="0" text="Transfer speed (MB/s)" />
                <Label id="transferNow" column="1" style="bodystrong" />
            </Grid>
            <TimeChart id="transfer" row="1" axiswidth="42" minaxismax="1" timeaxis="false" />
            <Grid row="2" columns="*,auto" margin="0,4,0,0">
                <Label column="0" text="Processing speed (items/s)" />
                <Label id="itemsNow" column="1" style="bodystrong" />
            </Grid>
            <TimeChart id="itemSpeed" row="3" axiswidth="42" minaxismax="10" />
        </Grid>
        <HDivider row="7" margin="0,12,0,12" />
        <Grid row="8" columns="auto,*,auto,auto" columnspacing="8">
            <Label column="0" text="Elapsed" color="secondary" valign="center" />
            <Label id="elapsed" column="1" valign="center" tooltip="Time since the sync started, pauses included" />
            <Button id="pause" column="2" text="Pause" width="104" height="32" />
            <Button id="stop" column="3" text="Stop" width="104" height="32" />
        </Grid>
    </Grid>
</Window>
)xaml";

std::shared_ptr<velo::Image> icon(const std::string& name) {
    try {
        return velo::loadIcon("icons/" + name + ".svg");
    } catch (const std::exception&) {
        return nullptr;
    }
}

// An icon in one color, the secondary text's unless set
class Glyph : public velo::Widget {
public:
    void set(const std::string& name) {
        if (name == name_) return;
        name_  = name;
        image_ = icon(name);
        invalidate(false);
    }
    void setColor(SDL_Color color) {
        color_ = color;
        invalidate(false);
    }
    void setSize(int size) { setField(size_, size); }

    void render(velo::RenderContext& ctx) override {
        if (image_ && bounds.w > 0) image_->drawMask(ctx.renderer, bounds, color_.value_or(ctx.theme.textSecondary));
    }

protected:
    SDL_Point measureContent(const velo::LayoutContext&, SDL_Point) override { return {px(size_), px(size_)}; }

private:
    std::string name_;
    std::shared_ptr<velo::Image> image_;
    std::optional<SDL_Color> color_;
    int size_ = 18;
};

// The heading that shows and hides the charts
class SectionToggle : public velo::ButtonBase {
public:
    std::function<void()> onClick;

    void setExpanded(bool expanded) { setField(expanded_, expanded, false); }

    void click() override {
        if (onClick) onClick();
    }
    void render(velo::RenderContext& ctx) override {
        const auto& theme = ctx.theme;
        if (isHovered() || isPressed()) {
            SDL_Color wash = theme.textPrimary;
            wash.a         = isPressed() ? 24 : 14;
            velo::fillRoundedRect(ctx.renderer, bounds, px(4), wash);
        }
        const int size    = px(14);
        const auto& image = expanded_ ? down_ : right_;
        if (image)
            image->drawMask(ctx.renderer, {bounds.x + px(4), bounds.y + (bounds.h - size) / 2, size, size},
                            theme.textPrimary);
        text_.update(ctx, "Performance", theme.textPrimary, ctx.fontFor(velo::TextStyle::BodyStrong));
        text_.draw(ctx, bounds.x + px(26), bounds.y + (bounds.h - text_.height) / 2);
        if (isFocused() && ctx.focusVisible)
            velo::strokeRoundedRect(ctx.renderer, bounds, px(4), theme.focusRing, std::max(px(1), 1));
    }

protected:
    SDL_Point measureContent(const velo::LayoutContext& ctx, SDL_Point) override {
        const auto size = ctx.textSize("Performance", ctx.fontFor(velo::TextStyle::BodyStrong));
        return {size.x + px(34), px(28)};
    }

private:
    bool expanded_ = true;
    std::shared_ptr<velo::Image> down_ = icon("chevron-down"), right_ = icon("chevron-right");
    velo::CachedText text_;
};

void registerWidgets() {
    static const bool registered = [] {
        velo::UIFactory::registerElement("Glyph", [] { return std::make_unique<Glyph>(); }, velo::ElementContent::None);
        velo::UIFactory::registerElement(
            "SectionToggle", [] { return std::make_unique<SectionToggle>(); }, velo::ElementContent::None);
        return true;
    }();
    (void)registered;
}

std::string decimal(double value, const char* unit) {
    char text[48];
    const int digits = value >= 100 || value < 0.005 ? 0 : value >= 1 ? 1 : 2;
    std::snprintf(text, sizeof(text), "%.*f %s", digits, value, unit);
    return text;
}

std::string transferText(double mbPerSec) { return decimal(mbPerSec, "MB/s"); }
std::string itemText(double perSec) {
    return perSec >= 10 ? formatCount(std::llround(perSec)) + " items/s" : decimal(perSec, "items/s");
}

// Long names would push the other folder out of the window
std::string shorten(const std::string& name) {
    size_t at = 0;
    int characters = 0;
    for (; at < name.size() && characters < 21; ++characters) {
        do ++at;
        while (at < name.size() && (static_cast<unsigned char>(name[at]) & 0xC0) == 0x80);
    }
    return at < name.size() ? name.substr(0, at) + "…" : name;
}

const char* iconFor(SyncOperation operation) {
    switch (operation) {
    case SyncOperation::Copying:
    case SyncOperation::CopyingSmallFiles:
    case SyncOperation::CopyingLargeFile:
    case SyncOperation::Replacing:        return "copy";
    case SyncOperation::Deleting:         return "delete";
    case SyncOperation::UpdatingDetails:  return "info";
    case SyncOperation::Renaming:
    case SyncOperation::Merging:          return "swap";
    case SyncOperation::Checking:         return "compare";
    case SyncOperation::SavingHistory:    return "save";
    case SyncOperation::WaitingForAnswer: return "info";
    case SyncOperation::Pausing:
    case SyncOperation::Paused:           return "pause";
    case SyncOperation::Stopping:         return "stop";
    case SyncOperation::Starting:         break;
    }
    return "sync";
}

bool isDrive(const std::string& name) { return name.size() == 2 && name[1] == ':'; }

void setText(velo::Window& window, const char* id, const std::string& text) {
    window.getById<velo::Label>(id)->setText(text);
}

int indexOf(int seconds) { return seconds == 0 ? 2 : seconds == 300 ? 1 : 0; }

} // namespace

void SyncProgressWindow::setPreferencesDir(const std::string& unisonDir) {
    if (unisonDir == preferencesDir_) return;
    preferencesDir_ = unisonDir;
    preferences_    = DesktopPreferences::load(unisonDir);
}

void SyncProgressWindow::update(const SyncProgressState* state) {
    if (!state) {
        syncing_ = dismissed_ = false;
        transferHistory_.clear();
        itemHistory_.clear();
        if (window_) std::exchange(window_, nullptr)->close();
        return;
    }
    syncing_ = true;
    state_   = *state;
    for (const auto& sample : state->newSamples) {
        transferHistory_.push_back({sample.time, sample.bytesPerSec / kMiB});
        itemHistory_.push_back({sample.time, sample.itemsPerSec});
        if (window_) {
            transfer_->addPoint(transferHistory_.back().time, transferHistory_.back().value);
            items_->addPoint(itemHistory_.back().time, itemHistory_.back().value);
        }
    }
    if (window_) show();
    // Not over a question on the main window
    else if (!dismissed_ && state->elapsed >= kOpensAfter && !main_.hasDialog()) open();
}

void SyncProgressWindow::open() {
    if (!syncing_) return;
    if (window_) {
        window_->bringToFront();
        return;
    }
    dismissed_ = false;
    registerWidgets();
    auto document = velo::UIFactory::loadFromMarkup(kMarkup);
    document.getById<velo::Grid>("charts")->setHeight(kChartsHeight);
    document.getById<velo::Grid>("charts")->setVisible(preferences_.performanceExpanded);

    // Centered on the main window, as far as the screen allows
    velo::WindowPlacement placement;
    const auto main = main_.placement();
    if (main.position && main.size) {
        const auto pixels = [&](double size) { return static_cast<int>(std::lround(size * main_.scale())); };
        const SDL_Point size = {pixels(480), pixels(preferences_.performanceExpanded ? 620 : 340)};
        SDL_Point at = {main.position->x + (pixels(main.size->x) - size.x) / 2,
                        main.position->y + (pixels(main.size->y) - size.y) / 2};
        SDL_Rect screen;
        if (SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(main_.sdlWindow()), &screen)) {
            at.x = std::max(std::min(at.x, screen.x + screen.w - size.x), screen.x);
            at.y = std::max(std::min(at.y, screen.y + screen.h - size.y), screen.y);
        }
        placement.position = at;
    }
    window_ = &app_.createWindow(std::move(document), placement);
    bind();
    show();
}

void SyncProgressWindow::bind() {
    velo::Window& window = *window_;
    transfer_            = window.getById<velo::TimeChart>("transfer");
    items_               = window.getById<velo::TimeChart>("itemSpeed");
    transfer_->setLineColors(kGreen, kGreenDark);
    items_->setLineColors(kBlue, kBlueDark);
    transfer_->formatValue    = transferText;
    items_->formatValue       = itemText;
    transfer_->onHoverChanged = [this] { items_->setHoverPosition(transfer_->hoverPosition()); };
    items_->onHoverChanged    = [this] { transfer_->setHoverPosition(items_->hoverPosition()); };
    transfer_->setPoints(transferHistory_);
    items_->setPoints(itemHistory_);

    window.getById<Glyph>("operationIcon")->setSize(24);
    auto* toggle    = window.getById<SectionToggle>("toggle");
    toggle->onClick = [this] {
        preferences_.performanceExpanded = !preferences_.performanceExpanded;
        setExpanded(preferences_.performanceExpanded, true);
        preferences_.save(preferencesDir_);
    };
    auto* span               = window.getById<velo::ComboBox>("span");
    span->onSelectionChanged = [this, span] {
        const int seconds[]             = {60, 300, 0};
        preferences_.performanceSeconds = seconds[std::clamp(span->selectedIndex(), 0, 2)];
        setTimeSpan(preferences_.performanceSeconds);
        preferences_.save(preferencesDir_);
    };
    span->setSelectedIndex(indexOf(preferences_.performanceSeconds));
    setTimeSpan(preferences_.performanceSeconds);
    setExpanded(preferences_.performanceExpanded, false);

    auto* pause = window.getById<velo::Button>("pause");
    auto* stop  = window.getById<velo::Button>("stop");
    for (auto* button : {pause, stop}) button->setMonochromeIcon(true);
    stop->setIcon(icon("stop"));
    pause->onClick = [this] {
        if (onPause) onPause(!state_.paused);
    };
    stop->onClick = [this] {
        if (onStop) onStop();
    };
    window.onClosed = [this, closed = &window] {
        if (window_ != closed) return; // The sync ended
        window_    = nullptr;
        dismissed_ = true;
        if (onClosed) onClosed();
    };
}

void SyncProgressWindow::setExpanded(bool expanded, bool resize) {
    velo::Window& window = *window_;
    window.getById<SectionToggle>("toggle")->setExpanded(expanded);
    window.getById<velo::ComboBox>("span")->setVisible(expanded);
    window.getById<velo::Grid>("charts")->setVisible(expanded);
    if (!resize) return;
    int w = 0, h = 0;
    SDL_GetWindowSize(window.sdlWindow(), &w, &h);
    const int change = static_cast<int>(std::lround(kChartsHeight * window.scale()));
    h += expanded ? change : -change;
    SDL_SetWindowSize(window.sdlWindow(), w, h);
    // Growing downwards may leave the screen, with the buttons
    int x = 0, y = 0;
    SDL_Rect screen;
    if (expanded && SDL_GetWindowPosition(window.sdlWindow(), &x, &y) &&
        SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(window.sdlWindow()), &screen) &&
        y + h > screen.y + screen.h)
        window.setPosition({x, std::max(screen.y + screen.h - h, screen.y)});
}

void SyncProgressWindow::setTimeSpan(int seconds) {
    transfer_->setTimeSpan(seconds);
    items_->setTimeSpan(seconds);
}

void SyncProgressWindow::show() {
    velo::Window& window = *window_;
    const bool dark      = window.theme().isDark;
    const auto& s        = state_;

    setText(window, "from", shorten(s.from));
    setText(window, "to", shorten(s.to));
    window.getById<velo::Label>("from")->setToolTip(s.from);
    window.getById<velo::Label>("to")->setToolTip(s.to);
    setText(window, "arrow", s.bothWays ? "↔" : "→");
    setText(window, "pair", s.pairText);
    window.getById<Glyph>("fromIcon")->set(isDrive(s.from) ? "drive" : "folder");
    window.getById<Glyph>("toIcon")->set(isDrive(s.to) ? "drive" : "folder");

    setText(window, "time", s.timeText);
    setText(window, "percent", std::to_string(static_cast<int>(s.fraction * 100)) + "%");
    setText(window, "bytes", s.bytesText.empty() ? "No data to transfer" : s.bytesText);
    setText(window, "items", s.itemsText);
    setText(window, "elapsed", s.elapsedText);

    const bool resting = s.operation == SyncOperation::Paused || s.operation == SyncOperation::Pausing ||
                         s.operation == SyncOperation::Stopping || s.operation == SyncOperation::WaitingForAnswer;
    const SDL_Color green = dark ? kGreenDark : kGreen;
    const SDL_Color tone  = resting ? (dark ? kGrayDark : kGray) : s.slow ? (dark ? kAmberDark : kAmber) : green;
    auto* progress        = window.getById<velo::ProgressBar>("progress");
    progress->setValue(s.fraction);
    progress->setFillColor(resting ? tone : green);
    SDL_Color wash = tone;
    wash.a         = dark ? 36 : 28;
    window.getById<velo::Border>("card")->setBackground(wash);
    auto* operationIcon = window.getById<Glyph>("operationIcon");
    operationIcon->set(iconFor(s.operation));
    operationIcon->setColor(tone);
    setText(window, "operation", s.operationText);
    setText(window, "note", s.note);
    window.getById<velo::Label>("note")->setToolTip(s.note);

    // Spaced out as in "Textures / Thumbnails / oak.png"
    std::string path;
    for (const char c : s.path) {
        if (c == '/') path += " / ";
        else path += c;
    }
    setText(window, "path", path.empty() ? " " : path);
    window.getById<velo::Label>("path")->setToolTip(s.path);

    auto* pause = window.getById<velo::Button>("pause");
    if (pause->getText() != (s.paused ? "Resume" : "Pause") || !pause->icon()) {
        pause->setText(s.paused ? "Resume" : "Pause");
        pause->setIcon(icon(s.paused ? "play" : "pause"));
    }
    pause->setEnabled(s.canPause);
    window.getById<velo::Button>("stop")->setEnabled(s.canStop);
    showSpeeds();
}

void SyncProgressWindow::showSpeeds() {
    const bool dark  = window_->theme().isDark;
    const bool still = transferHistory_.empty() || state_.operation == SyncOperation::Paused;
    auto* transfer   = window_->getById<velo::Label>("transferNow");
    auto* items      = window_->getById<velo::Label>("itemsNow");
    transfer->setText(still ? "–" : transferText(transferHistory_.back().value));
    items->setText(still ? "–" : itemText(itemHistory_.back().value));
    transfer->setColor(dark ? kGreenDark : kGreen);
    items->setColor(dark ? kBlueDark : kBlue);
}

} // namespace unison
