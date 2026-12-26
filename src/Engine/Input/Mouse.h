// Copyright (c) 2015, PG & 2025, WH, All rights reserved.
#pragma once
#ifndef MOUSE_H
#define MOUSE_H

#include "InputDevice.h"
#include "noinclude.h"
#include "Registration.h"
#include "MouseListener.h"
#include "Rect.h"
#include "RingBuffer.h"
#include "Vectors.h"

#include <optional>
#include <vector>

// the engine's pointer, in two coordinate spaces: getRealPos() is window pixels; the app renders its own coordinate
// space into a viewport on the window (letterboxed, or scaled to fit or fill it) and getPos() is in that space
// (setAppViewport). raw input moves the pointer in app pixels, as if the app space were the display.
// the engine gui is laid out in window pixels, so the engine runs it inside a RealPosScope, where getPos() reports
// window pixels too. toWindow() is the way back from whichever space getPos() reports.
// the os mouse moves by its events, and is polled every update for the motion that has none. absolute pointers (pens,
// touch) override the os mouse for the frame they report in, so raw input and sensitivity never apply to them.
// update() replays the motion, buttons and wheel of the frame in order, and the keyboard events between them: whoever
// hears of a button or key finds the pointer where it was at that time.
// the os cursor policy is composed here as well: the app draws its own cursor, so the os cursor hides over the
// viewport (if the app shows the os cursor instead, it still hides where the os can't show it), and it can be confined
// there; an engine gui that needs the os cursor (the console) overrides both. its inputs are plain state, every
// update() ends by handing the result to the environment (applyCursorState).
class Mouse final : public InputDevice {
    NOCOPY_NOMOVE(Mouse)

   public:
    Mouse();
    ~Mouse() override;

    void reset() override;
    void draw() override;
    void update() override;

    void drawDebug();

    // event handling
    MC_UNREVOCABLE void addListener(MouseListener *mouseListener, bool insertOnTop = false);
    void removeListener(MouseListener *mouseListener);

    // input handling
    void onMotion(u64 timestamp, dvec2 rel, dvec2 pos);  // the os mouse, as consumeCursorPositionCache() reports it
    void onAbsoluteMotion(u64 timestamp, dvec2 pos);     // window pixels; an absolute pointer was at pos
    void onPosChange(dvec2 pos);  // the same, but it applies right away instead of in order with the other events
    void onWheelVertical(u64 timestamp, WheelDelta wheel);
    void onWheelHorizontal(u64 timestamp, WheelDelta wheel);
    void onButtonChange(ButtonEvent ev);

    // position/coordinate handling
    void setPos(vec2 pos);  // in the space getPos() reports; moves the virtual cursor, not the os one
    // viewport in window pixels (empty = the whole window), appSize is the app space drawn into it (empty = 1:1)
    void setAppViewport(const McRect &viewport, vec2 appSize = {});
    [[nodiscard]] McRect getAppViewport() const;
    // a position in the space getPos() reports, in window pixels
    [[nodiscard]] vec2 toWindow(vec2 pos) const;

    class RealPosScope {
        NOCOPY_NOMOVE(RealPosScope)
       public:
        RealPosScope() = delete;
        RealPosScope(Mouse *m);
        ~RealPosScope();

       private:
        Mouse *m;
        bool bPrevious;
    };

    // os cursor policy
    // the app draws its own cursor: the os cursor hides over the viewport. otherwise it still hides where the os can't
    // show it (Environment::canShowCursorAt), and the app draws its cursor there (env->isCursorVisible() is false)
    void setAppCursorHidden(bool hidden) { this->bAppCursorHidden = hidden; }
    // the os cursor is confined to the viewport
    void setAppCursorConfined(bool confined) { this->bAppCursorConfined = confined; }
    // an engine gui needs the os cursor: visible, unconfined, absolute
    void setOSCursorRequired(bool required) { this->bOSCursorRequired = required; }

    // raw (relative) input runs while the os cursor is hidden if the user wants it (mouse_raw_input) or an app
    // feature needs raw deltas regardless of the setting (fposu)
    void setRawInputOverride(bool forced) { this->bRawInputOverride = forced; }

    // state getters
    [[nodiscard]] constexpr forceinline vec2 getPos() const {
        return this->bRealPos ? vec2{this->vPosWithoutOffsets} : this->vPos;
    }
    [[nodiscard]] constexpr forceinline vec2 getRealPos() const { return this->vPosWithoutOffsets; }
    [[nodiscard]] constexpr forceinline vec2 getRawDelta() const { return this->vRawDelta; }

