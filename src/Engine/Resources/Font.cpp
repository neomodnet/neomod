//========== Copyright (c) 2015, PG & 2025, WH, All rights reserved. ============//
//
// Purpose:		freetype font wrapper with unicode support
//
// $NoKeywords: $fnt
//===============================================================================//

#include "Font.h"

#include "ContainerRanges.h"
#include "ConVar.h"
#include "Engine.h"
#include "File.h"
#include "FsPath.h"
#include "FontTypeMap.h"
#include "Mouse.h"
#include "ResourceManager.h"
#include "SString.h"
#include "VertexArrayObject.h"
#include "TextureAtlas.h"
#include "Logging.h"
#include "Environment.h"
#include "Paths.h"
#include "Image.h"
#include "Hashing.h"
#include "Matrices.h"
#include "Graphics.h"
#include "Shader.h"
#include "Thread.h"
#include "UniString.h"
#include "Algorithms.h"
#include "UniquePtr.h"
#include "Vectors.h"

#include <array>
#include <cstddef>
#include <filesystem>
#include <numeric>
#include <system_error>
#include <utility>
#include <cassert>
#include <cmath>
#include <vector>

#include <freetype/freetype.h>
#include <freetype/ftbitmap.h>
#include <freetype/ftglyph.h>
#include <freetype/ftoutln.h>
#include <freetype/fttrigon.h>
#include <ft2build.h>

// TODO: use fontconfig on linux?
#ifdef _WIN32
#include "WinDebloatDefs.h"
// for the system fallback lookup
#undef NOGDI
#undef NOTEXTMETRIC
#include <windows.h>
#include <dwrite.h>

#include "dynutils.h"

#include <initializer_list>
#endif

// temp (hopefully) debug convar
namespace cv {
static ConVar r_debug_drawstring_fallback("r_debug_drawstring_fallback", false, CLIENT);
}

namespace {  // static namespace

// constants for atlas generation and rendering
constexpr const float ATLAS_OCCUPANCY_TARGET{0.75f};  // target atlas occupancy before resize

// the ASCII characters + initial characters are packed into a static region at the top of the atlas,
// dynamically loaded glyphs go below it in fixed-size slots (not packed).
// the atlas starts out with one row of slots and grows when they run out, up to MAX_ATLAS_SIZE in both dimensions;
// only then are the least recently used glyphs evicted
constexpr const size_t MIN_ATLAS_SIZE{256};
constexpr const size_t MAX_ATLAS_SIZE{4096};

// how thick an outline can get, in atlas pixels: the outlines of two neighbors in the atlas have to stay apart
constexpr const int MAX_OUTLINE_PX{(TextureAtlas::ATLAS_PADDING - 1) / 2};

constexpr const char32_t UNKNOWN_CHAR{U'?'};  // ASCII '?'

// Unicode Default_Ignorable_Code_Point, without the Hangul fillers that fonts draw as blank spacing glyphs
constexpr const std::array<std::pair<char32_t, char32_t>, 14> DEFAULT_IGNORABLES{{
    {0x00AD, 0x00AD},
    {0x034F, 0x034F},
    {0x061C, 0x061C},
    {0x17B4, 0x17B5},
    {0x180B, 0x180F},
    {0x200B, 0x200F},
    {0x202A, 0x202E},
    {0x2060, 0x206F},
    {0xFE00, 0xFE0F},
    {0xFEFF, 0xFEFF},
    {0xFFF0, 0xFFF8},
    {0x1BCA0, 0x1BCA3},
    {0x1D173, 0x1D17A},
    {0xE0000, 0xE0FFF},
}};

// other shared-across-instances things
struct FallbackFont {
    std::string fontPath;
    FT_Face face;
};

// global shared freetype resources
FT_Library s_sharedFtLibrary{nullptr};
std::vector<FallbackFont> s_sharedFallbackFonts;
Hash::flat::set<char32_t> s_sharedFallbackFaceBlacklist;
FT_Face s_sharedEmojiFace{nullptr};

bool s_sharedFtLibraryInitialized{false};
bool s_sharedFallbacksInitialized{false};

// glyph vertex layout, decided once in McFont::initSharedResources(): quads where the renderer draws them through an
// index buffer (GL, SDL_gpu), pre-expanded triangles where the backend would expand every quad at submit time (DX11)
size_t s_vertsPerGlyph{4};
DrawPrimitive s_glyphPrimitive{DrawPrimitive::QUADS};

// face size tracking to avoid redundant setFaceSize calls
struct LastSizedFTFace {
    FT_Face face{nullptr};
    int size{0};
    int dpi{0};
    [[nodiscard]] inline bool operator==(const LastSizedFTFace &) const = default;
} s_lastSizedFace{};

// one face per font file, shared by every font and fallback entry using that path
// (each sizes it before use, see setFaceSize).
// we map the file ourselves because freetype can't open non-ascii paths on windows
struct SharedFace {
    NOCOPY_NOMOVE(SharedFace)
   public:
    explicit SharedFace(Mc::cstr_view path) : file(path) {
        const Mc::span<const u8> bytes = this->file.data();
        if(bytes.empty() || !std::in_range<FT_Long>(bytes.size()) ||
           FT_New_Memory_Face(s_sharedFtLibrary, bytes.data(), static_cast<FT_Long>(bytes.size()), 0, &this->face)) {
            return;
        }
        if(FT_Select_Charmap(this->face, FT_ENCODING_UNICODE)) {
            FT_Done_Face(this->face);
            this->face = nullptr;
        }
    }
    ~SharedFace() {
        if(!this->face) return;
        // a face opened later could get the same address
        if(s_lastSizedFace.face == this->face) s_lastSizedFace = {};
        FT_Done_Face(this->face);
    }

    MappedFile file;
    FT_Face face{nullptr};
    u32 refs{0};
};

// keyed by path, main thread only (like the rest of the shared freetype state)
Hash::stable_stringmap<SharedFace> s_sharedFaces;

// returns the face for the font file at path, opening it on first use; nullptr if it can't be loaded.
// every face returned has to be given back with releaseFace(path)
FT_Face acquireFace(const std::string &path) {
    assert(McThread::is_main_thread() && "fonts share freetype faces, so they load on the main thread");

    const auto it = s_sharedFaces.try_emplace(path, path).first;
    if(!it->second.face) {
        s_sharedFaces.erase(it);
        return nullptr;
    }
    it->second.refs++;
    return it->second.face;
}

// closes the face once nothing uses it anymore
void releaseFace(const std::string &path) {
    const auto it = s_sharedFaces.find(path);
    assert(it != s_sharedFaces.end());
    if(--it->second.refs == 0) s_sharedFaces.erase(it);
}

// text without effects, and with them (shadow/outline in a single pass)
Shader *s_textShader{nullptr};
Shader *s_textFXShader{nullptr};
bool s_textShadersBroken{false};

// dst = max(dst, bilinear samples between two rows), with the weights of the 4 texels in 1/256.
// on its own because compilers only vectorize it like this
void maxSampledRow(u8 *dst, const u8 *row0, const u8 *row1, sSz width, std::array<u16, 4> weights) {
    for(sSz i = 0; i < width; i++) {
        const u16 sample =
            row0[i] * weights[0] + row0[i + 1] * weights[1] + row1[i] * weights[2] + row1[i + 1] * weights[3] + 128;
        dst[i] = Mc::max(dst[i], static_cast<u8>(sample >> 8));
    }
}

class TextVAO final : public VertexArrayObject {
    MOVECONSTRUCTONLY(TextVAO)
   public:
    constexpr TextVAO(DrawPrimitive primitive = DrawPrimitive{2} /* TRIANGLES */,
                      DrawUsageType usage = DrawUsageType{0} /* STATIC */, bool keepInSystemMemory = false)
        : VertexArrayObject(primitive, usage, keepInSystemMemory) {}
    ~TextVAO() override = default;
    friend McFontImpl;
};

}  // namespace

// implementation details for each McFont object
struct McFontImpl final {
    NOCOPY_NOMOVE(McFontImpl);
    McFont *m_parent;

   public:
    // Internal data structures and state
    struct GLYPH_METRICS {
        FT_Face face{nullptr};  // source font face (nullptr if glyph not supported)
        unsigned int uvPixelsX{0}, uvPixelsY{0};
        unsigned int sizePixelsX{0}, sizePixelsY{0};
        int left{0}, top{0}, width{0}, rows{0};
        float advance_x{0.f};
        bool inAtlas{false};  // whether UV coordinates are valid (glyph is rendered in atlas)
        bool isColor{false};  // color bitmap glyph (e.g. emoji from CBDT font)
        bool missing{false};  // UNKNOWN_CHAR glyph copy, since no font had it
        int dynamicSlot{-1};  // index into m_dynamicSlots while the glyph is in one
    };

    // texture atlas dynamic slot management
    struct DynamicSlot {
        int x, y;            // position in atlas
        char32_t character;  // character in this slot (0 if empty)
        uint64_t lastUsed;   // for LRU eviction
        bool occupied;
    };

    std::string m_sActualFilePath;

    std::vector<char32_t> m_vInitialGlyphs;
    Hash::flat::map<char32_t, Mc::unique_ptr<GLYPH_METRICS>> m_mGlyphMetrics;

    Mc::unique_ptr<TextureAtlas> m_textureAtlas{nullptr};

    // geometry of the string being drawn (color glyphs separately, they're drawn untinted)
    TextVAO m_vao{s_glyphPrimitive, DrawUsageType::DYNAMIC};
    TextVAO m_emojiVao{s_glyphPrimitive, DrawUsageType::DYNAMIC};

    FT_Face m_ftFace{nullptr};  // primary font face (shared with every font loaded from the same file)

    int m_iFontSize;
    int m_iFontDPI;
    float m_fHeight{1.0f};
    GLYPH_METRICS m_errorGlyph{.face = nullptr,
                               .uvPixelsX = 10,
                               .uvPixelsY = 1,
                               .sizePixelsX = 1,
                               .sizePixelsY = 0,
                               .left = 0,
                               .top = 10,
                               .width = 10,
                               .rows = 1,
                               .advance_x = 0,
                               .inAtlas = true,
                               .isColor = false};

    // dynamic atlas management
    int m_staticRegionHeight{0};  // height of statically packed region
    int m_dynamicRegionY{0};      // Y coordinate where dynamic region starts
    std::vector<DynamicSlot> m_dynamicSlots;
    uint64_t m_currentAtlasTime{0};  // for LRU tracking
    bool m_bAtlasNeedsReload{false};  // flag to batch atlas reloads

    bool m_bAntialiasing;
    bool m_bHeightManuallySet{false};

    // should we look for fallbacks for this specific font face
    bool m_bTryFindFallbacks;

   public:
    McFontImpl(McFont *parent, int fontSize, bool antialiasing, int fontDPI);
    McFontImpl(McFont *parent, const Mc::span<const char32_t> &characters, int fontSize, bool antialiasing,
               int fontDPI);

    ~McFontImpl() { destroy(); }

    void init();
    void initAsync();
    void destroy();

