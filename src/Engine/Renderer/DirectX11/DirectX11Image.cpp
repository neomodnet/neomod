//================ Copyright (c) 2017, PG, All rights reserved. =================//
//
// Purpose:		DirectX implementation of Image
//
// $NoKeywords: $dximg
//===============================================================================//
#include "config.h"

#ifdef MCENGINE_FEATURE_DIRECTX11
#include "DirectX11Image.h"

#include "Engine.h"
#include "ConVar.h"
#include "Graphics.h"
#include "Logging.h"
#include "Algorithms.h"

#include "DirectX11Interface.h"

#include <cassert>

DirectX11Image::DirectX11Image(std::string filepath, bool mipmapped)
    : Image(std::move(filepath), mipmapped), samplerDesc() {
    this->texture = nullptr;
    this->shaderResourceView = nullptr;
    this->samplerState = nullptr;

    this->iTextureUnitBackup = 0;
    this->prevShaderResourceView = nullptr;
}

DirectX11Image::DirectX11Image(int width, int height, bool mipmapped) : Image(width, height, mipmapped), samplerDesc() {
    this->texture = nullptr;
    this->shaderResourceView = nullptr;
    this->samplerState = nullptr;

    this->iTextureUnitBackup = 0;
    this->prevShaderResourceView = nullptr;
}

DirectX11Image::~DirectX11Image() {
    this->destroy();

    if(this->samplerState != nullptr) {
        this->samplerState->Release();
        this->samplerState = nullptr;
    }
}

void DirectX11Image::init() {
    // only load if not:
    // 0. entirely transparent
    // 1. already uploaded to gpu
    // 2. failed to async load
    if(this->bLoadedImageEntirelyTransparent) {
        this->setReady(true);
        this->setAsyncReady(true);
        return;
    }
    if(this->texture != nullptr || !this->isAsyncReady()) {
        logIfCV(debug_image, "we are already loaded, bReady: {} createdImage: {} texture: {:p} bAsyncReady: {}",
                this->isReady(), this->bCreatedImage, fmt::ptr(this->texture), this->isAsyncReady());
        return;  // only load if we are not already loaded
    }

    // create texture (with initial data, unless it's mipmapped)
    const bool hasPixels = this->totalBytes() >= (u64)this->iWidth * this->iHeight * Image::NUM_CHANNELS;
    const HRESULT hr =
        this->createDX(this->iWidth, this->iHeight, hasPixels && !this->bMipmapped ? this->rawImage.get() : nullptr);
    if(FAILED(hr)) {
        engine->showMessageError(
            "Image Error", fmt::format("DirectX Image error, couldn't create texture ({}, {:x}, {:x}) on file {}", hr,
                                       hr, MAKE_DXGI_HRESULT(hr), this->sFilePath));
        return;
    }

    // upload the largest mipmap and create the others from it
    if(this->bMipmapped) {
        auto* context = static_cast<DirectX11Interface*>(g)->getDeviceContext();
        if(hasPixels) {
            context->UpdateSubresource(this->texture, 0, nullptr, this->rawImage.get(),
                                       (UINT)this->iWidth * Image::NUM_CHANNELS, 0);
        }
        context->GenerateMips(this->shaderResourceView);
    }

    // create sampler
    {
        // default sampler
        if(this->samplerState == nullptr) {
            this->samplerDesc = {};

            this->samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            this->samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
            this->samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
            this->samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            this->samplerDesc.MinLOD = -D3D11_FLOAT32_MAX;
            this->samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
            this->samplerDesc.MipLODBias =
                0.0f;  // TODO: make this configurable somehow (per texture, but also some kind of global override convar?)
            this->samplerDesc.MaxAnisotropy = 1;  // TODO: anisotropic filtering support (valid range 1 to 16)
            this->samplerDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
            this->samplerDesc.BorderColor[0] = 1.0f;
            this->samplerDesc.BorderColor[1] = 1.0f;
            this->samplerDesc.BorderColor[2] = 1.0f;
            this->samplerDesc.BorderColor[3] = 1.0f;
        }

        // customize sampler
        // NOTE: this concatenates into one single actual createOrUpdateSampler() call below because we are not this->bReady yet here on purpose
        {
            if(this->filterMode != TextureFilterMode::LINEAR) setFilterMode(this->filterMode);

            if(this->wrapMode != TextureWrapMode::CLAMP) setWrapMode(this->wrapMode);
        }

        // actually create the (customized) sampler now
        createOrUpdateSampler();
        if(this->samplerState == nullptr) {
            debugLog("DirectX Image Error: Couldn't CreateSamplerState() on file {:s}!", this->sFilePath);
            engine->showMessageError("Image Error",
                                     fmt::format("Couldn't CreateSamplerState() on file {}!", this->sFilePath));
            return;
        }
    }

    // free memory
    this->rawImage.clear();

    this->setReady(true);
}

