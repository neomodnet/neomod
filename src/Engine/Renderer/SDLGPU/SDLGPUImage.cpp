//================ Copyright (c) 2026, WH, All rights reserved. =================//
//
// Purpose:		SDL_gpu implementation of Image
//
// $NoKeywords: $sdlgpuimg
//===============================================================================//
#include "config.h"
#include "UniquePtr.h"

#ifdef MCENGINE_FEATURE_SDLGPU

#include <SDL3/SDL_gpu.h>

#include "SDLGPUImage.h"

#include "Algorithms.h"
#include "ConVar.h"
#include "Engine.h"
#include "Graphics.h"
#include "Logging.h"

#include "SDLGPUInterface.h"

#include <cassert>
#include <cstring>

namespace {
[[nodiscard]] constexpr bool operator==(const SDL_GPUSamplerCreateInfo &a, const SDL_GPUSamplerCreateInfo &b) noexcept {
    // clang-format off
    return a.min_filter == b.min_filter &&
           a.mag_filter == b.mag_filter &&
           a.mipmap_mode == b.mipmap_mode &&
           a.address_mode_u == b.address_mode_u &&
           a.address_mode_v == b.address_mode_v &&
           a.address_mode_w == b.address_mode_w &&
           a.mip_lod_bias == b.mip_lod_bias &&
           a.max_anisotropy == b.max_anisotropy &&
           a.compare_op == b.compare_op &&
           a.min_lod == b.min_lod &&
           a.max_lod == b.max_lod &&
           a.enable_anisotropy == b.enable_anisotropy &&
           a.enable_compare == b.enable_compare &&
           a.props == b.props;
    // clang-format on
}
}  // namespace

SDLGPUImage::SDLGPUImage(SDLGPUInterface *gpu, SDL_GPUDevice *device, std::string filepath, bool mipmapped)
    : Image(std::move(filepath), mipmapped),
      m_gpu(gpu),
      m_device(device),
      m_lastSamplerCreateInfo(Mc::make_unique<SDL_GPUSamplerCreateInfo>()) {}

SDLGPUImage::SDLGPUImage(SDLGPUInterface *gpu, SDL_GPUDevice *device, int width, int height, bool mipmapped)
    : Image(width, height, mipmapped),
      m_gpu(gpu),
      m_device(device),
      m_lastSamplerCreateInfo(Mc::make_unique<SDL_GPUSamplerCreateInfo>()) {}

SDLGPUImage::~SDLGPUImage() {
    if(!m_gpu || !m_device) return;
    this->destroy();

    m_gpu->releaseSampler(m_sampler);
}

void SDLGPUImage::init() {
    if(!m_gpu || !m_device) {
        debugLog("SDLGPUImage: no GPU/device context");
        this->setReady(false);
        return;
    }
    if(this->bLoadedImageEntirelyTransparent) {
        this->setReady(true);
        this->setAsyncReady(true);
        return;
    }
    if(!this->isAsyncReady()) return;

    // free raw image
    this->rawImage.clear();

    this->setReady(m_texture != nullptr && m_sampler != nullptr);
}

void SDLGPUImage::initAsync() {
    if(m_texture != nullptr) {
        this->setAsyncReady(true);
        return;
    }

    // load raw image from file if needed
    if(!this->bCreatedImage) {
        logIfCV(debug_rm, "Resource Manager: Loading {:s}", this->sFilePath);
        if(!loadRawImage()) {
            this->setAsyncReady(false);
            return;
        }
    }

    if(this->isInterrupted()) return;

    // create sampler (applies current filter/wrap mode)
    if(m_sampler == nullptr) {
        if(this->filterMode != TextureFilterMode::LINEAR) setFilterMode(this->filterMode);
        if(this->wrapMode != TextureWrapMode::CLAMP) setWrapMode(this->wrapMode);
        createOrUpdateSampler();
    }

    if(!m_sampler) {
        debugLog("SDLGPUImage Error: Couldn't CreateGPUSampler() on {}!", this->getDebugIdentifier());
        this->setAsyncReady(false);
        return;
    }

    // needs to be a render target for GenerateMipmaps
    m_texture = this->createTexture(this->iWidth, this->iHeight, this->bMipmapped);
    if(!m_texture) {
        this->setAsyncReady(false);
        return;
    }

    // upload pixel data (and generate mipmaps if needed)
    if(this->totalBytes() >= (u64)this->iWidth * this->iHeight * Image::NUM_CHANNELS) {
        const McIRect fullImage{0, 0, this->iWidth, this->iHeight};
        this->updateRegions({&fullImage, 1}, this->rawImage.get());
    }

    this->setAsyncReady(true);
}

