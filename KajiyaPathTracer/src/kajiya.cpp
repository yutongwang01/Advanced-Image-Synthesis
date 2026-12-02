#include "integrator.h"
#include "bsdf.h"

#include <algorithm>
#include <cmath>
#include <limits>

Vec3 kajiyaRadiance(const World &world, const Ray &ray, int depth, Worker &worker)
{
    Vec3 L(0.0f);
    Vec3 beta(1.0f);
    Ray currentRay = ray;
    const Scene &scene = *world.scene;
    Sampler &sampler = *worker.sampler;

    // Previous scattering event for MIS when direct light sampling is added.
    [[maybe_unused]] bool delta = true;
    [[maybe_unused]] float previousPdf = 0.0f;
    Vec3 previousPoint;

    for (;;) {
        Hit hit;
        if (!intersectScene(currentRay, scene, hit)) {
            L += beta * environmentRadiance(world, currentRay.d);
            break;
        }

        const DrawCall &dc = scene.drawCalls[hit.drawCall];
        RtShadeContext ctx;
        fillShadeContext(scene, currentRay, hit, ctx);
        if (dc.surface.fn) {
            ctx.params = dc.surface.data();
            dc.surface.fn(&ctx);
        }
        if (!dc.emissive || hit.entering) {
            L += beta * Vec3(ctx.m.emission);
        }
        if (depth >= world.maxDepth) {
            break;
        }

        // Reserve the direct-light dimensions even for BSDF-only paths.
        [[maybe_unused]] const float uLight = sampler.next1D();
        [[maybe_unused]] const Sample2 uLightPoint = sampler.next2D();
        const float u1 = sampler.next1D();
        const Sample2 u2 = sampler.next2D();
        const float uRR = sampler.next1D();

        const Vec3 N = normalize(Vec3(ctx.N));
        const Vec3 Ng(ctx.Ng);
        const Bsdf bsdf(ctx.m, N, Ng, Vec3(ctx.dPdu), hit.entering);
        BsdfSample bs;
        if (!bsdf.sample(-currentRay.d, u1, u2, bs)) {
            break;
        }
        beta *= bs.f * (std::fabs(dot(bs.wi, N)) / bs.pdf);

        if (depth >= 2) {
            const float q = std::min(1.0f, maxComponent(beta));
            if (uRR >= q) {
                break;
            }
            beta /= q;
        }

        delta = bs.delta;
        previousPdf = bs.pdf;
        previousPoint = hit.P;
        const float offset = dot(Ng, bs.wi) > 0.0f ? kRayEpsilon : -kRayEpsilon;
        currentRay = Ray(previousPoint + Ng * offset, bs.wi, 0.0f,
                         std::numeric_limits<float>::infinity(), ++depth);
        currentRay.time = ray.time;
    }
    return L;
}
