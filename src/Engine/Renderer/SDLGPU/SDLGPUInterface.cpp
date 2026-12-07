//================ Copyright (c) 2026, WH, All rights reserved. =================//
//
// Purpose:		raw SDL_gpu graphics interface
//
// $NoKeywords: $sdlgpui
//===============================================================================//
#include "config.h"

#ifdef MCENGINE_FEATURE_SDLGPU

#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_hints.h>

#include "SDLGPUInterface.h"

#include "SDLGPUImage.h"
#include "SDLGPURenderTarget.h"
#include "SDLGPUShader.h"
#include "SDLGPUVertexArrayObject.h"

#include "Algorithms.h"
#include "MakeDelegateWrapper.h"
#include "Camera.h"
#include "ConVar.h"
#include "Engine.h"
#include "Logging.h"
#include "Font.h"
#include "VertexArrayObject.h"
#include "Environment.h"
#include "VisualProfiler.h"
#include "ContainerRanges.h"
#include "Startup.h"
#include "CStrView.h"
#include "Thread.h"

#include "Graphics_private.h"

#include "binary_embed.h"

#include <cstring>
#include <iterator>
#include <limits>
#include <string_view>
#include <utility>

#define DEBUG_SDLGPU false

static_assert(SDLGPUInterface::DEFAULT_TEXTURE_FORMAT == (SDLGPUTextureFormat)SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM);

SDLGPUInterface::SDLGPUInterface(SDL_Window *window)
    : ModernGraphicsShared(),
      m_window(window),
      m_currentPrimitiveType(SDL_GPU_PRIMITIVETYPE_TRIANGLELIST),
      m_isHeadless(env->isHeadless()) {}

SDLGPUInterface::~SDLGPUInterface() {
    cv::r_sync_max_frames.removeAllCallbacks();  // release callback

    if(m_device) {
        submitUploads();
        SDL_WaitForGPUIdle(m_device);

        if(m_cmdBuf) {
            SDL_CancelGPUCommandBuffer(m_cmdBuf);
            m_cmdBuf = nullptr;
        }

        for(auto *fence : m_headlessFrameFences) SDL_ReleaseGPUFence(m_device, fence);
        for(auto &parked : m_parkedUploadBuffers) {
            SDL_ReleaseGPUFence(m_device, parked.fence);
            SDL_ReleaseGPUTransferBuffer(m_device, parked.buf);
        }
        for(auto &bucket : m_uploadTransferPool) {
            for(auto *buf : bucket) SDL_ReleaseGPUTransferBuffer(m_device, buf);
        }

        for(auto &[key, pipeline] : m_pipelineCache) SDL_ReleaseGPUGraphicsPipeline(m_device, pipeline);
        m_pipelineCache.clear();
        if(m_vertexBuffer) SDL_ReleaseGPUBuffer(m_device, m_vertexBuffer);
        if(m_indexBuffer) SDL_ReleaseGPUBuffer(m_device, m_indexBuffer);
        for(const auto &indices : m_blockIndexBuffers) SDL_ReleaseGPUBuffer(m_device, indices.buffer);
        if(m_stagingMapped) SDL_UnmapGPUTransferBuffer(m_device, m_transferBuffer);
        if(m_transferBuffer) SDL_ReleaseGPUTransferBuffer(m_device, m_transferBuffer);
        if(m_indexTransferBuffer) SDL_ReleaseGPUTransferBuffer(m_device, m_indexTransferBuffer);
        if(m_depthTexture) SDL_ReleaseGPUTexture(m_device, m_depthTexture);
        if(m_backbuffer) SDL_ReleaseGPUTexture(m_device, m_backbuffer);
        if(m_dummySampler) SDL_ReleaseGPUSampler(m_device, m_dummySampler);
        if(m_whiteTexture) SDL_ReleaseGPUTexture(m_device, m_whiteTexture);
        if(m_dummyTexture) SDL_ReleaseGPUTexture(m_device, m_dummyTexture);
        m_defaultShader.reset();
        m_activeShader = nullptr;

        SDL_ReleaseWindowFromGPUDevice(m_device, m_window);
        SDL_DestroyGPUDevice(m_device);
    }
}

std::string_view SDLGPUInterface::getDriver() const { return SDL_GetGPUDeviceDriver(m_device); }

bool SDLGPUInterface::init() {
    std::string drivers;
    {
        const int numDrivers = SDL_GetNumGPUDrivers();
        for(int i = 0; i < numDrivers; ++i) {
            drivers += fmt::format("{} ", SDL_GetGPUDriver(i));
        }
        if(!drivers.empty()) {
            drivers.pop_back();
        }
        debugLog("SDLGPUInterface: Available drivers: {}", drivers);
    }

    // create GPU device
    // on windows, try D3D12 (DXIL) first, then fall back to vulkan (SPIRV)
    // on macOS, try Metal (MSL) first, then fall back to vulkan
    struct SDLGPUBackend {
        enum : u8 { METAL, DIRECT3D12, VULKAN } type;
        // clang-format off
        [[nodiscard]] const char *shaderPropString() const { switch(type) {
                case METAL:      return SDL_PROP_GPU_DEVICE_CREATE_SHADERS_MSL_BOOLEAN;
                case DIRECT3D12: return SDL_PROP_GPU_DEVICE_CREATE_SHADERS_DXIL_BOOLEAN;
                case VULKAN:     return SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN; } std::unreachable(); }
        [[nodiscard]] const char *name() const { switch(type) {
                case METAL:      return "metal";
                case DIRECT3D12: return "direct3d12";
                case VULKAN:     return "vulkan"; } std::unreachable(); }
        // clang-format on
    };
    std::vector<SDLGPUBackend> initOrder;
    const bool metalAvailable = drivers.contains("metal");
    const bool vkAvailable = drivers.contains("vulkan");
    const bool d3dAvailable = drivers.contains("direct3d12");
    if(metalAvailable) initOrder.emplace_back(SDLGPUBackend::METAL);
    if(d3dAvailable) initOrder.emplace_back(SDLGPUBackend::DIRECT3D12);
    if(vkAvailable) initOrder.emplace_back(SDLGPUBackend::VULKAN);
    if(initOrder.empty()) {
        debugLog("SDLGPUInterface: No compatible drivers available!");
        return false;
    }

    // the driver asked for (by -sdlgpu <driver> or r_renderer) goes first
    if(const auto it = Mc::ranges::find(initOrder, Mc::Startup::get().sdlgpuDriver,
                                        [](const SDLGPUBackend &backend) { return std::string_view{backend.name()}; });
       it != initOrder.end()) {
        Mc::rotate(initOrder.begin(), it, std::next(it));
        if constexpr(Env::cfg(OS::MAC)) {
            if(initOrder.front().type == SDLGPUBackend::VULKAN) {
                const auto vkLoaderLib = "/opt/homebrew/lib/libvulkan.dylib"_csv;
                if(Environment::fileExists(vkLoaderLib)) {
                    SDL_SetHintWithPriority(SDL_HINT_VULKAN_LIBRARY, vkLoaderLib.c_str(), SDL_HINT_NORMAL);
                }
                // try to automatically use kosmickrisp/moltenvk if they exist
                for(const auto icdFile : {"/opt/homebrew/etc/vulkan/icd.d/MoltenVK_icd.json"_csv,
                                          "/opt/homebrew/share/vulkan/icd.d/kosmickrisp_mesa_icd.aarch64.json"_csv}) {
                    if(!Environment::fileExists(icdFile)) continue;
                    // don't override env var if already set, just add the file to the end of the path
                    std::string value = Environment::getEnvVariable("VK_DRIVER_FILES");
                    if(!value.empty()) value.append(":");
                    value.append(icdFile);
                    Environment::setEnvVariable("VK_DRIVER_FILES", value);
                }
            }
        }
    }

    static constexpr const auto tryInit = [](SDLGPUBackend backend) -> SDL_GPUDevice * {
        const SDL_PropertiesID props = SDL_CreateProperties();
        assert(props > 0);
        SDL_SetStringProperty(props, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, backend.name());
        SDL_SetBooleanProperty(props, backend.shaderPropString(), true);
        SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, DEBUG_SDLGPU);
        SDL_GPUDevice *ret = SDL_CreateGPUDeviceWithProperties(props);
        SDL_DestroyProperties(props);
        return ret;
    };
    if(!(m_device = tryInit(initOrder[0]))) {
        if(initOrder.size() > 1) {
            debugLog("SDLGPUInterface: {} unavailable ({}), trying {}...", initOrder[0].name(), SDL_GetError(),
                     initOrder[1].name());
            if(!(m_device = tryInit(initOrder[1]))) {
                debugLog("SDLGPUInterface: Failed to create GPU device: {}", SDL_GetError());
                return false;
            }
        } else {
            debugLog("SDLGPUInterface: Failed to create GPU device: {}", SDL_GetError());
            return false;
        }
    }

    const std::string driver = SDL_GetGPUDeviceDriver(m_device);
    debugLog("SDLGPUInterface: GPU driver: {}", driver);

    // build renderer query string cache (for VProf, mainly)
    m_rendererName = fmt::format("SDLGPUInterface ({})", driver);
    if(m_devProps = SDL_GetGPUDeviceProperties(m_device); m_devProps != 0) {
        m_gpuVendor = SDL_GetStringProperty(m_devProps, SDL_PROP_GPU_DEVICE_DRIVER_NAME_STRING, "?");
        m_gpuModel = SDL_GetStringProperty(m_devProps, SDL_PROP_GPU_DEVICE_NAME_STRING, "?");
        m_gpuDriverVersion = SDL_GetStringProperty(m_devProps, SDL_PROP_GPU_DEVICE_DRIVER_VERSION_STRING, "?");
    }

    // claim window
    if(!SDL_ClaimWindowForGPUDevice(m_device, m_window)) {
        debugLog("SDLGPUInterface: Failed to claim window: {}", SDL_GetError());
        return false;
    }

    // this can be B8G8R8A or R8G8B8A, we can't specify it
    SDLGPUTextureFormat swapchainFormat = SDL_GetGPUSwapchainTextureFormat(m_device, m_window);

    // cache supported present modes
    m_supportsSDRComposition =
        SDL_WindowSupportsGPUSwapchainComposition(m_device, m_window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR);
    if(m_supportsSDRComposition) {
        m_supportsImmediate = SDL_WindowSupportsGPUPresentMode(m_device, m_window, SDL_GPU_PRESENTMODE_IMMEDIATE);
        m_supportsMailbox = SDL_WindowSupportsGPUPresentMode(m_device, m_window, SDL_GPU_PRESENTMODE_MAILBOX);
    } else {
        debugLog("SDLGPUInterface: swapchain composition not supported: {}", SDL_GetError());
    }

    if constexpr(Env::cfg(BUILD::DEBUG)) {
        debugLog(
            "SDLGPUInterface: swapchain format {} supports SDR comp.: {} supports immediate: {} supports mailbox: {}",
            swapchainFormat, m_supportsSDRComposition, m_supportsImmediate, m_supportsMailbox);
    }

    // create default shader
    m_defaultShader.reset(static_cast<SDLGPUShader *>(createShaderFromSource(
        std::string_view(reinterpret_cast<const char *>(VK_default_vsh), static_cast<uSz>(VK_default_vsh_size)),
        std::string_view(reinterpret_cast<const char *>(VK_default_fsh), static_cast<uSz>(VK_default_fsh_size)))));
    m_defaultShader->loadAsync();
    m_defaultShader->load();

    if(!m_defaultShader->isReady()) {
        debugLog("SDLGPUInterface: Failed to create default shaders");
        return false;
    }

    m_activeShader = m_defaultShader.get();

    // create the vertex and index buffers for immediate draws, plus the transfer buffers that fill them
    SDL_GPUBufferCreateInfo bufInfo{
        .usage = SDL_GPU_BUFFERUSAGE_VERTEX,
        .size = static_cast<Uint32>(sizeof(SDLGPUSimpleVertex) * MAX_STAGING_VERTS),
        .props = 0,
    };
    m_vertexBuffer = SDL_CreateGPUBuffer(m_device, &bufInfo);
    bufInfo.usage = SDL_GPU_BUFFERUSAGE_INDEX;
    bufInfo.size = static_cast<Uint32>(sizeof(u32) * MAX_STAGING_INDICES);
    m_indexBuffer = SDL_CreateGPUBuffer(m_device, &bufInfo);
    if(!m_vertexBuffer || !m_indexBuffer) {
        debugLog("SDLGPUInterface: Failed to create vertex/index buffer: {}", SDL_GetError());
        return false;
    }

    SDL_GPUTransferBufferCreateInfo tbInfo{
        .usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
        .size = static_cast<Uint32>(sizeof(SDLGPUSimpleVertex) * MAX_STAGING_VERTS),
        .props = 0,
    };
    m_transferBuffer = SDL_CreateGPUTransferBuffer(m_device, &tbInfo);
    tbInfo.size = static_cast<Uint32>(sizeof(u32) * MAX_STAGING_INDICES);
    m_indexTransferBuffer = SDL_CreateGPUTransferBuffer(m_device, &tbInfo);
    if(!m_transferBuffer || !m_indexTransferBuffer) {
        debugLog("SDLGPUInterface: Failed to create transfer buffer: {}", SDL_GetError());
        return false;
    }
    m_indices = std::make_unique_for_overwrite<u32[]>(MAX_STAGING_INDICES);

    // create the 1x1 transparent black and white textures (SDL_gpu requires all sampler bindings to be satisfied even
    // when unused, and untextured immediate draws sample the white one)
    {
        SDL_GPUTextureCreateInfo texInfo{
            .type = SDL_GPU_TEXTURETYPE_2D,
            .format = (SDL_GPUTextureFormat)DEFAULT_TEXTURE_FORMAT,
            .usage = SDL_GPU_TEXTUREUSAGE_SAMPLER,
            .width = 1,
            .height = 1,
            .layer_count_or_depth = 1,
            .num_levels = 1,
            .sample_count = SDL_GPU_SAMPLECOUNT_1,
            .props = 0,
        };
        m_dummyTexture = SDL_CreateGPUTexture(m_device, &texInfo);
        m_whiteTexture = SDL_CreateGPUTexture(m_device, &texInfo);

        SDL_GPUSamplerCreateInfo sampInfo{};
        sampInfo.min_filter = SDL_GPU_FILTER_NEAREST;
        sampInfo.mag_filter = SDL_GPU_FILTER_NEAREST;
        m_dummySampler = SDL_CreateGPUSampler(m_device, &sampInfo);

        if(m_dummyTexture && m_whiteTexture && m_dummySampler) {
            const Color pixels[2] = {Color{}, Colors::WHITE};
            SDL_GPUTransferBufferCreateInfo dummyTbInfo{
                .usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
                .size = sizeof(pixels),
                .props = 0,
            };
            if(auto *tb = SDL_CreateGPUTransferBuffer(m_device, &dummyTbInfo)) {
                if(void *mapped = SDL_MapGPUTransferBuffer(m_device, tb, false)) {
                    std::memcpy(mapped, &pixels[0], sizeof(pixels));
                    SDL_UnmapGPUTransferBuffer(m_device, tb);
                }

                if(auto *cmd = SDL_AcquireGPUCommandBuffer(m_device)) {
                    if(auto *cp = SDL_BeginGPUCopyPass(cmd)) {
                        SDL_GPUTextureTransferInfo src{};
                        src.transfer_buffer = tb;

                        SDL_GPUTextureRegion dst{};
                        dst.w = 1;
                        dst.h = 1;
                        dst.d = 1;

                        src.offset = 0;
                        dst.texture = m_dummyTexture;
                        SDL_UploadToGPUTexture(cp, &src, &dst, false);
                        src.offset = sizeof(pixels[0]);
                        dst.texture = m_whiteTexture;
                        SDL_UploadToGPUTexture(cp, &src, &dst, false);
                        SDL_EndGPUCopyPass(cp);
                    }
                    SDL_SubmitGPUCommandBuffer(cmd);
                }

                SDL_ReleaseGPUTransferBuffer(m_device, tb);
            }
        }
    }

    // create initial backbuffer and viewport
    onResolutionChange(env->getWindowSize());

    // create initial pipeline
    createPipeline();
    m_isPipelineDirty = false;

    if(!SDL_SetGPUAllowedFramesInFlight(m_device, m_maxFrameLatency)) {
        debugLog("SDLGPUInterface: Failed to set max frames in flight to {}: {}", m_maxFrameLatency, SDL_GetError());
        // it's default to 2 in SDL, so if we failed to change it, set it to 2
        m_maxFrameLatency = 2;
    } else {
        // only set callbacks/values on this if we succeeded
        cv::r_sync_max_frames.setDefaultDouble(m_maxFrameLatency);
        cv::r_sync_max_frames.setCallback(SA::MakeDelegate<&SDLGPUInterface::onFramecountNumChanged>(this));
    }

    return true;
}

