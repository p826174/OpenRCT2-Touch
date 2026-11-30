/*****************************************************************************
 * Copyright (c) 2014-2026 OpenRCT2 developers
 *
 * For a complete list of all authors, please refer to contributors.md
 * Interested in contributing? Visit https://github.com/OpenRCT2/OpenRCT2
 *
 * OpenRCT2 is licensed under the GNU General Public License version 3.
 *****************************************************************************/

// Floating window with large finger-sized buttons for actions that are awkward on a touchscreen.

#include <SDL.h>
#include <algorithm>
#include <string>
#include <openrct2-ui/UiContext.h>
#include <openrct2-ui/input/MouseInput.h>
#include <openrct2-ui/input/ShortcutIds.h>
#include <openrct2-ui/input/ShortcutManager.h>
#include <openrct2-ui/interface/Dropdown.h>
#include <openrct2-ui/interface/Theme.h>
#include <openrct2-ui/interface/Widget.h>
#include <openrct2-ui/interface/Window.h>
#include <openrct2-ui/windows/Windows.h>
#include <openrct2/Context.h>
#include <openrct2/Game.h>
#include <openrct2/GameState.h>
#include <openrct2/OpenRCT2.h>
#include <openrct2/SpriteIds.h>
#include <openrct2/actions/GameActionRunner.h>
#include <openrct2/actions/general/GameSetSpeedAction.h>
#include <openrct2/actions/ride/RideSetStatusAction.h>
#include <openrct2/config/Config.h>
#include <openrct2/core/EnumUtils.hpp>
#include <openrct2/interface/Window.h>
#include <openrct2/interface/WindowBase.h>
#include <openrct2/localisation/Formatter.h>
#include <openrct2/localisation/StringIds.h>
#include <openrct2/ride/Ride.h>
#include <openrct2/drawing/Drawing.h>
#include <openrct2/drawing/Drawing.Screen.h>
#include <openrct2/drawing/Drawing.Sprite.h>
#include <openrct2/drawing/G1Element.h>
#include <openrct2/drawing/ColourMap.h>
#include <openrct2/drawing/Rectangle.h>
#include <openrct2/drawing/Text.h>
#include <openrct2/interface/ColourWithFlags.h>
#include <openrct2/ui/WindowManager.h>

namespace OpenRCT2::Ui::Windows
{
    static constexpr int32_t kButtonSize = 48;
    static constexpr int32_t kGap = 2;
    // Use the enlarged title height so resizeFrame() does not have to grow the caption
    // and squash widget index 2 (it treats that slot as the close button).
    static constexpr int32_t kCaptionHeight = kTitleHeightLarge;
    static constexpr ScreenSize kWindowSize = { kGap + 3 * (kButtonSize + kGap), kCaptionHeight + kGap + 4 * (kButtonSize + kGap) };

    enum TouchToolbarWidgetIdx : WidgetIndex
    {
        WIDX_BACKGROUND,
        WIDX_CAPTION,
        WIDX_CLOSE, // empty placeholder: resizeFrame() treats index 2 as the close box
        WIDX_CONFIRM,
        WIDX_DISCARD,
        WIDX_RIDE_FLAG,
        WIDX_BUILD_RIDE,
        WIDX_SCENERY,
        WIDX_PATH,
        WIDX_ROTATE_VIEW,
        WIDX_CANCEL,
        WIDX_RIGHT_CLICK,
        WIDX_PAUSE,
        WIDX_SPEED,
        WIDX_CLOSE_ALL,
        WIDX_MINIMIZE,
    };

    static constexpr ScreenCoordsXY ButtonPos(int32_t col, int32_t row)
    {
        return { kGap + col * (kButtonSize + kGap), kCaptionHeight + kGap + row * (kButtonSize + kGap) };
    }

    static constexpr auto _touchToolbarWidgets = makeWidgets(
        makeWidget({ 0, 0 }, kWindowSize, WidgetType::frame, WindowColour::primary),
        makeWidget({ 0, 0 }, { kWindowSize.width, kCaptionHeight }, WidgetType::caption, WindowColour::primary),
        makeWidget({ 0, 0 }, { 0, 0 }, WidgetType::empty, WindowColour::primary),
        makeWidget(ButtonPos(0, 0), { kButtonSize, kButtonSize }, WidgetType::button, WindowColour::secondary), // confirm
        makeWidget(ButtonPos(1, 0), { kButtonSize, kButtonSize }, WidgetType::button, WindowColour::secondary), // discard
        makeWidget(ButtonPos(2, 0), { kButtonSize, kButtonSize }, WidgetType::button, WindowColour::secondary), // ride flag
        makeWidget(ButtonPos(0, 1), { kButtonSize, kButtonSize }, WidgetType::button, WindowColour::secondary), // rides
        makeWidget(ButtonPos(1, 1), { kButtonSize, kButtonSize }, WidgetType::button, WindowColour::secondary), // scenery
        makeWidget(ButtonPos(2, 1), { kButtonSize, kButtonSize }, WidgetType::button, WindowColour::secondary), // path
        makeWidget(ButtonPos(0, 2), { kButtonSize, kButtonSize }, WidgetType::button, WindowColour::secondary), // view
        makeWidget(ButtonPos(1, 2), { kButtonSize, kButtonSize }, WidgetType::button, WindowColour::secondary), // cancel
        makeWidget(ButtonPos(2, 2), { kButtonSize, kButtonSize }, WidgetType::button, WindowColour::secondary), // r-click
        makeWidget(ButtonPos(0, 3), { kButtonSize, kButtonSize }, WidgetType::button, WindowColour::secondary), // pause
        makeWidget(ButtonPos(1, 3), { kButtonSize, kButtonSize }, WidgetType::button, WindowColour::secondary), // speed
        makeWidget(ButtonPos(2, 3), { kButtonSize, kButtonSize }, WidgetType::button, WindowColour::secondary), // close all
        makeWidget({ 0, 0 }, { kCaptionHeight - 2, kCaptionHeight - 2 }, WidgetType::button, WindowColour::secondary)); // minimize

