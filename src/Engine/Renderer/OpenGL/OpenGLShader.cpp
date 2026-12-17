// Copyright (c) 2016, PG, All rights reserved.
#include "OpenGLShader.h"

#if defined(MCENGINE_FEATURE_OPENGL) || defined(MCENGINE_FEATURE_GLES32)

#include "OpenGLHeaders.h"
#include "OpenGLInterface.h"

#include "ConVar.h"
#include "Engine.h"
#include "Logging.h"
#include "Matrices.h"

#include <charconv>

OpenGLShader::OpenGLShader(std::string_view vertexShader, std::string_view fragmentShader)
    : Shader(), sVsh(vertexShader), sFsh(fragmentShader) {}

void OpenGLShader::init() {
    this->setReady(this->compile(this->sVsh, this->sFsh));
    if(!this->isReady()) {
        debugLog("name: {:s}\nVSH:\n{:s}\nFSH:\n{:s}", this->sName, this->sVsh, this->sFsh);
    }
}

void OpenGLShader::initAsync() { this->setAsyncReady(true); }

void OpenGLShader::destroy() {
    // draws go through the default shaders again
    if(auto *gl = static_cast<OpenGLInterface *>(g); gl != nullptr && gl->getActiveShader() == this)
        gl->bindShader(nullptr);

    if(this->iProgram != 0) glDeleteProgram(this->iProgram);
    if(this->iFragmentShader != 0) glDeleteShader(this->iFragmentShader);
    if(this->iVertexShader != 0) glDeleteShader(this->iVertexShader);

    this->iProgram = 0;
    this->iFragmentShader = 0;
    this->iVertexShader = 0;

    this->prevShader = nullptr;

    this->uniformLocations.clear();
}

void OpenGLShader::enable() {
    if(unlikely(!this->isReady())) return;

    auto *gl = static_cast<OpenGLInterface *>(g);
    if(gl->getActiveShader() == this) return;  // already active

    this->prevShader = gl->getActiveShader();
    gl->bindShader(this);
}

void OpenGLShader::disable() {
    auto *gl = static_cast<OpenGLInterface *>(g);
    if(unlikely(!this->isReady()) || gl->getActiveShader() != this) return;

    gl->bindShader(this->prevShader);
}

void OpenGLShader::writeUniform(std::string_view name, UniformType type, const void *const data, u32 dataSize) {
    if(unlikely(!this->isReady())) return;

    const auto location = this->uniformLocations.find(name);
    if(location == this->uniformLocations.end()) {
        logIfCV(debug_shaders, "OpenGLShader Warning: Can't find uniform {:s}", name);
        return;
    }
    const int id = location->second;

    switch(type) {
        using enum Shader::UniformType;
        case UNI_1F:
            glUniform1f(id, *static_cast<const float *>(data));
            break;
        case UNI_1FV:
            glUniform1fv(id, static_cast<int>(dataSize / sizeof(float)), static_cast<const float *>(data));
            break;
        case UNI_1I:
            glUniform1i(id, *static_cast<const int *>(data));
            break;
        case UNI_2F:
            glUniform2f(id, static_cast<const float *>(data)[0], static_cast<const float *>(data)[1]);
            break;
        case UNI_2FV:
            glUniform2fv(id, static_cast<int>(dataSize / sizeof(float) / 2), static_cast<const float *>(data));
            break;
        case UNI_3F:
            glUniform3f(id, static_cast<const float *>(data)[0], static_cast<const float *>(data)[1],
                        static_cast<const float *>(data)[2]);
            break;
        case UNI_3FV:
            glUniform3fv(id, static_cast<int>(dataSize / sizeof(float) / 3), static_cast<const float *>(data));
            break;
        case UNI_4F:
            glUniform4f(id, static_cast<const float *>(data)[0], static_cast<const float *>(data)[1],
                        static_cast<const float *>(data)[2], static_cast<const float *>(data)[3]);
            break;
        case UNI_MATRIX4FV:
            glUniformMatrix4fv(id, 1, GL_FALSE, static_cast<const float *>(data));
            break;
        default:
            debugLog("OpenGLShader ERROR: unhandled type {} name {}", (u32)type, name);
            break;
    }
}