void SDLGPUInterface::createPipeline() {
    PipelineKey key{
        .vertexShader = m_activeShader->getVertexShader(),
        .fragmentShader = m_activeShader->getFragmentShader(),
        .primitiveType = m_currentPrimitiveType,
        .blendMode = m_data->currentBlendMode,
        .sampleCount = m_curRTState.sampleCount,
        .stencilState = (u8)m_stencilState,
        .blendingEnabled = m_data->bBlendingEnabled,
        .depthTestEnabled = m_depthTestEnabled,
        .depthWriteEnabled = m_depthWriteEnabled,
        .wireframe = m_wireframeEnabled,
        .cullingEnabled = m_cullingEnabled,
        .colorWriteMask = m_colorWriteMask,
    };

    auto it = m_pipelineCache.find(key);
    if(it != m_pipelineCache.end()) {
        m_currentPipeline = it->second;
        return;
    }

    // vertex layout: pos(vec3) + col(rgba8) + tex(vec2) = 24 bytes
    SDL_GPUVertexAttribute vertexAttributes[3] = {
        {.location = 0, .buffer_slot = 0, .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, .offset = 0},
        {.location = 1, .buffer_slot = 0, .format = SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, .offset = sizeof(vec3)},
        {.location = 2,
         .buffer_slot = 0,
         .format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2,
         .offset = sizeof(vec3) + sizeof(SDLGPUSimpleVertex::col)},
    };

    SDL_GPUVertexBufferDescription vertexBufferDesc{
        .slot = 0,
        .pitch = sizeof(SDLGPUSimpleVertex),
        .input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX,
        .instance_step_rate = 0,
    };

    SDL_GPUVertexInputState vertexInputState{
        .vertex_buffer_descriptions = &vertexBufferDesc,
        .num_vertex_buffers = 1,
        .vertex_attributes = &vertexAttributes[0],
        .num_vertex_attributes = 3,
    };

    // blend state
    SDL_GPUColorTargetBlendState blendState{};
    blendState.enable_blend = m_data->bBlendingEnabled;
    blendState.color_write_mask = m_colorWriteMask;

    if(m_data->bBlendingEnabled) {
        switch(m_data->currentBlendMode) {
            case DrawBlendMode::ALPHA:
                blendState.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
                blendState.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
                blendState.color_blend_op = SDL_GPU_BLENDOP_ADD;
                blendState.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
                blendState.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
                blendState.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
                break;
            case DrawBlendMode::ADDITIVE:
                blendState.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
                blendState.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
                blendState.color_blend_op = SDL_GPU_BLENDOP_ADD;
                blendState.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
                blendState.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
                blendState.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
                break;
            case DrawBlendMode::PREMUL_ALPHA:
                blendState.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
                blendState.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
                blendState.color_blend_op = SDL_GPU_BLENDOP_ADD;
                blendState.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
                blendState.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
                blendState.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
                break;
            case DrawBlendMode::PREMUL_COLOR:
                blendState.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
                blendState.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
                blendState.color_blend_op = SDL_GPU_BLENDOP_ADD;
                blendState.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
                blendState.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
                blendState.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
                break;
            case DrawBlendMode::MAX:
                blendState.src_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
                blendState.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
                blendState.color_blend_op = SDL_GPU_BLENDOP_MAX;
                blendState.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
                blendState.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
                blendState.alpha_blend_op = SDL_GPU_BLENDOP_MAX;
                break;
        }
    }

    SDL_GPUColorTargetDescription colorTarget{};
    colorTarget.format = (SDL_GPUTextureFormat)DEFAULT_TEXTURE_FORMAT;
    colorTarget.blend_state = blendState;

    SDL_GPUGraphicsPipelineTargetInfo targetInfo{};
    targetInfo.color_target_descriptions = &colorTarget;
    targetInfo.num_color_targets = 1;
    targetInfo.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT;
    targetInfo.has_depth_stencil_target = true;

    SDL_GPURasterizerState rasterizerState{};
    rasterizerState.fill_mode = m_wireframeEnabled ? SDL_GPU_FILLMODE_LINE : SDL_GPU_FILLMODE_FILL;
    rasterizerState.cull_mode = m_cullingEnabled ? SDL_GPU_CULLMODE_BACK : SDL_GPU_CULLMODE_NONE;
    rasterizerState.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;

    SDL_GPUMultisampleState multisampleState{};
    multisampleState.sample_count = (SDL_GPUSampleCount)key.sampleCount;

    SDL_GPUDepthStencilState depthStencilState{};
    depthStencilState.compare_op = SDL_GPU_COMPAREOP_LESS;
    depthStencilState.enable_depth_test = m_depthTestEnabled;
    depthStencilState.enable_depth_write = m_depthWriteEnabled;

    if(m_stencilState == 1) {
        // writing mask: always pass, replace stencil with 1
        depthStencilState.enable_stencil_test = true;
        depthStencilState.front_stencil_state = {
            .fail_op = SDL_GPU_STENCILOP_REPLACE,
            .pass_op = SDL_GPU_STENCILOP_REPLACE,
            .depth_fail_op = SDL_GPU_STENCILOP_REPLACE,
            .compare_op = SDL_GPU_COMPAREOP_ALWAYS,
        };
        depthStencilState.back_stencil_state = depthStencilState.front_stencil_state;
        depthStencilState.compare_mask = 0xFF;
        depthStencilState.write_mask = 0xFF;
    } else if(m_stencilState == 2) {
        // test inside: draw where stencil != 0
        depthStencilState.enable_stencil_test = true;
        depthStencilState.front_stencil_state = {
            .fail_op = SDL_GPU_STENCILOP_KEEP,
            .pass_op = SDL_GPU_STENCILOP_KEEP,
            .depth_fail_op = SDL_GPU_STENCILOP_KEEP,
            .compare_op = SDL_GPU_COMPAREOP_NOT_EQUAL,
        };
        depthStencilState.back_stencil_state = depthStencilState.front_stencil_state;
        depthStencilState.compare_mask = 0xFF;
        depthStencilState.write_mask = 0x00;
    } else if(m_stencilState == 3) {
        // test outside: draw where stencil == 0
        depthStencilState.enable_stencil_test = true;
        depthStencilState.front_stencil_state = {
            .fail_op = SDL_GPU_STENCILOP_KEEP,
            .pass_op = SDL_GPU_STENCILOP_KEEP,
            .depth_fail_op = SDL_GPU_STENCILOP_KEEP,
            .compare_op = SDL_GPU_COMPAREOP_EQUAL,
        };
        depthStencilState.back_stencil_state = depthStencilState.front_stencil_state;
        depthStencilState.compare_mask = 0xFF;
        depthStencilState.write_mask = 0x00;
    }

    SDL_GPUGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.vertex_shader = key.vertexShader;
    pipelineInfo.fragment_shader = key.fragmentShader;
    pipelineInfo.vertex_input_state = vertexInputState;
    pipelineInfo.primitive_type = (SDL_GPUPrimitiveType)m_currentPrimitiveType;
    pipelineInfo.rasterizer_state = rasterizerState;
    pipelineInfo.multisample_state = multisampleState;
    pipelineInfo.depth_stencil_state = depthStencilState;
    pipelineInfo.target_info = targetInfo;

    m_currentPipeline = SDL_CreateGPUGraphicsPipeline(m_device, &pipelineInfo);
    if(!m_currentPipeline) {
        debugLog("SDLGPUInterface: Failed to create graphics pipeline: {}", SDL_GetError());
    } else {
        m_pipelineCache.emplace(key, m_currentPipeline);
    }
}