    // Main string drawing functions
    void drawString(std::string_view text, std::optional<TextFX> effects = std::nullopt);

    [[nodiscard]] float getGlyphWidth(char32_t character) const;
    [[nodiscard]] float getGlyphHeight(char32_t character) const;
    [[nodiscard]] float getStringWidth(std::string_view text) const;
    [[nodiscard]] float getStringHeight(std::string_view text) const;

    // Public util
    [[nodiscard]] std::vector<std::string> wrap(std::string_view text, f64 max_width) const;
    [[nodiscard]] uSz hitTest(std::string_view text, float x) const;
    [[nodiscard]] uSz hitTestGlyph(std::string_view text, float x) const;
    [[nodiscard]] std::string ellipsize(std::string text, f64 max_width) const;

   private:
    // Internal helper methods below here

    // drawString helpers
    void drawStringShadered(const TextFX &effects);
    void drawStringPlain(std::optional<TextFX> effects, bool useShader);

    // atlas management methods
    // returns -1 if there is no slot to be had
    int allocateDynamicSlot(char32_t ch);

    void markSlotUsed(const GLYPH_METRICS &gm);

    // adds the slots for the part of the dynamic region the atlas didn't cover at its old size
    void addDynamicSlots(int oldWidth, int oldHeight);

    // doubles the atlas height (then width); false if it's at its maximum size or out of memory
    bool growAtlas();

    // consolidated glyph processing methods

    [[nodiscard]] const GLYPH_METRICS &getGlyphMetrics(char32_t ch) const;

    // if existingFace is not nullptr, we had metrics already for this glyph (evicted)
    bool loadGlyphDynamic(char32_t ch, FT_Face existingFace);
    bool loadGlyphMetrics(char32_t ch);

    // loads glyph from face (at this font's size) and converts to bitmap. Returns nullptr on failure.
    // if storeMetrics is true, stores metrics in m_mGlyphMetrics[ch].
    // caller is responsible for calling FT_Done_Glyph on returned glyph.
    FT_BitmapGlyph loadBitmapGlyph(char32_t ch, FT_Face face, bool storeMetrics);

    // renders bitmap to atlas at specified position. updates UV coords and sets inAtlas.
    // handles grayscale->white+alpha, BGRA->RGBA conversion, and color bitmap downscaling.
    void renderBitmapToAtlas(char32_t ch, int x, int y, const FT_Bitmap &bitmap, bool isDynamicSlot);

    // renders a glyph that isn't in color: coverage in the alpha channel, its outline at getOutlinePx() in red and at
    // MAX_OUTLINE_PX in green. a thickness in between is interpolated when drawing
    void renderGlyphWithOutline(int x, int y, int width, int height, const u8 *coverage, sSz stride);

    // for initial glyphs, packed
    bool initializeAtlas();

    // fallback font management
    FT_Face getFontFaceForGlyph(char32_t ch);

    // appends a glyph quad/tri to the given vertex/texcoord buffers.
    // expandRight/expandDown extend the quad into atlas padding for shadow/outline visibility.
    void buildGlyphGeometry(std::vector<vec3> &vertsOut, std::vector<vec2> &texcoordsOut, const GLYPH_METRICS &gm,
                            float advanceX, float expandLeft = 0.f, float expandRight = 0.f, float expandUp = 0.f,
                            float expandDown = 0.f);

    // builds the string's geometry into m_vao and m_emojiVao
    void buildStringGeometry(std::string_view text, float expandLeft = 0.f, float expandRight = 0.f,
                             float expandUp = 0.f, float expandDown = 0.f);

    static Mc::unique_ptr<Channel[]> unpackMonoBitmap(const FT_Bitmap &bitmap);

    // helper to set font size on any face for this font instance
    void setFaceSize(FT_Face face);

    // thickness of a 1 px outline (at 96 DPI) in atlas pixels
    [[nodiscard]] inline float getOutlinePx() const {
        return Mc::min(static_cast<float>(m_iFontDPI) / 96.f, static_cast<float>(MAX_OUTLINE_PX));
    }

    [[nodiscard]] inline int getDynSlotSize() const {
        // pixel em size (ceiling) + padding on each side
        return (((m_iFontSize + 2 /* idk, some fudge to make this work for small fonts */) * m_iFontDPI) + 71) / 72 +
               (2 * TextureAtlas::ATLAS_PADDING);
    }
};

////////////////////////////////////////////////////////////////////////////////////
// Public passthroughs start
////////////////////////////////////////////////////////////////////////////////////

McFont::McFont(std::string filepath, int fontSize, bool antialiasing, int fontDPI)
    : Resource(FONT, std::move(filepath), /*doFilesystemExistenceCheck=*/false),
      pImpl(this, fontSize, antialiasing, fontDPI) {}

McFont::McFont(std::string filepath, const Mc::span<const char32_t> &characters, int fontSize, bool antialiasing,
               int fontDPI)
    : Resource(FONT, std::move(filepath), /*doFilesystemExistenceCheck=*/false),
      pImpl(this, characters, fontSize, antialiasing, fontDPI) {}

McFont::~McFont() { destroy(); }

void McFont::init() { pImpl->init(); }
void McFont::initAsync() { pImpl->initAsync(); }
void McFont::destroy() { pImpl->destroy(); }

void McFont::setSize(int fontSize) { pImpl->m_iFontSize = fontSize; }
void McFont::setDPI(int dpi) { pImpl->m_iFontDPI = dpi; }
void McFont::setHeight(float height) {
    pImpl->m_fHeight = height;
    pImpl->m_bHeightManuallySet = true;
}

int McFont::getSize() const { return pImpl->m_iFontSize; }
int McFont::getDPI() const { return pImpl->m_iFontDPI; }
float McFont::getHeight() const { return pImpl->m_fHeight; }

void McFont::drawString(std::string_view text, std::optional<TextFX> effects) {
    return pImpl->drawString(text, effects);
}

float McFont::getGlyphWidth(char32_t character) const { return pImpl->getGlyphWidth(character); }
float McFont::getGlyphHeight(char32_t character) const { return pImpl->getGlyphHeight(character); }
float McFont::getStringWidth(std::string_view text) const { return pImpl->getStringWidth(text); }
float McFont::getStringHeight(std::string_view text) const { return pImpl->getStringHeight(text); }
std::vector<std::string> McFont::wrap(std::string_view text, f64 max_width) const {
    return pImpl->wrap(text, max_width);
}
uSz McFont::hitTest(std::string_view text, float x) const { return pImpl->hitTest(text, x); }
uSz McFont::hitTestGlyph(std::string_view text, float x) const { return pImpl->hitTestGlyph(text, x); }
std::string McFont::ellipsize(std::string text, f64 max_width) const {
    return pImpl->ellipsize(std::move(text), max_width);
}
////////////////////////////////////////////////////////////////////////////////////
// Public passthroughs end, implementation begins
////////////////////////////////////////////////////////////////////////////////////

McFontImpl::McFontImpl(McFont *parent, int fontSize, bool antialiasing, int fontDPI)
    : McFontImpl(parent, {}, fontSize, antialiasing, fontDPI) {
    // initialize with basic ASCII, load the rest as needed
    m_vInitialGlyphs.resize(96);
    std::iota(m_vInitialGlyphs.begin(), m_vInitialGlyphs.end(), 32);
    m_bTryFindFallbacks = true;
}

// don't try to find fallbacks if we had an explicitly-passed character set on construction
McFontImpl::McFontImpl(McFont *parent, const Mc::span<const char32_t> &characters, int fontSize, bool antialiasing,
                       int fontDPI)
    : m_parent(parent),
      m_vInitialGlyphs(characters.begin(), characters.end()),
      m_iFontSize(fontSize),
      m_iFontDPI(fontDPI),
      m_bAntialiasing(antialiasing),
      m_bTryFindFallbacks(false) {}

void McFontImpl::init() {
    if(!m_parent->isAsyncReady()) return;  // failed

    // finalize atlas texture
    resourceManager->loadResource(m_textureAtlas.get());

    m_parent->setReady(true);
}

void McFontImpl::initAsync() {
    // find best font
    if(m_sActualFilePath.empty()) {
        std::string candidate = m_parent->sFilePath;
        SString::to_lower(candidate);
        // if it already ends with a font extension, use it directly
        if((candidate.ends_with(".woff2") || candidate.ends_with(".woff") || candidate.ends_with(".ttf") ||
            candidate.ends_with(".otf")) &&
           Environment::fileExists(candidate)) {
            m_sActualFilePath = candidate;
        } else {
            for(const auto &ext : std::array{".woff2"s, ".woff"s, ".ttf"s, ".otf"s}) {
                candidate = m_parent->sFilePath + ext;
                if(Environment::fileExists(candidate)) {
                    m_sActualFilePath = candidate;
                    m_parent->sFilePath = m_sActualFilePath;
                    break;
                }
            }
        }
    }
    if(m_sActualFilePath.empty()) {
        debugLog("Could not find font {}!", m_parent->sFilePath);
        return;
    }
    debugLog("Loading font: {:s}", m_sActualFilePath);
    assert(s_sharedFtLibraryInitialized);
    assert(s_sharedFallbacksInitialized);

    m_ftFace = acquireFace(m_sActualFilePath);
    if(!m_ftFace) {
        engine->showMessageError("Font Error", "Couldn't load font file!");
        return;
    }

    m_mGlyphMetrics.reserve(m_vInitialGlyphs.size());
    // load metrics for all initial glyphs
    for(char32_t ch : m_vInitialGlyphs) {
        loadGlyphMetrics(ch);
    }

    // create+pack initial atlas and render all glyphs
    if(!initializeAtlas()) return;

    // precalculate average/max ASCII glyph height (unless it was already set manually)
    if(!m_bHeightManuallySet && m_fHeight > 0.f) {
        m_fHeight = 0.0f;
        for(int i = 32; i < 128; i++) {
            const int curHeight = getGlyphMetrics(static_cast<char32_t>(i)).top;
            m_fHeight = Mc::max(m_fHeight, static_cast<float>(curHeight));
        }
    }

    m_parent->setAsyncReady(true);
}

void McFontImpl::destroy() {
    // only clean up per-instance resources (our reference to the primary font face, and the atlas)
    // shared resources are cleaned up separately via cleanupSharedResources()

    if(m_ftFace) {
        releaseFace(m_sActualFilePath);
        m_ftFace = nullptr;
    }
    m_mGlyphMetrics.clear();
    m_dynamicSlots.clear();

    if(!m_bHeightManuallySet) {
        m_fHeight = 1.0f;
    }

    m_bAtlasNeedsReload = false;
}

