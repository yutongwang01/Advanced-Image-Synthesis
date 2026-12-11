
/*
 * Final Project - Extension 9: Brushed Metal
 * Procedural aluminum panels with UV coordinates.
 */

#include "rt.h"
#include "final.h"
#include <cmath>

static void drawPanel(float x, float roughness)
{
    RtMaterial metal = {};

    metal.specular[0] = 0.91f;
    metal.specular[1] = 0.92f;
    metal.specular[2] = 0.93f;

    metal.metallic = 1.0f;
    metal.roughness = roughness;
    metal.transmission = 0.0f;
    metal.ior = 1.5f;

    rtMaterial(&metal);

    RtPoint P[4] = {
        {x - 1.45f, -1.5f, 0.0f},
        {x + 1.45f, -1.5f, 0.0f},
        {x + 1.45f,  1.5f, 0.0f},
        {x - 1.45f,  1.5f, 0.0f}
    };

    RtNormal N[4] = {
        {0, 0, 1},
        {0, 0, 1},
        {0, 0, 1},
        {0, 0, 1}
    };

    RtFloat st[8] = {
        0, 1,
        1, 1,
        1, 0,
        0, 0
    };

    RtInt indices[6] = {
        0, 1, 2,
        0, 2, 3
    };

    rtTriangleMesh(4, P, N, st, NULL,
                   2, indices);
}

static void drawLamp(float x, float y, float z)
{
    RtMaterial lamp = {};
    lamp.emission[0] = 65.0f;
    lamp.emission[1] = 65.0f;
    lamp.emission[2] = 65.0f;

    rtMaterial(&lamp);

    rtTransformBegin();
    rtTranslate(x, y, z);
    rtSphere(0.11f);
    rtTransformEnd();
}


// Rounded rectangle perimeter, counterclockwise viewed from +Z.
namespace {
constexpr int cornerSamples = 8;
constexpr int ringCount = 4 * cornerSamples;
constexpr float pi = 3.14159265358979323846f;

void roundedRing(RtPoint *P, float x, float halfW, float halfH,
                 float radius, float z)
{
    const float cx[4] = {halfW-radius, -halfW+radius,
                         -halfW+radius, halfW-radius};
    const float cy[4] = {halfH-radius, halfH-radius,
                         -halfH+radius, -halfH+radius};
    for (int c = 0; c < 4; ++c) {
        for (int k = 0; k < cornerSamples; ++k) {
            const float a = (c + float(k)/(cornerSamples-1)) * pi/2;
            const int i = c * cornerSamples + k;
            P[i][0] = x + cx[c] + radius * std::cos(a);
            P[i][1] = cy[c] + radius * std::sin(a);
            P[i][2] = z;
        }
    }
}

void studioMaterial(float r, float g, float b, float roughness, bool metal)
{
    RtMaterial m = {};
    m.ior = 1.5f;
    m.roughness = roughness;
    m.metallic = metal ? 1.0f : 0.0f;
    m.albedo[0] = r; m.albedo[1] = g; m.albedo[2] = b;
    m.specular[0] = metal ? r : 0.04f;
    m.specular[1] = metal ? g : 0.04f;
    m.specular[2] = metal ? b : 0.04f;
    rtMaterial(&m);
}

// The top is a planar UV-mapped mesh; U always follows world +X.
void drawRoundedFace(float x, float roughness)
{
    studioMaterial(0.91f, 0.92f, 0.93f, roughness, true);
    RtPoint P[ringCount+1] = {};
    RtNormal N[ringCount+1] = {};
    RtFloat st[2*(ringCount+1)] = {};
    RtInt indices[3*ringCount] = {};
    P[0][0] = x;
    roundedRing(P+1, x, 1.45f, 1.5f, 0.16f, 0.0f);
    for (int i = 0; i <= ringCount; ++i) {
        N[i][2] = 1.0f;
        st[2*i] = 0.5f + (P[i][0]-x)/2.9f;
        st[2*i+1] = 0.5f - P[i][1]/3.0f;
    }
    for (int i = 0; i < ringCount; ++i) {
        indices[3*i] = 0;
        indices[3*i+1] = 1+i;
        indices[3*i+2] = 1+(i+1)%ringCount;
    }
    rtTriangleMesh(ringCount+1, P, N, st, NULL, ringCount, indices);
}

// Bevel and side wall, drawn before enabling the extension.
void drawPanelBody(float x)
{
    studioMaterial(0.65f, 0.70f, 0.76f, 0.27f, true);
    RtPoint P[3*ringCount];
    RtInt indices[12*ringCount];
    roundedRing(P, x, 1.45f, 1.5f, 0.16f, 0.0f);
    roundedRing(P+ringCount, x, 1.56f, 1.61f, 0.27f, -0.12f);
    roundedRing(P+2*ringCount, x, 1.56f, 1.61f, 0.27f, -0.30f);
    int k = 0;
    for (int layer = 0; layer < 2; ++layer) {
        for (int i = 0; i < ringCount; ++i) {
            const int j = (i+1)%ringCount;
            const int a = layer*ringCount+i;
            const int b = (layer+1)*ringCount+i;
            const int c = (layer+1)*ringCount+j;
            const int d = layer*ringCount+j;
            indices[k++] = a; indices[k++] = b; indices[k++] = c;
            indices[k++] = a; indices[k++] = c; indices[k++] = d;
        }
    }
    rtTriangleMesh(3*ringCount, P, NULL, NULL, NULL, 4*ringCount, indices);

    // Close the back with outward-facing (-Z) triangles.
    RtPoint back[ringCount+1] = {};
    RtInt backIndices[3*ringCount];
    back[0][0] = x; back[0][2] = -0.30f;
    roundedRing(back+1, x, 1.56f, 1.61f, 0.27f, -0.30f);
    for (int i = 0; i < ringCount; ++i) {
        backIndices[3*i] = 0;
        backIndices[3*i+1] = 1+(i+1)%ringCount;
        backIndices[3*i+2] = 1+i;
    }
    rtTriangleMesh(ringCount+1, back, NULL, NULL, NULL, ringCount, backIndices);
}

void drawStudioBackdrop()
{
    studioMaterial(0.13f, 0.16f, 0.20f, 0.8f, false);
    RtPoint P[4] = {{-7,-5,-0.42f},{7,-5,-0.42f},
                    {7,5,-0.42f},{-7,5,-0.42f}};
    RtInt triangles[6] = {0,1,2,0,2,3};
    rtTriangleMesh(4, P, NULL, NULL, NULL, 2, triangles);
}

void drawStudioLamp(float x, float y, float z, float radius, float intensity)
{
    RtMaterial m = {};
    m.emission[0] = intensity;
    m.emission[1] = intensity;
    m.emission[2] = intensity;
    rtMaterial(&m);
    rtTransformBegin();
    rtTranslate(x, y, z);
    rtSphere(radius);
    rtTransformEnd();
}
} // namespace

