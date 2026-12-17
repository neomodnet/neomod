// Copyright (c) 2016, PG, All rights reserved.
#include "OpenGLInterface.h"

#if defined(MCENGINE_FEATURE_OPENGL) || defined(MCENGINE_FEATURE_GLES32)

#include "Camera.h"
#include "Color.h"
#include "ConVar.h"
#include "ContainerRanges.h"
#include "Engine.h"
#include "FixedSizeArray.h"
#include "LaunchArgs.h"
#include "Logging.h"
#include "Matrices.h"
#include "VertexArrayObject.h"
#include "Algorithms.h"

#include "OpenGLHeaders.h"
#include "OpenGLImage.h"
#include "OpenGLRenderTarget.h"
#include "OpenGLShader.h"
#include "OpenGLStateCache.h"
#include "OpenGLSync.h"
#include "OpenGLVertexArrayObject.h"

#include "binary_embed.h"
#include "Graphics_private.h"

#include <SDL3/SDL_video.h>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

#ifndef MCENGINE_PLATFORM_WASM
#ifdef MCENGINE_FEATURE_GLES32
#include "glad/glad_egl.h"
#endif
#endif

namespace {
void setGLLog([[maybe_unused]] bool on) {
    // webgl has no debug output
#ifndef MCENGINE_PLATFORM_WASM
    if(!(!!glDebugMessageCallbackARB || !!glDebugMessageCallback)) return;
    if(on) {
        glEnable(GL_DEBUG_OUTPUT);
    } else {
        glDisable(GL_DEBUG_OUTPUT);
    }
#endif
}
}  // namespace

namespace cv {
static ConVar debug_opengl_v("debug_opengl_v", false, CLIENT | HIDDEN,
                             [](float val) -> void { setGLLog(!!static_cast<int>(val)); });
static ConVar r_gl_block_immediate(
    "r_gl_block_immediate", true, CLIENT,
    "whether to wait on OpenGL commands to finish on the GPU immediately or before the next draw batch");
}  // namespace cv