void McFontImpl::drawStringShadered(const TextFX &sc) {
    const float atlasW = static_cast<float>(m_textureAtlas->getAtlasImage()->getWidth());
    const float atlasH = static_cast<float>(m_textureAtlas->getAtlasImage()->getHeight());

    const float minOutlinePx = getOutlinePx();
    const float outlineThickness =
        minOutlinePx < MAX_OUTLINE_PX
            ? Mc::clamp((sc.outline_px - minOutlinePx) / (MAX_OUTLINE_PX - minOutlinePx), 0.f, 1.f)
            : 0.f;

    const Color savedColor = g->getColor();
    g->setColor(sc.col_text);

    s_textFXShader->enable();
    s_textFXShader->setUniform4f("col_shadow", sc.col_shadow);
    s_textFXShader->setUniform4f("col_outline", sc.col_outline);
    s_textFXShader->setUniform4f("shadow_uv", sc.offs_px / atlasW, sc.offs_px / atlasH, sc.shadow_softness_px / atlasW,
                                 sc.shadow_softness_px / atlasH);

    if(!m_vao.vertices.empty()) {
        s_textFXShader->setUniform4f("params", outlineThickness, 0.f, 0.f, 0.f);
        g->drawVAO(&m_vao);
    }

    if(!m_emojiVao.vertices.empty()) {
        // emoji: use texture RGB directly (color glyphs), keep shadow/outline
        s_textFXShader->setUniform4f("params", 0.f, 1.f, sc.outline_px / atlasW, sc.outline_px / atlasH);
        g->drawVAO(&m_emojiVao);
    }

    s_textFXShader->disable();

    g->setColor(savedColor);
}

void McFontImpl::drawStringPlain(std::optional<TextFX> effects, bool useShader) {
    const Color savedColor = g->getColor();
    const bool hasEffects = effects.has_value();
    const bool hasShadow = hasEffects && (effects->col_shadow.a > 0);

    if(!m_vao.vertices.empty()) {
        if(useShader) s_textShader->enable();

        if(hasEffects) {
            const auto &fxConf = *effects;
            if(hasShadow) {
                const float px = fxConf.offs_px;

                g->translate(px, px);
                g->setColor(Color(fxConf.col_shadow).setA(fxConf.col_shadow.Af() * fxConf.col_text.Af()));
                g->drawVAO(&m_vao);
                g->translate(-px, -px);
            }
            g->setColor(fxConf.col_text);
        }

        g->drawVAO(&m_vao);

        if(useShader) s_textShader->disable();
    }

    // emoji
    if(!m_emojiVao.vertices.empty()) {
        if(hasShadow) {
            const auto &shadowConf = *effects;
            const float px = shadowConf.offs_px;

            g->translate(px, px);
            g->setColor(Color(shadowConf.col_shadow).setA(shadowConf.col_shadow.Af() * shadowConf.col_text.Af()));
            g->drawVAO(&m_emojiVao);
            g->translate(-px, -px);
            g->setColor(argb(shadowConf.col_text.a, 255, 255, 255));
        } else {
            g->setColor(argb(savedColor.a, 255, 255, 255));
        }

        g->drawVAO(&m_emojiVao);
    }

    g->setColor(savedColor);
}

void McFontImpl::drawString(std::string_view text, std::optional<TextFX> effects) {
    if(!m_parent->isReady()) return;
    if(const auto len = text.length(); len == 0 || len > cv::r_drawstring_max_string_length.getInt()) return;

    if(effects.has_value()) {
        const float dpiScale = static_cast<float>(m_iFontDPI) / 96.f;
        effects->offs_px *= dpiScale;
        effects->shadow_softness_px *= dpiScale;

        // an outline thinner than a pixel on screen looks patchy, so it doesn't shrink further along with the text
        const float textScale = vec::length(g->getWorldMatrix().getColumn(0));
        effects->outline_px = Mc::max(effects->outline_px * dpiScale, 1.f / textScale);
        effects->outline_px = Mc::min(effects->outline_px, static_cast<float>(MAX_OUTLINE_PX));

        // an outline that's thick for the size of the text looks harsh, so it gets fainter instead
        constexpr float opaqueOutlinesPerEm = 40.f;
        const float emPx = static_cast<float>(m_iFontSize * m_iFontDPI) / 72.f;
        const float opacity = Mc::min(1.f, emPx / (effects->outline_px * opaqueOutlinesPerEm));
        effects->col_outline.setA(effects->col_outline.Af() * opacity);
    }

    // compute directional expansion for shadow/outline effects.
    // shadow extends to the bottom-right only; outline extends in all directions.
    const bool hasEffects = effects.has_value();
    const bool hasShadowOrOutline = hasEffects && (effects->col_shadow.a > 0 || effects->col_outline.a > 0);
    const float outlinePx = (hasShadowOrOutline && effects->col_outline.a > 0) ? effects->outline_px : 0.f;
    const float shadowPx = (hasShadowOrOutline && effects->col_shadow.a > 0) ? effects->offs_px : 0.f;
    const float expRightDown = Mc::max(shadowPx, outlinePx);

    buildStringGeometry(text, outlinePx, expRightDown, outlinePx, expRightDown);

    m_textureAtlas->getAtlasImage()->bind();

    if(!s_textShader && !s_textShadersBroken) {
        // lazy load shaders
        s_textShader = resourceManager->createShaderAuto("text");
        s_textFXShader = resourceManager->createShaderAuto("textfx");
        if(!s_textShader || !s_textShader->isReady() || !s_textFXShader || !s_textFXShader->isReady()) {
            s_textShadersBroken = true;
            engine->showMessageError("Font Error", "Text shaders failed to load, fancy text won't work!");
        }
    }

    const bool useShaders = !s_textShadersBroken && !cv::r_debug_drawstring_fallback.getBool();
    if(useShaders && hasShadowOrOutline) {
        drawStringShadered(*effects);
    } else {
        // no effects (or fallback shadow)
        drawStringPlain(effects, useShaders);
    }

    if(cv::r_debug_drawstring_unbind.getBool()) {
        m_textureAtlas->getAtlasImage()->unbind();
    }
}

float McFontImpl::getGlyphWidth(char32_t character) const {
    if(!m_parent->isReady()) return 1.0f;

    return static_cast<float>(getGlyphMetrics(character).advance_x);
}

float McFontImpl::getGlyphHeight(char32_t character) const {
    if(!m_parent->isReady()) return 1.0f;

    return static_cast<float>(getGlyphMetrics(character).top);
}

float McFontImpl::getStringWidth(std::string_view text) const {
    if(!m_parent->isReady()) return 1.0f;

    float width = 0.0f;
    for(char32_t cp : UniString::codepoints(text)) {
        width += getGlyphMetrics(cp).advance_x;
    }
    return width;
}

float McFontImpl::getStringHeight(std::string_view text) const {
    if(!m_parent->isReady()) return 1.0f;

    float height = 0.0f;
    for(char32_t cp : UniString::codepoints(text)) {
        height = Mc::max(height, static_cast<float>(getGlyphMetrics(cp).top));
    }
    return height;
}

std::vector<std::string> McFontImpl::wrap(std::string_view text, f64 max_width) const {
    std::vector<std::string> lines;
    lines.emplace_back();

    std::string word{};
    u32 line = 0;
    f64 line_width = 0.0;
    f64 word_width = 0.0;
    const auto codepoints = UniString::codepoints(text);
    for(auto it = codepoints.begin(); it != codepoints.end(); ++it) {
        const char32_t ch = *it;
        if(ch == U'\n') {
            lines[line].append(word);
            lines.emplace_back();
            line++;
            line_width = 0.0;
            word.clear();
            word_width = 0.0;
            continue;
        }

        f32 char_width = getGlyphWidth(ch);

        if(ch == U' ') {
            lines[line].append(word);
            line_width += word_width;
            word.clear();
            word_width = 0.0;

            if(line_width + char_width > max_width) {
                // Ignore spaces at the end of a line
                lines.emplace_back();
                line++;
                line_width = 0.0;
            } else if(line_width > 0.0) {
                lines[line].push_back(' ');
                line_width += char_width;
            }
        } else {
            if(word_width + char_width > max_width) {
                // Split word onto new line
                lines[line].append(word);
                lines.emplace_back();
                line++;
                line_width = 0.0;
                word.clear();
                word_width = 0.0;
            } else if(line_width + word_width + char_width > max_width) {
                // Wrap word on new line, without the space before it
                if(lines[line].ends_with(' ')) lines[line].pop_back();
                lines.emplace_back();
                line++;
                line_width = 0.0;
            }
            // Add character to word
            word.append(it.pos, it.length);
            word_width += char_width;
        }
    }

    // Don't forget! ;)
    lines[line].append(word);

    return lines;
}

uSz McFontImpl::hitTest(std::string_view text, float x) const {
    float width = 0.f;  // of the text before the current glyph
    const auto codepoints = UniString::codepoints(text);
    const auto begin = codepoints.begin();
    for(auto it = begin; it != codepoints.end(); ++it) {
        const float glyphWidth = getGlyphWidth(*it);
        // left of this glyph's midpoint: the boundary before it is the nearest one
        if(x < width + glyphWidth / 2) return static_cast<uSz>(it.pos - begin.pos);
        width += glyphWidth;
    }
    return text.length();
}

uSz McFontImpl::hitTestGlyph(std::string_view text, float x) const {
    float right = 0.f;  // of the current glyph
    uSz glyph = 0;
    const auto codepoints = UniString::codepoints(text);
    const auto begin = codepoints.begin();
    for(auto it = begin; it != codepoints.end(); ++it) {
        glyph = static_cast<uSz>(it.pos - begin.pos);
        right += getGlyphWidth(*it);
        if(x < right) break;
    }
    return glyph;
}

std::string McFontImpl::ellipsize(std::string text, f64 max_width) const {
    if(!m_parent->isReady()) return text;

    // if the full string fits, return it as-is
    if(getStringWidth(text) <= max_width) return text;

    const f64 ellipsis_width = getGlyphMetrics(U'.').advance_x * 3.0;

    // find how many codepoints fit with room for "..."
    f64 width = 0.0;
    const auto codepoints = UniString::codepoints(text);
    auto it = codepoints.begin();
    for(; it != codepoints.end(); ++it) {
        const f64 ch_width = getGlyphMetrics(*it).advance_x;
        if(width + ch_width + ellipsis_width > max_width) break;
        width += ch_width;
    }

    text = text.substr(0, static_cast<uSz>(it.pos - text.data()));
    text.append("...");
    return text;
}

// Internal helper methods

