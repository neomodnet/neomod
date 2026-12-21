// Copyright (c) 2024, kiwec, All rights reserved.
#include "LoudnessMeter.h"

#include "config.h"

#include "ConVar.h"
#include "Logging.h"

#include <cmath>

#ifdef MCENGINE_FEATURE_SOLOUD
#include "File.h"

#include "soloud_error.h"
#include "soloud_file.h"
#include "soloud_loudness.h"
#include "soloud_wavstream.h"
#elif defined(MCENGINE_FEATURE_BASS)
#include "BassManager.h"
#include "UniString.h"

#include <array>
#include <cassert>
#include <string>
#endif

#ifdef MCENGINE_FEATURE_SOLOUD
struct LoudnessMeter::Impl {
    Impl() {
        this->ws.setLooping(false);
        this->ws.setAutoStop(true);
    }
    SoLoud::WavStream ws{};
};

std::optional<f32> LoudnessMeter::measure(Mc::cstr_view path) {
    FILE *fp = File::fopen_c(path, "rb");
    if(!fp) {
        logIfCV(debug_snd, "Failed to open '{:s}' for loudness calc", path);
        return std::nullopt;
    }

    SoLoud::DiskFile df(fp);
    if(this->impl->ws.loadFile(&df) != SoLoud::SO_NO_ERROR) {
        logIfCV(debug_snd, "Failed to decode '{:s}' for loudness calc", path);
        return std::nullopt;
    }

    f32 integrated_loudness = 0.f;
    const SoLoud::result ret = SoLoud::Loudness::integratedLoudness(this->impl->ws, integrated_loudness);

    if(ret != SoLoud::SO_NO_ERROR || integrated_loudness == -HUGE_VAL) {
        debugLog("No loudness information available for '{:s}' {}", path,
                 ret != SoLoud::SO_NO_ERROR ? "(decode error)" : "(silent song?)");
        return std::nullopt;
    }
    return integrated_loudness;
}
#elif defined(MCENGINE_FEATURE_BASS)
struct LoudnessMeter::Impl {
    std::array<f32, 44100> buf{};
};

std::optional<f32> LoudnessMeter::measure(Mc::cstr_view path) {
    assert(BassManager::isLoaded() && "BASS's output is up");
    // decoding happens on the "no sound" device, which every BASS output keeps open
    BASS_SetDevice(0);
    BASS_SetConfig(BASS_CONFIG_UPDATETHREADS, 0);

    const std::string narrow{path};
    unsigned int flags = BASS_STREAM_DECODE | BASS_SAMPLE_MONO;
    HSTREAM decoder = 0;
    if constexpr(Env::cfg(OS::WINDOWS)) {
        const std::wstring wide = UniString::to_wide(narrow);
        decoder = BASS_StreamCreateFile(BASS_FILE_NAME, wide.c_str(), 0, 0, flags | BASS_UNICODE);
    } else {
        decoder = BASS_StreamCreateFile(BASS_FILE_NAME, narrow.c_str(), 0, 0, flags);
    }
    if(!decoder) {
        if(cv::debug_snd.getBool()) {
            BassManager::printBassError(fmt::format("BASS_StreamCreateFile({:s})", narrow), BASS_ErrorGetCode());
        }
        return std::nullopt;
    }

    auto loudness = BASS_Loudness_Start(decoder, BASS_LOUDNESS_INTEGRATED, 0);
    if(!loudness) {
        BassManager::printBassError("BASS_Loudness_Start()", BASS_ErrorGetCode());
        BASS_ChannelFree(decoder);
        return std::nullopt;
    }

    for(int res = 0; res >= 0;
        res = (int)BASS_ChannelGetData(decoder, this->impl->buf.data(), this->impl->buf.size())) {
    }

    BASS_ChannelFree(decoder);

    f32 integrated_loudness = 0.f;
    const bool succeeded = BASS_Loudness_GetLevel(loudness, BASS_LOUDNESS_INTEGRATED, &integrated_loudness);
    const int errc = succeeded ? 0 : BASS_ErrorGetCode();

    BASS_Loudness_Stop(loudness);

    if(!succeeded || integrated_loudness == -HUGE_VAL) {
        debugLog("No loudness information available for '{:s}' {}", narrow,
                 !succeeded ? BassManager::getErrorString(errc) : "(silent song?)");
        return std::nullopt;
    }
    return integrated_loudness;
}
#endif

LoudnessMeter::LoudnessMeter() : impl(std::make_unique<Impl>()) {}
LoudnessMeter::~LoudnessMeter() = default;
