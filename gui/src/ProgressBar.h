#pragma once

#include <velo/Document.h>
#include <velo/Widget.h>

#include <algorithm>

namespace unison {

// Minimal Windows 11-styled horizontal progress bar registered as <ProgressBar>.
class ProgressBar : public velo::Widget {
public:
    void setValue(double fraction) {
        double clamped = std::clamp(fraction, 0.0, 1.0);
        if (clamped != value_) {
            value_ = clamped;
            invalidate(false);
        }
    }
    double value() const { return value_; }

    void render(velo::RenderContext& ctx) override {
        if (bounds.w <= 0 || bounds.h <= 0) return;
        const int radius = bounds.h / 2;
        velo::fillRoundedRect(ctx.renderer, bounds, radius, ctx.theme.divider);
        if (value_ > 0.0) {
            int fillW = static_cast<int>(SDL_lround(static_cast<double>(bounds.w) * value_));
            if (fillW > 0) {
                fillW         = std::max(fillW, std::min(bounds.w, bounds.h));
                SDL_Rect fill = {bounds.x, bounds.y, fillW, bounds.h};
                velo::fillRoundedRect(ctx.renderer, fill, radius, ctx.theme.accentNormal);
            }
        }
    }

protected:
    SDL_Point measureContent(const velo::LayoutContext& ctx, SDL_Point) override {
        return {velo::scaled(180, ctx.scale), velo::scaled(6, ctx.scale)};
    }

private:
    double value_ = 0.0;
};

inline void registerCustomWidgets() {
    static bool registered = false;
    if (registered) return;
    registered = true;
    velo::UIFactory::registerElement(
        "ProgressBar", [] { return std::make_unique<ProgressBar>(); }, velo::ElementContent::None);
}

} // namespace unison
