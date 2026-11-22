/*****************************************************************************
 * Copyright (c) 2014-2026 OpenRCT2 developers
 *
 * For a complete list of all authors, please refer to contributors.md
 * Interested in contributing? Visit https://github.com/OpenRCT2/OpenRCT2
 *
 * OpenRCT2 is licensed under the GNU General Public License version 3.
 *****************************************************************************/

// Touch: a big track-building control bar docked above the bottom status bar. Every button mirrors a
// widget of the stock ride construction window (same enabled/pressed state) and forwards clicks to it.

#include <algorithm>
#include <openrct2-ui/interface/Widget.h>
#include <openrct2-ui/interface/Window.h>
#include <openrct2-ui/windows/Windows.h>
#include <openrct2/Context.h>
#include <openrct2/GameState.h>
#include <openrct2/OpenRCT2.h>
#include <openrct2/config/Config.h>
#include <openrct2/core/EnumUtils.hpp>
#include <openrct2/drawing/Drawing.Sprite.h>
#include <openrct2/drawing/Drawing.h>
#include <openrct2/drawing/G1Element.h>
#include <openrct2/drawing/PaletteIndex.h>
#include <openrct2/drawing/Rectangle.h>
#include <openrct2/drawing/RenderTarget.h>
#include <openrct2/drawing/Text.h>
#include <openrct2/interface/ColourWithFlags.h>
#include <openrct2/localisation/Formatter.h>
#include <openrct2/localisation/StringIds.h>
#include <openrct2/ride/RideConstruction.h>
#include <openrct2/ui/WindowManager.h>
#include <vector>

namespace OpenRCT2::Ui::Windows
{
    static constexpr int32_t kTrackBarMaxButtons = 32;
    static constexpr int32_t kTrackBarHeight = 60;
    static constexpr int32_t kTrackBarPad = 3;
    static constexpr int32_t kTrackBarGroupGap = 8;
    static constexpr int32_t kTrackBarMinUnit = 34;
    static constexpr int32_t kTrackBarMaxUnit = 64;

    static constexpr auto _touchTrackBarWidgets = []() {
        std::array<Widget, kTrackBarMaxButtons + 1> w{};
        w[0] = makeWidget({ 0, 0 }, { 100, kTrackBarHeight }, WidgetType::frame, WindowColour::primary);
        for (int32_t i = 1; i <= kTrackBarMaxButtons; i++)
            w[i] = makeWidget({ 0, 0 }, { 10, 10 }, WidgetType::button, WindowColour::secondary);
        return w;
    }();

    // Draw a sprite at 2x, centred on 'centre'. Software: render 1x into a scratch buffer and pixel-double
    // it; other engines: draw through a magnifying render target.
    static void DrawSpriteDoubled(Drawing::RenderTarget& rt, ImageId image, ScreenCoordsXY centre)
    {
        const auto* g1 = GfxGetG1Element(image);
        if (g1 == nullptr)
            return;
        const int32_t w = g1->width;
        const int32_t h = g1->height;
        if (w <= 0 || h <= 0 || w > 160 || h > 160)
            return;
        const ScreenCoordsXY dstTL{ centre.x - w, centre.y - h };
        if (rt.bits != nullptr && rt.zoom_level == ZoomLevel{ 0 })
        {
            std::vector<Drawing::PaletteIndex> scratch(static_cast<size_t>(w) * h, Drawing::PaletteIndex::transparent);
            Drawing::RenderTarget src{};
            src.bits = scratch.data();
            src.width = w;
            src.height = h;
            src.pitch = 0;
            src.DrawingEngine = rt.DrawingEngine;
            GfxDrawSprite(src, image, ScreenCoordsXY{ -g1->xOffset, -g1->yOffset });
            const int32_t stride = rt.LineStride();
            for (int32_t y = 0; y < 2 * h; y++)
            {
                const int32_t dy = dstTL.y + y;
                if (dy < rt.y || dy >= rt.y + rt.height)
                    continue;
                const auto* srcRow = &scratch[static_cast<size_t>(y / 2) * w];
                auto* dstRow = rt.bits + static_cast<ptrdiff_t>(dy - rt.y) * stride;
                for (int32_t x = 0; x < 2 * w; x++)
                {
                    const int32_t dx = dstTL.x + x;
                    if (dx < rt.x || dx >= rt.x + rt.width)
                        continue;
                    const auto px = srcRow[x / 2];
                    if (px != Drawing::PaletteIndex::transparent)
                        dstRow[dx - rt.x] = px;
                }
            }
        }
        else
        {
            auto zoomedRt = rt;
            zoomedRt.zoom_level = ZoomLevel{ -1 };
            GfxDrawSprite(zoomedRt, image, ScreenCoordsXY{ dstTL.x / 2 - g1->xOffset, dstTL.y / 2 - g1->yOffset });
        }
    }