void DirectX11Image::initAsync() {
    if(this->texture != nullptr) {
        this->setAsyncReady(true);
        return;  // only load if we are not already loaded
    }

    if(!this->bCreatedImage) {
        logIfCV(debug_rm, "Resource Manager: Loading {:s}", this->sFilePath);

        this->setAsyncReady(loadRawImage());
    } else {
        // created image is always async ready
        this->setAsyncReady(true);
    }
}

void DirectX11Image::destroy() {
    this->deleteDX();
    this->rawImage.clear();
}

void DirectX11Image::updateRegions(Mc::span<const McIRect> rects, const u8* rgbaPixels) {
    assert(this->isGPUReady() && !this->bMipmapped);

    auto* context = static_cast<DirectX11Interface*>(g)->getDeviceContext();
    for(const auto& rect : rects) {
        const D3D11_BOX box{.left = (UINT)rect.getMinX(),
                            .top = (UINT)rect.getMinY(),
                            .front = 0,
                            .right = (UINT)rect.getMaxX(),
                            .bottom = (UINT)rect.getMaxY(),
                            .back = 1};
        const UINT rowPitch = (UINT)rect.getWidth() * Image::NUM_CHANNELS;
        context->UpdateSubresource(this->texture, 0, &box, rgbaPixels, rowPitch, 0);
        rgbaPixels += (size_t)rowPitch * rect.getHeight();
    }
}

bool DirectX11Image::resize(i32 w, i32 h) {
    assert(this->isGPUReady() && !this->bMipmapped);

    // textures have a fixed size, so this needs a new one (and a view of it)
    auto* oldTexture = this->texture;
    auto* oldView = this->shaderResourceView;
    if(FAILED(this->createDX(w, h, nullptr))) return false;

    auto* device = static_cast<DirectX11Interface*>(g)->getDevice();
    auto* context = static_cast<DirectX11Interface*>(g)->getDeviceContext();

    ID3D11RenderTargetView* clearView = nullptr;
    if(SUCCEEDED(device->CreateRenderTargetView(this->texture, nullptr, &clearView))) {
        constexpr FLOAT transparent[4]{0.f, 0.f, 0.f, 0.f};
        context->ClearRenderTargetView(clearView, transparent);
        clearView->Release();
    }

    const D3D11_BOX kept{.left = 0,
                         .top = 0,
                         .front = 0,
                         .right = (UINT)Mc::min(w, this->iWidth),
                         .bottom = (UINT)Mc::min(h, this->iHeight),
                         .back = 1};
    context->CopySubresourceRegion(this->texture, 0, 0, 0, 0, oldTexture, 0, &kept);
    oldView->Release();
    oldTexture->Release();

    this->iWidth = w;
    this->iHeight = h;
    return true;
}

HRESULT DirectX11Image::createDX(i32 w, i32 h, const u8* initialPixels) {
    auto* device = static_cast<DirectX11Interface*>(g)->getDevice();

    // cap to 32px smallest mipmap (same as OpenGL)
    const UINT maxDim = (UINT)Mc::max(w, h);
    const UINT mipLevels = this->bMipmapped ? (UINT)Mc::max(1, (int)std::floor(std::log2(maxDim)) - 4) : 1;

    // create texture
    D3D11_TEXTURE2D_DESC textureDesc;
    {
        textureDesc.Width = (UINT)w;
        textureDesc.Height = (UINT)h;
        textureDesc.MipLevels = mipLevels;
        textureDesc.ArraySize = 1;
        textureDesc.Format = Image::NUM_CHANNELS == 4
                                 ? DXGI_FORMAT_R8G8B8A8_UNORM
                                 : (Image::NUM_CHANNELS == 3 ? DXGI_FORMAT_R8_UNORM
                                                             : (Image::NUM_CHANNELS == 1 ? DXGI_FORMAT_R8_UNORM
                                                                                         : DXGI_FORMAT_R8G8B8A8_UNORM));
        textureDesc.SampleDesc.Count = 1;
        textureDesc.SampleDesc.Quality = 0;
        textureDesc.Usage = D3D11_USAGE_DEFAULT;
        textureDesc.BindFlags = (initialPixels ? 0 : D3D11_BIND_RENDER_TARGET) | D3D11_BIND_SHADER_RESOURCE;
        textureDesc.CPUAccessFlags = 0;
        textureDesc.MiscFlags = this->bMipmapped ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0;
    }
    const D3D11_SUBRESOURCE_DATA initData{
        .pSysMem = initialPixels, .SysMemPitch = (UINT)w * Image::NUM_CHANNELS, .SysMemSlicePitch = 0};

    ID3D11Texture2D* newTexture = nullptr;
    HRESULT hr = device->CreateTexture2D(&textureDesc, initialPixels ? &initData : nullptr, &newTexture);
    if(FAILED(hr)) {
        debugLog("DirectX Image Error: Couldn't CreateTexture2D({}, {:x}, {:x}) on file {:s}!", hr, hr,
                 MAKE_DXGI_HRESULT(hr), this->sFilePath);
        return hr;
    }

    // create shader resource view
    D3D11_SHADER_RESOURCE_VIEW_DESC shaderResourceViewDesc{};
    {
        shaderResourceViewDesc.Format = textureDesc.Format;
        shaderResourceViewDesc.ViewDimension = D3D_SRV_DIMENSION::D3D11_SRV_DIMENSION_TEXTURE2D;
        shaderResourceViewDesc.Texture2D.MipLevels = mipLevels;
        shaderResourceViewDesc.Texture2D.MostDetailedMip = 0;
    }
    ID3D11ShaderResourceView* newView = nullptr;
    hr = device->CreateShaderResourceView(newTexture, &shaderResourceViewDesc, &newView);
    if(FAILED(hr)) {
        debugLog("DirectX Image Error: Couldn't CreateShaderResourceView({}, {:x}, {:x}) on file {:s}!", hr, hr,
                 MAKE_DXGI_HRESULT(hr), this->sFilePath);
        newTexture->Release();
        return hr;
    }

    this->texture = newTexture;
    this->shaderResourceView = newView;
    return S_OK;
}