    static void RunShortcut(std::string_view id)
    {
        auto* shortcut = GetShortcutManager().getShortcut(id);
        if (shortcut != nullptr && shortcut->action)
            shortcut->action();
    }

    // Last ride the player opened, focused, or was constructing. Kept after those windows close.
    static RideId _touchToolbarRideId = RideId::GetNull();
    static bool _touchToolbarMinimized = false;

    static Ride* TouchToolbarCurrentRide()
    {
        auto* windowMgr = GetWindowManager();
        if (auto* construction = windowMgr->FindByClass(WindowClass::rideConstruction);
            construction != nullptr && !construction->flags.has(WindowFlag::dead))
        {
            _touchToolbarRideId = construction->rideId;
        }
        else
        {
            for (auto it = gWindowList.rbegin(); it != gWindowList.rend(); ++it)
            {
                auto& w = *it;
                if (w->flags.has(WindowFlag::dead))
                    continue;
                if (w->classification == WindowClass::ride)
                {
                    _touchToolbarRideId = w->rideId;
                    break;
                }
            }
        }

        auto* ride = GetRide(_touchToolbarRideId);
        if (ride == nullptr)
            _touchToolbarRideId = RideId::GetNull();
        return ride;
    }

    static RideStatus TouchToolbarNextRideStatus(const Ride& ride)
    {
        switch (ride.status)
        {
            default:
            case RideStatus::closed:
                if (ride.flags.hasAny(RideFlag::crashed, RideFlag::hasStalledVehicle))
                    return RideStatus::closed;
                if (ride.supportsStatus(RideStatus::testing) && !ride.flags.has(RideFlag::tested))
                    return RideStatus::testing;
                return RideStatus::open;
            case RideStatus::simulating:
                return RideStatus::testing;
            case RideStatus::testing:
                return ride.flags.has(RideFlag::tested) ? RideStatus::open : RideStatus::closed;
            case RideStatus::open:
                return RideStatus::closed;
        }
    }

    static ImageIndex TouchToolbarFlagSprite(RideStatus status)
    {
        switch (status)
        {
            case RideStatus::open:
                return SPR_OPEN;
            case RideStatus::testing:
                return SPR_TESTING;
            case RideStatus::simulating:
                return SPR_G2_SIMULATE;
            case RideStatus::closed:
            default:
                return SPR_CLOSED;
        }
    }

    static const char* TouchToolbarFlagLabel(RideStatus status)
    {
        switch (status)
        {
            case RideStatus::open:
                return "Open";
            case RideStatus::testing:
                return "Test";
            case RideStatus::simulating:
                return "Sim";
            case RideStatus::closed:
            default:
                return "Closed";
        }
    }

    class TouchToolbarWindow final : public Window
    {
        void onOpen() override
        {
            setWidgets(_touchToolbarWidgets);
            widgets[WIDX_CAPTION].setString("Toolbar");
            for (uint8_t i = 0; i < 4; i++)
                colours[i] = ThemeGetColour(WindowClass::topToolbar, i);
            initScrollWidgets();
        }

        void onUpdate() override
        {
            invalidate();
        }

        void onMouseUp(WidgetIndex widgetIndex) override
        {
            switch (widgetIndex)
            {
                case WIDX_CONFIRM:
                    InputTouchGhostConfirm();
                    break;
                case WIDX_DISCARD:
                    InputTouchGhostDiscard();
                    break;
                case WIDX_BUILD_RIDE:
                    RunShortcut(ShortcutId::kInterfaceOpenNewRide);
                    break;
                case WIDX_SCENERY:
                    RunShortcut(ShortcutId::kInterfaceOpenScenery);
                    break;
                case WIDX_PATH:
                    RunShortcut(ShortcutId::kInterfaceOpenFootpaths);
                    break;
                case WIDX_ROTATE_VIEW:
                    RunShortcut(ShortcutId::kViewGeneralRotateClockwise);
                    break;
                case WIDX_CANCEL:
                    gTouchRightClickMode = false;
                    RunShortcut(ShortcutId::kInterfaceCancelConstruction);
                    break;
                case WIDX_RIGHT_CLICK:
                    gTouchRightClickMode = !gTouchRightClickMode;
                    break;
                case WIDX_PAUSE:
                    RunShortcut(ShortcutId::kInterfacePause);
                    break;
                case WIDX_SPEED:
                    if (gGameSpeed >= 4)
                    {
                        auto setSpeedAction = GameActions::GameSetSpeedAction(1);
                        GameActions::Execute(&setSpeedAction, getGameState());
                    }
                    else
                    {
                        RunShortcut(ShortcutId::kInterfaceIncreaseSpeed);
                    }
                    break;
                case WIDX_CLOSE_ALL:
                    RunShortcut(ShortcutId::kInterfaceCloseAll);
                    break;
                case WIDX_MINIMIZE:
                    TouchToolbarMinimize();
                    return;
            }
            invalidate();
        }

