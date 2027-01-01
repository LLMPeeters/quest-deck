#include "depth_probe.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace {

constexpr int kProbeSize = 5; // the distance is the middle value of this many texels squared

// One triangle that covers the whole target; uv runs from the bottom left.
const char *kVertex = R"(#version 320 es
out vec2 uv;
void main() {
    uv = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
}
)";

// Depth texture value to metres along the camera axis. An infinite far plane is sent as 0.
const char *kDepthCommon = R"(
uniform sampler2DArray depthMap;
uniform vec2 nearFar;
float metresAt(vec2 at) {
    float ndc = texture(depthMap, vec3(at, 0.0)).r * 2.0 - 1.0;
    float n = nearFar.x, f = nearFar.y;
    return f > 0.0 ? 2.0 * f * n / (f + n - ndc * (f - n)) : 2.0 * n / max(1.0 - ndc, 1e-6);
}
)";

const char *kProbe = R"(
uniform vec2 at;
out vec4 color;
void main() {
    color = vec4(metresAt(at + floor(gl_FragCoord.xy) / vec2(textureSize(depthMap, 0).xy)), 0.0, 0.0, 1.0);
}
)";

GLuint compile(GLenum type, const std::string &source) {
    GLuint shader = glCreateShader(type);
    const char *text = source.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint good = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &good);
    if (!good) {
        char log[1024] = "";
        glGetShaderInfoLog(shader, sizeof log, nullptr, log);
        LOGE("shader: %s", log);
    }
    return shader;
}

GLuint link(const std::string &fragmentBody) {
    GLuint vertex = compile(GL_VERTEX_SHADER, kVertex);
    GLuint fragment = compile(GL_FRAGMENT_SHADER, "#version 320 es\nprecision highp float;\n"
                                                  "precision highp sampler2D;\nprecision highp sampler2DArray;\n" +
                                                      fragmentBody);
    GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, fragment);
    glLinkProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(fragment);
    GLint good = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &good);
    if (good) return program;
    char log[1024] = "";
    glGetProgramInfoLog(program, sizeof log, nullptr, log);
    LOGE("program: %s", log);
    glDeleteProgram(program);
    return 0;
}

// A float image that can be drawn into and read back.
bool makeTarget(int width, int height, GLuint &texture, GLuint &framebuffer) {
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA32F, width, height);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    const bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (!complete) LOGE("depth probe: framebuffer is incomplete");
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return complete;
}

} // namespace

bool DepthProbe::create() {
    program_ = link(std::string(kDepthCommon) + kProbe);
    if (!program_) return false;
    glGenVertexArrays(1, &vertexArray_);
    // The runtime owns the depth texture, so a sampler sets how it is read instead of the texture itself.
    glGenSamplers(1, &sampler_);
    glSamplerParameteri(sampler_, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glSamplerParameteri(sampler_, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glSamplerParameteri(sampler_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(sampler_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(sampler_, GL_TEXTURE_COMPARE_MODE, GL_NONE);
    return makeTarget(kProbeSize, kProbeSize, patch_, patchFramebuffer_);
}

// Copies the map into the bound framebuffer, its first pixel at `at`.
void DepthProbe::draw(const DepthFrame &frame, XrVector2f at, int width, int height) {
    glViewport(0, 0, width, height);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D_ARRAY, frame.texture);
    glBindSampler(0, sampler_);
    glBindVertexArray(vertexArray_);
    glUseProgram(program_);
    glUniform1i(glGetUniformLocation(program_, "depthMap"), 0);
    glUniform2f(glGetUniformLocation(program_, "nearFar"), frame.nearZ,
                std::isfinite(frame.farZ) ? frame.farZ : 0.0f);
    glUniform2f(glGetUniformLocation(program_, "at"), at.x, at.y);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindSampler(0, 0);
    glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
}

float DepthProbe::read(const DepthFrame &frame, XrVector2f at) {
    constexpr int kCount = kProbeSize * kProbeSize;
    float pixels[kCount][4] = {}, values[kCount];
    glBindFramebuffer(GL_FRAMEBUFFER, patchFramebuffer_);
    const float half = kProbeSize / 2;
    draw(frame, {at.x - half / frame.width, at.y - half / frame.height}, kProbeSize, kProbeSize);
    glReadPixels(0, 0, kProbeSize, kProbeSize, GL_RGBA, GL_FLOAT, pixels);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    for (int i = 0; i < kCount; i++) values[i] = pixels[i][0];
    float *middle = values + kCount / 2;
    std::nth_element(values, middle, std::end(values));
    return *middle < 100.0f ? *middle : 0.0f;
}

std::vector<float> DepthProbe::readAll(const DepthFrame &frame) {
    if (!whole_ && !makeTarget(frame.width, frame.height, whole_, wholeFramebuffer_)) return {};
    const size_t count = static_cast<size_t>(frame.width) * frame.height;
    std::vector<float> rgba(count * 4), out(count);
    glBindFramebuffer(GL_FRAMEBUFFER, wholeFramebuffer_);
    draw(frame, {0.5f / frame.width, 0.5f / frame.height}, frame.width, frame.height);
    glReadPixels(0, 0, frame.width, frame.height, GL_RGBA, GL_FLOAT, rgba.data());
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    for (size_t i = 0; i < count; i++) out[i] = rgba[i * 4];
    return out;
}