bool OpenGLShader::compile(std::string_view vertexShader, std::string_view fragmentShader) {
    // compile shaders
    debugLog("Compiling vertex source ...");
    this->iVertexShader = createShaderFromString(vertexShader, GL_VERTEX_SHADER);
    debugLog("Compiling fragment source ...");
    this->iFragmentShader = createShaderFromString(fragmentShader, GL_FRAGMENT_SHADER);

    const bool showDebugPopup = cv::debug_shaders.getBool() || Env::cfg(BUILD::DEBUG);
    if(this->iVertexShader == 0 || this->iFragmentShader == 0) {
        if(showDebugPopup) {
            engine->showMessageError("OpenGLShader Error", "Couldn't createShader()");
        } else {
            debugLog("Couldn't createShader()");
        }
        return false;
    }

    // create program
    this->iProgram = glCreateProgram();
    if(this->iProgram == 0) {
        if(showDebugPopup) {
            engine->showMessageError("OpenGLShader Error", "Couldn't glCreateProgram()");
        } else {
            debugLog("Couldn't glCreateProgram()");
        }
        return false;
    }

    // attach
    glAttachShader(this->iProgram, this->iVertexShader);
    glAttachShader(this->iProgram, this->iFragmentShader);

    // draws feed the vertex inputs at the same locations, whichever shader is bound
    glBindAttribLocation(this->iProgram, OpenGLInterface::POSITION, "inPos");
    glBindAttribLocation(this->iProgram, OpenGLInterface::COLOR, "inCol");
    glBindAttribLocation(this->iProgram, OpenGLInterface::TEXCOORD, "inTex");

    // link
    glLinkProgram(this->iProgram);

    GLint linked = GL_FALSE;
    glGetProgramiv(this->iProgram, GL_LINK_STATUS, &linked);
    if(linked == GL_FALSE) {
        if(showDebugPopup) {
            engine->showMessageError("OpenGLShader Error", "Couldn't glLinkProgram()");
        } else {
            debugLog("Couldn't glLinkProgram()");
        }
        return false;
    }

    // the canonical uniform blocks are plain structs in these dialects, so their members are named like "fu.col";
    // store them under the member name so lookups match the engine's setUniform("col") names
    GLint numUniforms = 0, maxNameLength = 0;
    glGetProgramiv(this->iProgram, GL_ACTIVE_UNIFORMS, &numUniforms);
    glGetProgramiv(this->iProgram, GL_ACTIVE_UNIFORM_MAX_LENGTH, &maxNameLength);
    std::string uniformName(maxNameLength, '\0');
    GLint prevProgram = -1;
    for(GLint i = 0; i < numUniforms; i++) {
        GLsizei nameLength = 0;
        GLint size = 0;
        GLenum type = 0;
        glGetActiveUniform(this->iProgram, i, maxNameLength, &nameLength, &size, &type, uniformName.data());

        const int id = glGetUniformLocation(this->iProgram, uniformName.c_str());
        if(id == -1) continue;

        std::string_view memberName{uniformName.data(), static_cast<size_t>(nameLength)};
        if(const size_t dot = memberName.find('.'); dot != std::string_view::npos) memberName.remove_prefix(dot + 1);
        if(memberName.ends_with("[0]"sv)) memberName.remove_suffix(3);
        this->uniformLocations.emplace(memberName, id);

        // these dialects drop the sampler bindings, so the canonical texN gets unit N here (samplers start on unit 0).
        // the default shader compiles before any shader is bound, so ask gl which program to restore
        int unit = 0;
        if(type == GL_SAMPLER_2D && memberName.starts_with("tex"sv) &&
           std::from_chars(memberName.data() + 3, memberName.data() + memberName.size(), unit).ec == std::errc{} &&
           unit != 0) {
            if(prevProgram == -1) {
                glGetIntegerv(GL_CURRENT_PROGRAM, &prevProgram);
                glUseProgram(this->iProgram);
            }
            glUniform1i(id, unit);
        }
    }
    if(prevProgram != -1) glUseProgram(static_cast<GLuint>(prevProgram));

    return true;
}

unsigned int OpenGLShader::createShaderFromString(std::string_view shaderSource, unsigned int shaderType) {
    const GLuint shader = glCreateShader(shaderType);

    if(shader == 0) {
        engine->showMessageError("OpenGLShader Error", "Couldn't glCreateShader()");
        return 0;
    }

    // compile shader
    const char *shaderSourceChar = shaderSource.data();
    const auto shaderSourceLength = static_cast<GLint>(shaderSource.size());
    glShaderSource(shader, 1, &shaderSourceChar, &shaderSourceLength);
    glCompileShader(shader);

    GLint compiled = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if(compiled == GL_FALSE) {
        debugLog("------------------OpenGLShader Compile Error------------------");

        GLint logLength = 0;
        glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &logLength);
        if(logLength > 0) {
            std::string errorLog(static_cast<size_t>(logLength), '\0');
            glGetShaderInfoLog(shader, logLength, &logLength, errorLog.data());
            logRaw(errorLog);
        }

        debugLog("--------------------------------------------------------------");

        engine->showMessageError("OpenGLShader Error", "Couldn't glShaderSource() or glCompileShader()");
        glDeleteShader(shader);
        return 0;
    }

    return shader;
}

#endif