void SDLGPUInterface::rebuildPipeline() {
    if(!m_isPipelineDirty || !m_device) return;
    createPipeline();
    m_isPipelineDirty = false;
}

bool SDLGPUInterface::createDepthTexture(u32 width, u32 height) {
    if(m_depthTexture && m_depthTextureWidth == width && m_depthTextureHeight == height) return true;

    if(m_depthTexture) SDL_ReleaseGPUTexture(m_device, m_depthTexture);

    SDL_GPUTextureCreateInfo depthInfo{
        .type = SDL_GPU_TEXTURETYPE_2D,
        .format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT,
        .usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET,
        .width = width,
        .height = height,
        .layer_count_or_depth = 1,
        .num_levels = 1,
        .sample_count = SDL_GPU_SAMPLECOUNT_1,
        .props = 0,
    };

    m_depthTexture = SDL_CreateGPUTexture(m_device, &depthInfo);
    if(!m_depthTexture) return false;

    m_depthTextureWidth = width;
    m_depthTextureHeight = height;
    return true;
}

// scene

void SDLGPUInterface::beginScene() {
    // acquire command buffer if we don't have one
    if(!m_cmdBuf && !(m_cmdBuf = SDL_AcquireGPUCommandBuffer(m_device))) {
        debugLog("SDLGPUInterface: Failed to acquire command buffer: {}", SDL_GetError());
        return;
    }

    if(!m_backbuffer) {
        SDL_CancelGPUCommandBuffer(m_cmdBuf);
        m_cmdBuf = nullptr;
        return;
    }

    const u32 w = m_backbufferWidth;
    const u32 h = m_backbufferHeight;

    // make sure depth texture matches
    if(!createDepthTexture(w, h)) {
        SDL_CancelGPUCommandBuffer(m_cmdBuf);
        m_cmdBuf = nullptr;
        return;
    }

    // point at the real backbuffer/depth so flushDrawCommands() needs no fallback
    m_curRTState.colorTarget = m_backbuffer;
    m_curRTState.depthTarget = m_depthTexture;

    // mark that the first flush should clear color and depth
    m_curRTState.pendingClearColor = true;
    m_curRTState.pendingClearDepth = true;
    m_curRTState.pendingClearStencil = false;
    m_curRTState.clearColor = Colors::BLACK;

    // clear deferred draw state
    resetPendingDraws();

    // clear bound textures/samplers so stale pointers from the previous frame
    // don't leak into this frame's draw commands (resources may have been
    // reloaded/destroyed during onUpdate)
    for(u32 unit = 0; unit < MAX_TEXTURE_UNITS; unit++) {
        setBoundTexture(unit, nullptr);
        setBoundSampler(unit, nullptr);
    }
    setActiveShader(m_defaultShader.get());
    addRenderPassBoundary();
    m_renderPass = nullptr;

    // setup default projection (same as DX11: Y-down, depth 0-1)
    Matrix4 defaultProjectionMatrix =
        Camera::buildMatrixOrtho2DDXLH(0, m_viewport.size.x, m_viewport.size.y, 0, -1.0f, 1.0f);

    pushTransform();
    setProjectionMatrix(defaultProjectionMatrix);
    translate(cv::r_globaloffset_x.getFloat(), cv::r_globaloffset_y.getFloat());

    this->updateTransform();

    // prev frame render stats
    const int numDrawCallsPrevFrame = m_statsNumDrawCalls;
    const int numShaderUniformUploadsPrevFrame = m_statsNumUniformUploads;
    const int numVertexUploadsPrevFrame = m_statsNumVertexUploads;
    const int numIndexUploadsPrevFrame = m_statsNumIndexUploads;
    const int numRenderPassesPrevFrame = m_statsNumRenderPasses;
    m_statsNumDrawCalls = 0;
    m_statsNumUniformUploads = 0;
    m_statsNumVertexUploads = 0;
    m_statsNumIndexUploads = 0;
    m_statsNumRenderPasses = 0;
    if(vprof && vprof->isEnabled()) {
        vprof->addInfoBladeEngineTextLine(fmt::format("Draw Calls: {}", numDrawCallsPrevFrame));
        vprof->addInfoBladeEngineTextLine(fmt::format("Uniform Uploads: {}", numShaderUniformUploadsPrevFrame));
        vprof->addInfoBladeEngineTextLine(
            fmt::format("Vertex Uploads: {} (+{} indices)", numVertexUploadsPrevFrame, numIndexUploadsPrevFrame));
        vprof->addInfoBladeEngineTextLine(fmt::format("Render Passes: {}", numRenderPassesPrevFrame));
    }
}

namespace cv {
// false until confirmed to work properly on vulkan/d3d12
static ConVar r_gpu_block_immediate("r_gpu_block_immediate", false, CLIENT,
                                    "immediately wait for swapchain to be ready after present on SDL_gpu");
}  // namespace cv

void SDLGPUInterface::endScene() {
    if(!m_cmdBuf) return;

    this->popTransform();

    // flush remaining deferred draws
    flushDrawCommands();

    // process screenshots from the backbuffer
    this->processPendingScreenshot();

    // getScreenshot() might have already submitted the command buffer, so get a new one to present
    // TODO: confusing
    if(!m_cmdBuf) m_cmdBuf = SDL_AcquireGPUCommandBuffer(m_device);

    // in headless, don't even blit to the swapchain texture at all
    if(likely(!m_isHeadless)) {
        // acquire swapchain and blit backbuffer to it for presentation
        u32 sw = 0, sh = 0;
        SDL_GPUTexture *swapchainTexture = nullptr;
        if(SDL_WaitAndAcquireGPUSwapchainTexture(m_cmdBuf, m_window, &swapchainTexture, &sw, &sh) &&
           !!swapchainTexture) {
            SDL_GPUBlitInfo blit{};
            blit.source.texture = m_backbuffer;
            blit.source.w = m_backbufferWidth;
            blit.source.h = m_backbufferHeight;
            blit.destination.texture = swapchainTexture;
            blit.destination.w = sw;
            blit.destination.h = sh;
            blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
            blit.filter = SDL_GPU_FILTER_NEAREST;

            SDL_BlitGPUTexture(m_cmdBuf, &blit);
        }

        SDL_SubmitGPUCommandBuffer(m_cmdBuf);

        // wait for swapchain after the frame instead of only in WaitAndAcquireGPUSwapchainTexture
        // this allows for presenting the latest input from the next frame
        // (since the swapchain will be ready to present the next frame immediately)
        if(cv::r_gpu_block_immediate.getBool()) SDL_WaitForGPUSwapchain(m_device, m_window);

    } else if(auto *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(m_cmdBuf)) {
        // no swapchain acquire to wait on, so limit the frames in flight here (or a slow GPU falls behind forever)
        m_headlessFrameFences.push_back(fence);
        while(m_headlessFrameFences.size() > static_cast<size_t>(m_maxFrameLatency)) {
            SDL_WaitForGPUFences(m_device, true, m_headlessFrameFences.data(), 1);
            SDL_ReleaseGPUFence(m_device, m_headlessFrameFences.front());
            m_headlessFrameFences.erase(m_headlessFrameFences.begin());
        }
    }

    // acquire a new commandbuffer after submit (see SDL_render_gpu.c)
    m_cmdBuf = SDL_AcquireGPUCommandBuffer(m_device);
}

// depth buffer

void SDLGPUInterface::clearDepthBuffer() {
    if(!m_cmdBuf) return;
    m_curRTState.pendingClearDepth = true;
    addRenderPassBoundary();
}

// color

// 2d resource drawing

vec2 SDLGPUInterface::getSmoothClipMin(const McRect &clipRect) const {
    // SDL_gpu uses top-left origin like DX11
    return clipRect.getPos() + m_viewport.pos - .5f;
}

// 3d type drawing