void SDLGPUImage::destroy() {
    if(!m_device || !m_gpu) return;
    m_gpu->releaseTexture(m_texture);
    this->rawImage.clear();
}

void SDLGPUImage::bind(unsigned int textureUnit) const {
    if(!m_gpu || !m_device || !this->isReady()) return;
    assert(textureUnit < Graphics::MAX_TEXTURE_UNITS);

    // save current binding for nested bind/unbind support
    m_boundUnit = textureUnit;
    m_prevTexture = m_gpu->getBoundTexture(textureUnit);
    m_prevSampler = m_gpu->getBoundSampler(textureUnit);

    m_gpu->setBoundTexture(textureUnit, m_texture);
    m_gpu->setBoundSampler(textureUnit, m_sampler);
}

void SDLGPUImage::unbind() const {
    if(!m_gpu || !m_device || !this->isReady()) return;

    m_gpu->setBoundTexture(m_boundUnit, m_prevTexture);
    m_gpu->setBoundSampler(m_boundUnit, m_prevSampler);
}

void SDLGPUImage::setFilterMode(TextureFilterMode newFilterMode) {
    Image::setFilterMode(newFilterMode);
    if(!m_gpu || !m_device || !this->isGPUReady()) return;
    createOrUpdateSampler();
}

void SDLGPUImage::setWrapMode(TextureWrapMode newWrapMode) {
    Image::setWrapMode(newWrapMode);
    if(!m_gpu || !m_device || !this->isGPUReady()) return;
    createOrUpdateSampler();
}

SDL_GPUTexture *SDLGPUImage::createTexture(i32 w, i32 h, bool renderTarget) const {
    // calculate mip levels: cap to 32px smallest mipmap (same as OpenGL/DX11)
    const u32 maxDim = (u32)Mc::max(w, h);
    const u32 mipLevels =
        this->bMipmapped ? (u32)Mc::max(2, (int)std::floor(std::log2(maxDim)) - 4) : 1;  // must be > 1 if mipmapped

    SDL_GPUTextureCreateInfo texInfo{};
    texInfo.type = SDL_GPU_TEXTURETYPE_2D;
    texInfo.format = (SDL_GPUTextureFormat)SDLGPUInterface::DEFAULT_TEXTURE_FORMAT;
    texInfo.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    if(renderTarget) texInfo.usage |= SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    texInfo.width = (u32)w;
    texInfo.height = (u32)h;
    texInfo.layer_count_or_depth = 1;
    texInfo.num_levels = mipLevels;
    texInfo.sample_count = SDL_GPU_SAMPLECOUNT_1;

    auto *texture = SDL_CreateGPUTexture(m_device, &texInfo);
    if(!texture) {
        debugLog("SDLGPUImage Error: Couldn't CreateGPUTexture() ({}x{}) on {}: {}", w, h, this->getDebugIdentifier(),
                 SDL_GetError());
    }
    return texture;
}

void SDLGPUImage::updateRegions(Mc::span<const McIRect> rects, const u8 *rgbaPixels) {
    u32 uploadBytes = 0;
    for(const auto &rect : rects) uploadBytes += (u32)(rect.getWidth() * rect.getHeight()) * Image::NUM_CHANNELS;
    if(!m_texture || uploadBytes == 0) return;

    u32 poolBufSize = 0;
    auto *transferBuf = m_gpu->acquireUploadTransferBuffer(uploadBytes, poolBufSize);
    if(!transferBuf) return;

    // map and copy pixel data
    void *mapped = SDL_MapGPUTransferBuffer(m_device, transferBuf, false);
    if(!mapped) {
        m_gpu->releaseUploadTransferBuffer(transferBuf, poolBufSize);
        return;
    }
    std::memcpy(mapped, rgbaPixels, uploadBytes);
    SDL_UnmapGPUTransferBuffer(m_device, transferBuf);

    // upload via copy pass, then generate mipmaps
    SDL_GPUFence *fence = nullptr;
    if(auto *cmdBuf = SDL_AcquireGPUCommandBuffer(m_device)) {
        if(auto *copyPass = SDL_BeginGPUCopyPass(cmdBuf)) {
            SDL_GPUTextureTransferInfo src{};
            src.transfer_buffer = transferBuf;

            for(const auto &rect : rects) {
                SDL_GPUTextureRegion dst{};
                dst.texture = m_texture;
                dst.x = (u32)rect.getMinX();
                dst.y = (u32)rect.getMinY();
                dst.w = (u32)rect.getWidth();
                dst.h = (u32)rect.getHeight();
                dst.d = 1;

                SDL_UploadToGPUTexture(copyPass, &src, &dst, false);
                src.offset += dst.w * dst.h * Image::NUM_CHANNELS;
            }
            SDL_EndGPUCopyPass(copyPass);
        }

        if(this->bMipmapped) {
            SDL_GenerateMipmapsForGPUTexture(cmdBuf, m_texture);
        }

        // the pool parks the transfer buffer until this fence signals, so there's no need to wait for the upload here
        fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmdBuf);
    }

    m_gpu->releaseUploadTransferBuffer(transferBuf, poolBufSize, fence);
}

