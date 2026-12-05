/*****************************************************************************
 * Copyright (c) 2014-2026 OpenRCT2 developers
 *
 * For a complete list of all authors, please refer to contributors.md
 * Interested in contributing? Visit https://github.com/OpenRCT2/OpenRCT2
 *
 * OpenRCT2 is licensed under the GNU General Public License version 3.
 *****************************************************************************/

#include "MouseInput.h"

#include <SDL.h>
#include <cstdarg>
#include <cstdio>

#include <algorithm>
#include <cassert>
#include <cmath>
#include <iterator>
#include <openrct2-ui/UiContext.h>
#include <openrct2-ui/input/InputManager.h>
#include <openrct2-ui/interface/Dropdown.h>
#include <openrct2-ui/interface/ViewportInteraction.h>
#include <openrct2-ui/interface/Widget.h>
#include <openrct2-ui/interface/Window.h>
#include <openrct2-ui/windows/Windows.h>
#include <openrct2/Context.h>
#include <openrct2/Game.h>
#include <openrct2/Input.h>
#include <openrct2/OpenRCT2.h>
#include <openrct2/audio/Audio.h>
#include <openrct2/config/Config.h>
#include <openrct2/interface/Cursors.h>
#include <openrct2/interface/Viewport.h>
#include <openrct2/interface/WindowTypes.h>
#include <openrct2/ui/WindowManager.h>
#include <openrct2/world/Footpath.h>
#include <openrct2/world/Map.h>
#include <openrct2/world/Scenery.h>
#include <optional>

namespace OpenRCT2
{
    using namespace OpenRCT2::Ui;
    using namespace OpenRCT2::Ui::Windows;

    struct RCTMouseData
    {
        uint32_t x;
        uint32_t y;
        MouseState state;
    };

    static RCTMouseData _mouseInputQueue[64];
    static uint8_t _mouseInputQueueReadIndex = 0;
    static uint8_t _mouseInputQueueWriteIndex = 0;

    static std::optional<uint32_t> _ticksSinceDragStart;
    static WidgetRef _dragWidget;
    static uint8_t _dragScrollIndex;
    static int32_t _originalWindowWidth;
    static int32_t _originalWindowHeight;

    static uint8_t _currentScrollIndex;
    static uint8_t _currentScrollArea;

    ScreenCoordsXY gInputDragLast;

    uint32_t gTooltipCloseTimeout;
    WidgetRef gTooltipWidget;
    ScreenCoordsXY gTooltipCursor;

    static std::optional<uint32_t> _clickRepeatTicks;

    static void TouchScrollFlingTick();
    static MouseState GameGetNextInput(ScreenCoordsXY& screenCoords);
    static void InputWidgetOver(const ScreenCoordsXY& screenCoords, WindowBase* w, WidgetIndex widgetIndex);
    static void InputWidgetOverChangeCheck(WindowClass windowClass, WindowNumber windowNumber, WidgetIndex widgetIndex);
    static void InputWidgetOverFlatbuttonInvalidate();
    void ProcessMouseOver(const ScreenCoordsXY& screenCoords);
    void ProcessMouseTool(const ScreenCoordsXY& screenCoords);
    void InvalidateScroll();
    static RCTMouseData* GetMouseInput();
    void TileElementRightClick(int32_t type, TileElement* tileElement, const ScreenCoordsXY& screenCoords);
    static void GameHandleInputMouse(const ScreenCoordsXY& screenCoords, MouseState state);
    static void InputWidgetLeft(const ScreenCoordsXY& screenCoords, WindowBase* w, WidgetIndex widgetIndex);
    void InputStateWidgetPressed(
        const ScreenCoordsXY& screenCoords, MouseState state, WidgetIndex widgetIndex, WindowBase* w, Widget* widget);
    void SetCursor(CursorID cursor_id);
    static void InputWindowPositionContinue(
        WindowBase& w, const ScreenCoordsXY& lastScreenCoords, const ScreenCoordsXY& newScreenCoords);
    static void InputWindowPositionEnd(WindowBase& w, const ScreenCoordsXY& screenCoords);
    static void InputWindowResizeBegin(WindowBase& w, WidgetIndex widgetIndex, const ScreenCoordsXY& screenCoords);
    static void InputWindowResizeContinue(WindowBase& w, const ScreenCoordsXY& screenCoords);
    static void InputWindowResizeEnd();
    static void InputViewportDragBegin(WindowBase& w);
    static void InputViewportDragContinue();
    static void InputViewportDragEnd();
    static bool TouchDragPanEligible(const WindowBase& w);

    // One-finger touch panning: a touch that starts on a viewport (with no tool active) and moves
    // further than this many (logical) pixels pans the view instead of clicking.
    constexpr int32_t kTouchDragPanThreshold = 12;
    static ScreenCoordsXY _touchDownCoords;
    static bool _touchPanActive = false;
    static bool _touchPanSuppressed = false;
    bool gTouchInputUsed = false;
    // Touch ghost placement: with a single-placement tool, the finger drags the ghost around; on lift
    // the ghost stays parked at that spot and is only placed when the player confirms it.
    enum class TouchGhostState : uint8_t
    {
        none,
        dragging,
        parked,
    };
    static TouchGhostState _touchGhostState = TouchGhostState::none;
    static bool _touchGhostHasParked = false;   // a parked ghost exists (kept while re-dragging)
    static bool _touchGhostAwayPress = false;   // this press started away from a parked ghost (pan or re-park tap)
    static ScreenCoordsXY _touchGhostViewCoords; // parked spot in viewport (world-projected) coordinates
    static WindowClass _touchGhostVpClass = WindowClass::null;
    static WindowNumber _touchGhostVpNumber = 0;
    static uint8_t _touchGhostRotation = 0;
    static WidgetRef _touchGhostTool{ WindowClass::null, 0, kWidgetIndexNull };
    static uint32_t _touchStrokeSerial = 0;
    static bool TouchGhostPlaceEligible();
    static void TouchGhostEndDrag();
    bool gTouchRightClickMode = false;
    bool gTouchOneShotRightClick = false;
    bool gTouchKeepWindows = false;

    void TouchDebugLog(const char* fmt, ...)
    {
        // r26 is a non-logging release; keep the symbol so call sites still compile.
        (void)fmt;
    }

    // One tap = one click: Windows can report the same touch twice (touch + pen/mouse
    // emulation), which opened the same ride window several times. Drop a repeat map
    // click at (nearly) the same spot within a short window.
    static void TouchDebouncedLeftClick(const ScreenCoordsXY& coords)
    {
        static uint32_t lastTick = 0;
        static ScreenCoordsXY lastCoords{};
        const uint32_t now = SDL_GetTicks();
        if (lastTick != 0 && now - lastTick < 400 && std::abs(coords.x - lastCoords.x) <= 16
            && std::abs(coords.y - lastCoords.y) <= 16)
        {
            TouchDebugLog("MAPCLICK dropped (repeat) at %d,%d", coords.x, coords.y);
            return;
        }
        TouchDebugLog("MAPCLICK accepted at %d,%d", coords.x, coords.y);
        lastTick = now;
        lastCoords = coords;
        ViewportInteractionLeftClick(coords);
    }
    static void InputScrollBegin(WindowBase& w, WidgetIndex widgetIndex, const ScreenCoordsXY& screenCoords);
    static void InputScrollContinue(WindowBase& w, WidgetIndex widgetIndex, const ScreenCoordsXY& screenCoords);
    static void InputScrollEnd();
    static ScreenCoordsXY _scrollLastContentCoords;
    static void InputScrollPartUpdateHThumb(WindowBase& w, WidgetIndex widgetIndex, int32_t x, int32_t scroll_id);
    static void InputScrollPartUpdateHLeft(WindowBase& w, WidgetIndex widgetIndex, int32_t scroll_id);
    static void InputScrollPartUpdateHRight(WindowBase& w, WidgetIndex widgetIndex, int32_t scroll_id);
    static void InputScrollPartUpdateVThumb(WindowBase& w, WidgetIndex widgetIndex, int32_t y, int32_t scroll_id);
    static void InputScrollPartUpdateVTop(WindowBase& w, WidgetIndex widgetIndex, int32_t scroll_id);
    static void InputScrollPartUpdateVBottom(WindowBase& w, WidgetIndex widgetIndex, int32_t scroll_id);
    static void InputUpdateTooltip(WindowBase* w, WidgetIndex widgetIndex, const ScreenCoordsXY& screenCoords);

#pragma region Mouse input

    /**
     *
     *  rct2: 0x006EA627
     */
    void GameHandleInput()
    {
        InvalidateAllWindowsAfterInput();

        MouseState state;
        ScreenCoordsXY screenCoords;
        while ((state = GameGetNextInput(screenCoords)) != MouseState::released)
        {
            GameHandleInputMouse(screenCoords, state);
        }

        if (gInputFlags.has(InputFlag::rightMousePressed))
        {
            GameHandleInputMouse(screenCoords, state);
        }
        else
        {
            int32_t screenWidth = ContextGetWidth();
            int32_t screenHeight = ContextGetHeight();
            screenCoords.x = std::clamp(screenCoords.x, 0, screenWidth - 1);
            screenCoords.y = std::clamp(screenCoords.y, 0, screenHeight - 1);

            GameHandleInputMouse(screenCoords, state);
            ProcessMouseOver(screenCoords);
            ProcessMouseTool(screenCoords);
        }
        TouchScrollFlingTick();
    }

    /**
     *
     *  rct2: 0x006E83C7
     */
    static MouseState GameGetNextInput(ScreenCoordsXY& screenCoords)
    {
        RCTMouseData* input = GetMouseInput();
        if (input == nullptr)
        {
            const CursorState* cursorState = ContextGetCursorState();
            screenCoords = cursorState->position;
            return MouseState::released;
        }

        screenCoords.x = input->x;
        screenCoords.y = input->y;
        return input->state;
    }

    /**
     *
     *  rct2: 0x00407074
     */
    static RCTMouseData* GetMouseInput()
    {
        // Check if that location has been written to yet
        if (_mouseInputQueueReadIndex == _mouseInputQueueWriteIndex)
        {
            return nullptr;
        }

        RCTMouseData* result = &_mouseInputQueue[_mouseInputQueueReadIndex];
        _mouseInputQueueReadIndex = (_mouseInputQueueReadIndex + 1) % std::size(_mouseInputQueue);
        return result;
    }

    /**
     *
     *  rct2: 0x006E957F
     */
    static void InputScrollDragBegin(const ScreenCoordsXY& screenCoords, WindowBase* w, WidgetIndex widgetIndex)
    {
        _inputState = InputState::scrollRight;
        gInputDragLast = screenCoords;
        _dragWidget.windowClassification = w->classification;
        _dragWidget.windowNumber = w->number;
        _dragWidget.widgetIndex = widgetIndex;
        _ticksSinceDragStart = gCurrentRealTimeTicks;

        _dragScrollIndex = WindowGetScrollDataIndex(*w, widgetIndex);
        ContextHideCursor();
    }