void SDLGPUInterface::drawVAO(VertexArrayObject *vao) {
    if(vao == nullptr) return;
    if(!m_cmdBuf) return;

    this->updateTransform();

    const bool defaultShader = (m_activeShader == m_defaultShader.get());

    // if baked, record draw through the deferred system (vao->draw() calls recordBakedDraw)
    if(vao->isReady()) {
        if(defaultShader) applyDefaultFragState(vao->hasTexcoords(), !vao->hasColors(), m_data->color);
        vao->draw();
        return;
    }

    const auto vertices = vao->getVertices();
    const auto texcoords = vao->getTexcoords();
    const auto vcolors = vao->getColors();
    // maybe TODO: handle normals (not currently used in app code)

    if(vertices.size() < 2) return;

    // immediate draws are indexed (see DrawCommand): quads, fans and triangle strips become triangle lists through
    // their indices alone, so every triangle draw shares one list pipeline while the vertices stay as they are. a unit
    // is one output primitive (or one vertex for the passthrough line types); strip and fan units share two vertices
    // with the units before them, which every batch emits on top of the vertex per unit
    const DrawPrimitive srcPrimitive = vao->getPrimitive();
    DrawPrimitive outPrimitive = srcPrimitive;
    uSz numUnits, vertsPerUnit, indicesPerUnit, sharedVerts;  // NOLINT(cppcoreguidelines-init-variables)
    // clang-format off
    switch(srcPrimitive) {
        using enum DrawPrimitive;
        case QUADS:          outPrimitive = TRIANGLES; numUnits = vertices.size() / 4; vertsPerUnit = 4; indicesPerUnit = 6; sharedVerts = 0; break;
        case TRIANGLE_FAN:
        case TRIANGLE_STRIP: outPrimitive = TRIANGLES; numUnits = vertices.size() - 2; vertsPerUnit = 1; indicesPerUnit = 3; sharedVerts = 2; break;
        case TRIANGLES:      numUnits = vertices.size() / 3; vertsPerUnit = 3; indicesPerUnit = 3; sharedVerts = 0; break;
        case LINES:          numUnits = vertices.size() / 2; vertsPerUnit = 2; indicesPerUnit = 2; sharedVerts = 0; break;
        // line strips/loops stay native, a list would rasterize the shared vertices twice
        default:             numUnits = vertices.size();     vertsPerUnit = 1; indicesPerUnit = 1; sharedVerts = 0; break;
    }
    // clang-format on
    if(numUnits == 0) return;

    const bool hasTexcoords = !texcoords.empty();
    const bool hasVColors = !vcolors.empty();

    if(const SDLGPUPrimitiveType gpuPrimitive = primitiveToSDLGPUPrimitive(outPrimitive);
       gpuPrimitive != m_currentPrimitiveType) {
        m_currentPrimitiveType = gpuPrimitive;
        m_isPipelineDirty = true;
    }
    rebuildPipeline();

    // with the default shader, immediate draws keep the fragment uniforms constant (always sampling, white col) and
    // carry m_color in the vertices instead: textured draws multiply it into the vertex color, untextured draws sample
    // m_whiteTexture. positions are pre-transformed on the cpu for 2d (affine) transforms so the mvp uniform can stay
    // the identity, which is what lets consecutive draws merge in recordDraw(). custom shaders keep the legacy rules:
    // white vertex color when textured, m_color when not, vertex colors as-is, per-draw mvp
    const float *mp = m_data->MP.get();  // column-major
    const bool preTransform = defaultShader && mp[3] == 0.f && mp[7] == 0.f && mp[11] == 0.f && mp[15] == 1.f;
    Color constColor = hasTexcoords ? Colors::WHITE : m_data->color;
    Color colorMul{Colors::WHITE};
    if(defaultShader) {
        applyDefaultFragState(true, false, Colors::WHITE);
        constColor = m_data->color;
        if(hasTexcoords) colorMul = m_data->color;
        if(preTransform) {
            if(!m_defaultMVPIsIdentity) {
                m_defaultShader->setMVP(Matrix4{});
                m_defaultMVPIsIdentity = true;
            }
        } else {
            m_defaultShader->setMVP(m_data->MP);
            m_defaultMVPIsIdentity = false;
        }
    } else {
        m_activeShader->setMVP(m_data->MP);
    }
    // fewer colors/texcoords than vertices is a "programmer error", but clamp instead of crashing
    const uSz maxColorIdx = hasVColors ? vcolors.size() - 1 : 0;
    const uSz maxTexIdx = hasTexcoords ? texcoords.size() - 1 : 0;

    // called from every primitive conversion site.
    // pre-transformed draws also track their footprint, which is what lets recordDraw() reorder them
    SDLGPUSimpleVertex *dst = nullptr;
    Bounds bounds{.min = vec2{std::numeric_limits<float>::max()}, .max = vec2{std::numeric_limits<float>::lowest()}};
    const auto emit = [&] [[gnu::always_inline]] (uSz vi) {
        vec3 p = vertices[vi];
        if(preTransform) {
            p = {mp[0] * p.x + mp[4] * p.y + mp[8] * p.z + mp[12], mp[1] * p.x + mp[5] * p.y + mp[9] * p.z + mp[13],
                 mp[2] * p.x + mp[6] * p.y + mp[10] * p.z + mp[14]};
            bounds.min = {Mc::min(bounds.min.x, p.x), Mc::min(bounds.min.y, p.y)};
            bounds.max = {Mc::max(bounds.max.x, p.x), Mc::max(bounds.max.y, p.y)};
        }
        dst->pos = p;
        dst->col = hasVColors ? SDLGPUSimpleVertex::mulColor(vcolors[Mc::min(vi, maxColorIdx)], colorMul) : constColor;
        dst->tex = hasTexcoords ? texcoords[Mc::min(vi, maxTexIdx)] : vec2{};
        ++dst;
    };

    // write the vertices into the mapped staging buffer and the indices into m_indices. a vao that doesn't fit the
    // remaining space goes in batches (rare, and the batches repeat the shared strip/fan vertices)
    const auto unitsThatFit = [&] {
        const uSz verts = MAX_STAGING_VERTS - m_stagingCount, indices = MAX_STAGING_INDICES - m_indexCount;
        return verts < sharedVerts ? uSz{0} : Mc::min((verts - sharedVerts) / vertsPerUnit, indices / indicesPerUnit);
    };
    uSz unitIdx = 0;
    while(unitIdx < numUnits) {
        uSz batchUnits = unitsThatFit();
        if(batchUnits == 0) {
            flushDrawCommands();
            addRenderPassBoundary();
            batchUnits = unitsThatFit();
            if(batchUnits == 0) return;
        }
        if(!m_stagingMapped) {
            m_stagingMapped =
                static_cast<SDLGPUSimpleVertex *>(SDL_MapGPUTransferBuffer(m_device, m_transferBuffer, true));
            if(!m_stagingMapped) return;
        }
        batchUnits = Mc::min(batchUnits, numUnits - unitIdx);
        const uSz unitEnd = unitIdx + batchUnits;
        const u32 base = m_stagingCount;
        dst = m_stagingMapped + base;

        switch(srcPrimitive) {
            using enum DrawPrimitive;
            case TRIANGLE_FAN:
                // the hub, then the rim vertices of these units
                emit(0);
                for(uSz vi = unitIdx + 1; vi < unitEnd + 2; vi++) emit(vi);
                break;
            case TRIANGLE_STRIP:
                for(uSz vi = unitIdx; vi < unitEnd + 2; vi++) emit(vi);
                break;
            default:
                for(uSz vi = unitIdx * vertsPerUnit, viEnd = unitEnd * vertsPerUnit; vi < viEnd; vi++) emit(vi);
                break;
        }
        m_stagingCount = static_cast<u32>(dst - m_stagingMapped);

        const u32 indexFirst = m_indexCount;
        u32 *ip = m_indices.get() + indexFirst;
        switch(srcPrimitive) {
            using enum DrawPrimitive;
            case QUADS:
                for(u32 q = 0; q < batchUnits; q++) {
                    const u32 b = base + q * 4;
                    *ip++ = b;
                    *ip++ = b + 1;
                    *ip++ = b + 2;
                    *ip++ = b;
                    *ip++ = b + 2;
                    *ip++ = b + 3;
                }
                break;
            case TRIANGLE_FAN:
                // hub, rim i, rim i - 1
                for(u32 t = 0; t < batchUnits; t++) {
                    *ip++ = base;
                    *ip++ = base + t + 2;
                    *ip++ = base + t + 1;
                }
                break;
            case TRIANGLE_STRIP:
                // alternate the winding like the strip itself would, so culling behaves identically
                for(u32 t = 0; t < batchUnits; t++) {
                    const u32 odd = static_cast<u32>((unitIdx + t) & 1);
                    *ip++ = base + t + odd;
                    *ip++ = base + t + 1 - odd;
                    *ip++ = base + t + 2;
                }
                break;
            default:
                for(u32 i = 0, n = static_cast<u32>(batchUnits * vertsPerUnit); i < n; i++) *ip++ = base + i;
                break;
        }
        m_indexCount = static_cast<u32>(ip - m_indices.get());

        // custom shaders keep the bound texture (or the transparent dummy) even without texcoords, as before
        recordDraw(nullptr, NO_BLOCK_INDICES, indexFirst, m_indexCount - indexFirst, hasTexcoords || !defaultShader,
                   preTransform ? &bounds : nullptr);
        unitIdx = unitEnd;
    }
}

void SDLGPUInterface::recordBakedDraw(SDL_GPUBuffer *buffer, u32 first, u32 count, DrawPrimitive primitive,
                                      u32 blockIndices) {
    if(unlikely(!m_cmdBuf || count == 0)) return;

    const SDLGPUPrimitiveType gpuPrimitive = primitiveToSDLGPUPrimitive(primitive);

    if(gpuPrimitive != m_currentPrimitiveType) {
        m_currentPrimitiveType = gpuPrimitive;
        m_isPipelineDirty = true;
    }
    rebuildPipeline();

    // baked vertices are in model space, so the shader needs the real mvp
    m_activeShader->setMVP(m_data->MP);
    if(m_activeShader == m_defaultShader.get()) m_defaultMVPIsIdentity = false;

    recordDraw(buffer, blockIndices, first, count, true, nullptr);
}

