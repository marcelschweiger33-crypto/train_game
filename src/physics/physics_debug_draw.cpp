#include "physics/physics_debug_draw.h"

#include <glad/glad.h>
#include <glm/gtc/type_ptr.hpp>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <vector>

#ifdef JPH_DEBUG_RENDERER

#include <Jolt/Renderer/DebugRendererSimple.h>

namespace {

GLuint compileProgram(const char* vs, const char* fs) {
    auto compile = [](GLenum type, const char* src) -> GLuint {
        GLuint s = glCreateShader(type);
        glShaderSource(s, 1, &src, nullptr);
        glCompileShader(s);
        GLint ok = 0;
        glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[1024]; glGetShaderInfoLog(s, sizeof(log), nullptr, log);
            std::cerr << "[DebugDraw] Shader-Fehler: " << log << std::endl;
            glDeleteShader(s);
            return 0;
        }
        return s;
    };
    GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) { if (v) glDeleteShader(v); if (f) glDeleteShader(f); return 0; }
    GLuint p = glCreateProgram();
    glAttachShader(p, v); glAttachShader(p, f);
    glLinkProgram(p);
    glDeleteShader(v); glDeleteShader(f);
    GLint ok = 0; glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) { glDeleteProgram(p); return 0; }
    return p;
}

const char* kVert = R"(#version 460 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec4 aColor;
uniform mat4 uViewProj;
out vec4 vColor;
void main() {
    vColor = aColor;
    gl_Position = uViewProj * vec4(aPos, 1.0);
})";

const char* kFrag = R"(#version 460 core
in vec4 vColor;
out vec4 FragColor;
void main() { FragColor = vColor; })";

} // namespace

// Jolt ruft nur DrawLine/DrawText3D auf - DebugRendererSimple zerlegt Dreiecke/Geometrie selbst in Linien.
struct PhysicsDebugDraw::Impl : public JPH::DebugRendererSimple {
    struct LineVertex { float x, y, z; uint8_t r, g, b, a; };

    std::vector<LineVertex> lines;
    GLuint program = 0, vao = 0, vbo = 0;
    GLint  locViewProj = -1;
    glm::dvec3 camPos = glm::dvec3(0.0);   // Der Renderer arbeitet kamera-relativ -> Linien ebenfalls
    bool       useOverride = false;        // eigene Linienfarbe statt der Jolt-Farben
    JPH::Color overrideColor = JPH::Color(255, 217, 26, 255);

    void DrawLine(JPH::RVec3Arg from, JPH::RVec3Arg to, JPH::ColorArg joltColor) override {
        const JPH::Color color = useOverride ? overrideColor : JPH::Color(joltColor);
        // FIX: Weltkoordinaten in double um die Kameraposition verschieben (viewProj hat keine Translation)
        lines.push_back({ float(double(from.GetX()) - camPos.x), float(double(from.GetY()) - camPos.y),
                          float(double(from.GetZ()) - camPos.z), color.r, color.g, color.b, color.a });
        lines.push_back({ float(double(to.GetX()) - camPos.x),   float(double(to.GetY()) - camPos.y),
                          float(double(to.GetZ()) - camPos.z),   color.r, color.g, color.b, color.a });
    }
    void DrawText3D(JPH::RVec3Arg, const JPH::string_view&, JPH::ColorArg, float) override {}  // Text bewusst nicht dargestellt

    bool initGL() {
        program = compileProgram(kVert, kFrag);
        if (!program) return false;
        locViewProj = glGetUniformLocation(program, "uViewProj");
        glGenVertexArrays(1, &vao);
        glGenBuffers(1, &vbo);
        glBindVertexArray(vao);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(LineVertex), (void*)0);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(LineVertex), (void*)offsetof(LineVertex, r));
        glBindVertexArray(0);
        return true;
    }
    void freeGL() {
        if (vbo) glDeleteBuffers(1, &vbo);
        if (vao) glDeleteVertexArrays(1, &vao);
        if (program) glDeleteProgram(program);
        vbo = vao = program = 0;
    }
};