const McFontImpl::GLYPH_METRICS &McFontImpl::getGlyphMetrics(char32_t ch) const {
    FT_Face existingFace = nullptr;
    if(const auto &it = m_mGlyphMetrics.find(ch); it != m_mGlyphMetrics.end()) {
        if(it->second->inAtlas) return *it->second;
        existingFace = it->second->face;
    }

    // variation selectors, joiners etc. only change how the characters around them are shaped, so they draw nothing
    if(Mc::ranges::any_of(DEFAULT_IGNORABLES,
                          [ch](const auto &range) { return ch >= range.first && ch <= range.second; })) {
        static constexpr GLYPH_METRICS invisible{.inAtlas = true};
        return invisible;
    }

    // either no metrics, or metrics exist but glyph was evicted from atlas
    if(m_bTryFindFallbacks) {
        // we want to pretend to be const but silently load glyphs we don't have
        // NOLINTNEXTLINE
        auto *dynamic_this = const_cast<McFontImpl *>(this);
        auto &metrics = dynamic_this->m_mGlyphMetrics;
        if(dynamic_this->loadGlyphDynamic(ch, existingFace)) {
            return *metrics[ch];
        } else {
            // fallback to unknown character glyph
            if(const auto &it = m_mGlyphMetrics.find(UNKNOWN_CHAR); it != m_mGlyphMetrics.end()) {
                // update metrics to just always point to UNKNOWN_CHAR
                auto &missing = metrics[ch] = Mc::make_unique<GLYPH_METRICS>(*it->second);
                missing->missing = true;
                return *missing;
            }
        }
    } else {
        if(const auto &it = m_mGlyphMetrics.find(UNKNOWN_CHAR); it != m_mGlyphMetrics.end()) {
            return *it->second;
        }
    }

    debugLog("Font Error: Missing default backup glyph (UNKNOWN_CHAR)?");
    return m_errorGlyph;
}

bool McFontImpl::loadGlyphDynamic(char32_t ch, FT_Face existingFace) {
    assert(m_ftFace);

    std::string debugstr;
    if(cv::r_debug_font_unicode.getBool()) {
        const char32_t charray[]{ch, U'\0'};
        debugstr = fmt::format("{:s} (U+{:04X})", UniString::to_utf8(std::u32string_view{&charray[0]}), (u32)ch);
    }

    FT_Face face = existingFace;
    const bool needMetrics = !face;

    if(needMetrics) {
        face = getFontFaceForGlyph(ch);
        if(!face) {
            if(cv::r_debug_font_unicode.getBool()) {
                const char *charRange = FontTypeMap::getCharacterRangeName(ch);
                if(charRange)
                    debugLog("Font Warning: Character {} ({:s}) not supported by any font", debugstr, charRange);
                else
                    debugLog("Font Warning: Character {} not supported by any font", debugstr);
            }
            return false;
        }

        logIf(cv::r_debug_font_unicode.getBool() && face != m_ftFace,
              "Font Info (for font resource {}): Using fallback font for character {} (from font {})",
              m_parent->getName(), debugstr, face->family_name);
    }

    // load glyph once - store metrics only if this is a new glyph
    FT_BitmapGlyph bitmapGlyph = loadBitmapGlyph(ch, face, needMetrics);
    if(!bitmapGlyph) return false;

    const auto &bitmap = bitmapGlyph->bitmap;

    if(bitmap.width > 0 && bitmap.rows > 0) {
        int slotIndex = allocateDynamicSlot(ch);
        if(slotIndex < 0) {
            FT_Done_Glyph(reinterpret_cast<FT_Glyph>(bitmapGlyph));
            return false;
        }
        const DynamicSlot &slot = m_dynamicSlots[slotIndex];
        m_mGlyphMetrics[ch]->dynamicSlot = slotIndex;

        const int maxSlotContent = getDynSlotSize() - TextureAtlas::ATLAS_PADDING;
        if(bitmap.width > maxSlotContent || bitmap.rows > maxSlotContent) {
            if(cv::r_debug_font_unicode.getBool()) {
                debugLog("Font Info: Clipping oversized glyph {} ({}x{}) to fit dynamic slot ({}x{})", debugstr,
                         bitmap.width, bitmap.rows, maxSlotContent, maxSlotContent);
            }
        }

        renderBitmapToAtlas(ch, slot.x + TextureAtlas::ATLAS_PADDING, slot.y + TextureAtlas::ATLAS_PADDING, bitmap,
                            true /*dynamic*/);

        if(cv::r_debug_font_unicode.getBool()) {
            debugLog("Font Info: Placed glyph {} in dynamic slot {} at ({}, {})", debugstr, slotIndex, slot.x, slot.y);
        }
    } else {
        // empty glyph (e.g. space) - mark as valid without atlas rendering
        m_mGlyphMetrics[ch]->inAtlas = true;
    }

    FT_Done_Glyph(reinterpret_cast<FT_Glyph>(bitmapGlyph));
    return true;
}

// atlas management methods
int McFontImpl::allocateDynamicSlot(char32_t ch) {
    m_currentAtlasTime++;

    // look for free slot (growing the atlas gives us more)
    auto slot = m_dynamicSlots.end();
    do {
        slot = Mc::ranges::find_if(m_dynamicSlots, [](const DynamicSlot &s) { return !s.occupied; });
    } while(slot == m_dynamicSlots.end() && growAtlas());

    if(slot == m_dynamicSlots.end()) {
        if(m_dynamicSlots.empty()) return -1;

        // no free slots, evict the LRU slot
        slot = Mc::ranges::min_element(m_dynamicSlots, {}, &DynamicSlot::lastUsed);
        if(slot->character != 0) {
            // mark evicted glyph as no longer in atlas, but preserve metrics for fast re-rendering
            const auto &it = m_mGlyphMetrics.find(slot->character);
            if(it != m_mGlyphMetrics.end()) {
                it->second->inAtlas = false;
                it->second->dynamicSlot = -1;
            }
        }
    }

    slot->character = ch;
    slot->lastUsed = m_currentAtlasTime;
    slot->occupied = true;

    return static_cast<int>(slot - m_dynamicSlots.begin());
}

void McFontImpl::markSlotUsed(const GLYPH_METRICS &gm) {
    if(gm.dynamicSlot >= 0) {
        m_currentAtlasTime++;
        m_dynamicSlots[gm.dynamicSlot].lastUsed = m_currentAtlasTime;
    }
}

void McFontImpl::addDynamicSlots(int oldWidth, int oldHeight) {
    // the dynamic region is a grid of slots, starting below the static region
    const int slotSize = getDynSlotSize();
    const auto numColumns = [slotSize](int width) { return width / slotSize; };
    const auto numRows = [this, slotSize](int height) { return Mc::max(0, height - m_dynamicRegionY) / slotSize; };

    const int oldColumns = numColumns(oldWidth);
    const int oldRows = numRows(oldHeight);
    const int columns = numColumns(m_textureAtlas->getWidth());
    const int rows = numRows(m_textureAtlas->getHeight());

    for(int row = 0; row < rows; row++) {
        for(int col = row < oldRows ? oldColumns : 0; col < columns; col++) {
            m_dynamicSlots.push_back(DynamicSlot{.x = col * slotSize,
                                                 .y = m_dynamicRegionY + row * slotSize,
                                                 .character = 0,
                                                 .lastUsed = 0,
                                                 .occupied = false});
        }
    }

    if(cv::r_debug_font_unicode.getBool()) {
        debugLog("Font Info: {} dynamic slots ({}x{} each) starting at y={} in a {}x{} atlas", m_dynamicSlots.size(),
                 slotSize, slotSize, m_dynamicRegionY, m_textureAtlas->getWidth(), m_textureAtlas->getHeight());
    }
}

bool McFontImpl::growAtlas() {
    const int width = m_textureAtlas->getWidth();
    const int height = m_textureAtlas->getHeight();
    const int newHeight = Mc::min(height * 2, static_cast<int>(MAX_ATLAS_SIZE));
    const int newWidth = newHeight > height ? width : Mc::min(width * 2, static_cast<int>(MAX_ATLAS_SIZE));
    if((newWidth == width && newHeight == height) || !m_textureAtlas->resize(newWidth, newHeight)) return false;

    addDynamicSlots(width, height);
    m_bAtlasNeedsReload = true;
    return true;
}

// consolidated glyph processing methods
bool McFontImpl::loadGlyphMetrics(char32_t ch) {
    if(!m_ftFace) return false;

    FT_Face face = getFontFaceForGlyph(ch);
    if(!face) return false;

    // for initial load, we need metrics but not the bitmap yet (will render later after packing)
    FT_BitmapGlyph glyph = loadBitmapGlyph(ch, face, true /*storeMetrics*/);
    if(!glyph) return false;

    FT_Done_Glyph(reinterpret_cast<FT_Glyph>(glyph));
    return true;
}

