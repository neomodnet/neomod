//================ Copyright (c) 2026, WH, All rights reserved. =================//
//
// Purpose:		raw SDL_gpu graphics interface
//
// $NoKeywords: $sdlgpui
//===============================================================================//

#pragma once
#ifndef SDLGPUINTERFACE_H
#define SDLGPUINTERFACE_H
#include "config.h"

#ifdef MCENGINE_FEATURE_SDLGPU

#include "BaseEnvironment.h"
#include "Graphics.h"
#include "Hashing.h"
#include "SyncMutex.h"
#include "Algorithms.h"
#include "Color.h"

#include <vector>
#include <array>
#include <atomic>
#include <bit>
#include <cassert>
#include <memory>
#include <span>
#include <utility>

class SDLGPUShader;
class SDLGPUVertexArrayObject;
class SDLGPURenderTarget;
class SDLGPUImage;

typedef struct SDL_Window SDL_Window;
typedef struct SDL_GPUCommandBuffer SDL_GPUCommandBuffer;
typedef struct SDL_GPUSampler SDL_GPUSampler;
typedef struct SDL_GPUDevice SDL_GPUDevice;
typedef struct SDL_GPUTexture SDL_GPUTexture;
typedef struct SDL_GPURenderPass SDL_GPURenderPass;
typedef struct SDL_GPUGraphicsPipeline SDL_GPUGraphicsPipeline;
typedef struct SDL_GPUBuffer SDL_GPUBuffer;
typedef struct SDL_GPUTransferBuffer SDL_GPUTransferBuffer;
typedef struct SDL_GPUCopyPass SDL_GPUCopyPass;
typedef struct SDL_GPUFence SDL_GPUFence;
typedef struct SDL_GPUShader SDL_GPUShader;

// can't forward declare unsized enums, these correspond to the SDL_ prefixed enums of the same name
using SDLGPUPrimitiveType = u8;
using SDLGPUTextureFormat = u8;
using SDLGPUSampleCount = u8;

using SDL_PropertiesID = u32;

struct SDLGPUSimpleVertex {
    vec3 pos;
    Color col;  // rgba8 unorm, the shaders see a normalized vec4
    vec2 tex;
};
static_assert(sizeof(SDLGPUSimpleVertex) == 24);

class SDLGPUInterface final : public Graphics {
    NOCOPY_NOMOVE(SDLGPUInterface)
   public:
    SDLGPUInterface(SDL_Window *window);
    ~SDLGPUInterface() override;

    // scene
    void beginScene() override;
    void endScene() override;

    // depth buffer
    void clearDepthBuffer() override;

    // 3d type drawing
    void drawVAO(VertexArrayObject *vao) override;

    // stencil buffer
    void pushStencil() override;
    void fillStencil(bool inside) override;
    void popStencil() override;

    // renderer settings
    void setClipping(bool enabled) override;
    void setAlphaTesting(bool enabled) override;
    void setAlphaTestFunc(DrawCompareFunc alphaFunc, float ref) override;
    void setBlending(bool enabled) override;
    void setBlendMode(DrawBlendMode blendMode) override;
    void setDepthBuffer(bool enabled) override;
    void setColorWriting(bool r, bool g, bool b, bool a) override;
    void setCulling(bool enabled) override;
    void setVSync(bool enabled) override;
    void setAntialiasing(bool enabled) override;
    void setWireframe(bool enabled) override;

    // renderer actions
    void flush() override;

    // renderer info
    [[nodiscard]] inline vec2 getResolution() const override { return m_viewport.size; }

    [[nodiscard]] inline std::string_view getName() const override { return m_rendererName; }
    [[nodiscard]] std::string_view getDriver() const;  // SDL's name for the API it runs on, e.g. "vulkan"
    [[nodiscard]] inline std::string_view getVendor() override { return m_gpuVendor; }
    [[nodiscard]] inline std::string_view getModel() override { return m_gpuModel; }
    [[nodiscard]] inline std::string_view getVersion() override { return m_gpuDriverVersion; }

