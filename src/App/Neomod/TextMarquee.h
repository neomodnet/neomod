#pragma once
// Copyright (c) 2026, kiwec, All rights reserved.
#include "Delegate.h"
#include "types.h"

#include <string>
#include <string_view>

class TextMarquee {
   public:
    enum class Mode : u8 {
        REST,
        ONCE,
        LOOP,
    };

    using DrawText = SA::delegate<void(f32 x, f32 alpha)>;

    // draw text from x without going past right
    void draw(std::string_view text, f32 textWidth, f32 x, f32 right, Mode mode, DrawText drawText);

   private:
    std::string text;
    f64 startTime{0.};
    bool resting{false};
};