void McFontImpl::renderBitmapToAtlas(char32_t ch, int x, int y, const FT_Bitmap &bitmap, bool isDynamicSlot) {
    if(bitmap.width == 0 || bitmap.rows == 0) return;

    const int atlasWidth = m_textureAtlas->getWidth();
    const int atlasHeight = m_textureAtlas->getHeight();
    const sSz srcW = static_cast<sSz>(bitmap.width);
    const sSz srcH = static_cast<sSz>(bitmap.rows);

    // determine target size for color bitmaps (may need downscaling)
    sSz outW = srcW, outH = srcH;
    const auto &metricsPtr = m_mGlyphMetrics[ch];
    const bool needsDownscale = metricsPtr && metricsPtr->isColor && static_cast<sSz>(metricsPtr->sizePixelsX) < srcW &&
                                static_cast<sSz>(metricsPtr->sizePixelsY) < srcH && metricsPtr->sizePixelsX > 0 &&
                                metricsPtr->sizePixelsY > 0;
    if(needsDownscale) {
        outW = static_cast<sSz>(metricsPtr->sizePixelsX);
        outH = static_cast<sSz>(metricsPtr->sizePixelsY);
    }

    int renderWidth = Mc::min(static_cast<int>(outW), atlasWidth - x);
    int renderHeight = Mc::min(static_cast<int>(outH), atlasHeight - y);

    if(isDynamicSlot) {
        const int maxSlotContent = getDynSlotSize() - TextureAtlas::ATLAS_PADDING;
        renderWidth = Mc::min(renderWidth, maxSlotContent);
        renderHeight = Mc::min(renderHeight, maxSlotContent);

        // clear the full padding area around the glyph to prevent stale data
        // from appearing when glyph quads are expanded for shadow/outline effects
        // (but no further than the slot, the outline of the next glyph can start there)
        const int pad = TextureAtlas::ATLAS_PADDING;
        const int clearX = Mc::max(0, x - pad);
        const int clearY = Mc::max(0, y - pad);
        const int clearW = Mc::min({renderWidth + 2 * pad, getDynSlotSize(), atlasWidth - clearX});
        const int clearH = Mc::min({renderHeight + 2 * pad, getDynSlotSize(), atlasHeight - clearY});
        m_textureAtlas->clearRegion(clearX, clearY, clearW, clearH);
    }

    // update metrics with atlas coordinates
    GLYPH_METRICS &metrics = *m_mGlyphMetrics[ch];
    metrics.uvPixelsX = static_cast<u32>(x);
    metrics.uvPixelsY = static_cast<u32>(y);
    metrics.inAtlas = true;

    if(isDynamicSlot) {
        m_bAtlasNeedsReload = true;
    }

    if(!metricsPtr->isColor) {
        Mc::unique_ptr<Channel[]> monoBitmapUnpacked{nullptr};
        if(!m_bAntialiasing) monoBitmapUnpacked = unpackMonoBitmap(bitmap);
        renderGlyphWithOutline(x, y, renderWidth, renderHeight,
                               m_bAntialiasing ? bitmap.buffer : monoBitmapUnpacked.get(), srcW);
        return;
    }

    // convert bitmap to RGBA, maybe downscaling if we need to (the font has only fixed sizes)
    auto expandedData = Mc::make_unique_for_overwrite<u8[]>(static_cast<size_t>(outW) * outH * 4);

    if(bitmap.pixel_mode == FT_PIXEL_MODE_BGRA && needsDownscale) {
        //  BGRA->RGBA + area-averaging downscale
        const float scaleX = static_cast<float>(srcW) / static_cast<float>(outW);
        const float scaleY = static_cast<float>(srcH) / static_cast<float>(outH);
        for(sSz dy = 0; dy < outH; dy++) {
            const float sy0 = static_cast<float>(dy) * scaleY;
            const float sy1 = Mc::min(static_cast<float>(dy + 1) * scaleY, static_cast<float>(srcH));
            for(sSz dx = 0; dx < outW; dx++) {
                const float sx0 = static_cast<float>(dx) * scaleX;
                const float sx1 = Mc::min(static_cast<float>(dx + 1) * scaleX, static_cast<float>(srcW));

                float rAcc = 0, gAcc = 0, bAcc = 0, aAcc = 0, area = 0;
                for(sSz sy = static_cast<sSz>(sy0); sy < static_cast<sSz>(sy1 + 0.999f) && sy < srcH; sy++) {
                    float wy = Mc::min(static_cast<float>(sy + 1), sy1) - Mc::max(static_cast<float>(sy), sy0);
                    for(sSz sx = static_cast<sSz>(sx0); sx < static_cast<sSz>(sx1 + 0.999f) && sx < srcW; sx++) {
                        float wx = Mc::min(static_cast<float>(sx + 1), sx1) - Mc::max(static_cast<float>(sx), sx0);
                        float w = wx * wy;
                        const u8 *p = bitmap.buffer + sy * bitmap.pitch + sx * 4;
                        rAcc += static_cast<float>(p[2]) * w;  // B->R
                        gAcc += static_cast<float>(p[1]) * w;
                        bAcc += static_cast<float>(p[0]) * w;  // R->B
                        aAcc += static_cast<float>(p[3]) * w;
                        area += w;
                    }
                }
                const size_t di = (static_cast<size_t>(dy) * outW + dx) * 4;
                const float inv = area > 0 ? 1.0f / area : 0;
                expandedData[di + 0] = static_cast<u8>(Mc::min(rAcc * inv, 255.0f));
                expandedData[di + 1] = static_cast<u8>(Mc::min(gAcc * inv, 255.0f));
                expandedData[di + 2] = static_cast<u8>(Mc::min(bAcc * inv, 255.0f));
                expandedData[di + 3] = static_cast<u8>(Mc::min(aAcc * inv, 255.0f));
            }
        }
    } else if(bitmap.pixel_mode == FT_PIXEL_MODE_BGRA) {
        // BGRA->RGBA, no downscale
        for(sSz j = 0; j < srcH; j++) {
            const u8 *srcRow = bitmap.buffer + j * bitmap.pitch;
            u8 *dstRow = expandedData.get() + j * srcW * 4;
            for(sSz k = 0; k < srcW; k++) {
                dstRow[k * 4 + 0] = srcRow[k * 4 + 2];  // R <- B
                dstRow[k * 4 + 1] = srcRow[k * 4 + 1];  // G
                dstRow[k * 4 + 2] = srcRow[k * 4 + 0];  // B <- R
                dstRow[k * 4 + 3] = srcRow[k * 4 + 3];  // A
            }
        }
    } else {
        // grayscale bitmap: white + alpha
        for(u32 j = 0; j < bitmap.rows; j++) {
            for(u32 k = 0; k < bitmap.width; k++) {
                const size_t srcIdx = k + static_cast<size_t>(bitmap.width) * j;
                const size_t dstIdx = srcIdx * 4;

                expandedData[dstIdx + 0] = 255;                    // R
                expandedData[dstIdx + 1] = 255;                    // G
                expandedData[dstIdx + 2] = 255;                    // B
                expandedData[dstIdx + 3] = bitmap.buffer[srcIdx];  // A
            }
        }
    }

    // if clipping is needed, create clipped data
    if(renderWidth < outW || renderHeight < outH) {
        auto clippedData = Mc::make_unique_for_overwrite<u8[]>(static_cast<size_t>(renderWidth) * renderHeight * 4);
        const sSz outStride = outW * 4;
        const sSz clipStride = static_cast<sSz>(renderWidth) * 4;
        for(i32 row = 0; row < renderHeight; row++) {
            std::memcpy(&clippedData[row * clipStride], &expandedData[row * outStride], clipStride);
        }
        m_textureAtlas->putAt(x, y, renderWidth, renderHeight, clippedData.get());
    } else {
        m_textureAtlas->putAt(x, y, static_cast<int>(outW), static_cast<int>(outH), expandedData.get());
    }
}

void McFontImpl::renderGlyphWithOutline(int x, int y, int width, int height, const u8 *coverage, sSz stride) {
    // the outline reaches MAX_OUTLINE_PX around the glyph, plus an empty pixel for filtering
    constexpr int border = MAX_OUTLINE_PX + 1;
    const sSz outWidth = width + 2 * border;
    const sSz outHeight = height + 2 * border;

    // the coverage with enough empty pixels around it for every sample taken below
    constexpr int srcBorder = border + MAX_OUTLINE_PX + 1;
    const sSz srcStride = width + 2 * srcBorder;
    std::vector<u8> src(static_cast<size_t>(srcStride) * (height + 2 * srcBorder));
    for(sSz row = 0; row < height; row++) {
        std::memcpy(&src[(row + srcBorder) * srcStride + srcBorder], coverage + row * stride, width);
    }

    // the outline of a pixel is the maximum of 8 bilinear samples on a circle around it
    const auto getOutline = [&](float radius) -> std::vector<u8> {
        constexpr float diag = 0.7071f;
        constexpr std::array<vec2, 8> directions{
            {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {diag, diag}, {diag, -diag}, {-diag, diag}, {-diag, -diag}}};

        std::vector<u8> outline(static_cast<size_t>(outWidth * outHeight));
        for(const vec2 direction : directions) {
            vec2 offset = direction * radius;
            if(!m_bAntialiasing) offset = {std::round(offset.x), std::round(offset.y)};
            const vec2 texel{std::floor(offset.x), std::floor(offset.y)};

            const u16 fx = static_cast<u16>(std::lround((offset.x - texel.x) * 256.f));
            const u16 fy = static_cast<u16>(std::lround((offset.y - texel.y) * 256.f));
            const u16 fxy = static_cast<u16>((fx * fy + 128) / 256);
            const std::array<u16, 4> weights{static_cast<u16>(256 - fx - fy + fxy), static_cast<u16>(fx - fxy),
                                             static_cast<u16>(fy - fxy), fxy};

            const sSz srcX = srcBorder - border + static_cast<sSz>(texel.x);
            const sSz srcY = srcBorder - border + static_cast<sSz>(texel.y);
            for(sSz row = 0; row < outHeight; row++) {
                const u8 *srcRow = &src[(row + srcY) * srcStride + srcX];
                maxSampledRow(&outline[row * outWidth], srcRow, srcRow + srcStride, outWidth, weights);
            }
        }
        return outline;
    };
    const std::vector<u8> outline = getOutline(getOutlinePx());
    const std::vector<u8> maxOutline = getOutlinePx() < MAX_OUTLINE_PX ? getOutline(MAX_OUTLINE_PX) : outline;

    // a glyph in a dynamic slot may touch the right and bottom edges of the atlas
    const int putWidth = Mc::min(static_cast<int>(outWidth), m_textureAtlas->getWidth() - (x - border));
    const int putHeight = Mc::min(static_cast<int>(outHeight), m_textureAtlas->getHeight() - (y - border));
    std::vector<u8> pixels(static_cast<size_t>(putWidth) * putHeight * 4);
    for(sSz row = 0; row < putHeight; row++) {
        const u8 *srcRow = &src[(row + srcBorder - border) * srcStride + srcBorder - border];
        for(sSz col = 0; col < putWidth; col++) {
            u8 *pixel = &pixels[(row * putWidth + col) * 4];
            pixel[0] = outline[row * outWidth + col];
            pixel[1] = maxOutline[row * outWidth + col];
            pixel[2] = 255;
            pixel[3] = srcRow[col];
        }
    }
    m_textureAtlas->putAt(x - border, y - border, putWidth, putHeight, pixels.data());
}

bool McFontImpl::initializeAtlas() {
    if(m_vInitialGlyphs.empty()) return true;

    // prepare packing rectangles
    std::vector<TextureAtlas::PackRect> packRects;
    std::vector<char32_t> rectsToChars;
    packRects.reserve(m_vInitialGlyphs.size());
    rectsToChars.reserve(m_vInitialGlyphs.size());

    for(char32_t ch : m_vInitialGlyphs) {
        auto &metricsP = m_mGlyphMetrics[ch];
        // mark all initial glyphs as in atlas (including zero-size glyphs like space)
        if(!metricsP) {
            // this is convoluted/spaghetti but we might have skipped creating some glyphs
            // for characters like DEL, just allocate the memory for it and mark it as in atlas
            metricsP = Mc::make_unique<GLYPH_METRICS>();
            metricsP->inAtlas = true;
            continue;
        }

        auto &metrics = *metricsP;
        metrics.inAtlas = true;

        if(metrics.sizePixelsX > 0 && metrics.sizePixelsY > 0) {
            // add packrect
            TextureAtlas::PackRect pr{.x = 0,
                                      .y = 0,
                                      .width = static_cast<int>(metrics.sizePixelsX),
                                      .height = static_cast<int>(metrics.sizePixelsY),
                                      .id = static_cast<int>(rectsToChars.size())};
            packRects.push_back(pr);
            rectsToChars.push_back(ch);
        }
    }

    if(packRects.empty()) return true;

    // pack the static glyphs into a strip as wide as the square they'd fill at the target occupancy
    // (in practice it comes out much shorter than wide)
    const int atlasWidth = static_cast<int>(
        TextureAtlas::calculateOptimalSize(packRects, ATLAS_OCCUPANCY_TARGET, MIN_ATLAS_SIZE, MAX_ATLAS_SIZE));
    if(!TextureAtlas::packRects(packRects, atlasWidth, atlasWidth)) {
        engine->showMessageError("Font Error", "Failed to pack glyphs into atlas!");
        return false;
    }

    // find the height used by static glyphs
    m_staticRegionHeight = 0;
    for(const auto &rect : packRects) {
        m_staticRegionHeight = Mc::max(m_staticRegionHeight, rect.y + rect.height + TextureAtlas::ATLAS_PADDING);
    }
    m_dynamicRegionY = m_staticRegionHeight + TextureAtlas::ATLAS_PADDING;

    // room for one row of dynamic slots, if this font ever loads glyphs dynamically
    const int atlasHeight =
        Mc::min(m_dynamicRegionY + (m_bTryFindFallbacks ? getDynSlotSize() : 0), static_cast<int>(MAX_ATLAS_SIZE));

    resourceManager->requestNextLoadUnmanaged();
    m_textureAtlas.reset(resourceManager->createTextureAtlas(atlasWidth, atlasHeight, m_bAntialiasing));

    // render all packed glyphs to static region
    for(const auto &rect : packRects) {
        const char32_t ch = rectsToChars[rect.id];
        const auto &metrics = *m_mGlyphMetrics[ch];
        if(metrics.face) {
            // load bitmap (metrics already stored, so don't overwrite)
            FT_BitmapGlyph bitmapGlyph = loadBitmapGlyph(ch, metrics.face, false /*storeMetrics*/);
            if(bitmapGlyph) {
                renderBitmapToAtlas(ch, rect.x, rect.y, bitmapGlyph->bitmap, false /*not dynamic*/);
                FT_Done_Glyph(reinterpret_cast<FT_Glyph>(bitmapGlyph));
            }
        }
    }

    addDynamicSlots(0, 0);

    return true;
}

