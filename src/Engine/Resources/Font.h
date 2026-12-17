//========== Copyright (c) 2015, PG & 2025, WH, All rights reserved. ============//
//
// Purpose:		freetype font wrapper with unicode support
//
// $NoKeywords: $fnt
//===============================================================================//

#pragma once
#ifndef FONT_H
#define FONT_H

#include "Resource.h"
#include "StaticPImpl.h"
#include "Color.h"

#include <vector>
#include <optional>
#include <span>
#include <string>

class Graphics;
class OpenGLInterface;
class ModernGraphicsShared;
class NullGraphics;
struct TextFX;

struct McFontImpl;
class McFont final : public Resource {
    NOCOPY_NOMOVE(McFont)
   private:
    friend Graphics;
    friend OpenGLInterface;
    friend ModernGraphicsShared;
    friend NullGraphics;
    void drawString(std::string_view text, std::optional<TextFX> effects);

   public:
    McFont(std::string filepath, int fontSize = 16, bool antialiasing = true, int fontDPI = 96);
    McFont(std::string filepath, const std::span<const char32_t> &characters, int fontSize = 16,
           bool antialiasing = true, int fontDPI = 96);
    ~McFont() override;

    // called once on engine startup
    static bool initSharedResources();

    // adds a font file as a fallback for every font, also for glyphs that were missing until now.
    // false if it can't be loaded
    static bool addFallbackFont(const std::string &fontPath);

    // whether any fallback font (bundled, system or added) has the glyph
    [[nodiscard]] static bool fallbacksHaveGlyph(char32_t ch);

    // called on engine shutdown to clean up freetype/shared fallback fonts
    static void cleanupSharedResources();

    void setSize(int fontSize);
    void setDPI(int dpi);
    void setHeight(float height);

    [[nodiscard]] int getSize() const;
    [[nodiscard]] int getDPI() const;
    [[nodiscard]] float getHeight() const;  // precomputed average height (fast)

    [[nodiscard]] float getGlyphWidth(char32_t character) const;
    [[nodiscard]] float getGlyphHeight(char32_t character) const;
    [[nodiscard]] float getStringWidth(std::string_view text) const;
    [[nodiscard]] float getStringHeight(std::string_view text) const;

    // return "text" broken up into a vector of strings which are wrapped at word boundaries, with each fitting within max_width
    [[nodiscard]] std::vector<std::string> wrap(std::string_view text, f64 max_width) const;

    // return the byte offset of the codepoint boundary in "text" nearest to x (pixels from the start of the text), i.e.
    // where a caret goes for a pointer at x: the boundary after a glyph is taken once x is past that glyph's midpoint
    [[nodiscard]] uSz hitTest(std::string_view text, float x) const;
    // return the byte offset of the codepoint whose glyph is under x (left of the text: the first one, right of it: the
    // last one), i.e. the character a press at x points at
    [[nodiscard]] uSz hitTestGlyph(std::string_view text, float x) const;

    // return a representation of "text" which fits within max_width, possibly truncated with ... appended
    [[nodiscard]] std::string ellipsize(std::string text, f64 max_width) const;

   public:
    McFont *asFont() override { return this; }
    [[nodiscard]] const McFont *asFont() const override { return this; }

    // debug convar
    void drawDebug() const;
    bool m_bDebugDrawAtlas{false};

    // debug manual
    void drawTextureAtlas() const;

   protected:
    void init() override;
    void initAsync() override;
    void destroy() override;

   private:
    friend struct McFontImpl;
    StaticPImpl<McFontImpl, sizeof(void *) == 8 ? 1000 : 768> pImpl;
};

#endif
