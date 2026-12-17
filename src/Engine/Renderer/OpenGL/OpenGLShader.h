#pragma once
// Copyright (c) 2016, PG, All rights reserved.
#ifndef OPENGLSHADER_H
#define OPENGLSHADER_H

#include "BaseEnvironment.h"

#if defined(MCENGINE_FEATURE_OPENGL) || defined(MCENGINE_FEATURE_GLES32)

#include "Shader.h"

#include "Hashing.h"

#include <string_view>

class OpenGLShader final : public Shader {
    NOCOPY_NOMOVE(OpenGLShader)
   public:
    OpenGLShader(std::string_view vertexShader, std::string_view fragmentShader);
    ~OpenGLShader() override { destroy(); }

    void enable() override;
    void disable() override;

    [[nodiscard]] inline unsigned int getProgram() const { return this->iProgram; }

   protected:
    void init() override;
    void initAsync() override;
    void destroy() override;

    void writeUniform(std::string_view name, UniformType type, const void *const data, unsigned int dataSize) override;

   private:
    bool compile(std::string_view vertexShader, std::string_view fragmentShader);
    unsigned int createShaderFromString(std::string_view shaderSource, unsigned int shaderType);

    std::string_view sVsh;
    std::string_view sFsh;

    unsigned int iVertexShader{0};
    unsigned int iFragmentShader{0};
    unsigned int iProgram{0};

    // the shader that was active before enable() (null = the default ones), which disable() binds again
    OpenGLShader *prevShader{nullptr};

    // every active uniform, by the name the engine sets it with
    Hash::unstable_stringmap<int> uniformLocations;
};

#endif

#endif
