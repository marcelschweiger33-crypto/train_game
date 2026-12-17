#include "renderer.h"
#include <glad/glad.h>
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtc/packing.hpp>
#include <glm/gtc/quaternion.hpp>
#include <iostream>
#include <fstream>
#include <iterator>
#include <unordered_map>
#include <map>
#include <algorithm>
#include <tuple>
#include <cstring>
#include <cstdlib>
#include <cstdint>
#include <cstddef>
#include <cmath>
#include <cctype>
#include <future>
#include <thread>

// cgltf.h liegt in src/ (eine Ebene ueber src/renderer/)
#define CGLTF_IMPLEMENTATION
#include "../cgltf.h"

// stb_image.h (src/stb_image.h) wird fuer PNG/JPG-Texturen benoetigt
#if __has_include("../stb_image.h")
    #define STB_IMAGE_IMPLEMENTATION
    #include "../stb_image.h"
    #define HAVE_STB_IMAGE 1
#else
    #define HAVE_STB_IMAGE 0
#endif

// Anisotroper Filter (Konstanten sind in der EXT- und der 4.6-Kernvariante identisch)
static constexpr GLenum kTexMaxAniso    = 0x84FE;
static constexpr GLenum kMaxTexMaxAniso = 0x84FF;

// Komprimierte Texturformate (eigene Konstanten, unabhaengig von der glad-Version)
static constexpr GLenum kS3tcDxt1 = 0x83F1, kS3tcDxt3 = 0x83F2, kS3tcDxt5 = 0x83F3;
static constexpr GLenum kS3tcSrgbDxt1 = 0x8C4D, kS3tcSrgbDxt3 = 0x8C4E, kS3tcSrgbDxt5 = 0x8C4F;
static constexpr GLenum kBptc = 0x8E8C, kBptcSrgb = 0x8E8D;

#ifndef NDEBUG
static void APIENTRY glDebugCallback(GLenum, GLenum type, GLuint, GLenum severity,
                                     GLsizei, const GLchar* message, const void*) {
    if (severity == GL_DEBUG_SEVERITY_NOTIFICATION) return;
    std::cerr << "[GL " << (type == GL_DEBUG_TYPE_ERROR ? "ERROR" : "DEBUG") << "] " << message << std::endl;
}
#endif

// ---------------------------------------------------------------------------
// Szenen-Shader (GLSL 460 Core). Vier Varianten aus einem Code:
//   ALPHA_TEST  = mit discard (Laub/Zaeune), sonst ohne (Early-Z bleibt aktiv)
//   INSTANCED   = Modellmatrix pro Instanz aus einem Vertex-Attribut
// Alle Positionen sind KAMERA-RELATIV (Kamera = Ursprung). Gamma 2.0 (sqrt) statt pow(1/2.2).
// ---------------------------------------------------------------------------
// Gemeinsamer Per-Frame-Block (muss zu Renderer::FrameUbo passen, std140)
static const char* kFrameBlock = R"glsl(
layout(std140, binding = 0) uniform FrameData {
    mat4 uViewProj;
    vec4 uLightDir;
    vec4 uLightColor;
    vec4 uAmbient;
    vec4 uFogColor;
    vec4 uFrameParams;   // x = Nebel-Ende, y = 1/(Ende-Start), z = Emissive-Skala, w = Anzahl Scheinwerfer
    vec4 uSpotPos[4];    // xyz = Position (kamera-relativ), w = Reichweite
    vec4 uSpotDir[4];    // xyz = Richtung, w = cos(aeusserer Winkel)
    vec4 uSpotColor[4];  // rgb = Farbe*Helligkeit, w = cos(innerer Winkel)
    vec4 uFoliage;       // y = Transluzenz, z = Normalen-Glaettung, w = Mip-Ausgleich (Alpha-Test)
};
)glsl";

static const char* kVertexBody = R"glsl(
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUV;
#ifdef INSTANCED
layout(location = 3) in mat4 aInstance;   // belegt Attribut 3..6
#endif

layout(location = 0) uniform mat4 uModel;     // Instancing: nur der Node-Transform im Modellraum
#ifndef INSTANCED
layout(location = 2) uniform mat3 uNormalMat;
#endif
layout(location = 12) uniform mat3 uUVTransform;

out vec3 vPos;
out vec3 vNormal;
out vec2 vUV;

void main() {
#ifdef INSTANCED
    mat4 M = aInstance * uModel;
    vNormal = mat3(M) * aNormal;
#else
    mat4 M = uModel;
    vNormal = uNormalMat * aNormal;
#endif
    vec4 world = M * vec4(aPos, 1.0);
    vPos = world.xyz;
    vUV = (uUVTransform * vec3(aUV, 1.0)).xy;
    gl_Position = uViewProj * world;
}
)glsl";

static const char* kFragmentBody = R"glsl(
in vec3 vPos;
in vec3 vNormal;
in vec2 vUV;

layout(location = 3)  uniform sampler2D uTex;
#ifdef ALPHA_TEST
layout(location = 10) uniform float uAlphaCutoff;
layout(location = 14) uniform float uFoliageAmt;   // 1 = doppelseitiges Laub (weiches Licht, Transluzenz), 0 = z.B. Zaun/Schild
#endif
layout(location = 11) uniform vec4 uBaseColor;
layout(location = 13) uniform vec3 uEmissive;

out vec4 FragColor;

void main() {
    vec4 albedo = texture(uTex, vUV) * uBaseColor;
#ifdef ALPHA_TEST
    // Mip-Stufen verlieren Alpha-Flaeche: Blaetter wuerden mit Entfernung duenn und verschwinden. Pro Mip-Stufe ausgleichen.
    float mipLevel = max(textureQueryLod(uTex, vUV).x, 0.0);
    if (albedo.a * (1.0 + mipLevel * uFoliage.w) < uAlphaCutoff) discard;
#endif

    vec3 N = normalize(vNormal);
    N *= gl_FrontFacing ? 1.0 : -1.0;
#ifdef ALPHA_TEST
    // Laub: Normale Richtung oben glaetten (weiche Kronen statt harter Karten)
    N = normalize(mix(N, vec3(0.0, 1.0, 0.0), clamp(uFoliage.z * uFoliageAmt, 0.0, 1.0)));
#endif

    float ndl = dot(N, uLightDir.xyz);
    float diffuse = max(ndl, 0.0);
#ifdef ALPHA_TEST
    diffuse += max(-ndl, 0.0) * uFoliage.y * uFoliageAmt;   // Licht scheint durch die Blaetter
#endif
    vec3 light = uAmbient.xyz + uLightColor.xyz * diffuse;

#ifdef SPOTS
    for (int i = 0; i < int(uFrameParams.w); ++i) {
        vec3 L = uSpotPos[i].xyz - vPos;
        float d = length(L);
        L /= max(d, 0.001);
        float att = clamp(1.0 - d / uSpotPos[i].w, 0.0, 1.0);
        att *= att;
        float cd = dot(-L, uSpotDir[i].xyz);
        float spot = clamp((cd - uSpotDir[i].w) / max(uSpotColor[i].w - uSpotDir[i].w, 0.0001), 0.0, 1.0);
        light += uSpotColor[i].rgb * (max(dot(N, L), 0.0) * att * spot);
    }
#endif

    vec3 color = albedo.rgb * (light + uEmissive * uFrameParams.z);

    float dist = length(vPos);                      // Kamera ist der Ursprung
    float fog = clamp((uFrameParams.x - dist) * uFrameParams.y, 0.0, 1.0);
    color = mix(uFogColor.xyz, color, fog);

    FragColor = vec4(sqrt(color), albedo.a);
}
)glsl";

// Himmel: Farbverlauf Horizont -> Zenit plus Sonnenscheibe, per Vollbild-Dreieck
// Raster: eine grosse Ebene bei y = 0 um die Kamera, Linien per fwidth() kantengeglaettet
static const char* kGridVertexBody = R"glsl(
layout(location = 0) uniform float uCamY;     // Kamerahoehe (die Ebene liegt kamera-relativ bei -uCamY)
layout(location = 1) uniform float uRadius;   // halbe Kantenlaenge der Ebene in m
out vec3 vPos;
out vec2 vRel;
void main() {
    vec2 c = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1)) * 2.0 - 1.0;
    vRel = c * uRadius;
    vPos = vec3(vRel.x, -uCamY, vRel.y);
    gl_Position = uViewProj * vec4(vPos, 1.0);
}
)glsl";

static const char* kGridFragmentBody = R"glsl(
in vec3 vPos;
in vec2 vRel;
layout(location = 2) uniform vec2  uCamMod;    // Kamera-XZ modulo Periode (haelt die Zahlen klein -> genau)
layout(location = 3) uniform vec2  uCamTrue;   // echte Kamera-XZ (nur fuer die Achsen)
layout(location = 4) uniform float uCell;      // kleinste Rasterweite in m
layout(location = 5) uniform float uFadeEnd;   // ab hier ist das Raster ganz ausgeblendet
out vec4 FragColor;

// coord in Zellen. Liefert 0..1 (1 = auf der Linie), zu dichte Linien blenden aus
float gridLine(vec2 coord) {
    vec2 fw = max(fwidth(coord), vec2(1e-6));
    vec2 g = abs(fract(coord - 0.5) - 0.5) / fw;
    float line = 1.0 - min(min(g.x, g.y), 1.0);
    float pxPerCell = 1.0 / max(fw.x, fw.y);
    return line * smoothstep(4.0, 16.0, pxPerCell);
}

void main() {
    vec2 w = vRel + uCamMod;
    float l1   = gridLine(w / uCell);
    float l10  = gridLine(w / (uCell * 10.0));
    float l100 = gridLine(w / (uCell * 100.0));
    float a = max(l1 * 0.20, max(l10 * 0.38, l100 * 0.65));
    vec3 col = vec3(0.62);

    vec2 aw  = vRel + uCamTrue;
    vec2 afw = max(fwidth(aw), vec2(1e-6));
    float axX = 1.0 - min(abs(aw.y) / (afw.y * 1.5), 1.0);   // Linie z = 0 (verlaeuft entlang X)
    float axZ = 1.0 - min(abs(aw.x) / (afw.x * 1.5), 1.0);   // Linie x = 0 (verlaeuft entlang Z)
    col = mix(col, vec3(0.90, 0.20, 0.20), axX);
    col = mix(col, vec3(0.25, 0.45, 1.00), axZ);
    a = max(a, max(axX, axZ) * 0.9);

    a *= 1.0 - smoothstep(uFadeEnd * 0.5, uFadeEnd, length(vPos));
    if (a < 0.004) discard;

    // minimal naeher an die Kamera ruecken, damit das Raster nicht mit Gelaende bei Hoehe 0 flackert (Reverse-Z)
    gl_FragDepth = min(gl_FragCoord.z * 1.0005, 1.0);
    FragColor = vec4(sqrt(col), a);
}
)glsl";

static const char* kSkyVertex = R"glsl(#version 460 core
out vec2 vNDC;
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    vNDC = p * 2.0 - 1.0;
    gl_Position = vec4(vNDC, 0.0, 1.0);
}
)glsl";

static const char* kSkyFragment = R"glsl(#version 460 core
in vec2 vNDC;
layout(location = 0) uniform mat3 uInvViewRot;   // Kamera -> Welt
layout(location = 1) uniform vec2 uTanHalf;      // (tan(fov/2)*aspect, tan(fov/2))
layout(location = 2) uniform vec3 uHorizon;
layout(location = 3) uniform vec3 uZenith;
layout(location = 4) uniform vec3 uSunDir;
layout(location = 5) uniform vec3 uSunColor;
out vec4 FragColor;
void main() {
    vec3 dir = normalize(uInvViewRot * vec3(vNDC * uTanHalf, -1.0));
    float h = clamp(dir.y, 0.0, 1.0);
    vec3 sky = mix(uHorizon, uZenith, sqrt(h));
    float s = max(dot(dir, uSunDir), 0.0);
    float s2 = s * s, s4 = s2 * s2, s8 = s4 * s4;
    sky += uSunColor * (smoothstep(0.9993, 0.9998, s) * 6.0 + (s8 * s8 * s8) * 0.25);   // s^24 ohne pow()
    FragColor = vec4(sqrt(sky), 1.0);
}
)glsl";

uint32_t Renderer::compileShader(const char* vertexSource, const char* fragmentSource) {
    int success = 0;
    char infoLog[1024];
    bool ok = true;

    uint32_t vs = glCreateShader(GL_VERTEX_SHADER);
    glShaderSource(vs, 1, &vertexSource, nullptr);
    glCompileShader(vs);
    glGetShaderiv(vs, GL_COMPILE_STATUS, &success);
    if (!success) {
        glGetShaderInfoLog(vs, sizeof(infoLog), nullptr, infoLog);
        std::cerr << "Vertex-Shader Fehler:\n" << infoLog << std::endl;
        ok = false;
    }

    uint32_t fs = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(fs, 1, &fragmentSource, nullptr);
    glCompileShader(fs);
    glGetShaderiv(fs, GL_COMPILE_STATUS, &success);
    if (!success) {
        glGetShaderInfoLog(fs, sizeof(infoLog), nullptr, infoLog);
        std::cerr << "Fragment-Shader Fehler:\n" << infoLog << std::endl;
        ok = false;
    }

    uint32_t program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &success);
    if (!success) {
        glGetProgramInfoLog(program, sizeof(infoLog), nullptr, infoLog);
        std::cerr << "Shader-Link Fehler:\n" << infoLog << std::endl;
        ok = false;
    }

    glDeleteShader(vs);
    glDeleteShader(fs);
    if (!ok) { glDeleteProgram(program); return 0; }
    return program;
}

void Renderer::configureGLAttributes(int msaaSamples) {
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 6);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#ifndef NDEBUG
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_DEBUG_FLAG);
#endif
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 0);   // Szene ist offscreen, das Fenster braucht keine Tiefe
    if (msaaSamples > 1) {
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 1);
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, msaaSamples);
    } else {
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 0);
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, 0);
    }
}

void Renderer::setQualityPreset(QualityPreset preset) {
    m_preset = preset;
    switch (preset) {
        case QualityPreset::Low:
            settings.renderScale = 0.75f; settings.anisotropy = 1.0f; settings.maxTextureSize = 1024;
            settings.minObjectPixels = 3.0f; settings.lodDistance = 150.0f;
            settings.foliageThinStart = 200.0f; settings.foliageThinEnd = 500.0f; settings.foliageThinKeep = 0.35f; break;
        case QualityPreset::Medium:
            settings.renderScale = 1.0f;  settings.anisotropy = 4.0f; settings.maxTextureSize = 2048;
            settings.minObjectPixels = 2.0f; settings.lodDistance = 250.0f;
            settings.foliageThinStart = 300.0f; settings.foliageThinEnd = 700.0f; settings.foliageThinKeep = 0.5f; break;
        case QualityPreset::High:
            settings.renderScale = 1.0f;  settings.anisotropy = 8.0f; settings.maxTextureSize = 0;
            settings.minObjectPixels = 1.0f; settings.lodDistance = 500.0f;
            settings.foliageThinStart = 0.0f; break;
    }
}

// Sonne, Himmel, Nebel und Licht passend zur Uhrzeit
void Renderer::setTimeOfDay(float hours) {
    hours = std::fmod(hours, 24.0f);
    if (hours < 0.0f) hours += 24.0f;

    const float ang  = (hours - 6.0f) / 12.0f * 3.14159265f;   // 6 Uhr Aufgang (Ost), 12 Mittag, 18 Untergang (West)
    const float elev = std::sin(ang);
    env.sunDir = glm::normalize(glm::vec3(std::cos(ang) * 0.9f, std::max(elev, 0.12f), 0.35f));

    const float day  = glm::smoothstep(-0.08f, 0.22f, elev);                    // 0 Nacht .. 1 Tag
    const float dusk = glm::clamp(1.0f - std::abs(elev) / 0.3f, 0.0f, 1.0f);    // 1 = Sonne am Horizont

    glm::vec3 horizon = glm::mix(glm::vec3(0.025f, 0.035f, 0.07f), glm::vec3(0.32f, 0.52f, 0.79f), day);
    glm::vec3 zenith  = glm::mix(glm::vec3(0.004f, 0.008f, 0.025f), glm::vec3(0.12f, 0.30f, 0.66f), day);
    glm::vec3 sun     = glm::mix(glm::vec3(0.03f, 0.035f, 0.06f),  glm::vec3(0.65f, 0.62f, 0.55f), day);
    glm::vec3 amb     = glm::mix(glm::vec3(0.035f, 0.045f, 0.08f), glm::vec3(0.35f, 0.38f, 0.45f), day);

    const float warm = dusk * 0.55f;   // Morgen-/Abendrot
    horizon = glm::mix(horizon, glm::vec3(0.85f, 0.42f, 0.18f) * (0.25f + 0.75f * day), warm);
    sun     = glm::mix(sun, sun * glm::vec3(1.25f, 0.75f, 0.5f), warm);

    env.sunColor   = sun;
    env.ambient    = amb;
    env.fogColor   = horizon;
    env.skyZenith  = zenith;
    env.nightFactor = 1.0f - day;
}