namespace {
#ifndef MCENGINE_PLATFORM_WASM
#ifdef MCENGINE_FEATURE_GLES32
bool EGLLoaded{false};
bool GLESLoaded{false};
#else
bool GLLoaded{false};
#endif
#endif

void dumpGLContextInfo() {
    std::string info = "Initial OpenGL Context:\n";
    int current;
    for(int i = 0; auto [enm, str] : std::array<std::pair<SDL_GLAttr, std::string_view>, 28>{
                       {{SDL_GL_RED_SIZE, "GL_RED_SIZE"sv},
                        {SDL_GL_GREEN_SIZE, "GL_GREEN_SIZE"sv},
                        {SDL_GL_BLUE_SIZE, "GL_BLUE_SIZE"sv},
                        {SDL_GL_ALPHA_SIZE, "GL_ALPHA_SIZE"sv},
                        {SDL_GL_BUFFER_SIZE, "GL_BUFFER_SIZE"sv},
                        {SDL_GL_DOUBLEBUFFER, "GL_DOUBLEBUFFER"sv},
                        {SDL_GL_DEPTH_SIZE, "GL_DEPTH_SIZE"sv},
                        {SDL_GL_STENCIL_SIZE, "GL_STENCIL_SIZE"sv},
                        {SDL_GL_ACCUM_RED_SIZE, "GL_ACCUM_RED_SIZE"sv},
                        {SDL_GL_ACCUM_GREEN_SIZE, "GL_ACCUM_GREEN_SIZE"sv},
                        {SDL_GL_ACCUM_BLUE_SIZE, "GL_ACCUM_BLUE_SIZE"sv},
                        {SDL_GL_ACCUM_ALPHA_SIZE, "GL_ACCUM_ALPHA_SIZE"sv},
                        {SDL_GL_STEREO, "GL_STEREO"sv},
                        {SDL_GL_MULTISAMPLEBUFFERS, "GL_MULTISAMPLEBUFFERS"sv},
                        {SDL_GL_MULTISAMPLESAMPLES, "GL_MULTISAMPLESAMPLES"sv},
                        {SDL_GL_ACCELERATED_VISUAL, "GL_ACCELERATED_VISUAL"sv},
                        {SDL_GL_RETAINED_BACKING, "GL_RETAINED_BACKING"sv},
                        {SDL_GL_CONTEXT_MAJOR_VERSION, "GL_CONTEXT_MAJOR_VERSION"sv},
                        {SDL_GL_CONTEXT_MINOR_VERSION, "GL_CONTEXT_MINOR_VERSION"sv},
                        {SDL_GL_CONTEXT_FLAGS, "GL_CONTEXT_FLAGS"sv},
                        {SDL_GL_CONTEXT_PROFILE_MASK, "GL_CONTEXT_PROFILE_MASK"sv},
                        {SDL_GL_SHARE_WITH_CURRENT_CONTEXT, "GL_SHARE_WITH_CURRENT_CONTEXT"sv},
                        {SDL_GL_FRAMEBUFFER_SRGB_CAPABLE, "GL_FRAMEBUFFER_SRGB_CAPABLE"sv},
                        {SDL_GL_CONTEXT_RELEASE_BEHAVIOR, "GL_CONTEXT_RELEASE_BEHAVIOR"sv},
                        {SDL_GL_CONTEXT_RESET_NOTIFICATION, "GL_CONTEXT_RESET_NOTIFICATION"sv},
                        {SDL_GL_CONTEXT_NO_ERROR, "GL_CONTEXT_NO_ERROR"sv},
                        {SDL_GL_FLOATBUFFERS, "GL_FLOATBUFFERS"sv},
                        {SDL_GL_EGL_PLATFORM, "GL_EGL_PLATFORM"sv}}}) {
        // sdl queries this one from gl, and webgl warns about the unknown enum
        if(Env::cfg(OS::WASM) && enm == SDL_GL_CONTEXT_RELEASE_BEHAVIOR) continue;
        if(SDL_GL_GetAttribute(enm, &current)) {
            i++;
            info += fmt::format(" {:<30}: {:<3}", str, current);
            if(!(i % 4)) info.push_back('\n');
        }
    }
    if(info.back() == '\n') info.pop_back();  // remove trailing newline
    logRaw(info);
}

#ifndef MCENGINE_PLATFORM_WASM
std::string glDebugSourceString(GLenum source) {
    switch(source) {
        case GL_DEBUG_SOURCE_API:
            return "API";
        case GL_DEBUG_SOURCE_WINDOW_SYSTEM:
            return "WINDOW_SYSTEM";
        case GL_DEBUG_SOURCE_SHADER_COMPILER:
            return "SHADER_COMPILER";
        case GL_DEBUG_SOURCE_THIRD_PARTY:
            return "THIRD_PARTY";
        case GL_DEBUG_SOURCE_APPLICATION:
            return "APPLICATION";
        case GL_DEBUG_SOURCE_OTHER:
            return "OTHER";
        default:
            return fmt::format("{:04x}", source);
    }
}

std::string glDebugTypeString(GLenum type) {
    switch(type) {
        case GL_DEBUG_TYPE_ERROR:
            return "ERROR";
        case GL_DEBUG_TYPE_DEPRECATED_BEHAVIOR:
            return "DEPRECATED_BEHAVIOR";
        case GL_DEBUG_TYPE_UNDEFINED_BEHAVIOR:
            return "UNDEFINED_BEHAVIOR";
        case GL_DEBUG_TYPE_PORTABILITY:
            return "PORTABILITY";
        case GL_DEBUG_TYPE_PERFORMANCE:
            return "PERFORMANCE";
        case GL_DEBUG_TYPE_OTHER:
            return "OTHER";
        case GL_DEBUG_TYPE_MARKER:
            return "MARKER";
        case GL_DEBUG_TYPE_PUSH_GROUP:
            return "PUSH_GROUP";
        case GL_DEBUG_TYPE_POP_GROUP:
            return "POP_GROUP";
        default:
            return fmt::format("{:04x}", type);
    }
}

std::string glDebugSeverityString(GLenum severity) {
    switch(severity) {
        case GL_DEBUG_SEVERITY_HIGH:
            return "HIGH";
        case GL_DEBUG_SEVERITY_MEDIUM:
            return "MEDIUM";
        case GL_DEBUG_SEVERITY_LOW:
            return "LOW";
        case GL_DEBUG_SEVERITY_NOTIFICATION:
            return "NOTIFICATION";
        default:
            return fmt::format("{:04x}", severity);
    }
}

void GLAPIENTRY glDebugCB(GLenum source, GLenum type, GLuint id, GLenum severity, GLsizei length, const GLchar *message,
                          const void * /*userParam*/) {
    logRaw("[GLDebugCB]");
    logRaw("    message: {}", std::string(message, length));
    logRaw("    time: {:.4f}", engine->getTime());
    logRaw("    id: {}", id);
    logRaw("    source: {}", glDebugSourceString(source));
    logRaw("    type: {}", glDebugTypeString(type));
    logRaw("    severity: {}", glDebugSeverityString(severity));
}
#endif

// resolves the gl functions, false if they can't be used
bool load() {
#ifndef MCENGINE_PLATFORM_WASM
    void *eglDisplay = SDL_EGL_GetCurrentDisplay();
#ifdef MCENGINE_FEATURE_GLES32
    int loadedEGLVer = gladLoaderLoadEGL(!!eglDisplay ? eglDisplay : EGL_NO_DISPLAY);
    if(!loadedEGLVer) {
        debugLog("WARNING: glad failed to load EGL, GL ES may fail to load");
    } else {
        EGLLoaded = true;
        debugLog("gladLoaderLoadEGL({:p}) loaded version {:d}.{:d}",
                 (void *)(!!eglDisplay ? eglDisplay : EGL_NO_DISPLAY), GLAD_VERSION_MAJOR(loadedEGLVer),
                 GLAD_VERSION_MINOR(loadedEGLVer));
    }
    const int loadedGLVer = gladLoaderLoadGLES2();
    GLESLoaded = loadedGLVer > 0;
#else
    const int loadedGLVer = gladLoaderLoadGL();
    GLLoaded = loadedGLVer > 0;
#endif
    if(!loadedGLVer) {
        debugLog("glad load error");
        return false;
    }
    debugLog("glad loaded GL{} {:d}.{:d}, EGL: {:s}", Env::cfg(REND::GLES32) ? " ES" : "",
             GLAD_VERSION_MAJOR(loadedGLVer), GLAD_VERSION_MINOR(loadedGLVer), !!eglDisplay ? "true" : "false");
#endif
    debugLog("GL_VERSION string: {}", reinterpret_cast<const char *>(glGetString(GL_VERSION)));

    if((Env::cfg(BUILD::DEBUG) || Env::cfg(OS::WASM)) || Mc::LaunchArgs::has_arg(Mc::LaunchArgs::MISC_GL_VERBOSE)) {
        dumpGLContextInfo();
    }

    if(Mc::LaunchArgs::has_arg(Mc::LaunchArgs::MISC_GL_DEBUG)) {
        cv::debug_opengl_v.setValue(true);
    }

#ifdef MCENGINE_FEATURE_OPENGL
    // opengl 1.x has no shaders
    return GLAD_VERSION_MAJOR(loadedGLVer) >= 2;
#else
    return true;
#endif
}

void unload() {
#ifndef MCENGINE_PLATFORM_WASM
#ifdef MCENGINE_FEATURE_GLES32
    if(EGLLoaded) {
        gladLoaderUnloadEGL();
        EGLLoaded = false;
    }
    if(GLESLoaded) {
        gladLoaderUnloadGLES2();
        GLESLoaded = false;
    }
#else
    if(GLLoaded) {
        gladLoaderUnloadGL();
        GLLoaded = false;
    }
#endif
#endif
}
}  // namespace

