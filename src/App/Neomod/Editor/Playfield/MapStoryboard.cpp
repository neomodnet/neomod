// Copyright (c) 2026, WH, All rights reserved.
#include "MapStoryboard.h"

#include "Clock.h"
#include "DatabaseBeatmap.h"
#include "DirectoryWatcher.h"
#include "Document.h"
#include "Environment.h"
#include "Logging.h"
#include "SString.h"

#include <optional>
#include <utility>

void MapStoryboard::update(const Clock &clock, const Document &document) {
    const DatabaseBeatmap &map = *clock.getMap();
    if(map.getFolder() != this->folder) {
        this->clear();
        this->folder = map.getFolder();
        this->folderWatch = directoryWatcher->watch_directory(this->folder, [this](const FileChangeEvent &ev) {
            if(SString::to_lower(Environment::getFileExtensionFromFilePath(ev.path)) == "osb") this->osbChanged = true;
        });
    }

    bool changed = std::exchange(this->osbChanged, false);
    if(!this->source || document.getRevision() != this->revision) {
        // a step that only touched objects and breaks can't have changed it
        const auto &patched = document.getPatched();
        if(!this->source || !patched || patched->from != this->revision) {
            auto extracted = Storyboard::extractFrom(document.getFile());
            if(!this->source || *extracted != *this->source) {
                this->source = std::move(extracted);
                changed = true;
            }
        }
        this->revision = document.getRevision();
    }
    if(changed) this->loader.start(map, this->source, Storyboard::Load::SAMPLES, Lane::Foreground);

    if(auto loaded = this->loader.finish()) {
        this->storyboard = std::move(*loaded);
        debugLog("editor storyboard: {} sprites, {} samples", this->storyboard ? this->storyboard->getNumSprites() : 0,
                 this->storyboard ? this->storyboard->getNumSamples() : 0);
    }
    if(this->storyboard) this->storyboard->update(clock.getTime(), true, clock.isSeekFrame());
}

void MapStoryboard::clear() {
    if(this->folder.empty()) return;
    this->loader.cancel();
    this->storyboard.reset();
    this->folderWatch.reset();
    this->folder.clear();
    this->osbChanged = false;
    this->source.reset();
}
