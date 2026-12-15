#include "solar_system.h"
#include <algorithm>
#include <cstring>

namespace {

constexpr float kPi = 3.14159265359f;

float Length(const Vec3& v) {
    return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

void Mat4Identity(float* m) {
    std::memset(m, 0, 16 * sizeof(float));
    m[0] = m[5] = m[10] = m[15] = 1.0f;
}

void Mat4Multiply(float* out, const float* a, const float* b) {
    float r[16];
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            r[col * 4 + row] =
                a[0 * 4 + row] * b[col * 4 + 0] +
                a[1 * 4 + row] * b[col * 4 + 1] +
                a[2 * 4 + row] * b[col * 4 + 2] +
                a[3 * 4 + row] * b[col * 4 + 3];
        }
    }
    std::memcpy(out, r, sizeof(r));
}

void Mat4Translate(float* m, const Vec3& t) {
    Mat4Identity(m);
    m[12] = t.x;
    m[13] = t.y;
    m[14] = t.z;
}

void Mat4Scale(float* m, float s) {
    Mat4Identity(m);
    m[0] = m[5] = m[10] = s;
}

void Mat4RotateY(float* m, float rad) {
    Mat4Identity(m);
    float c = std::cos(rad), s = std::sin(rad);
    m[0] = c;  m[8] = s;
    m[2] = -s; m[10] = c;
}

void Mat4RotateZ(float* m, float rad) {
    Mat4Identity(m);
    float c = std::cos(rad), s = std::sin(rad);
    m[0] = c; m[4] = -s;
    m[1] = s; m[5] = c;
}

void Mat4FromQuat(float* m, const Quat& q) {
    Mat4Identity(m);
    float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
    float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;

    m[0] = 1.0f - 2.0f * (yy + zz);
    m[1] = 2.0f * (xy + wz);
    m[2] = 2.0f * (xz - wy);

    m[4] = 2.0f * (xy - wz);
    m[5] = 1.0f - 2.0f * (xx + zz);
    m[6] = 2.0f * (yz + wx);

    m[8] = 2.0f * (xz + wy);
    m[9] = 2.0f * (yz - wx);
    m[10] = 1.0f - 2.0f * (xx + yy);
}

Quat QuatConjugate(const Quat& q) {
    return {-q.x, -q.y, -q.z, q.w};
}

Quat QuatMul(const Quat& a, const Quat& b) {
    return {
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z
    };
}

GLuint CompileShader(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    return s;
}

GLuint CreateProgram(const char* vs, const char* fs) {
    GLuint v = CompileShader(GL_VERTEX_SHADER, vs);
    GLuint f = CompileShader(GL_FRAGMENT_SHADER, fs);
    GLuint p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    return p;
}

const char* kCommonVS = R"(#version 300 es
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUv;

uniform mat4 uMVP;
uniform mat4 uModel;

out vec3 vWorldPos;
out vec3 vWorldNormal;
out vec2 vUv;
out vec3 vLocalPos;

void main() {
    vec4 wp = uModel * vec4(aPos, 1.0);
    vWorldPos = wp.xyz;
    vWorldNormal = mat3(uModel) * aNormal;
    vUv = aUv;
    vLocalPos = aPos;
    gl_Position = uMVP * vec4(aPos, 1.0);
}
)";

const char* kSunFS = R"(#version 300 es
precision mediump float;
in vec3 vLocalPos;
in vec2 vUv;
uniform float uTime;
out vec4 FragColor;

void main() {
    float n = sin(vLocalPos.x * 8.0 + uTime * 2.0) *
              cos(vLocalPos.y * 8.0 - uTime * 1.5) *
              sin(vLocalPos.z * 8.0 + uTime * 1.2);
    vec3 core = vec3(1.0, 0.85, 0.35);
    vec3 flare = vec3(1.0, 0.38, 0.05);
    vec3 col = mix(flare, core, 0.55 + 0.45 * n);
    FragColor = vec4(col, 1.0);
}
)";

const char* kPlanetFS = R"(#version 300 es
precision mediump float;
in vec3 vWorldPos;
in vec3 vWorldNormal;
in vec2 vUv;
in vec3 vLocalPos;

uniform vec3 uSunPos;
uniform int uType;
uniform float uTime;

out vec4 FragColor;

float hash(vec3 p) {
    p = fract(p * 0.3183099 + vec3(0.1, 0.2, 0.3));
    p *= 17.0;
    return fract(p.x * p.y * p.z * (p.x + p.y + p.z));
}