OpenGLInterface::OpenGLInterface(SDL_Window *window)
    : window(window),
      vResolution(engine->getScreenSize())  // initial viewport size = window size
{}

OpenGLInterface::~OpenGLInterface() {
    for(auto &shader : this->defaultShaders) shader.reset();
    if(this->streamBuffer != 0) glDeleteBuffers(1, &this->streamBuffer);
    if(this->transparentTexture != 0) glDeleteTextures(1, &this->transparentTexture);
    for(const BlockIndexBuffer &indices : this->blockIndexBuffers) glDeleteBuffers(1, &indices.buffer);
    unload();
}

bool OpenGLInterface::init() {
    if(!load()) return false;

    this->syncobj = std::make_unique<OpenGLSync>();

    // entirely transparent images are never uploaded, binding them samples this instead of whatever was bound before
    const Color noColor{};
    glGenTextures(1, &this->transparentTexture);
    glBindTexture(GL_TEXTURE_2D, this->transparentTexture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, &noColor);
    glBindTexture(GL_TEXTURE_2D, 0);

    // quality
    glHint(GL_FRAGMENT_SHADER_DERIVATIVE_HINT, GL_NICEST);
    glHint(GL_GENERATE_MIPMAP_HINT, GL_NICEST);

    // enable
    glEnable(GL_BLEND);

    // disable
    glDisable(GL_CULL_FACE);
    glDisable(GL_DEPTH_TEST);

    // this is only here to work around bugs on windows
#ifdef MCENGINE_FEATURE_OPENGL
    glDisable(GL_FRAMEBUFFER_SRGB);
    glDisable(GL_MULTISAMPLE);  // on by default in gl, only wanted between setAntialiasing(true/false) pairs
#endif

    // blending
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glBlendEquation(GL_FUNC_ADD);

    // culling
    glFrontFace(GL_CCW);

    // debugging (webgl has no debug output)
#ifndef MCENGINE_PLATFORM_WASM
    if(const auto glDebugFunc = glDebugMessageCallback ? glDebugMessageCallback : glDebugMessageCallbackARB) {
        glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
        glDebugFunc(glDebugCB, nullptr);
    }
#endif

    // initialize the state cache
    GLStateCache::initialize();
    GLStateCache::setViewport(0, 0, (int)this->vResolution.x, (int)this->vResolution.y);

    // create the default shaders, which draw everything that doesn't enable its own. the current color reaches them
    // as the vertex color (see setVertexInputs())
    const std::string_view vertexShader{reinterpret_cast<const char *>(GL_default_vsh), (uSz)GL_default_vsh_size};
    const std::array<std::string_view, 2> fragmentShaders{
        std::string_view{reinterpret_cast<const char *>(GL_default_untextured_fsh),
                         (uSz)GL_default_untextured_fsh_size},
        std::string_view{reinterpret_cast<const char *>(GL_default_textured_fsh), (uSz)GL_default_textured_fsh_size}};
    for(size_t textured = 0; textured < 2; textured++) {
        auto &shader = this->defaultShaders[textured];
        shader.reset(
            static_cast<OpenGLShader *>(this->createShaderFromSource(vertexShader, fragmentShaders[textured])));
        shader->load();
        if(!shader->isReady()) {
            debugLog("Failed to create the default shaders");
            return false;
        }
    }

    return true;
}