bool Renderer::init(SDL_Window* window) {
    m_window = window;

    m_glContext = SDL_GL_CreateContext(m_window);
    if (!m_glContext) {
        std::cerr << "OpenGL-Kontext konnte nicht erstellt werden: " << SDL_GetError() << std::endl;
        return false;
    }

    if (!gladLoadGLLoader((GLADloadproc)SDL_GL_GetProcAddress)) {
        std::cerr << "GLAD konnte nicht initialisiert werden!" << std::endl;
        return false;
    }
    const int glVersion = GLVersion.major * 10 + GLVersion.minor;
    if (glVersion < 46) {
        std::cerr << "OpenGL 4.6 oder neuer wird benoetigt (gefunden: "
                  << GLVersion.major << "." << GLVersion.minor << ")" << std::endl;
        return false;
    }
    std::cout << "GPU:    " << glGetString(GL_RENDERER) << "\nOpenGL: " << glGetString(GL_VERSION) << std::endl;
    if (const GLubyte* gpu = glGetString(GL_RENDERER)) m_gpuName = reinterpret_cast<const char*>(gpu);

#ifndef NDEBUG
    glEnable(GL_DEBUG_OUTPUT);
    glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
    glDebugMessageCallback(glDebugCallback, nullptr);
#endif

    glGetFloatv(kMaxTexMaxAniso, &m_hwMaxAniso);
    if (m_hwMaxAniso < 1.0f) m_hwMaxAniso = 1.0f;

    m_hasS3tc = SDL_GL_ExtensionSupported("GL_EXT_texture_compression_s3tc");
    m_hasS3tcSrgb = SDL_GL_ExtensionSupported("GL_EXT_texture_sRGB") ||
                    SDL_GL_ExtensionSupported("GL_EXT_texture_compression_s3tc_srgb");

    SDL_GL_SetSwapInterval(settings.vsync ? 1 : 0);
    m_appliedVSync = settings.vsync ? 1 : 0;

    // Acht Szenen-Shader (Alpha-Test x Instancing x Scheinwerfer). Ohne Scheinwerfer laeuft die schlanke Variante.
    for (int i = 0; i < 8; ++i) {
        std::string defs = "#version 460 core\n";
        if (i & 1) defs += "#define ALPHA_TEST 1\n";
        if (i & 2) defs += "#define INSTANCED 1\n";
        if (i & 4) defs += "#define SPOTS 1\n";
        const std::string vs = defs + kFrameBlock + kVertexBody;
        const std::string fs = defs + kFrameBlock + kFragmentBody;
        m_prog[i] = compileShader(vs.c_str(), fs.c_str());
        if (m_prog[i] == 0) return false;
    }
    m_progSky = compileShader(kSkyVertex, kSkyFragment);
    if (m_progSky == 0) return false;
    {   // Raster ist optional: schlaegt es fehl, wird es einfach nicht gezeichnet
        const std::string gvs = std::string("#version 460 core\n") + kFrameBlock + kGridVertexBody;
        const std::string gfs = std::string("#version 460 core\n") + kFrameBlock + kGridFragmentBody;
        m_progGrid = compileShader(gvs.c_str(), gfs.c_str());
    }

    // Sampler-Einheit ist konstant -> einmal setzen statt jeden Frame
    for (uint32_t p : m_prog) glProgramUniform1i(p, 3, 0);

    // Per-Frame-UBO (Binding 0)
    glCreateBuffers(1, &m_frameUbo);
    glNamedBufferStorage(m_frameUbo, sizeof(FrameUbo), nullptr, GL_DYNAMIC_STORAGE_BIT);
    glBindBufferBase(GL_UNIFORM_BUFFER, 0, m_frameUbo);

    glCreateVertexArrays(1, &m_emptyVao);
    createInstRing(kInstPerFrameInit);
    glCreateBuffers(1, &m_instOverflowBuf);
    glCreateQueries(GL_TIME_ELAPSED, kQueryRing * 3, &m_queries[0][0]);
    m_perfFreq = SDL_GetPerformanceFrequency();

    // Weisse 1x1-Textur und Schachbrett
    const unsigned char white[4] = {255, 255, 255, 255};
    m_whiteTexture = uploadTexture(white, 1, 1, false);

    std::vector<unsigned char> checker(64 * 64 * 4);
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            bool c = ((x / 8) + (y / 8)) % 2 == 0;
            unsigned char* p = &checker[(y * 64 + x) * 4];
            p[0] = c ? 255 : 60; p[1] = c ? 0 : 60; p[2] = c ? 255 : 60; p[3] = 255;
        }
    }
    m_missingTexture = uploadTexture(checker.data(), 64, 64, false);

    std::cout << "Renderer bereit." << std::endl;
    return true;
}

// ---------------------------------------------------------------------------
// Szenen-Ziel: Farbe RGBA8 + Tiefe 32-Bit-Float (Voraussetzung fuer praezises Reverse-Z)
// ---------------------------------------------------------------------------
void Renderer::destroySceneTarget() {
    if (m_fbo)      glDeleteFramebuffers(1, &m_fbo);
    if (m_fboColor) glDeleteTextures(1, &m_fboColor);
    if (m_fboDepth) glDeleteRenderbuffers(1, &m_fboDepth);
    if (m_fboResolve) glDeleteFramebuffers(1, &m_fboResolve);
    if (m_fboMsColor) glDeleteRenderbuffers(1, &m_fboMsColor);
    m_fbo = m_fboColor = m_fboDepth = 0;
    m_fboResolve = m_fboMsColor = 0;
    m_fboSamples = 0;
    m_fboW = m_fboH = 0;
}

int Renderer::wantedSamples() {
    if (m_maxSamples == 0) {
        GLint m = 1;
        glGetIntegerv(GL_MAX_SAMPLES, &m);
        m_maxSamples = std::max(1, static_cast<int>(m));
    }
    const int s = std::min(settings.msaaSamples, std::min(m_maxSamples, 16));
    if (s < 2) return 1;
    int p = 2;
    while (p * 2 <= s) p *= 2;
    return p;
}

