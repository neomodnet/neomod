#pragma once
// Copyright (c) 2017, PG, All rights reserved.
#ifndef TEXTUREATLAS_H
#define TEXTUREATLAS_H

#include "Rect.h"
#include "Resource.h"
#include "types.h"
#include "UniquePtr.h"
#include <vector>

class Image;

class TextureAtlas final : public Resource {
    NOCOPY_NOMOVE(TextureAtlas)
   public:
    // should basically never need to be changed
    static constexpr const int ATLAS_PADDING{5};

    struct PackRect {
        int x, y, width, height;
        int id;  // user-defined identifier for tracking
    };

    TextureAtlas(int width = 512, int height = 512, bool filtering = false);
    ~TextureAtlas() override;

    // grows the atlas image, keeping its contents where they are; false if that failed
    [[nodiscard]] bool grow(int width, int height);

    // place RGBA pixels at specific coordinates (for use after packing).
    // once the atlas is loaded, they only show up after uploadPending()
    void putAt(int x, int y, int width, int height, const u8 *rgbaPixels);
    void uploadPending();

    // advanced skyline packing for efficient atlas utilization, into a width x height area
    static bool packRects(std::vector<PackRect> &rects, int width, int height);

    // calculate optimal atlas size for given rectangles
    static size_t calculateOptimalSize(const std::vector<PackRect> &rects, float targetOccupancy = 0.75f,
                                       size_t minSize = 256, size_t maxSize = 4096);

    [[nodiscard]] inline int getWidth() const { return this->iWidth; }
    [[nodiscard]] inline int getHeight() const { return this->iHeight; }
    [[nodiscard]] inline Image *getAtlasImage() const { return this->atlasImage.get(); }

    TextureAtlas *asTextureAtlas() final { return this; }
    [[nodiscard]] const TextureAtlas *asTextureAtlas() const final { return this; }

   private:
    struct Skyline {
        int x, y, width;
    };

    void init() override;
    void initAsync() override;
    void destroy() override;

    Mc::unique_ptr<Image> atlasImage;

    // placed since the last upload, the pixels packed one rect after the other
    std::vector<McIRect> pendingRects;
    std::vector<u8> pendingPixels;

    int iWidth;
    int iHeight;
};

#endif