float noise(vec3 x) {
    vec3 i = floor(x);
    vec3 f = fract(x);
    f = f * f * (3.0 - 2.0 * f);
    return mix(
        mix(mix(hash(i + vec3(0,0,0)), hash(i + vec3(1,0,0)), f.x),
            mix(hash(i + vec3(0,1,0)), hash(i + vec3(1,1,0)), f.x), f.y),
        mix(mix(hash(i + vec3(0,0,1)), hash(i + vec3(1,0,1)), f.x),
            mix(hash(i + vec3(0,1,1)), hash(i + vec3(1,1,1)), f.x), f.y), f.z);
}

void main() {
    vec3 N = normalize(vWorldNormal);
    vec3 L = normalize(uSunPos - vWorldPos);
    float diff = max(dot(N, L), 0.0);
    float ambient = 0.08;

    vec3 baseCol = vec3(0.7);
    float n = noise(vLocalPos * 4.5);
    float lat = vLocalPos.y;

    if (uType == 1) { // Mercury
        baseCol = mix(vec3(0.45, 0.43, 0.41), vec3(0.68, 0.65, 0.62), n);
    } else if (uType == 2) { // Venus
        float swirl = noise(vLocalPos * 3.0 + vec3(0.0, uTime * 0.05, 0.0));
        baseCol = mix(vec3(0.78, 0.58, 0.32), vec3(0.95, 0.82, 0.58), swirl);
    } else if (uType == 3) { // Earth
        float cont = noise(vLocalPos * 3.6);
        vec3 ocean = vec3(0.08, 0.28, 0.65);
        vec3 land = mix(vec3(0.16, 0.48, 0.20), vec3(0.55, 0.48, 0.32), noise(vLocalPos * 8.0));
        baseCol = cont > 0.52 ? land : ocean;
        float ice = smoothstep(0.78, 0.92, abs(lat));
        baseCol = mix(baseCol, vec3(0.95, 0.97, 1.0), ice);
    } else if (uType == 4) { // Mars
        baseCol = mix(vec3(0.65, 0.24, 0.14), vec3(0.86, 0.44, 0.24), n);
        float ice = smoothstep(0.85, 0.96, abs(lat));
        baseCol = mix(baseCol, vec3(0.95), ice);
    } else if (uType == 5) { // Jupiter
        float band = 0.5 + 0.5 * sin(lat * 18.0 + n * 2.5);
        baseCol = mix(vec3(0.68, 0.48, 0.34), vec3(0.92, 0.84, 0.72), band);
    } else if (uType == 6) { // Saturn
        float band = 0.5 + 0.5 * sin(lat * 14.0 + n * 1.2);
        baseCol = mix(vec3(0.76, 0.66, 0.45), vec3(0.92, 0.85, 0.66), band);
    } else if (uType == 7) { // Uranus
        baseCol = mix(vec3(0.45, 0.82, 0.88), vec3(0.62, 0.90, 0.94), n * 0.4);
    } else if (uType == 8) { // Neptune
        baseCol = mix(vec3(0.12, 0.26, 0.78), vec3(0.24, 0.46, 0.95), n * 0.6);
    }

    vec3 lit = baseCol * (ambient + diff * 1.15);
    FragColor = vec4(lit, 1.0);
}
)";

const char* kRingFS = R"(#version 300 es
precision mediump float;
in vec2 vUv;
in vec3 vWorldPos;
uniform vec3 uSunPos;
uniform vec4 uColor;
out vec4 FragColor;

void main() {
    float r = vUv.x;
    float bands = 0.75 + 0.25 * sin(r * 45.0);
    FragColor = vec4(uColor.rgb * bands, uColor.a);
}
)";

const char* kLineVS = R"(#version 300 es
layout(location = 0) in vec3 aPos;
uniform mat4 uMVP;
void main() {
    gl_Position = uMVP * vec4(aPos, 1.0);
}
)";

const char* kLineFS = R"(#version 300 es
precision mediump float;
uniform vec4 uColor;
out vec4 FragColor;
void main() {
    FragColor = uColor;
}
)";

} // namespace