GLuint OpenGLInterface::reserveBlockIndices(std::span<const u16> pattern, u16 blockSize, u32 numBlocks) {
    auto it = Mc::ranges::find_if(this->blockIndexBuffers, [&](const BlockIndexBuffer &indices) {
        return indices.blockSize == blockSize && Mc::ranges::equal(indices.pattern, pattern);
    });
    if(it == this->blockIndexBuffers.end()) {
        GLuint buffer = 0;
        glGenBuffers(1, &buffer);
        it = this->blockIndexBuffers.insert(
            it, {.pattern{pattern.begin(), pattern.end()}, .blockSize = blockSize, .numBlocks = 0, .buffer = buffer});
    }
    if(it->numBlocks < numBlocks) {
        const u64 grown = std::bit_ceil((u64)numBlocks), size = grown * pattern.size() * sizeof(u32);
        if(size > INT32_MAX) {
            debugLog("Couldn't create the indices of {} blocks", numBlocks);
            return 0;
        }
        std::vector<u32> indices(grown * pattern.size());
        VertexArrayObject::writeBlockIndices(pattern, blockSize, (u32)grown, indices.data());
        // webgl only lets a buffer be bound to the target it was first bound to
        this->bindIndexBuffer(it->buffer);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)size, indices.data(), GL_STATIC_DRAW);
        it->numBlocks = (u32)grown;
    }
    return it->buffer;
}

void OpenGLInterface::beginScene() {
    // the window system can reset the viewport behind the cache (macOS does when the drawable changes)
    const auto &viewport{GLStateCache::getCurrentViewport()};
    glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);

    // block on frame queue (if enabled)
    if(!cv::r_gl_block_immediate.getBool()) {
        this->syncobj->begin();
    }

    this->bInScene = true;

    // in case a custom shader was left enabled
    this->bindShader(nullptr);

    this->beginSceneTransform(Camera::buildMatrixOrtho2D(0, this->vResolution.x, this->vResolution.y, 0, -1.0f, 1.0f));

    // set clear color and clear
    // glClearColor(1, 1, 1, 1);
    // glClearColor(0.9568f, 0.9686f, 0.9882f, 1);
    glClearColor(0, 0, 0, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
}

void OpenGLInterface::endScene() {
    this->endSceneTransform();
    this->processPendingScreenshot();

    this->bInScene = false;

    // log gl errors from the previous frame
    this->handleGLErrors();

    SDL_GL_SwapWindow(this->window);

    // create sync obj for the gl commands this frame (if enabled)
    this->syncobj->end();

    // blocking immediately here means we will wait until the
    // last possible moment before acting on new user input for the next frame
    if(cv::r_gl_block_immediate.getBool()) {
        this->syncobj->begin();
    }
}

void OpenGLInterface::handleGLErrors() {
    if constexpr(Env::cfg(BUILD::DEBUG)) {
        if(const auto error = glGetError(); error != 0)
            debugLog("OpenGL Error: {} on frame {}", error, engine->getFrameCount());
    }
}

void OpenGLInterface::clearDepthBuffer() { glClear(GL_DEPTH_BUFFER_BIT); }

void OpenGLInterface::drawRectf(const RectOptions &opts) {
    // thin rounded outlines look cleaner as a line loop than as the triangle strip of the base version (which dx11 and
    // sdl_gpu need for lack of line loops). thicker ones keep the strip: glLineWidth > 1 isn't reliably supported in
    // GLES
    if(opts.cornerRadius <= 0.f || opts.lineThickness > 1.f) return Graphics::drawRectf(opts);

    this->updateTransform();

    const float r = opts.cornerRadius;
    const float x2 = opts.x + opts.width, y2 = opts.y + opts.height;
    auto lineLoopVAO = VertexArrayObject::temp(DrawPrimitive::LINE_LOOP);
    {
        addArcVertices(*lineLoopVAO, opts.x + r, opts.y + r, r, PI_F, 1.5f * PI_F);
        addArcVertices(*lineLoopVAO, x2 - r, opts.y + r, r, 1.5f * PI_F, 2.f * PI_F);
        // extend the right edge 0.5px past the BR arc start to ensure the junction
        // pixel is rasterized (diamond-exit rule: line ending exactly at pixel center
        // doesn't exit the diamond, so the pixel isn't drawn without this)
        lineLoopVAO->addVertex(x2, y2 - r + 0.5f);
        addArcVertices(*lineLoopVAO, x2 - r, y2 - r, r, 0.f, 0.5f * PI_F);
        addArcVertices(*lineLoopVAO, opts.x + r, y2 - r, r, 0.5f * PI_F, PI_F);
        // close; also needed for backends without native line loop
        lineLoopVAO->addVertex(opts.x, opts.y + r);
    }
    this->drawVAO(lineLoopVAO.get());
}