    /**
     * Based on (heavily changed)
     *  rct2: 0x006E9E0E,  0x006E9ED0
     */
    static void InputScrollDragContinue(const ScreenCoordsXY& screenCoords, WindowBase* w)
    {
        WidgetIndex widgetIndex = _dragWidget.widgetIndex;
        uint8_t scrollIndex = _dragScrollIndex;

        const auto& widget = w->widgets[widgetIndex];
        auto& scroll = w->scrolls[scrollIndex];

        ScreenCoordsXY differentialCoords = screenCoords - gInputDragLast;
        if (differentialCoords.x == 0 && differentialCoords.y == 0)
            return;

        if (scroll.flags.has(ScrollFlag::hScrollbarVisible))
        {
            int16_t size = widget.width() - 2;
            if (scroll.flags.has(ScrollFlag::vScrollbarVisible))
                size -= 11;
            size = std::max(0, scroll.contentWidth - size);
            scroll.contentOffsetX = std::min<uint16_t>(std::max(0, scroll.contentOffsetX + differentialCoords.x), size);
        }

        if (scroll.flags.has(ScrollFlag::vScrollbarVisible))
        {
            int16_t size = widget.height() - 2;
            if (scroll.flags.has(ScrollFlag::hScrollbarVisible))
                size -= 11;
            size = std::max(0, scroll.contentHeight - size);
            scroll.contentOffsetY = std::min<uint16_t>(std::max(0, scroll.contentOffsetY + differentialCoords.y), size);
        }

        widgetScrollUpdateThumbs(*w, widgetIndex);

        auto* windowMgr = GetWindowManager();
        windowMgr->InvalidateByNumber(w->classification, w->number);

        ScreenCoordsXY fixedCursorPosition = {
            static_cast<int32_t>(std::ceil(gInputDragLast.x * Config::Get().general.windowScale)),
            static_cast<int32_t>(std::ceil(gInputDragLast.y * Config::Get().general.windowScale))
        };

        ContextSetCursorPosition(fixedCursorPosition);
    }

    /**
     *
     *  rct2: 0x006E8ACB
     */
    static void InputScrollRight(const ScreenCoordsXY& screenCoords, MouseState state)
    {
        auto* windowMgr = GetWindowManager();
        WindowBase* w = windowMgr->FindByNumber(_dragWidget.windowClassification, _dragWidget.windowNumber);
        if (w == nullptr)
        {
            ContextShowCursor();
            _inputState = InputState::reset;
            return;
        }

        switch (state)
        {
            case MouseState::released:
                if (screenCoords.x != 0 || screenCoords.y != 0)
                {
                    _ticksSinceDragStart = std::nullopt;
                    InputScrollDragContinue(screenCoords, w);
                }
                break;
            case MouseState::rightRelease:
                _inputState = InputState::reset;
                ContextShowCursor();
                break;
            case MouseState::leftPress:
            case MouseState::leftRelease:
            case MouseState::rightPress:
                // Function only handles right button, so it's the only one relevant
                break;
        }
    }

    /**
     *
     *  rct2: 0x006E8655
     */
    static void GameHandleInputMouse(const ScreenCoordsXY& screenCoords, MouseState state)
    {
        WindowBase* w;
        Widget* widget;
        WidgetIndex widgetIndex;

        auto* windowMgr = GetWindowManager();

        // Get window and widget under cursor position
        w = windowMgr->FindFromPoint(screenCoords);
        widgetIndex = w == nullptr ? kWidgetIndexNull : windowMgr->FindWidgetFromPoint(*w, screenCoords);
        widget = widgetIndex == kWidgetIndexNull ? nullptr : &w->widgets[widgetIndex];
        WindowBase* const windowAtPoint = w;

        switch (_inputState)
        {
            case InputState::reset:
                WindowTooltipReset(screenCoords);
                [[fallthrough]];
            case InputState::normal:
                switch (state)
                {
                    case MouseState::released:
                        InputWidgetOver(screenCoords, w, widgetIndex);
                        break;
                    case MouseState::leftPress:
                        InputWidgetLeft(screenCoords, w, widgetIndex);
                        break;
                    case MouseState::rightPress:
                        windowMgr->CloseByClass(WindowClass::tooltip);

                        // Toolbar R-click toggle / long-press: a right click at this
                        // point, never a viewport drag-scroll (that used the OS cursor
                        // and flung the camera to a map corner). The toolbar toggle
                        // stays on until the user taps R-click again.
                        if (gTouchOneShotRightClick)
                        {
                            gTouchOneShotRightClick = false;
                            if (w != nullptr)
                            {
                                w = windowMgr->BringToFront(*w);
                            }
                            if (widgetIndex != kWidgetIndexNull && widget != nullptr
                                && widget->type == WidgetType::viewport)
                            {
                                ViewportInteractionRightClick(screenCoords);
                            }
                            break;
                        }

                        if (w != nullptr)
                        {
                            w = windowMgr->BringToFront(*w);
                        }

                        if (widgetIndex != kWidgetIndexNull)
                        {
                            switch (widget->type)
                            {
                                case WidgetType::viewport:
                                    if (!(gLegacyScene == LegacyScene::trackDesignsManager
                                          || gLegacyScene == LegacyScene::titleSequence))
                                    {
                                        InputViewportDragBegin(*w);
                                    }
                                    break;
                                case WidgetType::scroll:
                                    InputScrollDragBegin(screenCoords, w, widgetIndex);
                                    break;
                                default:
                                    break;
                            }
                        }
                        break;
                    case MouseState::leftRelease:
                    case MouseState::rightRelease:
                        // In this switch only button presses are relevant
                        break;
                }
                break;
            case InputState::widgetPressed:
                InputStateWidgetPressed(screenCoords, state, widgetIndex, w, widget);
                break;
            case InputState::positioningWindow:
                w = windowMgr->FindByNumber(_dragWidget.windowClassification, _dragWidget.windowNumber);
                if (w == nullptr)
                {
                    _inputState = InputState::reset;
                }
                else
                {
                    InputWindowPositionContinue(*w, gInputDragLast, screenCoords);
                    if (state == MouseState::leftRelease)
                    {
                        InputWindowPositionEnd(*w, screenCoords);
                    }
                }
                break;
            case InputState::viewportRight:
                if (state == MouseState::released)
                {
                    InputViewportDragContinue();
                }
                else if (state == MouseState::leftRelease && _touchPanActive)
                {
                    _touchPanActive = false;
                    InputViewportDragEnd();
                }
                else if (state == MouseState::rightRelease)
                {
                    _touchPanActive = false;
                    InputViewportDragEnd();
                    if (_ticksSinceDragStart.has_value() && gCurrentRealTimeTicks - _ticksSinceDragStart.value() < 500)
                    {
                        // If the user pressed the right mouse button for less than 500 ticks, interpret as right click
                        ViewportInteractionRightClick(screenCoords);
                    }
                }
                break;
            case InputState::dropdownActive:
                InputStateWidgetPressed(screenCoords, state, widgetIndex, w, widget);
                break;
            case InputState::viewportLeft:
                w = windowMgr->FindByNumber(_dragWidget.windowClassification, _dragWidget.windowNumber);
                if (w == nullptr)
                {
                    _inputState = InputState::reset;
                    break;
                }

                switch (state)
                {
                    case MouseState::released:
                        if (w->viewport == nullptr)
                        {
                            _inputState = InputState::reset;
                            break;
                        }

                        if (TouchDragPanEligible(*w))
                        {
                            auto delta = screenCoords - _touchDownCoords;
                            if (std::abs(delta.x) > kTouchDragPanThreshold || std::abs(delta.y) > kTouchDragPanThreshold)
                            {
                                InputViewportDragBegin(*w);
                                // Pan from the touch-down point so the map stays under the finger
                                gInputDragLast = _touchDownCoords;
                                _ticksSinceDragStart = std::nullopt;
                                _touchPanActive = true;
                                InputViewportDragContinue();
                            }
                            break;
                        }

                        if (!gInputFlags.has(InputFlag::leftMousePressed))
                            break;

                        if (w->classification != _dragWidget.windowClassification || w->number != _dragWidget.windowNumber
                            || !gInputFlags.has(InputFlag::toolActive))
                        {
                            break;
                        }

                        w = windowMgr->FindByNumber(gCurrentToolWidget.windowClassification, gCurrentToolWidget.windowNumber);
                        if (w == nullptr)
                        {
                            break;
                        }

                        w->onToolDrag(gCurrentToolWidget.widgetIndex, screenCoords);
                        break;
                    case MouseState::leftRelease:
                        _inputState = InputState::reset;
                        if (_touchGhostAwayPress)
                        {
                            // Didn't cross the pan threshold: move the parked ghost to the tapped spot.
                            const bool overSameViewport = windowAtPoint == w && widget != nullptr
                                && widget->type == WidgetType::viewport && w->viewport != nullptr;
                            if (overSameViewport && gInputFlags.has(InputFlag::toolActive))
                            {
                                const auto tapPos = _touchDownCoords;
                                _touchStrokeSerial++;
                                _touchGhostState = TouchGhostState::parked;
                                _touchGhostHasParked = true;
                                _touchGhostViewCoords = w->viewport->ScreenToViewportCoord(tapPos);
                                _touchGhostVpClass = w->classification;
                                _touchGhostVpNumber = w->number;
                                _touchGhostRotation = w->viewport->rotation;
                                _touchGhostTool = gCurrentToolWidget;
                            }
                            _touchGhostAwayPress = false;
                            break;
                        }
                        if (_touchGhostState == TouchGhostState::dragging)
                        {
                            const bool overSameViewport = windowAtPoint == w && widget != nullptr
                                && widget->type == WidgetType::viewport && w->viewport != nullptr;
                            if (overSameViewport && gInputFlags.has(InputFlag::toolActive))
                            {
                                // Park the ghost here; it is placed only when confirmed.
                                _touchGhostState = TouchGhostState::parked;
                                _touchGhostHasParked = true;
                                _touchGhostViewCoords = w->viewport->ScreenToViewportCoord(screenCoords);
                                _touchGhostVpClass = w->classification;
                                _touchGhostVpNumber = w->number;
                                _touchGhostRotation = w->viewport->rotation;
                                _touchGhostTool = gCurrentToolWidget;
                            }
                            else
                            {
                                TouchGhostEndDrag();
                            }
                            break;
                        }
                        if (_dragWidget.windowNumber == w->number)
                        {
                            if (gInputFlags.has(InputFlag::toolActive))
                            {
                                w = windowMgr->FindByNumber(
                                    gCurrentToolWidget.windowClassification, gCurrentToolWidget.windowNumber);
                                if (w != nullptr)
                                {
                                    w->onToolUp(gCurrentToolWidget.widgetIndex, screenCoords);
                                }
                            }
                            else if (!gInputFlags.has(InputFlag::leftMousePressed))
                            {
                                TouchDebouncedLeftClick(TouchDragPanEligible(*w) ? _touchDownCoords : screenCoords);
                            }
                        }
                        break;
                    case MouseState::leftPress:
                    case MouseState::rightPress:
                    case MouseState::rightRelease:
                        // In this switch only left button release is relevant
                        break;
                }
                break;
            case InputState::scrollLeft:
                switch (state)
                {
                    case MouseState::released:
                        InputScrollContinue(*w, widgetIndex, screenCoords);
                        break;
                    case MouseState::leftRelease:
                        InputScrollEnd();
                        break;
                    case MouseState::leftPress:
                    case MouseState::rightPress:
                    case MouseState::rightRelease:
                        // In this switch only left button release is relevant
                        break;
                }
                break;
            case InputState::resizing:
                w = windowMgr->FindByNumber(_dragWidget.windowClassification, _dragWidget.windowNumber);
                if (w == nullptr)
                {
                    _inputState = InputState::reset;
                }
                else
                {
                    if (state == MouseState::leftRelease)
                    {
                        InputWindowResizeEnd();
                    }
                    if (state == MouseState::released || state == MouseState::leftRelease)
                    {
                        InputWindowResizeContinue(*w, screenCoords);
                    }
                }
                break;
            case InputState::scrollRight:
                InputScrollRight(screenCoords, state);
                break;
        }
    }

#pragma region Window positioning / resizing