bool Renderer::createSceneTarget(int w, int h, int samples) {
    destroySceneTarget();
    const bool ms = samples > 1;

    glCreateTextures(GL_TEXTURE_2D, 1, &m_fboColor);
    glTextureStorage2D(m_fboColor, 1, GL_RGBA8, w, h);
    glTextureParameteri(m_fboColor, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTextureParameteri(m_fboColor, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTextureParameteri(m_fboColor, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTextureParameteri(m_fboColor, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glCreateRenderbuffers(1, &m_fboDepth);
    glCreateFramebuffers(1, &m_fbo);
    if (ms) {
        glCreateRenderbuffers(1, &m_fboMsColor);
        glNamedRenderbufferStorageMultisample(m_fboMsColor, samples, GL_RGBA8, w, h);
        glNamedRenderbufferStorageMultisample(m_fboDepth, samples, GL_DEPTH_COMPONENT32F, w, h);
        glNamedFramebufferRenderbuffer(m_fbo, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, m_fboMsColor);
        glNamedFramebufferRenderbuffer(m_fbo, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, m_fboDepth);
        // Ziel der Aufloesung: die einfach abgetastete Textur (= fertiges Szenenbild)
        glCreateFramebuffers(1, &m_fboResolve);
        glNamedFramebufferTexture(m_fboResolve, GL_COLOR_ATTACHMENT0, m_fboColor, 0);
    } else {
        glNamedRenderbufferStorage(m_fboDepth, GL_DEPTH_COMPONENT32F, w, h);
        glNamedFramebufferTexture(m_fbo, GL_COLOR_ATTACHMENT0, m_fboColor, 0);
        glNamedFramebufferRenderbuffer(m_fbo, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, m_fboDepth);
    }

    if (glCheckNamedFramebufferStatus(m_fbo, GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE ||
        (ms && glCheckNamedFramebufferStatus(m_fboResolve, GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)) {
        std::cerr << "Render-Ziel konnte nicht erstellt werden (" << w << "x" << h << ", " << samples << "x MSAA)" << std::endl;
        destroySceneTarget();
        return false;
    }
    m_fboW = w;
    m_fboH = h;
    m_fboSamples = samples;
    return true;
}

void Renderer::useProgramIdx(int idx) {
    const uint32_t p = m_prog[idx];
    if (p != m_activeProg) {
        glUseProgram(p);
        m_activeProg = p;
        m_prevMat = nullptr;          // Uniform-Zustand ist pro Programm
    }
}

void Renderer::drawSky() {
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);

    const float tanHalf = std::tan(m_fovY * 0.5f);
    const float aspect = static_cast<float>(m_fboW) / static_cast<float>(m_fboH);
    const glm::mat3 invRot = glm::transpose(glm::mat3(m_viewRot));
    const glm::vec2 tanHalfV(tanHalf * aspect, tanHalf);

    glUseProgram(m_progSky);
    glUniformMatrix3fv(0, 1, GL_FALSE, glm::value_ptr(invRot));
    glUniform2fv(1, 1, glm::value_ptr(tanHalfV));
    glUniform3fv(2, 1, glm::value_ptr(env.fogColor));
    glUniform3fv(3, 1, glm::value_ptr(env.skyZenith));
    glUniform3fv(4, 1, glm::value_ptr(env.sunDir));
    glUniform3fv(5, 1, glm::value_ptr(env.sunColor));
    glBindVertexArray(m_emptyVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);
    glUseProgram(0);

    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
}

// Orientierungsraster bei y = 0 (siehe renderer.h)
void Renderer::drawGrid(float cellSize, float viewRadius) {
    if (!m_frameActive || m_progGrid == 0) return;
    cellSize   = std::max(cellSize, 0.01f);
    viewRadius = std::max(viewRadius, 10.0f);

    // Die Linien wiederholen sich alle 100 Zellen -> Kameraposition modulo 1000 Zellen reicht und bleibt genau
    const double period = static_cast<double>(cellSize) * 1000.0;
    auto wrapPos = [period](double v) {
        double m = std::fmod(v, period);
        if (m < 0.0) m += period;
        return static_cast<float>(m);
    };
    const glm::vec2 camMod(wrapPos(m_camPos.x), wrapPos(m_camPos.z));
    const glm::vec2 camTrue(static_cast<float>(m_camPos.x), static_cast<float>(m_camPos.z));

    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);

    glUseProgram(m_progGrid);
    glUniform1f(0, static_cast<float>(m_camPos.y));
    glUniform1f(1, viewRadius);
    glUniform2fv(2, 1, glm::value_ptr(camMod));
    glUniform2fv(3, 1, glm::value_ptr(camTrue));
    glUniform1f(4, cellSize);
    glUniform1f(5, viewRadius);
    glBindVertexArray(m_emptyVao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindVertexArray(0);
    glUseProgram(0);

    // Zustand wiederherstellen (der Zustands-Cache wird zurueckgesetzt, damit nichts veraltet ist)
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glEnable(GL_CULL_FACE);
    glPolygonMode(GL_FRONT_AND_BACK, settings.wireframe ? GL_LINE : GL_FILL);
    m_cullFaceOn = true;
    m_boundVao = 0;
    m_activeProg = 0;
    m_prevMat = nullptr;
    ++m_stats.drawCalls;
    m_stats.triangles += 2;
}

// Instanz-Ring (neu) anlegen: kInstRing Bereiche zu je perFrame Matrizen, dauerhaft gemappt, schreibend, coherent.
// Beim Vergroessern muss die GPU mit dem alten Puffer fertig sein; alle Instanz-VAOs werden auf den neuen Puffer umgebunden.
void Renderer::createInstRing(uint32_t perFrame) {
    if (m_instBuf) {
        glFinish();
        for (void*& f : m_instFence) { if (f) glDeleteSync(reinterpret_cast<GLsync>(f)); f = nullptr; }
        if (m_instMapped) glUnmapNamedBuffer(m_instBuf);
        glDeleteBuffers(1, &m_instBuf);
        m_instBuf = 0;
        m_instMapped = nullptr;
    }
    m_instPerFrame = perFrame;
    m_instHead = 0;
    glCreateBuffers(1, &m_instBuf);
    const GLsizeiptr bytes = static_cast<GLsizeiptr>(kInstRing) * perFrame * sizeof(glm::mat4);
    const GLbitfield mapFlags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
    glNamedBufferStorage(m_instBuf, bytes, nullptr, mapFlags | GL_DYNAMIC_STORAGE_BIT);
    m_instMapped = static_cast<uint8_t*>(glMapNamedBufferRange(m_instBuf, 0, bytes, mapFlags));
    if (!m_instMapped) std::cerr << "Instanz-Puffer nicht mappbar - Fallback auf glNamedBufferSubData." << std::endl;
    for (const MeshBuffer& mb : m_meshes)
        if (mb.vaoInst) glVertexArrayVertexBuffer(mb.vaoInst, 1, m_instBuf, 0, sizeof(glm::mat4));
}

void Renderer::beginFrame(const glm::dvec3& cameraPos, const glm::mat4& viewRotation,
                          float fovYRadians, float nearPlane) {
    m_stats = RenderStats();
    m_frameActive = false;
    m_spotCount = 0;

    // Bild wird neu gezeichnet: Merkmale festhalten, mit denen canReuseScene() spaeter vergleicht
    m_sceneReused = false;
    m_sceneValid = false;
    m_sceneDirty = false;
    m_sceneKey = computeSceneKey();
    m_lastCamPos = cameraPos;
    m_lastViewRot = viewRotation;
    m_lastFov = fovYRadians;
    m_lastNear = nearPlane;
    m_lastRenderTicks = SDL_GetPerformanceCounter();

    // Brauchte der letzte Frame mehr Instanzen als der Ring fasst, wird der Ring jetzt groesser (der Frame wurde ueber den
    // Ausweichpuffer trotzdem vollstaendig gezeichnet)
    if (m_instWanted > m_instPerFrame && m_instPerFrame < kInstPerFrameMax) {
        uint32_t want = m_instPerFrame;
        while (want < m_instWanted && want < kInstPerFrameMax) want *= 2;
        want = std::min(want, kInstPerFrameMax);
        std::cerr << "Instanz-Puffer waechst auf " << want << " Matrizen pro Frame." << std::endl;
        createInstRing(want);
    }
    m_instWanted = 0;

    // Instanz-Ring: naechsten Bereich nehmen und warten, bis die GPU ihn aus dem Frame vor kInstRing Frames fertig gelesen hat
    m_instRegion = (m_instRegion + 1) % kInstRing;
    m_instHead = 0;
    if (m_instFence[m_instRegion]) {
        GLsync f = reinterpret_cast<GLsync>(m_instFence[m_instRegion]);
        const GLenum waited = glClientWaitSync(f, GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000ull);
        if (waited == GL_TIMEOUT_EXPIRED || waited == GL_WAIT_FAILED) glFinish();   // lieber kurz warten als einen noch gelesenen Bereich ueberschreiben
        glDeleteSync(f);
        m_instFence[m_instRegion] = nullptr;
    }

    // --- Profiling: CPU-Zeiten und (verzoegert) GPU-Zeiten des Frames von vor kQueryRing Frames ---
    auto ema = [](float& cur, float v) { cur = (cur == 0.0f) ? v : cur + (v - cur) * 0.1f; };
    const uint64_t tBegin = SDL_GetPerformanceCounter();
    if (m_lastBeginTicks) ema(m_timings.cpuFrameMs, static_cast<float>((tBegin - m_lastBeginTicks) * 1000.0 / m_perfFreq));
    m_lastBeginTicks = tBegin;
    m_submitStartTicks = tBegin;

    m_curSlot = m_queryFrame % kQueryRing;
    ++m_queryFrame;
    if (m_queryValid[m_curSlot]) {
        GLuint avail0 = 0, avail1 = 0, avail2 = 0;
        glGetQueryObjectuiv(m_queries[m_curSlot][0], GL_QUERY_RESULT_AVAILABLE, &avail0);
        glGetQueryObjectuiv(m_queries[m_curSlot][1], GL_QUERY_RESULT_AVAILABLE, &avail1);
        glGetQueryObjectuiv(m_queries[m_curSlot][2], GL_QUERY_RESULT_AVAILABLE, &avail2);
        if (avail0 && avail1 && avail2) {
            GLuint64 t0 = 0, t1 = 0, t2 = 0;
            glGetQueryObjectui64v(m_queries[m_curSlot][0], GL_QUERY_RESULT, &t0);
            glGetQueryObjectui64v(m_queries[m_curSlot][1], GL_QUERY_RESULT, &t1);
            glGetQueryObjectui64v(m_queries[m_curSlot][2], GL_QUERY_RESULT, &t2);
            ema(m_timings.gpuSkyMs,     static_cast<float>(t0) * 1e-6f);
            ema(m_timings.gpuSceneMs,   static_cast<float>(t1) * 1e-6f);
            ema(m_timings.gpuPresentMs, static_cast<float>(t2) * 1e-6f);
        }
        m_queryValid[m_curSlot] = false;
    }

    // --- Einstellungen, die sich zur Laufzeit aendern duerfen ---
    const float wantAniso = std::clamp(settings.anisotropy, 1.0f, m_hwMaxAniso);
    if (wantAniso != m_appliedAniso) {
        m_appliedAniso = wantAniso;
        for (uint32_t t : m_textures) glTextureParameterf(t, kTexMaxAniso, wantAniso);
    }

    // --- Render-Ziel (immer offscreen, Groesse = Fenster * renderScale) ---
    SDL_GetWindowSizeInPixels(m_window, &m_winW, &m_winH);
    m_winW = std::max(m_winW, 1);
    m_winH = std::max(m_winH, 1);

    // Dynamische Aufloesung: alle 30 Frames die (geglaettete) GPU-Zeit mit dem Ziel vergleichen, in 5-%-Schritten
    if (settings.dynamicResolution) {
        const float cost = m_timings.gpuTotalMs();
        if (++m_dynCounter >= 30 && cost > 0.0f) {
            m_dynCounter = 0;
            const float target = std::max(settings.dynamicTargetMs, 2.0f);
            const float minS = std::clamp(settings.dynamicMinScale, 0.25f, 1.0f);
            float s = m_dynScale;
            if (cost > target * 1.05f)      s -= 0.05f;
            else if (cost < target * 0.75f) s += 0.05f;
            m_dynScale = std::clamp(s, minS, 1.0f);
        }
    } else {
        m_dynScale = 1.0f;
        m_dynCounter = 0;
    }
    const float scale = std::clamp(settings.renderScale * m_dynScale, 0.25f, 2.0f);
    const int rw = std::max(1, static_cast<int>(m_winW * scale));
    const int rh = std::max(1, static_cast<int>(m_winH * scale));
    int samples = wantedSamples();
    if (!m_fbo || rw != m_fboW || rh != m_fboH || samples != m_fboSamples) {
        if (!createSceneTarget(rw, rh, samples)) {
            if (samples <= 1) return;
            std::cerr << "MSAA " << samples << "x nicht moeglich - MSAA wird ausgeschaltet." << std::endl;
            settings.msaaSamples = 0;
            if (!createSceneTarget(rw, rh, 1)) return;
        }
    }
    m_sceneInFbo = true;
    m_frameActive = true;

    glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
    glViewport(0, 0, rw, rh);

    // Reverse-Z: Tiefe 1 = nah, 0 = unendlich fern; Clip-Raum 0..1
    glClipControl(GL_LOWER_LEFT, GL_ZERO_TO_ONE);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glClearDepth(0.0);
    glClear(GL_DEPTH_BUFFER_BIT);          // Farbe wird komplett vom Himmel ueberschrieben

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glFrontFace(GL_CCW);
    m_frontCW = false;
    glDisable(GL_BLEND);

    // Zustands-Cache zuruecksetzen (andere Systeme koennen dazwischen gebunden haben)
    glBindVertexArray(0);
    glUseProgram(0);
    m_boundVao = 0;
    m_boundTex = 0xFFFFFFFFu;
    m_cullFaceOn = true;
    m_activeProg = 0;
    m_prevMat = nullptr;

    // --- Kamera ---
    m_camPos = cameraPos;
    m_viewRot = viewRotation;
    updateHorizon();
    m_fovY = fovYRadians;
    const float aspect = static_cast<float>(rw) / static_cast<float>(rh);
    const float f = 1.0f / std::tan(fovYRadians * 0.5f);
    m_pxScale = static_cast<float>(rh) * 0.5f * f;

    // Projektion: Reverse-Z, unendliche Far-Plane, Clip-Raum 0..1
    glm::mat4 proj(0.0f);
    proj[0][0] = f / aspect;
    proj[1][1] = f;
    proj[2][3] = -1.0f;
    proj[3][2] = nearPlane;
    const glm::mat4 viewProj = proj * viewRotation;

    // Frustum-Ebenen (kamera-relativ); glm ist spaltenweise: vp[spalte][zeile]
    auto row = [&](int i) { return glm::vec4(viewProj[0][i], viewProj[1][i], viewProj[2][i], viewProj[3][i]); };
    const glm::vec4 r0 = row(0), r1 = row(1), r2 = row(2), r3 = row(3);
    m_frustum[0] = r3 + r0;   // links
    m_frustum[1] = r3 - r0;   // rechts
    m_frustum[2] = r3 + r1;   // unten
    m_frustum[3] = r3 - r1;   // oben
    m_frustum[4] = r3 - r2;   // near (bei Reverse-Z ist "z <= w" die Nahebene; Far ist unendlich)

    const float sunLen = glm::length(env.sunDir);
    const glm::vec3 lightDir = sunLen > 1e-6f ? env.sunDir / sunLen : glm::vec3(0.0f, 1.0f, 0.0f);
    const float fogRange = std::max(env.fogEnd - env.fogStart, 0.001f);
    const float emissiveScale = 0.12f + 0.88f * env.nightFactor;   // tagsueber kaum, nachts voll

    // Alle Per-Frame-Werte in EINEM Upload (vorher ~8 Aufrufe x 8 Shader-Varianten)
    m_viewProj         = viewProj;
    m_frame.viewProj   = viewProj;
    m_frame.lightDir   = glm::vec4(lightDir, 0.0f);
    m_frame.lightColor = glm::vec4(env.sunColor, 0.0f);
    m_frame.ambient    = glm::vec4(env.ambient, 0.0f);
    m_frame.fogColor   = glm::vec4(env.fogColor, 0.0f);
    m_frame.params     = glm::vec4(env.fogEnd, 1.0f / fogRange, emissiveScale, 0.0f);
    m_frame.foliage    = glm::vec4(0.0f, settings.foliageTranslucency, settings.foliageNormalSmooth, settings.alphaMipBoost);
    for (int i = 0; i < kMaxSpotLights; ++i)
        m_frame.spotPos[i] = m_frame.spotDir[i] = m_frame.spotColor[i] = glm::vec4(0.0f);
    glBindBufferBase(GL_UNIFORM_BUFFER, 0, m_frameUbo);   // robust gegen fremde Systeme (UI, Debug-Draw)
    glNamedBufferSubData(m_frameUbo, 0, sizeof(FrameUbo), &m_frame);

    // Himmel (eigene Zeitmessung), danach beginnt die Szenen-Messung
    const bool prof = settings.profiling;
    if (prof) { glBeginQuery(GL_TIME_ELAPSED, m_queries[m_curSlot][0]); }
    if (settings.drawSky) {
        drawSky();
    } else {
        const glm::vec3 sky = glm::sqrt(env.fogColor);
        glClearColor(sky.r, sky.g, sky.b, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    glPolygonMode(GL_FRONT_AND_BACK, settings.wireframe ? GL_LINE : GL_FILL);   // nach dem Himmel (Vollbild-Dreieck)
    if (prof) {
        glEndQuery(GL_TIME_ELAPSED);
        glBeginQuery(GL_TIME_ELAPSED, m_queries[m_curSlot][1]);
        m_sceneQueryOpen = true;
    }
}

void Renderer::setSpotLights(const std::vector<SpotLight>& lights) {
    if (!m_frameActive) return;
    const int count = std::min(static_cast<int>(lights.size()), kMaxSpotLights);
    m_spotCount = count;
    if (count == 0) return;

    glm::vec4 pos[kMaxSpotLights], dir[kMaxSpotLights], col[kMaxSpotLights];
    for (int i = 0; i < kMaxSpotLights; ++i) {
        pos[i] = dir[i] = col[i] = glm::vec4(0.0f);
        if (i >= count) continue;
        const SpotLight& s = lights[i];
        const glm::vec3 rel = glm::vec3(s.position - m_camPos);
        const float dl = glm::length(s.direction);
        const glm::vec3 d = dl > 1e-6f ? s.direction / dl : glm::vec3(0, 0, -1);
        pos[i] = glm::vec4(rel, std::max(s.range, 0.01f));
        dir[i] = glm::vec4(d, std::cos(glm::radians(s.outerAngleDeg)));
        col[i] = glm::vec4(s.color, std::cos(glm::radians(s.innerAngleDeg)));
    }
    for (int i = 0; i < kMaxSpotLights; ++i) {
        m_frame.spotPos[i] = pos[i];
        m_frame.spotDir[i] = dir[i];
        m_frame.spotColor[i] = col[i];
    }
    m_frame.params.w = static_cast<float>(count);
    glNamedBufferSubData(m_frameUbo, 0, sizeof(FrameUbo), &m_frame);
}

void Renderer::endScene() {
    if (!m_sceneInFbo) return;

    // Szenen-Messung beenden, CPU-Submit-Zeit festhalten
    if (m_sceneQueryOpen) { glEndQuery(GL_TIME_ELAPSED); m_sceneQueryOpen = false; }
    {
        const float ms = static_cast<float>((SDL_GetPerformanceCounter() - m_submitStartTicks) * 1000.0 / m_perfFreq);
        m_timings.cpuSubmitMs = (m_timings.cpuSubmitMs == 0.0f) ? ms : m_timings.cpuSubmitMs + (ms - m_timings.cpuSubmitMs) * 0.1f;
    }

    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);   // UI/Blit duerfen nie im Drahtgitter laufen

    // Fence fuer den Instanz-Ring: ab hier darf die CPU diesen Bereich erst wieder beschreiben, wenn die GPU fertig ist
    if (m_instHead > 0) {
        if (m_instFence[m_instRegion]) glDeleteSync(reinterpret_cast<GLsync>(m_instFence[m_instRegion]));
        m_instFence[m_instRegion] = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    }

    // MSAA: mehrfach abgetastetes Bild in die einfache Textur aufloesen (diese wird gezeigt und fuer das Wiederverwenden gespeichert)
    if (m_fboSamples > 1)
        glBlitNamedFramebuffer(m_fbo, m_fboResolve, 0, 0, m_fboW, m_fboH, 0, 0, m_fboW, m_fboH, GL_COLOR_BUFFER_BIT, GL_NEAREST);

    // Die Tiefe wird nach der Szene nicht mehr gebraucht (nur die Farbe wird aufs Fenster kopiert): Inhalt verwerfen spart Bandbreite.
    // Mit MSAA ist auch die mehrfach abgetastete Farbe nach dem Aufloesen unnoetig.
    {
        const GLenum discardAtt[2] = { GL_DEPTH_ATTACHMENT, GL_COLOR_ATTACHMENT0 };
        glInvalidateNamedFramebufferData(m_fbo, m_fboSamples > 1 ? 2 : 1, discardAtt);
    }

    presentToWindow(settings.profiling);
    m_sceneValid = true;   // der Szenen-Puffer enthaelt jetzt ein fertiges Bild (fuer canReuseScene)
}

// Szenen-Puffer aufs Fenster skalieren (Vollbild-Blit). profile = GPU-Zeit messen (nur wenn der Frame gezeichnet wurde)
void Renderer::presentToWindow(bool profile) {
    // Szene mit einem Vollbild-Dreieck aufs Fenster skalieren
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, m_winW, m_winH);

    // Standard-Clip-Raum und Standard-Tiefentest zurueck (UI/Overlays erwarten ihn)
    glClipControl(GL_LOWER_LEFT, GL_NEGATIVE_ONE_TO_ONE);
    glDepthFunc(GL_LESS);
    glClearDepth(1.0);

    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);

    const bool prof = profile;
    if (prof) glBeginQuery(GL_TIME_ELAPSED, m_queries[m_curSlot][2]);
    const GLenum filter = (m_fboW == m_winW && m_fboH == m_winH) ? GL_NEAREST : GL_LINEAR;
    glBlitNamedFramebuffer(sceneReadFbo(), 0, 0, 0, m_fboW, m_fboH, 0, 0, m_winW, m_winH, GL_COLOR_BUFFER_BIT, filter);
    if (prof) { glEndQuery(GL_TIME_ELAPSED); m_queryValid[m_curSlot] = true; }

    glBindVertexArray(0);
    glUseProgram(0);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_CULL_FACE);
    m_cullFaceOn = true;
    m_boundVao = 0;
    m_activeProg = 0;
    m_boundTex = 0xFFFFFFFFu;
    m_sceneInFbo = false;
    m_frameActive = false;
}

uint64_t Renderer::computeSceneKey() const {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&h](const void* p, size_t n) {
        const unsigned char* bytes = static_cast<const unsigned char*>(p);
        for (size_t i = 0; i < n; ++i) { h ^= bytes[i]; h *= 1099511628211ull; }
    };
    mix(&env, sizeof(env));
    mix(&settings.renderScale, sizeof(float));
    mix(&settings.anisotropy, sizeof(float));
    mix(&settings.msaaSamples, sizeof(int));
    mix(&settings.drawDistance, sizeof(float));
    mix(&settings.cullBeyondFog, sizeof(bool));
    mix(&settings.minObjectPixels, sizeof(float));
    mix(&settings.lodDistance, sizeof(float));
    mix(&settings.lodPreviewFar, sizeof(bool));
    mix(&m_billboardRev, sizeof(m_billboardRev));   // Billboard-Schalter im Editor geaendert
    mix(&settings.frustumCulling, sizeof(bool));
    mix(&settings.drawSky, sizeof(bool));
    mix(&settings.wireframe, sizeof(bool));
    mix(&settings.occlusionCulling, sizeof(bool));
    mix(&settings.backfaceCulling, sizeof(bool));
    mix(&settings.alphaMipBoost, sizeof(float));
    mix(&settings.foliageTranslucency, sizeof(float));
    mix(&settings.foliageNormalSmooth, sizeof(float));
    mix(&m_dynScale, sizeof(float));
    return h;
}

bool Renderer::canReuseScene(const glm::dvec3& cameraPos, const glm::mat4& viewRotation, float fovYRadians, float nearPlane) {
    if (!settings.renderOnChange || !m_sceneValid || m_sceneDirty || !m_fbo) return false;
    if (cameraPos != m_lastCamPos || viewRotation != m_lastViewRot || fovYRadians != m_lastFov || nearPlane != m_lastNear) return false;

    int w = 1, h = 1;
    SDL_GetWindowSizeInPixels(m_window, &w, &h);
    w = std::max(w, 1);
    h = std::max(h, 1);
    if (w != m_winW || h != m_winH) return false;
    const float scale = std::clamp(settings.renderScale * m_dynScale, 0.25f, 2.0f);
    if (std::max(1, static_cast<int>(w * scale)) != m_fboW || std::max(1, static_cast<int>(h * scale)) != m_fboH) return false;
    if (wantedSamples() != m_fboSamples) return false;
    if (computeSceneKey() != m_sceneKey) return false;

    if (settings.renderOnChangeRefresh > 0.0f) {   // Sicherheits-Auffrischung, falls eine Aenderung nicht gemeldet wurde
        const double age = static_cast<double>(SDL_GetPerformanceCounter() - m_lastRenderTicks) / static_cast<double>(m_perfFreq);
        if (age >= static_cast<double>(settings.renderOnChangeRefresh)) return false;
    }
    return true;
}

void Renderer::presentCachedScene() {
    if (!m_sceneValid || !m_fbo) return;
    SDL_GetWindowSizeInPixels(m_window, &m_winW, &m_winH);
    m_winW = std::max(m_winW, 1);
    m_winH = std::max(m_winH, 1);
    presentToWindow(false);
    m_sceneReused = true;
}

void Renderer::endFrame() {
    endScene();   // falls der Aufrufer es vergessen hat
    SDL_GL_SwapWindow(m_window);

    // VSync erst NACH dem Buffer-Tausch umstellen (nicht mitten im Frame)
    const int wantVSync = settings.vsync ? 1 : 0;
    if (wantVSync != m_appliedVSync) {
        if (SDL_GL_SetSwapInterval(wantVSync)) {
            m_appliedVSync = wantVSync;
        } else {
            std::cerr << "VSync konnte nicht umgestellt werden: " << SDL_GetError() << std::endl;
            settings.vsync = (m_appliedVSync == 1);
        }
    }

    // Ohne VSync nicht mit tausenden FPS rendern (Hitze, Stromverbrauch, Compositor-Probleme)
    if (m_appliedVSync == 0 && settings.maxFps > 0) {
        const uint64_t target = 1000000000ull / static_cast<uint64_t>(settings.maxFps);
        const uint64_t spinMargin = 600000;   // letzte 0,6 ms aktiv warten (Schlafen ist ungenau)
        uint64_t now = SDL_GetTicksNS();
        while (m_lastFrameNs != 0 && now - m_lastFrameNs < target) {
            const uint64_t remain = target - (now - m_lastFrameNs);
            if (remain > spinMargin) SDL_DelayNS(remain - spinMargin);
            now = SDL_GetTicksNS();
        }
    }
    m_lastFrameNs = SDL_GetTicksNS();
}

void Renderer::shutdown() {
    destroySceneTarget();
    for (MeshBuffer& m : m_meshes) {
        if (m.vao == 0) continue;
        glDeleteBuffers(1, &m.vbo);
        glDeleteBuffers(1, &m.ebo);
        glDeleteVertexArrays(1, &m.vao);
        glDeleteVertexArrays(1, &m.vaoInst);
    }
    m_meshes.clear();
    if (!m_textures.empty()) glDeleteTextures(static_cast<GLsizei>(m_textures.size()), m_textures.data());
    m_textures.clear();
    m_whiteTexture = m_missingTexture = 0;
    for (uint32_t& p : m_prog) { if (p) glDeleteProgram(p); p = 0; }
    if (m_progSky) glDeleteProgram(m_progSky);
    if (m_progGrid) glDeleteProgram(m_progGrid);
    m_progSky = m_progGrid = m_activeProg = 0;
    glDeleteQueries(kQueryRing * 3, &m_queries[0][0]);
    if (m_emptyVao) glDeleteVertexArrays(1, &m_emptyVao);
    for (void*& f : m_instFence) { if (f) glDeleteSync(reinterpret_cast<GLsync>(f)); f = nullptr; }
    if (m_instBuf && m_instMapped) glUnmapNamedBuffer(m_instBuf);
    m_instMapped = nullptr;
    if (m_instBuf)  glDeleteBuffers(1, &m_instBuf);
    if (m_instOverflowBuf) glDeleteBuffers(1, &m_instOverflowBuf);
    if (m_frameUbo) glDeleteBuffers(1, &m_frameUbo);
    m_emptyVao = m_instBuf = m_frameUbo = m_instOverflowBuf = 0;
    std::fill(&m_queries[0][0], &m_queries[0][0] + kQueryRing * 3, 0u);
    std::fill(std::begin(m_queryValid), std::end(m_queryValid), false);
    m_sceneInFbo = m_frameActive = m_sceneValid = false;
    if (m_glContext) SDL_GL_DestroyContext(m_glContext);
    m_glContext = nullptr;
}

// ---------------------------------------------------------------------------
// Mesh-Upload: gepacktes Vertexformat (24 statt 32 Byte): Normale als 2_10_10_10, UV als float
// ---------------------------------------------------------------------------
namespace {
struct PackedVertex {
    float    px, py, pz;
    uint32_t normal;      // GL_INT_2_10_10_10_REV (snorm)
    float    u, v;
};
static_assert(sizeof(PackedVertex) == 24, "PackedVertex muss 24 Byte gross sein");

// Vertices ins gepackte Format umrechnen. Leere Meshes bekommen einen Platzhalter (GL erlaubt keine Puffer mit 0 Byte);
// gezeichnet wird dann nichts, weil indexCount 0 bleibt.
void packVertices(const std::vector<Vertex>& src, std::vector<PackedVertex>& dst) {
    dst.resize(src.size());
    for (size_t i = 0; i < src.size(); ++i) {
        const Vertex& s = src[i];
        PackedVertex& d = dst[i];
        d.px = s.position.x; d.py = s.position.y; d.pz = s.position.z;
        d.normal = glm::packSnorm3x10_1x2(glm::vec4(s.normal, 0.0f));
        d.u = s.uv.x; d.v = s.uv.y;
    }
    if (dst.empty()) dst.push_back(PackedVertex{});
}

uint32_t createIndexBuffer(const std::vector<uint32_t>& indices, bool index16) {
    uint32_t ebo = 0;
    glCreateBuffers(1, &ebo);
    if (index16) {
        std::vector<uint16_t> small(indices.begin(), indices.end());
        if (small.empty()) small.push_back(0);
        glNamedBufferStorage(ebo, small.size() * sizeof(uint16_t), small.data(), 0);
    } else {
        glNamedBufferStorage(ebo, indices.size() * sizeof(uint32_t), indices.data(), 0);
    }
    return ebo;
}
}

uint32_t Renderer::uploadMesh(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices) {
    MeshBuffer b;
    b.indexCount = static_cast<uint32_t>(indices.size());
    b.index16 = vertices.size() <= 65535;

    std::vector<PackedVertex> packed;
    packVertices(vertices, packed);

    glCreateBuffers(1, &b.vbo);
    glNamedBufferStorage(b.vbo, packed.size() * sizeof(PackedVertex), packed.data(), 0);
    b.ebo = createIndexBuffer(indices, b.index16);

    // Zwei VAOs auf denselben Puffern: normal und fuer Instancing (zusaetzliche Matrix pro Instanz)
    auto setupVao = [&](uint32_t vao, bool instanced) {
        glVertexArrayVertexBuffer(vao, 0, b.vbo, 0, sizeof(PackedVertex));
        glVertexArrayElementBuffer(vao, b.ebo);

        glEnableVertexArrayAttrib(vao, 0);
        glVertexArrayAttribFormat(vao, 0, 3, GL_FLOAT, GL_FALSE, offsetof(PackedVertex, px));
        glVertexArrayAttribBinding(vao, 0, 0);

        glEnableVertexArrayAttrib(vao, 1);
        glVertexArrayAttribFormat(vao, 1, 4, GL_INT_2_10_10_10_REV, GL_TRUE, offsetof(PackedVertex, normal));
        glVertexArrayAttribBinding(vao, 1, 0);

        glEnableVertexArrayAttrib(vao, 2);
        glVertexArrayAttribFormat(vao, 2, 2, GL_FLOAT, GL_FALSE, offsetof(PackedVertex, u));
        glVertexArrayAttribBinding(vao, 2, 0);

        if (instanced) {
            for (int c = 0; c < 4; ++c) {            // mat4 = 4 Spalten auf Attribut 3..6
                glEnableVertexArrayAttrib(vao, 3 + c);
                glVertexArrayAttribFormat(vao, 3 + c, 4, GL_FLOAT, GL_FALSE, c * sizeof(glm::vec4));
                glVertexArrayAttribBinding(vao, 3 + c, 1);
            }
            glVertexArrayBindingDivisor(vao, 1, 1);
            glVertexArrayVertexBuffer(vao, 1, m_instBuf, 0, sizeof(glm::mat4));   // m_instBuf-Name bleibt stabil
        }
    };
    glCreateVertexArrays(1, &b.vao);
    glCreateVertexArrays(1, &b.vaoInst);
    setupVao(b.vao, false);
    setupVao(b.vaoInst, true);

    m_meshes.push_back(b);
    return static_cast<uint32_t>(m_meshes.size() - 1);
}

// Ersetzt die Daten eines vorhandenen Meshes (gleiche meshId, gleiche VAOs). Die Puffer sind unveraenderlich
// (glNamedBufferStorage ohne Flags) -> neue Puffer anlegen, an die VAOs haengen, alte loeschen.
// Die Attribut-Formate der VAOs bleiben gleich, nur Vertex-/Index-Puffer werden getauscht.
bool Renderer::updateMesh(uint32_t meshId, const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices) {
    if (meshId >= m_meshes.size() || m_meshes[meshId].vao == 0) return false;
    MeshBuffer& b = m_meshes[meshId];

    std::vector<PackedVertex> packed;
    packVertices(vertices, packed);

    const bool index16 = vertices.size() <= 65535;
    uint32_t newVbo = 0;
    glCreateBuffers(1, &newVbo);
    glNamedBufferStorage(newVbo, packed.size() * sizeof(PackedVertex), packed.data(), 0);
    const uint32_t newEbo = createIndexBuffer(indices, index16);

    glVertexArrayVertexBuffer(b.vao, 0, newVbo, 0, sizeof(PackedVertex));
    glVertexArrayElementBuffer(b.vao, newEbo);
    glVertexArrayVertexBuffer(b.vaoInst, 0, newVbo, 0, sizeof(PackedVertex));
    glVertexArrayElementBuffer(b.vaoInst, newEbo);

    if (b.vbo) glDeleteBuffers(1, &b.vbo);
    if (b.ebo) glDeleteBuffers(1, &b.ebo);
    b.vbo = newVbo;
    b.ebo = newEbo;
    b.indexCount = static_cast<uint32_t>(indices.size());
    b.index16 = index16;

    // Zustands-Cache zuruecksetzen, damit das VAO sicher neu gebunden wird
    m_boundVao = 0;
    return true;
}

// 2x2-Mittelwert (halbe Aufloesung) fuer maxTextureSize
static void halveRGBA(const std::vector<unsigned char>& src, int w, int h, std::vector<unsigned char>& dst) {
    const int nw = std::max(1, w / 2), nh = std::max(1, h / 2);
    dst.resize(static_cast<size_t>(nw) * nh * 4);
    for (int y = 0; y < nh; ++y) {
        const int y0 = std::min(y * 2, h - 1), y1 = std::min(y * 2 + 1, h - 1);
        for (int x = 0; x < nw; ++x) {
            const int x0 = std::min(x * 2, w - 1), x1 = std::min(x * 2 + 1, w - 1);
            for (int c = 0; c < 4; ++c) {
                int sum = src[(static_cast<size_t>(y0) * w + x0) * 4 + c] + src[(static_cast<size_t>(y0) * w + x1) * 4 + c] +
                          src[(static_cast<size_t>(y1) * w + x0) * 4 + c] + src[(static_cast<size_t>(y1) * w + x1) * 4 + c];
                dst[(static_cast<size_t>(y) * nw + x) * 4 + c] = static_cast<unsigned char>((sum + 2) / 4);
            }
        }
    }
}

// Freigestellte Texturen (Laub): Die RGB-Werte voellig transparenter Pixel sind oft schwarz/weiss. Beim Verkleinern und in den
// Mip-Stufen bluten sie in die Blattkanten (dunkle/helle Raender). Hier bekommen diese Pixel die Farbe der naechsten sichtbaren
// Pixel (bis maxDist Pixel weit); der Alphawert bleibt 0. Rueckgabe false = Textur ist nicht freigestellt (nichts geaendert).
static bool needsDilate(const unsigned char* rgba, size_t pixelCount) {
    size_t zero = 0, solid = 0;
    for (size_t i = 0; i < pixelCount; ++i) {
        const unsigned char a = rgba[i * 4 + 3];
        if (a == 0) ++zero; else if (a >= 128) ++solid;
    }
    return solid > 0 && zero >= pixelCount / 50;   // mindestens 2 % voellig transparent
}

static void dilateTransparent(std::vector<unsigned char>& px, int w, int h, int maxDist = 16) {
    const size_t n = static_cast<size_t>(w) * h;
    std::vector<unsigned char> have(n), queued(n, 0);
    for (size_t i = 0; i < n; ++i) have[i] = px[i * 4 + 3] != 0;

    auto forNeighbors = [&](size_t idx, auto&& fn) {
        const int x = static_cast<int>(idx % w), y = static_cast<int>(idx / w);
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                if (!dx && !dy) continue;
                const int nx = x + dx, ny = y + dy;
                if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
                fn(static_cast<size_t>(ny) * w + nx);
            }
        }
    };

    std::vector<size_t> frontier;
    for (size_t i = 0; i < n; ++i) {
        if (have[i]) continue;
        bool touches = false;
        forNeighbors(i, [&](size_t j) { if (have[j]) touches = true; });
        if (touches) { frontier.push_back(i); queued[i] = 1; }
    }
    std::vector<unsigned char> colors;
    for (int d = 0; d < maxDist && !frontier.empty(); ++d) {
        colors.assign(frontier.size() * 3, 0);
        for (size_t k = 0; k < frontier.size(); ++k) {   // Farbe aus den bisher gefuellten Nachbarn mitteln
            int r = 0, g = 0, b = 0, c = 0;
            forNeighbors(frontier[k], [&](size_t j) {
                if (!have[j]) return;
                r += px[j * 4]; g += px[j * 4 + 1]; b += px[j * 4 + 2]; ++c;
            });
            if (c) { colors[k * 3] = static_cast<unsigned char>(r / c); colors[k * 3 + 1] = static_cast<unsigned char>(g / c); colors[k * 3 + 2] = static_cast<unsigned char>(b / c); }
        }
        std::vector<size_t> next;
        for (size_t k = 0; k < frontier.size(); ++k) {
            const size_t i = frontier[k];
            px[i * 4] = colors[k * 3]; px[i * 4 + 1] = colors[k * 3 + 1]; px[i * 4 + 2] = colors[k * 3 + 2];
            have[i] = 1;
            forNeighbors(i, [&](size_t j) { if (!have[j] && !queued[j]) { queued[j] = 1; next.push_back(j); } });
        }
        frontier.swap(next);
    }
}