void MyScene(void)
{
    rtBegin();

    const bool enabled =
        rtSceneArg(0, 1.0f) != 0.0f;

    const float ru = rtSceneArg(1, 0.18f);
    const float rv = rtSceneArg(2, 0.55f);

    const bool comparison =
        rtSceneArg(3, 1.0f) != 0.0f;

    const float isotropicRoughness =
        std::sqrt(ru * rv);

    rtFormat(1920, 1080);
    rtDisplay("6_FinalProject/MyScene");

    rtPixelSamples(256);
    rtSampler("halton");
    rtMaxDepth(4);
    rtTonemap("filmic", comparison ? 1.0f : 0.0f);

    RtPoint eye = {0.0f, 0.0f, 7.0f};
    RtPoint lookat = {0.0f, 0.0f, 0.0f};
    RtVector up = {0.0f, 1.0f, 0.0f};

    rtCamera(eye, lookat, up, 34.0f);

    RtColor background = {
        0.025f, 0.025f, 0.025f
    };

    if (comparison) {
        background[0] = 0.065f;
        background[1] = 0.075f;
        background[2] = 0.090f;
    }
    rtBackground(background);

    if (rtWorldBegin(0)) {

        if (comparison) {

            // Symmetric key lights plus a broad, low-intensity overhead fill.
            drawStudioLamp(-2.7f, 0.9f, 4.5f, 0.16f, 100.0f);
            drawStudioLamp( 2.7f, 0.9f, 4.5f, 0.16f, 100.0f);
            drawStudioLamp(0.0f, 4.2f, 3.4f, 0.60f, 4.5f);

            drawStudioBackdrop();
            drawPanelBody(-1.65f);
            drawPanelBody( 1.65f);

            // Right: isotropic reference. Both panels use the same geometry.
            drawRoundedFace(1.65f, isotropicRoughness);

            // Left: anisotropic aluminum. No subsequent draw calls.
            if (enabled)
                finalAnisotropy(ru, rv);
            drawRoundedFace(-1.65f, isotropicRoughness);

        } else {

            // Single panel for validation.
            drawLamp(0.0f, 0.9f, 5.5f);

            if (enabled)
                finalAnisotropy(ru, rv);

            drawPanel(0.0f, isotropicRoughness);
        }

        rtWorldEnd();
    }

    rtEnd();
}
