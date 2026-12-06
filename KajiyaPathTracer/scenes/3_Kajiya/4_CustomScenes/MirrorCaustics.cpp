/*
 * ECE/CS 285 - HW4 Custom Scene: MirrorCaustics
 */

#include "rt.h"
#include "sceneutil.h"

void MirrorCaustics(void)
{
    RtPoint eye = {4.0f, 3.5f, 6.0f};
    RtPoint lookat = {0.0f, 0.6f, -1.3f};
    RtVector up = {0, 1, 0};

    RtColor black = {0, 0, 0};

    RtMaterial floorMat = MATTE(0.8f, 0.8f, 0.8f);
    RtMaterial blockerMat = MATTE(0.02f, 0.02f, 0.02f);
    RtMaterial mirrorMat = MIRROR;

    RtMaterial lamp = EMITTER(
        3800.0f,
        3400.0f,
        2800.0f
    );

    rtBegin();

        rtFormat(960, 540);
        rtDisplay("4_CustomScenes/MirrorCaustics");
        rtCamera(eye, lookat, up, 48);

        rtPixelSamples(256);
        rtSampler("halton");
        rtMaxDepth(12);

        rtAmbient(black);
        rtBackground(black);

        rtWorldBegin(0);

            // Small spherical area light
            rtMaterial(&lamp);
            rtTransformBegin();
                rtTranslate(-2.0f, 2.0f, 0.0f);
                rtSphere(0.05f);
            rtTransformEnd();

            // Diffuse floor
            rtMaterial(&floorMat);
            Floor(12.0f);

            // Vertical perfect mirror, facing +Z
            rtMaterial(&mirrorMat);
            Quad(
                Vec3(-3.0f, 3.5f, -3.0f),
                Vec3(6.0f, 0.0f, 0.0f),
                Vec3(0.0f, -3.45f, 0.0f)
            );

            // Dark blocker between the light and receiver
            rtMaterial(&blockerMat);
            Box(
                Vec3(-0.06f, 0.01f, -1.4f),
                Vec3(0.06f, 3.5f, 3.0f)
            );

        rtWorldEnd();

    rtEnd();
}