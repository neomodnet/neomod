//================ Copyright (c) 2012, PG, All rights reserved. =================//
//
// Purpose:		shader wrapper
//
// $NoKeywords: $shader
//===============================================================================//

#include "Shader.h"

#include "ConVar.h"
#include "File.h"
#include "Logging.h"
#include "Matrices.h"
#include "Paths.h"
#include "SString.h"

#include "binary_embed.h"
#include "fmt/format.h"

#include <optional>
#include <string>
#include <utility>

Shader::Shader(std::string_view name, std::string_view prefix, std::string_view extension)
    : Resource(SHADER),
      m_vertexStage(fmt::format("{}_{}_v", prefix, name)),
      m_fragmentStage(fmt::format("{}_{}_f", prefix, name)),
      m_extension(extension),
      m_defaultVertexShader(!ALL_BINMAP.contains(m_vertexStage + "sh")) {
    if(m_defaultVertexShader) m_vertexStage = fmt::format("{}_default_v", prefix);
    this->setName(name);
}

Shader::~Shader() { this->setCustom(false); }

void Shader::setCustom(bool custom) {
    if(custom == m_custom) return;
    m_custom = custom;
    // (a CONSTANT convar takes no writes, its value is its default)
    cv::shaders_custom.setDefaultDouble(cv::shaders_custom.getDouble() + (custom ? 1 : -1));
}

void Shader::init() {
    m_lastMVP = initCachedMVP;
    m_loadCount++;

    const auto load = [this](std::string_view vertexShader, std::string_view fragmentShader, std::string_view source) {
        debugLog("compiling shader {} ({})", this->getName(), source);
        const std::optional<std::string> error = this->compile(vertexShader, fragmentShader);
        if(error) {
            debugLog("ERROR: couldn't compile shader {} ({}): {}", this->getName(), source, *error);
            this->destroy();
        }
        this->setReady(!error);
        return !error;
    };

    const std::string_view vertexEmbedded = ALL_BINMAP.at(m_vertexStage + "sh");
    const std::string_view fragmentEmbedded = ALL_BINMAP.at(m_fragmentStage + "sh");

    const auto modified = [](const std::string &path) {
        File::Stat st;
        return File::stat_c(path, &st) == 0 ? std::pair{st.mtime, st.mtime_nsec} : std::pair{i64{0}, u32{0}};
    };
    // only once, since the next build can be installed over a running one
    static const auto executableModified = modified(Mc::Paths::exe());

    // files from before the executable are older than what it embeds
    const auto read = [&](std::string_view stage) -> std::string {
        std::string path = fmt::format("{}/{}", Mc::Paths::shaders(), this->getFileName(stage));
        if(File::existsCaseInsensitive(path) != File::FILETYPE::FILE) return {};  // (like usesFile())
        return modified(path) > executableModified ? File(path).readToString() : std::string{};
    };
    const std::string vertexFile = read(m_vertexStage);
    const std::string fragmentFile = read(m_fragmentStage);
    const std::string_view vertexShader = vertexFile.empty() ? vertexEmbedded : vertexFile;
    const std::string_view fragmentShader = fragmentFile.empty() ? fragmentEmbedded : fragmentFile;

    const bool custom = (vertexShader != vertexEmbedded || fragmentShader != fragmentEmbedded) &&
                        load(vertexShader, fragmentShader, Mc::Paths::shaders());
    if(!custom) load(vertexEmbedded, fragmentEmbedded, "embedded");
    this->setCustom(custom);
}

std::string Shader::getFileName(std::string_view stage) const { return fmt::format("{}.{}", stage, m_extension); }

bool Shader::usesFile(std::string_view path) const {
    const std::string_view name = path.substr(path.find_last_of("/\\") + 1);
    return SString::strcase_equal(name, this->getFileName(m_vertexStage)) ||
           SString::strcase_equal(name, this->getFileName(m_fragmentStage));
}

void Shader::setUniform1f(std::string_view name, float value) { writeUniform(name, UNI_1F, &value, sizeof(float)); }

void Shader::setUniform1fv(std::string_view name, int count, const float *const values) {
    writeUniform(name, UNI_1FV, values, (u32)(sizeof(float) * count));
}

void Shader::setUniform1i(std::string_view name, int value) { writeUniform(name, UNI_1I, &value, sizeof(int)); }

void Shader::setUniform2f(std::string_view name, float x, float y) {
    float v[2] = {x, y};
    writeUniform(name, UNI_2F, &v[0], sizeof(v));
}

void Shader::setUniform2fv(std::string_view name, int count, const float *const vectors) {
    writeUniform(name, UNI_2FV, vectors, (u32)(sizeof(float) * 2 * count));
}

void Shader::setUniform3f(std::string_view name, float x, float y, float z) {
    float v[3] = {x, y, z};
    writeUniform(name, UNI_3F, &v[0], sizeof(v));
}

void Shader::setUniform3fv(std::string_view name, int count, const float *const vectors) {
    writeUniform(name, UNI_3FV, vectors, (u32)(sizeof(float) * 3 * count));
}

void Shader::setUniform4f(std::string_view name, float x, float y, float z, float w) {
    float v[4] = {x, y, z, w};
    writeUniform(name, UNI_4F, &v[0], sizeof(v));
}

void Shader::setUniform4f(std::string_view name, Color color) {
    this->setUniform4f(name, color.Rf(), color.Gf(), color.Bf(), color.Af());
}

void Shader::setUniformMatrix4fv(std::string_view name, const Matrix4 &matrix) {
    setUniformMatrix4fv(name, matrix.get());
}

void Shader::setUniformMatrix4fv(std::string_view name, const float *const v) {
    writeUniform(name, UNI_MATRIX4FV, v, sizeof(float) * 16);
}

void Shader::setMVP(const Matrix4 &mvp) {
    if(std::memcmp((void *)m_lastMVP.data(), (void *)mvp.get(), sizeof(float) * 16) == 0) return;
    std::memcpy((void *)m_lastMVP.data(), (void *)mvp.get(), sizeof(float) * 16);
    using std::string_view_literals::operator""sv;
    setUniformMatrix4fv("mvp"sv, mvp);
}