    static WindowBase* TouchTrackBarStockWindow()
    {
        auto* w = GetWindowManager()->FindByClass(WindowClass::rideConstruction);
        if (w == nullptr)
            return nullptr;
        switch (_rideConstructionState)
        {
            case RideConstructionState::front:
            case RideConstructionState::back:
            case RideConstructionState::selected:
                return w;
            default:
                return nullptr; // first-piece / entrance-exit placement and maze building keep the stock UI
        }
    }

    class TouchTrackBarWindow final : public Window
    {
        std::array<WidgetIndex, kTrackBarMaxButtons + 1> _map{};

    public:
        void onOpen() override
        {
            setWidgets(_touchTrackBarWidgets);
            colours[0] = ColourWithFlags{ Drawing::Colour::grey }.withFlag(ColourFlag::translucent, true);
            colours[1] = ColourWithFlags{ Drawing::Colour::grey };
            colours[2] = ColourWithFlags{ Drawing::Colour::brightGreen };
            colours[3] = ColourWithFlags{ Drawing::Colour::brightRed };
            _map.fill(kWidgetIndexNull);
        }

        // Lay the bar out from the stock window's currently visible widgets; returns the bar's screen rect.
        void Layout(WindowBase& stock)
        {
            const int32_t screenW = ContextGetWidth();
            const int32_t screenH = ContextGetHeight();
            int32_t bottom = screenH;
            if (auto* status = GetWindowManager()->FindByClass(WindowClass::gameStatusBar); status != nullptr)
                bottom = std::min(bottom, static_cast<int32_t>(status->windowPos.y));

            const auto construct = RideConstructionTouchWidgetConstruct();
            // Collect visible entries (and gaps between groups).
            std::vector<WidgetIndex> entries;
            for (auto idx : RideConstructionTouchBarWidgets())
            {
                if (idx == kWidgetIndexNull)
                {
                    if (!entries.empty() && entries.back() != kWidgetIndexNull)
                        entries.push_back(kWidgetIndexNull);
                    continue;
                }
                if (idx >= static_cast<WidgetIndex>(stock.widgets.size()))
                    continue;
                const auto& sw = stock.widgets[idx];
                if (sw.type == WidgetType::empty || !sw.isVisible())
                    continue;
                if (static_cast<int32_t>(std::count_if(entries.begin(), entries.end(), [](auto e) { return e != kWidgetIndexNull; }))
                    >= kTrackBarMaxButtons)
                    break;
                entries.push_back(idx);
            }
            while (!entries.empty() && entries.back() == kWidgetIndexNull)
                entries.pop_back();

            int32_t units = 0;
            int32_t gaps = 0;
            for (auto e : entries)
            {
                if (e == kWidgetIndexNull)
                    gaps++;
                else
                    units += (e == construct) ? 2 : 1;
            }
            if (units == 0)
                units = 1;
            const int32_t avail = screenW - 2 * kTrackBarPad - gaps * kTrackBarGroupGap - 8;
            const int32_t unit = std::clamp(avail / units, kTrackBarMinUnit, kTrackBarMaxUnit);
            const int32_t barW = std::min(screenW, 2 * kTrackBarPad + gaps * kTrackBarGroupGap + units * unit);
            const ScreenCoordsXY pos{ std::max(0, (screenW - barW) / 2), std::max(0, bottom - kTrackBarHeight) };

            if (windowPos != pos || width != barW || height != kTrackBarHeight)
            {
                invalidate();
                windowPos = pos;
                width = barW;
                height = kTrackBarHeight;
                minWidth = maxWidth = width;
                minHeight = maxHeight = height;
                invalidate();
            }
            widgets[0].left = 0;
            widgets[0].top = 0;
            widgets[0].right = width - 1;
            widgets[0].bottom = height - 1;

            _map.fill(kWidgetIndexNull);
            int32_t x = kTrackBarPad;
            int32_t b = 1;
            for (auto e : entries)
            {
                if (e == kWidgetIndexNull)
                {
                    x += kTrackBarGroupGap;
                    continue;
                }
                const int32_t bw = (e == construct ? 2 : 1) * unit;
                auto& widget = widgets[b];
                widget.type = WidgetType::button;
                widget.setVisible();
                widget.left = x;
                widget.right = x + bw - 2;
                widget.top = kTrackBarPad;
                widget.bottom = kTrackBarHeight - 1 - kTrackBarPad;
                widget.colour = static_cast<uint8_t>(EnumValue(
                    e == construct ? WindowColour::tertiary
                                   : (e == RideConstructionTouchWidgetClose() ? WindowColour::quaternary : WindowColour::secondary)));
                _map[b] = e;
                setWidgetDisabled(b, widgetIsDisabled(stock, e));
                setWidgetPressed(b, widgetIsPressed(stock, e));
                x += bw;
                b++;
            }
            for (; b <= kTrackBarMaxButtons; b++)
            {
                widgets[b].type = WidgetType::empty;
                widgets[b].setHidden();
                _map[b] = kWidgetIndexNull;
            }
        }