    void InputWindowPositionBegin(WindowBase& w, WidgetIndex widgetIndex, const ScreenCoordsXY& screenCoords)
    {
        _inputState = InputState::positioningWindow;
        gInputDragLast = screenCoords - w.windowPos;
        _dragWidget.windowClassification = w.classification;
        _dragWidget.windowNumber = w.number;
        _dragWidget.widgetIndex = widgetIndex;
    }

    static void InputWindowPositionContinue(
        WindowBase& w, const ScreenCoordsXY& lastScreenCoords, const ScreenCoordsXY& newScreenCoords)
    {
        // Ensure releasing mouse outside of game window does not move window off-screen on X (Y is clamped by toolbars)
        ScreenCoordsXY newScreenCoordsInside = newScreenCoords;
        newScreenCoordsInside.x = std::clamp(newScreenCoordsInside.x, 0, ContextGetWidth() - 1);

        int32_t snapProximity = w.flags.has(WindowFlag::noSnapping) ? 0 : Config::Get().general.windowSnapProximity;
        WindowMoveAndSnap(w, newScreenCoordsInside - lastScreenCoords, snapProximity);
    }

    static void InputWindowPositionEnd(WindowBase& w, const ScreenCoordsXY& screenCoords)
    {
        _inputState = InputState::normal;
        gTooltipCloseTimeout = 0;
        gTooltipWidget = _dragWidget;
        w.onMoved(screenCoords);
    }

    static void InputWindowResizeBegin(WindowBase& w, WidgetIndex widgetIndex, const ScreenCoordsXY& screenCoords)
    {
        _inputState = InputState::resizing;
        gInputDragLast = screenCoords;
        _dragWidget.windowClassification = w.classification;
        _dragWidget.windowNumber = w.number;
        _dragWidget.widgetIndex = widgetIndex;
        _originalWindowWidth = w.width;
        _originalWindowHeight = w.height;
    }

    static void InputWindowResizeContinue(WindowBase& w, const ScreenCoordsXY& screenCoords)
    {
        if (screenCoords.y < (ContextGetHeight() - 2))
        {
            auto differentialCoords = screenCoords - gInputDragLast;
            int32_t targetWidth = _originalWindowWidth + differentialCoords.x - w.width;
            int32_t targetHeight = _originalWindowHeight + differentialCoords.y - w.height;

            WindowResizeByDelta(w, targetWidth, targetHeight);
        }
    }

    static void InputWindowResizeEnd()
    {
        _inputState = InputState::normal;
        gTooltipCloseTimeout = 0;
        gTooltipWidget = _dragWidget;
    }

#pragma endregion

#pragma region Viewport dragging

    // An unfinished drag goes back to the previously parked ghost, if there was one.
    static void TouchGhostEndDrag()
    {
        if (_touchGhostState == TouchGhostState::dragging)
            _touchGhostState = _touchGhostHasParked ? TouchGhostState::parked : TouchGhostState::none;
        _touchGhostAwayPress = false;
    }

    static void TouchGhostReset()
    {
        _touchStrokeSerial++;
        _touchGhostState = TouchGhostState::none;
        _touchGhostHasParked = false;
        _touchGhostAwayPress = false;
    }

    static bool TouchGhostToolMatches()
    {
        return gInputFlags.has(InputFlag::toolActive)
            && gCurrentToolWidget.windowClassification == _touchGhostTool.windowClassification
            && gCurrentToolWidget.windowNumber == _touchGhostTool.windowNumber
            && gCurrentToolWidget.widgetIndex == _touchGhostTool.widgetIndex;
    }

    // Screen position of the parked ghost for the current view (follows pans and zooms).
    static std::optional<ScreenCoordsXY> TouchGhostParkedScreenPos()
    {
        if (_touchGhostState != TouchGhostState::parked || !TouchGhostToolMatches())
            return std::nullopt;
        auto* vpWindow = GetWindowManager()->FindByNumber(_touchGhostVpClass, _touchGhostVpNumber);
        if (vpWindow == nullptr || vpWindow->viewport == nullptr)
            return std::nullopt;
        const auto* vp = vpWindow->viewport;
        if (vp->rotation != _touchGhostRotation)
            return std::nullopt;
        return ScreenCoordsXY{ vp->pos.x + vp->zoom.ApplyInversedTo(_touchGhostViewCoords.x - vp->viewPos.x),
                               vp->pos.y + vp->zoom.ApplyInversedTo(_touchGhostViewCoords.y - vp->viewPos.y) };
    }

    std::optional<ScreenCoordsXY> InputTouchGhostParkedPos()
    {
        return TouchGhostParkedScreenPos();
    }

    // Finger is close enough to a parked ghost to drag it rather than pan or re-park.
    static bool TouchGhostIsNear(const ScreenCoordsXY& screenCoords)
    {
        const auto pos = TouchGhostParkedScreenPos();
        if (!pos.has_value())
            return false;
        const float scale = Config::Get().general.windowScale > 0.0f ? Config::Get().general.windowScale : 1.0f;
        const int32_t radius = std::max(24, static_cast<int32_t>(std::lround(48.0f * scale)));
        const int32_t dx = screenCoords.x - pos->x;
        const int32_t dy = screenCoords.y - pos->y;
        return dx * static_cast<int64_t>(dx) + dy * static_cast<int64_t>(dy) <= radius * static_cast<int64_t>(radius);
    }

    void InputTouchGhostConfirm()
    {
        const auto pos = TouchGhostParkedScreenPos();
        TouchGhostReset();
        if (!pos.has_value())
            return;
        auto* windowMgr = GetWindowManager();
        auto* toolWindow = windowMgr->FindByNumber(gCurrentToolWidget.windowClassification, gCurrentToolWidget.windowNumber);
        if (toolWindow == nullptr)
            return;
        // Exactly what a click at the ghost's spot does, so costs and errors behave normally.
        gInputFlags.set(InputFlag::leftMousePressed);
        toolWindow->onToolDown(gCurrentToolWidget.widgetIndex, *pos);
        toolWindow = windowMgr->FindByNumber(gCurrentToolWidget.windowClassification, gCurrentToolWidget.windowNumber);
        if (toolWindow != nullptr && gInputFlags.has(InputFlag::toolActive))
            toolWindow->onToolUp(gCurrentToolWidget.widgetIndex, *pos);
        gInputFlags.unset(InputFlag::leftMousePressed);
    }

    void InputTouchGhostDiscard()
    {
        TouchGhostReset();
        WindowRideConstructionTouchResetHeightOffset();
    }

    void InputTouchGhostNudgeHeight(int32_t steps)
    {
        if (steps == 0)
            return;

        if (gCurrentToolWidget.windowClassification == WindowClass::footpath)
        {
            WindowFootpathTouchNudgeHeight(steps);
            return;
        }

        if (gCurrentToolWidget.windowClassification == WindowClass::rideConstruction)
        {
            WindowRideConstructionTouchNudgeHeight(steps);
            return;
        }

        // Scenery / similar tools already have a place-Z when shift-raising.
        if (gCurrentToolWidget.windowClassification == WindowClass::scenery
            || gCurrentToolWidget.windowClassification == WindowClass::trackDesignPlace
            || gCurrentToolWidget.windowClassification == WindowClass::editorParkEntrance)
        {
            if (gSceneryPlaceZ == 0)
                return;
            gSceneryShiftPressed = 1;
            const int32_t next = std::clamp(
                static_cast<int32_t>(gSceneryPlaceZ) + steps * kCoordsZStep, kCoordsZStep, kFootpathMaxHeight);
            gSceneryPlaceZ = static_cast<int16_t>(next);
        }
    }

    bool InputTouchGhostIsDragging()
    {
        return _touchGhostState == TouchGhostState::dragging;
    }

    bool InputTouchGhostIsParked()
    {
        return _touchGhostState == TouchGhostState::parked;
    }

    uint32_t InputTouchStrokeSerial()
    {
        return _touchStrokeSerial;
    }

    static bool TouchGhostPlaceEligible()
    {
        const CursorState* cursorState = ContextGetCursorState();
        if (!cursorState->touch || !Config::Get().general.touchGhostPlace || !gInputFlags.has(InputFlag::toolActive))
            return false;
        switch (gCurrentToolWidget.windowClassification)
        {
            case WindowClass::rideConstruction:
            case WindowClass::trackDesignPlace:
            case WindowClass::editorParkEntrance:
                return true;
            case WindowClass::footpath:
                return Ui::Windows::WindowFootpathTouchStrokeEligible();
            case WindowClass::scenery:
            {
                // Paint, eyedropper, scatter and walls (drag a line) keep the stock behaviour.
                if (gCurrentToolId == Tool::paintDown || gWindowSceneryEyedropperEnabled || gWindowSceneryScatterEnabled)
                    return false;
                const auto selection = WindowSceneryGetTabSelection();
                return !selection.IsUndefined() && selection.SceneryType != SCENERY_TYPE_WALL;
            }
            default:
                return false;
        }
    }

    static bool TouchDragPanEligible(const WindowBase& w)
    {
        const CursorState* cursorState = ContextGetCursorState();
        if (!cursorState->touch || !Config::Get().general.touchDragPan || _touchPanSuppressed)
            return false;
        if (w.viewport == nullptr || w.flags.has(WindowFlag::noScrolling))
            return false;
        if (gInputFlags.has(InputFlag::toolActive)
            && !(_touchGhostAwayPress && _touchGhostState == TouchGhostState::parked))
            return false;
        if (gLegacyScene == LegacyScene::trackDesignsManager || gLegacyScene == LegacyScene::titleSequence)
            return false;
        return &w == WindowGetMain() || w.classification == WindowClass::viewport;
    }

    static void InputViewportDragBegin(WindowBase& w)
    {
        w.flags.unset(WindowFlag::scrollingToLocation);
        _inputState = InputState::viewportRight;
        _dragWidget.windowClassification = w.classification;
        _dragWidget.windowNumber = w.number;
        _ticksSinceDragStart = gCurrentRealTimeTicks;
        auto cursorPosition = ContextGetCursorPosition();
        gInputDragLast = cursorPosition;
        if (!Config::Get().general.invertViewportDrag)
        {
            ContextHideCursor();
        }

        // Only unfollow sprites for the main window or ‘extra viewport’ windows.
        // Don’t unfollow for windows where the viewport is always supposed to follow (e.g. Ride, Guest, Staff).
        auto mainWindow = WindowGetMain();
        if (&w == mainWindow || w.classification == WindowClass::viewport)
        {
            WindowUnfollowSprite(w);
        }
    }

    static void InputViewportDragContinue()
    {
        WindowBase* w;
        Viewport* viewport;

        const CursorState* cursorState = ContextGetCursorState();
        if (_touchPanSuppressed)
            return;

        auto newDragCoords = cursorState->touch ? cursorState->position : ContextGetCursorPosition();

        auto differentialCoords = newDragCoords - gInputDragLast;
        if (differentialCoords.x == 0 && differentialCoords.y == 0)
            return;

        auto* windowMgr = GetWindowManager();
        w = windowMgr->FindByNumber(_dragWidget.windowClassification, _dragWidget.windowNumber);

        // #3294: Window can be closed during a drag session, so just finish
        //        the session if the window no longer exists
        if (w == nullptr)
        {
            InputViewportDragEnd();
            return;
        }

        viewport = w->viewport;
        if (viewport == nullptr)
        {
            ContextShowCursor();
            _inputState = InputState::reset;
        }
        else if (differentialCoords.x != 0 || differentialCoords.y != 0)
        {
            if (!w->flags.has(WindowFlag::noScrolling))
            {
                // User dragged a scrollable viewport

                // If the drag time is less than 500 the "drag" is usually interpreted as a right click.
                // As the user moved the mouse, don't interpret it as right click in any case.
                _ticksSinceDragStart = std::nullopt;

                // applying the zoom only with negative values avoids a "deadzone" effect where small positive value round to
                // zero.
                const bool posX = differentialCoords.x > 0;
                const bool posY = differentialCoords.y > 0;
                differentialCoords.x = (viewport->zoom + 1).ApplyTo(-std::abs(differentialCoords.x));
                differentialCoords.y = (viewport->zoom + 1).ApplyTo(-std::abs(differentialCoords.y));
                differentialCoords.x = posX ? -differentialCoords.x : differentialCoords.x;
                differentialCoords.y = posY ? -differentialCoords.y : differentialCoords.y;

                if (Config::Get().general.invertViewportDrag)
                {
                    w->savedViewPos -= differentialCoords;
                }
                else
                {
                    w->savedViewPos += differentialCoords;
                }
            }
        }

#ifndef __EMSCRIPTEN__
        if (cursorState->touch || Config::Get().general.invertViewportDrag)
        {
            gInputDragLast = newDragCoords;
        }
        else
        {
            ContextSetCursorPosition(gInputDragLast);
        }
#else
        gInputDragLast = newDragCoords;
#endif
    }