        void onMouseDown(WidgetIndex widgetIndex) override
        {
            if (widgetIndex != WIDX_RIDE_FLAG)
                return;

            auto* ride = TouchToolbarCurrentRide();
            if (ride == nullptr)
                return;

            int32_t numItems = 0;
            int32_t checkedIndex = -1;
            int32_t defaultIndex = -1;
            const auto current = ride->status;
            const auto next = TouchToolbarNextRideStatus(*ride);
            const RideStatus statuses[] = { RideStatus::closed, RideStatus::testing, RideStatus::open };
            const StringId labels[] = { STR_CLOSE_RIDE, STR_TEST_RIDE, STR_OPEN_RIDE };
            for (size_t i = 0; i < std::size(statuses); i++)
            {
                if (!ride->supportsStatus(statuses[i]))
                    continue;
                gDropdown.items[numItems] = Dropdown::MenuLabel(labels[i]);
                gDropdown.items[numItems].value = EnumValue(statuses[i]);
                if (current == statuses[i])
                    checkedIndex = numItems;
                if (next == statuses[i])
                    defaultIndex = numItems;
                numItems++;
            }
            if (numItems == 0)
                return;

            const auto& widget = widgets[widgetIndex];
            WindowDropdownShowText(
                { windowPos.x + widget.left, windowPos.y + widget.top }, widget.height(), colours[1],
                { Dropdown::Flag::autoClose }, static_cast<size_t>(numItems));
            if (checkedIndex != -1)
                gDropdown.items[checkedIndex].setChecked(true);
            gDropdown.defaultIndex = defaultIndex;
        }

        void onDropdown(WidgetIndex widgetIndex, int32_t dropdownIndex) override
        {
            if (widgetIndex != WIDX_RIDE_FLAG)
                return;
            auto* ride = TouchToolbarCurrentRide();
            if (ride == nullptr)
                return;
            if (dropdownIndex < 0)
                dropdownIndex = gDropdown.highlightedIndex;
            if (dropdownIndex < 0 || dropdownIndex >= static_cast<int32_t>(std::size(gDropdown.items)))
                return;

            const auto status = static_cast<RideStatus>(gDropdown.items[dropdownIndex].value);
            auto gameAction = GameActions::RideSetStatusAction(ride->id, status);
            GameActions::Execute(&gameAction, getGameState());
        }

        void onMoved(const ScreenCoordsXY&) override
        {
            Config::Get().general.touchToolbarX = windowPos.x;
            Config::Get().general.touchToolbarY = windowPos.y;
            Config::Save();
        }

        void onPrepareDraw() override
        {
            const int32_t minSize = kCaptionHeight - 2;
            widgets[WIDX_MINIMIZE].left = static_cast<int16_t>(width - minSize - 2);
            widgets[WIDX_MINIMIZE].right = static_cast<int16_t>(width - 3);
            widgets[WIDX_MINIMIZE].top = 1;
            widgets[WIDX_MINIMIZE].bottom = static_cast<int16_t>(minSize);
            widgets[WIDX_CAPTION].right = static_cast<int16_t>(widgets[WIDX_MINIMIZE].left - 1);

            setWidgetPressed(WIDX_RIGHT_CLICK, gTouchRightClickMode);
            setWidgetPressed(WIDX_PAUSE, GameIsPaused());
            const bool ghostParked = InputTouchGhostParkedPos().has_value();
            setWidgetDisabled(WIDX_CONFIRM, !ghostParked);
            setWidgetDisabled(WIDX_DISCARD, !ghostParked);
            setWidgetDisabled(WIDX_RIDE_FLAG, TouchToolbarCurrentRide() == nullptr);
        }

        void DrawIcon(Drawing::RenderTarget& rt, WidgetIndex idx, ImageIndex sprite, const char* label)
        {
            const auto& widget = widgets[idx];
            const ScreenCoordsXY topLeft = windowPos + ScreenCoordsXY{ widget.left, widget.top };
            const int32_t centreX = topLeft.x + widget.width() / 2;
            if (sprite != kImageIndexUndefined)
            {
                const auto* g1 = GfxGetG1Element(ImageId(sprite));
                if (g1 != nullptr)
                {
                    const ScreenCoordsXY spritePos = { centreX - g1->width / 2 - g1->xOffset,
                                                       topLeft.y + 4 + (30 - g1->height) / 2 - g1->yOffset };
                    GfxDrawSprite(rt, ImageId(sprite), spritePos);
                }
            }
            // Keep the label visible even when the button is disabled (greyed, not missing).
            const bool disabled = widgetIsDisabled(*this, idx);
            auto textColour = disabled ? Drawing::Colour::black : Drawing::Colour::white;
            TextPaint paint{ ColourWithFlags{ textColour }.withFlag(ColourFlag::withOutline, true) };
            paint.alignment = TextAlignment::centre;
            paint.fontStyle = sprite != kImageIndexUndefined ? FontStyle::small : FontStyle::medium;
            const int32_t textY = sprite != kImageIndexUndefined ? topLeft.y + widget.height() - 12
                                                                 : topLeft.y + widget.height() / 2 - 6;
            drawText(rt, { centreX, textY }, label, paint);
        }