uint32_t Renderer::uploadTexture(const unsigned char* rgba, int width, int height, bool srgb,
                                 int wrapS, int wrapT, bool nearest) {
    // Freigestellte Texturen (Laub): Farbe in transparente Pixel auslaufen lassen, bevor verkleinert/gemipt wird
    std::vector<unsigned char> bufD;
    if (!nearest && needsDilate(rgba, static_cast<size_t>(width) * height)) {
        bufD.assign(rgba, rgba + static_cast<size_t>(width) * height * 4);
        dilateTransparent(bufD, width, height);
        rgba = bufD.data();
    }

    // Zu grosse Texturen auf maxTextureSize verkleinern (spart VRAM und Speicherbandbreite)
    std::vector<unsigned char> bufA, bufB;
    const unsigned char* pixels = rgba;
    const int cap = settings.maxTextureSize;
    if (cap > 0 && std::max(width, height) > cap) {
        bufA.assign(rgba, rgba + static_cast<size_t>(width) * height * 4);
        while (std::max(width, height) > cap && width > 1 && height > 1) {
            halveRGBA(bufA, width, height, bufB);
            width = std::max(1, width / 2);
            height = std::max(1, height / 2);
            bufA.swap(bufB);
        }
        pixels = bufA.data();
    }

    uint32_t id = 0;
    int levels = 1;
    for (int s = std::max(width, height); s > 1; s >>= 1) ++levels;

    glCreateTextures(GL_TEXTURE_2D, 1, &id);
    glTextureStorage2D(id, levels, srgb ? GL_SRGB8_ALPHA8 : GL_RGBA8, width, height);
    glTextureSubImage2D(id, 0, 0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glGenerateTextureMipmap(id);

    glTextureParameteri(id, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTextureParameteri(id, GL_TEXTURE_MAG_FILTER, nearest ? GL_NEAREST : GL_LINEAR);
    glTextureParameteri(id, GL_TEXTURE_WRAP_S, wrapS);
    glTextureParameteri(id, GL_TEXTURE_WRAP_T, wrapT);
    const float aniso = std::clamp(settings.anisotropy, 1.0f, m_hwMaxAniso);
    if (aniso > 1.0f) glTextureParameterf(id, kTexMaxAniso, aniso);

    m_textures.push_back(id);
    return id;
}

// ---------------------------------------------------------------------------
// DDS-Loader (BC1/BC2/BC3/BC7, Mip-Kette aus der Datei). Spart 4-8x Grafikspeicher und Bandbreite.
// Erzeugen z.B. mit: texconv -f BC1_UNORM_SRGB / compressonatorcli / nvcompress (siehe Hinweise).
// ---------------------------------------------------------------------------
uint32_t Renderer::loadTextureFile(const std::string& path, bool srgb) {
    const size_t dot = path.find_last_of('.');
    std::string ext = dot == std::string::npos ? std::string() : path.substr(dot);
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (ext == ".dds") return loadDdsTexture(path, srgb);
    if (dot != std::string::npos) {   // gleichnamige .dds bevorzugen
        const std::string dds = path.substr(0, dot) + ".dds";
        if (std::ifstream(dds, std::ios::binary).good())
            if (const uint32_t t = loadDdsTexture(dds, srgb)) return t;
    }
#if HAVE_STB_IMAGE
    int w = 0, h = 0, comp = 0;
    unsigned char* px = stbi_load(path.c_str(), &w, &h, &comp, 4);
    if (!px) {
        std::cerr << "Textur nicht lesbar: " << path << std::endl;
        return 0;
    }
    const uint32_t t = uploadTexture(px, w, h, srgb);
    stbi_image_free(px);
    return t;
#else
    std::cerr << "Textur " << path << ": stb_image.h fehlt (nur .dds moeglich)." << std::endl;
    return 0;
#endif
}

void Renderer::releaseTexture(uint32_t id) {
    if (id == 0 || id == m_whiteTexture || id == m_missingTexture) return;
    const auto it = std::find(m_textures.begin(), m_textures.end(), id);
    if (it == m_textures.end()) return;   // nicht von uns (oder schon freigegeben)
    *it = m_textures.back();
    m_textures.pop_back();
    glDeleteTextures(1, &id);
}

bool Renderer::decodeImageFile(const std::string& path, std::vector<unsigned char>& rgba, int& w, int& h) {
#if HAVE_STB_IMAGE
    int comp = 0;
    unsigned char* px = stbi_load(path.c_str(), &w, &h, &comp, 4);
    if (!px) return false;
    rgba.assign(px, px + static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    stbi_image_free(px);
    return true;
#else
    (void)path; (void)rgba; (void)w; (void)h;
    return false;
#endif
}

uint32_t Renderer::loadDdsTexture(const std::string& path, bool srgb, int wrapS, int wrapT) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return 0;
    std::vector<unsigned char> buf((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (buf.size() < 128 || std::memcmp(buf.data(), "DDS ", 4) != 0) {
        std::cerr << "DDS ungueltig: " << path << std::endl;
        return 0;
    }
    auto rd = [&](size_t off) { uint32_t v = 0; std::memcpy(&v, buf.data() + off, 4); return v; };

    const uint32_t height = rd(12), width = rd(16);
    const uint32_t mipCount = std::max<uint32_t>(rd(28), 1);
    const uint32_t fourCC = rd(84);
    size_t dataOff = 128;
    int kind = 0;   // 1 = BC1, 2 = BC2, 3 = BC3, 7 = BC7
    if (fourCC == 0x31545844u) kind = 1;                 // 'DXT1'
    else if (fourCC == 0x33545844u) kind = 2;            // 'DXT3'
    else if (fourCC == 0x35545844u) kind = 3;            // 'DXT5'
    else if (fourCC == 0x30315844u && buf.size() >= 148) {   // 'DX10'
        const uint32_t dxgi = rd(128);
        dataOff = 148;
        if (dxgi == 71 || dxgi == 72) kind = 1;
        else if (dxgi == 74 || dxgi == 75) kind = 2;
        else if (dxgi == 77 || dxgi == 78) kind = 3;
        else if (dxgi == 98 || dxgi == 99) kind = 7;
    }
    if (kind == 0 || width == 0 || height == 0) {
        std::cerr << "DDS-Format nicht unterstuetzt (nur BC1/BC2/BC3/BC7): " << path << std::endl;
        return 0;
    }
    if (kind != 7 && (!m_hasS3tc || (srgb && !m_hasS3tcSrgb))) {
        std::cerr << "GPU/Treiber unterstuetzt S3TC nicht -> " << path << " wird nicht genutzt." << std::endl;
        return 0;
    }

    GLenum fmt = 0;
    uint32_t blockBytes = 16;
    switch (kind) {
        case 1: fmt = srgb ? kS3tcSrgbDxt1 : kS3tcDxt1; blockBytes = 8; break;
        case 2: fmt = srgb ? kS3tcSrgbDxt3 : kS3tcDxt3; break;
        case 3: fmt = srgb ? kS3tcSrgbDxt5 : kS3tcDxt5; break;
        default: fmt = srgb ? kBptcSrgb : kBptc; break;
    }

    struct Level { uint32_t w, h; size_t off, size; };
    std::vector<Level> lv;
    size_t off = dataOff;
    for (uint32_t l = 0; l < mipCount; ++l) {
        const uint32_t w = std::max<uint32_t>(1, width >> l), h = std::max<uint32_t>(1, height >> l);
        const size_t size = static_cast<size_t>((w + 3) / 4) * ((h + 3) / 4) * blockBytes;
        if (off + size > buf.size()) break;
        lv.push_back({w, h, off, size});
        off += size;
    }
    if (lv.empty()) {
        std::cerr << "DDS unvollstaendig: " << path << std::endl;
        return 0;
    }

    // Oberste Mip-Stufen ueberspringen, wenn die Textur groesser als maxTextureSize ist
    size_t first = 0;
    const int cap = settings.maxTextureSize;
    while (cap > 0 && first + 1 < lv.size() &&
           static_cast<int>(std::max(lv[first].w, lv[first].h)) > cap) ++first;

    const int levels = static_cast<int>(lv.size() - first);
    uint32_t id = 0;
    glCreateTextures(GL_TEXTURE_2D, 1, &id);
    glTextureStorage2D(id, levels, fmt, lv[first].w, lv[first].h);
    for (int l = 0; l < levels; ++l) {
        const Level& L = lv[first + l];
        glCompressedTextureSubImage2D(id, l, 0, 0, L.w, L.h, fmt, static_cast<GLsizei>(L.size), buf.data() + L.off);
    }

    glTextureParameteri(id, GL_TEXTURE_MIN_FILTER, levels > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTextureParameteri(id, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTextureParameteri(id, GL_TEXTURE_WRAP_S, wrapS);
    glTextureParameteri(id, GL_TEXTURE_WRAP_T, wrapT);
    const float aniso = std::clamp(settings.anisotropy, 1.0f, m_hwMaxAniso);
    if (aniso > 1.0f) glTextureParameterf(id, kTexMaxAniso, aniso);

    m_textures.push_back(id);
    return id;
}

// ---------------------------------------------------------------------------
// Culling (alles kamera-relativ): Frustum, Sichtweite, Mindestgroesse in Pixeln
// ---------------------------------------------------------------------------
namespace {
struct CullCtx {
    const glm::vec4* planes;
    bool  frustum;
    float maxDist;
    float pxScale;
    float minPixels;
    float lodDist;       // > 0: Nodes mit lod >= 1 jenseits dieser Distanz ueberspringen
    RenderStats* st;     // Zaehler pro Grund (darf nullptr sein)
    const HorizonMap* hz; // Gelaende-Horizont fuer das Occlusion Culling (nullptr = aus)
};

// Verdeckt das Gelaende die Box? wc = Mitte (kamera-relativ), he = halbe Kantenlaengen der Welt-AABB.
// Konservativ: nur Objekte ab 60 m, nur gegen Gelaende, das mindestens 2 Stufen VOR dem Objekt liegt.
static bool horizonOccluded(const HorizonMap& hz, const glm::vec3& wc, const glm::vec3& he) {
    const float hd = std::sqrt(wc.x * wc.x + wc.z * wc.z);
    const float rxz = std::sqrt(he.x * he.x + he.z * he.z);
    const float dNear = hd - rxz;
    if (dNear < 60.0f || hz.steps <= 0) return false;

    const float top = wc.y + he.y;                                           // hoechster Punkt (Kamera = Ursprung)
    const float tanMax = top >= 0.0f ? top / dNear : top / (hd + rxz);       // groesster moeglicher Hoehenwinkel des Objekts

    const int idx = static_cast<int>(std::floor((dNear - 2.0f * hz.stepM) / hz.stepM)) - 1;   // Stufe i liegt bei (i+1)*stepM
    if (idx < 0) return false;
    const int i = std::min(idx, hz.steps - 1);

    constexpr int B = HorizonMap::kBuckets;
    constexpr float kTwoPi = 6.283185307179586f;
    float bearing = std::atan2(wc.x, wc.z);
    if (bearing < 0.0f) bearing += kTwoPi;
    const float bw = kTwoPi / static_cast<float>(B);
    const float half = std::asin(std::min(1.0f, rxz / hd));
    const int b0 = static_cast<int>(std::floor((bearing - half) / bw));
    const int b1 = static_cast<int>(std::floor((bearing + half) / bw));
    if (b1 - b0 > 8) return false;                                           // sehr breit/nah: nicht entscheiden

    float mn = 1.0e9f;
    for (int b = b0; b <= b1; ++b) {
        const int bb = ((b % B) + B) % B;
        mn = std::min(mn, hz.maxTan[static_cast<size_t>(bb) * hz.steps + i]);
    }
    return mn > tanMax;
}

bool sameMaterial(const ModelNode& a, const ModelNode& b) {
    return a.texture == b.texture && a.alphaCutoff == b.alphaCutoff &&
           a.baseColor == b.baseColor && a.emissive == b.emissive && a.uvTransform == b.uvTransform;
}

inline int progIndex(bool alphaTest, bool instanced, bool spots) { return (alphaTest ? 1 : 0) | (instanced ? 2 : 0) | (spots ? 4 : 0); }
}

static bool cullBox(const CullCtx& cx, const glm::mat4& m, const glm::vec3& lmin, const glm::vec3& lmax,
                    glm::vec3& wc, int lod = 0) {
    if (lmin == lmax) {                      // keine Bounds -> immer zeichnen (nur LOD nach Position)
        wc = glm::vec3(m[3]);
        if (lod >= 1 && cx.lodDist > 0.0f && glm::length(wc) > cx.lodDist) { if (cx.st) ++cx.st->culledLod; return true; }
        return false;
    }
    const glm::vec3 c = (lmin + lmax) * 0.5f;
    const glm::vec3 e = (lmax - lmin) * 0.5f;
    wc = glm::vec3(m * glm::vec4(c, 1.0f));

    // 1) Kamera (Frustum): orientierte Box (OBB) gegen die 5 Ebenen. Genauer als die Welt-AABB: gedrehte Objekte (z.B. Baeume mit
    //    zufaelliger Drehung) werden nicht mehr zu gross angenommen, es bleiben weniger unsichtbare Objekte uebrig.
    //    (Die Ebenen sind nicht normiert; fuer das Vorzeichen von d + r ist das egal.)
    const glm::vec3 ax(m[0]), ay(m[1]), az(m[2]);
    if (cx.frustum) {
        for (int i = 0; i < 5; ++i) {
            const glm::vec4& p = cx.planes[i];
            const glm::vec3 n(p);
            const float d = glm::dot(n, wc) + p.w;
            const float r = std::abs(glm::dot(n, ax)) * e.x + std::abs(glm::dot(n, ay)) * e.y + std::abs(glm::dot(n, az)) * e.z;
            if (d + r < 0.0f) { if (cx.st) ++cx.st->culledFrustum; return true; }
        }
    }

    // 2) Entfernung / Groesse / LOD (Umkugel der Box)
    const float radius = std::sqrt(glm::dot(ax, ax) * e.x * e.x + glm::dot(ay, ay) * e.y * e.y + glm::dot(az, az) * e.z * e.z);
    const float dist = glm::length(wc);       // Kamera ist der Ursprung
    if (cx.maxDist > 0.0f && dist - radius > cx.maxDist) { if (cx.st) ++cx.st->culledDistance; return true; }
    if (lod >= 1 && cx.lodDist > 0.0f && dist - radius > cx.lodDist) { if (cx.st) ++cx.st->culledLod; return true; }   // LOD 1 (Schwellen): ganz ausserhalb -> weg
    if (cx.minPixels > 0.0f && radius * cx.pxScale < cx.minPixels * dist) { if (cx.st) ++cx.st->culledSize; return true; }

    // 3) Verdeckung durch das Gelaende (nur fuer sichtbare, weit entfernte Objekte - der teuerste Test kommt zuletzt)
    if (cx.hz) {
        const glm::vec3 he(std::abs(ax.x) * e.x + std::abs(ay.x) * e.y + std::abs(az.x) * e.z,
                           std::abs(ax.y) * e.x + std::abs(ay.y) * e.y + std::abs(az.y) * e.z,
                           std::abs(ax.z) * e.x + std::abs(ay.z) * e.y + std::abs(az.z) * e.z);
        if (horizonOccluded(*cx.hz, wc, he)) { if (cx.st) ++cx.st->culledOcclusion; return true; }
    }
    return false;
}

void Renderer::setFrontFace(bool clockwise) {
    if (clockwise == m_frontCW) return;
    glFrontFace(clockwise ? GL_CW : GL_CCW);
    m_frontCW = clockwise;
}

// Gelaende-Horizont: Neuaufbau ueber mehrere Frames verteilt (siehe renderer.h), damit Bewegung keine Zeitspitze erzeugt.
void Renderer::updateHorizon() {
    if (!settings.occlusionCulling || !m_heightFn) { m_horizon.valid = false; m_hzBuilding = false; return; }

    constexpr int B = HorizonMap::kBuckets;
    constexpr float step = 20.0f;
    const float range = std::clamp(maxDrawDistance() > 0.0f ? maxDrawDistance() : 2000.0f, 200.0f, 4000.0f);

    // Gelaende oder Reichweite geaendert: alte Karte ist falsch -> aussetzen und neu bauen
    if (m_horizon.valid && (m_horizonRev != m_terrainRev || std::abs(range - m_horizonRange) >= 1.0f)) m_horizon.valid = false;
    if (m_hzBuilding && (m_hzBuildRev != m_terrainRev || std::abs(range - m_hzRange) >= 1.0f)) m_hzBuilding = false;

    // Neuaufbau starten (Kamera-Position, Version und Reichweite werden jetzt festgehalten)
    if (!m_hzBuilding) {
        const bool stale = !m_horizon.valid || glm::length(m_camPos - m_horizonCam) > kHorizonTrigger;
        if (stale) {
            m_hzSteps = std::clamp(static_cast<int>(std::ceil(range / step)), 4, 200);
            m_hzRaw.assign(static_cast<size_t>(B) * m_hzSteps, -1.0e9f);
            m_hzNextBucket = 0;
            m_hzBuildCam = m_camPos;
            m_hzBuildRev = m_terrainRev;
            m_hzRange = range;
            m_hzBuilding = true;
        }
    }

    // Einen Teil der Himmelsrichtungen berechnen
    if (m_hzBuilding) {
        const int K = m_hzSteps;
        const int perSlice = (B + kHorizonSlices - 1) / kHorizonSlices;
        const int end = std::min(B, m_hzNextBucket + perSlice);
        for (int b = m_hzNextBucket; b < end; ++b) {
            const double a = (b + 0.5) * (6.283185307179586 / B);
            const double sx = std::sin(a), sz = std::cos(a);    // Richtung (sin, cos) = atan2(x, z) beim Abfragen
            float run = -1.0e9f;
            for (int i = 0; i < K; ++i) {
                const double d = (i + 1) * static_cast<double>(step);
                double h = 0.0;
                if (m_heightFn(m_hzBuildCam.x + sx * d, m_hzBuildCam.z + sz * d, h)) {
                    float t = static_cast<float>((h - m_hzBuildCam.y) / d);
                    // Reserve: Kamera-Drift (bis kHorizonReserve m), Unterschied Gelaendegitter/Dreiecke (0,6 m) und etwas Winkel
                    t -= static_cast<float>(kHorizonReserve * (1.0 + std::abs(t)) / (d - kHorizonReserve) + 0.6 / d + 0.002);
                    run = std::max(run, t);
                }
                m_hzRaw[static_cast<size_t>(b) * K + i] = run;
            }
        }
        m_hzNextBucket = end;

        if (m_hzNextBucket >= B) {      // fertig: glaetten und gegen die aktive Karte tauschen
            m_horizon.maxTan.assign(m_hzRaw.size(), -1.0e9f);
            for (int b = 0; b < B; ++b) {       // Kleinstwert ueber +-2 Eimer: haelt auch bei seitlichem Kamera-Drift
                for (int i = 0; i < K; ++i) {
                    float mn = 1.0e9f;
                    for (int db = -2; db <= 2; ++db) mn = std::min(mn, m_hzRaw[static_cast<size_t>((b + db + B) % B) * K + i]);
                    m_horizon.maxTan[static_cast<size_t>(b) * K + i] = mn;
                }
            }
            m_horizon.steps = K;
            m_horizon.stepM = step;
            m_horizon.valid = true;
            m_horizonCam = m_hzBuildCam;
            m_horizonRev = m_hzBuildRev;
            m_horizonRange = m_hzRange;
            m_hzBuilding = false;
        }
    }

    // Kamera zu weit von der Karte weg (sehr schnelle Fahrt): Reserve reicht nicht mehr -> Culling aussetzen
    if (m_horizon.valid && glm::length(m_camPos - m_horizonCam) > kHorizonReserve) m_horizon.valid = false;
}

void Renderer::useMaterial(const ModelNode& n) {
    if (!m_prevMat || !sameMaterial(*m_prevMat, n)) {
        glUniformMatrix3fv(12, 1, GL_FALSE, glm::value_ptr(n.uvTransform));
        if (n.alphaCutoff > 0.0f) {                                  // nur die Alpha-Variante kennt diese Uniforms
            glUniform1f(10, n.alphaCutoff);
            glUniform1f(14, n.doubleSided ? 1.0f : 0.0f);            // doppelseitig = Laub
        }
        glUniform4fv(11, 1, glm::value_ptr(n.baseColor));
        glUniform3fv(13, 1, glm::value_ptr(n.emissive));
        const uint32_t tex = n.texture ? n.texture : m_whiteTexture;
        if (tex != m_boundTex) { glBindTextureUnit(0, tex); m_boundTex = tex; }
        m_prevMat = &n;
    }
    const bool wantCull = settings.backfaceCulling && !n.doubleSided;
    if (wantCull != m_cullFaceOn) {
        if (wantCull) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
        m_cullFaceOn = wantCull;
    }
}

void Renderer::drawMesh(const MeshBuffer& mesh, bool instanced, uint32_t instanceCount, uint32_t baseInstance) {
    if (mesh.indexCount == 0 || instanceCount == 0) return;
    const uint32_t vao = instanced ? mesh.vaoInst : mesh.vao;
    if (vao != m_boundVao) { glBindVertexArray(vao); m_boundVao = vao; }
    const GLenum type = mesh.index16 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT;
    if (instanced) glDrawElementsInstancedBaseInstance(GL_TRIANGLES, mesh.indexCount, type, nullptr, instanceCount, baseInstance);
    else           glDrawElements(GL_TRIANGLES, mesh.indexCount, type, nullptr);
    ++m_stats.drawCalls;
    m_stats.triangles += static_cast<uint64_t>(mesh.indexCount / 3) * instanceCount;
}

// ---------------------------------------------------------------------------
// LOD_1 zur Kamera drehen: Schalter pro Modelldatei
// ---------------------------------------------------------------------------

std::string Renderer::modelKey(const std::string& path) const {
    auto norm = [](std::string s) {
        for (char& ch : s) ch = (ch == '\\') ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return s;
    };
    std::string s = norm(path);
    std::string base = norm(m_modelBaseDir);
    if (!base.empty() && base.back() != '/') base += '/';
    if (!base.empty() && s.compare(0, base.size(), base) == 0) s.erase(0, base.size());   // exe-Ordner vorn abschneiden
    while (s.compare(0, 2, "./") == 0) s.erase(0, 2);
    return s;
}

uint32_t Renderer::billboardIdFor(const std::string& path) {
    const std::string key = modelKey(path);
    auto it = m_billboardIds.find(key);
    if (it != m_billboardIds.end()) return it->second;
    const uint32_t id = static_cast<uint32_t>(m_billboardOn.size());
    m_billboardOn.push_back(0);
    m_billboardIds.emplace(key, id);
    return id;
}

void Renderer::setLodBillboardMode(const std::string& modelPath, LodBillboardMode mode) {
    if (modelKey(modelPath).empty()) return;
    const uint32_t id = billboardIdFor(modelPath);
    const char v = static_cast<char>(mode);
    if (m_billboardOn[id] == v) return;
    m_billboardOn[id] = v;
    ++m_billboardRev;   // gecachtes Szenenbild verwerfen (siehe computeSceneKey)
}

LodBillboardMode Renderer::lodBillboardMode(const std::string& modelPath) const {
    auto it = m_billboardIds.find(modelKey(modelPath));
    return it == m_billboardIds.end() ? LodBillboardMode::Off : static_cast<LodBillboardMode>(m_billboardOn[it->second]);
}

size_t Renderer::lodBillboardActiveCount() const {
    size_t n = 0;
    for (const auto& kv : m_billboardIds) if (m_billboardOn[kv.second] != 0) ++n;
    return n;
}

int Renderer::modelLodPairs(const std::string& modelPath) const {
    auto it = m_lodPairsByKey.find(modelKey(modelPath));
    return it == m_lodPairsByKey.end() ? -1 : it->second;
}

static std::string lodConfigFile(const std::string& baseDir) {
    if (baseDir.empty()) return "lod_billboards.txt";
    const char last = baseDir.back();
    return baseDir + ((last == '/' || last == '\\') ? "" : "/") + "lod_billboards.txt";
}

// Eine Datei lesen und die Modi setzen. false = Datei nicht vorhanden.
bool Renderer::readLodFile(const std::string& path) {
    std::ifstream in(path);
    if (!in) return false;
    std::string line;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        size_t a = 0;
        while (a < line.size() && (line[a] == ' ' || line[a] == '\t')) ++a;
        line.erase(0, a);
        if (line.empty() || line[0] == '#') continue;
        LodBillboardMode mode = LodBillboardMode::Yaw;
        const size_t bar = line.find('|');   // "pfad | full"
        if (bar != std::string::npos) {
            std::string tag = line.substr(bar + 1);
            line.erase(bar);
            while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) line.pop_back();
            for (char& ch : tag) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (tag.find("full") != std::string::npos || tag.find("voll") != std::string::npos) mode = LodBillboardMode::Full;
            else if (tag.find("off") != std::string::npos || tag.find("aus") != std::string::npos) mode = LodBillboardMode::Off;
        }
        setLodBillboardMode(line, mode);
    }
    return true;
}

// Pro Map: alle Modi zuruecksetzen, dann <Map-Ordner>/lod_billboards.txt lesen. Gibt es die dort noch nicht, dient die alte Datei im
// exe-Ordner einmalig als Vorlage (beim naechsten Aendern wird sie in den Map-Ordner geschrieben).
bool Renderer::loadLodBillboards() {
    bool changed = false;
    for (size_t i = 1; i < m_billboardOn.size(); ++i) if (m_billboardOn[i] != 0) { m_billboardOn[i] = 0; changed = true; }
    if (changed) ++m_billboardRev;   // gecachtes Szenenbild verwerfen

    const std::string& dir = m_lodConfigDir.empty() ? m_modelBaseDir : m_lodConfigDir;
    if (readLodFile(lodConfigFile(dir))) return true;
    if (!m_lodConfigDir.empty() && readLodFile(lodConfigFile(m_modelBaseDir))) return true;   // Vorlage aus dem exe-Ordner
    return false;
}

bool Renderer::saveLodBillboards() const {
    std::vector<std::string> keys;
    for (const auto& kv : m_billboardIds)
        if (m_billboardOn[kv.second]) keys.push_back(kv.first + (m_billboardOn[kv.second] == 2 ? " | full" : ""));
    std::sort(keys.begin(), keys.end());
    const std::string& dir = m_lodConfigDir.empty() ? m_modelBaseDir : m_lodConfigDir;
    std::ofstream out(lodConfigFile(dir), std::ios::trunc);
    if (!out) return false;
    for (const std::string& k : keys) out << k << "\n";
    return out.good();
}

void Renderer::drawModel(const std::vector<ModelNode>& nodes, const glm::dmat4& model) {
    if (!m_frameActive || nodes.empty()) return;

    // Verschiebung in double gegen die Kamera verrechnen, danach in float weiterrechnen
    glm::mat4 modelRel(model);
    modelRel[3] = glm::vec4(glm::vec3(glm::dvec3(model[3]) - m_camPos), 1.0f);
    const glm::mat3 modelNormal = glm::inverseTranspose(glm::mat3(modelRel));

    const CullCtx cx{ m_frustum, settings.frustumCulling, maxDrawDistance(), m_pxScale, settings.minObjectPixels,
                      settings.lodDistance, &m_stats, activeHorizon() };
    m_prevMat = nullptr;

    // Modell-LOD: pro Gruppe wird genau EINE Stufe gezeichnet. Die Entscheidung haengt nur von der gemeinsamen Kugel der Gruppe ab
    // (nicht vom Culling des einzelnen Nodes): LOD_0 und LOD_1 rechnen exakt dasselbe und kommen daher immer zum gegenteiligen Ergebnis.
    const float modelScale = std::max({ glm::length(glm::vec3(modelRel[0])), glm::length(glm::vec3(modelRel[1])), glm::length(glm::vec3(modelRel[2])) });
    const float lodDistance = settings.lodDistance;
    const bool  lodPreview  = settings.lodPreviewFar;   // Editor-Vorschau: immer LOD_1
    auto lodHidden = [&](const ModelNode& n) {
        if (n.lodGroup == 0) return false;
        const glm::vec3 gc = glm::vec3(modelRel * glm::vec4(n.lodCenter, 1.0f));
        return lodLevelHidden(n.lodLevel, !lodPreview && lodUseNear(glm::length(gc), n.lodRadius * modelScale, lodDistance));
    };

    // Matrix eines Nodes. LOD_1 mit "zur Kamera drehen": Drehung um die Hochachse des Modells durch die Mitte der Gruppe,
    // eingesetzt zwischen Modell- und Node-Matrix. rot = diese Drehung (fuer die Normalen).
    glm::mat4 invModelRel(1.0f);
    bool invReady = false;
    auto nodeMatrix = [&](const ModelNode& n, glm::mat3& rot) -> glm::mat4 {
        rot = glm::mat3(1.0f);
        const LodBillboardMode bbMode = (n.lodGroup != 0 && n.lodLevel == 1) ? billboardMode(n) : LodBillboardMode::Off;
        if (bbMode != LodBillboardMode::Off) {
            if (!invReady) { invModelRel = glm::inverse(modelRel); invReady = true; }
            const glm::vec3 camLocal = glm::vec3(invModelRel * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));   // Kamera im Modellraum
            const glm::mat4 b = lodBillboardTransform(bbMode, camLocal, n.lodCenter, n.lodBaseY, n.lodFacing);
            rot = glm::mat3(b);
            return modelRel * b * n.transform;
        }
        return modelRel * n.transform;
    };

    // cullPass: 0 = normal; 1/2 = doppelseitiges transparentes Objekt in zwei Durchgaengen (erst Rueckseiten, dann Vorderseiten)
    auto drawNode = [&](const ModelNode& n, const glm::mat4& m, const glm::mat3& rot, int cullPass = 0) {
        if (n.meshId >= m_meshes.size()) return;
        const MeshBuffer& mesh = m_meshes[n.meshId];
        if (mesh.vao == 0) return;

        useProgramIdx(progIndex(n.alphaCutoff > 0.0f, false, m_spotCount > 0));
        const glm::mat3 nm = modelNormal * rot * n.normalMatrix;
        glUniformMatrix4fv(0, 1, GL_FALSE, glm::value_ptr(m));
        glUniformMatrix3fv(2, 1, GL_FALSE, glm::value_ptr(nm));
        useMaterial(n);
        setFrontFace(glm::determinant(glm::mat3(m)) < 0.0f);   // gespiegelte Nodes: Windung umdrehen, sonst fehlen die Vorderseiten
        if (cullPass) {
            if (!m_cullFaceOn) { glEnable(GL_CULL_FACE); m_cullFaceOn = true; }
            glCullFace(cullPass == 1 ? GL_FRONT : GL_BACK);
        }
        drawMesh(mesh, false, 1);
    };

    // --- Opake Nodes (nach dem Laden sortiert: gleiche Shader/Materialien stehen hintereinander) ---
    for (const ModelNode& n : nodes) {
        if (n.blend) continue;
        if (lodHidden(n)) { ++m_stats.culledLod; ++m_stats.culledNodes; continue; }
        glm::mat3 rot;
        const glm::mat4 m = nodeMatrix(n, rot);
        glm::vec3 wc;
        if (cullBox(cx, m, n.localMin, n.localMax, wc, n.lod)) { ++m_stats.culledNodes; continue; }
        drawNode(n, m, rot);
    }

    // --- Transparente Nodes: hinten nach vorne ---
    m_blendScratch.clear();
    for (const ModelNode& n : nodes) {
        if (!n.blend) continue;
        if (lodHidden(n)) { ++m_stats.culledLod; ++m_stats.culledNodes; continue; }
        glm::mat3 rot;
        const glm::mat4 m = nodeMatrix(n, rot);
        glm::vec3 wc;
        if (cullBox(cx, m, n.localMin, n.localMax, wc, n.lod)) { ++m_stats.culledNodes; continue; }
        m_blendScratch.emplace_back(glm::dot(wc, wc), &n);
    }
    if (!m_blendScratch.empty()) {
        if (m_blendScratch.size() > 1) {
            std::sort(m_blendScratch.begin(), m_blendScratch.end(),
                      [](const auto& a, const auto& b) { return a.first > b.first; });
        }
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_FALSE);
        for (const auto& item : m_blendScratch) {
            const ModelNode& bn = *item.second;
            glm::mat3 brot;
            const glm::mat4 bm = nodeMatrix(bn, brot);
            if (bn.doubleSided && settings.backfaceCulling) { drawNode(bn, bm, brot, 1); drawNode(bn, bm, brot, 2); }   // Glas: innen, dann aussen
            else drawNode(bn, bm, brot);
        }
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }

    setFrontFace(false);
    if (!m_cullFaceOn) { glEnable(GL_CULL_FACE); m_cullFaceOn = true; }
}

// Stabiler Zufallswert 0..1 aus der Weltposition einer Instanz (aendert sich nicht, wenn Chunks geladen werden oder sich die
// Reihenfolge aendert -> kein Flackern beim Ausduennen)
static inline float instanceRand01(const glm::dvec4& p) {
    uint32_t h = static_cast<uint32_t>(std::llround(p.x * 50.0)) * 0x9E3779B1u;
    h ^= static_cast<uint32_t>(std::llround(p.y * 50.0)) * 0x85EBCA77u;
    h = (h << 13) | (h >> 19);
    h ^= static_cast<uint32_t>(std::llround(p.z * 50.0)) * 0xC2B2AE3Du;
    h ^= h >> 16; h *= 0x7FEB352Du; h ^= h >> 15; h *= 0x846CA68Bu; h ^= h >> 16;
    return static_cast<float>(h >> 8) * (1.0f / 16777216.0f);
}

// Sortiert die kamera-relativen Matrizen v[first, first+n) grob von nah nach fern (Zaehlsortierung in 64 Entfernungsstufen, O(n)).
// Early-Z verwirft dann dahinterliegende Blatt-Fragmente, bevor der teure Laub-Shader laeuft.
static void sortNearToFar(std::vector<glm::mat4>& v, size_t first, size_t n, std::vector<glm::mat4>& tmp) {
    constexpr int B = 64;
    if (n < 2 || first + n > v.size()) return;
    float maxD2 = 0.0f;
    for (size_t i = 0; i < n; ++i) {
        const glm::vec4& t = v[first + i][3];
        maxD2 = std::max(maxD2, t.x * t.x + t.y * t.y + t.z * t.z);
    }
    if (maxD2 <= 1e-6f) return;
    const float k = static_cast<float>(B - 1) / std::sqrt(maxD2);
    static thread_local std::vector<uint8_t> key;
    key.resize(n);
    uint32_t cnt[B + 1] = {};
    for (size_t i = 0; i < n; ++i) {
        const glm::vec4& t = v[first + i][3];
        const int b = std::min(B - 1, static_cast<int>(std::sqrt(t.x * t.x + t.y * t.y + t.z * t.z) * k));
        key[i] = static_cast<uint8_t>(b);
        ++cnt[b + 1];
    }
    for (int b = 0; b < B; ++b) cnt[b + 1] += cnt[b];
    tmp.resize(n);
    for (size_t i = 0; i < n; ++i) tmp[cnt[key[i]]++] = v[first + i];
    std::copy(tmp.begin(), tmp.end(), v.begin() + static_cast<std::ptrdiff_t>(first));
}

void Renderer::drawModelInstanced(const std::vector<ModelNode>& nodes, const ModelBounds& bounds,
                                  const std::vector<glm::dmat4>& instances) {
    if (!m_frameActive || nodes.empty() || instances.empty()) return;

    const CullCtx cx{ m_frustum, settings.frustumCulling, maxDrawDistance(), m_pxScale, settings.minObjectPixels,
                      settings.lodDistance, &m_stats, activeHorizon() };

    // Sichtbare Instanzen sammeln (kamera-relative Matrizen) und nach Abstand trennen: NAHE Instanzen stehen im Puffer vorn, FERNE dahinter.
    //   nah:  untaggte Nodes, Schwellen (altes lod 1), LOD_0-Nodes      fern: untaggte Nodes, LOD_1-Nodes
    // Jede Instanz landet in genau einer der beiden Gruppen -> sie zeigt LOD_0 oder LOD_1, nie beides.
    const float lodDist   = settings.lodDistance;
    // Editor-Vorschau "LOD_1 erzwingen": nur wenn das Modell keine Teile mit altem Schwellen-LOD hat (die haengen an den nahen Instanzen)
    const bool  lodPreview = settings.lodPreviewFar &&
        !std::any_of(nodes.begin(), nodes.end(), [](const ModelNode& n) { return n.lodGroup == 0 && n.lod >= 1; });
    const float boundsRad = bounds.valid ? bounds.radius() : 0.0f;
    m_instScratch.clear();
    m_instFarScratch.clear();

    // Laub-Modelle (Alpha-Test-Material): ausduennen und sortieren. Gleise, Gebaeude usw. bleiben unveraendert.
    const bool isFoliage = std::any_of(nodes.begin(), nodes.end(), [](const ModelNode& n) { return n.alphaCutoff > 0.0f; });
    const bool  thinOn    = isFoliage && settings.foliageThinStart > 0.0f;
    const float thinStart = settings.foliageThinStart;
    const float thinEnd   = std::max(settings.foliageThinEnd, thinStart + 1.0f);
    const float thinKeep  = std::clamp(settings.foliageThinKeep, 0.05f, 1.0f);

    // Culling einer Teilmenge der Instanzen. Schreibt nur in eigene Puffer/Zaehler und liest sonst nur -> laeuft bei vielen
    // Instanzen auf mehreren Threads gleichzeitig.
    auto cullRange = [&](size_t i0, size_t i1, std::vector<glm::mat4>& nearOut, std::vector<glm::mat4>& farOut, RenderStats& st) {
        CullCtx lcx = cx;
        lcx.st = &st;
        for (size_t i = i0; i < i1; ++i) {
            const glm::dmat4& inst = instances[i];
            glm::mat4 m(inst);
            m[3] = glm::vec4(glm::vec3(glm::dvec3(inst[3]) - m_camPos), 1.0f);
            glm::vec3 wc(m[3]);
            if (bounds.valid && cullBox(lcx, m, bounds.min, bounds.max, wc)) { ++st.culledNodes; continue; }
            if (thinOn) {   // ferne Laub-Instanzen stabil ausduennen: Dichte faellt von 100 % (thinStart) auf thinKeep (thinEnd)
                const float d = glm::length(wc);
                if (d > thinStart) {
                    const float t = std::min((d - thinStart) / (thinEnd - thinStart), 1.0f);
                    if (instanceRand01(inst[3]) >= 1.0f - t * (1.0f - thinKeep)) { ++st.culledThinned; ++st.culledNodes; continue; }
                }
            }

            const float scale = glm::length(glm::vec3(m[0]));                 // gleichmaessige Skalierung angenommen
            const bool isNear = !lodPreview && lodUseNear(glm::length(wc), boundsRad * scale, lodDist);   // irgendein Teil der Instanz noch in Reichweite
            if (isNear) nearOut.push_back(m);
            else        farOut.push_back(m);
        }
    };
    auto addStats = [this](const RenderStats& s) {
        m_stats.culledNodes     += s.culledNodes;
        m_stats.culledFrustum   += s.culledFrustum;
        m_stats.culledDistance  += s.culledDistance;
        m_stats.culledSize      += s.culledSize;
        m_stats.culledLod       += s.culledLod;
        m_stats.culledOcclusion += s.culledOcclusion;
        m_stats.culledThinned   += s.culledThinned;
    };

    const size_t total = instances.size();
    static const unsigned kWorkers = std::min(8u, std::max(1u, std::thread::hardware_concurrency()));
    if (total >= 16384 && kWorkers > 1) {
        struct Part { std::vector<glm::mat4> nearV, farV; RenderStats st; };
        std::vector<Part> parts(kWorkers);
        const size_t chunk = (total + kWorkers - 1) / kWorkers;
        std::vector<std::future<void>> jobs;
        for (unsigned w = 1; w < kWorkers; ++w) {
            const size_t a0 = w * chunk, a1 = std::min(total, a0 + chunk);
            if (a0 >= a1) break;
            jobs.push_back(std::async(std::launch::async, [&, w, a0, a1]() {
                cullRange(a0, a1, parts[w].nearV, parts[w].farV, parts[w].st);
            }));
        }
        cullRange(0, std::min(total, chunk), parts[0].nearV, parts[0].farV, parts[0].st);   // Hauptthread macht den ersten Teil
        for (std::future<void>& j : jobs) j.get();
        for (const Part& p : parts) {
            m_instScratch.insert(m_instScratch.end(), p.nearV.begin(), p.nearV.end());
            m_instFarScratch.insert(m_instFarScratch.end(), p.farV.begin(), p.farV.end());
            addStats(p.st);
        }
    } else {
        m_instScratch.reserve(total);
        RenderStats st;
        cullRange(0, total, m_instScratch, m_instFarScratch, st);
        addStats(st);
    }
    uint32_t nearCount = static_cast<uint32_t>(m_instScratch.size());
    uint32_t count     = nearCount + static_cast<uint32_t>(m_instFarScratch.size());
    if (count == 0) return;
    m_instScratch.insert(m_instScratch.end(), m_instFarScratch.begin(), m_instFarScratch.end());
    if (isFoliage && settings.sortFoliage && nearCount >= 256) sortNearToFar(m_instScratch, 0, nearCount, m_instSortScratch);   // nah -> fern

    // LOD_1 "zur Kamera drehen": pro Gruppe ein eigener Abschnitt hinter den fernen Instanzen mit gedrehten Kopien der fernen Matrizen.
    // Nur LOD_1-Nodes dieser Gruppe lesen diesen Abschnitt, alle anderen Nodes bleiben bei den unveraenderten Matrizen.
    struct BillSection { uint32_t group; uint32_t first; const ModelNode* ref; };
    std::vector<BillSection> billSections;
    const uint32_t farCount = count - nearCount;
    if (farCount > 0) {
        for (const ModelNode& n : nodes) {
            if (n.lodGroup == 0 || n.lodLevel != 1 || !billboardOn(n)) continue;
            const bool known = std::any_of(billSections.begin(), billSections.end(), [&](const BillSection& s) { return s.group == n.lodGroup; });
            if (!known) billSections.push_back({ n.lodGroup, 0, &n });
        }
        uint32_t next = count;
        m_instScratch.reserve(static_cast<size_t>(count) + billSections.size() * farCount);
        for (BillSection& s : billSections) {
            s.first = next;
            for (uint32_t i = nearCount; i < count; ++i) {
                const glm::mat4 f = m_instScratch[i];   // Kopie: push_back unten darf umziehen
                const float inv = 1.0f / std::max(glm::dot(glm::vec3(f[0]), glm::vec3(f[0])), 1e-12f);   // 1 / Skalierung^2
                const glm::vec3 camLocal = -(glm::transpose(glm::mat3(f)) * glm::vec3(f[3])) * inv;       // Kamera im Modellraum der Instanz
                m_instScratch.push_back(f * lodBillboardTransform(billboardMode(*s.ref), camLocal, s.ref->lodCenter, s.ref->lodBaseY, s.ref->lodFacing));
            }
            next += farCount;
        }
    }
    const uint32_t bufCount = static_cast<uint32_t>(m_instScratch.size());   // nah + fern + Billboard-Abschnitte

    // In den Ring schreiben (hinten anhaengen). Reicht der Platz in diesem Frame nicht, wird ueber einen Ausweichpuffer
    // gezeichnet (es geht nichts verloren) und der Ring wird im naechsten Frame groesser.
    const size_t byteCount = static_cast<size_t>(bufCount) * sizeof(glm::mat4);
    m_instWanted = std::max(m_instWanted, m_instHead + bufCount);
    const bool useOverflow = (m_instHead + bufCount > m_instPerFrame);
    uint32_t baseInstance = 0;
    if (!useOverflow) {
        baseInstance = static_cast<uint32_t>(m_instRegion) * m_instPerFrame + m_instHead;
        const size_t byteOffset = static_cast<size_t>(baseInstance) * sizeof(glm::mat4);
        if (m_instMapped) std::memcpy(m_instMapped + byteOffset, m_instScratch.data(), byteCount);
        else              glNamedBufferSubData(m_instBuf, static_cast<GLintptr>(byteOffset), static_cast<GLsizeiptr>(byteCount), m_instScratch.data());
        m_instHead += bufCount;
    } else {
        glNamedBufferData(m_instOverflowBuf, static_cast<GLsizeiptr>(byteCount), m_instScratch.data(), GL_STREAM_DRAW);
    }
    m_prevMat = nullptr;

    auto drawNode = [&](const ModelNode& n, int cullPass = 0) {
        if (n.meshId >= m_meshes.size()) return;
        const MeshBuffer& mesh = m_meshes[n.meshId];
        if (mesh.vaoInst == 0) return;

        // Puffer: [0, nearCount) = nah, [nearCount, count) = fern
        //  - LOD-Gruppe Stufe 0 (LOD_0): nur nahe Instanzen; Stufe 1 (LOD_1): nur ferne Instanzen
        //  - altes lod >= 1 (Schwellen): nur nahe; sonst (Schienen usw.): alle
        uint32_t firstInst = 0, n_inst = count;
        if (n.lodGroup != 0) {
            if (n.lodLevel == 0) { n_inst = nearCount; }
            else {
                firstInst = nearCount; n_inst = count - nearCount;
                if (billboardOn(n))   // gedrehte Kopien dieser Gruppe
                    for (const BillSection& s : billSections) if (s.group == n.lodGroup) { firstInst = s.first; break; }
            }
        } else if (n.lod >= 1) {
            n_inst = nearCount;
        }
        if (n_inst == 0) return;

        useProgramIdx(progIndex(n.alphaCutoff > 0.0f, true, m_spotCount > 0));
        glUniformMatrix4fv(0, 1, GL_FALSE, glm::value_ptr(n.transform));   // Node-Transform im Modellraum
        useMaterial(n);
        setFrontFace(glm::determinant(glm::mat3(n.transform)) < 0.0f);     // gespiegelter Node: Windung umdrehen
        if (cullPass) {
            if (!m_cullFaceOn) { glEnable(GL_CULL_FACE); m_cullFaceOn = true; }
            glCullFace(cullPass == 1 ? GL_FRONT : GL_BACK);
        }
        if (useOverflow) glVertexArrayVertexBuffer(mesh.vaoInst, 1, m_instOverflowBuf, 0, sizeof(glm::mat4));
        drawMesh(mesh, true, n_inst, baseInstance + firstInst);
        if (useOverflow) glVertexArrayVertexBuffer(mesh.vaoInst, 1, m_instBuf, 0, sizeof(glm::mat4));
    };

    for (const ModelNode& n : nodes) if (!n.blend) drawNode(n);

    bool anyBlend = false;
    for (const ModelNode& n : nodes) {
        if (!n.blend) continue;
        if (!anyBlend) {
            anyBlend = true;
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glDepthMask(GL_FALSE);
        }
        if (n.doubleSided && settings.backfaceCulling) { drawNode(n, 1); drawNode(n, 2); }   // Glas: innen, dann aussen
        else drawNode(n);
    }
    if (anyBlend) {
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }
    setFrontFace(false);
    if (!m_cullFaceOn) { glEnable(GL_CULL_FACE); m_cullFaceOn = true; }
}

// ---------------------------------------------------------------------------
// GLB-Loader
// ---------------------------------------------------------------------------
// Sieht dieses Material nach Laub aus (Blatt-/Baum-/Strauch-Namen im Material- oder Bildnamen)?
static bool looksLikeFoliage(const cgltf_material* mat) {
    std::string name = mat->name ? mat->name : "";
    if (mat->has_pbr_metallic_roughness) {
        const cgltf_texture* t = mat->pbr_metallic_roughness.base_color_texture.texture;
        if (t && t->image) {
            if (t->image->name) name += std::string(" ") + t->image->name;
            if (t->image->uri && std::strncmp(t->image->uri, "data:", 5) != 0) name += std::string(" ") + t->image->uri;
        }
    }
    for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    static const char* kWords[] = { "leaf", "leaves", "leaf_", "foliage", "blatt", "blaett", "laub", "bush", "strauch", "hedge",
                                    "hecke", "fern", "branch", "twig", "needle", "nadel", "tree", "baum", "plant", "pflanze",
                                    "grass", "gras", "weed", "shrub", "pine", "spruce", "fichte", "tanne", "birch", "birke",
                                    "oak", "eiche", "palm", "ivy", "efeu", "vegetation" };
    for (const char* w : kWords) if (name.find(w) != std::string::npos) return true;
    return false;
}

static const char* gltfResultName(cgltf_result r) {
    switch (r) {
        case cgltf_result_success:         return "success";
        case cgltf_result_data_too_short:  return "data_too_short (Datei leer/abgeschnitten?)";
        case cgltf_result_unknown_format:  return "unknown_format (keine gueltige GLB-Datei)";
        case cgltf_result_invalid_json:    return "invalid_json";
        case cgltf_result_invalid_gltf:    return "invalid_gltf";
        case cgltf_result_invalid_options: return "invalid_options";
        case cgltf_result_file_not_found:  return "file_not_found";
        case cgltf_result_io_error:        return "io_error";
        case cgltf_result_out_of_memory:   return "out_of_memory";
        case cgltf_result_legacy_gltf:     return "legacy_gltf";
        default:                           return "unbekannt";
    }
}

static unsigned char* loadGltfImagePixels(const cgltf_options& options, const cgltf_image* img,
                                          const std::string& gltfPath, int& w, int& h) {
#if HAVE_STB_IMAGE
    int ch = 0;
    if (img->buffer_view && img->buffer_view->buffer && img->buffer_view->buffer->data) {
        const cgltf_buffer_view* bv = img->buffer_view;
        const unsigned char* bytes = static_cast<const unsigned char*>(bv->buffer->data) + bv->offset;
        return stbi_load_from_memory(bytes, static_cast<int>(bv->size), &w, &h, &ch, 4);
    }
    if (!img->uri) return nullptr;
    std::string uri = img->uri;

    if (uri.rfind("data:", 0) == 0) {
        size_t comma = uri.find(',');
        if (comma == std::string::npos) return nullptr;
        const char* b64 = uri.c_str() + comma + 1;
        size_t len = std::strlen(b64);
        size_t pad = 0;
        if (len > 0 && b64[len - 1] == '=') ++pad;
        if (len > 1 && b64[len - 2] == '=') ++pad;
        size_t size = (len / 4) * 3 - pad;
        void* out = nullptr;
        if (cgltf_load_buffer_base64(&options, size, b64, &out) != cgltf_result_success || !out) return nullptr;
        unsigned char* px = stbi_load_from_memory(static_cast<const unsigned char*>(out),
                                                  static_cast<int>(size), &w, &h, &ch, 4);
        std::free(out);
        return px;
    }

    cgltf_decode_uri(uri.data());
    std::string decoded(uri.c_str());
    size_t slash = gltfPath.find_last_of("/\\");
    std::string dir = (slash == std::string::npos) ? std::string() : gltfPath.substr(0, slash + 1);
    return stbi_load((dir + decoded).c_str(), &w, &h, &ch, 4);
#else
    (void)options; (void)img; (void)gltfPath; (void)w; (void)h;
    return nullptr;
#endif
}

namespace {
// CPU-Daten einer glTF-Primitive (lokaler Raum), noch nicht auf der GPU
struct PrimCpu {
    std::vector<Vertex>   vertices;
    std::vector<uint32_t> indices;
    glm::vec3 bmin = glm::vec3(0.0f);
    glm::vec3 bmax = glm::vec3(0.0f);
    bool ok = false;
};

struct LoadItem {
    const PrimCpu*   cpu;
    glm::mat4        world;
    const ModelNode* proto;     // Material-Vorlage
    std::string      name;
    int              lod;       // altes Teile-LOD: 0 = immer sichtbar, 1 = nur nah (Schwellen)
    int              lodGrp   = -1;   // Modell-LOD: Index in LodGroupTable (-1 = keine Gruppe)
    int              lodLevel = 0;    // 0 = LOD_0, 1 = LOD_1
};

struct BatchGroup {
    std::vector<Vertex>   vertices;
    std::vector<uint32_t> indices;
    glm::vec3 bmin = glm::vec3(1e30f);
    glm::vec3 bmax = glm::vec3(-1e30f);
};

// ALTES Teile-LOD aus dem Namen: "schwelle" / "sleeper" -> 1 (nur nah sichtbar), sonst 0 (immer sichtbar).
// Das Modell-LOD ([Name]_LOD_0 / [Name]_LOD_1) wird in model_lod.h erkannt und ist davon unabhaengig.
int lodFromName(const char* name) {
    if (!name) return 0;
    std::string s(name);
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (s.find("schwelle") != std::string::npos || s.find("sleeper") != std::string::npos) return 1;
    return 0;
}

// Box (OBB) eines Nodes aus seinen lokalen Bounds und der Weltmatrix im Modell (Skalierung eingerechnet)
void makeObb(const glm::mat4& w, const glm::vec3& bmin, const glm::vec3& bmax, PhysicsPart& p) {
    const glm::vec3 sc(glm::length(glm::vec3(w[0])), glm::length(glm::vec3(w[1])), glm::length(glm::vec3(w[2])));
    glm::mat3 rot(glm::vec3(w[0]) / std::max(sc.x, 1e-8f),
                  glm::vec3(w[1]) / std::max(sc.y, 1e-8f),
                  glm::vec3(w[2]) / std::max(sc.z, 1e-8f));
    if (glm::determinant(rot) < 0.0f) rot[0] = -rot[0];   // gespiegelt: fuer eine Box egal
    p.rotation = glm::normalize(glm::quat_cast(rot));
    p.halfExtents = glm::max((bmax - bmin) * 0.5f * sc, glm::vec3(0.005f));
    p.center = glm::vec3(w * glm::vec4((bmin + bmax) * 0.5f, 1.0f));
}

// Punkte auf 1 cm runden, doppelte entfernen, auf maximal maxPts begrenzen (fuer die konvexe Huelle)
void reducePoints(std::vector<glm::vec3>& pts, size_t maxPts) {
    struct K { int x, y, z; glm::vec3 p; };
    std::vector<K> k;
    k.reserve(pts.size());
    for (const glm::vec3& v : pts)
        k.push_back({ static_cast<int>(std::lround(v.x * 100.0f)), static_cast<int>(std::lround(v.y * 100.0f)),
                      static_cast<int>(std::lround(v.z * 100.0f)), v });
    std::sort(k.begin(), k.end(), [](const K& a, const K& b) { return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z); });
    k.erase(std::unique(k.begin(), k.end(), [](const K& a, const K& b) { return a.x == b.x && a.y == b.y && a.z == b.z; }), k.end());
    pts.clear();
    const size_t step = std::max<size_t>(1, (k.size() + maxPts - 1) / maxPts);
    for (size_t i = 0; i < k.size(); i += step) pts.push_back(k[i].p);
}

bool sameMat(const ModelNode& a, const ModelNode& b) {
    return a.texture == b.texture && a.alphaCutoff == b.alphaCutoff && a.blend == b.blend &&
           a.doubleSided == b.doubleSided && a.baseColor == b.baseColor && a.emissive == b.emissive &&
           a.uvTransform == b.uvTransform;
}
}

std::vector<ModelNode> Renderer::loadGlbModel(const std::string& filepath, bool mergeStatic, ModelPhysics* physicsOut,
                                              std::vector<GlbGeometry>* cpuOut) {
    if (physicsOut) *physicsOut = ModelPhysics();
    std::vector<ModelNode> nodes;
    m_lastBounds = ModelBounds();

    cgltf_options options = {};
    cgltf_data* data = nullptr;

    cgltf_result res = cgltf_parse_file(&options, filepath.c_str(), &data);
    if (res != cgltf_result_success) {
        std::cerr << "GLB nicht lesbar: " << filepath << " -> " << gltfResultName(res) << std::endl;
        return nodes;
    }
    res = cgltf_load_buffers(&options, data, filepath.c_str());
    if (res == cgltf_result_success) res = cgltf_validate(data);
    if (res != cgltf_result_success) {
        std::cerr << "GLB fehlerhaft: " << filepath << " -> " << gltfResultName(res) << std::endl;
        cgltf_free(data);
        return nodes;
    }
#if !HAVE_STB_IMAGE
    if (data->images_count > 0) std::cerr << "Hinweis: src/stb_image.h fehlt -> keine PNG/JPG-Texturen." << std::endl;
#endif

    std::vector<uint32_t> texCache(data->textures_count, 0);

    // Sucht neben einer externen Bilddatei (wand.png) eine .dds mit gleichem Namen (wand.dds)
    auto tryDds = [&](const cgltf_image* img, int wrapS, int wrapT) -> uint32_t {
        if (!img->uri || std::strncmp(img->uri, "data:", 5) == 0) return 0;
        std::string uri = img->uri;
        cgltf_decode_uri(uri.data());
        const std::string decoded(uri.c_str());
        const size_t dot = decoded.find_last_of('.');
        if (dot == std::string::npos) return 0;
        const size_t slash = filepath.find_last_of("/\\");
        const std::string dir = (slash == std::string::npos) ? std::string() : filepath.substr(0, slash + 1);
        return loadDdsTexture(dir + decoded.substr(0, dot) + ".dds", true, wrapS, wrapT);
    };

    auto applyMaterial = [&](const cgltf_material* mat, ModelNode& n) {
        if (!mat) return;
        n.doubleSided = mat->double_sided;
        if (mat->alpha_mode == cgltf_alpha_mode_mask)  n.alphaCutoff = std::max(mat->alpha_cutoff, 0.01f);
        if (mat->alpha_mode == cgltf_alpha_mode_blend) {
            n.blend = true;
            if (settings.foliageBlendToCutout && looksLikeFoliage(mat)) {   // Laub mit Blend: als Cutout (Tiefe stimmt, keine Sortierfehler)
                n.blend = false;
                n.alphaCutoff = 0.5f;
                n.doubleSided = true;
            }
        }
        n.emissive = glm::vec3(mat->emissive_factor[0], mat->emissive_factor[1], mat->emissive_factor[2]);
        if (!mat->has_pbr_metallic_roughness) return;

        const cgltf_pbr_metallic_roughness& pbr = mat->pbr_metallic_roughness;
        n.baseColor = glm::vec4(pbr.base_color_factor[0], pbr.base_color_factor[1],
                                pbr.base_color_factor[2], pbr.base_color_factor[3]);

        const cgltf_texture_view& tv = pbr.base_color_texture;
        const cgltf_texture* t = tv.texture;
        if (!t) return;

        if (tv.has_transform) {
            const cgltf_texture_transform& tr = tv.transform;
            float c = std::cos(tr.rotation), sn = std::sin(tr.rotation);
            glm::mat3 T(1.0f), R(1.0f), S(1.0f);
            T[2] = glm::vec3(tr.offset[0], tr.offset[1], 1.0f);
            R[0] = glm::vec3(c, -sn, 0.0f);
            R[1] = glm::vec3(sn, c, 0.0f);
            S[0][0] = tr.scale[0];
            S[1][1] = tr.scale[1];
            n.uvTransform = T * R * S;
        }

        if (!t->image) {
            std::cerr << "Textur-Fehler: Material '" << (mat->name ? mat->name : "?")
                      << "' hat keine nutzbare Bildquelle (z.B. webp/ktx2/basisu-Erweiterung)." << std::endl;
            n.texture = m_missingTexture;
            return;
        }

        size_t idx = static_cast<size_t>(t - data->textures);
        if (idx < texCache.size() && texCache[idx] != 0) { n.texture = texCache[idx]; return; }

        int wrapS = 10497, wrapT = 10497;
        bool nearest = false;
        if (t->sampler) {
            wrapS = t->sampler->wrap_s ? t->sampler->wrap_s : 10497;
            wrapT = t->sampler->wrap_t ? t->sampler->wrap_t : 10497;
            nearest = (t->sampler->mag_filter == 9728);
        }

        // Komprimierte .dds neben dem Bild bevorzugen
        if (const uint32_t dds = tryDds(t->image, wrapS, wrapT)) {
            n.texture = dds;
            if (idx < texCache.size()) texCache[idx] = dds;
            return;
        }

        int w = 0, h = 0;
        unsigned char* px = loadGltfImagePixels(options, t->image, filepath, w, h);
        if (px && w > 0 && h > 0) {
            n.texture = uploadTexture(px, w, h, true, wrapS, wrapT, nearest);
            if (idx < texCache.size()) texCache[idx] = n.texture;
        } else {
            std::cerr << "Textur-Fehler: Bild '" << (t->image->name ? t->image->name : (t->image->uri ? t->image->uri : "?"))
                      << "' konnte nicht geladen werden";
#if HAVE_STB_IMAGE
            std::cerr << " (stb_image: " << (stbi_failure_reason() ? stbi_failure_reason() : "unbekannt") << ")";
#else
            std::cerr << " (stb_image.h wurde beim Kompilieren NICHT gefunden)";
#endif
            std::cerr << std::endl;
            n.texture = m_missingTexture;
        }
#if HAVE_STB_IMAGE
        if (px) stbi_image_free(px);
#endif
    };

    // Material nur einmal pro glTF-Material aufbauen
    std::unordered_map<const cgltf_material*, ModelNode> matCache;
    auto materialProto = [&](const cgltf_material* mat) -> const ModelNode* {
        auto it = matCache.find(mat);
        if (it == matCache.end()) {
            ModelNode p;
            applyMaterial(mat, p);
            it = matCache.emplace(mat, std::move(p)).first;
        }
        return &it->second;
    };

    auto buildPrimitive = [&](const cgltf_primitive& prim) -> PrimCpu {
        PrimCpu out;
        if (prim.type != cgltf_primitive_type_triangles &&
            prim.type != cgltf_primitive_type_triangle_strip &&
            prim.type != cgltf_primitive_type_triangle_fan) return out;

        int uvSet = 0;
        if (prim.material && prim.material->has_pbr_metallic_roughness) {
            const cgltf_texture_view& tv = prim.material->pbr_metallic_roughness.base_color_texture;
            uvSet = tv.texcoord;
            if (tv.has_transform && tv.transform.has_texcoord) uvSet = tv.transform.texcoord;
        }

        const cgltf_accessor *posAcc = nullptr, *normAcc = nullptr, *uvAcc = nullptr, *uvAny = nullptr;
        for (size_t a = 0; a < prim.attributes_count; ++a) {
            const cgltf_attribute& at = prim.attributes[a];
            if (at.type == cgltf_attribute_type_position) posAcc = at.data;
            else if (at.type == cgltf_attribute_type_normal) normAcc = at.data;
            else if (at.type == cgltf_attribute_type_texcoord) {
                if (!uvAny) uvAny = at.data;
                if (at.index == uvSet) uvAcc = at.data;
            }
        }
        if (!uvAcc) uvAcc = uvAny;
        if (!posAcc || posAcc->count == 0) return out;

        const size_t vcount = posAcc->count;
        std::vector<Vertex>& vertices = out.vertices;
        vertices.resize(vcount);

        // Attribute am Stueck lesen (deutlich schneller als pro Vertex ein cgltf-Aufruf)
        std::vector<float> tmp(vcount * 3);
        cgltf_accessor_unpack_floats(posAcc, tmp.data(), vcount * 3);
        glm::vec3 bmin(1e30f), bmax(-1e30f);
        for (size_t v = 0; v < vcount; ++v) {
            vertices[v].position = glm::vec3(tmp[v * 3], tmp[v * 3 + 1], tmp[v * 3 + 2]);
            bmin = glm::min(bmin, vertices[v].position);
            bmax = glm::max(bmax, vertices[v].position);
        }

        const bool haveNormals = normAcc && normAcc->count == vcount;
        if (haveNormals) {
            cgltf_accessor_unpack_floats(normAcc, tmp.data(), vcount * 3);
            for (size_t v = 0; v < vcount; ++v)
                vertices[v].normal = glm::vec3(tmp[v * 3], tmp[v * 3 + 1], tmp[v * 3 + 2]);
        } else {
            for (Vertex& vert : vertices) vert.normal = glm::vec3(0.0f);
        }

        if (uvAcc && uvAcc->count == vcount) {
            cgltf_accessor_unpack_floats(uvAcc, tmp.data(), vcount * 2);
            for (size_t v = 0; v < vcount; ++v)
                vertices[v].uv = glm::vec2(tmp[v * 2], tmp[v * 2 + 1]);
        } else {
            for (Vertex& vert : vertices) vert.uv = glm::vec2(0.0f);
        }

        std::vector<uint32_t> raw;
        if (prim.indices) {
            raw.resize(prim.indices->count);
            for (size_t i = 0; i < raw.size(); ++i)
                raw[i] = static_cast<uint32_t>(cgltf_accessor_read_index(prim.indices, i));
        } else {
            raw.resize(vcount);
            for (size_t i = 0; i < raw.size(); ++i) raw[i] = static_cast<uint32_t>(i);
        }

        std::vector<uint32_t>& indices = out.indices;
        if (prim.type == cgltf_primitive_type_triangles) {
            indices = raw;
            indices.resize(indices.size() - indices.size() % 3);
        } else if (prim.type == cgltf_primitive_type_triangle_strip) {
            for (size_t i = 2; i < raw.size(); ++i) {
                if (i % 2 == 0) { indices.push_back(raw[i - 2]); indices.push_back(raw[i - 1]); }
                else            { indices.push_back(raw[i - 1]); indices.push_back(raw[i - 2]); }
                indices.push_back(raw[i]);
            }
        } else {
            for (size_t i = 1; i + 1 < raw.size(); ++i) {
                indices.push_back(raw[0]); indices.push_back(raw[i]); indices.push_back(raw[i + 1]);
            }
        }
        if (indices.empty()) return out;

        for (uint32_t idx : indices) {
            if (idx >= vcount) return out;
        }

        if (!haveNormals) {
            for (size_t i = 0; i + 2 < indices.size(); i += 3) {
                Vertex& a = vertices[indices[i]];
                Vertex& b = vertices[indices[i + 1]];
                Vertex& c = vertices[indices[i + 2]];
                glm::vec3 fn = glm::cross(b.position - a.position, c.position - a.position);
                a.normal += fn; b.normal += fn; c.normal += fn;
            }
            for (Vertex& vert : vertices) {
                float len = glm::length(vert.normal);
                vert.normal = len > 1e-12f ? vert.normal / len : glm::vec3(0.0f, 1.0f, 0.0f);
            }
        }

        out.bmin = bmin;
        out.bmax = bmax;
        out.ok = true;
        return out;
    };

    // ---- 1. Alle Primitiven einsammeln (jede Mesh-Primitive nur einmal aufbauen) ----
    std::unordered_map<const cgltf_primitive*, PrimCpu> primCache;
    std::vector<LoadItem> items;
    size_t skipped = 0;

    // Modell-LOD vorab zuordnen: pro Node mit Mesh die Stufe aus dem eigenen Namen, dem Mesh-Namen oder dem naechsten
    // benannten Vorfahren ([Name]_LOD_0 / [Name]_LOD_1, siehe model_lod.h)
    LodGroupTable lodGroups;
    struct NodeLod { int grp = -1; int level = 0; };
    std::vector<NodeLod> nodeLod(data->nodes_count);
    for (size_t n = 0; n < data->nodes_count; ++n) {
        if (!data->nodes[n].mesh) continue;
        LodTag tag;
        int depth = 0;
        for (const cgltf_node* c = &data->nodes[n]; c && depth < 64; c = c->parent, ++depth) {
            tag = parseLodName(c->name);
            if (!tag.valid && c->mesh) tag = parseLodName(c->mesh->name);
            if (tag.valid) break;
        }
        if (tag.valid) nodeLod[n] = { lodGroups.findOrAdd(tag.base), tag.level };
    }

    for (size_t n = 0; n < data->nodes_count; ++n) {
        const cgltf_node* node = &data->nodes[n];
        const PartKind kind = partKindFromName(node->name);

        // Leerer Node (Empty) als Punktmarke: nur BOGIE_ (Position des Drehgestells)
        if (!node->mesh) {
            if (physicsOut && kind == PartKind::Bogie) {
                float em[16];
                cgltf_node_transform_world(node, em);
                const glm::mat4 ew = glm::make_mat4(em);
                PhysicsPart part;
                part.kind = kind;
                part.name = node->name ? node->name : "";
                makeObb(ew, glm::vec3(-0.5f, -0.3f, -0.5f), glm::vec3(0.5f, 0.3f, 0.5f), part);
                physicsOut->parts.push_back(std::move(part));
            }
            continue;
        }

        float m[16];
        cgltf_node_transform_world(node, m);
        const glm::mat4 world = glm::make_mat4(m);

        const bool wantPart = physicsOut && kind != PartKind::None && kind != PartKind::NoCol;
        const bool invisible = partIsInvisible(kind);   // COL_/HULL_: nur Kollision, nicht zeichnen
        glm::vec3 partMin(1e30f), partMax(-1e30f);      // lokale Bounds ueber alle Primitiven des Nodes
        std::vector<glm::vec3> partPts;

        for (size_t p = 0; p < node->mesh->primitives_count; ++p) {
            const cgltf_primitive& prim = node->mesh->primitives[p];

            auto it = primCache.find(&prim);
            if (it == primCache.end()) it = primCache.emplace(&prim, buildPrimitive(prim)).first;
            const PrimCpu& cpu = it->second;
            if (!cpu.ok) { ++skipped; continue; }

            if (wantPart) {
                partMin = glm::min(partMin, cpu.bmin);
                partMax = glm::max(partMax, cpu.bmax);
                if (kind == PartKind::Hull)
                    for (const Vertex& v : cpu.vertices) partPts.push_back(glm::vec3(world * glm::vec4(v.position, 1.0f)));
            }
            if (invisible) continue;   // nicht in Bounds und nicht in die Zeichenliste

            glm::vec3 boxMin(1e30f), boxMax(-1e30f);   // Welt-Box (im Modellraum) dieser Primitive
            for (int c = 0; c < 8; ++c) {
                glm::vec3 corner((c & 1) ? cpu.bmax.x : cpu.bmin.x,
                                 (c & 2) ? cpu.bmax.y : cpu.bmin.y,
                                 (c & 4) ? cpu.bmax.z : cpu.bmin.z);
                glm::vec3 wp = glm::vec3(world * glm::vec4(corner, 1.0f));
                boxMin = glm::min(boxMin, wp);
                boxMax = glm::max(boxMax, wp);
            }
            m_lastBounds.min = glm::min(m_lastBounds.min, boxMin);
            m_lastBounds.max = glm::max(m_lastBounds.max, boxMax);
            m_lastBounds.valid = true;

            LoadItem li{ &cpu, world, materialProto(prim.material), node->name ? node->name : "",
                         std::max(lodFromName(node->name), lodFromName(node->mesh->name)) };
            li.lodGrp = nodeLod[n].grp;
            li.lodLevel = nodeLod[n].level;
            if (li.lodGrp >= 0) {
                lodGroups.addPart(li.lodGrp, li.lodLevel, boxMin, boxMax);   // gemeinsame Kugel beider Stufen
                if (li.lodLevel == 1) {   // Blickrichtung der vereinfachten Flaeche (fuer "zur Kamera drehen")
                    const glm::mat3 nmat = glm::inverseTranspose(glm::mat3(world));
                    glm::vec2 sum(0.0f);
                    for (const Vertex& v : cpu.vertices) {
                        const glm::vec3 nw = nmat * v.normal;
                        const float len = glm::length(glm::vec2(nw.x, nw.z));
                        if (len > 1e-6f) sum += glm::vec2(nw.x, nw.z) / glm::length(nw);   // senkrechte Anteile zaehlen weniger
                    }
                    lodGroups.addFacing(li.lodGrp, sum);
                }
            }
            items.push_back(std::move(li));
        }

        if (wantPart && partMin.x <= partMax.x) {
            PhysicsPart part;
            part.kind = kind;
            part.name = node->name ? node->name : "";
            makeObb(world, partMin, partMax, part);
            if (kind == PartKind::Hull) {
                reducePoints(partPts, 256);
                part.points = std::move(partPts);
            } else if (kind == PartKind::Wheel) {
                // Achse = duennste Ausdehnung der Box, Radius = groesste der beiden anderen
                const glm::vec3 h = part.halfExtents;
                const int ai = (h.x <= h.y && h.x <= h.z) ? 0 : (h.y <= h.z ? 1 : 2);
                glm::vec3 unit(0.0f);
                unit[ai] = 1.0f;
                part.axis = glm::normalize(part.rotation * unit);
                part.width = 2.0f * h[ai];
                part.radius = std::max(h[(ai + 1) % 3], h[(ai + 2) % 3]);
            }
            physicsOut->parts.push_back(std::move(part));
        }
    }

    // LOD-Gruppen pruefen: nur vollstaendige Paare (LOD_0 + LOD_1) werden umgeschaltet. Fehlt eine Stufe, wird die Gruppe wie ein
    // normaler Node behandelt (immer gezeichnet) - so verschwindet nie ein Teil, nur weil sein Gegenstueck fehlt.
    size_t lodPairs = 0;
    std::string lodIncomplete;
    for (size_t g = 0; g < lodGroups.size(); ++g) {
        const LodGroup& lg = lodGroups[static_cast<int>(g)];
        if (lodGroups.complete(static_cast<int>(g))) ++lodPairs;
        else if (lg.has[0] || lg.has[1]) lodIncomplete += (lodIncomplete.empty() ? "" : ", ") + lg.base + (lg.has[0] ? "(nur LOD_0)" : "(nur LOD_1)");
    }
    for (LoadItem& it : items) {
        if (it.lodGrp < 0) continue;
        if (lodGroups.complete(it.lodGrp)) it.lod = 0;   // Modell-LOD ersetzt hier das alte Namens-LOD
        else it.lodGrp = -1;
    }
    if (lodPairs > 0 || !lodIncomplete.empty()) {
        std::cout << "Modell-LOD (" << filepath << "): " << lodPairs << " Gruppe(n) mit LOD_0/LOD_1";
        if (!lodIncomplete.empty()) std::cout << "; unvollstaendig (wird immer gezeichnet): " << lodIncomplete;
        std::cout << std::endl;
    }
    m_lodPairsByKey[modelKey(filepath)] = static_cast<int>(lodPairs);
    const uint32_t billId = lodPairs > 0 ? billboardIdFor(filepath) : 0;   // Schalter "LOD_1 zur Kamera drehen" dieses Modells

    if (physicsOut) {
        physicsOut->finalize();
        if (!physicsOut->empty()) {
            std::cout << "Modell-Physik (" << filepath << "): " << physicsOut->count(PartKind::Box) << " COL, "
                      << physicsOut->count(PartKind::Hull) << " HULL, " << physicsOut->count(PartKind::Bogie) << " BOGIE, "
                      << physicsOut->count(PartKind::Wheel) << " WHEEL, " << physicsOut->count(PartKind::Panto) << " PANTO";
            if (physicsOut->hasBogies) std::cout << ", Drehgestellabstand " << physicsOut->bogieSpacing << " m";
            std::cout << std::endl;
        }
    }

    // Nur CPU-Geometrie gewuenscht (zum Verformen): Node-Transform einrechnen, nichts hochladen
    if (cpuOut) {
        for (const LoadItem& it : items) {
            if (it.lodGrp >= 0 && it.lodLevel == 1) continue;   // der Code verformt die Geometrie selbst: nur die volle Stufe, nie beide
            GlbGeometry g;
            const glm::mat3 w3(it.world);
            const float det = glm::determinant(w3);
            const glm::mat3 nm = std::abs(det) > 1e-12f ? glm::inverseTranspose(w3) : w3;
            const bool flip = det < 0.0f;
            g.vertices.reserve(it.cpu->vertices.size());
            for (const Vertex& v : it.cpu->vertices) {
                Vertex t;
                t.position = glm::vec3(it.world * glm::vec4(v.position, 1.0f));
                const glm::vec3 nn = nm * v.normal;
                const float len = glm::length(nn);
                t.normal = len > 1e-12f ? nn / len : glm::vec3(0.0f, 1.0f, 0.0f);
                t.uv = v.uv;
                g.vertices.push_back(t);
            }
            g.indices.reserve(it.cpu->indices.size());
            for (size_t i = 0; i + 2 < it.cpu->indices.size(); i += 3) {
                g.indices.push_back(it.cpu->indices[i]);
                g.indices.push_back(it.cpu->indices[flip ? i + 2 : i + 1]);
                g.indices.push_back(it.cpu->indices[flip ? i + 1 : i + 2]);
            }
            g.material = *it.proto;
            g.material.name = it.name;
            cpuOut->push_back(std::move(g));
        }
        cgltf_free(data);
        return nodes;   // leer: es wurde nichts auf die GPU geladen
    }

    const size_t primCount = items.size();

    if (mergeStatic && !items.empty()) {
        // ---- 2a. Batching: gleiche Materialien pro Raumzelle zu EINEM Mesh zusammenfassen ----
        // Zellgroesse so, dass pro Zelle und Material ca. 64 Primitiven landen (Culling bleibt wirksam).
        const glm::vec3 ext = m_lastBounds.max - m_lastBounds.min;
        const int cellsPerAxis = std::clamp(static_cast<int>(std::sqrt(static_cast<double>(items.size()) / 64.0)), 1, 32);
        const float cellSize = std::max(std::max(ext.x, ext.z) / static_cast<float>(cellsPerAxis), 1e-3f) * 1.0001f;

        std::vector<const ModelNode*> mats;                       // eindeutige Materialien
        std::unordered_map<const ModelNode*, size_t> protoToMat;
        auto matOf = [&](const ModelNode* proto) -> size_t {
            auto f = protoToMat.find(proto);
            if (f != protoToMat.end()) return f->second;
            for (size_t i = 0; i < mats.size(); ++i) {
                if (sameMat(*mats[i], *proto)) { protoToMat[proto] = i; return i; }
            }
            mats.push_back(proto);
            protoToMat[proto] = mats.size() - 1;
            return mats.size() - 1;
        };

        // LOD gehoert zum Schluessel: Schienen (lod 0) und Schwellen (lod 1) sowie LOD_0 und LOD_1 (jeder Gruppe) landen nie im selben Batch
        // (Zelle, altes lod, LOD-Gruppe, LOD-Stufe)
        std::map<std::tuple<size_t, int, int, int, int, int>, BatchGroup> groups;

        for (const LoadItem& it : items) {
            const PrimCpu& c = *it.cpu;
            const size_t mi = matOf(it.proto);
            const glm::vec3 center = glm::vec3(it.world * glm::vec4((c.bmin + c.bmax) * 0.5f, 1.0f));
            const int cx = static_cast<int>(std::floor((center.x - m_lastBounds.min.x) / cellSize));
            const int cz = static_cast<int>(std::floor((center.z - m_lastBounds.min.z) / cellSize));
            BatchGroup& g = groups[std::make_tuple(mi, cx, cz, it.lod, it.lodGrp, it.lodGrp >= 0 ? it.lodLevel : 0)];

            const glm::mat3 w3(it.world);
            const float det = glm::determinant(w3);
            const glm::mat3 nm = std::abs(det) > 1e-12f ? glm::inverseTranspose(w3) : w3;
            const bool flip = det < 0.0f;     // gespiegelte Nodes: Dreiecks-Umlaufsinn umdrehen

            const uint32_t base = static_cast<uint32_t>(g.vertices.size());
            g.vertices.reserve(g.vertices.size() + c.vertices.size());
            for (const Vertex& v : c.vertices) {
                Vertex t;
                t.position = glm::vec3(it.world * glm::vec4(v.position, 1.0f));
                glm::vec3 nn = nm * v.normal;
                const float len = glm::length(nn);
                t.normal = len > 1e-12f ? nn / len : glm::vec3(0.0f, 1.0f, 0.0f);
                t.uv = v.uv;
                g.bmin = glm::min(g.bmin, t.position);
                g.bmax = glm::max(g.bmax, t.position);
                g.vertices.push_back(t);
            }
            g.indices.reserve(g.indices.size() + c.indices.size());
            for (size_t i = 0; i + 2 < c.indices.size(); i += 3) {
                g.indices.push_back(base + c.indices[i]);
                g.indices.push_back(base + c.indices[flip ? i + 2 : i + 1]);
                g.indices.push_back(base + c.indices[flip ? i + 1 : i + 2]);
            }
        }

        for (auto& kv : groups) {
            BatchGroup& g = kv.second;
            if (g.indices.empty()) continue;
            ModelNode mn = *mats[std::get<0>(kv.first)];     // Materialfelder uebernehmen
            mn.meshId = uploadMesh(g.vertices, g.indices);
            mn.lod = static_cast<uint8_t>(std::get<3>(kv.first));
            const int grp = std::get<4>(kv.first);
            if (grp >= 0) {
                const LodGroup& lg = lodGroups[grp];
                mn.lodGroup  = static_cast<uint32_t>(grp) + 1u;
                mn.lodLevel  = static_cast<uint8_t>(std::get<5>(kv.first));
                mn.lodCenter = lg.center();
                mn.lodRadius = lg.radius();
                if (mn.lodLevel == 1) { mn.lodFacing = lg.facing(); mn.lodBaseY = lg.baseY(); mn.lodBillboardId = billId; }
                mn.name = "batch_" + lg.base + (mn.lodLevel == 0 ? "_lod0" : "_lod1");
            } else {
                mn.name = mn.lod >= 1 ? "batch_lod1" : "batch";
            }
            mn.localMin = g.bmin;
            mn.localMax = g.bmax;
            mn.setTransform(glm::mat4(1.0f));
            nodes.push_back(std::move(mn));
        }
    } else {
        // ---- 2b. Ohne Batching: jede Primitive einzeln (Mesh wird bei Instanzen geteilt) ----
        std::unordered_map<const PrimCpu*, uint32_t> gpuCache;
        for (const LoadItem& it : items) {
            auto f = gpuCache.find(it.cpu);
            if (f == gpuCache.end()) f = gpuCache.emplace(it.cpu, uploadMesh(it.cpu->vertices, it.cpu->indices)).first;

            ModelNode mn = *it.proto;
            mn.meshId = f->second;
            mn.setTransform(it.world);
            mn.name = it.name;
            mn.lod = static_cast<uint8_t>(it.lod);
            if (it.lodGrp >= 0) {
                const LodGroup& lg = lodGroups[it.lodGrp];
                mn.lodGroup  = static_cast<uint32_t>(it.lodGrp) + 1u;
                mn.lodLevel  = static_cast<uint8_t>(it.lodLevel);
                mn.lodCenter = lg.center();
                mn.lodRadius = lg.radius();
                if (mn.lodLevel == 1) { mn.lodFacing = lg.facing(); mn.lodBaseY = lg.baseY(); mn.lodBillboardId = billId; }
            }
            mn.localMin = it.cpu->bmin;
            mn.localMax = it.cpu->bmax;
            nodes.push_back(std::move(mn));
        }
    }

    cgltf_free(data);

    // Sortieren: Opakes zuerst, dann Alpha-Test (eigener Shader), Seitigkeit, Textur, Mesh.
    // So bleiben Programm-, Textur-, Cull- und VAO-Wechsel beim Zeichnen minimal.
    std::stable_sort(nodes.begin(), nodes.end(), [](const ModelNode& a, const ModelNode& b) {
        return std::make_tuple(a.blend, a.alphaCutoff > 0.0f, a.doubleSided, a.texture, a.meshId) <
               std::make_tuple(b.blend, b.alphaCutoff > 0.0f, b.doubleSided, b.texture, b.meshId);
    });

    std::cout << "Modell geladen: " << primCount << " Primitive(n) -> " << nodes.size()
              << (mergeStatic ? " Batch(es)" : " Draw-Eintraege") << std::endl;
    if (skipped > 0)
        std::cerr << "Hinweis: " << skipped << " Primitive(n) in " << filepath << " uebersprungen." << std::endl;
    return nodes;
}

bool Renderer::loadGlbGeometry(const std::string& filepath, std::vector<GlbGeometry>& out) {
    out.clear();
    loadGlbModel(filepath, false, nullptr, &out);
    return !out.empty();
}