void OpenGLInterface::drawVAO(VertexArrayObject *vao) {
    if(vao == nullptr) return;

    this->updateTransform();

    // if baked, then we can directly draw the buffer
    if(vao->isReady()) {
        const auto buffers = static_cast<OpenGLVertexArrayObject *>(vao)->getBuffers();
        this->setVertexInputs(
            std::array<VertexSource, NUM_VERTEX_INPUTS>{
                {{.buffer = buffers[POSITION]}, {.buffer = buffers[COLOR]}, {.buffer = buffers[TEXCOORD]}}},
            buffers[TEXCOORD] != 0);
        vao->draw();
        return;
    }

    const std::span<const vec3> vertices = vao->getVertices();
    const std::span<const vec2> texcoords = vao->getTexcoords();
    const std::span<const Color> colors = vao->getColors();
    const DrawPrimitive primitive = vao->getPrimitive();

    // fewer texcoords or colors than vertices is a programmer error, only draw the vertices they cover
    size_t count = vertices.size();
    if(!texcoords.empty()) count = Mc::min(count, texcoords.size());
    if(!colors.empty()) count = Mc::min(count, colors.size());
    if(count < 2) return;

    // draw from client memory like the fixed-function path did, which costs less than uploading it to a buffer first.
    // es 3.0 still allows that with the default vertex array object, webgl only draws from buffers
    std::array<VertexSource, NUM_VERTEX_INPUTS> sources{};
    if constexpr(Env::cfg(OS::WASM)) {
        // inputs the vao has no data for get what drawing without them reads: the current color, zero texcoords
        this->streamVertices.resize(count);
        const Color color = m_data->color;
        for(size_t i = 0; i < count; i++) {
            this->streamVertices[i] = {.pos = vertices[i],
                                       .col = colors.empty() ? color : colors[i],
                                       .tex = texcoords.empty() ? vec2{} : texcoords[i]};
        }

        if(this->streamBuffer == 0) glGenBuffers(1, &this->streamBuffer);
        glBindBuffer(GL_ARRAY_BUFFER, this->streamBuffer);
        const size_t size = count * sizeof(StreamVertex);
        if(size > this->streamCapacity) {
            this->streamCapacity = std::bit_ceil(size);
            glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)this->streamCapacity, nullptr, GL_STREAM_DRAW);
        }
        glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)size, this->streamVertices.data());

        constexpr auto stride = (GLsizei)sizeof(StreamVertex);
        sources = {{{this->streamBuffer, (const void *)offsetof(StreamVertex, pos), stride},
                    {this->streamBuffer, (const void *)offsetof(StreamVertex, col), stride},
                    {this->streamBuffer, (const void *)offsetof(StreamVertex, tex), stride}}};
    } else {
        sources[POSITION].data = vertices.data();
        if(!colors.empty()) sources[COLOR].data = colors.data();
        if(!texcoords.empty()) sources[TEXCOORD].data = texcoords.data();
    }
    this->setVertexInputs(sources, !texcoords.empty());

    // quads go through the shared indices of their triangles: es has no quads, and desktop gl leaves the split to the
    // driver
    if(primitive == DrawPrimitive::QUADS) {
        const auto numQuads = (u32)(count / 4);
        const GLuint indices =
            numQuads > 0 ? this->reserveBlockIndices(VertexArrayObject::QUAD_TRIANGLES, 4, numQuads) : 0;
        if(indices == 0) return;
        this->bindIndexBuffer(indices);
        // with the vertex range, so that the driver needn't read the indices to know what to copy from client memory
        glDrawRangeElements(GL_TRIANGLES, 0, numQuads * 4 - 1, (GLsizei)(numQuads * 6), GL_UNSIGNED_INT, nullptr);
    } else {
        glDrawArrays(primitiveToGL(primitive), 0, (GLsizei)count);
    }
}

