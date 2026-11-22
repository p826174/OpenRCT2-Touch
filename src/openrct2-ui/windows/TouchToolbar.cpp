/*****************************************************************************
 * Copyright (c) 2014-2026 OpenRCT2 developers
 *
 * For a complete list of all authors, please refer to contributors.md
 * Interested in contributing? Visit https://github.com/OpenRCT2/OpenRCT2
 *
 * OpenRCT2 is licensed under the GNU General Public License version 3.
 *****************************************************************************/

// Floating window with large finger-sized buttons for actions that are awkward on a touchscreen.

#include <algorithm>
#include <openrct2-ui/UiContext.h>
#include <openrct2-ui/input/MouseInput.h>
#include <openrct2-ui/input/ShortcutIds.h>
#include <openrct2-ui/input/ShortcutManager.h>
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
#include <openrct2/config/Config.h>
#include <openrct2/drawing/Drawing.h>
#include <openrct2/drawing/Drawing.Sprite.h>
#include <openrct2/drawing/G1Element.h>
#include <openrct2/drawing/Text.h>
#include <openrct2/interface/ColourWithFlags.h>
#include <openrct2/ui/WindowManager.h>

namespace OpenRCT2::Ui::Windows
{
    static constexpr int32_t kButtonSize = 48;
    static constexpr int32_t kGap = 2;
    static constexpr int32_t kCaptionHeight = 12;
    static constexpr ScreenSize kWindowSize = { kGap + 2 * (kButtonSize + kGap), kCaptionHeight + kGap + 3 * (kButtonSize + kGap) };

    enum TouchToolbarWidgetIdx : WidgetIndex
    {
        WIDX_BACKGROUND,
        WIDX_CAPTION,
        WIDX_ROTATE,
        WIDX_ROTATE_VIEW,
        WIDX_CANCEL,
        WIDX_RIGHT_CLICK,
        WIDX_PAUSE,
        WIDX_SPEED,
    };

    static constexpr ScreenCoordsXY ButtonPos(int32_t col, int32_t row)
    {
        return { kGap + col * (kButtonSize + kGap), kCaptionHeight + kGap + row * (kButtonSize + kGap) };
    }

    static constexpr auto _touchToolbarWidgets = makeWidgets(
        makeWidget({ 0, 0 }, kWindowSize, WidgetType::frame, WindowColour::primary),
        makeWidget({ 0, 0 }, { kWindowSize.width, kCaptionHeight }, WidgetType::caption, WindowColour::primary),
        makeWidget(ButtonPos(0, 0), { kButtonSize, kButtonSize }, WidgetType::button, WindowColour::secondary),
        makeWidget(ButtonPos(1, 0), { kButtonSize, kButtonSize }, WidgetType::button, WindowColour::secondary),
        makeWidget(ButtonPos(0, 1), { kButtonSize, kButtonSize }, WidgetType::button, WindowColour::secondary),
        makeWidget(ButtonPos(1, 1), { kButtonSize, kButtonSize }, WidgetType::button, WindowColour::secondary),
        makeWidget(ButtonPos(0, 2), { kButtonSize, kButtonSize }, WidgetType::button, WindowColour::secondary),
        makeWidget(ButtonPos(1, 2), { kButtonSize, kButtonSize }, WidgetType::button, WindowColour::secondary));

    static void RunShortcut(std::string_view id)
    {
        auto* shortcut = GetShortcutManager().getShortcut(id);
        if (shortcut != nullptr && shortcut->action)
            shortcut->action();
    }

    class TouchToolbarWindow final : public Window
    {
        void onOpen() override
        {
            setWidgets(_touchToolbarWidgets);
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
                case WIDX_ROTATE:
                    RunShortcut(ShortcutId::kInterfaceRotateConstruction);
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
            }
            invalidate();
        }

        void onMoved(const ScreenCoordsXY&) override
        {
            Config::Get().general.touchToolbarX = windowPos.x;
            Config::Get().general.touchToolbarY = windowPos.y;
            Config::Save();
        }

        void onPrepareDraw() override
        {
            setWidgetPressed(WIDX_RIGHT_CLICK, gTouchRightClickMode);
            setWidgetPressed(WIDX_PAUSE, GameIsPaused());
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
            DrawIcon(rt, WIDX_ROTATE, SPR_ROTATE_ARROW, "Rotate");
            DrawIcon(rt, WIDX_ROTATE_VIEW, SPR_TOOLBAR_ROTATE, "View");
            DrawIcon(rt, WIDX_CANCEL, kImageIndexUndefined, "Cancel");
            DrawIcon(rt, WIDX_RIGHT_CLICK, kImageIndexUndefined, gTouchRightClickMode ? "R-click ON" : "R-click");
            DrawIcon(rt, WIDX_PAUSE, SPR_TOOLBAR_PAUSE, GameIsPaused() ? "Paused" : "Pause");
            char speedLabel[16];
            const int32_t speed = gGameSpeed == 8 ? 5 : gGameSpeed;
            snprintf(speedLabel, sizeof(speedLabel), "Speed %d", speed);
            DrawIcon(rt, WIDX_SPEED, SPR_G2_FASTFORWARD, speedLabel);
        }
    };

    WindowBase* TouchToolbarOpen()
    {
        if (gLegacyScene == LegacyScene::titleSequence)
            return nullptr;

        auto* windowMgr = GetWindowManager();
        if (auto* existing = windowMgr->FindByClass(WindowClass::touchToolbar); existing != nullptr)
            return existing;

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
        y = std::clamp(y, static_cast<int32_t>(kTopToolbarHeight) + 1, std::max(0, screenHeight - kWindowSize.height - 4));

        return windowMgr->Create<TouchToolbarWindow>(
            WindowClass::touchToolbar, ScreenCoordsXY(x, y), kWindowSize,
            { WindowFlag::stickToFront, WindowFlag::noTitleBar });
    }
} // namespace OpenRCT2::Ui::Windows