    static void InputViewportDragEnd()
    {
        _inputState = InputState::reset;
        _touchGhostAwayPress = false;
        ContextShowCursor();
    }

    static void ClearMouseInputQueue()
    {
        _mouseInputQueueReadIndex = _mouseInputQueueWriteIndex;
    }

    void InputCancelTouchPan()
    {
        const CursorState* cursorState = ContextGetCursorState();
        const bool touchViewport = cursorState->touch
            && (_inputState == InputState::viewportRight || _inputState == InputState::viewportLeft);
        if (_touchPanActive || _inputState == InputState::viewportRight)
        {
            _touchPanActive = false;
            _ticksSinceDragStart = std::nullopt;
            InputViewportDragEnd();
        }
        else if (touchViewport)
        {
            // Pending tap or tool-drag on a viewport: drop it without a click or tool-up.
            _inputState = InputState::reset;
            _touchPanActive = false;
            _ticksSinceDragStart = std::nullopt;
        }
        _touchPanSuppressed = true;
        TouchGhostEndDrag();
        gInputDragLast = cursorState->position;
        _touchDownCoords = cursorState->position;
        ClearMouseInputQueue();
    }

    bool InputTouchLongPressEligible()
    {
        return _inputState == InputState::viewportLeft && !gInputFlags.has(InputFlag::toolActive) && !_touchPanActive
            && !_touchPanSuppressed;
    }

    void InputResumeTouchPan()
    {
        _touchPanSuppressed = false;
    }

    void InputResetTouchPanForNewFinger()
    {
        const CursorState* cursorState = ContextGetCursorState();
        if (_touchPanActive || (cursorState->touch && _inputState == InputState::viewportRight))
        {
            _touchPanActive = false;
            _ticksSinceDragStart = std::nullopt;
            InputViewportDragEnd();
        }
        else if (cursorState->touch && _inputState == InputState::viewportLeft)
        {
            _inputState = InputState::reset;
            _touchPanActive = false;
            _ticksSinceDragStart = std::nullopt;
        }
        _touchPanActive = false;
        _touchPanSuppressed = false;
        TouchGhostEndDrag();
        gInputDragLast = cursorState->position;
        _touchDownCoords = cursorState->position;
    }


#pragma endregion

#pragma region Scroll bars

    // Modern touch scrolling for list / scroll widgets: a finger-down does not
    // click until release, a drag past the slop scrolls 1:1, and a flick keeps
    // gliding after lift. Mouse clicks still select immediately.
    static constexpr int32_t kTouchScrollSlop = 10;
    static constexpr uint32_t kTouchFlingSampleMs = 100;
    static constexpr float kTouchFlingDecayPerFrame = 0.95f;
    static constexpr float kTouchFlingMinVel = 0.05f;   // px / ms  (~50 px/s)
    static constexpr float kTouchFlingMaxVel = 2.5f;    // px / ms
    static constexpr int32_t kTouchScrollMaxSamples = 16;

    struct TouchScrollSample
    {
        uint32_t tick{};
        int32_t x{};
        int32_t y{};
    };

    static bool _touchScrollPending = false;
    static bool _touchScrollDragging = false;
    static bool _touchScrollSuppressClick = false;
    static ScreenCoordsXY _touchScrollStart;
    static int32_t _touchScrollStartOffX = 0;
    static int32_t _touchScrollStartOffY = 0;
    static TouchScrollSample _touchScrollSamples[kTouchScrollMaxSamples];
    static int32_t _touchScrollSampleCount = 0;
    static int32_t _touchScrollSampleHead = 0;

    static bool _touchFlingActive = false;
    static float _touchFlingVelX = 0;
    static float _touchFlingVelY = 0;
    static uint32_t _touchFlingLastTick = 0;
    static WindowClass _touchFlingClass = WindowClass::null;
    static WindowNumber _touchFlingNumber = 0;
    static WidgetIndex _touchFlingWidget = kWidgetIndexNull;
    static uint8_t _touchFlingScrollIndex = 0;

    static void TouchScrollSampleReset(const ScreenCoordsXY& pos)
    {
        _touchScrollSampleCount = 0;
        _touchScrollSampleHead = 0;
        _touchScrollSamples[0] = { SDL_GetTicks(), pos.x, pos.y };
        _touchScrollSampleCount = 1;
        _touchScrollSampleHead = 1;
    }

    static void TouchScrollSampleAdd(const ScreenCoordsXY& pos)
    {
        _touchScrollSamples[_touchScrollSampleHead] = { SDL_GetTicks(), pos.x, pos.y };
        _touchScrollSampleHead = (_touchScrollSampleHead + 1) % kTouchScrollMaxSamples;
        if (_touchScrollSampleCount < kTouchScrollMaxSamples)
            _touchScrollSampleCount++;
    }

    static void TouchScrollViewLimits(
        const WindowBase& w, WidgetIndex widgetIndex, uint8_t scrollIndex, int32_t& maxX, int32_t& maxY)
    {
        const auto& widget = w.widgets[widgetIndex];
        const auto& scroll = w.scrolls[scrollIndex];
        int32_t viewW = widget.width() - 2;
        int32_t viewH = widget.height() - 2;
        if (scroll.flags.has(ScrollFlag::vScrollbarVisible))
            viewW -= kScrollBarWidth + 1;
        if (scroll.flags.has(ScrollFlag::hScrollbarVisible))
            viewH -= kScrollBarWidth + 1;
        maxX = std::max(0, scroll.contentWidth - viewW);
        maxY = std::max(0, scroll.contentHeight - viewH);
    }

    static void TouchScrollSetOffset(WindowBase& w, WidgetIndex widgetIndex, uint8_t scrollIndex, int32_t x, int32_t y)
    {
        auto& scroll = w.scrolls[scrollIndex];
        int32_t maxX = 0, maxY = 0;
        TouchScrollViewLimits(w, widgetIndex, scrollIndex, maxX, maxY);
        scroll.contentOffsetX = std::clamp(x, 0, maxX);
        scroll.contentOffsetY = std::clamp(y, 0, maxY);
        widgetScrollUpdateThumbs(w, widgetIndex);
        GetWindowManager()->InvalidateByNumber(w.classification, w.number);
    }

    static bool TouchScrollFlingMatches(const WindowBase& w, WidgetIndex widgetIndex, uint8_t scrollIndex)
    {
        return _touchFlingActive && w.classification == _touchFlingClass && w.number == _touchFlingNumber
            && widgetIndex == _touchFlingWidget && scrollIndex == _touchFlingScrollIndex;
    }

    static void TouchScrollStopFling()
    {
        _touchFlingActive = false;
        _touchFlingVelX = 0;
        _touchFlingVelY = 0;
    }

    static void TouchScrollFlingTick()
    {
        if (!_touchFlingActive)
            return;

        auto* windowMgr = GetWindowManager();
        auto* w = windowMgr->FindByNumber(_touchFlingClass, _touchFlingNumber);
        if (w == nullptr || w->flags.has(WindowFlag::dead) || _touchFlingWidget >= w->widgets.size())
        {
            TouchScrollStopFling();
            return;
        }

        const uint32_t now = SDL_GetTicks();
        uint32_t dt = now - _touchFlingLastTick;
        if (dt == 0)
            return;
        // Avoid a huge jump if a frame was stalled.
        if (dt > 50)
            dt = 50;
        _touchFlingLastTick = now;

        const float frames = static_cast<float>(dt) * (60.0f / 1000.0f);
        const float decay = std::pow(kTouchFlingDecayPerFrame, frames);
        _touchFlingVelX *= decay;
        _touchFlingVelY *= decay;
        if (std::abs(_touchFlingVelX) < kTouchFlingMinVel && std::abs(_touchFlingVelY) < kTouchFlingMinVel)
        {
            TouchScrollStopFling();
            return;
        }

        auto& scroll = w->scrolls[_touchFlingScrollIndex];
        // Finger-follow: offset moves opposite the finger, so subtract velocity.
        TouchScrollSetOffset(
            *w, _touchFlingWidget, _touchFlingScrollIndex,
            scroll.contentOffsetX - static_cast<int32_t>(std::lround(_touchFlingVelX * static_cast<float>(dt))),
            scroll.contentOffsetY - static_cast<int32_t>(std::lround(_touchFlingVelY * static_cast<float>(dt))));

        int32_t maxX = 0, maxY = 0;
        TouchScrollViewLimits(*w, _touchFlingWidget, _touchFlingScrollIndex, maxX, maxY);
        if ((scroll.contentOffsetX <= 0 && _touchFlingVelX > 0) || (scroll.contentOffsetX >= maxX && _touchFlingVelX < 0))
            _touchFlingVelX = 0;
        if ((scroll.contentOffsetY <= 0 && _touchFlingVelY > 0) || (scroll.contentOffsetY >= maxY && _touchFlingVelY < 0))
            _touchFlingVelY = 0;
        if (std::abs(_touchFlingVelX) < kTouchFlingMinVel && std::abs(_touchFlingVelY) < kTouchFlingMinVel)
            TouchScrollStopFling();
    }

    static void TouchScrollBeginFling(WindowBase& w, WidgetIndex widgetIndex, uint8_t scrollIndex)
    {
        if (_touchScrollSampleCount < 2)
            return;

        const int newest = (_touchScrollSampleHead + kTouchScrollMaxSamples - 1) % kTouchScrollMaxSamples;
        const auto& last = _touchScrollSamples[newest];
        int oldestIdx = newest;
        for (int n = 1; n < _touchScrollSampleCount; n++)
        {
            const int i = (newest + kTouchScrollMaxSamples - n) % kTouchScrollMaxSamples;
            if (last.tick - _touchScrollSamples[i].tick > kTouchFlingSampleMs)
                break;
            oldestIdx = i;
        }
        if (oldestIdx == newest)
            return;
        const auto& first = _touchScrollSamples[oldestIdx];
        const uint32_t dt = last.tick - first.tick;
        if (dt < 16)
            return;

        float vx = static_cast<float>(last.x - first.x) / static_cast<float>(dt);
        float vy = static_cast<float>(last.y - first.y) / static_cast<float>(dt);
        vx = std::clamp(vx, -kTouchFlingMaxVel, kTouchFlingMaxVel);
        vy = std::clamp(vy, -kTouchFlingMaxVel, kTouchFlingMaxVel);

        int32_t maxX = 0, maxY = 0;
        TouchScrollViewLimits(w, widgetIndex, scrollIndex, maxX, maxY);
        if (maxX <= 0)
            vx = 0;
        if (maxY <= 0)
            vy = 0;
        if (std::abs(vx) < kTouchFlingMinVel && std::abs(vy) < kTouchFlingMinVel)
            return;

        _touchFlingActive = true;
        _touchFlingVelX = vx;
        _touchFlingVelY = vy;
        _touchFlingLastTick = SDL_GetTicks();
        _touchFlingClass = w.classification;
        _touchFlingNumber = w.number;
        _touchFlingWidget = widgetIndex;
        _touchFlingScrollIndex = scrollIndex;
    }