bool SDLGPUImage::resize(i32 w, i32 h) {
    assert(this->isGPUReady() && !this->bMipmapped);

    // textures have a fixed size, so this needs a new one (which is a render target for the clear)
    SDL_GPUTexture *resized = this->createTexture(w, h, true);
    if(!resized) return false;

    auto *cmdBuf = SDL_AcquireGPUCommandBuffer(m_device);
    if(!cmdBuf) {
        debugLog("SDLGPUImage Error: Couldn't AcquireGPUCommandBuffer(): {}", SDL_GetError());
        m_gpu->releaseTexture(resized);
        return false;
    }

    SDL_GPUColorTargetInfo clearTarget{};
    clearTarget.texture = resized;
    clearTarget.load_op = SDL_GPU_LOADOP_CLEAR;
    clearTarget.store_op = SDL_GPU_STOREOP_STORE;
    if(auto *clearPass = SDL_BeginGPURenderPass(cmdBuf, &clearTarget, 1, nullptr)) {
        SDL_EndGPURenderPass(clearPass);
    }

    if(auto *copyPass = SDL_BeginGPUCopyPass(cmdBuf)) {
        SDL_GPUTextureLocation src{}, dst{};
        src.texture = m_texture;
        dst.texture = resized;
        SDL_CopyGPUTextureToTexture(copyPass, &src, &dst, (u32)Mc::min(w, this->iWidth), (u32)Mc::min(h, this->iHeight),
                                    1, false);
        SDL_EndGPUCopyPass(copyPass);
    }
    SDL_SubmitGPUCommandBuffer(cmdBuf);

    // draws are recorded lazily, get the ones that use the old texture to SDL before it's released
    m_gpu->flush();
    m_gpu->releaseTexture(m_texture);

    m_texture = resized;
    this->iWidth = w;
    this->iHeight = h;
    return true;
}

void SDLGPUImage::createOrUpdateSampler() {
    {
        SDL_GPUSamplerCreateInfo samplerInfo{};

        switch(this->filterMode) {
            case TextureFilterMode::NONE:
                samplerInfo.min_filter = SDL_GPU_FILTER_NEAREST;
                samplerInfo.mag_filter = SDL_GPU_FILTER_NEAREST;
                samplerInfo.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
                break;
            case TextureFilterMode::LINEAR:
            case TextureFilterMode::MIPMAP:
                samplerInfo.min_filter = SDL_GPU_FILTER_LINEAR;
                samplerInfo.mag_filter = SDL_GPU_FILTER_LINEAR;
                samplerInfo.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
                break;
        }

        switch(this->wrapMode) {
            case TextureWrapMode::CLAMP:
                samplerInfo.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
                samplerInfo.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
                samplerInfo.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
                break;
            case TextureWrapMode::REPEAT:
                samplerInfo.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
                samplerInfo.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
                samplerInfo.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
                break;
        }

        samplerInfo.max_lod = this->bMipmapped ? 1000.0f : 0.0f;
        if(m_sampler) {
            // nothing to do
            if(*m_lastSamplerCreateInfo == samplerInfo) {
                return;
            }
            m_gpu->releaseSampler(m_sampler);
        }
        *m_lastSamplerCreateInfo = samplerInfo;
    }

    m_sampler = SDL_CreateGPUSampler(m_device, m_lastSamplerCreateInfo.get());
}

#endif