        void onDraw(Drawing::RenderTarget& rt) override
        {
            drawWidgets(rt);
            DrawIcon(rt, WIDX_CONFIRM, kImageIndexUndefined, "Confirm");
            DrawIcon(rt, WIDX_DISCARD, kImageIndexUndefined, "Discard");
            DrawIcon(rt, WIDX_BUILD_RIDE, SPR_TOOLBAR_CONSTRUCT_RIDE, "Rides");
            DrawIcon(rt, WIDX_SCENERY, SPR_TOOLBAR_SCENERY, "Scenery");
            DrawIcon(rt, WIDX_PATH, SPR_TOOLBAR_FOOTPATH, "Path");
            DrawIcon(rt, WIDX_ROTATE_VIEW, SPR_TOOLBAR_ROTATE, "View");
            DrawIcon(rt, WIDX_CANCEL, kImageIndexUndefined, "Cancel");
            DrawIcon(rt, WIDX_RIGHT_CLICK, kImageIndexUndefined, gTouchRightClickMode ? "R-click ON" : "R-click");
            DrawIcon(rt, WIDX_PAUSE, SPR_TOOLBAR_PAUSE, GameIsPaused() ? "Paused" : "Pause");
            char speedLabel[16];
            const int32_t speed = gGameSpeed == 8 ? 5 : gGameSpeed;
            snprintf(speedLabel, sizeof(speedLabel), "Speed %d", speed);
            DrawIcon(rt, WIDX_SPEED, SPR_G2_FASTFORWARD, speedLabel);
            DrawIcon(rt, WIDX_CLOSE_ALL, kImageIndexUndefined, "Close all");
            DrawIcon(rt, WIDX_MINIMIZE, kImageIndexUndefined, "_");
            if (auto* ride = TouchToolbarCurrentRide(); ride != nullptr)
                DrawIcon(rt, WIDX_RIDE_FLAG, TouchToolbarFlagSprite(ride->status), TouchToolbarFlagLabel(ride->status));
            else
                DrawIcon(rt, WIDX_RIDE_FLAG, SPR_CLOSED, "No ride");
        }
    };

    // Borderless confirm bubble that floats just above a parked touch ghost.
    // Paths: OK / Up / Down / X.  Other tools: OK / Rotate / Up / Down / X.
    static constexpr int32_t kConfirmButton = 40;
    static constexpr int32_t kConfirmMaxButtons = 5;

    static bool ConfirmShowsRotate()
    {
        return gCurrentToolWidget.windowClassification != WindowClass::footpath;
    }

    static int32_t ConfirmButtonCount()
    {
        return ConfirmShowsRotate() ? 5 : 4;
    }

    static ScreenSize ConfirmWindowSize()
    {
        const int32_t n = ConfirmButtonCount();
        return { n * kConfirmButton + (n + 1) * kGap, kConfirmButton + 2 * kGap };
    }

    enum TouchGhostConfirmWidgetIdx : WidgetIndex
    {
        WIDX_GC_BACKGROUND,
        WIDX_GC_CONFIRM,
        WIDX_GC_ROTATE,
        WIDX_GC_UP,
        WIDX_GC_DOWN,
        WIDX_GC_DISCARD,
    };

    static constexpr ScreenSize kConfirmWindowSizeMax
        = { kConfirmMaxButtons * kConfirmButton + (kConfirmMaxButtons + 1) * kGap, kConfirmButton + 2 * kGap };

    static constexpr auto _touchGhostConfirmWidgets = makeWidgets(
        makeWidget({ 0, 0 }, kConfirmWindowSizeMax, WidgetType::frame, WindowColour::primary),
        makeWidget({ kGap, kGap }, { kConfirmButton, kConfirmButton }, WidgetType::button, WindowColour::secondary),
        makeWidget({ 2 * kGap + kConfirmButton, kGap }, { kConfirmButton, kConfirmButton }, WidgetType::button,
                   WindowColour::tertiary),
        makeWidget({ 3 * kGap + 2 * kConfirmButton, kGap }, { kConfirmButton, kConfirmButton }, WidgetType::button,
                   WindowColour::tertiary),
        makeWidget({ 4 * kGap + 3 * kConfirmButton, kGap }, { kConfirmButton, kConfirmButton }, WidgetType::button,
                   WindowColour::tertiary),
        makeWidget({ 5 * kGap + 4 * kConfirmButton, kGap }, { kConfirmButton, kConfirmButton }, WidgetType::button,
                   WindowColour::quaternary));

    class TouchGhostConfirmWindow final : public Window
    {
        void onOpen() override
        {
            setWidgets(_touchGhostConfirmWidgets);
            colours[0] = ColourWithFlags{ Drawing::Colour::grey };
            colours[1] = ColourWithFlags{ Drawing::Colour::brightGreen };
            colours[2] = ColourWithFlags{ Drawing::Colour::yellow };
            colours[3] = ColourWithFlags{ Drawing::Colour::brightRed };
        }

