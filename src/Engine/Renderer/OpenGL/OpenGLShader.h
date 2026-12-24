#pragma once
// Copyright (c) 2016, PG, All rights reserved.
#ifndef OPENGLSHADER_H
#define OPENGLSHADER_H

#include "BaseEnvironment.h"

#if defined(MCENGINE_FEATURE_OPENGL) || defined(MCENGINE_FEATURE_GLES32)

#include "Shader.h"

#include "Hashing.h"

#include <optional>
#include <string>
#include <string_view>

class OpenGLShader final : public Shader {
    NOCOPY_NOMOVE(OpenGLShader)
   public:
    OpenGLShader(std::string_view name);
    ~OpenGLShader() override { destroy(); }

    void enable() override;
    void disable() override;

    [[nodiscard]] inline unsigned int getProgram() const { return this->iProgram; }

   protected:
    std::optional<std::string> compile(std::string_view vertexShader, std::string_view fragmentShader) override;
    void destroy() override;

    void writeUniform(std::string_view name, UniformType type, const void *const data, unsigned int dataSize) override;

   private:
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