    // TODO? (how)
    [[nodiscard]] inline int getVRAMTotal() override { return 0; }
    [[nodiscard]] inline int getVRAMRemaining() override { return 0; }

    // callbacks
    void onResolutionChange(vec2 newResolution) override;
    void onRestored() override;

    // factory
    Image *createImage(std::string filePath, bool mipmapped, bool keepInSystemMemory) override;
    Image *createImage(i32 width, i32 height, bool mipmapped, bool keepInSystemMemory) override;
    RenderTarget *createRenderTarget(int x, int y, int width, int height, MultisampleType msType) override;
    Shader *createShaderFromSource(std::string_view vertexShader, std::string_view fragmentShader) override;
    VertexArrayObject *createVertexArrayObject(DrawPrimitive primitive, DrawUsageType usage,
                                               bool keepInSystemMemory) override;

    // sdlgpu-specific accessors
    // texture binding state per texture unit (set by SDLGPUImage/SDLGPURenderTarget::bind/unbind)
    // atomic because releaseTexture/releaseSampler may be called from loader threads
    [[nodiscard]] inline SDL_GPUTexture *getBoundTexture(u32 unit) const {
        return m_boundTextures[unit].load(std::memory_order_relaxed);
    }
    [[nodiscard]] inline SDL_GPUSampler *getBoundSampler(u32 unit) const {
        return m_boundSamplers[unit].load(std::memory_order_relaxed);
    }
    inline void setBoundTexture(u32 unit, SDL_GPUTexture *tex) {
        m_boundTextures[unit].store(tex, std::memory_order_relaxed);
    }
    inline void setBoundSampler(u32 unit, SDL_GPUSampler *sampler) {
        m_boundSamplers[unit].store(sampler, std::memory_order_relaxed);
    }

    // release a texture/sampler and clear the bound state if it matches
    void releaseTexture(SDL_GPUTexture *&tex);
    void releaseSampler(SDL_GPUSampler *&sampler);

    // render target support. width and height are those of the textures
    void pushRenderTarget(SDL_GPUTexture *colorTex, SDL_GPUTexture *depthTex, u32 width, u32 height, bool doClear,
                          Color clearCol, SDL_GPUTexture *resolveTex = nullptr, SDLGPUSampleCount sampleCount = 0);
    void popRenderTarget();

    // the shared index buffer of the vaos with this pattern (see VertexArrayObject::setBlockIndices), grown to
    // numBlocks. what recordBakedDraw() takes, NO_BLOCK_INDICES if it couldn't be created
    u32 reserveBlockIndices(std::span<const u16> pattern, u16 blockSize, u32 numBlocks);
    static constexpr u32 NO_BLOCK_INDICES{~0u};

    // record a baked VAO draw into the deferred command list: [first, first + count) of its vertices, or of the block
    // indices from reserveBlockIndices(). a vao without colors gets the current color instead of the ones it baked
    void recordBakedDraw(SDL_GPUBuffer *buffer, u32 first, u32 count, DrawPrimitive primitive, u32 blockIndices,
                         bool textured, bool colored);

    // makes draws go through this shader, or through the default shaders if null
    void setActiveShader(SDLGPUShader *shader);
    [[nodiscard]] inline SDLGPUShader *getActiveShader() const { return m_activeShader; }
    void clearActiveShader(SDLGPUShader *shader);

    // shared upload transfer buffer pool (any thread may acquire/release, acquired buffers are always idle)
    // outAllocSize receives the actual allocation size of the returned buffer (for passing back to release)
    SDL_GPUTransferBuffer *acquireUploadTransferBuffer(u32 minSize, u32 &outAllocSize);
    // fence: acquired when submitting the command buffer that reads from buf (null if nothing was submitted). the
    // pool takes ownership and parks the buffer until the fence signals, so the caller never waits on the GPU.
    // buf and size are zeroed
    void releaseUploadTransferBuffer(SDL_GPUTransferBuffer *&buf, u32 &size, SDL_GPUFence *fence = nullptr);