// fallback font management
FT_Face McFontImpl::getFontFaceForGlyph(char32_t ch) {
    // quick blacklist check
    if(m_bTryFindFallbacks && m_parent->isAsyncReady()) {  // skip blacklisting during initial load
        if(s_sharedFallbackFaceBlacklist.contains(ch)) {
            return nullptr;
        }
    }

    // check primary font first
    FT_UInt glyphIndex = FT_Get_Char_Index(m_ftFace, ch);
    if(glyphIndex != 0) return m_ftFace;
    if(!m_bTryFindFallbacks) return nullptr;

    // for likely emoji codepoints, prefer the color emoji face over other fallbacks
    if(s_sharedEmojiFace) {
        const bool isLikelyEmoji = ch >= 0x1F000 || (ch >= 0x2600 && ch <= 0x27BF) || (ch >= 0x2300 && ch <= 0x23FF) ||
                                   ch == 0x20E3;
        if(isLikelyEmoji) {
            glyphIndex = FT_Get_Char_Index(s_sharedEmojiFace, ch);
            if(glyphIndex != 0) return s_sharedEmojiFace;
        }
    }

    // search through shared fallback fonts
    for(auto &fallback : s_sharedFallbackFonts) {
        if(FT_Get_Char_Index(fallback.face, ch) != 0) return fallback.face;
    }

    // character not found in any font, add to blacklist
    // NOTE: skip blacklisting during initial load to allow lazier synchronization
    // with other fonts that may be loading simultaneously
    if(m_parent->isAsyncReady()) {
        s_sharedFallbackFaceBlacklist.insert(ch);
    }

    return nullptr;
}

FT_BitmapGlyph McFontImpl::loadBitmapGlyph(char32_t ch, FT_Face face, bool storeMetrics) {
    // faces are shared by fonts of different sizes, so size it right before every load
    setFaceSize(face);

    const bool isColorFace = FT_HAS_COLOR(face);
    FT_Int32 loadFlags = isColorFace ? FT_LOAD_COLOR : (m_bAntialiasing ? FT_LOAD_TARGET_NORMAL : FT_LOAD_TARGET_MONO);

    if(FT_Load_Glyph(face, FT_Get_Char_Index(face, ch), loadFlags)) {
        debugLog("Font Error: Failed to load glyph for character U+{:04X}", (unsigned int)ch);
        return nullptr;
    }

    FT_Glyph glyph{};
    if(FT_Get_Glyph(face->glyph, &glyph)) {
        debugLog("Font Error: Failed to get glyph for character U+{:04X}", (unsigned int)ch);
        return nullptr;
    }

    if(!isColorFace) {
        FT_Glyph_To_Bitmap(&glyph, m_bAntialiasing ? FT_RENDER_MODE_NORMAL : FT_RENDER_MODE_MONO, nullptr, 1);
    } else if(glyph->format != FT_GLYPH_FORMAT_BITMAP) {
        FT_Glyph_To_Bitmap(&glyph, FT_RENDER_MODE_NORMAL, nullptr, 1);
    }

    auto bitmapGlyph = reinterpret_cast<FT_BitmapGlyph>(glyph);

    if(storeMetrics) {
        auto &metricsPtr = m_mGlyphMetrics[ch];
        assert(!metricsPtr);
        metricsPtr = Mc::make_unique<GLYPH_METRICS>();
        auto &metrics = *metricsPtr;

        metrics.isColor = isColorFace;

        if(isColorFace && FT_HAS_FIXED_SIZES(face) && face->available_sizes) {
            // scale metrics from native bitmap size to target pixel size
            const int nativeHeight = face->available_sizes[0].height;
            const int targetPx = (m_iFontSize * m_iFontDPI + 36) / 72;
            const float scale = static_cast<float>(targetPx) / static_cast<float>(nativeHeight);

            metrics.left = static_cast<int>(static_cast<float>(bitmapGlyph->left) * scale);
            metrics.top = static_cast<int>(static_cast<float>(bitmapGlyph->top) * scale);
            metrics.width = static_cast<int>(static_cast<float>(bitmapGlyph->bitmap.width) * scale);
            metrics.rows = static_cast<int>(static_cast<float>(bitmapGlyph->bitmap.rows) * scale);
            metrics.advance_x = static_cast<float>(face->glyph->advance.x >> 6) * scale;
            // sizePixels stores the scaled (display) size for atlas UV calculations
            metrics.sizePixelsX =
                Mc::max(1u, static_cast<unsigned int>(static_cast<float>(bitmapGlyph->bitmap.width) * scale));
            metrics.sizePixelsY =
                Mc::max(1u, static_cast<unsigned int>(static_cast<float>(bitmapGlyph->bitmap.rows) * scale));
        } else {
            metrics.left = bitmapGlyph->left;
            metrics.top = bitmapGlyph->top;
            metrics.width = static_cast<int>(bitmapGlyph->bitmap.width);
            metrics.rows = static_cast<int>(bitmapGlyph->bitmap.rows);
            metrics.advance_x = static_cast<float>(face->glyph->advance.x >> 6);
            metrics.sizePixelsX = bitmapGlyph->bitmap.width;
            metrics.sizePixelsY = bitmapGlyph->bitmap.rows;
        }

        metrics.face = face;
    }

    return bitmapGlyph;
}

void McFontImpl::buildGlyphGeometry(std::vector<vec3> &vertsOut, std::vector<vec2> &texcoordsOut,
                                    const GLYPH_METRICS &gm, float advanceX, float expandLeft, float expandRight,
                                    float expandUp, float expandDown) {
    const float atlasWidth{static_cast<float>(m_textureAtlas->getAtlasImage()->getWidth())};
    const float atlasHeight{static_cast<float>(m_textureAtlas->getAtlasImage()->getHeight())};

    const float x{+static_cast<float>(gm.left) + advanceX};
    const float y{-static_cast<float>(gm.top - gm.rows)};
    const float sx{static_cast<float>(gm.width)};
    const float sy{static_cast<float>(-gm.rows)};

    const float texX{static_cast<float>(gm.uvPixelsX) / atlasWidth};
    const float texY{static_cast<float>(gm.uvPixelsY) / atlasHeight};
    const float texSizeX{static_cast<float>(gm.sizePixelsX) / atlasWidth};
    const float texSizeY{static_cast<float>(gm.sizePixelsY) / atlasHeight};

    // texcoord-per-engine-pixel ratio (handles color/emoji fonts where sizePixels != width)
    const float texPerPxX = (sx > 0.f) ? (texSizeX / sx) : 0.f;
    const float texPerPxY = (gm.rows > 0) ? (texSizeY / static_cast<float>(gm.rows)) : 0.f;

    // corners of the "quad" (note: sy is negative, so bottomLeft is visual top-left)
    // expand edges directionally into atlas padding for shadow/outline visibility
    vec3 bottomLeft{x - expandLeft, y + sy - expandUp, 0};
    vec3 topLeft{x - expandLeft, y + expandDown, 0};
    vec3 topRight{x + sx + expandRight, y + expandDown, 0};
    vec3 bottomRight{x + sx + expandRight, y + sy - expandUp, 0};

    // texcoords (texY = visual top, texY+texSizeY = visual bottom)
    vec2 texBottomLeft{texX - expandLeft * texPerPxX, texY - expandUp * texPerPxY};
    vec2 texTopLeft{texX - expandLeft * texPerPxX, texY + texSizeY + expandDown * texPerPxY};
    vec2 texTopRight{texX + texSizeX + expandRight * texPerPxX, texY + texSizeY + expandDown * texPerPxY};
    vec2 texBottomRight{texX + texSizeX + expandRight * texPerPxX, texY - expandUp * texPerPxY};

    const std::array<vec3, 4> corners{bottomLeft, topLeft, topRight, bottomRight};
    const std::array<vec2, 4> texCorners{texBottomLeft, texTopLeft, texTopRight, texBottomRight};
    if(s_vertsPerGlyph > 4) {
        // the triangles the quad would be drawn as (they would be expanded at submit time on dx11)
        for(const u16 corner : VertexArrayObject::QUAD_TRIANGLES) {
            vertsOut.push_back(corners[corner]);
            texcoordsOut.push_back(texCorners[corner]);
        }
    } else {
        vertsOut.insert(vertsOut.end(), corners.begin(), corners.end());
        texcoordsOut.insert(texcoordsOut.end(), texCorners.begin(), texCorners.end());
    }

    return;
}

void McFontImpl::buildStringGeometry(std::string_view text, float expandLeft, float expandRight, float expandUp,
                                     float expandDown) {
    // texcoords are normalized to the atlas size, so start over if placing a glyph grew the atlas
    int atlasWidth{0}, atlasHeight{0};
    do {
        atlasWidth = m_textureAtlas->getWidth();
        atlasHeight = m_textureAtlas->getHeight();
        m_vao.clear();
        m_emojiVao.clear();

        float advanceX = 0.0f;
        for(char32_t ch : UniString::codepoints(text)) {
            const GLYPH_METRICS &gm = getGlyphMetrics(ch);
            // mark dynamic slot as recently used (if this character is in a dynamic slot)
            markSlotUsed(gm);

            TextVAO &vao = gm.isColor ? m_emojiVao : m_vao;
            buildGlyphGeometry(vao.vertices, vao.texcoords, gm, advanceX, expandLeft, expandRight, expandUp,
                               expandDown);
            advanceX += gm.advance_x;
        }
    } while(atlasWidth != m_textureAtlas->getWidth() || atlasHeight != m_textureAtlas->getHeight());

    // reload atlas if new glyphs were added to dynamic slots
    if(m_bAtlasNeedsReload) {
        m_textureAtlas->reloadAtlasImage();
        m_bAtlasNeedsReload = false;
    }
}

