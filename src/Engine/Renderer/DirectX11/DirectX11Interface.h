//================ Copyright (c) 2017, PG, All rights reserved. =================//
//
// Purpose:		raw DirectX 11 graphics interface
//
// $NoKeywords: $dx11i
//===============================================================================//

#pragma once
#ifndef DIRECTX11INTERFACE_H
#define DIRECTX11INTERFACE_H
#include "config.h"

#ifdef MCENGINE_FEATURE_DIRECTX11

#include "BaseEnvironment.h"
#include "Graphics.h"
#include "Color.h"
#include "types.h"

#include <array>
#include <memory>
#include <optional>
#include <span>
#include <vector>

class DirectX11Shader;

struct IDXGIFactory2;
struct IDXGISwapChain1;

#if defined(__GNUC__) || defined(__clang__)
MC_DO_PRAGMA(GCC diagnostic ignored "-Wpragmas")
MC_DO_PRAGMA(GCC diagnostic ignored "-Wextern-c-compat")
MC_DO_PRAGMA(GCC diagnostic push)
#endif

#include "d3d11.h"

#if defined(__GNUC__) || defined(__clang__)
MC_DO_PRAGMA(GCC diagnostic pop)
#endif

namespace dynutils {
using lib_obj = struct lib_obj;
}

// calling convention handling
// libdxvk-native's header is wrong, it's __stdcall internally
#ifdef _WIN32
#define D3D11_CALL WINAPI
#else
#define D3D11_CALL __stdcall
#endif

using D3D11CreateDevice_t = HRESULT D3D11_CALL(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT,
                                               const D3D_FEATURE_LEVEL *, UINT, UINT, ID3D11Device **,
                                               D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);

class DirectX11Interface final : public Graphics {
    NOCOPY_NOMOVE(DirectX11Interface)
   public:
    struct SimpleVertex {
        vec3 pos;
        Color col;
        vec2 tex;
    };
    static_assert(sizeof(SimpleVertex) == 24);

   public:
    DirectX11Interface(HWND hwnd);
    ~DirectX11Interface() override;

    // scene
    void beginScene() override;
    void endScene() override;

    // depth buffer
    void clearDepthBuffer() override;

    // 3d type drawing
    void drawVAO(VertexArrayObject *vao) override;

    // TODO (?): unused currently
    [[deprecated("not implemented")]] void pushStencil() override { ; }
    [[deprecated("not implemented")]] void fillStencil(bool /*inside*/) override { ; }
    [[deprecated("not implemented")]] void popStencil() override { ; }

    // renderer settings
    void setClipping(bool enabled) override;
    [[deprecated("not implemented")]] void setAlphaTesting(bool enabled) override;
    [[deprecated("not implemented")]] void setAlphaTestFunc(DrawCompareFunc alphaFunc, float ref) override;
    void setBlending(bool enabled) override;
    void setBlendMode(DrawBlendMode blendMode) override;
    void setDepthBuffer(bool enabled) override;
    void setCulling(bool culling) override;
    void setColorWriting(bool r, bool g, bool b, bool a) final;
    void setAntialiasing(bool aa) override;
    void setWireframe(bool enabled) override;

    // renderer actions
    void flush() override;

    // renderer info
    [[nodiscard]] inline std::string_view getName() const override { return "DirectX11"; }
    [[nodiscard]] vec2 getResolution() const override { return this->vResolution; }
    std::string_view getVendor() override { return this->gpuVendor; }
    std::string_view getModel() override { return this->gpuModel; }
    std::string_view getVersion() override { return this->gpuDriverVersion; }
    int getVRAMTotal() override { return this->vramTotal; }
    int getVRAMRemaining() override;

    // device settings
    void setVSync(bool vsync) override;

    // callbacks
    void onResolutionChange(vec2 newResolution) override;
    void onRestored() override;

    // factory
    Image *createImage(std::string filePath, bool mipmapped, bool keepInSystemMemory) override;
    Image *createImage(int width, int height, bool mipmapped, bool keepInSystemMemory) override;
    RenderTarget *createRenderTarget(int x, int y, int width, int height, MultisampleType multiSampleType) override;
    Shader *createShaderFromSource(std::string_view vertexShader, std::string_view fragmentShader) override;
    VertexArrayObject *createVertexArrayObject(DrawPrimitive primitive, DrawUsageType usage,
                                               bool keepInSystemMemory) override;