    // fill(void *dst) writes size bytes, which are copied into buffer at offset before the next draws (main thread only).
    // the uploads between two flushes share a transfer buffer and a command buffer
    template <typename F>
    void uploadToBuffer(SDL_GPUBuffer *buffer, u32 offset, u32 size, bool cycle, F &&fill) {
        if(void *dst = this->mapUpload(size)) {
            std::forward<F>(fill)(dst);
            this->recordUpload(buffer, offset, size, cycle);
        }
    }

    // 4 == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM
    static constexpr SDLGPUTextureFormat DEFAULT_TEXTURE_FORMAT{4};

   protected:
    std::vector<u8> getScreenshot(bool withAlpha) override;
    bool init() override;
    void onTransformUpdate() override;

    // 2d clipping
    void setClipRect(const McRect &clipRect) override;
    [[nodiscard]] std::array<int, 4> getViewport() const override;
    void setViewport(int x, int y, int width, int height) override;

    [[nodiscard]] vec2 getSmoothClipMin(const McRect &clipRect) const override;

   private:
    void createPipeline();
    // makes the current pipeline the one for a draw through this shader with this primitive, its color either from
    // the vertices or the same for all of them (see recordBakedDraw())
    void rebuildPipeline(SDLGPUShader *shader, SDLGPUPrimitiveType primitiveType, bool constantColor);
    void flushDrawCommands();
    void addRenderPassBoundary();
    struct Bounds;
    void recordDraw(SDL_GPUBuffer *bakedBuffer, u32 blockIndices, u32 first, u32 count, u32 constantColor,
                    const Bounds *ndcBounds);
    void resetPendingDraws();
    bool createDepthTexture(u32 width, u32 height);

    // uploadToBuffer(): where its data goes, then the copy from there
    void *mapUpload(u32 size);
    void recordUpload(SDL_GPUBuffer *buffer, u32 offset, u32 size, bool cycle);
    void submitUploads();

    // the uploads since the last flush
    SDL_GPUCommandBuffer *m_uploadCmdBuf{nullptr};
    SDL_GPUCopyPass *m_uploadPass{nullptr};
    SDL_GPUTransferBuffer *m_uploadTransferBuffer{nullptr};
    u32 m_uploadTransferSize{0};
    u32 m_uploadOffset{0};  // into m_uploadTransferBuffer

    void onFramecountNumChanged(float maxFramesInFlight);

    static SDLGPUPrimitiveType primitiveToSDLGPUPrimitive(DrawPrimitive prim);

    SDL_Window *m_window;
    SDL_GPUDevice *m_device{nullptr};

    // cached properties for renderer queries
    SDL_PropertiesID m_devProps{0};

    std::string m_rendererName{"SDLGPUInterface"};
    std::string m_gpuVendor{"?"};
    std::string m_gpuModel{"?"};
    std::string m_gpuDriverVersion{"?"};

    // the enabled shader, or null while draws go through the default ones
    SDLGPUShader *m_activeShader{nullptr};

    // the default shaders, by whether the draw is textured. separate pipelines, since untextured draws would pay for
    // the texture read of a shared one even behind a branch
    std::array<std::unique_ptr<SDLGPUShader>, 2> m_defaultShaders;

    // pipeline cache (keyed by state)
    struct PipelineKey {
        SDL_GPUShader *vertexShader;
        SDL_GPUShader *fragmentShader;
        SDLGPUPrimitiveType primitiveType;
        DrawBlendMode blendMode;
        SDLGPUSampleCount sampleCount;
        u8 stencilState;
        bool blendingEnabled;
        bool depthTestEnabled;
        bool depthWriteEnabled;
        bool wireframe;
        bool cullingEnabled;
        u8 colorWriteMask;   // packed RGBA bits
        bool constantColor;  // inCol from the second vertex buffer, per instance

        bool operator==(const PipelineKey &) const = default;
    };