    static bool TouchScrollHandleContinue(WindowBase& w, WidgetIndex widgetIndex, const ScreenCoordsXY& screenCoords)
    {
        if (!_touchScrollPending && !_touchScrollDragging)
            return false;

        const auto delta = screenCoords - _touchScrollStart;
        if (_touchScrollPending
            && (std::abs(delta.x) > kTouchScrollSlop || std::abs(delta.y) > kTouchScrollSlop))
        {
            _touchScrollPending = false;
            _touchScrollDragging = true;
        }
        if (_touchScrollDragging)
        {
            TouchScrollSampleAdd(screenCoords);
            // Content follows the finger: swipe up (negative dy) increases offsetY.
            TouchScrollSetOffset(
                w, widgetIndex, _currentScrollIndex, _touchScrollStartOffX - delta.x, _touchScrollStartOffY - delta.y);
        }
        return true;
    }

    static void InputScrollBegin(WindowBase& w, WidgetIndex widgetIndex, const ScreenCoordsXY& screenCoords)
    {
        const auto& widget = w.widgets[widgetIndex];

        _inputState = InputState::scrollLeft;
        gPressedWidget.windowClassification = w.classification;
        gPressedWidget.windowNumber = w.number;
        gPressedWidget.widgetIndex = widgetIndex;
        gTooltipCursor = screenCoords;

        int32_t scroll_area, scroll_id;
        ScreenCoordsXY scrollCoords;
        scroll_id = 0; // safety
        widgetScrollGetPart(w, &widget, screenCoords, scrollCoords, &scroll_area, &scroll_id);

        _currentScrollArea = scroll_area;
        _currentScrollIndex = scroll_id;
        _scrollLastContentCoords = scrollCoords;
        w.onScrollSelect(scroll_id, scroll_area);
        if (scroll_area == SCROLL_PART_VIEW)
        {
            const bool isTouch = ContextGetCursorState()->touch;
            const bool stoppedFling = TouchScrollFlingMatches(w, widgetIndex, static_cast<uint8_t>(scroll_id));
            if (_touchFlingActive)
                TouchScrollStopFling();
            if (isTouch)
            {
                const auto& scroll = w.scrolls[scroll_id];
                _touchScrollPending = true;
                _touchScrollDragging = false;
                // A touch that stops a glide on this same list does not also click.
                _touchScrollSuppressClick = stoppedFling;
                _touchScrollStart = screenCoords;
                _touchScrollStartOffX = scroll.contentOffsetX;
                _touchScrollStartOffY = scroll.contentOffsetY;
                _scrollLastContentCoords = scrollCoords;
                TouchScrollSampleReset(screenCoords);
                return;
            }
            w.onScrollMouseDown(scroll_id, scrollCoords);
            return;
        }

        const auto& widg = w.widgets[widgetIndex];
        auto& scroll = w.scrolls[scroll_id];

        int32_t widget_width = widg.width() - 2;
        if (scroll.flags.has(ScrollFlag::vScrollbarVisible))
            widget_width -= kScrollBarWidth + 1;
        int32_t widget_content_width = std::max(scroll.contentWidth - widget_width, 0);

        int32_t widget_height = widg.bottom - widg.top - 1;
        if (scroll.flags.has(ScrollFlag::hScrollbarVisible))
            widget_height -= kScrollBarWidth + 1;
        int32_t widget_content_height = std::max(scroll.contentHeight - widget_height, 0);

        switch (scroll_area)
        {
            case SCROLL_PART_HSCROLLBAR_LEFT:
                scroll.contentOffsetX = std::max(scroll.contentOffsetX - 3, 0);
                break;
            case SCROLL_PART_HSCROLLBAR_RIGHT:
                scroll.contentOffsetX = std::min(scroll.contentOffsetX + 3, widget_content_width);
                break;
            case SCROLL_PART_HSCROLLBAR_LEFT_TROUGH:
                scroll.contentOffsetX = std::max(scroll.contentOffsetX - widget_width, 0);
                break;
            case SCROLL_PART_HSCROLLBAR_RIGHT_TROUGH:
                scroll.contentOffsetX = std::min(scroll.contentOffsetX + widget_width, widget_content_width);
                break;
            case SCROLL_PART_VSCROLLBAR_TOP:
                scroll.contentOffsetY = std::max(scroll.contentOffsetY - 3, 0);
                break;
            case SCROLL_PART_VSCROLLBAR_BOTTOM:
                scroll.contentOffsetY = std::min(scroll.contentOffsetY + 3, widget_content_height);
                break;
            case SCROLL_PART_VSCROLLBAR_TOP_TROUGH:
                scroll.contentOffsetY = std::max(scroll.contentOffsetY - widget_height, 0);
                break;
            case SCROLL_PART_VSCROLLBAR_BOTTOM_TROUGH:
                scroll.contentOffsetY = std::min(scroll.contentOffsetY + widget_height, widget_content_height);
                break;
            default:
                break;
        }
        widgetScrollUpdateThumbs(w, widgetIndex);

        auto* windowMgr = GetWindowManager();
        windowMgr->InvalidateByNumber(w.classification, w.number);
    }

    static void InputScrollContinue(WindowBase& w, WidgetIndex widgetIndex, const ScreenCoordsXY& screenCoords)
    {
        int32_t scroll_part, scroll_id;

        const auto& widget = w.widgets[widgetIndex];
        if (w.classification != gPressedWidget.windowClassification || w.number != gPressedWidget.windowNumber
            || widgetIndex != gPressedWidget.widgetIndex)
        {
            InvalidateScroll();
            return;
        }

        if (TouchScrollHandleContinue(w, widgetIndex, screenCoords))
            return;

        ScreenCoordsXY newScreenCoords;
        widgetScrollGetPart(w, &widget, screenCoords, newScreenCoords, &scroll_part, &scroll_id);

        if (_currentScrollArea == SCROLL_PART_HSCROLLBAR_THUMB)
        {
            int32_t originalTooltipCursorX = gTooltipCursor.x;
            gTooltipCursor.x = screenCoords.x;
            InputScrollPartUpdateHThumb(w, widgetIndex, screenCoords.x - originalTooltipCursorX, scroll_id);
            return;
        }

        if (_currentScrollArea == SCROLL_PART_VSCROLLBAR_THUMB)
        {
            int32_t originalTooltipCursorY = gTooltipCursor.y;
            gTooltipCursor.y = screenCoords.y;
            InputScrollPartUpdateVThumb(w, widgetIndex, screenCoords.y - originalTooltipCursorY, scroll_id);
            return;
        }

        if (scroll_part == SCROLL_PART_VIEW)
            _scrollLastContentCoords = newScreenCoords;

        if (scroll_part != _currentScrollArea)
        {
            // Touch on the scenario list: a vertical drag past the list still scrolls.
            if (_currentScrollArea == SCROLL_PART_VIEW && ContextGetCursorState()->touch
                && w.classification == WindowClass::scenarioSelect)
            {
                auto& scroll = w.scrolls[scroll_id];
                int32_t viewHeight = widget.height() - 2;
                if (scroll.flags.has(ScrollFlag::hScrollbarVisible))
                    viewHeight -= kScrollBarWidth + 1;
                const int32_t maxOffset = std::max(0, scroll.contentHeight - viewHeight);
                const int32_t listTop = w.windowPos.y + widget.top;
                const int32_t listBottom = w.windowPos.y + widget.bottom;
                if (screenCoords.y < listTop)
                    scroll.contentOffsetY = std::max(0, scroll.contentOffsetY - 12);
                else if (screenCoords.y > listBottom)
                    scroll.contentOffsetY = std::min(maxOffset, scroll.contentOffsetY + 12);
                widgetScrollUpdateThumbs(w, widgetIndex);
                auto* windowMgr = GetWindowManager();
                windowMgr->InvalidateByNumber(w.classification, w.number);
                w.onScrollMouseDrag(scroll_id, _scrollLastContentCoords);
                return;
            }
            InvalidateScroll();
            return;
        }

        switch (scroll_part)
        {
            case SCROLL_PART_VIEW:
                w.onScrollMouseDrag(scroll_id, newScreenCoords);
                break;
            case SCROLL_PART_HSCROLLBAR_LEFT:
                InputScrollPartUpdateHLeft(w, widgetIndex, scroll_id);
                break;
            case SCROLL_PART_HSCROLLBAR_RIGHT:
                InputScrollPartUpdateHRight(w, widgetIndex, scroll_id);
                break;
            case SCROLL_PART_VSCROLLBAR_TOP:
                InputScrollPartUpdateVTop(w, widgetIndex, scroll_id);
                break;
            case SCROLL_PART_VSCROLLBAR_BOTTOM:
                InputScrollPartUpdateVBottom(w, widgetIndex, scroll_id);
                break;
        }
    }

    static void InputScrollEnd()
    {
        auto* windowMgr = GetWindowManager();
        auto* w = windowMgr->FindByNumber(gPressedWidget.windowClassification, gPressedWidget.windowNumber);
        if (w != nullptr && (_touchScrollPending || _touchScrollDragging) && _currentScrollArea == SCROLL_PART_VIEW)
        {
            if (_touchScrollDragging)
            {
                TouchScrollBeginFling(*w, gPressedWidget.widgetIndex, _currentScrollIndex);
            }
            else if (!_touchScrollSuppressClick)
            {
                w->onScrollMouseDown(_currentScrollIndex, _scrollLastContentCoords);
                w->onScrollMouseUp(_currentScrollIndex, _scrollLastContentCoords);
            }
            _touchScrollPending = false;
            _touchScrollDragging = false;
            _touchScrollSuppressClick = false;
            _inputState = InputState::reset;
            InvalidateScroll();
            return;
        }
        if (w != nullptr && _currentScrollArea == SCROLL_PART_VIEW)
            w->onScrollMouseUp(_currentScrollIndex, _scrollLastContentCoords);
        _touchScrollPending = false;
        _touchScrollDragging = false;
        _touchScrollSuppressClick = false;
        _inputState = InputState::reset;
        InvalidateScroll();
    }

    /**
     *
     *  rct2: 0x006E98F2
     */
    static void InputScrollPartUpdateHThumb(WindowBase& w, WidgetIndex widgetIndex, int32_t x, int32_t scroll_id)
    {
        const auto& widget = w.widgets[widgetIndex];
        auto& scroll = w.scrolls[scroll_id];

        auto* windowMgr = GetWindowManager();
        if (windowMgr->FindByNumber(w.classification, w.number) != nullptr)
        {
            int32_t newLeft;
            newLeft = scroll.contentWidth;
            newLeft *= x;
            x = widget.width() - 22;
            if (scroll.flags.has(ScrollFlag::vScrollbarVisible))
                x -= kScrollBarWidth + 1;
            newLeft /= x;
            x = newLeft;
            scroll.flags.set(ScrollFlag::hScrollbarThumbPressed);
            newLeft = scroll.contentOffsetX;
            newLeft += x;
            if (newLeft < 0)
                newLeft = 0;
            x = widget.width() - 2;
            if (scroll.flags.has(ScrollFlag::vScrollbarVisible))
                x -= kScrollBarWidth + 1;
            x *= -1;
            x += scroll.contentWidth;
            if (x < 0)
                x = 0;
            if (newLeft > x)
                newLeft = x;
            scroll.contentOffsetX = newLeft;
            widgetScrollUpdateThumbs(w, widgetIndex);
            windowMgr->InvalidateWidgetByNumber(w.classification, w.number, widgetIndex);
        }
    }