Mc::unique_ptr<Channel[]> McFontImpl::unpackMonoBitmap(const FT_Bitmap &bitmap) {
    auto result = Mc::make_unique_for_overwrite<Channel[]>(static_cast<size_t>(bitmap.rows) * bitmap.width);

    for(u32 y = 0; y < bitmap.rows; y++) {
        for(i32 byteIdx = 0; byteIdx < bitmap.pitch; byteIdx++) {
            const u8 byteValue = bitmap.buffer[y * bitmap.pitch + byteIdx];
            const u32 numBitsDone = byteIdx * 8;
            const u32 rowstart = y * bitmap.width + byteIdx * 8;

            // why do these have to be 32bit ints exactly... ill look into it later
            const int bits = Mc::min(8, static_cast<int>(bitmap.width - numBitsDone));
            for(int bitIdx = 0; bitIdx < bits; bitIdx++) {
                result[rowstart + bitIdx] = (byteValue & (1 << (7 - bitIdx))) ? 255 : 0;
            }
        }
    }

    return result;
}

// helper to set font size on any face
void McFontImpl::setFaceSize(FT_Face face) {
    if(s_lastSizedFace.face != face || s_lastSizedFace.size != m_iFontSize || s_lastSizedFace.dpi != m_iFontDPI) {
        s_lastSizedFace = {.face = face, .size = m_iFontSize, .dpi = m_iFontDPI};

        if(FT_HAS_FIXED_SIZES(face) && !FT_IS_SCALABLE(face)) {
            // bitmap-only font (e.g. CBDT emoji): select nearest available strike
            FT_Select_Size(face, 0);
        } else {
            FT_Set_Char_Size(face, (FT_F26Dot6)(m_iFontSize * 64L), (FT_F26Dot6)(m_iFontSize * 64L), m_iFontDPI,
                             m_iFontDPI);
        }
    }
}

////////////////////////////////////////////////////////////////////////////////////
// shared/static FreeType management stuff below
////////////////////////////////////////////////////////////////////////////////////