void OpenGLInterface::setVertexInputs(std::span<const VertexSource, NUM_VERTEX_INPUTS> sources, bool textured) {
    struct Format {
        GLint size;
        GLenum type;
        GLboolean normalized;
    };
    static constexpr std::array<Format, NUM_VERTEX_INPUTS> formats{
        {{3, GL_FLOAT, GL_FALSE}, {4, GL_UNSIGNED_BYTE, GL_TRUE}, {2, GL_FLOAT, GL_FALSE}}};

    for(u8 input = 0; input < NUM_VERTEX_INPUTS; input++) {
        const auto [buffer, data, stride] = sources[input];
        if(buffer == 0 && data == nullptr) {
            if(this->inputEnabled[input]) {
                glDisableVertexAttribArray(input);
                this->inputEnabled[input] = false;
            }
            continue;
        }

        // the stream buffer layout never changes. any other buffer can have been deleted and its name reused
        if(const bool streamed = buffer != 0 && buffer == this->streamBuffer;
           !streamed || !this->inputStreamed[input]) {
            const Format &format = formats[input];
            glBindBuffer(GL_ARRAY_BUFFER, buffer);
            glVertexAttribPointer(input, format.size, format.type, format.normalized, stride, data);
            this->inputStreamed[input] = streamed;
        }
        if(!this->inputEnabled[input]) {
            glEnableVertexAttribArray(input);
            this->inputEnabled[input] = true;
            // drawing from the array leaves the constant value undefined (gl 2.1)
            if(input == COLOR) this->constColor.reset();
        }
    }

    // draws without vertex colors get the current color as a constant one, which every shader reads like glColor
    if(!this->inputEnabled[COLOR] && this->constColor != m_data->color) {
        const Color color = m_data->color;
        glVertexAttrib4f(COLOR, color.Rf(), color.Gf(), color.Bf(), color.Af());
        this->constColor = color;
    }

    // uniform writes only reach the bound program, so the shader catches up on the transform here. a shader that
    // never draws with one doesn't get it uploaded (and setMVP() skips an unchanged one)
    OpenGLShader *shader = this->activeShader != nullptr ? this->activeShader : this->defaultShaders[textured].get();
    this->useProgram(shader->getProgram());
    shader->setMVP(m_data->MP);
}

void OpenGLInterface::setViewport(int x, int y, int width, int height) {
    this->vResolution = vec2(width, height);
    GLStateCache::setViewport(x, y, width, height);
}

std::array<int, 4> OpenGLInterface::getViewport() const { return GLStateCache::getCurrentViewport(); }

void OpenGLInterface::setClipRect(const McRect &clipRect) {
    if(cv::r_debug_disable_cliprect.getBool()) return;
    // if (m_bIs3DScene) return; // TODO

    // rendertargets change the current viewport
    const auto &viewport{GLStateCache::getCurrentViewport()};

    // debugLog("viewport = {}, {}, {}, {}", viewport[0], viewport[1], viewport[2], viewport[3]);

    glEnable(GL_SCISSOR_TEST);
    glScissor((int)clipRect.getX() + viewport[0],
              viewport[3] - ((int)clipRect.getY() - viewport[1] - 1 + (int)clipRect.getHeight()),
              (int)clipRect.getWidth(), (int)clipRect.getHeight());

    // debugLog("scissor = {}, {}, {}, {}", (int)clipRect.getX()+viewport[0],
}

void OpenGLInterface::setClipping(bool enabled) {
    if(enabled) {
        if(m_data->clipRectStack.size() > 0) glEnable(GL_SCISSOR_TEST);
    } else
        glDisable(GL_SCISSOR_TEST);
}

vec2 OpenGLInterface::getSmoothClipMin(const McRect &clipRect) const {
    // compensate for viewport changed by rendertargets
    // flip Y for engine<->opengl coordinate origin
    const auto &viewport{GLStateCache::getCurrentViewport()};
    return {clipRect.getX() + viewport[0], viewport[3] - (clipRect.getY() - viewport[1] - 1 + clipRect.getHeight())};
}

void OpenGLInterface::pushStencil() {
    // init and clear
    glClearStencil(0);
    glClear(GL_STENCIL_BUFFER_BIT);
    glEnable(GL_STENCIL_TEST);

    // set mask
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glStencilFunc(GL_ALWAYS, 1, 1);
    glStencilOp(GL_REPLACE, GL_REPLACE, GL_REPLACE);
}

void OpenGLInterface::fillStencil(bool inside) {
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glStencilFunc(GL_NOTEQUAL, inside ? 0 : 1, 1);
    glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
}

void OpenGLInterface::popStencil() { glDisable(GL_STENCIL_TEST); }

void OpenGLInterface::setAlphaTesting([[maybe_unused]] bool enabled) {
    // es has no alpha test
#ifdef MCENGINE_FEATURE_OPENGL
    if(enabled)
        glEnable(GL_ALPHA_TEST);
    else
        glDisable(GL_ALPHA_TEST);
#endif
}

