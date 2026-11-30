/*****************************************************************************
 * Copyright (c) 2014-2026 OpenRCT2 developers
 *
 * For a complete list of all authors, please refer to contributors.md
 * Interested in contributing? Visit https://github.com/OpenRCT2/OpenRCT2
 *
 * OpenRCT2 is licensed under the GNU General Public License version 3.
 *****************************************************************************/

#pragma once

#include <cstdint>
#include <openrct2/interface/ScreenCoords.hpp>
#include <optional>

namespace OpenRCT2
{
    enum class MouseState : uint32_t
    {
        released,
        leftPress,
        leftRelease,
        rightPress,
        rightRelease,
    };

    using WidgetIndex = uint16_t;

    struct WindowBase;

    extern ScreenCoordsXY gInputDragLast;

    void InputWindowPositionBegin(WindowBase& w, WidgetIndex widgetIndex, const ScreenCoordsXY& screenCoords);
    void GameHandleInput();
    void GameHandleEdgeScroll();

    void StoreMouseInput(MouseState state, const ScreenCoordsXY& screenCoords);

    // Cancel an in-progress one-finger touch pan or pending viewport tap, and
    // suppress further touch panning until InputResumeTouchPan() is called.
    void InputCancelTouchPan();
    void InputResumeTouchPan();
    // Drop leftover pan/drag origins so a new first finger starts cleanly.
    void InputResetTouchPanForNewFinger();
    // True when a one-finger press on a viewport is pending as a tap (eligible to become a long-press).
    bool InputTouchLongPressEligible();
    // Touch ghost placement: screen position of a parked (waiting for confirm) ghost, and its actions.
    std::optional<ScreenCoordsXY> InputTouchGhostParkedPos();
    void InputTouchGhostConfirm();
    void InputTouchGhostDiscard();
    void InputTouchGhostNudgeHeight(int32_t steps);
    // Touch path strokes: whether a finger is dragging the ghost / a ghost is parked, and a serial that
    // changes whenever a new stroke starts (fresh press, tap elsewhere, confirm, discard).
    bool InputTouchGhostIsDragging();
    bool InputTouchGhostIsParked();
    uint32_t InputTouchStrokeSerial();

    // Set once any touch input has been seen this session.
    extern bool gTouchInputUsed;
    // When set, the next touch is delivered as a right click and the mode resets.
    extern bool gTouchRightClickMode;
    // Keep toggle: new windows do not auto-close the ones already open (same as holding Shift).
    extern bool gTouchKeepWindows;
    // Diagnostic log (rct-touch-input.log next to the exe).
    void TouchDebugLog(const char* fmt, ...);
    extern bool gTouchOneShotRightClick;

    void InputScrollViewport(const ScreenCoordsXY& screenCoords);
    void InputScrollViewportSmooth(const ScreenCoordsXY& screenCoords);
    void InputScrollViewportSmooth(const ScreenCoordsXY& screenCoords, WindowBase* targetWindow);
} // namespace OpenRCT2