        void LayoutButtons()
        {
            const bool showRotate = ConfirmShowsRotate();
            setWidgetDisabled(WIDX_GC_ROTATE, !showRotate);
            widgets[WIDX_GC_ROTATE].setVisible(showRotate);
            if (!showRotate)
            {
                // Keep the hidden Rotate widget off the button row so it cannot steal a tap.
                widgets[WIDX_GC_ROTATE].left = 0;
                widgets[WIDX_GC_ROTATE].right = 0;
                widgets[WIDX_GC_ROTATE].top = 0;
                widgets[WIDX_GC_ROTATE].bottom = 0;
            }

            const WidgetIndex orderWithRotate[] = { WIDX_GC_CONFIRM, WIDX_GC_ROTATE, WIDX_GC_UP, WIDX_GC_DOWN, WIDX_GC_DISCARD };
            const WidgetIndex orderPath[] = { WIDX_GC_CONFIRM, WIDX_GC_UP, WIDX_GC_DOWN, WIDX_GC_DISCARD };
            const WidgetIndex* order = showRotate ? orderWithRotate : orderPath;
            const int32_t n = showRotate ? 5 : 4;
            int32_t x = kGap;
            for (int32_t i = 0; i < n; i++)
            {
                auto& w = widgets[order[i]];
                w.left = static_cast<int16_t>(x);
                w.right = static_cast<int16_t>(x + kConfirmButton - 1);
                w.top = kGap;
                w.bottom = static_cast<int16_t>(kGap + kConfirmButton - 1);
                x += kConfirmButton + kGap;
            }

            const auto size = ConfirmWindowSize();
            widgets[WIDX_GC_BACKGROUND].right = size.width - 1;
            widgets[WIDX_GC_BACKGROUND].bottom = size.height - 1;
            if (width != size.width || height != size.height)
            {
                width = size.width;
                height = size.height;
                minWidth = maxWidth = width;
                minHeight = maxHeight = height;
            }
        }

        void onPrepareDraw() override
        {
            LayoutButtons();
        }

        void onMouseUp(WidgetIndex widgetIndex) override
        {
            switch (widgetIndex)
            {
                case WIDX_GC_CONFIRM:
                    InputTouchGhostConfirm();
                    break;
                case WIDX_GC_ROTATE:
                    // Rotate the parked ghost in place; the bubble stays open.
                    RunShortcut(ShortcutId::kInterfaceRotateConstruction);
                    break;
                case WIDX_GC_UP:
                    InputTouchGhostNudgeHeight(1);
                    break;
                case WIDX_GC_DOWN:
                    InputTouchGhostNudgeHeight(-1);
                    break;
                case WIDX_GC_DISCARD:
                    InputTouchGhostDiscard();
                    break;
            }
        }

        void DrawLabel(Drawing::RenderTarget& rt, WidgetIndex idx, ImageIndex sprite, const char* label)
        {
            const auto& widget = widgets[idx];
            const ScreenCoordsXY topLeft = windowPos + ScreenCoordsXY{ widget.left, widget.top };
            const int32_t centreX = topLeft.x + widget.width() / 2;
            if (sprite != kImageIndexUndefined)
            {
                const auto* g1 = GfxGetG1Element(ImageId(sprite));
                if (g1 != nullptr)
                {
                    const int32_t iconArea = widget.height() - 12;
                    const ScreenCoordsXY spritePos = { centreX - g1->width / 2 - g1->xOffset,
                                                       topLeft.y + std::max(0, (iconArea - g1->height) / 2) - g1->yOffset };
                    GfxDrawSprite(rt, ImageId(sprite), spritePos);
                }
            }
            TextPaint paint{ ColourWithFlags{ Drawing::Colour::white }.withFlag(ColourFlag::withOutline, true) };
            paint.alignment = TextAlignment::centre;
            paint.fontStyle = sprite != kImageIndexUndefined ? FontStyle::small : FontStyle::medium;
            const int32_t textY = sprite != kImageIndexUndefined ? topLeft.y + widget.height() - 12
                                                                 : topLeft.y + widget.height() / 2 - 6;
            drawText(rt, { centreX, textY }, label, paint);
        }

        void onDraw(Drawing::RenderTarget& rt) override
        {
            drawWidgets(rt);
            DrawLabel(rt, WIDX_GC_CONFIRM, kImageIndexUndefined, "OK");
            if (widgets[WIDX_GC_ROTATE].isVisible())
                DrawLabel(rt, WIDX_GC_ROTATE, SPR_ROTATE_ARROW, "Rotate");
            DrawLabel(rt, WIDX_GC_UP, SPR_G2_ARROW_UP, "Up");
            DrawLabel(rt, WIDX_GC_DOWN, SPR_G2_ARROW_DOWN, "Down");
            DrawLabel(rt, WIDX_GC_DISCARD, kImageIndexUndefined, "X");
        }
    };

    void TouchGhostConfirmSync(const std::optional<ScreenCoordsXY>& ghostPos)
    {
        auto* windowMgr = GetWindowManager();
        auto* existing = windowMgr->FindByClass(WindowClass::touchGhostConfirm);
        if (!ghostPos.has_value())
        {
            if (existing != nullptr)
                windowMgr->Close(*existing);
            return;
        }

        const auto size = ConfirmWindowSize();
        // Centred above the ghost, far enough up that it never covers the spot that will be clicked.
        const int32_t screenWidth = ContextGetWidth();
        const int32_t screenHeight = ContextGetHeight();
        ScreenCoordsXY pos = { ghostPos->x - size.width / 2, ghostPos->y - size.height - 56 };
        if (pos.y < TopToolbarHeight() + 1)
            pos.y = ghostPos->y + 40; // no room above: go below instead
        pos.x = std::clamp(pos.x, 0, std::max(0, screenWidth - size.width));
        pos.y = std::clamp(pos.y, 0, std::max(0, screenHeight - size.height));

        if (existing == nullptr)
        {
            windowMgr->Create<TouchGhostConfirmWindow>(
                WindowClass::touchGhostConfirm, pos, size,
                { WindowFlag::stickToFront, WindowFlag::noTitleBar, WindowFlag::noSnapping, WindowFlag::noAutoClose });
        }
        else
        {
            if (existing->width != size.width || existing->height != size.height)
            {
                existing->width = size.width;
                existing->height = size.height;
                existing->minWidth = existing->maxWidth = size.width;
                existing->minHeight = existing->maxHeight = size.height;
                existing->invalidate();
            }
            if (existing->windowPos != pos)
                WindowSetPosition(*existing, pos);
            windowMgr->BringToFront(*existing);
        }
    }