void OpenGLInterface::setAlphaTestFunc([[maybe_unused]] DrawCompareFunc alphaFunc, [[maybe_unused]] float ref) {
#ifdef MCENGINE_FEATURE_OPENGL
    glAlphaFunc(compareFuncToGL(alphaFunc), ref);
#endif
}

void OpenGLInterface::setBlending(bool enabled) {
    Graphics::setBlending(enabled);

    if(enabled)
        glEnable(GL_BLEND);
    else
        glDisable(GL_BLEND);
}

void OpenGLInterface::setBlendMode(DrawBlendMode blendMode) {
    Graphics::setBlendMode(blendMode);

    // only MAX uses a non-default blend equation, so unconditionally restore ADD for the others
    glBlendEquation(blendMode == DrawBlendMode::MAX ? GL_MAX : GL_FUNC_ADD);
    switch(blendMode) {
        case DrawBlendMode::ALPHA:
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            break;
        case DrawBlendMode::ADDITIVE:
            glBlendFunc(GL_SRC_ALPHA, GL_ONE);
            break;
        case DrawBlendMode::PREMUL_ALPHA:
            glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            break;
        case DrawBlendMode::PREMUL_COLOR:
            glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            break;
        case DrawBlendMode::MAX:
            glBlendFunc(GL_ONE, GL_ONE);
            break;
    }
}

void OpenGLInterface::setDepthBuffer(bool enabled) {
    if(enabled)
        glEnable(GL_DEPTH_TEST);
    else
        glDisable(GL_DEPTH_TEST);
}

void OpenGLInterface::setColorWriting(bool r, bool g, bool b, bool a) { glColorMask(r, g, b, a); }

void OpenGLInterface::setCulling(bool culling) {
    if(culling)
        glEnable(GL_CULL_FACE);
    else
        glDisable(GL_CULL_FACE);
}

void OpenGLInterface::setVSync(bool vsync) {
    if(!SDL_GL_SetSwapInterval(vsync ? 1 : 0)) {
        debugLog("Could not {} vsync: {}", vsync ? "enable" : "disable", SDL_GetError());
    }
}

void OpenGLInterface::setAntialiasing([[maybe_unused]] bool aa) {
    // es has no multisampling toggle
#ifdef MCENGINE_FEATURE_OPENGL
    if(aa)
        glEnable(GL_MULTISAMPLE);
    else
        glDisable(GL_MULTISAMPLE);
#endif
}

void OpenGLInterface::setWireframe([[maybe_unused]] bool enabled) {
#ifdef MCENGINE_FEATURE_OPENGL
    if(enabled)
        glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    else
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
#else
    // TODO
#endif
}

void OpenGLInterface::flush() { glFlush(); }

std::string_view OpenGLInterface::getVendor() {
    static const GLubyte *vendor = nullptr;
    if(!vendor) vendor = glGetString(GL_VENDOR);
    return reinterpret_cast<const char *>(vendor);
}

std::string_view OpenGLInterface::getModel() {
    static const GLubyte *model = nullptr;
    if(!model) model = glGetString(GL_RENDERER);
    return reinterpret_cast<const char *>(model);
}

std::string_view OpenGLInterface::getVersion() {
    static const GLubyte *version = nullptr;
    if(!version) version = glGetString(GL_VERSION);
    return reinterpret_cast<const char *>(version);
}

int OpenGLInterface::getVRAMTotal() {
    static bool unsupported = false;
    static GLint totalMem[4]{};

    if(!unsupported && totalMem[0] == 0) {
        glGetIntegerv(GPU_MEMORY_INFO_TOTAL_AVAILABLE_MEMORY_NVX, totalMem);
        if(glGetError() == GL_INVALID_ENUM) unsupported = true;
    }
    return totalMem[0];
}

int OpenGLInterface::getVRAMRemaining() {
    static bool unsupportedNVIDIA = false;
    static bool unsupportedATI = false;

    if(!unsupportedNVIDIA) {
        GLint nvidiaMemory[4]{-1, -1, -1, -1};
        glGetIntegerv(GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX, nvidiaMemory);
        if(nvidiaMemory[0] > 0) return nvidiaMemory[0];
        if(glGetError() == GL_INVALID_ENUM) unsupportedNVIDIA = true;
    }

    if(!unsupportedATI) {
        GLint atiMemory[4]{-1, -1, -1, -1};
        glGetIntegerv(TEXTURE_FREE_MEMORY_ATI, atiMemory);
        if(atiMemory[0] > 0) return atiMemory[0];
        if(glGetError() == GL_INVALID_ENUM) unsupportedATI = true;
    }

    return 0;
}

