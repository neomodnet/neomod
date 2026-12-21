// Copyright (c) 2014, PG, All rights reserved.
#include "Sound.h"

#include "ConVar.h"
#include "Environment.h"
#include "File.h"
#include "SyncMutex.h"
#include "ResourceManager.h"
#include "SoundBackend.h"
#include "SoundEngine.h"
#include "SString.h"
#include "Logging.h"
#include "Algorithms.h"

#include <memory>
#include <utility>

struct Sound::RebuildInfo {
    Sync::mutex changeMutex;
    std::string path;
};

Sound::Sound(SoundEngine &owner, std::string filepath, bool stream, bool overlayable, bool loop)
    : Resource(SOUND, std::move(filepath),
               /*doFilesystemExistenceCheck=*/false),  // we check filesystem status in async load
      owner(owner),
      bStream(stream),
      bIsLooped(loop),
      bIsOverlayable(overlayable),
      rebuildInfo(new RebuildInfo()) {}

Sound::~Sound() {
    this->destroy();
    this->owner.forget(this);
}

void Sound::initAsync() {
    std::string toLoad = this->takeRebuildPath();
    if(toLoad.empty()) toLoad = this->sFilePath;

    this->doPathFixup(toLoad);

    logIfCV(debug_rm, "Resource Manager: Loading {:s}", toLoad);

    // sanity check for malformed audio files
    const std::string fileExtensionLowerCase{SString::to_lower(env->getFileExtensionFromFilePath(toLoad))};

    if(toLoad.empty() || fileExtensionLowerCase.empty()) {
        this->bIgnored = true;
    } else if(!this->isValidAudioFile(toLoad, fileExtensionLowerCase)) {
        if(!cv::snd_force_load_unknown.getBool()) {
            debugLog("Sound: Ignoring malformed/corrupt .{:s} file {:s}", fileExtensionLowerCase, toLoad);
            this->bIgnored = true;
        } else {
            logIfCV(debug_snd,
                    "Sound: snd_force_load_unknown=true, loading what seems to be a malformed/corrupt .{:s} file "
                    "{:s}",
                    fileExtensionLowerCase, toLoad);
            this->bIgnored = false;
        }
    } else {
        this->bIgnored = false;
    }

    // this is technically racy, since sFilePath is not synchronized, and we are probably running async
    this->sFilePath = toLoad;

    if(this->bIgnored || this->isInterrupted()) return;
    this->source = this->owner.backend->load(*this);
    if(this->source) this->setAsyncReady(true);
}

void Sound::init() {
    if(this->source) this->setReady(true);
}

void Sound::destroy() {
    if(!this->isAsyncReady()) {
        this->interruptLoad();
    }

    this->source.reset();

    this->setReady(false);
    this->setAsyncReady(false);
    this->fLastPlayTime = 0.0;
    this->bIgnored = false;
}

std::string Sound::takeRebuildPath() {
    const Sync::scoped_lock lk(this->rebuildInfo->changeMutex);
    return std::exchange(this->rebuildInfo->path, {});
}

void Sound::rebuild(std::string_view newFilePath, bool async) {
    if(!newFilePath.empty()) {
        const Sync::scoped_lock lk(this->rebuildInfo->changeMutex);
        this->rebuildInfo->path = newFilePath;
    }

    resourceManager->reloadResource(this, async);
}

// quick heuristic to check if it's going to be worth loading the audio
bool Sound::isValidAudioFile(std::string_view filePath, std::string_view fileExt) {
    File testFile(filePath);

    if(!testFile.canRead()) return false;

    size_t fileSize = testFile.getFileSize();

    // account for larger flac header
    size_t minSize = fileExt == "flac" ? Mc::max<size_t>(cv::snd_file_min_size.getVal<size_t>(), 96)
                                       : cv::snd_file_min_size.getVal<size_t>();

    if(fileExt == "wav" || fileExt == "mp3" || fileExt == "ogg" || fileExt == "flac") {
        return fileSize >= minSize;
    }

    return false;  // don't let unsupported formats be read
}

void Sound::setPositionUS(u64 us) {
    if(this->isReady()) this->source->setPositionUS(us);
}

void Sound::setSpeed(float speed, bool preservePitch) {
    if(this->isReady()) this->source->setSpeed(Mc::clamp<float>(speed, 0.05f, 50.0f), preservePitch);
}

void Sound::setPitch(float pitch) {
    if(this->isReady()) this->source->setPitch(Mc::clamp<float>(pitch, 0.0f, 2.0f));
}

void Sound::setFrequency(float frequency) {
    if(this->isReady()) {
        this->source->setFrequency(frequency > 99.0f ? Mc::clamp<float>(frequency, 100.0f, 100000.0f) : 0.0f);
    }
}

void Sound::setPan(float pan) {
    if(this->isReady()) this->source->setPan(Mc::clamp<float>(pan, -1.0f, 1.0f));
}

void Sound::setLoop(bool loop) {
    if(!this->isReady()) return;
    this->bIsLooped = loop;
    this->source->setLoop(loop);
}

void Sound::setBaseVolume(float volume) {
    this->fBaseVolume = Mc::clamp<float>(volume, 0.0f, 2.0f);
    if(this->isReady()) this->source->setBaseVolume(this->fBaseVolume);
}

u64 Sound::getPositionUS() const { return this->isReady() ? this->source->getPositionUS() : 0; }
u64 Sound::getLengthUS() const { return this->isReady() ? this->source->getLengthUS() : 0; }
float Sound::getFrequency() const { return this->isReady() ? this->source->getFrequency() : 0.0f; }
float Sound::getPan() const { return this->isReady() ? this->source->getPan() : 0.0f; }
float Sound::getSpeed() const { return this->isReady() ? this->source->getSpeed() : 1.0f; }
float Sound::getPitch() const { return this->isReady() ? this->source->getPitch() : 1.0f; }
bool Sound::isPlaying() const { return this->isReady() && this->source->isPlaying(); }
bool Sound::isFinished() const { return this->isReady() && this->source->isFinished(); }
