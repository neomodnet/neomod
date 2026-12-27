// Copyright (c) 2016, PG, All rights reserved.
#include "OpenGLImage.h"
#include "Algorithms.h"

#if defined(MCENGINE_FEATURE_OPENGL) || defined(MCENGINE_FEATURE_GLES32)

#include <array>
#include <cassert>
#include <cmath>
#include <utility>

#include "Engine.h"
#include "ConVar.h"
#include "File.h"
#include "Graphics.h"
#include "Logging.h"

#include "OpenGLHeaders.h"
#include "OpenGLStateCache.h"
#include "OpenGLInterface.h"

OpenGLImage::~OpenGLImage() { this->destroy(); }

void OpenGLImage::init() {
    // only load if not:
    // 0. entirely transparent
    // 1. already uploaded to gpu
    // 2. failed to async load
    if(this->bLoadedImageEntirelyTransparent) {
        this->setReady(true);
        this->setAsyncReady(true);
        return;
    }
    if(this->GLTexture != 0 || !this->isAsyncReady()) {
        if(cv::debug_image.getBool()) {
            debugLog("we are already loaded, bReady: {} createdImage: {} GLTexture: {} bAsyncReady: {}",
                     this->isReady(), this->bCreatedImage, this->GLTexture, this->isAsyncReady());
        }
        return;
    }

    logIfCV(debug_image, "loading {}", this->sFilePath.empty() ? this->sName : this->sFilePath);

    // rawImage cannot be empty here, if it is, we're screwed
    assert(this->totalBytes() != 0);

    this->createGL();

    // upload to gpu
    const int width = this->rawImage.getX();
    const int height = this->rawImage.getY();
    if(!this->bMipmapped) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, this->rawImage.get());
    } else {
        // cap mipmap levels at 32px minimum dimension to avoid excessive generation cost
        // we're not going to care about huge images looking good when downscaled to webpage icon size
        const int maxLevel = Mc::max(0, (int)std::floor(std::log2(Mc::max(width, height))) - 5);

        // the levels are allocated before level 0 is uploaded, and with the final level count set first.
        // otherwise the driver reallocates the texture and copies level 0 synchronously.
        // level 0 has to come first: Mesa guesses its size from any other level, which is wrong for odd sizes,
        // and the first blit below then ends up in a discarded texture
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, maxLevel);
        for(int level = 0; level <= maxLevel; level++) {
            glTexImage2D(GL_TEXTURE_2D, level, GL_RGBA, Mc::max(1, width >> level), Mc::max(1, height >> level), 0,
                         GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        }

        // framebuffers to blit the mip levels (read, draw)
        std::array<GLuint, 2> framebuffers{};
        const unsigned int prevFramebuffer = GLStateCache::getCurrentFramebuffer();
        glGenFramebuffers(2, framebuffers.data());
        const bool scissor = glIsEnabled(GL_SCISSOR_TEST);
        if(scissor) glDisable(GL_SCISSOR_TEST);

        // attaching makes the driver convert the texture to a renderable layout.
        // done while it's still empty, so that there's nothing to copy (after the upload this costs milliseconds)
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffers[1]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, this->GLTexture, 0);

        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, this->rawImage.get());

        // each level is a linear blit of the previous one, like SDL_gpu generates them.
        // NVIDIA's glGenerateMipmap shifts some levels made from an odd-sized one by a texel along the other axis.
        for(int level = 1; level <= maxLevel; level++) {
            glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffers[0]);
            glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, this->GLTexture,
                                   level - 1);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffers[1]);
            glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, this->GLTexture, level);
            glBlitFramebuffer(0, 0, Mc::max(1, width >> (level - 1)), Mc::max(1, height >> (level - 1)), 0, 0,
                              Mc::max(1, width >> level), Mc::max(1, height >> level), GL_COLOR_BUFFER_BIT, GL_LINEAR);
        }

        if(scissor) glEnable(GL_SCISSOR_TEST);
        glBindFramebuffer(GL_FRAMEBUFFER, prevFramebuffer);
        glDeleteFramebuffers(2, framebuffers.data());
    }

    // free from RAM (it's now in VRAM)
    this->rawImage.clear();

    this->setReady(true);

    if(this->filterMode != TextureFilterMode::LINEAR) {
        setFilterMode(this->filterMode);
    }

    if(this->wrapMode != TextureWrapMode::CLAMP) {
        setWrapMode(this->wrapMode);
    }
}

void OpenGLImage::initAsync() {
    if(this->GLTexture != 0) {
        this->setAsyncReady(true);
        return;  // only load if we are not already loaded
    }

    if(!this->bCreatedImage) {
        logIfCV(debug_rm, "Resource Manager: Loading {:s}", this->sFilePath.c_str());

        this->setAsyncReady(loadRawImage());
    } else {
        // created image is always async ready
        this->setAsyncReady(true);
    }
}