std::vector<u8> OpenGLInterface::getScreenshot(bool withAlpha) {
    std::vector<u8> result;
    i32 width = this->vResolution.x;
    i32 height = this->vResolution.y;

    // sanity check
    if(width > 65535 || height > 65535 || width < 1 || height < 1) {
        engine->showMessageError("Renderer Error", "getScreenshot() called with invalid arguments!");
        return result;
    }

    const u8 numChannels = withAlpha ? 4 : 3;
    const u32 numElements = width * height * numChannels;

    // GL_RGBA + GL_UNSIGNED_BYTE is the only read format ES guarantees for normalized color buffers (WebGL rejects
    // GL_RGB), so always read 4 channels
    FixedSizeArray<u8> tempBuffer(static_cast<size_t>(width) * height * 4);

    // prep framebuffer for reading
    GLint currentFramebuffer;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &currentFramebuffer);
    GLint previousAlignment;
    glGetIntegerv(GL_PACK_ALIGNMENT, &previousAlignment);

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glFinish();

    // read
    GLenum error = GL_NO_ERROR;
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, tempBuffer.data());

    error = glGetError();
    if(error != GL_NO_ERROR) {
        engine->showMessageError("Screenshot Error", fmt::format("glReadPixels failed with error code: {}", error));

        glPixelStorei(GL_PACK_ALIGNMENT, previousAlignment);
        glBindFramebuffer(GL_FRAMEBUFFER, currentFramebuffer);
        return result;
    }

    // restore state
    glPixelStorei(GL_PACK_ALIGNMENT, previousAlignment);
    glBindFramebuffer(GL_FRAMEBUFFER, currentFramebuffer);

    result.resize(numElements);

    // discard alpha component and flip it (Engine coordinates vs GL coordinates)
    for(i32 y = 0; y < height; ++y) {
        const i32 srcRow = height - y - 1;
        const i32 dstRow = y;

        size_t curSrc{0}, curDest{0};
        for(i32 x = 0; x < width; ++x) {
            curSrc = (srcRow * width + x) * 4;
            curDest = (dstRow * width + x) * numChannels;

            result[curDest + 0] = tempBuffer[curSrc + 0];  // R
            result[curDest + 1] = tempBuffer[curSrc + 1];  // G
            result[curDest + 2] = tempBuffer[curSrc + 2];  // B
            // set alpha channel to opaque
            // TODO: allow screenshots with actual alpha
            if(withAlpha) {
                result[curDest + 3] = 255;
            }
        }
    }

    return result;
}

void OpenGLInterface::onResolutionChange(vec2 newResolution) {
    // rebuild viewport
    this->vResolution = newResolution;
    GLStateCache::setViewport(0, 0, this->vResolution.x, this->vResolution.y);

    // special case: custom rendertarget resolution rendering, update active projection matrix immediately
    if(this->bInScene) {
        m_data->projectionTransformStack.back() =
            Camera::buildMatrixOrtho2D(0, this->vResolution.x, this->vResolution.y, 0, -1.0f, 1.0f);
        m_data->bTransformUpToDate = false;
    }
}

Image *OpenGLInterface::createImage(std::string filePath, bool mipmapped, bool keepInSystemMemory) {
    return new OpenGLImage(std::move(filePath), mipmapped, keepInSystemMemory);
}

Image *OpenGLInterface::createImage(i32 width, i32 height, bool mipmapped, bool keepInSystemMemory) {
    return new OpenGLImage(width, height, mipmapped, keepInSystemMemory);
}

RenderTarget *OpenGLInterface::createRenderTarget(int x, int y, int width, int height,
                                                  MultisampleType multiSampleType) {
    return new OpenGLRenderTarget(x, y, width, height, multiSampleType);
}

Shader *OpenGLInterface::createShaderFromSource(std::string_view vertexShader, std::string_view fragmentShader) {
    return new OpenGLShader(vertexShader, fragmentShader);
}

VertexArrayObject *OpenGLInterface::createVertexArrayObject(DrawPrimitive primitive, DrawUsageType usage,
                                                            bool keepInSystemMemory) {
    return new OpenGLVertexArrayObject(primitive, usage, keepInSystemMemory);
}

void OpenGLInterface::onTransformUpdate() {
    // only the shader that draws with the transform gets it, see setVertexInputs()
}

void OpenGLInterface::bindShader(OpenGLShader *shader) {
    this->activeShader = shader;
    // uniform writes only reach the bound program, so an enabled shader is bound right away. the default ones are
    // bound by the draws that go through them
    if(shader != nullptr) this->useProgram(shader->getProgram());
}

void OpenGLInterface::bindIndexBuffer(GLuint buffer) {
    if(buffer == this->boundIndexBuffer) return;
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffer);
    this->boundIndexBuffer = buffer;
}

void OpenGLInterface::useProgram(GLuint program) {
    if(program == this->boundProgram) return;
    glUseProgram(program);
    this->boundProgram = program;
}

#endif