    /**
     *
     *  rct2: 0x006E99A9
     */
    static void InputScrollPartUpdateVThumb(WindowBase& w, WidgetIndex widgetIndex, int32_t y, int32_t scroll_id)
    {
        const auto& widget = w.widgets[widgetIndex];
        auto& scroll = w.scrolls[scroll_id];

        auto* windowMgr = GetWindowManager();
        if (windowMgr->FindByNumber(w.classification, w.number) != nullptr)
        {
            int32_t newTop;
            newTop = scroll.contentHeight;
            newTop *= y;
            y = widget.height() - 22;
            if (scroll.flags.has(ScrollFlag::hScrollbarVisible))
                y -= kScrollBarWidth + 1;
            newTop /= y;
            y = newTop;
            scroll.flags.set(ScrollFlag::vScrollbarThumbPressed);
            newTop = scroll.contentOffsetY;
            newTop += y;
            if (newTop < 0)
                newTop = 0;
            y = widget.height() - 2;
            if (scroll.flags.has(ScrollFlag::hScrollbarVisible))
                y -= kScrollBarWidth + 1;
            y *= -1;
            y += scroll.contentHeight;
            if (y < 0)
                y = 0;
            if (newTop > y)
                newTop = y;
            scroll.contentOffsetY = newTop;
            widgetScrollUpdateThumbs(w, widgetIndex);
            windowMgr->InvalidateWidgetByNumber(w.classification, w.number, widgetIndex);
        }
    }

    /**
     *
     *  rct2: 0x006E9A60
     */
    static void InputScrollPartUpdateHLeft(WindowBase& w, WidgetIndex widgetIndex, int32_t scroll_id)
    {
        auto* windowMgr = GetWindowManager();
        if (windowMgr->FindByNumber(w.classification, w.number) != nullptr)
        {
            auto& scroll = w.scrolls[scroll_id];
            scroll.flags.set(ScrollFlag::hScrollbarLeftPressed);
            if (scroll.contentOffsetX >= 3)
                scroll.contentOffsetX -= 3;
            widgetScrollUpdateThumbs(w, widgetIndex);
            windowMgr->InvalidateWidgetByNumber(w.classification, w.number, widgetIndex);
        }
    }

    /**
     *
     *  rct2: 0x006E9ABF
     */
    static void InputScrollPartUpdateHRight(WindowBase& w, WidgetIndex widgetIndex, int32_t scroll_id)
    {
        const auto& widget = w.widgets[widgetIndex];

        auto* windowMgr = GetWindowManager();
        if (windowMgr->FindByNumber(w.classification, w.number) != nullptr)
        {
            auto& scroll = w.scrolls[scroll_id];
            scroll.flags.set(ScrollFlag::hScrollbarRightPressed);
            scroll.contentOffsetX += 3;
            int32_t newLeft = widget.width() - 2;
            if (scroll.flags.has(ScrollFlag::vScrollbarVisible))
                newLeft -= kScrollBarWidth + 1;
            newLeft *= -1;
            newLeft += scroll.contentWidth;
            if (newLeft < 0)
                newLeft = 0;
            if (scroll.contentOffsetX > newLeft)
                scroll.contentOffsetX = newLeft;
            widgetScrollUpdateThumbs(w, widgetIndex);
            windowMgr->InvalidateWidgetByNumber(w.classification, w.number, widgetIndex);
        }
    }

    /**
     *
     *  rct2: 0x006E9C37
     */
    static void InputScrollPartUpdateVTop(WindowBase& w, WidgetIndex widgetIndex, int32_t scroll_id)
    {
        auto* windowMgr = GetWindowManager();
        if (windowMgr->FindByNumber(w.classification, w.number) != nullptr)
        {
            auto& scroll = w.scrolls[scroll_id];
            scroll.flags.set(ScrollFlag::vScrollbarUpPressed);
            if (scroll.contentOffsetY >= 3)
                scroll.contentOffsetY -= 3;
            widgetScrollUpdateThumbs(w, widgetIndex);
            windowMgr->InvalidateWidgetByNumber(w.classification, w.number, widgetIndex);
        }
    }

    /**
     *
     *  rct2: 0x006E9C96
     */
    static void InputScrollPartUpdateVBottom(WindowBase& w, WidgetIndex widgetIndex, int32_t scroll_id)
    {
        const auto& widget = w.widgets[widgetIndex];

        auto* windowMgr = GetWindowManager();
        if (windowMgr->FindByNumber(w.classification, w.number) != nullptr)
        {
            auto& scroll = w.scrolls[scroll_id];
            scroll.flags.set(ScrollFlag::vScrollbarDownPressed);
            scroll.contentOffsetY += 3;
            int32_t newTop = widget.height() - 2;
            if (scroll.flags.has(ScrollFlag::hScrollbarVisible))
                newTop -= kScrollBarWidth + 1;
            newTop *= -1;
            newTop += scroll.contentHeight;
            if (newTop < 0)
                newTop = 0;
            if (scroll.contentOffsetY > newTop)
                scroll.contentOffsetY = newTop;
            widgetScrollUpdateThumbs(w, widgetIndex);
            windowMgr->InvalidateWidgetByNumber(w.classification, w.number, widgetIndex);
        }
    }

#pragma endregion

#pragma region Widgets

    /**
     *
     *  rct2: 0x006E9253
     */
    static void InputWidgetOver(const ScreenCoordsXY& screenCoords, WindowBase* w, WidgetIndex widgetIndex)
    {
        WindowClass windowClass = WindowClass::null;
        WindowNumber windowNumber = 0;
        Widget* widget = nullptr;

        if (w != nullptr)
        {
            windowClass = w->classification;
            windowNumber = w->number;
            widget = widgetIndex == kWidgetIndexNull ? nullptr : &w->widgets[widgetIndex];
        }

        InputWidgetOverChangeCheck(windowClass, windowNumber, widgetIndex);

        if (w != nullptr && widgetIndex != kWidgetIndexNull && widget->type == WidgetType::scroll)
        {
            int32_t scroll_part, scrollId;
            ScreenCoordsXY newScreenCoords;
            widgetScrollGetPart(*w, widget, screenCoords, newScreenCoords, &scroll_part, &scrollId);

            if (scroll_part == SCROLL_PART_VIEW)
            {
                w->onScrollMouseOver(scrollId, newScreenCoords);
            }
        }

        InputUpdateTooltip(w, widgetIndex, screenCoords);
    }

    /**
     *
     *  rct2: 0x006E9269
     */
    static void InputWidgetOverChangeCheck(WindowClass windowClass, WindowNumber windowNumber, WidgetIndex widgetIndex)
    {
        // Prevents invalid widgets being clicked source of bug is elsewhere
        if (widgetIndex == kWidgetIndexNull)
            return;

        // Check if the widget that the cursor was over, has changed
        if (windowClass != gHoverWidget.windowClassification || windowNumber != gHoverWidget.windowNumber
            || widgetIndex != gHoverWidget.widgetIndex)
        {
            // Invalidate last widget cursor was on if widget is a flat button
            InputWidgetOverFlatbuttonInvalidate();

            // Set new cursor over widget
            gHoverWidget.windowClassification = windowClass;
            gHoverWidget.windowNumber = windowNumber;
            gHoverWidget.widgetIndex = widgetIndex;

            // Invalidate new widget cursor is on if widget is a flat button
            if (windowClass != WindowClass::null)
                InputWidgetOverFlatbuttonInvalidate();
        }
    }

    /**
     * Used to invalidate flat button widgets when the mouse leaves and enters them. This should be generalised so that all
     * widgets can use this in the future.
     */
    static void InputWidgetOverFlatbuttonInvalidate()
    {
        auto* windowMgr = GetWindowManager();
        WindowBase* w = windowMgr->FindByNumber(gHoverWidget.windowClassification, gHoverWidget.windowNumber);
        if (w != nullptr)
        {
            w->onPrepareDraw();

            // Switching a window to another page can leave the remembered index out of range.
            if (static_cast<size_t>(gHoverWidget.widgetIndex) >= w->widgets.size())
                return;

            if (w->widgets[gHoverWidget.widgetIndex].type == WidgetType::flatBtn
                || w->widgets[gHoverWidget.widgetIndex].type == WidgetType::hiddenButton)
            {
                windowMgr->InvalidateWidgetByNumber(
                    gHoverWidget.windowClassification, gHoverWidget.windowNumber, gHoverWidget.widgetIndex);
            }
        }
    }

    /**
     *
     *  rct2: 0x006E95F9
     */
    static void InputWidgetLeft(const ScreenCoordsXY& screenCoords, WindowBase* w, WidgetIndex widgetIndex)
    {
        WindowClass windowClass = WindowClass::null;
        WindowNumber windowNumber = 0;

        if (w != nullptr)
        {
            windowClass = w->classification;
            windowNumber = w->number;
        }

        auto* windowMgr = GetWindowManager();
        windowMgr->CloseByClass(WindowClass::error);
        windowMgr->CloseByClass(WindowClass::tooltip);

        // Window might have changed position in the list, therefore find it again
        w = windowMgr->FindByNumber(windowClass, windowNumber);
        if (w == nullptr)
            return;

        w = windowMgr->BringToFront(*w);
        if (widgetIndex == kWidgetIndexNull)
            return;

        if (windowClass != GetCurrentTextBox().window.classification || windowNumber != GetCurrentTextBox().window.number
            || widgetIndex != GetCurrentTextBox().widgetIndex)
        {
            WindowCancelTextbox();
        }

        const auto& widget = w->widgets[widgetIndex];

        // Invisible widgets are non-interactible
        if (!widget.isVisible())
            return;

        switch (widget.type)
        {
            case WidgetType::frame:
            case WidgetType::resize:
                if (w->canBeResized()
                    && (screenCoords.x >= w->windowPos.x + w->width - 19 && screenCoords.y >= w->windowPos.y + w->height - 19))
                    InputWindowResizeBegin(*w, widgetIndex, screenCoords);
                break;
            case WidgetType::viewport:
                _inputState = InputState::viewportLeft;
                gInputDragLast = screenCoords;
                _touchDownCoords = screenCoords;
                _touchPanActive = false;
                _dragWidget.windowClassification = windowClass;
                _dragWidget.windowNumber = windowNumber;
                if (gInputFlags.has(InputFlag::toolActive))
                {
                    w = windowMgr->FindByNumber(gCurrentToolWidget.windowClassification, gCurrentToolWidget.windowNumber);
                    if (w != nullptr)
                    {
                        if (TouchGhostPlaceEligible())
                        {
                            if (_touchGhostState == TouchGhostState::parked && !TouchGhostIsNear(screenCoords))
                            {
                                // Press started away from the parked ghost: pan if the finger
                                // moves, or re-park at this spot if it is only a tap.
                                _touchGhostAwayPress = true;
                            }
                            else
                            {
                                // Drag the ghost with the finger; it parks on lift and waits for Confirm.
                                _touchGhostAwayPress = false;
                                if (_touchGhostState != TouchGhostState::parked)
                                    _touchStrokeSerial++; // fresh press: new stroke (near a parked one extends it)
                                _touchGhostState = TouchGhostState::dragging;
                                w->onToolUpdate(gCurrentToolWidget.widgetIndex, screenCoords);
                            }
                        }
                        else
                        {
                            gInputFlags.set(InputFlag::leftMousePressed);
                            w->onToolDown(gCurrentToolWidget.widgetIndex, screenCoords);
                        }
                    }
                }
                break;
            case WidgetType::caption:
                InputWindowPositionBegin(*w, widgetIndex, screenCoords);
                break;
            case WidgetType::scroll:
                InputScrollBegin(*w, widgetIndex, screenCoords);
                break;
            case WidgetType::empty:
            case WidgetType::labelCentred:
            case WidgetType::label:
            case WidgetType::groupbox:
            case WidgetType::progressBar:
            case WidgetType::placeholder:
            case WidgetType::horizontalSeparator:
                // Non-interactive widget type
                break;
            case WidgetType::imgBtn:
            case WidgetType::colourBtn:
            case WidgetType::trnBtn:
            case WidgetType::tab:
            case WidgetType::flatBtn:
            case WidgetType::hiddenButton:
            case WidgetType::button:
            case WidgetType::tableHeader:
            case WidgetType::spinner:
            case WidgetType::dropdownMenu:
            case WidgetType::closeBox:
            case WidgetType::checkbox:
            case WidgetType::textBox:
            case WidgetType::custom:
                if (!widgetIsDisabled(*w, widgetIndex))
                {
                    OpenRCT2::Audio::Play(Audio::SoundId::click1, 0, w->windowPos.x + widget.midX());

                    // Set new cursor down widget
                    gPressedWidget.windowClassification = windowClass;
                    gPressedWidget.windowNumber = windowNumber;
                    gPressedWidget.widgetIndex = widgetIndex;
                    gInputFlags.set(InputFlag::widgetPressed);
                    _inputState = InputState::widgetPressed;
                    _clickRepeatTicks = gCurrentRealTimeTicks;

                    windowMgr->InvalidateWidgetByNumber(windowClass, windowNumber, widgetIndex);
                    w->onMouseDown(widgetIndex);
                }
                break;
        }
    }