    // clang-format off
    struct PipelineKeyHash {
        using is_avalanching = void;
        [[nodiscard]] auto operator()(const PipelineKey &k) const noexcept -> u64 {
            // mix all fields into a single hash
            u64 h = 0;
            h ^= Hash::flat::hash<u64>{}(reinterpret_cast<uintptr_t>(k.vertexShader));
            h ^= Hash::flat::hash<u64>{}(reinterpret_cast<uintptr_t>(k.fragmentShader)) * 0x9e3779b97f4a7c15ULL;
            h ^= Hash::flat::hash<u64>{}((u64)k.primitiveType) * 0x517cc1b727220a95ULL;
            h ^= Hash::flat::hash<u64>{}((u64)k.sampleCount) * 0x3c6ef372fe94f82aULL;
            u64 packed = (u64)k.blendMode
                            | ((u64)k.stencilState << 8)
                            | ((u64)k.blendingEnabled << 16)
                            | ((u64)k.depthTestEnabled << 17)
                            | ((u64)k.depthWriteEnabled << 18)
                            | ((u64)k.wireframe << 19)
                            | ((u64)k.cullingEnabled << 20)
                            | ((u64)k.constantColor << 21)
                            | ((u64)k.colorWriteMask << 24);
            h ^= Hash::flat::hash<u64>{}(packed) * 0x6c62272e07bb0142ULL;
            return h;
        }
    };
    // clang-format on

    Hash::flat::map<PipelineKey, SDL_GPUGraphicsPipeline *, PipelineKeyHash> m_pipelineCache;
    SDL_GPUGraphicsPipeline *m_currentPipeline{nullptr};
    // what m_currentPipeline was built for, besides the render state (see rebuildPipeline())
    SDLGPUShader *m_pipelineShader{nullptr};
    bool m_pipelineConstantColor{false};

    // per-frame command buffer + render pass
    SDL_GPUCommandBuffer *m_cmdBuf{nullptr};
    SDL_GPURenderPass *m_renderPass{nullptr};

    // backbuffer texture (we render here, then blit to swapchain at present time)
    // swapchain textures are write-only in SDL_GPU; this pattern matches SDL_Renderer's GPU backend
    SDL_GPUTexture *m_backbuffer{nullptr};
    u32 m_backbufferWidth{0};
    u32 m_backbufferHeight{0};

    // depth texture
    SDL_GPUTexture *m_depthTexture{nullptr};
    u32 m_depthTextureWidth{0};
    u32 m_depthTextureHeight{0};

    // immediate vertices are written straight into the mapped transfer buffer (up to MAX_STAGING_VERTS per flush),
    // flushDrawCommands() unmaps it and uploads m_stagingCount vertices into m_vertexBuffer
    static constexpr uSz MAX_STAGING_VERTS{(8ULL * 1024 * 1024) / sizeof(SDLGPUSimpleVertex)};
    SDLGPUSimpleVertex *m_stagingMapped{nullptr};
    u32 m_stagingCount{0};

    // the staged vertex whose color a baked draw without colors gives all of its vertices: its instance in
    // m_vertexBuffer, bound as the second vertex buffer. consecutive draws with the same color share one
    static constexpr u32 NO_CONSTANT_COLOR{~0u};
    u32 m_constantColorVertex{NO_CONSTANT_COLOR};
    Color m_constantColor{};

    SDL_GPUBuffer *m_vertexBuffer{nullptr};
    SDL_GPUTransferBuffer *m_transferBuffer{nullptr};

    // immediate draws are indexed (absolute u32 into m_vertexBuffer), which keeps the vertex count of strips, fans and
    // quads as they become triangle lists and lets a draw join an earlier command without moving its vertices: a
    // command owns a chain of chunks of m_indices that flushDrawCommands() lays out back to back in m_indexBuffer
    static constexpr uSz MAX_STAGING_INDICES{MAX_STAGING_VERTS * 3};  // strips and fans need 3 indices per vertex
    static constexpr u32 NO_CHUNK{~0u};
    struct IndexChunk {
        u32 first;  // into m_indices
        u32 count;
        u32 next;  // into m_indexChunks
    };
    std::unique_ptr<u32[]> m_indices;
    u32 m_indexCount{0};
    std::vector<IndexChunk> m_indexChunks;

    SDL_GPUBuffer *m_indexBuffer{nullptr};
    SDL_GPUTransferBuffer *m_indexTransferBuffer{nullptr};