    static bool TouchIsOverlayWindow(WindowClass cls)
    {
        switch (cls)
        {
            case WindowClass::dropdown:
            case WindowClass::tooltip:
            case WindowClass::mapTooltip:
            case WindowClass::error:
            case WindowClass::textinput:
            case WindowClass::progressWindow:
            case WindowClass::touchGhostConfirm:
                return true;
            default:
                return false;
        }
    }

    void TouchToolbarRaise()
    {
        TouchHookGuard hook;
        if (!hook.entered)
            return;

        auto* windowMgr = GetWindowManager();
        auto* raise = windowMgr->FindByClass(WindowClass::touchToolbar);
        if (raise == nullptr)
            raise = windowMgr->FindByClass(WindowClass::touchToolbarTab);
        if (raise == nullptr || raise->flags.has(WindowFlag::dead))
            return;

        auto itSrc = WindowGetIterator(raise);
        if (itSrc == gWindowList.end())
            return;

        auto itDest = gWindowList.end();
        for (auto it = gWindowList.begin(); it != gWindowList.end(); ++it)
        {
            if ((*it)->flags.has(WindowFlag::dead))
                continue;
            if (TouchIsOverlayWindow((*it)->classification))
            {
                itDest = it;
                break;
            }
        }
        if (itSrc == itDest || std::next(itSrc) == itDest)
            return;

        auto ptr = std::move(*itSrc);
        gWindowList.erase(itSrc);

        itDest = gWindowList.end();
        for (auto it = gWindowList.begin(); it != gWindowList.end(); ++it)
        {
            if ((*it)->flags.has(WindowFlag::dead))
                continue;
            if (TouchIsOverlayWindow((*it)->classification))
            {
                itDest = it;
                break;
            }
        }
        gWindowList.insert(itDest, std::move(ptr));
        raise->invalidate();
    }

    static constexpr ScreenSize kTabSize = { 40, 88 };

    class TouchToolbarTabWindow final : public Window
    {
        void onOpen() override
        {
            static const auto tabWidgets = makeWidgets(
                makeWidget({ 0, 0 }, kTabSize, WidgetType::frame, WindowColour::primary),
                makeWidget({ 2, 2 }, { kTabSize.width - 4, kTabSize.height - 4 }, WidgetType::button, WindowColour::secondary));
            setWidgets(tabWidgets);
            for (uint8_t i = 0; i < 4; i++)
                colours[i] = ThemeGetColour(WindowClass::topToolbar, i);
            initScrollWidgets();
        }

        void onMouseUp(WidgetIndex) override
        {
            TouchToolbarRestore();
        }

        void onDraw(Drawing::RenderTarget& rt) override
        {
            drawWidgets(rt);
            const auto& widget = widgets[1];
            const ScreenCoordsXY topLeft = windowPos + ScreenCoordsXY{ widget.left, widget.top };
            TextPaint paint{ ColourWithFlags{ Drawing::Colour::white }.withFlag(ColourFlag::withOutline, true) };
            paint.alignment = TextAlignment::centre;
            paint.fontStyle = FontStyle::medium;
            drawText(
                rt, { topLeft.x + widget.width() / 2, topLeft.y + widget.height() / 2 - 6 }, "Touch", paint);
        }
    };

    // onDraw is filled properly after we know the text helper used in this file.

    WindowBase* TouchToolbarTabOpen()
    {
        if (gLegacyScene == LegacyScene::titleSequence)
            return nullptr;

        auto* windowMgr = GetWindowManager();
        if (auto* existing = windowMgr->FindByClass(WindowClass::touchToolbarTab);
            existing != nullptr && !existing->flags.has(WindowFlag::dead))
        {
            return existing;
        }

        const int32_t screenWidth = ContextGetWidth();
        const int32_t screenHeight = ContextGetHeight();
        int32_t y = Config::Get().general.touchToolbarY;
        if (y < 0)
            y = 60;
        y = std::clamp(y, static_cast<int32_t>(TopToolbarHeight()) + 1, std::max(0, screenHeight - kTabSize.height - 4));
        const int32_t x = std::max(0, screenWidth - kTabSize.width);

        return windowMgr->Create<TouchToolbarTabWindow>(
            WindowClass::touchToolbarTab, ScreenCoordsXY(x, y), kTabSize,
            { WindowFlag::stickToFront, WindowFlag::noTitleBar, WindowFlag::noSnapping, WindowFlag::noAutoClose });
    }

    void TouchToolbarMinimize()
    {
        _touchToolbarMinimized = true;
        auto* windowMgr = GetWindowManager();
        if (auto* toolbar = windowMgr->FindByClass(WindowClass::touchToolbar);
            toolbar != nullptr && !toolbar->flags.has(WindowFlag::dead))
        {
            windowMgr->Close(*toolbar);
        }
        TouchToolbarTabOpen();
        Formatter ft;
        ft.Add<const char*>("The touch toolbar is hidden. Tap the tab on the edge of the screen to show it again.");
        ContextShowError(STR_STRING, kStringIdNone, ft, true);
    }

    void TouchToolbarRestore()
    {
        _touchToolbarMinimized = false;
        auto* windowMgr = GetWindowManager();
        if (auto* tab = windowMgr->FindByClass(WindowClass::touchToolbarTab);
            tab != nullptr && !tab->flags.has(WindowFlag::dead))
        {
            windowMgr->Close(*tab);
        }
        TouchToolbarOpen();
    }