void OpenGLImage::destroy() {
    this->deleteGL();
    this->rawImage.clear();
}

void OpenGLImage::updateRegions(Mc::span<const McIRect> rects, const u8 *rgbaPixels) {
    assert(this->isGPUReady() && !this->bMipmapped);

    glBindTexture(GL_TEXTURE_2D, this->GLTexture);
    for(const auto &rect : rects) {
        glTexSubImage2D(GL_TEXTURE_2D, 0, rect.getMinX(), rect.getMinY(), rect.getWidth(), rect.getHeight(), GL_RGBA,
                        GL_UNSIGNED_BYTE, rgbaPixels);
        rgbaPixels += (size_t)rect.getWidth() * rect.getHeight() * Image::NUM_CHANNELS;
    }
}

bool OpenGLImage::resize(i32 w, i32 h) {
    assert(this->isGPUReady() && !this->bMipmapped);

    unsigned int oldTexture = this->GLTexture;
    this->createGL();
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);

    unsigned int framebuffer = 0;
    const unsigned int prevFramebuffer = GLStateCache::getCurrentFramebuffer();
    const bool scissor = glIsEnabled(GL_SCISSOR_TEST);
    if(scissor) glDisable(GL_SCISSOR_TEST);

    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, this->GLTexture, 0);
    const bool allocated = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if(allocated) {
        glClearColor(0.f, 0.f, 0.f, 0.f);
        glClear(GL_COLOR_BUFFER_BIT);

        // from the old texture in the framebuffer to the new one, which is still bound
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, oldTexture, 0);
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, Mc::min(w, this->iWidth), Mc::min(h, this->iHeight));
    } else {
        debugLog("OpenGL Image Error: Couldn't allocate {}x{} for {}", w, h, this->getDebugIdentifier());
        std::swap(this->GLTexture, oldTexture);
    }

    glBindFramebuffer(GL_FRAMEBUFFER, prevFramebuffer);
    glDeleteFramebuffers(1, &framebuffer);
    if(scissor) glEnable(GL_SCISSOR_TEST);
    glDeleteTextures(1, &oldTexture);
    if(!allocated) return false;

    this->iWidth = w;
    this->iHeight = h;
    setFilterMode(this->filterMode);
    setWrapMode(this->wrapMode);
    return true;
}

void OpenGLImage::createGL() {
    glGenTextures(1, &this->GLTexture);
    glBindTexture(GL_TEXTURE_2D, this->GLTexture);

    // set texture filtering mode (mipmapping is disabled by default)
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, this->bMipmapped ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    // texture wrapping, defaults to clamp
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

void OpenGLImage::deleteGL() {
#ifdef MCENGINE_PLATFORM_WASM
    constexpr bool hasGLFuncs = true;
#else
    const bool hasGLFuncs = glDeleteTextures != nullptr && glIsTexture != nullptr;
#endif
    if(this->GLTexture != 0 && hasGLFuncs) {
        if(!glIsTexture(this->GLTexture)) {
            debugLog("WARNING: tried to glDeleteTexture on {} ({:p}), which is not a valid GL texture!", this->sName,
                     static_cast<const void *>(&this->GLTexture));
        } else {
            glDeleteTextures(1, &this->GLTexture);
        }
    }
    this->GLTexture = 0;
}

void OpenGLImage::bind(unsigned int textureUnit) const {
    if(!this->isReady()) return;
    assert(textureUnit < Graphics::MAX_TEXTURE_UNITS);

    this->iTextureUnitBackup = textureUnit;

    // entirely transparent images were never uploaded, bind the shared transparent texture in their place
    GLStateCache::bindTexture(textureUnit, this->bLoadedImageEntirelyTransparent
                                               ? static_cast<OpenGLInterface *>(g)->getTransparentTexture()
                                               : this->GLTexture);
}

void OpenGLImage::unbind() const {
    if(!this->isReady() || !cv::r_gl_image_unbind.getBool()) return;

    GLStateCache::bindTexture(this->iTextureUnitBackup, 0);
}

void OpenGLImage::setFilterMode(TextureFilterMode filterMode) {
    Image::setFilterMode(filterMode);
    if(!this->isGPUReady()) return;

    bind();
    {
        switch(filterMode) {
            case TextureFilterMode::NONE:
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
                break;
            case TextureFilterMode::LINEAR:
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                break;
            case TextureFilterMode::MIPMAP:
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                break;
        }
    }
    unbind();
}

void OpenGLImage::setWrapMode(TextureWrapMode wrapMode) {
    Image::setWrapMode(wrapMode);
    if(!this->isGPUReady()) return;

    bind();
    {
        switch(wrapMode) {
            case TextureWrapMode::CLAMP:  // NOTE: there is also GL_CLAMP, which works a bit differently
                                          // concerning the border color
                glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                break;
            case TextureWrapMode::REPEAT:
                glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
                glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
                break;
        }
    }
    unbind();
}

#endif