    // ILLEGAL:
    // makes draws go through this shader, or through the default shaders if null
    void setActiveShader(DirectX11Shader *shader) { this->activeShader = shader; }
    inline ID3D11Device *getDevice() const { return this->device; }
    inline ID3D11DeviceContext *getDeviceContext() const { return this->deviceContext; }
    inline IDXGISwapChain1 *getSwapChain() const { return this->swapChain; }
    inline DirectX11Shader *getActiveShader() const { return this->activeShader; }
    // forgets a shader that is going away
    void clearActiveShader(DirectX11Shader *shader);

    // the shared index buffer of the vaos with this pattern (see VertexArrayObject::setBlockIndices), grown to
    // numBlocks. what getBlockIndexBuffer() takes, NO_BLOCK_INDICES if it couldn't be created
    u32 reserveBlockIndices(std::span<const u16> pattern, u16 blockSize, u32 numBlocks);
    [[nodiscard]] inline ID3D11Buffer *getBlockIndexBuffer(u32 blockIndices) const {
        return this->blockIndexBuffers[blockIndices].buffer;
    }
    static constexpr u32 NO_BLOCK_INDICES{~0u};

   protected:
    bool init() final;

    // 2d clipping
    void setClipRect(const McRect &clipRect) override;
    [[nodiscard]] std::array<int, 4> getViewport() const override;
    void setViewport(int x, int y, int width, int height) override;

    void onTransformUpdate() final;
    std::vector<u8> getScreenshot(bool withAlpha) override;

    // frame latency
    void onSyncBehaviorChanged(const float newValue);
    void onFramecountNumChanged(const float newValue);

   private:
    static int primitiveToDirectX(DrawPrimitive primitive);
    [[deprecated("not implemented")]] static int compareFuncToDirectX(DrawCompareFunc compareFunc);

    // clipping for drawImage
    [[nodiscard]] vec2 getSmoothClipMin(const McRect &clipRect) const override;

    DXGI_MODE_DESC queryCurrentSwapchainDesc() const;

    // binds the shader of a draw and brings it up to date. constantColor = every vertex gets the current color, from
    // the second vertex buffer
    void prepareDraw(bool textured, bool constantColor);

    // batched vertex upload and drawing
    void uploadAndDrawVertexBatch(D3D_PRIMITIVE_TOPOLOGY topology);

   private:
    // state and initialization settings
    static constexpr size_t MAX_VERTEX_BUFFER_VERTS{16384};

    D3D11_BUFFER_DESC vertexBufferDesc{
        .ByteWidth = static_cast<UINT>(sizeof(SimpleVertex) * MAX_VERTEX_BUFFER_VERTS),
        .Usage = D3D11_USAGE_DYNAMIC,
        .BindFlags = D3D11_BIND_VERTEX_BUFFER,
        .CPUAccessFlags = D3D11_CPU_ACCESS_WRITE,  // due to USAGE_DYNAMIC
        .MiscFlags = 0,
        .StructureByteStride = 0,
    };

    static constexpr const D3D11_RENDER_TARGET_BLEND_DESC INIT_RTBLEND{
        .BlendEnable = true,
        .SrcBlend = D3D11_BLEND_SRC_ALPHA,
        .DestBlend = D3D11_BLEND_INV_SRC_ALPHA,
        .BlendOp = D3D11_BLEND_OP_ADD,
        .SrcBlendAlpha = D3D11_BLEND_SRC_ALPHA,
        .DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA,
        .BlendOpAlpha = D3D11_BLEND_OP_ADD,
        .RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL,
    };

    D3D11_BLEND_DESC blendDesc{.AlphaToCoverageEnable = FALSE,
                               .IndependentBlendEnable = FALSE,
                               .RenderTarget{INIT_RTBLEND, INIT_RTBLEND, INIT_RTBLEND, INIT_RTBLEND, INIT_RTBLEND,
                                             INIT_RTBLEND, INIT_RTBLEND, INIT_RTBLEND}};

    D3D11_DEPTH_STENCIL_DESC depthStencilDesc{.DepthEnable = FALSE,
                                              .DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO,
                                              .DepthFunc = D3D11_COMPARISON_LESS,
                                              .StencilEnable = FALSE,
                                              .StencilReadMask = 0,   // see OMSetDepthStencilState()
                                              .StencilWriteMask = 0,  // see OMSetDepthStencilState()
                                              .FrontFace{
                                                  .StencilFailOp = D3D11_STENCIL_OP_ZERO,
                                                  .StencilDepthFailOp = D3D11_STENCIL_OP_ZERO,
                                                  .StencilPassOp = D3D11_STENCIL_OP_ZERO,
                                                  .StencilFunc = D3D11_COMPARISON_ALWAYS,
                                              },
                                              .BackFace{
                                                  .StencilFailOp = D3D11_STENCIL_OP_ZERO,
                                                  .StencilDepthFailOp = D3D11_STENCIL_OP_ZERO,
                                                  .StencilPassOp = D3D11_STENCIL_OP_ZERO,
                                                  .StencilFunc = D3D11_COMPARISON_ALWAYS,
                                              }};