    static WindowBase* TouchToolbarOpenInner()
    {
        if (gLegacyScene == LegacyScene::titleSequence)
            return nullptr;

        auto* windowMgr = GetWindowManager();
        if (_touchToolbarMinimized)
            return TouchToolbarTabOpen();

        if (auto* existing = windowMgr->FindByClass(WindowClass::touchToolbar);
            existing != nullptr && !existing->flags.has(WindowFlag::dead))
            return existing;

        if (auto* tab = windowMgr->FindByClass(WindowClass::touchToolbarTab);
            tab != nullptr && !tab->flags.has(WindowFlag::dead))
        {
            windowMgr->Close(*tab);
        }

        const int32_t screenWidth = ContextGetWidth();
        const int32_t screenHeight = ContextGetHeight();
        int32_t x = Config::Get().general.touchToolbarX;
        int32_t y = Config::Get().general.touchToolbarY;
        if (x < 0 || y < 0)
        {
            x = screenWidth - kWindowSize.width - 4;
            y = 60;
        }
        x = std::clamp(x, 0, std::max(0, screenWidth - kWindowSize.width));
        y = std::clamp(y, static_cast<int32_t>(TopToolbarHeight()) + 1, std::max(0, screenHeight - kWindowSize.height - 4));

        return windowMgr->Create<TouchToolbarWindow>(
            WindowClass::touchToolbar, ScreenCoordsXY(x, y), kWindowSize,
            { WindowFlag::stickToFront, WindowFlag::noTitleBar, WindowFlag::noAutoClose });
    }

    std::string TouchDebugWindowList()
    {
        std::string out;
        for (auto& w : gWindowList)
        {
            if (w->flags.has(WindowFlag::dead))
                continue;
            if (!out.empty())
                out += ' ';
            out += std::to_string(static_cast<int>(w->classification)) + ":" + std::to_string(static_cast<int>(w->number));
        }
        return out;
    }

    // ---------------------------------------------------------------------------------
    // Quick menu: a stopwatch button (drag it to move the menu, tap it to fold/unfold)
    // plus Pause / 1x / 2x / 3x / 4x.
    static constexpr int32_t kQmButton = 56;
    static constexpr int32_t kQmGap = 2;
    static constexpr int32_t kQmCount = 6;
    static constexpr ScreenSize kQmFoldedSize = { kQmGap * 2 + kQmButton, kQmGap * 2 + kQmButton };
    static constexpr ScreenSize kQmOpenSize = { kQmGap + kQmCount * (kQmButton + kQmGap), kQmGap * 2 + kQmButton };
    static bool _quickMenuExpanded = false;
    static bool _quickMenuHasPos = false;
    static ScreenCoordsXY _quickMenuPos{};

    enum TouchQuickMenuWidgetIdx : WidgetIndex
    {
        WQ_BACKGROUND,
        WQ_EMPTY,
        WQ_CLOSE, // placeholder (index 2 is treated as the close box)
        WQ_MENU,  // caption type: drag moves the window, a still tap toggles
        WQ_PAUSE,
        WQ_SPEED1,
        WQ_SPEED2,
        WQ_SPEED3,
        WQ_SPEED4,
    };

    static constexpr ScreenCoordsXY QmPos(int32_t i)
    {
        return { kQmGap + i * (kQmButton + kQmGap), kQmGap };
    }

    static constexpr auto _touchQuickMenuWidgets = makeWidgets(
        makeWidget({ 0, 0 }, kQmOpenSize, WidgetType::frame, WindowColour::primary),
        makeWidget({ 0, 0 }, { 0, 0 }, WidgetType::empty, WindowColour::primary),
        makeWidget({ 0, 0 }, { 0, 0 }, WidgetType::empty, WindowColour::primary),
        makeWidget(QmPos(0), { kQmButton, kQmButton }, WidgetType::caption, WindowColour::secondary),
        makeWidget(QmPos(1), { kQmButton, kQmButton }, WidgetType::button, WindowColour::secondary),
        makeWidget(QmPos(2), { kQmButton, kQmButton }, WidgetType::button, WindowColour::secondary),
        makeWidget(QmPos(3), { kQmButton, kQmButton }, WidgetType::button, WindowColour::secondary),
        makeWidget(QmPos(4), { kQmButton, kQmButton }, WidgetType::button, WindowColour::secondary),
        makeWidget(QmPos(5), { kQmButton, kQmButton }, WidgetType::button, WindowColour::secondary));

    class TouchQuickMenuWindow final : public Window
    {
        ScreenCoordsXY _restPos{};
        uint32_t _lastListLog = 0;
        std::string _lastList;

        void ApplyLayout()
        {
            invalidate();
            const auto size = _quickMenuExpanded ? kQmOpenSize : kQmFoldedSize;
            width = size.width;
            height = size.height;
            minWidth = maxWidth = width;
            minHeight = maxHeight = height;
            widgets[WQ_BACKGROUND].right = static_cast<int16_t>(width - 1);
            widgets[WQ_BACKGROUND].bottom = static_cast<int16_t>(height - 1);
            for (WidgetIndex i = WQ_PAUSE; i <= WQ_SPEED4; i++)
                widgets[i].type = _quickMenuExpanded ? WidgetType::button : WidgetType::empty;
            const int32_t screenW = ContextGetWidth();
            if (windowPos.x + width > screenW)
                windowPos.x = std::max(0, screenW - width);
            _restPos = windowPos;
            _quickMenuPos = windowPos;
            _quickMenuHasPos = true;
            OpenRCT2::Drawing::GfxInvalidateScreen();
        }