void SolarSystem::InitGL() {
    planetProgram_ = CreateProgram(kCommonVS, kPlanetFS);
    sunProgram_ = CreateProgram(kCommonVS, kSunFS);
    ringProgram_ = CreateProgram(kCommonVS, kRingFS);
    lineProgram_ = CreateProgram(kLineVS, kLineFS);

    CreateSphereMesh(24, 36);
    CreateRingMesh(64);
    CreateOrbitMesh(96);

    planets_ = {
        {"Солнце",  0, 0.16f, 0.00f, 0.00f,  0.15f,   7.25f, 0.0f, 0.0f, false, 0.0f, 0.0f},
        {"Меркурий",1, 0.028f,0.32f, 0.85f,  0.10f,   0.03f, 0.4f, 0.0f, false, 0.0f, 0.0f},
        {"Венера",  2, 0.042f,0.46f, 0.62f, -0.08f, 177.4f, 1.7f, 0.0f, false, 0.0f, 0.0f},
        {"Земля",   3, 0.046f,0.64f, 0.48f,  1.20f,  23.4f, 3.1f, 0.0f, false, 0.0f, 0.0f},
        {"Марс",    4, 0.035f,0.82f, 0.36f,  1.15f,  25.2f, 4.5f, 0.0f, false, 0.0f, 0.0f},
        {"Юпитер",  5, 0.095f,1.10f, 0.22f,  2.40f,   3.1f, 0.9f, 0.0f, false, 0.0f, 0.0f},
        {"Сатурн",  6, 0.082f,1.42f, 0.16f,  2.20f,  26.7f, 2.5f, 0.0f, true,  1.35f, 2.25f},
        {"Уран",    7, 0.058f,1.72f, 0.11f, -1.50f,  97.8f, 5.2f, 0.0f, true,  1.25f, 1.50f},
        {"Нептун",  8, 0.056f,1.98f, 0.08f,  1.60f,  28.3f, 3.9f, 0.0f, false, 0.0f, 0.0f},
    };

    for (auto& p : planets_) {
        p.currentPos = {
            sunCenter_.x + p.orbitRadius * std::cos(p.orbitAngle),
            sunCenter_.y,
            sunCenter_.z + p.orbitRadius * std::sin(p.orbitAngle)
        };
    }
}

void SolarSystem::Update(float dt, const std::array<HandInput, 2>& hands, bool togglePause, bool cycleSpeed) {
    if (togglePause) paused_ = !paused_;
    if (cycleSpeed) speedMode_ = (speedMode_ + 1) % 3;

    float speedMult = paused_ ? 0.0f : (speedMode_ == 0 ? 1.0f : (speedMode_ == 1 ? 3.0f : 0.25f));
    time_ += dt * speedMult;

    for (auto& p : planets_) {
        p.orbitAngle += p.orbitSpeed * dt * speedMult;
        p.spinAngle += p.rotationSpeed * dt * (paused_ ? 0.0f : 1.0f);

        Vec3 targetOrbitPos{
            sunCenter_.x + p.orbitRadius * std::cos(p.orbitAngle),
            sunCenter_.y,
            sunCenter_.z + p.orbitRadius * std::sin(p.orbitAngle)
        };

        // Check grab release
        if (p.grabbedByHand != -1) {
            const auto& h = hands[p.grabbedByHand];
            if (!h.active || !h.grabPressed || h.grabJustReleased) {
                p.grabbedByHand = -1;
                p.returnBlend = 1.0f;
            } else {
                p.currentPos = h.pos + p.grabOffset;
                p.manualRotOffset = QuatMul(h.rot, QuatConjugate(p.grabStartHandRot));
            }
        } else {
            // Check new grab
            for (int hi = 0; hi < 2; ++hi) {
                const auto& h = hands[hi];
                if (h.active && h.grabJustPressed) {
                    float dist = Length(h.pos - p.currentPos);
                    if (dist <= p.radius + 0.14f) {
                        p.grabbedByHand = hi;
                        p.grabOffset = p.currentPos - h.pos;
                        p.grabStartHandRot = h.rot;
                        p.manualRotOffset = {0, 0, 0, 1};
                        p.returnBlend = 0.0f;
                        break;
                    }
                }
            }
        }

        // Smoothly return to orbit after release
        if (p.grabbedByHand == -1) {
            if (p.returnBlend > 0.001f) {
                float alpha = std::min(1.0f, dt * 3.5f);
                p.currentPos = p.currentPos * (1.0f - alpha) + targetOrbitPos * alpha;
                if (Length(p.currentPos - targetOrbitPos) < 0.003f) {
                    p.returnBlend = 0.0f;
                    p.currentPos = targetOrbitPos;
                }
            } else {
                p.currentPos = targetOrbitPos;
            }
        }
    }
}