    // see reserveBlockIndices(). recorded draws refer to them by position, so that a grown buffer replaces the old one
    struct BlockIndexBuffer {
        std::vector<u16> pattern;
        u16 blockSize;
        u32 numBlocks;
        SDL_GPUBuffer *buffer;
    };
    std::vector<BlockIndexBuffer> m_blockIndexBuffers;

    // how many commands back recordDraw() looks for one that a draw can join
    static constexpr uSz REORDER_WINDOW{8};

    struct Viewport {
        vec2 pos;
        vec2 size;

        [[nodiscard]] bool operator==(const Viewport &) const = default;
    };

    struct Scissor {
        ivec2 pos;
        ivec2 size;

        [[nodiscard]] bool operator==(const Scissor &) const = default;
    };

    // pixel-space footprint of a draw or command, see recordDraw()
    struct Bounds {
        vec2 min;
        vec2 max;

        [[nodiscard]] bool overlaps(const Bounds &o, float pad) const {
            return min.x <= o.max.x + pad && o.min.x <= max.x + pad && min.y <= o.max.y + pad && o.min.y <= max.y + pad;
        }
        void add(const Bounds &o) {
            min = {Mc::min(min.x, o.min.x), Mc::min(min.y, o.min.y)};
            max = {Mc::max(max.x, o.max.x), Mc::max(max.y, o.max.y)};
        }
    };

    struct TextureBinding {
        SDL_GPUTexture *texture;
        SDL_GPUSampler *sampler;

        [[nodiscard]] bool operator==(const TextureBinding &) const = default;
    };

    // deferred draw batching
    struct DrawCommand {
        // vertex (or block index) range for baked draws. immediate draws reference their index chunks instead and get
        // their index range assigned here by flushDrawCommands() once the chunks are laid out
        u32 first;
        u32 count;
        u32 firstChunk;
        u32 lastChunk;

        SDL_GPUBuffer *bakedBuffer;  // nullptr for immediate (uses the shared staging buffers)
        u32 blockIndices;            // into m_blockIndexBuffers, NO_BLOCK_INDICES for a non-indexed baked draw

        SDL_GPUGraphicsPipeline *pipeline;

        // one per texture unit the shader samples, null after those
        std::array<TextureBinding, MAX_TEXTURE_UNITS> textures;

        // viewport
        Viewport viewport;

        // scissor
        Scissor scissor;

        // union of the draws in the command, only meaningful when hasBounds
        Bounds bounds;

        // uniform snapshot range (into m_uniformSnapshots) this draw needs pushed
        u32 uniformFirst;
        u8 uniformCount;

        // the instance of the vertex whose color goes to every vertex, NO_CONSTANT_COLOR for vertex colors
        u32 constantColor;

        // stencil
        u8 stencilRef;

        // scissor state
        bool scissorEnabled;

        bool hasBounds;
    };
    std::vector<DrawCommand> m_pendingDraws;

    // uniform block snapshots referenced by the draw commands. recordDraw() reuses the previous range while it holds
    // the same data, so runs of draws with identical uniforms share one snapshot (also through different shaders)
    struct UniformSnapshot {
        u32 dataOffset;  // into m_uniformData
        u16 size;
        u8 slot;
        bool isVertex;  // true=vertex, false=fragment
    };
    std::vector<UniformSnapshot> m_uniformSnapshots;
    std::vector<u8> m_uniformData;
    u32 m_lastSnapshotFirst{0};
    u8 m_lastSnapshotCount{0};

    // pipeline state that requires rebuild
    int m_stencilState{0};  // 0=off, 1=writing mask, 2=testing
    SDLGPUPrimitiveType m_currentPrimitiveType;
    bool m_depthTestEnabled{false};
    bool m_depthWriteEnabled{false};
    bool m_scissorEnabled{false};
    bool m_cullingEnabled{false};
    bool m_wireframeEnabled{false};

    u8 m_colorWriteMask{(1u << 0) | (1u << 1) | (1u << 2) | (1u << 3)};
    bool m_isPipelineDirty{true};

    // state
    Viewport m_viewport{.pos = {0.f, 0.f}, .size = {1.f, 1.f}};