void SDLGPUInterface::recordDraw(SDL_GPUBuffer *bakedBuffer, u32 blockIndices, u32 first, u32 count, bool textured,
                                 const Bounds *ndcBounds) {
    if(unlikely(!m_cmdBuf || count == 0)) return;

    // snapshot the active shader's uniform blocks, unless nothing was written to them since the previous snapshot
    if(m_activeShader != m_lastSnapshotShader || m_activeShader->getUniformGeneration() != m_lastSnapshotGeneration) {
        m_lastSnapshotShader = m_activeShader;
        m_lastSnapshotGeneration = m_activeShader->getUniformGeneration();
        m_lastSnapshotFirst = static_cast<u32>(m_uniformSnapshots.size());
        m_lastSnapshotCount = 0;
        for(const auto &block : m_activeShader->getUniformBlocks()) {
            m_uniformSnapshots.push_back({.dataOffset = static_cast<u32>(m_uniformData.size()),
                                          .size = static_cast<u16>(block.buffer.size()),
                                          .slot = static_cast<u8>(block.binding),
                                          .isVertex = (block.set == 1)});
            m_uniformData.insert(m_uniformData.end(), block.buffer.data(), block.buffer.data() + block.buffer.size());
            m_lastSnapshotCount++;
        }
    }

    // snapshot the texture bindings (single load per atomic to avoid TOCTOU). a unit without a bound texture (entirely
    // transparent image) samples the transparent dummy, untextured draws sample white on unit 0
    const auto boundOrDummy = [this](u32 unit) -> TextureBinding {
        auto *boundTex = getBoundTexture(unit);
        auto *boundSam = getBoundSampler(unit);
        if(boundTex && boundSam) return {.texture = boundTex, .sampler = boundSam};
        return {.texture = m_dummyTexture, .sampler = m_dummySampler};
    };
    std::array<TextureBinding, MAX_TEXTURE_UNITS> textures{};
    textures[0] = textured ? boundOrDummy(0) : TextureBinding{.texture = m_whiteTexture, .sampler = m_dummySampler};
    for(u32 unit = 1; unit < m_activeShader->getNumFragmentSamplers(); unit++) textures[unit] = boundOrDummy(unit);

    // snapshot scissor
    Scissor scissor{};
    if(m_scissorEnabled && !m_data->clipRectStack.empty()) {
        const auto &cr = m_data->clipRectStack.back();
        scissor = {.pos{(i32)cr.getMinX(), (i32)cr.getMinY()}, .size{(i32)cr.getWidth(), (i32)cr.getHeight()}};
        // clamp for vulkan
        if(scissor.pos.x < 0) {
            scissor.size.x += scissor.pos.x;
            scissor.pos.x = 0;
        }
        if(scissor.pos.y < 0) {
            scissor.size.y += scissor.pos.y;
            scissor.pos.y = 0;
        }
        if(scissor.size.x < 0) scissor.size.x = 0;
        if(scissor.size.y < 0) scissor.size.y = 0;
    }

    const u8 stencilRef = (u8)(m_stencilState == 1 ? 1 : 0);

    // footprint in target pixels (clipped by the scissor), only known for cpu-transformed immediate draws
    Bounds bounds{};
    if(ndcBounds) {
        const vec2 a = m_viewport.pos + (ndcBounds->min * vec2{0.5f, -0.5f} + 0.5f) * m_viewport.size;
        const vec2 b = m_viewport.pos + (ndcBounds->max * vec2{0.5f, -0.5f} + 0.5f) * m_viewport.size;
        bounds = {.min = {Mc::min(a.x, b.x), Mc::min(a.y, b.y)}, .max = {Mc::max(a.x, b.x), Mc::max(a.y, b.y)}};
        if(m_scissorEnabled) {
            bounds.min = {Mc::max(bounds.min.x, (float)scissor.pos.x), Mc::max(bounds.min.y, (float)scissor.pos.y)};
            bounds.max = {Mc::min(bounds.max.x, (float)(scissor.pos.x + scissor.size.x)),
                          Mc::min(bounds.max.y, (float)(scissor.pos.y + scissor.size.y))};
        }
    }

    const auto compatible = [&](const DrawCommand &c) {
        return !c.bakedBuffer && c.pipeline == m_currentPipeline && c.textures == textures &&
               c.uniformFirst == m_lastSnapshotFirst && c.uniformCount == m_lastSnapshotCount &&
               c.viewport == m_viewport && c.stencilRef == stencilRef && c.scissorEnabled == m_scissorEnabled &&
               (!m_scissorEnabled || c.scissor == scissor);
    };

    // an immediate draw joins the last command when the state matches. failing that it can still join an earlier
    // one when it is pixel-disjoint from every command in between, since the order of draws that don't touch the
    // same pixels doesn't matter: this is what turns interleaved backgrounds, text and icons into one command each
    // (never a line strip, which would run on into the strip it joined)
    DrawCommand *target = nullptr;
    if(!bakedBuffer && m_currentPrimitiveType != SDL_GPU_PRIMITIVETYPE_LINESTRIP && !m_renderPassBoundaries.empty()) {
        const uSz passFirst = m_renderPassBoundaries.back().drawIndex;
        uSz i = m_pendingDraws.size();
        if(i > passFirst && compatible(m_pendingDraws[i - 1])) {
            target = &m_pendingDraws[i - 1];
        } else if(ndcBounds) {
            // rasterization reaches slightly past the vertex bounds (line rasterization, msaa sample positions)
            constexpr float pad = 2.f;
            for(uSz n = 0; i > passFirst && n < REORDER_WINDOW; n++) {
                const DrawCommand &c = m_pendingDraws[--i];
                if(!c.hasBounds || c.bounds.overlaps(bounds, pad)) break;
                if(i > passFirst && compatible(m_pendingDraws[i - 1])) {
                    target = &m_pendingDraws[i - 1];
                    break;
                }
            }
        }
    }

    if(target) {
        // continue the target's last chunk when the indices follow it directly, else link a new chunk
        const u32 li = target->lastChunk;
        if(m_indexChunks[li].first + m_indexChunks[li].count == first) {
            m_indexChunks[li].count += count;
        } else {
            m_indexChunks.push_back({.first = first, .count = count, .next = NO_CHUNK});
            m_indexChunks[li].next = target->lastChunk = static_cast<u32>(m_indexChunks.size() - 1);
        }
        if(!ndcBounds)
            target->hasBounds = false;
        else if(target->hasBounds)
            target->bounds.add(bounds);
        return;
    }

    u32 chunk = NO_CHUNK;
    if(!bakedBuffer) {
        chunk = static_cast<u32>(m_indexChunks.size());
        m_indexChunks.push_back({.first = first, .count = count, .next = NO_CHUNK});
    }
    m_pendingDraws.push_back({
        .first = first,
        .count = count,
        .firstChunk = chunk,
        .lastChunk = chunk,
        .bakedBuffer = bakedBuffer,
        .blockIndices = blockIndices,
        .pipeline = m_currentPipeline,
        .textures = textures,
        .viewport = m_viewport,
        .scissor = scissor,
        .bounds = bounds,
        .uniformFirst = m_lastSnapshotFirst,
        .uniformCount = m_lastSnapshotCount,
        .stencilRef = stencilRef,
        .scissorEnabled = m_scissorEnabled,
        .hasBounds = ndcBounds != nullptr,
    });
}

void SDLGPUInterface::resetPendingDraws() {
    m_pendingDraws.clear();
    m_renderPassBoundaries.clear();
    m_stagingCount = 0;
    m_indexCount = 0;
    m_indexChunks.clear();
    m_uniformSnapshots.clear();
    m_uniformData.clear();
    m_lastSnapshotShader = nullptr;
}

