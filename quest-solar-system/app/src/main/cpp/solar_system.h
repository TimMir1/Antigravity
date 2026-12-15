#pragma once

#include <GLES3/gl3.h>
#include <array>
#include <cmath>
#include <vector>

struct Vec3 {
    float x = 0, y = 0, z = 0;
    Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
};

struct Quat {
    float x = 0, y = 0, z = 0, w = 1;
};

struct HandInput {
    bool active = false;
    Vec3 pos{};
    Quat rot{};
    bool grabPressed = false;
    bool grabJustPressed = false;
    bool grabJustReleased = false;
};

struct Planet {
    const char* name;
    int typeId; // 0=Sun, 1=Mercury, 2=Venus, 3=Earth, 4=Mars, 5=Jupiter, 6=Saturn, 7=Uranus, 8=Neptune
    float radius;
    float orbitRadius;
    float orbitSpeed;     // rad/s
    float rotationSpeed;  // rad/s (negative = retrograde)
    float axialTiltDeg;
    float orbitAngle;
    float spinAngle;
    bool hasRings;
    float ringInner;
    float ringOuter;

    // Runtime state
    Vec3 currentPos{};
    Vec3 grabOffset{};
    int grabbedByHand = -1; // -1 = none, 0 = left, 1 = right
    float returnBlend = 0.0f; // 0 = on orbit, >0 = returning
    Quat manualRotOffset{0, 0, 0, 1};
    Quat grabStartHandRot{0, 0, 0, 1};
};

class SolarSystem {
public:
    void InitGL();
    void Update(float dt, const std::array<HandInput, 2>& hands, bool togglePause, bool cycleSpeed);
    void Render(const float* viewProjMatrix, const std::array<HandInput, 2>& hands);
    void ShutdownGL();

private:
    void CreateSphereMesh(int stacks, int slices);
    void CreateRingMesh(int segments);
    void CreateOrbitMesh(int segments);

    GLuint planetProgram_ = 0;
    GLuint sunProgram_ = 0;
    GLuint ringProgram_ = 0;
    GLuint lineProgram_ = 0;

    GLuint sphereVao_ = 0, sphereVbo_ = 0, sphereIbo_ = 0;
    GLsizei sphereIndexCount_ = 0;

    GLuint ringVao_ = 0, ringVbo_ = 0, ringIbo_ = 0;
    GLsizei ringIndexCount_ = 0;

    GLuint orbitVao_ = 0, orbitVbo_ = 0;
    GLsizei orbitVertexCount_ = 0;

    Vec3 sunCenter_{0.0f, 1.30f, -1.50f};
    std::vector<Planet> planets_;
    bool paused_ = false;
    int speedMode_ = 0; // 0=1x, 1=3x, 2=0.25x
    float time_ = 0.0f;
};
