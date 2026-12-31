#pragma once
// Copyright (c) 2026, WH, All rights reserved.
#include "Registration.h"
#include "Storyboard.h"
#include "noinclude.h"
#include "types.h"
#include "UniquePtr.h"

#include <memory>
#include <string>
#include <vector>

class Clock;
class Document;

// the storyboard of the shown map, at the editor time. it's loaded again when its lines in the document or an .osb file
// in the map folder change, and the old one stays until the new one is ready
class MapStoryboard {
    NOCOPY_NOMOVE(MapStoryboard)
   public:
    MapStoryboard() = default;
    ~MapStoryboard() = default;

    // once a frame while it's shown, after the clock update
    void update(const Clock &clock, const Document &document);
    // unloads it until the next update()
    void clear();
    // null while there's none
    [[nodiscard]] Storyboard *get() const { return this->storyboard.get(); }

   private:
    StoryboardLoader loader;
    Mc::unique_ptr<Storyboard> storyboard;
    std::string folder;  // the one being watched
    Mc::Registration folderWatch;
    bool osbChanged{false};
    std::shared_ptr<const std::vector<u8>> source;  // see Storyboard::extractFrom()
    u32 revision{0};                                // the document revision it's from
};