        void onMouseDown(WidgetIndex widgetIndex) override
        {
            auto* stock = TouchTrackBarStockWindow();
            if (stock == nullptr || widgetIndex <= 0 || widgetIndex > kTrackBarMaxButtons)
                return;
            const auto idx = _map[widgetIndex];
            if (idx == kWidgetIndexNull || widgetIsDisabled(*stock, idx))
                return;
            if (idx == RideConstructionTouchWidgetClose())
            {
                stock->onMouseUp(idx); // stock close
                return;
            }
            // Same handler the stock window runs for this button.
            stock->onMouseDown(idx);
            stock->invalidate();
            invalidate();
        }

        void onDropdown(WidgetIndex widgetIndex, int32_t selectedIndex) override
        {
            auto* stock = TouchTrackBarStockWindow();
            if (stock == nullptr || widgetIndex <= 0 || widgetIndex > kTrackBarMaxButtons)
                return;
            const auto idx = _map[widgetIndex];
            if (idx != kWidgetIndexNull)
                stock->onDropdown(idx, selectedIndex);
        }

        void onPrepareDraw() override
        {
            if (auto* stock = TouchTrackBarStockWindow(); stock != nullptr)
                Layout(*stock);
        }

        void onDraw(Drawing::RenderTarget& rt) override
        {
            drawWidgets(rt);
            auto* stock = TouchTrackBarStockWindow();
            if (stock == nullptr)
                return;
            const auto construct = RideConstructionTouchWidgetConstruct();
            const auto closeIdx = RideConstructionTouchWidgetClose();
            for (int32_t b = 1; b <= kTrackBarMaxButtons; b++)
            {
                const auto idx = _map[b];
                if (idx == kWidgetIndexNull)
                    continue;
                const auto& widget = widgets[b];
                const ScreenCoordsXY tl = windowPos + ScreenCoordsXY{ widget.left, widget.top };
                const ScreenCoordsXY br = windowPos + ScreenCoordsXY{ widget.right, widget.bottom };
                const ScreenCoordsXY centre{ (tl.x + br.x) / 2, (tl.y + br.y) / 2 };
                const bool pressed = isWidgetPressed(b);
                const ScreenCoordsXY press{ pressed ? 1 : 0, pressed ? 1 : 0 };
                TextPaint paint{ ColourWithFlags{ Drawing::Colour::white }.withFlag(ColourFlag::withOutline, true) };
                paint.alignment = TextAlignment::centre;
                paint.fontStyle = FontStyle::medium;

                if (idx == construct)
                {
                    drawText(rt, centre + press + ScreenCoordsXY{ 0, -14 }, STR_BUILD_THIS, paint);
                    if (_currentTrackPrice != kMoney64Undefined && !getGameState().park.flags.has(ParkFlag::noMoney))
                    {
                        auto ft = Formatter();
                        ft.Add<money64>(_currentTrackPrice);
                        drawText(rt, centre + press + ScreenCoordsXY{ 0, 2 }, STR_COST_LABEL, ft, paint);
                    }
                }
                else if (idx == closeIdx)
                {
                    drawText(rt, centre + press + ScreenCoordsXY{ 0, -6 }, "Close", paint);
                }
                else
                {
                    const auto& sw = stock->widgets[idx];
                    auto image = sw.image;
                    if (image.GetIndex() != kImageIndexUndefined)
                    {
                        if (sw.type == WidgetType::flatBtn || sw.type == WidgetType::imgBtn || sw.type == WidgetType::trnBtn)
                        {
                            const auto colour = stock->colours[sw.colour].colour;
                            if (image.IsBlended())
                                image = image.WithBlended(false);
                            else
                                image = image.WithPrimary(colour);
                        }
                        DrawSpriteDoubled(rt, image, centre + press);
                    }
                    else
                    {
                        // Text widgets (e.g. the special elements dropdown).
                        drawText(rt, centre + press + ScreenCoordsXY{ 0, -6 }, "Special", paint);
                    }
                }

                if (isWidgetDisabled(b))
                {
                    Drawing::Rectangle::filter(rt, { tl, br }, Drawing::FilterPaletteID::palette51);
                }
            }
        }
    };