    public:
        void onOpen() override
        {
            setWidgets(_touchQuickMenuWidgets);
            for (uint8_t i = 0; i < 4; i++)
                colours[i] = ThemeGetColour(WindowClass::topToolbar, i);
            ApplyLayout();
        }

        void onUpdate() override
        {
            invalidate();
            const uint32_t now = SDL_GetTicks();
            if (now - _lastListLog > 1000)
            {
                _lastListLog = now;
                auto list = TouchDebugWindowList();
                if (list != _lastList)
                {
                    _lastList = list;
                    TouchDebugLog("WINDOWS open=[%s]", list.c_str());
                }
            }
        }

        void onMoved(const ScreenCoordsXY&) override
        {
            if (std::abs(windowPos.x - _restPos.x) <= 8 && std::abs(windowPos.y - _restPos.y) <= 8)
            {
                windowPos = _restPos;
                _quickMenuExpanded = !_quickMenuExpanded;
            }
            ApplyLayout();
        }

        void onMouseUp(WidgetIndex widgetIndex) override
        {
            if (widgetIndex == WQ_PAUSE)
            {
                RunShortcut(ShortcutId::kInterfacePause);
            }
            else if (widgetIndex >= WQ_SPEED1 && widgetIndex <= WQ_SPEED4)
            {
                if (GameIsPaused())
                    RunShortcut(ShortcutId::kInterfacePause);
                auto setSpeedAction = GameActions::GameSetSpeedAction(static_cast<int32_t>(widgetIndex - WQ_SPEED1 + 1));
                GameActions::Execute(&setSpeedAction, getGameState());
            }
            invalidate();
        }

        void onPrepareDraw() override
        {
            setWidgetPressed(WQ_PAUSE, GameIsPaused());
            for (WidgetIndex i = WQ_SPEED1; i <= WQ_SPEED4; i++)
                setWidgetPressed(i, !GameIsPaused() && gGameSpeed == static_cast<int32_t>(i - WQ_SPEED1 + 1));
        }

        void Label(Drawing::RenderTarget& rt, WidgetIndex idx, const char* text)
        {
            const auto& widget = widgets[idx];
            const ScreenCoordsXY topLeft = windowPos + ScreenCoordsXY{ widget.left, widget.top };
            TextPaint paint{ ColourWithFlags{ Drawing::Colour::white }.withFlag(ColourFlag::withOutline, true) };
            paint.alignment = TextAlignment::centre;
            paint.fontStyle = FontStyle::medium;
            drawText(rt, { topLeft.x + widget.width() / 2, topLeft.y + widget.height() / 2 - 6 }, text, paint);
        }

        void onDraw(Drawing::RenderTarget& rt) override
        {
            drawWidgets(rt);
            {
                // Stopwatch icon on the drag/toggle button.
                const auto& widget = widgets[WQ_MENU];
                const ScreenCoordsXY tl = windowPos + ScreenCoordsXY{ widget.left, widget.top };
                const auto img = ImageId(SPR_TAB_TIMER_0);
                const auto* g1 = GfxGetG1Element(img);
                if (g1 != nullptr)
                {
                    const ScreenCoordsXY p = { tl.x + widget.width() / 2 - g1->width / 2 - g1->xOffset,
                                               tl.y + widget.height() / 2 - g1->height / 2 - g1->yOffset };
                    GfxDrawSprite(rt, img, p);
                }
            }
            if (!_quickMenuExpanded)
                return;
            Label(rt, WQ_PAUSE, GameIsPaused() ? "Paused" : "Pause");
            Label(rt, WQ_SPEED1, "1x");
            Label(rt, WQ_SPEED2, "2x");
            Label(rt, WQ_SPEED3, "3x");
            Label(rt, WQ_SPEED4, "4x");
        }
    };

    static void TouchQuickMenuEnsure()
    {
        if (gLegacyScene != LegacyScene::playing)
            return;
        auto* windowMgr = GetWindowManager();
        if (auto* existing = windowMgr->FindByClass(WindowClass::touchQuickMenu);
            existing != nullptr && !existing->flags.has(WindowFlag::dead))
            return;
        const int32_t screenHeight = ContextGetHeight();
        int32_t bottom = screenHeight;
        if (auto* status = windowMgr->FindByClass(WindowClass::gameStatusBar);
            status != nullptr && !status->flags.has(WindowFlag::dead))
            bottom = std::min(bottom, static_cast<int32_t>(status->windowPos.y));
        int32_t x = 4;
        int32_t y = std::max(static_cast<int32_t>(TopToolbarHeight()) + 1, bottom - kQmFoldedSize.height - 4);
        if (_quickMenuHasPos)
        {
            x = _quickMenuPos.x;
            y = _quickMenuPos.y;
        }
        windowMgr->Create<TouchQuickMenuWindow>(
            WindowClass::touchQuickMenu, ScreenCoordsXY(x, y), _quickMenuExpanded ? kQmOpenSize : kQmFoldedSize,
            { WindowFlag::stickToFront, WindowFlag::noTitleBar, WindowFlag::noAutoClose });
    }

    WindowBase* TouchToolbarOpen()
    {
        auto* result = TouchToolbarOpenInner();
        TouchQuickMenuEnsure();
        return result;
    }
} // namespace OpenRCT2::Ui::Windows
