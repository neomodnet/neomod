#pragma once
// Copyright (c) 2024, kiwec, All rights reserved.
#include "BaseEnvironment.h"
#include "CStrView.h"
#include "noinclude.h"
#include "types.h"
#include "UniquePtr.h"

#include <optional>

// measures the integrated loudness (EBU R128) of audio files, on the thread that asks. it keeps its decoder between
// files, so a thread that measures many keeps one
class LoudnessMeter {
    NOCOPY_NOMOVE(LoudnessMeter)
   public:
    // a build without neoloud decodes through BASS, which needs its output: measuring has to stop around output changes
    // then (see SoundEngine::addDeviceChangeListener())
    static constexpr bool NEEDS_OUTPUT = !Env::cfg(AUD::SOLOUD);

    LoudnessMeter();
    ~LoudnessMeter();

    // in LUFS, nothing if the file couldn't be decoded or is silent
    [[nodiscard]] std::optional<f32> measure(Mc::cstr_view path);

   private:
    struct Impl;
    Mc::unique_ptr<Impl> impl;
};