    void TouchTrackBarSync()
    {
        auto* windowMgr = GetWindowManager();
        auto* existing = windowMgr->FindByClass(WindowClass::touchTrackBar);
        WindowBase* stock = (Config::Get().general.touchTrackBar && gLegacyScene != LegacyScene::titleSequence)
            ? TouchTrackBarStockWindow()
            : nullptr;
        if (stock == nullptr)
        {
            if (existing != nullptr)
                windowMgr->Close(*existing);
            return;
        }
        if (existing == nullptr)
        {
            existing = windowMgr->Create<TouchTrackBarWindow>(
                WindowClass::touchTrackBar, { 0, ContextGetHeight() - kTrackBarHeight - 40 }, { 200, kTrackBarHeight },
                { WindowFlag::stickToFront, WindowFlag::noTitleBar, WindowFlag::noSnapping, WindowFlag::noAutoClose });
            if (existing == nullptr)
                return;
        }
        auto* bar = static_cast<TouchTrackBarWindow*>(existing);
        bar->Layout(*stock);
        bar->invalidate();

        // Keep the stock window clear of the bar (it stays usable above it).
        const int32_t barTop = bar->windowPos.y;
        if (stock->windowPos.y + stock->height > barTop)
        {
            const int32_t newY = std::max(static_cast<int32_t>(TopToolbarHeight()) + 2, barTop - stock->height);
            if (newY != stock->windowPos.y)
                WindowSetPosition(*stock, { stock->windowPos.x, newY });
        }
    }
} // namespace OpenRCT2::Ui::Windows