void SolarSystem::Render(const float* viewProjMatrix, const std::array<HandInput, 2>& hands) {
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    // 1. Render orbital paths
    glUseProgram(lineProgram_);
    glBindVertexArray(orbitVao_);
    for (const auto& p : planets_) {
        if (p.orbitRadius <= 0.01f) continue;
        float t[16], s[16], model[16], mvp[16];
        Mat4Translate(t, sunCenter_);
        Mat4Scale(s, p.orbitRadius);
        Mat4Multiply(model, t, s);
        Mat4Multiply(mvp, viewProjMatrix, model);
        glUniformMatrix4fv(glGetUniformLocation(lineProgram_, "uMVP"), 1, GL_FALSE, mvp);
        glUniform4f(glGetUniformLocation(lineProgram_, "uColor"), 0.55f, 0.70f, 1.0f, 0.28f);
        glDrawArrays(GL_LINE_LOOP, 0, orbitVertexCount_);
    }

    // 2. Render Sun & Planets
    glBindVertexArray(sphereVao_);
    for (const auto& p : planets_) {
        float t[16], tilt[16], spin[16], scale[16], handRot[16];
        float tmp1[16], tmp2[16], model[16], mvp[16];

        Mat4Translate(t, p.currentPos);
        Mat4RotateZ(tilt, p.axialTiltDeg * kPi / 180.0f);
        Mat4RotateY(spin, p.spinAngle);
        Mat4Scale(scale, p.radius);

        if (p.grabbedByHand != -1) {
            Mat4FromQuat(handRot, p.manualRotOffset);
            Mat4Multiply(tmp1, t, handRot);
        } else {
            std::memcpy(tmp1, t, sizeof(tmp1));
        }

        Mat4Multiply(tmp2, tmp1, tilt);
        Mat4Multiply(tmp1, tmp2, spin);
        Mat4Multiply(model, tmp1, scale);
        Mat4Multiply(mvp, viewProjMatrix, model);

        if (p.typeId == 0) {
            glUseProgram(sunProgram_);
            glUniformMatrix4fv(glGetUniformLocation(sunProgram_, "uMVP"), 1, GL_FALSE, mvp);
            glUniformMatrix4fv(glGetUniformLocation(sunProgram_, "uModel"), 1, GL_FALSE, model);
            glUniform1f(glGetUniformLocation(sunProgram_, "uTime"), time_);
        } else {
            glUseProgram(planetProgram_);
            glUniformMatrix4fv(glGetUniformLocation(planetProgram_, "uMVP"), 1, GL_FALSE, mvp);
            glUniformMatrix4fv(glGetUniformLocation(planetProgram_, "uModel"), 1, GL_FALSE, model);
            glUniform3f(glGetUniformLocation(planetProgram_, "uSunPos"), sunCenter_.x, sunCenter_.y, sunCenter_.z);
            glUniform1i(glGetUniformLocation(planetProgram_, "uType"), p.typeId);
            glUniform1f(glGetUniformLocation(planetProgram_, "uTime"), time_);
        }
        glDrawElements(GL_TRIANGLES, sphereIndexCount_, GL_UNSIGNED_SHORT, nullptr);

        // Rings for Saturn & Uranus
        if (p.hasRings) {
            glUseProgram(ringProgram_);
            glBindVertexArray(ringVao_);
            Mat4Scale(scale, p.radius * p.ringOuter);
            Mat4Multiply(model, tmp2, scale);
            Mat4Multiply(mvp, viewProjMatrix, model);
            glUniformMatrix4fv(glGetUniformLocation(ringProgram_, "uMVP"), 1, GL_FALSE, mvp);
            glUniformMatrix4fv(glGetUniformLocation(ringProgram_, "uModel"), 1, GL_FALSE, model);
            if (p.typeId == 6) {
                glUniform4f(glGetUniformLocation(ringProgram_, "uColor"), 0.85f, 0.78f, 0.62f, 0.72f);
            } else {
                glUniform4f(glGetUniformLocation(ringProgram_, "uColor"), 0.62f, 0.85f, 0.90f, 0.38f);
            }
            glDrawElements(GL_TRIANGLES, ringIndexCount_, GL_UNSIGNED_SHORT, nullptr);
            glBindVertexArray(sphereVao_);
        }
    }

    // 3. Render subtle hand/controller cursors
    glUseProgram(lineProgram_);
    for (const auto& h : hands) {
        if (!h.active) continue;
        float t[16], s[16], model[16], mvp[16];
        Mat4Translate(t, h.pos);
        Mat4Scale(s, h.grabPressed ? 0.022f : 0.015f);
        Mat4Multiply(model, t, s);
        Mat4Multiply(mvp, viewProjMatrix, model);
        glUniformMatrix4fv(glGetUniformLocation(lineProgram_, "uMVP"), 1, GL_FALSE, mvp);
        glUniform4f(glGetUniformLocation(lineProgram_, "uColor"),
                    h.grabPressed ? 0.35f : 0.85f,
                    h.grabPressed ? 1.0f : 0.90f,
                    1.0f, 0.85f);
        glDrawElements(GL_TRIANGLES, sphereIndexCount_, GL_UNSIGNED_SHORT, nullptr);
    }
}