    [[nodiscard]] constexpr forceinline float getSensitivity() const { return this->fSensitivity; }

    // button state accessors
    [[nodiscard]] constexpr forceinline bool isLeftDown() const {
        return flags::has<MouseButtonFlags::MF_LEFT>(this->buttonsHeldMask);
    }
    [[nodiscard]] constexpr forceinline bool isMiddleDown() const {
        return flags::has<MouseButtonFlags::MF_MIDDLE>(this->buttonsHeldMask);
    }
    [[nodiscard]] constexpr forceinline bool isRightDown() const {
        return flags::has<MouseButtonFlags::MF_RIGHT>(this->buttonsHeldMask);
    }
    [[nodiscard]] constexpr forceinline bool isButton4Down() const {
        return flags::has<MouseButtonFlags::MF_X1>(this->buttonsHeldMask);
    }
    [[nodiscard]] constexpr forceinline bool isButton5Down() const {
        return flags::has<MouseButtonFlags::MF_X2>(this->buttonsHeldMask);
    }
    [[nodiscard]] constexpr forceinline MouseButtonFlags getHeldButtons() const { return this->buttonsHeldMask; }

    // buttons that went down during this frame's update (edge, not level; cleared every Mouse::update)
    [[nodiscard]] constexpr forceinline bool isLeftPressed() const {
        return flags::has<MouseButtonFlags::MF_LEFT>(this->buttonsPressedMask);
    }
    [[nodiscard]] constexpr forceinline bool isRightPressed() const {
        return flags::has<MouseButtonFlags::MF_RIGHT>(this->buttonsPressedMask);
    }
    [[nodiscard]] constexpr forceinline bool isMiddlePressed() const {
        return flags::has<MouseButtonFlags::MF_MIDDLE>(this->buttonsPressedMask);
    }

    [[nodiscard]] constexpr forceinline bool isRawInputWanted() const {
        return this->bIsRawInputDesired;
    }  // the user's setting, NOT the actual OS raw input state (see Environment::isOSMouseInputRaw)!

   private:
    // same as keyboard input,
    // mouse input events are only queued by the event handlers, then dispatched during Engine::onUpdate
    enum class Type : uint8_t { BUTTON, WHEELV, WHEELH, MOTION, ABSOLUTE_MOTION };

    struct FullEvent {
        u64 timestamp;
        Type type;
        ButtonEvent button{};
        WheelDelta wheel{};
        dvec2 rel{0.};
        dvec2 pos{0.};
    };

    Mc::RingBuffer<FullEvent> eventQueue;

    // absolute pointer samples: the latest from onPosChange, and the vRawDelta baseline (os motion resets it)
    std::optional<dvec2> newAbsolutePos;
    std::optional<dvec2> lastAbsolutePos;

    dvec2 lastUnreportedRel{0.};  // raw motion polled in the last update without any event for it

    void applyPos(dvec2 pos);  // window pixels
    void onButtonChange_internal(ButtonEvent &ev);

    // callbacks
    void onSensitivityChanged(float newSens);
    void onRawInputChanged(float newVal);

    [[nodiscard]] constexpr bool isCursorConfined() const {
        return this->bAppCursorConfined && !this->bOSCursorRequired;
    }

    // position state
    vec2 vPos{0.f};                 // app space
    dvec2 vPosWithoutOffsets{0.f};  // window pixels
    // movement delta in the current frame (up to the event being replayed, during update()), without consideration for
    // clipping or sensitivity, which is useful for fposu
    vec2 vRawDelta{0.f};

    McRect appViewport{};  // window pixels; empty = the whole window
    vec2 vAppScale{1.f};   // app pixels per window pixel

    // mode tracking
    bool bIsRawInputDesired{false};  // whether the user wants raw (relative) input
    bool bRawInputOverride{false};   // an app feature needs raw deltas (setRawInputOverride)
    bool bRealPos{false};            // getPos() and toWindow() bypass the viewport mapping (RealPosScope)
    float fSensitivity{1.0f};

    // os cursor policy inputs
    bool bAppCursorHidden{false};
    bool bAppCursorConfined{false};
    bool bOSCursorRequired{false};

    // button state (using our internal button index)
    MouseButtonFlags buttonsHeldMask{0};
    MouseButtonFlags buttonsPressedMask{0};

    // listeners
    std::vector<MouseListener *> listeners;
};

#endif
