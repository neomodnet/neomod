// Copyright (c) 2016, PG, All rights reserved.
#include "OpenGLShader.h"

#if defined(MCENGINE_FEATURE_OPENGL) || defined(MCENGINE_FEATURE_GLES32)

#include "OpenGLHeaders.h"
#include "OpenGLInterface.h"

#include "ConVar.h"
#include "Logging.h"
#include "Matrices.h"
#include "SString.h"

#include <charconv>

namespace {
// what the driver has to say about compiling a shader or linking a program
std::string get_info_log(GLuint object, auto &&getParameter, auto &&getInfoLog) {
    GLint length = 0;
    getParameter(object, GL_INFO_LOG_LENGTH, &length);
    if(length <= 0) return {};
    std::string log(static_cast<size_t>(length), '\0');
    getInfoLog(object, length, &length, log.data());
    log.resize(static_cast<size_t>(length));
    SString::trim_inplace(log);
    return log;
}
}  // namespace

OpenGLShader::OpenGLShader(std::string_view name) : Shader(name, "GL", "glsl") {}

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

std::optional<std::string> OpenGLShader::compile(std::string_view vertexShader, std::string_view fragmentShader) {
    struct Stage {
        std::string_view name;
        GLenum type;
        std::string_view code;
        unsigned int &shader;
    };
    for(const Stage &stage : {Stage{"vertex", GL_VERTEX_SHADER, vertexShader, this->iVertexShader},
                              Stage{"fragment", GL_FRAGMENT_SHADER, fragmentShader, this->iFragmentShader}}) {
        stage.shader = glCreateShader(stage.type);
        if(stage.shader == 0) return fmt::format("{} shader: glCreateShader() failed", stage.name);

        const char *code = stage.code.data();
        const auto codeLength = static_cast<GLint>(stage.code.size());
        glShaderSource(stage.shader, 1, &code, &codeLength);
        glCompileShader(stage.shader);

        GLint compiled = GL_FALSE;
        glGetShaderiv(stage.shader, GL_COMPILE_STATUS, &compiled);
        const std::string log = get_info_log(stage.shader, glGetShaderiv, glGetShaderInfoLog);
        if(compiled == GL_FALSE) return fmt::format("{} shader: {}\n{}", stage.name, log, stage.code);
        if(!log.empty()) logIfCV(debug_shaders, "{} {} shader: {}", this->getName(), stage.name, log);
    }

    // create program
    this->iProgram = glCreateProgram();
    if(this->iProgram == 0) return "glCreateProgram() failed";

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
    const std::string log = get_info_log(this->iProgram, glGetProgramiv, glGetProgramInfoLog);
    if(linked == GL_FALSE) return fmt::format("linking: {}\n{}\n{}", log, vertexShader, fragmentShader);
    if(!log.empty()) logIfCV(debug_shaders, "{} linking: {}", this->getName(), log);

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

    return std::nullopt;
}

#endif