void SolarSystem::ShutdownGL() {
    if (planetProgram_) glDeleteProgram(planetProgram_);
    if (sunProgram_) glDeleteProgram(sunProgram_);
    if (ringProgram_) glDeleteProgram(ringProgram_);
    if (lineProgram_) glDeleteProgram(lineProgram_);
}

void SolarSystem::CreateSphereMesh(int stacks, int slices) {
    struct Vertex { float px, py, pz, nx, ny, nz, u, v; };
    std::vector<Vertex> verts;
    std::vector<uint16_t> idx;

    for (int i = 0; i <= stacks; ++i) {
        float v = static_cast<float>(i) / stacks;
        float phi = v * kPi;
        for (int j = 0; j <= slices; ++j) {
            float u = static_cast<float>(j) / slices;
            float theta = u * 2.0f * kPi;
            float x = std::sin(phi) * std::cos(theta);
            float y = std::cos(phi);
            float z = std::sin(phi) * std::sin(theta);
            verts.push_back({x, y, z, x, y, z, u, v});
        }
    }
    for (int i = 0; i < stacks; ++i) {
        for (int j = 0; j < slices; ++j) {
            uint16_t a = i * (slices + 1) + j;
            uint16_t b = a + slices + 1;
            idx.push_back(a); idx.push_back(b); idx.push_back(a + 1);
            idx.push_back(b); idx.push_back(b + 1); idx.push_back(a + 1);
        }
    }
    sphereIndexCount_ = static_cast<GLsizei>(idx.size());

    glGenVertexArrays(1, &sphereVao_);
    glBindVertexArray(sphereVao_);
    glGenBuffers(1, &sphereVbo_);
    glBindBuffer(GL_ARRAY_BUFFER, sphereVbo_);
    glBufferData(GL_ARRAY_BUFFER, verts.size() * sizeof(Vertex), verts.data(), GL_STATIC_DRAW);
    glGenBuffers(1, &sphereIbo_);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, sphereIbo_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, idx.size() * sizeof(uint16_t), idx.data(), GL_STATIC_DRAW);

    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)(3 * sizeof(float)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)(6 * sizeof(float)));
}

void SolarSystem::CreateRingMesh(int segments) {
    struct Vertex { float px, py, pz, nx, ny, nz, u, v; };
    std::vector<Vertex> verts;
    std::vector<uint16_t> idx;
    float inner = 0.6f, outer = 1.0f;

    for (int i = 0; i <= segments; ++i) {
        float u = static_cast<float>(i) / segments;
        float a = u * 2.0f * kPi;
        float c = std::cos(a), s = std::sin(a);
        verts.push_back({inner * c, 0.0f, inner * s, 0.0f, 1.0f, 0.0f, 0.0f, u});
        verts.push_back({outer * c, 0.0f, outer * s, 0.0f, 1.0f, 0.0f, 1.0f, u});
    }
    for (int i = 0; i < segments; ++i) {
        uint16_t a = i * 2;
        idx.push_back(a); idx.push_back(a + 1); idx.push_back(a + 2);
        idx.push_back(a + 1); idx.push_back(a + 3); idx.push_back(a + 2);
    }
    ringIndexCount_ = static_cast<GLsizei>(idx.size());

    glGenVertexArrays(1, &ringVao_);
    glBindVertexArray(ringVao_);
    glGenBuffers(1, &ringVbo_);
    glBindBuffer(GL_ARRAY_BUFFER, ringVbo_);
    glBufferData(GL_ARRAY_BUFFER, verts.size() * sizeof(Vertex), verts.data(), GL_STATIC_DRAW);
    glGenBuffers(1, &ringIbo_);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ringIbo_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, idx.size() * sizeof(uint16_t), idx.data(), GL_STATIC_DRAW);

    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)(3 * sizeof(float)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), (void*)(6 * sizeof(float)));
}

void SolarSystem::CreateOrbitMesh(int segments) {
    std::vector<float> pts;
    for (int i = 0; i < segments; ++i) {
        float a = (static_cast<float>(i) / segments) * 2.0f * kPi;
        pts.push_back(std::cos(a));
        pts.push_back(0.0f);
        pts.push_back(std::sin(a));
    }
    orbitVertexCount_ = segments;
    glGenVertexArrays(1, &orbitVao_);
    glBindVertexArray(orbitVao_);
    glGenBuffers(1, &orbitVbo_);
    glBindBuffer(GL_ARRAY_BUFFER, orbitVbo_);
    glBufferData(GL_ARRAY_BUFFER, pts.size() * sizeof(float), pts.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void*)0);
}