void SDLGPUInterface::flushDrawCommands() {
    // ahead of the draws that may use them
    submitUploads();
    if(!m_cmdBuf) return;

    // check if there's anything to do
    const bool hasDraws = !m_pendingDraws.empty();
    bool hasClears = false;
    for(auto &b : m_renderPassBoundaries) {
        if(b.state.hasClears()) {
            hasClears = true;
            break;
        }
    }
    if(!hasDraws && !hasClears) {
        resetPendingDraws();
        return;
    }

    // end active render pass if any (shouldn't normally be active between flushes)
    if(m_renderPass) {
        SDL_EndGPURenderPass(m_renderPass);
        m_renderPass = nullptr;
    }

    // the vertex transfer buffer must be unmapped before the upload
    if(m_stagingMapped) {
        SDL_UnmapGPUTransferBuffer(m_device, m_transferBuffer);
        m_stagingMapped = nullptr;
    }

    // lay each immediate command's index chunks out back to back, in command order, into the index transfer buffer
    u32 numIndices = 0;
    if(m_indexCount > 0) {
        auto *mapped = static_cast<u32 *>(SDL_MapGPUTransferBuffer(m_device, m_indexTransferBuffer, true));
        if(!mapped) {
            debugLog("SDLGPUInterface: Failed to map index transfer buffer: {}", SDL_GetError());
            resetPendingDraws();
            return;
        }
        for(auto &cmd : m_pendingDraws) {
            if(cmd.bakedBuffer) continue;
            cmd.first = numIndices;
            for(u32 ci = cmd.firstChunk; ci != NO_CHUNK; ci = m_indexChunks[ci].next) {
                const auto &chunk = m_indexChunks[ci];
                std::memcpy(mapped + numIndices, m_indices.get() + chunk.first, chunk.count * sizeof(u32));
                numIndices += chunk.count;
            }
            cmd.count = numIndices - cmd.first;
        }
        SDL_UnmapGPUTransferBuffer(m_device, m_indexTransferBuffer);
    }

    // single copy pass: upload ALL staging vertices and indices to the GPU buffers
    if(m_stagingCount > 0 || numIndices > 0) {
        if(SDL_GPUCopyPass *copyPass = SDL_BeginGPUCopyPass(m_cmdBuf)) {
            if(m_stagingCount > 0) {
                SDL_GPUTransferBufferLocation src{.transfer_buffer = m_transferBuffer, .offset = 0};
                SDL_GPUBufferRegion dst{
                    .buffer = m_vertexBuffer,
                    .offset = 0,
                    .size = static_cast<Uint32>(sizeof(SDLGPUSimpleVertex) * m_stagingCount),
                };
                m_statsNumVertexUploads += static_cast<i32>(m_stagingCount);
                SDL_UploadToGPUBuffer(copyPass, &src, &dst, true);
            }
            if(numIndices > 0) {
                SDL_GPUTransferBufferLocation src{.transfer_buffer = m_indexTransferBuffer, .offset = 0};
                SDL_GPUBufferRegion dst{
                    .buffer = m_indexBuffer,
                    .offset = 0,
                    .size = static_cast<Uint32>(sizeof(u32) * numIndices),
                };
                m_statsNumIndexUploads += static_cast<i32>(numIndices);
                SDL_UploadToGPUBuffer(copyPass, &src, &dst, true);
            }
            SDL_EndGPUCopyPass(copyPass);
        }
    }

    // replay render passes from boundaries
    const u32 totalDraws = (u32)m_pendingDraws.size();
    const uSz numBoundaries = m_renderPassBoundaries.size();

    // hoisted out
    SDL_Rect tmpSc{};
    SDL_GPUViewport tmpVp{};
    tmpVp.min_depth = 0.0f;  // always 0-1
    tmpVp.max_depth = 1.0f;

    for(uSz bi = 0; bi < numBoundaries; bi++) {
        auto &boundary = m_renderPassBoundaries[bi];
        auto &state = boundary.state;
        const u32 drawStart = boundary.drawIndex;
        const u32 drawEnd = (bi + 1 < numBoundaries) ? m_renderPassBoundaries[bi + 1].drawIndex : totalDraws;
        const u32 drawCount = drawEnd - drawStart;

        // skip if no draws and no pending clears
        if(drawCount == 0 && !state.hasClears()) continue;

        // a pass with nothing but clears folds them into the next pass when that one renders to the same targets,
        // e.g. clearDepthBuffer() right after a render target enable() would otherwise cost a full pass (and for
        // msaa targets a pointless resolve + store + reload)
        if(drawCount == 0 && bi + 1 < numBoundaries) {
            auto &next = m_renderPassBoundaries[bi + 1].state;
            if(next.colorTarget == state.colorTarget && next.depthTarget == state.depthTarget &&
               next.resolveTarget == state.resolveTarget && next.sampleCount == state.sampleCount) {
                if(state.pendingClearColor && !next.pendingClearColor) {
                    next.pendingClearColor = true;
                    next.clearColor = state.clearColor;
                }
                next.pendingClearDepth |= state.pendingClearDepth;
                next.pendingClearStencil |= state.pendingClearStencil;
                continue;
            }
        }

        // begin render pass with this boundary's RT state
        SDL_GPUTexture *colorTex = state.colorTarget;
        SDL_GPUTexture *depthTex = state.depthTarget;

        SDL_GPUColorTargetInfo colorTarget{};
        colorTarget.texture = colorTex;
        colorTarget.load_op = state.pendingClearColor ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
        if(state.resolveTarget) {
            // MSAA: resolve multisampled texture into the resolve target when the render pass ends.
            // use RESOLVE_AND_STORE so the MSAA texture retains its content for subsequent render passes
            // (e.g. after clearDepthBuffer() triggers a flush mid-frame)
            colorTarget.store_op = SDL_GPU_STOREOP_RESOLVE_AND_STORE;
            colorTarget.resolve_texture = state.resolveTarget;
        } else {
            colorTarget.store_op = SDL_GPU_STOREOP_STORE;
        }
        if(state.pendingClearColor) {
            auto cc = state.clearColor;
            colorTarget.clear_color = {cc.Rf(), cc.Gf(), cc.Bf(), cc.Af()};
        }

        SDL_GPUDepthStencilTargetInfo depthTarget{};
        depthTarget.texture = depthTex;
        depthTarget.load_op = state.pendingClearDepth ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
        depthTarget.store_op = SDL_GPU_STOREOP_STORE;
        if(state.pendingClearDepth) depthTarget.clear_depth = 1.0f;
        depthTarget.stencil_load_op = state.pendingClearStencil ? SDL_GPU_LOADOP_CLEAR : SDL_GPU_LOADOP_LOAD;
        depthTarget.stencil_store_op = SDL_GPU_STOREOP_STORE;
        if(state.pendingClearStencil) depthTarget.clear_stencil = 0;

        m_renderPass = SDL_BeginGPURenderPass(m_cmdBuf, &colorTarget, 1, &depthTarget);
        if(!m_renderPass) {
            resetPendingDraws();
            return;
        }
        ++m_statsNumRenderPasses;

        // replay draw commands for this render pass, tracking last-bound state to skip redundant binds
        SDL_GPUGraphicsPipeline *lastPipeline = nullptr;
        std::array<TextureBinding, MAX_TEXTURE_UNITS> lastTextures{};
        SDL_GPUBuffer *lastVertexBuffer = nullptr;
        SDL_GPUBuffer *lastIndexBuffer = nullptr;
        Viewport lastViewport{.pos = {-1.f, -1.f}, .size = {-1.f, -1.f}};
        bool lastScissorEnabled = false;
        Scissor lastScissor{.pos = {-1, -1}, .size = {-1, -1}};
        u8 lastStencilRef = 0xFF;
        u32 lastUniformFirst = ~0u;

        for(u32 di = drawStart; di < drawEnd; di++) {
            auto &cmd = m_pendingDraws[di];

            // bind pipeline
            if(cmd.pipeline != lastPipeline) {
                SDL_BindGPUGraphicsPipeline(m_renderPass, cmd.pipeline);
                lastPipeline = cmd.pipeline;
            }

            // set viewport
            if(cmd.viewport != lastViewport) {
                auto &cvp = cmd.viewport;
                tmpVp.x = cvp.pos.x;
                tmpVp.y = cvp.pos.y;
                tmpVp.w = cvp.size.x;
                tmpVp.h = cvp.size.y;
                SDL_SetGPUViewport(m_renderPass, &tmpVp);
                lastViewport = cvp;
            }

            // set scissor
            if(cmd.scissorEnabled != lastScissorEnabled || (cmd.scissorEnabled && (cmd.scissor != lastScissor))) {
                if(cmd.scissorEnabled) {
                    auto &csc = cmd.scissor;
                    tmpSc.x = csc.pos.x;
                    tmpSc.y = csc.pos.y;
                    tmpSc.w = csc.size.x;
                    tmpSc.h = csc.size.y;
                    lastScissor = csc;
                } else {
                    tmpSc.x = 0;
                    tmpSc.y = 0;
                    tmpSc.w = (int)cmd.viewport.size.x;
                    tmpSc.h = (int)cmd.viewport.size.y;
                    lastScissor = {vec2{}, cmd.viewport.size};
                }
                SDL_SetGPUScissor(m_renderPass, &tmpSc);
                lastScissorEnabled = cmd.scissorEnabled;
            }

            // set stencil reference
            if(cmd.stencilRef != lastStencilRef) {
                SDL_SetGPUStencilReference(m_renderPass, cmd.stencilRef);
                lastStencilRef = cmd.stencilRef;
            }

            // push uniforms (draws sharing a snapshot were deduplicated in recordDraw)
            if(cmd.uniformCount > 0 && cmd.uniformFirst != lastUniformFirst) {
                for(u32 ui = cmd.uniformFirst; ui < cmd.uniformFirst + cmd.uniformCount; ui++) {
                    const auto &snap = m_uniformSnapshots[ui];
                    const u8 *data = m_uniformData.data() + snap.dataOffset;
                    if(snap.isVertex) {
                        SDL_PushGPUVertexUniformData(m_cmdBuf, snap.slot, data, snap.size);
                    } else {
                        SDL_PushGPUFragmentUniformData(m_cmdBuf, snap.slot, data, snap.size);
                    }
                    ++m_statsNumUniformUploads;
                }
                lastUniformFirst = cmd.uniformFirst;
            }

            // bind textures/samplers
            if(cmd.textures != lastTextures) {
                std::array<SDL_GPUTextureSamplerBinding, MAX_TEXTURE_UNITS> texBindings{};
                u32 numTexBindings = 0;
                for(; numTexBindings < MAX_TEXTURE_UNITS && cmd.textures[numTexBindings].texture; numTexBindings++) {
                    texBindings[numTexBindings].texture = cmd.textures[numTexBindings].texture;
                    texBindings[numTexBindings].sampler = cmd.textures[numTexBindings].sampler;
                }
                SDL_BindGPUFragmentSamplers(m_renderPass, 0, texBindings.data(), numTexBindings);
                lastTextures = cmd.textures;
            }

            // bind vertex buffer (plus the index buffer for immediate and block indexed draws) and draw
            SDL_GPUBuffer *vb = cmd.bakedBuffer ? cmd.bakedBuffer : m_vertexBuffer;
            if(vb != lastVertexBuffer) {
                SDL_GPUBufferBinding vertexBinding{.buffer = vb, .offset = 0};
                SDL_BindGPUVertexBuffers(m_renderPass, 0, &vertexBinding, 1);
                lastVertexBuffer = vb;
            }

            ++m_statsNumDrawCalls;
            if(cmd.bakedBuffer && cmd.blockIndices == NO_BLOCK_INDICES) {
                SDL_DrawGPUPrimitives(m_renderPass, cmd.count, 1, cmd.first, 0);
            } else {
                SDL_GPUBuffer *ib = cmd.bakedBuffer ? m_blockIndexBuffers[cmd.blockIndices].buffer : m_indexBuffer;
                if(ib != lastIndexBuffer) {
                    SDL_GPUBufferBinding indexBinding{.buffer = ib, .offset = 0};
                    SDL_BindGPUIndexBuffer(m_renderPass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
                    lastIndexBuffer = ib;
                }
                SDL_DrawGPUIndexedPrimitives(m_renderPass, cmd.count, 1, cmd.first, 0, 0);
            }
        }

        // end render pass
        SDL_EndGPURenderPass(m_renderPass);
        m_renderPass = nullptr;
    }

    resetPendingDraws();
}

void SDLGPUInterface::addRenderPassBoundary() {
    m_renderPassBoundaries.emplace_back(RenderPassBoundary{
        .state = m_curRTState,
        .drawIndex = (u32)m_pendingDraws.size(),
    });
    m_curRTState.pendingClearColor = false;
    m_curRTState.pendingClearDepth = false;
    m_curRTState.pendingClearStencil = false;
}

// 2d clipping

void SDLGPUInterface::setClipRect(const McRect & /*clipRect*/) {
    if(cv::r_debug_disable_cliprect.getBool()) return;
    m_scissorEnabled = true;
    // TODO: is this necessary? maybe this shouldn't be a public API at all (not used in app code currently anyways)
}

// viewport

void SDLGPUInterface::pushViewport() {
    // SDL_gpu doesn't have a GetViewport query, so we track it ourselves
    m_data->viewportStack.push_back(
        {(int)m_viewport.pos.x, (int)m_viewport.pos.y, (int)m_viewport.size.x, (int)m_viewport.size.y});
}

void SDLGPUInterface::setViewport(int x, int y, int width, int height) {
    m_viewport.pos = {(float)x, (float)y};
    m_viewport.size = {(float)width, (float)height};
}

void SDLGPUInterface::popViewport() {
    if(m_data->viewportStack.empty()) {
        debugLog("WARNING: viewport stack underflow!");
        return;
    }

    const auto &vp = m_data->viewportStack.back();
    m_viewport.pos = {(float)vp[0], (float)vp[1]};
    m_viewport.size = {(float)vp[2], (float)vp[3]};

    // viewport is captured per-draw in recordDraw();
    m_data->viewportStack.pop_back();
}

// stencil buffer

void SDLGPUInterface::pushStencil() {
    if(!m_cmdBuf) return;

    // record boundary with stencil clear instead of flushing
    m_curRTState.pendingClearStencil = true;
    addRenderPassBoundary();

    // stencil writing phase: color off, write 1 where geometry is drawn
    m_stencilState = 1;
    setColorWriting(false, false, false, false);
    m_isPipelineDirty = true;
}

void SDLGPUInterface::fillStencil(bool inside) {
    // stencil testing phase: color on, test against stencil
    m_stencilState = inside ? 2 : 3;  // 2 = draw where stencil==0 (inside), 3 = draw where stencil==1 (outside)
    setColorWriting(true, true, true, true);
    m_isPipelineDirty = true;
}

void SDLGPUInterface::popStencil() {
    m_stencilState = 0;
    m_isPipelineDirty = true;
}

// renderer settings

void SDLGPUInterface::setClipping(bool enabled) {
    if(enabled) {
        if(m_data->clipRectStack.empty()) enabled = false;
    }
    m_scissorEnabled = enabled;
    // scissor state is captured per-draw in recordDraw();
}

void SDLGPUInterface::setAlphaTesting(bool /*enabled*/) {
    // TODO (?): handle in shader
}

void SDLGPUInterface::setAlphaTestFunc(DrawCompareFunc /*alphaFunc*/, float /*ref*/) {
    // TODO (?)
}

void SDLGPUInterface::setBlending(bool enabled) {
    if(m_data->bBlendingEnabled != enabled) {
        m_data->bBlendingEnabled = enabled;
        m_isPipelineDirty = true;
    }
    Graphics::setBlending(enabled);
}

void SDLGPUInterface::setBlendMode(DrawBlendMode blendMode) {
    if(m_data->currentBlendMode != blendMode) {
        m_data->currentBlendMode = blendMode;
        m_isPipelineDirty = true;
    }
    Graphics::setBlendMode(blendMode);
}

void SDLGPUInterface::setDepthBuffer(bool enabled) {
    if(m_depthTestEnabled != enabled || m_depthWriteEnabled != enabled) {
        m_depthTestEnabled = enabled;
        m_depthWriteEnabled = enabled;
        m_isPipelineDirty = true;
    }
}

void SDLGPUInterface::setColorWriting(bool r, bool g, bool b, bool a) {
    const u8 newMask = (r ? SDL_GPU_COLORCOMPONENT_R : 0) | (g ? SDL_GPU_COLORCOMPONENT_G : 0) |
                       (b ? SDL_GPU_COLORCOMPONENT_B : 0) | (a ? SDL_GPU_COLORCOMPONENT_A : 0);
    if(m_colorWriteMask != newMask) {
        m_colorWriteMask = newMask;
        m_isPipelineDirty = true;
    }
}

void SDLGPUInterface::setColorInversion(bool enabled) {
    m_colorInversion = enabled;  // applied by applyDefaultFragState() on the next draw
}

void SDLGPUInterface::setCulling(bool enabled) {
    if(m_cullingEnabled != enabled) {
        m_cullingEnabled = enabled;
        m_isPipelineDirty = true;
    }
}

void SDLGPUInterface::setVSync(bool enabled) {
    m_vsyncEnabled = enabled;
    if(!m_device || !m_window || !m_supportsSDRComposition) return;

    if(enabled) {
        if(!SDL_SetGPUSwapchainParameters(m_device, m_window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR,
                                          SDL_GPU_PRESENTMODE_VSYNC))
            debugLog("SDLGPUInterface: couldn't set vsync present mode: {}", SDL_GetError());
        return;
    }

    // prefer immediate, fall back to mailbox
    if(m_supportsImmediate) {
        if(!SDL_SetGPUSwapchainParameters(m_device, m_window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR,
                                          SDL_GPU_PRESENTMODE_IMMEDIATE))
            debugLog("SDLGPUInterface: couldn't set immediate present mode: {}", SDL_GetError());
    } else if(m_supportsMailbox) {
        if(!SDL_SetGPUSwapchainParameters(m_device, m_window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR,
                                          SDL_GPU_PRESENTMODE_MAILBOX))
            debugLog("SDLGPUInterface: couldn't set mailbox present mode: {}", SDL_GetError());
    }
}

void SDLGPUInterface::setAntialiasing(bool /*enabled*/) {
    // not sure how to implement this exactly, but
    // MSAA is active whenever pipeline+target sample counts match and are >1
}

void SDLGPUInterface::setWireframe(bool enabled) {
    if(m_wireframeEnabled != enabled) {
        m_wireframeEnabled = enabled;
        m_isPipelineDirty = true;
    }
}

// renderer actions

void SDLGPUInterface::flush() {
    flushDrawCommands();
    // re-add initial boundary so subsequent draws have a render pass
    if(m_cmdBuf) addRenderPassBoundary();
}

std::vector<u8> SDLGPUInterface::getScreenshot(bool withAlpha) {
    if(!m_device || !m_backbuffer || !m_cmdBuf) return {};

    const u32 w = m_backbufferWidth;
    const u32 h = m_backbufferHeight;
    const u32 bpp = 4;
    const u32 bufSize = w * h * bpp;

    // create download transfer buffer
    SDL_GPUTransferBufferCreateInfo tbInfo{
        .usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD,
        .size = bufSize,
        .props = 0,
    };
    auto *tb = SDL_CreateGPUTransferBuffer(m_device, &tbInfo);
    if(!tb) return {};

    // called after EndRenderPass, so we can go straight into the copy pass
    if(auto *copyPass = SDL_BeginGPUCopyPass(m_cmdBuf)) {
        SDL_GPUTextureRegion src{};
        src.texture = m_backbuffer;
        src.w = w;
        src.h = h;
        src.d = 1;

        SDL_GPUTextureTransferInfo dst{};
        dst.transfer_buffer = tb;
        dst.offset = 0;

        SDL_DownloadFromGPUTexture(copyPass, &src, &dst);
        SDL_EndGPUCopyPass(copyPass);
    }

    // submit and wait for the download to complete (also presents the frame)
    if(auto *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(m_cmdBuf)) {
        SDL_WaitForGPUFences(m_device, true, &fence, 1);
        SDL_ReleaseGPUFence(m_device, fence);
    }
    m_cmdBuf = nullptr;  // endScene checks this to avoid double-submit

    // read pixels
    std::vector<u8> result;
    result.reserve(static_cast<uSz>(w) * h * (withAlpha ? 4 : 3));

    if(void *mapped = SDL_MapGPUTransferBuffer(m_device, tb, false)) {
        const u8 *pixels = static_cast<const u8 *>(mapped);
        const bool isBGRA = (DEFAULT_TEXTURE_FORMAT == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM ||
                             DEFAULT_TEXTURE_FORMAT == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB);
        for(u32 i = 0; i < w * h; i++) {
            if(isBGRA) {
                result.push_back(pixels[i * 4 + 2]);  // R from B position
                result.push_back(pixels[i * 4 + 1]);  // G
                result.push_back(pixels[i * 4 + 0]);  // B from R position
            } else {
                result.push_back(pixels[i * 4 + 0]);
                result.push_back(pixels[i * 4 + 1]);
                result.push_back(pixels[i * 4 + 2]);
            }
            if(withAlpha) result.push_back(pixels[i * 4 + 3]);
        }
        SDL_UnmapGPUTransferBuffer(m_device, tb);
    }

    SDL_ReleaseGPUTransferBuffer(m_device, tb);

    return result;
}

// render target support

void SDLGPUInterface::pushRenderTarget(SDL_GPUTexture *colorTex, SDL_GPUTexture *depthTex, bool doClear, Color clearCol,
                                       SDL_GPUTexture *resolveTex, SDLGPUSampleCount sampleCount) {
    if(!m_cmdBuf) return;

    // save current state
    m_renderTargetStack.push_back(m_curRTState);
    auto &cur = m_curRTState;

    if(cur.sampleCount != sampleCount) m_isPipelineDirty = true;

    cur.colorTarget = colorTex;
    cur.depthTarget = depthTex;
    cur.resolveTarget = resolveTex;
    cur.sampleCount = sampleCount;

    // set up clear flags for the new RT
    cur.pendingClearColor = doClear;
    cur.pendingClearDepth = doClear;
    cur.pendingClearStencil = false;
    cur.clearColor = clearCol;

    // record boundary
    addRenderPassBoundary();
}

void SDLGPUInterface::popRenderTarget() {
    if(!m_cmdBuf || m_renderTargetStack.empty()) return;

    // restore previous state
    auto prev = m_renderTargetStack.back();
    m_renderTargetStack.pop_back();
    if(m_curRTState.sampleCount != prev.sampleCount) m_isPipelineDirty = true;

    m_curRTState = prev;

    // record boundary
    addRenderPassBoundary();
}

// callbacks

void SDLGPUInterface::onFramecountNumChanged(float maxFramesInFlight) {
    if(!m_device) return;

    const int maxFrames = Mc::clamp(static_cast<int>(maxFramesInFlight), 1, 3);
    if(maxFrames == m_maxFrameLatency) return;

    if(!SDL_SetGPUAllowedFramesInFlight(m_device, maxFrames)) {
        debugLog("SDLGPUInterface: Failed to set max frames in flight to {}: {}", maxFrames, SDL_GetError());
        cv::r_sync_max_frames.setValue(m_maxFrameLatency, false);
    } else {
        m_maxFrameLatency = maxFrames;
    }
}

void SDLGPUInterface::onResolutionChange(vec2 newResolution) {
    m_viewport.size = newResolution;

    const u32 w = (u32)newResolution.x;
    const u32 h = (u32)newResolution.y;
    if(w == 0 || h == 0 || (w == m_backbufferWidth && h == m_backbufferHeight)) return;

    if(m_backbuffer) SDL_ReleaseGPUTexture(m_device, m_backbuffer);
    SDL_GPUTextureCreateInfo tci{};
    tci.type = SDL_GPU_TEXTURETYPE_2D;
    tci.format = (SDL_GPUTextureFormat)DEFAULT_TEXTURE_FORMAT;
    tci.width = w;
    tci.height = h;
    tci.layer_count_or_depth = 1;
    tci.num_levels = 1;
    tci.sample_count = SDL_GPU_SAMPLECOUNT_1;
    tci.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    m_backbuffer = SDL_CreateGPUTexture(m_device, &tci);
    if(!m_backbuffer) {
        debugLog("SDLGPUInterface: Failed to create backbuffer: {}", SDL_GetError());
        m_backbufferWidth = 0;
        m_backbufferHeight = 0;
        return;
    }
    m_backbufferWidth = w;
    m_backbufferHeight = h;
}

void SDLGPUInterface::onRestored() { onResolutionChange(m_viewport.size); }

// transforms

void SDLGPUInterface::onTransformUpdate() {
    // will be updated in draw() or when necessary
}

void SDLGPUInterface::setTexturing(bool /*enabled*/, bool /*force*/) {
    // texturing is derived per draw from the vao's texcoords (see drawVAO), this only exists for the shared 2d
    // drawing interface
}

void SDLGPUInterface::applyDefaultFragState(bool texturing, bool colorless, Color col) {
    const DefaultFragState state{
        .texturing = texturing, .inversion = m_colorInversion, .colorless = colorless, .col = col};
    if(state == m_defaultFragState) return;

    if(state.texturing != m_defaultFragState.texturing || state.inversion != m_defaultFragState.inversion ||
       state.colorless != m_defaultFragState.colorless) {
        m_defaultShader->setUniform4f("misc", texturing ? 1.f : 0.f, m_colorInversion ? 1.f : 0.f,
                                      colorless ? 1.f : 0.f, 0.f);
    }
    if(state.col != m_defaultFragState.col) m_defaultShader->setUniform4f("col", col);

    m_defaultFragState = state;
}

// shader switching

void SDLGPUInterface::clearActiveShader(SDLGPUShader *shader) {
    if(m_activeShader == shader) setActiveShader(m_defaultShader.get());
}

void SDLGPUInterface::setActiveShader(SDLGPUShader *shader) {
    if(m_activeShader != shader) {
        m_activeShader = shader;
        m_isPipelineDirty = true;
    }
}

// factory

Image *SDLGPUInterface::createImage(std::string filePath, bool mipmapped, bool keepInSystemMemory) {
    return new SDLGPUImage(this, m_device, std::move(filePath), mipmapped, keepInSystemMemory);
}

Image *SDLGPUInterface::createImage(i32 width, i32 height, bool mipmapped, bool keepInSystemMemory) {
    return new SDLGPUImage(this, m_device, width, height, mipmapped, keepInSystemMemory);
}

RenderTarget *SDLGPUInterface::createRenderTarget(int x, int y, int width, int height, MultisampleType msType) {
    return new SDLGPURenderTarget(this, m_device, x, y, width, height, msType);
}

Shader *SDLGPUInterface::createShaderFromSource(std::string_view vertexShader, std::string_view fragmentShader) {
    return new SDLGPUShader(this, m_device, vertexShader, fragmentShader);
}

VertexArrayObject *SDLGPUInterface::createVertexArrayObject(DrawPrimitive primitive, DrawUsageType usage,
                                                            bool keepInSystemMemory) {
    return new SDLGPUVertexArrayObject(this, m_device, primitive, usage, keepInSystemMemory);
}

// resource release helpers

void SDLGPUInterface::releaseTexture(SDL_GPUTexture *&tex) {
    if(!tex) return;
    for(auto &bound : m_boundTextures) {
        auto *expected = tex;
        bound.compare_exchange_strong(expected, nullptr, std::memory_order_relaxed);
    }
    SDL_ReleaseGPUTexture(m_device, tex);
    tex = nullptr;
}

void SDLGPUInterface::releaseSampler(SDL_GPUSampler *&sampler) {
    if(!sampler) return;
    for(auto &bound : m_boundSamplers) {
        auto *expected = sampler;
        bound.compare_exchange_strong(expected, nullptr, std::memory_order_relaxed);
    }
    SDL_ReleaseGPUSampler(m_device, sampler);
    sampler = nullptr;
}

// upload transfer buffer pool

SDL_GPUTransferBuffer *SDLGPUInterface::acquireUploadTransferBuffer(u32 minSize, u32 &outAllocSize) {
    const u32 idealSize = std::bit_ceil(minSize);
    const u32 classIdx = std::countr_zero(idealSize) - POOL_MIN_LOG2;

    {
        const Sync::scoped_lock lock(m_uploadTransferPoolMutex);

        // sweep parked buffers whose uploads have finished back into the pool
        std::erase_if(m_parkedUploadBuffers, [this](ParkedUploadBuffer &parked) {
            if(parked.fence) {
                if(!SDL_QueryGPUFence(m_device, parked.fence)) return false;
                SDL_ReleaseGPUFence(m_device, parked.fence);
            }
            const u32 parkedClassIdx = std::countr_zero(parked.size) - POOL_MIN_LOG2;
            if(parkedClassIdx < POOL_NUM_CLASSES && m_uploadTransferPoolBytes + parked.size <= UPLOAD_POOL_BUDGET) {
                m_uploadTransferPool[parkedClassIdx].push_back(parked.buf);
                m_uploadTransferPoolBytes += parked.size;
            } else {
                // bucket full or over budget, so just release directly
                SDL_ReleaseGPUTransferBuffer(m_device, parked.buf);
            }
            return true;
        });

        // try exact class first, then scan upward for the smallest usable buffer
        for(u32 i = classIdx; i < POOL_NUM_CLASSES; i++) {
            auto &bucket = m_uploadTransferPool[i];
            if(!bucket.empty()) {
                auto *buf = bucket.back();
                bucket.pop_back();
                outAllocSize = 1u << (i + POOL_MIN_LOG2);
                m_uploadTransferPoolBytes -= outAllocSize;
                return buf;
            }
        }
    }

    // nothing usable in pool, so create a new one
    outAllocSize = idealSize;
    SDL_GPUTransferBufferCreateInfo tbInfo{
        .usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,
        .size = outAllocSize,
        .props = 0,
    };
    return SDL_CreateGPUTransferBuffer(m_device, &tbInfo);
}

u32 SDLGPUInterface::reserveBlockIndices(std::span<const u16> pattern, u16 blockSize, u32 numBlocks) {
    auto it = Mc::ranges::find_if(m_blockIndexBuffers, [&](const BlockIndexBuffer &indices) {
        return indices.blockSize == blockSize && Mc::ranges::equal(indices.pattern, pattern);
    });
    if(it == m_blockIndexBuffers.end())
        it = m_blockIndexBuffers.insert(
            it, {.pattern{pattern.begin(), pattern.end()}, .blockSize = blockSize, .numBlocks = 0, .buffer = nullptr});
    if(it->numBlocks < numBlocks) {
        const u64 grown = std::bit_ceil((u64)numBlocks), size = grown * pattern.size() * sizeof(u32);
        const SDL_GPUBufferCreateInfo info{.usage = SDL_GPU_BUFFERUSAGE_INDEX, .size = (u32)size, .props = 0};
        SDL_GPUBuffer *buffer = size <= UINT32_MAX ? SDL_CreateGPUBuffer(m_device, &info) : nullptr;
        if(!buffer) {
            debugLog("SDLGPUInterface: Couldn't create the indices of {} blocks: {}", numBlocks, SDL_GetError());
            return NO_BLOCK_INDICES;
        }
        uploadToBuffer(buffer, 0, (u32)size, /*cycle=*/false, [&](void *dst) {
            VertexArrayObject::writeBlockIndices(pattern, blockSize, (u32)grown, static_cast<u32 *>(dst));
        });
        // draws recorded with the old one draw with this one, which starts with the same indices
        if(it->buffer) SDL_ReleaseGPUBuffer(m_device, it->buffer);
        it->buffer = buffer;
        it->numBlocks = (u32)grown;
    }
    return static_cast<u32>(it - m_blockIndexBuffers.begin());
}

void SDLGPUInterface::releaseUploadTransferBuffer(SDL_GPUTransferBuffer *&buf, u32 &size, SDL_GPUFence *fence) {
    const Sync::scoped_lock lock(m_uploadTransferPoolMutex);
    m_parkedUploadBuffers.push_back(
        {.fence = fence, .buf = std::exchange(buf, nullptr), .size = std::exchange(size, 0)});
}

void *SDLGPUInterface::mapUpload(u32 size) {
    assert(McThread::is_main_thread() && "uploads are recorded on the main thread");
    // smaller ones share a transfer buffer of this size
    static constexpr u32 MIN_UPLOAD_BATCH = 4 * 1024 * 1024;

    m_uploadOffset = (m_uploadOffset + 15u) & ~15u;
    if(m_uploadTransferBuffer && m_uploadOffset + size > m_uploadTransferSize) submitUploads();
    if(!m_uploadTransferBuffer) {
        m_uploadTransferBuffer = acquireUploadTransferBuffer(Mc::max(size, MIN_UPLOAD_BATCH), m_uploadTransferSize);
        if(!m_uploadTransferBuffer) {
            engine->showMessageError("SDLGPUInterface ERROR", "Failed to acquire an upload transfer buffer!");
            return nullptr;
        }
    }
    // the pool hands out idle buffers, and the copies recorded so far read other parts of it
    auto *mapped = static_cast<u8 *>(SDL_MapGPUTransferBuffer(m_device, m_uploadTransferBuffer, false));
    return mapped ? mapped + m_uploadOffset : nullptr;
}

void SDLGPUInterface::recordUpload(SDL_GPUBuffer *buffer, u32 offset, u32 size, bool cycle) {
    SDL_UnmapGPUTransferBuffer(m_device, m_uploadTransferBuffer);
    if(!m_uploadPass && (m_uploadCmdBuf || (m_uploadCmdBuf = SDL_AcquireGPUCommandBuffer(m_device))))
        m_uploadPass = SDL_BeginGPUCopyPass(m_uploadCmdBuf);
    if(m_uploadPass) {
        const SDL_GPUTransferBufferLocation src{.transfer_buffer = m_uploadTransferBuffer, .offset = m_uploadOffset};
        const SDL_GPUBufferRegion dst{.buffer = buffer, .offset = offset, .size = size};
        SDL_UploadToGPUBuffer(m_uploadPass, &src, &dst, cycle);
    }
    m_uploadOffset += size;
}

void SDLGPUInterface::submitUploads() {
    if(!m_uploadTransferBuffer) return;
    SDL_GPUFence *fence = nullptr;
    if(m_uploadPass) SDL_EndGPUCopyPass(m_uploadPass);
    if(m_uploadCmdBuf) fence = SDL_SubmitGPUCommandBufferAndAcquireFence(m_uploadCmdBuf);
    m_uploadPass = nullptr;
    m_uploadCmdBuf = nullptr;
    m_uploadOffset = 0;
    releaseUploadTransferBuffer(m_uploadTransferBuffer, m_uploadTransferSize, fence);
}

// util

SDLGPUPrimitiveType SDLGPUInterface::primitiveToSDLGPUPrimitive(DrawPrimitive prim) {
    SDLGPUPrimitiveType gpuPrimitive = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    switch(prim) {
        case DrawPrimitive::LINES:
            gpuPrimitive = SDL_GPU_PRIMITIVETYPE_LINELIST;
            break;
        case DrawPrimitive::LINE_STRIP:
        case DrawPrimitive::LINE_LOOP:  // no native line loop, close vertex in data
            gpuPrimitive = SDL_GPU_PRIMITIVETYPE_LINESTRIP;
            break;
        case DrawPrimitive::TRIANGLE_STRIP:
            gpuPrimitive = SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP;
            break;
        // TODO: SDL_GPU_PRIMITIVETYPE_POINTLIST ?
        default:
            break;
    }

    return gpuPrimitive;
}

#endif