    int m_maxFrameLatency{Env::cfg(OS::MAC) ? 2 : 1};
    bool m_vsyncEnabled{false};

    // cached present mode support (queried once at init)
    bool m_supportsSDRComposition{false};
    bool m_supportsImmediate{false};
    bool m_supportsMailbox{false};

    // 1x1 transparent black texture for units a shader samples while nothing is bound there (entirely transparent
    // images)
    SDL_GPUTexture *m_dummyTexture{nullptr};
    SDL_GPUSampler *m_dummySampler{nullptr};

    // currently bound texture+sampler per texture unit (set by SDLGPUImage/SDLGPURenderTarget)
    // atomic: releaseTexture/releaseSampler may CAS from loader threads
    std::array<std::atomic<SDL_GPUTexture *>, MAX_TEXTURE_UNITS> m_boundTextures{};
    std::array<std::atomic<SDL_GPUSampler *>, MAX_TEXTURE_UNITS> m_boundSamplers{};

    // render target stack
    struct RenderTargetState {
        SDL_GPUTexture *colorTarget;
        SDL_GPUTexture *depthTarget;
        SDL_GPUTexture *resolveTarget;
        // size of the targets, which scissor rects have to stay inside
        u32 width;
        u32 height;
        SDLGPUSampleCount sampleCount;  // SDL_GPU_SAMPLECOUNT_1 == 0
        // clear flags consumed by the next flushDrawCommands()
        Color clearColor;
        bool pendingClearColor;
        bool pendingClearDepth;
        bool pendingClearStencil;

        [[nodiscard]] bool hasClears() const { return pendingClearColor || pendingClearDepth || pendingClearStencil; }
    };
    std::vector<RenderTargetState> m_renderTargetStack;

    // render pass boundaries for deferred RT switching
    // each boundary marks the start of a new render pass at a given draw index
    struct RenderPassBoundary {
        RenderTargetState state;
        u32 drawIndex;
    };
    std::vector<RenderPassBoundary> m_renderPassBoundaries;

    RenderTargetState m_curRTState{
        .colorTarget = nullptr,
        .depthTarget = nullptr,
        .resolveTarget = nullptr,
        .width = 0,
        .height = 0,
        .sampleCount = 0,
        .clearColor = Colors::BLACK,
        .pendingClearColor = false,
        .pendingClearDepth = false,
        .pendingClearStencil = false,
    };

    // upload transfer buffer pool, bucketed by power-of-2 size class.
    // index = countr_zero(size) - POOL_MIN_LOG2
    static constexpr u32 UPLOAD_POOL_BUDGET = 512 * 1024 * 1024;  // max idle VRAM in pool
    // (is 512MB too much? eh, if you're using this renderer you probably have a good enough GPU, dunno how to query this)
    static constexpr u32 POOL_MIN_LOG2 = 2;      // 4 bytes (1x1 RGBA)
    static constexpr u32 POOL_NUM_CLASSES = 27;  // 2^2 .. 2^28 (256MB)
    static_assert(2 << (POOL_NUM_CLASSES + 1) == UPLOAD_POOL_BUDGET);

    Sync::mutex m_uploadTransferPoolMutex;
    std::array<std::vector<SDL_GPUTransferBuffer *>, POOL_NUM_CLASSES> m_uploadTransferPool{};
    u32 m_uploadTransferPoolBytes{0};

    // released buffers waiting for their upload to finish, swept back into the pool by the next acquire
    struct ParkedUploadBuffer {
        SDL_GPUFence *fence;
        SDL_GPUTransferBuffer *buf;
        u32 size;
    };
    std::vector<ParkedUploadBuffer> m_parkedUploadBuffers;

    // stats
    int m_statsNumDrawCalls{0};
    int m_statsNumUniformUploads{0};
    int m_statsNumVertexUploads{0};
    int m_statsNumIndexUploads{0};
    int m_statsNumRenderPasses{0};

    // headless mode cache
    bool m_isHeadless{false};
    std::vector<SDL_GPUFence *> m_headlessFrameFences;  // oldest first, see endScene()
};

#endif

#endif