    /**
     *
     *  rct2: 0x006ED833
     */
    void ProcessMouseOver(const ScreenCoordsXY& screenCoords)
    {
        CursorID cursorId = CursorID::arrow;
        auto ft = Formatter();
        ft.Add<StringId>(kStringIdNone);
        SetMapTooltip(ft);

        auto* windowMgr = GetWindowManager();
        WindowBase* window = windowMgr->FindFromPoint(screenCoords);

        if (window != nullptr)
        {
            WidgetIndex widgetId = windowMgr->FindWidgetFromPoint(*window, screenCoords);
            if (widgetId != kWidgetIndexNull)
            {
                switch (window->widgets[widgetId].type)
                {
                    case WidgetType::viewport:
                        if (!gInputFlags.has(InputFlag::toolActive))
                        {
                            if (ViewportInteractionLeftOver(screenCoords))
                            {
                                SetCursor(CursorID::handPoint);
                                return;
                            }
                            break;
                        }
                        cursorId = static_cast<CursorID>(gCurrentToolId);
                        break;

                    case WidgetType::frame:
                    case WidgetType::resize:
                        if (!window->canBeResized())
                            break;

                        if (screenCoords.x < window->windowPos.x + window->width - 0x13)
                            break;

                        if (screenCoords.y < window->windowPos.y + window->height - 0x13)
                            break;

                        cursorId = CursorID::diagonalArrows;
                        break;

                    case WidgetType::scroll:
                    {
                        int32_t output_scroll_area, scroll_id;
                        ScreenCoordsXY scrollCoords;
                        widgetScrollGetPart(
                            *window, &window->widgets[widgetId], screenCoords, scrollCoords, &output_scroll_area, &scroll_id);
                        if (output_scroll_area != SCROLL_PART_VIEW)
                        {
                            cursorId = CursorID::arrow;
                            break;
                        }
                        // Same as default but with scroll_x/y
                        cursorId = window->onCursor(widgetId, scrollCoords, CursorID::arrow);
                        if (cursorId == CursorID::undefined)
                            cursorId = CursorID::arrow;
                        break;
                    }
                    default:
                        cursorId = window->onCursor(widgetId, screenCoords, CursorID::arrow);
                        if (cursorId == CursorID::undefined)
                            cursorId = CursorID::arrow;
                        break;
                }
            }
        }

        ViewportInteractionRightOver(screenCoords);
        SetCursor(cursorId);
    }

    /**
     *
     *  rct2: 0x006ED801
     */
    void ProcessMouseTool(const ScreenCoordsXY& screenCoords)
    {
        if (gInputFlags.has(InputFlag::toolActive))
        {
            auto* windowMgr = GetWindowManager();
            WindowBase* w = windowMgr->FindByNumber(gCurrentToolWidget.windowClassification, gCurrentToolWidget.windowNumber);

            if (w == nullptr)
                ToolCancel();
            else if (InputGetState() != InputState::viewportRight)
            {
                auto toolCoords = screenCoords;
                const CursorState* cursorState = ContextGetCursorState();
                const bool touchFingerUp = cursorState != nullptr && cursorState->touch
                    && (cursorState->left & CURSOR_DOWN) == 0;
                // After tapping X (or lifting off the map), the cursor stays where the
                // finger was. Don't leave a hover ghost there, and don't treat that
                // leftover position as a new placement.
                if (touchFingerUp && _touchGhostState != TouchGhostState::parked
                    && _touchGhostState != TouchGhostState::dragging)
                {
                    toolCoords = { -32768, -32768 };
                }
                if (_touchGhostState == TouchGhostState::parked)
                {
                    if (auto parkedPos = TouchGhostParkedScreenPos(); parkedPos.has_value())
                        toolCoords = *parkedPos;
                    else
                        TouchGhostReset();
                }
                // Mid-pinch the view is being stretched, so leave a parked ghost where it is.
                if (!(_touchGhostState == TouchGhostState::parked && gViewportSmoothZoom.viewport != nullptr))
                    w->onToolUpdate(gCurrentToolWidget.widgetIndex, toolCoords);
            }
        }
        else if (_touchGhostState != TouchGhostState::none)
        {
            TouchGhostReset();
        }
        Ui::Windows::TouchGhostConfirmSync(
            _touchGhostState == TouchGhostState::parked ? TouchGhostParkedScreenPos() : std::nullopt);
        Ui::Windows::TouchTrackBarSync();
    }

    /**
     *
     *  rct2: 0x006E8DA7
     */
    void InputStateWidgetPressed(
        const ScreenCoordsXY& screenCoords, MouseState state, WidgetIndex widgetIndex, WindowBase* w, Widget* widget)
    {
        WindowClass cursor_w_class;
        WindowNumber cursor_w_number;
        cursor_w_class = gPressedWidget.windowClassification;
        cursor_w_number = gPressedWidget.windowNumber;
        WidgetIndex cursor_widgetIndex = gPressedWidget.widgetIndex;

        auto* windowMgr = GetWindowManager();
        WindowBase* cursor_w = windowMgr->FindByNumber(cursor_w_class, cursor_w_number);
        if (cursor_w == nullptr)
        {
            if (_inputState == InputState::dropdownActive)
                WindowDropdownClose();

            _inputState = InputState::reset;
            return;
        }

        if (w != nullptr && state == MouseState::leftRelease)
        {
            if (w->widgets[widgetIndex].type == WidgetType::closeBox && cursor_w_class == w->classification
                && cursor_w_number == w->number && widgetIndex == cursor_widgetIndex)
            {
                auto& im = GetInputManager();
                if (im.isModifierKeyPressed(ModifierKey::shift))
                {
                    gLastCloseModifier.window.number = w->number;
                    gLastCloseModifier.window.classification = w->classification;
                    gLastCloseModifier.modifier = CloseWindowModifier::shift;
                }
                else if (im.isModifierKeyPressed(ModifierKey::ctrl))
                {
                    gLastCloseModifier.window.number = w->number;
                    gLastCloseModifier.window.classification = w->classification;
                    gLastCloseModifier.modifier = CloseWindowModifier::control;
                }
            }
        }

        switch (state)
        {
            case MouseState::released:
                if (w == nullptr || cursor_w_class != w->classification || cursor_w_number != w->number
                    || widgetIndex != cursor_widgetIndex)
                    break;

                if (widgetIsDisabled(*w, widgetIndex))
                    break;

                // If this variable is non-zero then its the last tick the mouse down event was fired.
                if (_clickRepeatTicks.has_value())
                {
                    // The initial amount of time in ticks to wait until the first click repeat.
                    constexpr auto kTicksUntilRepeats = 16u;

                    // The amount of ticks between each click repeat.
                    constexpr auto kEventDelayInTicks = 3u;

                    // The amount of ticks since the last click repeat.
                    const auto clickRepeatsDelta = gCurrentRealTimeTicks - _clickRepeatTicks.value();

                    // Handle click repeat, only start this when at least 16 ticks elapsed.
                    if (clickRepeatsDelta >= kTicksUntilRepeats && (clickRepeatsDelta & kEventDelayInTicks) == 0)
                    {
                        if (widgetIsHoldable(*w, widgetIndex))
                        {
                            w->onMouseDown(widgetIndex);
                        }

                        // Subtract initial delay from here on we want the event each third tick.
                        _clickRepeatTicks = gCurrentRealTimeTicks - kTicksUntilRepeats;
                    }
                }

                if (gInputFlags.has(InputFlag::widgetPressed))
                {
                    if (_inputState == InputState::dropdownActive)
                    {
                        gDropdown.highlightedIndex = gDropdown.defaultIndex;
                        windowMgr->InvalidateByClass(WindowClass::dropdown);
                    }
                    return;
                }

                gInputFlags.set(InputFlag::widgetPressed);
                windowMgr->InvalidateWidgetByNumber(cursor_w_class, cursor_w_number, widgetIndex);
                return;
            case MouseState::leftRelease:
            case MouseState::rightPress:
                if (_inputState == InputState::dropdownActive)
                {
                    if (w != nullptr)
                    {
                        auto wClass = w->classification;
                        auto wNumber = w->number;
                        int32_t dropdown_index = 0;
                        bool dropdownCleanup = false;

                        if (w->classification == WindowClass::dropdown)
                        {
                            dropdown_index = DropdownIndexFromPoint(screenCoords, w);
                            dropdownCleanup = dropdown_index == -1
                                || (dropdown_index < Dropdown::kItemsMaxSize && gDropdown.items[dropdown_index].isDisabled())
                                || gDropdown.items[dropdown_index].isSeparator();
                            w = nullptr; // To be closed right next
                        }
                        else
                        {
                            if (cursor_w_class != w->classification || cursor_w_number != w->number
                                || widgetIndex != cursor_widgetIndex)
                            {
                                dropdownCleanup = true;
                            }
                            else
                            {
                                dropdown_index = -1;
                                if (!gInputFlags.has(InputFlag::dropdownAutoclose))
                                {
                                    if (!gInputFlags.has(InputFlag::dropdownMouseUp))
                                    {
                                        gInputFlags.set(InputFlag::dropdownMouseUp);
                                        return;
                                    }
                                }
                            }
                        }

                        windowMgr->CloseByClass(WindowClass::dropdown);

                        if (dropdownCleanup)
                        {
                            // Update w as it will be invalid after closing the dropdown window
                            w = windowMgr->FindByNumber(wClass, wNumber);
                        }
                        else
                        {
                            cursor_w = windowMgr->FindByNumber(cursor_w_class, cursor_w_number);
                            if (gInputFlags.has(InputFlag::widgetPressed))
                            {
                                gInputFlags.unset(InputFlag::widgetPressed);
                                windowMgr->InvalidateWidgetByNumber(cursor_w_class, cursor_w_number, cursor_widgetIndex);
                            }

                            _inputState = InputState::normal;
                            gTooltipCloseTimeout = 0;
                            gTooltipWidget.widgetIndex = cursor_widgetIndex;
                            gTooltipWidget.windowClassification = cursor_w_class;
                            gTooltipWidget.windowNumber = cursor_w_number;

                            if (dropdown_index == -1)
                            {
                                if (gDropdown.defaultIndex != -1 && !gDropdown.items[gDropdown.defaultIndex].isDisabled())
                                {
                                    dropdown_index = gDropdown.defaultIndex;
                                }
                            }
                            cursor_w->onDropdown(cursor_widgetIndex, dropdown_index);
                        }
                    }
                    else
                    {
                        // Close dropdowns even if mouse is released outside of any window
                        windowMgr->CloseByClass(WindowClass::dropdown);
                    }
                }

                _inputState = InputState::normal;

                if (state == MouseState::rightPress)
                {
                    return;
                }

                gTooltipCloseTimeout = 0;
                gTooltipWidget.widgetIndex = cursor_widgetIndex;

                if (w == nullptr)
                    break;

                if (widget == nullptr)
                    break;

                {
                    int32_t mid_point_x = widget->midX() + w->windowPos.x;
                    OpenRCT2::Audio::Play(Audio::SoundId::click2, 0, mid_point_x);
                }
                if (cursor_w_class != w->classification || cursor_w_number != w->number || widgetIndex != cursor_widgetIndex)
                    break;

                if (widgetIsDisabled(*w, widgetIndex))
                    break;

                windowMgr->InvalidateWidgetByNumber(cursor_w_class, cursor_w_number, widgetIndex);
                w->onMouseUp(widgetIndex);
                return;

            default:
                return;
        }

        _clickRepeatTicks = std::nullopt;
        if (_inputState != InputState::dropdownActive)
        {
            // Hold down widget and drag outside of area??
            if (gInputFlags.has(InputFlag::widgetPressed))
            {
                gInputFlags.unset(InputFlag::widgetPressed);
                windowMgr->InvalidateWidgetByNumber(cursor_w_class, cursor_w_number, cursor_widgetIndex);
            }
            return;
        }
        else if (gDropdown.hasTooltips)
        {
            // This is ordinarily covered in InputWidgetOver but the dropdown with colours is a special case.
            InputUpdateTooltip(w, widgetIndex, screenCoords);
        }

        gDropdown.highlightedIndex = -1;
        windowMgr->InvalidateByClass(WindowClass::dropdown);
        if (w == nullptr)
        {
            return;
        }

        if (w->classification == WindowClass::dropdown)
        {
            int32_t dropdown_index = DropdownIndexFromPoint(screenCoords, w);
            if (dropdown_index == -1)
            {
                if (gDropdown.hasTooltips && gDropdown.lastTooltipHover != -1)
                {
                    gDropdown.lastTooltipHover = -1;
                    WindowTooltipClose();
                }
                return;
            }

            if (gDropdown.hasTooltips && gDropdown.lastTooltipHover != dropdown_index)
            {
                gDropdown.lastTooltipHover = dropdown_index;
                WindowTooltipClose();

                WindowTooltipShow(StringWithArgs{ gDropdown.items[dropdown_index].tooltip, {} }, screenCoords);
            }

            if (dropdown_index < Dropdown::kItemsMaxSize && gDropdown.items[dropdown_index].isDisabled())
            {
                return;
            }

            if (gDropdown.items[dropdown_index].isSeparator())
            {
                return;
            }

            gDropdown.highlightedIndex = dropdown_index;
            windowMgr->InvalidateByClass(WindowClass::dropdown);
        }
        else
        {
            gDropdown.lastTooltipHover = -1;
            WindowTooltipClose();
        }
    }