PhysicsDebugDraw::PhysicsDebugDraw() = default;
PhysicsDebugDraw::~PhysicsDebugDraw() = default;

bool PhysicsDebugDraw::init() {
    auto impl = std::make_unique<Impl>();
    if (!impl->initGL()) {
        std::cerr << "[DebugDraw] OpenGL-Initialisierung fehlgeschlagen." << std::endl;
        return false;
    }
    m_impl = std::move(impl);
    return true;
}

void PhysicsDebugDraw::shutdown() {
    if (m_impl) { m_impl->freeGL(); m_impl.reset(); }
}

void PhysicsDebugDraw::collect(JPH::PhysicsSystem& system, const glm::dvec3& cameraPos) {
    if (!m_impl) return;
    m_impl->lines.clear();
    if (!settings.enabled) return;

    m_impl->camPos = cameraPos;
    {   // Linienfarbe
        auto toByte = [](float v) { return static_cast<uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
        m_impl->useOverride = settings.customColor;
        m_impl->overrideColor = JPH::Color(toByte(settings.color[0]), toByte(settings.color[1]), toByte(settings.color[2]), 255);
    }
    m_impl->SetCameraPos(JPH::RVec3(cameraPos.x, cameraPos.y, cameraPos.z));   // fuer LOD der Formen (Weltkoordinaten)

    if (settings.bodies || settings.boundingBox || settings.comAxes || settings.velocity) {
        JPH::BodyManager::DrawSettings ds;
        ds.mDrawShape = settings.bodies;
        ds.mDrawShapeWireframe = true;
        ds.mDrawBoundingBox = settings.boundingBox;
        ds.mDrawCenterOfMassTransform = settings.comAxes;
        ds.mDrawVelocity = settings.velocity;
        system.DrawBodies(ds, m_impl.get());
    }
    if (settings.constraints) system.DrawConstraints(m_impl.get());   // inkl. Fahrzeug-Raeder/Federung
}

void PhysicsDebugDraw::render(const glm::mat4& viewProj) {
    if (!m_impl || !settings.enabled || m_impl->lines.empty()) return;

    GLint prevProgram = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &prevProgram);
    const GLboolean depthWasOn = glIsEnabled(GL_DEPTH_TEST);

    glUseProgram(m_impl->program);
    glUniformMatrix4fv(m_impl->locViewProj, 1, GL_FALSE, glm::value_ptr(viewProj));
    glBindVertexArray(m_impl->vao);
    glBindBuffer(GL_ARRAY_BUFFER, m_impl->vbo);
    glBufferData(GL_ARRAY_BUFFER, m_impl->lines.size() * sizeof(Impl::LineVertex), m_impl->lines.data(), GL_STREAM_DRAW);

    if (settings.depthTest) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
    glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(m_impl->lines.size()));

    if (depthWasOn) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
    glBindVertexArray(0);
    glUseProgram(static_cast<GLuint>(prevProgram));
}

#else  // ---------------- Jolt ohne Debug-Renderer gebaut: Stub -----------------

struct PhysicsDebugDraw::Impl {};
PhysicsDebugDraw::PhysicsDebugDraw() = default;
PhysicsDebugDraw::~PhysicsDebugDraw() = default;
bool PhysicsDebugDraw::init() {
    std::cerr << "[DebugDraw] Jolt wurde ohne JPH_DEBUG_RENDERER gebaut "
                 "(CMake: DEBUG_RENDERER_IN_DEBUG_AND_RELEASE=ON) - Debug-Renderer deaktiviert." << std::endl;
    return false;
}
void PhysicsDebugDraw::shutdown() {}
void PhysicsDebugDraw::collect(JPH::PhysicsSystem&, const glm::dvec3&) {}
void PhysicsDebugDraw::render(const glm::mat4&) {}

#endif