void DirectX11Image::deleteDX() {
    if(this->shaderResourceView != nullptr) {
        this->shaderResourceView->Release();
        this->shaderResourceView = nullptr;
    }

    if(this->texture != nullptr) {
        this->texture->Release();
        this->texture = nullptr;
    }
}

void DirectX11Image::bind(unsigned int textureUnit) const {
    if(!this->isReady()) return;
    assert(textureUnit < Graphics::MAX_TEXTURE_UNITS);

    this->iTextureUnitBackup = textureUnit;

    auto* dx11 = static_cast<DirectX11Interface*>(g);
    auto* context = dx11->getDeviceContext();
    // backup
    // HACKHACK: slow af
    {
        // release previous backup if unbind() was never called
        if(this->prevShaderResourceView != nullptr) {
            this->prevShaderResourceView->Release();
            this->prevShaderResourceView = nullptr;
        }
        context->PSGetShaderResources(textureUnit, 1, &this->prevShaderResourceView);
    }

    context->PSSetShaderResources(textureUnit, 1, &this->shaderResourceView);
    context->PSSetSamplers(textureUnit, 1, &this->samplerState);
}

void DirectX11Image::unbind() const {
    if(!this->isReady()) return;

    // restore
    // HACKHACK: slow af
    {
        static_cast<DirectX11Interface*>(g)->getDeviceContext()->PSSetShaderResources(this->iTextureUnitBackup, 1,
                                                                                      &this->prevShaderResourceView);

        // refcount
        {
            if(this->prevShaderResourceView != nullptr) {
                this->prevShaderResourceView->Release();
                this->prevShaderResourceView = nullptr;
            }
        }
    }
}

void DirectX11Image::setFilterMode(TextureFilterMode filterMode) {
    Image::setFilterMode(filterMode);

    switch(filterMode) {
        case TextureFilterMode::NONE:
            this->samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
            break;
        case TextureFilterMode::LINEAR:
            this->samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            break;
        case TextureFilterMode::MIPMAP:
            this->samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
            break;
    }

    // TODO: anisotropic filtering support (this->samplerDesc.Filter = D3D11_FILTER_ANISOTROPIC), needs new FILTER_MODE_ANISOTROPIC and support in other renderers (implies mipmapping)

    if(!this->isGPUReady()) return;

    createOrUpdateSampler();
}

void DirectX11Image::setWrapMode(TextureWrapMode wrapMode) {
    Image::setWrapMode(wrapMode);

    switch(wrapMode) {
        case TextureWrapMode::CLAMP:
            this->samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
            this->samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
            this->samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
            break;
        case TextureWrapMode::REPEAT:
            this->samplerDesc.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
            this->samplerDesc.AddressV = D3D11_TEXTURE_ADDRESS_WRAP;
            this->samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
            break;
    }

    if(!this->isGPUReady()) return;

    createOrUpdateSampler();
}

void DirectX11Image::createOrUpdateSampler() {
    if(this->samplerState != nullptr) {
        this->samplerState->Release();
        this->samplerState = nullptr;
    }

    static_cast<DirectX11Interface*>(g)->getDevice()->CreateSamplerState(&this->samplerDesc, &this->samplerState);
}

#endif