    static void InputUpdateTooltip(WindowBase* w, WidgetIndex widgetIndex, const ScreenCoordsXY& screenCoords)
    {
        if (gTooltipWidget.windowClassification == WindowClass::null)
        {
            if (gTooltipCursor == screenCoords)
            {
                if (gCurrentRealTimeTicks >= _tooltipNotShownTimeout && w != nullptr && widgetIndex != kWidgetIndexNull
                    && widgetIsVisible(*w, widgetIndex))
                {
                    gTooltipCloseTimeout = gCurrentRealTimeTicks + 8000;
                    WindowTooltipOpen(w, widgetIndex, screenCoords);
                }
            }
            else
            {
                ResetTooltipNotShown();
            }

            gTooltipCloseTimeout = gCurrentRealTimeTicks + 8000;
            gTooltipCursor = screenCoords;
        }
        else
        {
            gTooltipCursor = screenCoords;
            ResetTooltipNotShown();

            if (w == nullptr || gTooltipWidget.windowClassification != w->classification
                || gTooltipWidget.windowNumber != w->number || gTooltipWidget.widgetIndex != widgetIndex
                || !widgetIsVisible(*w, widgetIndex))
            {
                WindowTooltipClose();
            }

            if (gCurrentRealTimeTicks >= gTooltipCloseTimeout)
            {
                auto* windowMgr = GetWindowManager();
                windowMgr->CloseByClass(WindowClass::tooltip);
            }
        }
    }

#pragma endregion

    /**
     *
     *  rct2: 0x006ED990
     */
    void SetCursor(CursorID cursor_id)
    {
        assert(cursor_id != CursorID::undefined);
        if (_inputState == InputState::resizing)
        {
            cursor_id = CursorID::diagonalArrows;
        }
        ContextSetCurrentCursor(cursor_id);
    }

    /**
     *
     *  rct2: 0x006E876D
     */
    void InvalidateScroll()
    {
        auto* windowMgr = GetWindowManager();
        WindowBase* w = windowMgr->FindByNumber(gPressedWidget.windowClassification, gPressedWidget.windowNumber);
        if (w != nullptr)
        {
            // Reset to basic scroll
            w->scrolls[_currentScrollIndex].flags.unset(
                ScrollFlag::hScrollbarThumbPressed, ScrollFlag::hScrollbarLeftPressed, ScrollFlag::hScrollbarRightPressed,
                ScrollFlag::vScrollbarThumbPressed, ScrollFlag::vScrollbarUpPressed, ScrollFlag::vScrollbarDownPressed);
            windowMgr->InvalidateByNumber(gPressedWidget.windowClassification, gPressedWidget.windowNumber);
        }
    }

    /**
     * rct2: 0x00406C96
     */
    void StoreMouseInput(MouseState state, const ScreenCoordsXY& screenCoords)
    {
        uint32_t writeIndex = _mouseInputQueueWriteIndex;
        uint32_t nextWriteIndex = (writeIndex + 1) % std::size(_mouseInputQueue);

        // Check if the queue is full
        if (nextWriteIndex != _mouseInputQueueReadIndex)
        {
            RCTMouseData* item = &_mouseInputQueue[writeIndex];
            item->x = screenCoords.x;
            item->y = screenCoords.y;
            item->state = state;

            _mouseInputQueueWriteIndex = nextWriteIndex;
        }
    }

    void GameHandleEdgeScroll()
    {
        WindowBase* mainWindow;
        int32_t scrollX, scrollY;

        mainWindow = WindowGetMain();
        if (mainWindow == nullptr)
            return;
        if (mainWindow->flags.has(WindowFlag::noScrolling)
            || (gLegacyScene == LegacyScene::trackDesignsManager || gLegacyScene == LegacyScene::titleSequence))
            return;
        if (mainWindow->viewport == nullptr)
            return;
        if (!ContextHasFocus())
            return;

        scrollX = 0;
        scrollY = 0;

        // Scroll left / right
        const CursorState* cursorState = ContextGetCursorState();
        if (cursorState->position.x == 0)
            scrollX = -1;
        else if (cursorState->position.x >= ContextGetWidth() - 1)
            scrollX = 1;

        // Scroll up / down
        if (cursorState->position.y == 0)
            scrollY = -1;
        else if (cursorState->position.y >= ContextGetHeight() - 1)
            scrollY = 1;

        InputScrollViewport(ScreenCoordsXY(scrollX, scrollY));
    }

    void InputScrollViewport(const ScreenCoordsXY& scrollScreenCoords)
    {
        WindowBase* mainWindow = WindowGetMain();
        if (mainWindow == nullptr)
            return;

        Viewport* viewport = mainWindow->viewport;
        if (viewport == nullptr)
            return;

        const int32_t speed = Config::Get().general.edgeScrollingSpeed;

        int32_t multiplier = viewport->zoom.ApplyTo(speed);
        int32_t dx = scrollScreenCoords.x * multiplier;
        int32_t dy = scrollScreenCoords.y * multiplier;

        if (scrollScreenCoords.x != 0)
        {
            // Speed up scrolling horizontally when at the edge of the map
            // so that the speed is consistent with vertical edge scrolling.
            int32_t x = mainWindow->savedViewPos.x + viewport->ViewWidth() / 2 + dx;
            int32_t y = mainWindow->savedViewPos.y + viewport->ViewHeight() / 2;
            int32_t y_dy = mainWindow->savedViewPos.y + viewport->ViewHeight() / 2 + dy;

            auto mapCoord = ViewportPosToMapPos({ x, y }, 0, viewport->rotation);
            auto mapCoord_dy = ViewportPosToMapPos({ x, y_dy }, 0, viewport->rotation);

            // Check if we're crossing the boundary
            // Clamp to the map minimum value
            int32_t at_map_edge = 0;
            int32_t at_map_edge_dy = 0;
            if (mapCoord.x < kMapMinimumXY || mapCoord.y < kMapMinimumXY)
            {
                at_map_edge = 1;
            }
            if (mapCoord_dy.x < kMapMinimumXY || mapCoord_dy.y < kMapMinimumXY)
            {
                at_map_edge_dy = 1;
            }

            // Clamp to the map maximum value (scenario specific)
            auto mapSizeMinus2 = GetMapSizeMinus2();
            if (mapCoord.x > mapSizeMinus2.x || mapCoord.y > mapSizeMinus2.y)
            {
                at_map_edge = 1;
            }
            if (mapCoord_dy.x > mapSizeMinus2.x || mapCoord_dy.y > mapSizeMinus2.y)
            {
                at_map_edge_dy = 1;
            }

            // If we crossed the boundary, multiply the distance by 2
            if (at_map_edge && at_map_edge_dy)
            {
                dx *= 2;
            }

            mainWindow->savedViewPos.x += dx;
            gInputFlags.set(InputFlag::viewportScrolling);
        }
        if (scrollScreenCoords.y != 0)
        {
            mainWindow->savedViewPos.y += dy;
            gInputFlags.set(InputFlag::viewportScrolling);
        }
    }

    void InputScrollViewportSmooth(const ScreenCoordsXY& scrollScreenCoords, WindowBase* targetWindow)
    {
        if (targetWindow == nullptr)
        {
            return;
        }

        Viewport* viewport = targetWindow->viewport;
        if (viewport == nullptr)
        {
            return;
        }

        if (targetWindow->flags.has(WindowFlag::noScrolling))
        {
            return;
        }

        if (scrollScreenCoords.x == 0 && scrollScreenCoords.y == 0)
            return;

        // Apply smooth scrolling similar to mouse drag behavior
        // Use zoom-based scaling like mouse dragging does
        ScreenCoordsXY differentialCoords = scrollScreenCoords;

        // Apply zoom scaling (same logic as mouse drag)
        const bool posX = differentialCoords.x > 0;
        const bool posY = differentialCoords.y > 0;
        differentialCoords.x = (viewport->zoom + 1).ApplyTo(-std::abs(differentialCoords.x));
        differentialCoords.y = (viewport->zoom + 1).ApplyTo(-std::abs(differentialCoords.y));
        differentialCoords.x = posX ? -differentialCoords.x : differentialCoords.x;
        differentialCoords.y = posY ? -differentialCoords.y : differentialCoords.y;

        // Apply the movement (note: we don't invert for gamepad like mouse drag does)
        targetWindow->savedViewPos += differentialCoords;

        gInputFlags.set(InputFlag::viewportScrolling);
    }
} // namespace OpenRCT2