    D3D11_RASTERIZER_DESC rasterizerDesc{
        .FillMode = D3D11_FILL_SOLID,
        .CullMode = D3D11_CULL_NONE,
        .FrontCounterClockwise = TRUE,
        .DepthBias = D3D11_DEFAULT_DEPTH_BIAS,
        .DepthBiasClamp = D3D11_DEFAULT_DEPTH_BIAS_CLAMP,
        .SlopeScaledDepthBias = D3D11_DEFAULT_SLOPE_SCALED_DEPTH_BIAS,
        .DepthClipEnable = TRUE,  // (clipping, not depth buffer!)
        .ScissorEnable = FALSE,
        .MultisampleEnable = FALSE,
        .AntialiasedLineEnable = FALSE,
    };

    // backbuffer descriptor
    DXGI_MODE_DESC swapChainModeDesc{
        .Width = 0,  // to be initialized after swapchain creation
        .Height = 0,
        .RefreshRate = {.Numerator = 0, .Denominator = 1},
        // NOTE: DXGI_FORMAT_R8G8B8A8_UNORM has the broadest compatibility range
        .Format = DXGI_FORMAT_R8G8B8A8_UNORM,
        .ScanlineOrdering = DXGI_MODE_SCANLINE_ORDER_UNSPECIFIED,
        .Scaling = DXGI_MODE_SCALING_CENTERED,
    };

   private:
    // renderer
    vec2 vResolution{};  // to be initialized after swapchain creation

    std::string gpuVendor{"?"};
    std::string gpuModel{"?"};
    std::string gpuDriverVersion{"?"};

    int vramTotal{0};

    // device context
    HWND hwnd{};

    // swapchain
    IDXGISwapChain1 *swapChain{nullptr};
    IDXGIFactory2 *dxgiFactory{nullptr};
    IDXGIAdapter *dxgiAdapter{nullptr};
    IDXGIDevice *dxgiDevice{nullptr};
    IDXGIDevice1 *dxgiDevice1{nullptr};  // may remain NULL

    // d3d
    ID3D11Device *device{nullptr};
    ID3D11DeviceContext *deviceContext{nullptr};
    ID3D11RenderTargetView *frameBuffer{nullptr};
    ID3D11Texture2D *frameBufferDepthStencilTexture{nullptr};
    ID3D11DepthStencilView *frameBufferDepthStencilView{nullptr};

    ID3D11RasterizerState *rasterizerState{nullptr};
    ID3D11DepthStencilState *depthStencilState{nullptr};
    ID3D11BlendState *blendState{nullptr};

    // the default shaders, by whether the draw is textured. separate shaders, since untextured draws would pay for the
    // texture read of a shared one even behind a branch
    std::array<std::unique_ptr<DirectX11Shader>, 2> defaultShaders;

    // the shader on the device context, and whether with its constant color input layout
    DirectX11Shader *boundShader{nullptr};
    bool bBoundConstantColor{false};

    // the second vertex buffer: one color, what it holds now
    ID3D11Buffer *constantColorBuffer{nullptr};
    std::optional<Color> constantColor;

    std::vector<SimpleVertex> vertices;
    ID3D11Buffer *vertexBuffer{nullptr};
    size_t iVertexBufferNumVertexOffsetCounter{0};

    // see reserveBlockIndices(). vaos refer to them by position, so that a grown buffer replaces the old one
    struct BlockIndexBuffer {
        std::vector<u16> pattern;
        u16 blockSize;
        u32 numBlocks;
        ID3D11Buffer *buffer;
    };
    std::vector<BlockIndexBuffer> blockIndexBuffers;

    // persistent vars
    DirectX11Shader *activeShader{nullptr};  // the enabled shader, or null while draws go through the default ones
    bool bVSync{false};
    bool bWasMinimized{false};  // hack?
    const bool bFlipping;
    const UINT swapChainCreateFlags;

    // frame latency
    bool bFrameLatencyDisabled{false};
    unsigned int iMaxFrameLatency{1};

    // stats
    int iStatsNumDrawCalls{0};

    // dynloading
    static dynutils::lib_obj *s_d3d11Handle;
    static D3D11CreateDevice_t *s_d3dCreateDeviceFunc;

    static bool loadLibs();

    struct OcclusionListener;
    friend struct OcclusionListener;
    std::unique_ptr<OcclusionListener> minimizeListener;
};

#endif

#endif
