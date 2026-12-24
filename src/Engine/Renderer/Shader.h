#pragma once
// Copyright (c) 2012, PG, All rights reserved.
#include "Resource.h"
#include "Matrices_fwd.h"
#include "Color.h"
#include "types.h"

#include <vector>
#include <cstring>
#include <array>
#include <optional>
#include <string>
#include <string_view>

class Shader : public Resource {
    NOCOPY_NOMOVE(Shader)
   public:
    // name: which fragment shader it is, VK_<name>_f.glsl in assets/shaders. its vertex shader is VK_<name>_v.glsl, or
    // the default one if there is none.
    // prefix, extension: those of the files that pack_shaders.py generates for the renderer
    Shader(std::string_view name, std::string_view prefix, std::string_view extension);
    ~Shader() override;

    virtual void enable() = 0;
    virtual void disable() = 0;

    void setUniform1f(std::string_view name, float value);
    void setUniform1fv(std::string_view name, int count, const float *const values);
    void setUniform1i(std::string_view name, int value);
    void setUniform2f(std::string_view name, float x, float y);
    void setUniform2fv(std::string_view name, int count, const float *const vectors);
    void setUniform3f(std::string_view name, float x, float y, float z);
    void setUniform3fv(std::string_view name, int count, const float *const vectors);
    void setUniform4f(std::string_view name, float x, float y, float z, float w);
    void setUniform4f(std::string_view name, Color color);
    void setUniformMatrix4fv(std::string_view name, const Matrix4 &matrix);
    void setUniformMatrix4fv(std::string_view name, const float *const v);

    // to avoid redundantly setting MVP matrix
    // just a small optimization for a very common uniform
    // cache seems to have a ~21% hit rate in practice
    void setMVP(const Matrix4 &mvp);

    // goes up with every load, which clears the uniforms
    [[nodiscard]] u32 getLoadCount() const { return m_loadCount; }

    [[nodiscard]] bool usesDefaultVertexShader() const { return m_defaultVertexShader; }

    // whether a file is one of its two stages, going by the name alone
    [[nodiscard]] bool usesFile(std::string_view path) const;

    Shader *asShader() final { return this; }
    [[nodiscard]] const Shader *asShader() const final { return this; }

   protected:
    void init() override;
    void initAsync() override { this->setAsyncReady(true); }
    void destroy() override = 0;

    // creates the shader from its generated code, which is gone afterwards. returns what went wrong if it fails, for
    // init() to report; destroy() cleans up then
    virtual std::optional<std::string> compile(std::string_view vertexShader, std::string_view fragmentShader) = 0;

    enum UniformType : unsigned char {
        UNI_1F,
        UNI_1FV,
        UNI_1I,
        UNI_2F,
        UNI_2FV,
        UNI_3F,
        UNI_3FV,
        UNI_4F,
        UNI_MATRIX4FV,
    };

    virtual void writeUniform(std::string_view name, UniformType type, const void *const data,
                              unsigned int dataSize) = 0;

   private:
    // clang-format off
    static inline constexpr std::array<float, 16> initCachedMVP{
        -1.f, -1.f, -1.f, -1.f,
        -1.f, -1.f, -1.f, -1.f,
        -1.f, -1.f, -1.f, -1.f,
        -1.f, -1.f, -1.f, -1.f
    };
    // clang-format on
    std::array<float, 16> m_lastMVP{initCachedMVP};

    [[nodiscard]] std::string getFileName(std::string_view stage) const;

    // keeps count in cv::shaders_custom
    void setCustom(bool custom);

    std::string m_vertexStage;  // like VK_default_v
    std::string m_fragmentStage;
    std::string_view m_extension;
    u32 m_loadCount{0};
    bool m_defaultVertexShader;
    bool m_custom{false};  // loaded from a file that differs from what the executable embeds
};