namespace {  // static namespace

bool loadFallbackFont(const std::string &fontPath) {
    FT_Face face = acquireFace(fontPath);
    if(!face) {
        logIfCV(r_debug_font_unicode, "Font Warning: Failed to load fallback font: {:s}", fontPath);
        return false;
    }

    // don't set font size here, will be set when the face is used by individual font instances
    s_sharedFallbackFonts.push_back(FallbackFont{fontPath, face});

    // track the first color (emoji) face for prioritized lookup
    if(!s_sharedEmojiFace && FT_HAS_COLOR(face)) {
        s_sharedEmojiFace = face;
    }

    return true;
}

#ifdef MCENGINE_PLATFORM_WINDOWS
// asks GDI which font it maps each request to, so per-user fonts and the host fonts under wine are found too
std::vector<std::string> findSystemFallbacks() {
    struct SystemFontSpec {
        std::vector<std::wstring_view> faces;  // in order of preference
        BYTE charset;                          // unless DEFAULT_CHARSET, GDI's pick for it is the last resort
    };
    const std::array<SystemFontSpec, 6> wantedFonts{{
        {.faces = {L"Arial"}, .charset = ANSI_CHARSET},
        // Meiryo (Japanese), Yu Gothic as alternative (Meiryo is an optional language pack component on Win10+)
        {.faces = {L"Meiryo", L"Yu Gothic"}, .charset = SHIFTJIS_CHARSET},
        // Microsoft YaHei (Chinese)
        {.faces = {L"Microsoft YaHei"}, .charset = GB2312_CHARSET},
        // Malgun Gothic (Korean)
        {.faces = {L"Malgun Gothic"}, .charset = HANGEUL_CHARSET},
        {.faces = {L"Segoe UI Emoji"}, .charset = DEFAULT_CHARSET},
        {.faces = {L"Segoe UI Symbol"}, .charset = DEFAULT_CHARSET},
    }};

    std::vector<std::string> resolved;

    using dynutils::load_func;
    dynutils::lib_obj *gdi32 = dynutils::load_lib_system("gdi32.dll");
    dynutils::lib_obj *dwrite = dynutils::load_lib_system("dwrite.dll");
    const auto pCreateCompatibleDC = load_func<decltype(CreateCompatibleDC)>(gdi32, "CreateCompatibleDC");
    const auto pDeleteDC = load_func<decltype(DeleteDC)>(gdi32, "DeleteDC");
    const auto pCreateFontIndirectW = load_func<decltype(CreateFontIndirectW)>(gdi32, "CreateFontIndirectW");
    const auto pSelectObject = load_func<decltype(SelectObject)>(gdi32, "SelectObject");
    const auto pDeleteObject = load_func<decltype(DeleteObject)>(gdi32, "DeleteObject");
    const auto pGetTextFaceW = load_func<decltype(GetTextFaceW)>(gdi32, "GetTextFaceW");
    const auto pGetTextCharset = load_func<decltype(GetTextCharset)>(gdi32, "GetTextCharset");
    const auto pDWriteCreateFactory = load_func<decltype(DWriteCreateFactory)>(dwrite, "DWriteCreateFactory");

    IDWriteFactory *factory = nullptr;
    IDWriteGdiInterop *interop = nullptr;
    HDC dc = nullptr;

    // empty if the font selected into the dc is not a local file
    const auto selectedFontPath = [&interop, &dc]() -> std::string {
        IDWriteFontFace *face = nullptr;
        IDWriteFontFile *file = nullptr;
        IDWriteFontFileLoader *loader = nullptr;
        IDWriteLocalFontFileLoader *localLoader = nullptr;
        UINT32 numFiles = 1;
        const void *key = nullptr;
        UINT32 keySize = 0, pathLength = 0;
        std::wstring path;
        if(SUCCEEDED(interop->CreateFontFaceFromHdc(dc, &face)) && SUCCEEDED(face->GetFiles(&numFiles, &file)) &&
           SUCCEEDED(file->GetReferenceKey(&key, &keySize)) && SUCCEEDED(file->GetLoader(&loader)) &&
           SUCCEEDED(
               loader->QueryInterface(__uuidof(IDWriteLocalFontFileLoader), reinterpret_cast<void **>(&localLoader))) &&
           SUCCEEDED(localLoader->GetFilePathLengthFromKey(key, keySize, &pathLength))) {
            path.resize(pathLength + 1);
            if(SUCCEEDED(localLoader->GetFilePathFromKey(key, keySize, path.data(), pathLength + 1)))
                path.resize(pathLength);
            else
                path.clear();
        }
        for(IUnknown *obj : std::initializer_list<IUnknown *>{localLoader, loader, file, face}) {
            if(obj) obj->Release();
        }
        return UniString::to_utf8(path);
    };

    if(!pCreateCompatibleDC || !pDeleteDC || !pCreateFontIndirectW || !pSelectObject || !pDeleteObject ||
       !pGetTextFaceW || !pGetTextCharset || !pDWriteCreateFactory) {
        debugLog("Font Warning: Can't look up system fonts: {}", dynutils::get_error());
    } else if(SUCCEEDED(pDWriteCreateFactory(DWRITE_FACTORY_TYPE_ISOLATED, __uuidof(IDWriteFactory),
                                             reinterpret_cast<IUnknown **>(&factory))) &&
              SUCCEEDED(factory->GetGdiInterop(&interop)) && (dc = pCreateCompatibleDC(nullptr))) {
        for(const auto &spec : wantedFonts) {
            for(size_t i = 0; i <= spec.faces.size(); i++) {
                const bool anyFace = i == spec.faces.size();
                if(anyFace && spec.charset == DEFAULT_CHARSET) break;

                LOGFONTW logFont{};
                logFont.lfCharSet = spec.charset;
                logFont.lfOutPrecision = OUT_TT_ONLY_PRECIS;
                if(!anyFace) spec.faces[i].copy(logFont.lfFaceName, LF_FACESIZE - 1);

                HFONT font = pCreateFontIndirectW(&logFont);
                if(!font) continue;
                HGDIOBJ prevFont = pSelectObject(dc, font);

                // GDI substitutes a face that isn't installed
                wchar_t selectedFace[LF_FACESIZE]{};
                const bool found = anyFace ? pGetTextCharset(dc) == spec.charset
                                           : pGetTextFaceW(dc, LF_FACESIZE, selectedFace) > 0 &&
                                                 lstrcmpiW(selectedFace, logFont.lfFaceName) == 0;
                std::string path = found ? selectedFontPath() : std::string{};

                pSelectObject(dc, prevFont);
                pDeleteObject(font);

                if(path.empty()) continue;
                // several scripts can map to one pan-CJK font
                if(Mc::ranges::find(resolved, path) == resolved.end()) resolved.push_back(std::move(path));
                break;
            }
        }
    }

    if(dc) pDeleteDC(dc);
    for(IUnknown *obj : std::initializer_list<IUnknown *>{interop, factory}) {
        if(obj) obj->Release();
    }
    dynutils::unload_lib(dwrite);
    dynutils::unload_lib(gdi32);
    return resolved;
}
#else
std::vector<std::string> findSystemFallbacks() {
    // each entry is one slot in the fallback priority order: knownPaths are the usual exact
    // locations (checked directly, cheap), scanNames are filenames matched by a recursive scan
    // of scanRoots which only runs for slots where no knownPath existed
    // (this runs on the main thread, so avoid scanning whole font directories when the usual locations are populated)
    struct SystemFontSpec {
        std::vector<std::string> knownPaths;
        std::vector<std::string> scanNames;
    };

    std::vector<SystemFontSpec> wantedFonts;
    std::vector<std::string> scanRoots;

#if defined(MCENGINE_PLATFORM_MACOS)
    // /System/Library/Fonts lives on the sealed system volume, so the known paths are reliable
    // (APFS name lookups are normalization-insensitive, so NFC literals resolve to the NFD names on disk).
    wantedFonts = {
        // Hiragino Kaku Gothic (Japanese)
        {.knownPaths = {"/System/Library/Fonts/ヒラギノ角ゴシック W3.ttc"}, .scanNames = {}},
        // Hiragino Sans GB / Heiti (Chinese)
        {.knownPaths = {"/System/Library/Fonts/Hiragino Sans GB.ttc", "/System/Library/Fonts/STHeiti Light.ttc"},
         .scanNames = {"Hiragino Sans GB.ttc", "STHeiti Light.ttc"}},
        // Apple SD Gothic Neo (Korean)
        {.knownPaths = {"/System/Library/Fonts/AppleSDGothicNeo.ttc"},
         .scanNames = {"AppleSDGothicNeo.ttc", "AppleGothic.ttf"}},
        // Arial Unicode (broad coverage catch-all for other scripts)
        {.knownPaths = {"/System/Library/Fonts/Supplemental/Arial Unicode.ttf", "/Library/Fonts/Arial Unicode.ttf"},
         .scanNames = {"Arial Unicode.ttf"}},
        // Apple Symbols (misc symbols)
        {.knownPaths = {"/System/Library/Fonts/Apple Symbols.ttf"}, .scanNames = {"Apple Symbols.ttf"}},
    };
    scanRoots = {"/System/Library/Fonts", "/Library/Fonts"};
    if(const std::string home = Environment::getEnvVariable("HOME"); !home.empty())
        scanRoots.push_back(home + "/Library/Fonts");
#elif defined(MCENGINE_PLATFORM_LINUX)
    // common locations across distro layouts (arch/fedora-style TTF/, debian-style truetype/ + opentype/)
    wantedFonts = {
        // DejaVu Sans
        {.knownPaths = {"/usr/share/fonts/TTF/dejavu/DejaVuSans.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf",
                        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"},
         .scanNames = {"DejaVuSans.ttf"}},
        // Liberation Sans
        {.knownPaths = {"/usr/share/fonts/TTF/liberation/LiberationSans-Regular.ttf",
                        "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
                        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf"},
         .scanNames = {"LiberationSans-Regular.ttf"}},
        // Noto Sans
        {.knownPaths = {"/usr/share/fonts/noto/NotoSans-Regular.ttf",
                        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf"},
         .scanNames = {"NotoSans-Regular.ttf"}},
        // Noto Sans CJK
        {.knownPaths = {"/usr/share/fonts/noto/NotoSansCJK-Regular.ttc",
                        "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
                        "/usr/share/fonts/noto-cjk/NotoSansCJK-VF.ttc",
                        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"},
         .scanNames = {"NotoSansCJK-Regular.ttc", "NotoSansCJK-VF.ttc", "NotoSansCJKjp-Regular.otf"}},
        // Noto Color Emoji
        {.knownPaths = {"/usr/share/fonts/noto-emoji/NotoColorEmoji.ttf",
                        "/usr/share/fonts/TTF/noto/NotoColorEmoji.ttf",
                        "/usr/share/fonts/truetype/noto/NotoColorEmoji.ttf"},
         .scanNames = {"NotoColorEmoji.ttf"}},
    };
    scanRoots = {"/usr/share/fonts", "/usr/local/share/fonts"};
    if(const std::string home = Environment::getEnvVariable("HOME"); !home.empty()) {
        scanRoots.push_back(home + "/.local/share/fonts");
        scanRoots.push_back(home + "/.fonts");
    }
#else  // TODO: loading WOFF fonts in wasm? idk
    return {};
#endif

    // check the known locations first
    std::vector<std::string> resolved(wantedFonts.size());
    bool anyMissing = false;
    for(size_t i = 0; i < wantedFonts.size(); i++) {
        for(auto &fontPath : wantedFonts[i].knownPaths) {
            if(File::existsCaseInsensitive(fontPath) == File::FILETYPE::FILE) {
                resolved[i] = fontPath;
                break;
            }
        }
        anyMissing = anyMissing || (resolved[i].empty() && !wantedFonts[i].scanNames.empty());
    }

    // scan the font directories for anything not found at its usual location
    if(anyMissing) {
        namespace fs = std::filesystem;

        Hash::unstable_ncase_stringmap<std::string> wantedNames;  // filename -> full path once found
        for(size_t i = 0; i < wantedFonts.size(); i++) {
            if(!resolved[i].empty()) continue;
            for(const auto &name : wantedFonts[i].scanNames) {
                wantedNames.try_emplace(name);
            }
        }

        size_t remaining = wantedNames.size();
        for(const auto &root : scanRoots) {
            if(remaining == 0) break;
            std::error_code ec;
            for(auto it = fs::recursive_directory_iterator(
                    Mc::getFsPath(root),
                    fs::directory_options::skip_permission_denied | fs::directory_options::follow_directory_symlink,
                    ec);
                remaining > 0 && it != fs::recursive_directory_iterator{}; it.increment(ec)) {
                if(it.depth() >= 3)
                    it.disable_recursion_pending();  // font dirs are shallow, also bounds symlink cycles

                std::string filename;
                if constexpr(Env::cfg(OS::WINDOWS)) {
                    filename = UniString::to_utf8(it->path().filename().wstring());
                } else {
                    filename = it->path().filename().string();
                }

                const auto found = wantedNames.find(filename);
                if(found == wantedNames.end() || !found->second.empty()) continue;
                if(!fs::is_regular_file(it->status(ec))) continue;  // status() follows symlinks

                if constexpr(Env::cfg(OS::WINDOWS)) {
                    found->second = UniString::to_utf8(it->path().wstring());
                } else {
                    found->second = it->path().string();
                }
                remaining--;
            }
        }

        for(size_t i = 0; i < wantedFonts.size(); i++) {
            if(!resolved[i].empty()) continue;
            for(const auto &name : wantedFonts[i].scanNames) {
                if(const auto found = wantedNames.find(name); found != wantedNames.end() && !found->second.empty()) {
                    resolved[i] = found->second;
                    break;
                }
            }
        }
    }

    return resolved;
}
#endif

void discoverSystemFallbacks() {
    // load in declaration order, so that the fallback lookup priority stays consistent
    for(const auto &fontPath : findSystemFallbacks()) {
        if(!fontPath.empty() && loadFallbackFont(fontPath)) {
            debugLog("Loaded system fallback font: {:s}", fontPath);
        }
    }
}

}  // namespace

bool McFont::initSharedResources() {
    s_vertsPerGlyph = env->usingDX11() ? 6 : 4;
    s_glyphPrimitive = s_vertsPerGlyph == 4 ? DrawPrimitive::QUADS : DrawPrimitive::TRIANGLES;

    if(!s_sharedFtLibraryInitialized) {
        if(FT_Init_FreeType(&s_sharedFtLibrary)) {
            engine->showMessageError("Font Error", "FT_Init_FreeType() failed!");
            return false;
        }
    }

    s_sharedFtLibraryInitialized = true;

    // check all bundled fonts first
    std::vector<std::string> bundledFallbacks;
    {
        auto allFonts = Environment::getFilesInFolder(Mc::Paths::fonts() + "/");
        // sort to load woff2 before ttf/otf
        Mc::ranges::sort(allFonts, [](const std::string &font1, const std::string &font2) {
            std::string ext1 = Environment::getFileExtensionFromFilePath(font1);
            std::string ext2 = Environment::getFileExtensionFromFilePath(font2);
            SString::lower_inplace(ext1);
            SString::lower_inplace(ext2);
            if(ext1 == ext2) return false;
            if(ext1.empty() != ext2.empty()) return ext1.empty() > ext2.empty();
            return ext1.starts_with("woff"sv) > ext2.starts_with("woff"sv);
        });
        // deduplicate
        Hash::unstable_ncase_set<std::string> fontsNoExt;
        for(const auto &path : allFonts) {
            const std::string ext = Environment::getFileExtensionFromFilePath(path);
            if(ext.empty() || ext == path) continue;
            std::string pathNoExt = path.substr(0, path.length() - (ext.length() + 1));
            const auto [_, inserted] = fontsNoExt.insert(pathNoExt);
            if(inserted) {
                bundledFallbacks.push_back(Mc::Paths::fonts() + "/" + path);
            }
        }
    }
    for(const auto &fontName : bundledFallbacks) {
        if(loadFallbackFont(fontName)) {
            logIfCV(r_debug_font_unicode, "Font Info: Loaded bundled fallback font: {:s}", fontName);
        }
    }

    // then find likely system fonts
    if(!Env::cfg(OS::WASM) && cv::font_load_system.getBool()) {
        discoverSystemFallbacks();
    }

    s_sharedFallbacksInitialized = true;

    return s_sharedFtLibraryInitialized && s_sharedFallbacksInitialized;
}

bool McFont::addFallbackFont(const std::string &fontPath) {
    if(!loadFallbackFont(fontPath)) return false;

    // characters no font had before may be in this one
    s_sharedFallbackFaceBlacklist.clear();
    for(McFont *font : resourceManager->getFonts()) {
        erase_if(font->pImpl->m_mGlyphMetrics, [](const auto &entry) { return entry.second->missing; });
    }
    return true;
}

bool McFont::fallbacksHaveGlyph(char32_t ch) {
    return Mc::ranges::any_of(s_sharedFallbackFonts,
                              [ch](const FallbackFont &font) { return FT_Get_Char_Index(font.face, ch) != 0; });
}

void McFont::cleanupSharedResources() {
    // clean up shared fallback fonts
    for(const auto &fallbackFont : s_sharedFallbackFonts) {
        releaseFace(fallbackFont.fontPath);
    }
    s_sharedFallbackFonts.clear();
    s_sharedEmojiFace = nullptr;  // one of s_sharedFallbackFonts, already released above
    s_sharedFallbacksInitialized = false;
    assert(s_sharedFaces.empty() && "a font outlived the resource manager");

    // clean up shared freetype library
    if(s_sharedFtLibraryInitialized) {
        if(s_sharedFtLibrary) {
            FT_Done_FreeType(s_sharedFtLibrary);
            s_sharedFtLibrary = nullptr;
        }
        s_sharedFtLibraryInitialized = false;
    }
}

void McFont::drawTextureAtlas() const {
    if(!this->isReady()) return;
    // debug
    g->setColor(Colors::WHITE);
    g->pushTransform();
    {
        const auto *img = pImpl->m_textureAtlas->getAtlasImage();
        const auto engineSize = engine->getScreenSize();
        const f32 fitScale = (f32)img->getWidth() > engineSize.x    ? engineSize.x / (f32)img->getWidth()
                             : (f32)img->getHeight() > engineSize.y ? engineSize.y / (f32)img->getHeight()
                                                                    : 1.f;
        if(fitScale != 1.f) {
            g->scale(fitScale, fitScale);
        }
        vec2 centerTrans{((f32)img->getWidth() / 2.f), (f32)img->getHeight() / 2.f};
        centerTrans.x += ((engineSize.x / 2.f) - centerTrans.x);
        g->translate(centerTrans);
        g->drawImage(img);
        // draw bounds
        g->setColor(rgb(255, 50, 50));
        g->drawRect(McRect{{}, vec2{img->getSize()}, true});
    }
    g->popTransform();
}

void McFont::drawDebug() const {
    if(m_bDebugDrawAtlas) {
        this->drawTextureAtlas();
    }
}

namespace cv {
// yes yes... its not great
// NOLINTNEXTLINE(cppcoreguidelines-interfaces-global-init)
static ConVar r_debug_draw_font_atlas("r_debug_draw_font_atlas", "",
                                      CLIENT | NOSAVE | (!Env::cfg(BUILD::DEBUG) ? HIDDEN : 0),
                                      [](std::string_view atlases) -> void {
                                          if(!resourceManager) return;
                                          const auto &fonts = resourceManager->getFonts();

                                          if(atlases.empty()) {
                                              for(auto *font : fonts) {
                                                  font->m_bDebugDrawAtlas = false;
                                              }
                                              return;
                                          }
                                          std::string fontNames;
                                          for(auto *font : fonts) {
                                              fontNames += font->getName() + ',';
                                          }
                                          logRaw("got font names {}", fontNames);

                                          const auto &csvs = SString::split(atlases, ',');
                                          for(auto atlas : csvs) {
                                              if(const auto &it = Mc::ranges::find_if(
                                                     fonts,
                                                     [atlas](const auto &font) {
                                                         return SString::to_lower(font->getName()) ==
                                                                SString::to_lower(atlas);
                                                     });

                                                 it != fonts.end()) {
                                                  (*it)->m_bDebugDrawAtlas = true;
                                              }
                                          }
                                      });

}  // namespace cv