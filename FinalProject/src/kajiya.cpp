#include "integrator.h"
#include "bsdf.h"
#include "lights.h"
#include "warp.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace {
float powerHeuristic(float pa, float pb)
{
    const double a2 = double(pa) * pa;
    const double b2 = double(pb) * pb;
    return a2 + b2 > 0.0 ? static_cast<float>(a2 / (a2 + b2)) : 0.0f;
}

bool hasSky(const World &world)
{
    return world.environment >= 0 || world.background != Vec3(0.0f);
}

float skyPdf(const World &world, const Vec3 &wi)
{
    return world.environment >= 0 && world.envSampling == "importance"
        ? environmentPdf(world, wi) : uniformSpherePdf();
}

bool sampleSky(const World &world, Sample2 u, LightSample &ls)
{
    if (world.environment >= 0 && world.envSampling == "importance") {
        if (!sampleEnvironment(world, u, ls.wi, ls.pdf)) return false;
    } else {
        ls.wi = sampleUniformSphere(u);
        ls.pdf = uniformSpherePdf();
    }
    ls.delta = false;
    ls.Le = environmentRadiance(world, ls.wi);
    return true;
}

Vec3 sampleDirectLight(const World &world, int count, const Hit &hit, const Ray &ray, const Bsdf &bsdf,
                       const Vec3 &N, const Vec3 &Ng, float uLight, Sample2 uPoint, bool useMIS)
{
    const Scene &scene = *world.scene;
    const int index = std::min(count - 1, static_cast<int>(uLight * count));
    const bool sky = index == static_cast<int>(scene.lights.size());
    LightSample ls;
    const bool sampled = sky ? sampleSky(world, uPoint, ls)
                             : sampleLight(scene, scene.lights[index], hit.P, uPoint, ray.time, ray.depth, ls);
    if (!sampled || !(ls.pdf > 0.0f)) return Vec3(0.0f);

    const Vec3 f = bsdf.eval(-ray.d, ls.wi);
    if (f == Vec3(0.0f)) return Vec3(0.0f);

    const float offset = dot(Ng, ls.wi) > 0.0f ? kRayEpsilon : -kRayEpsilon;
    Ray shadow(hit.P + Ng * offset, ls.wi, 0.0f, std::numeric_limits<float>::infinity(), -1);
    shadow.time = ray.time;
    if (!sky && scene.lights[index].type != LightType::Directional) {
        const Vec3 toTarget = ls.target - shadow.o;
        const float distance = length(toTarget);
        if (distance <= kRayEpsilon) return Vec3(0.0f);
        shadow.d = toTarget / distance;
        shadow.tMax = distance - kRayEpsilon;
    }
    if (occluded(shadow, scene, -1)) return Vec3(0.0f);
    const float weight = useMIS && !ls.delta
        ? powerHeuristic(ls.pdf / count, bsdf.pdf(-ray.d, ls.wi)) : 1.0f;
    return f * ls.Le * (count * std::fabs(dot(N, ls.wi)) / ls.pdf) * weight;
}
}

Vec3 kajiyaRadiance(const World &world, const Ray &ray, int depth, Worker &worker)
{
    Vec3 L(0.0f);
    Vec3 beta(1.0f);
    Ray currentRay = ray;
    const Scene &scene = *world.scene;
    Sampler &sampler = *worker.sampler;

    const bool sky = hasSky(world);
    const int count = static_cast<int>(scene.lights.size()) + (sky ? 1 : 0);
    const bool sampleLights = world.isStrategy != "bsdf" && count > 0;
    const bool useMIS = world.isStrategy == "mis";
    bool delta = true;
    float previousPdf = 0.0f;
    Vec3 previousPoint;

    for (;;) {
        Hit hit;
        if (!intersectScene(currentRay, scene, hit)) {
            if (sky) {
                float weight = 1.0f;
                if (sampleLights && !delta) {
                    weight = useMIS ? powerHeuristic(previousPdf, skyPdf(world, currentRay.d) / count) : 0.0f;
                }
                L += beta * environmentRadiance(world, currentRay.d) * weight;
            }
            break;
        }

        const DrawCall &dc = scene.drawCalls[hit.drawCall];
        RtShadeContext ctx;
        fillShadeContext(scene, currentRay, hit, ctx);
        if (dc.surface.fn) {
            ctx.params = dc.surface.data();
            dc.surface.fn(&ctx);
        }
        if (world.guides && depth == 0) {
            worker.firstHit = true;
            worker.firstAlbedo = Vec3(ctx.m.albedo);
            const Vec3 normal = normalize(Vec3(ctx.N));
            worker.firstNormal = dot(normal, Vec3(ctx.Ng)) < 0.0f ? -normal : normal;
        }
        const Vec3 emission(ctx.m.emission);
        if (emission != Vec3(0.0f) && (!dc.emissive || hit.entering)) {
            float weight = 1.0f;
            if (sampleLights && !delta) {
                const auto emitter = std::find_if(scene.lights.begin(), scene.lights.end(), [&](const Light &light) {
                    return light.type == LightType::Emissive && light.drawCall == hit.drawCall;
                });
                if (emitter != scene.lights.end()) {
                    weight = 0.0f;
                    if (useMIS) {
                        const float pL = lightPdf(*emitter, previousPoint, currentRay.d, hit) / count;
                        weight = powerHeuristic(previousPdf, pL);
                    }
                }
            }
            L += beta * emission * weight;
        }
        if (depth >= world.maxDepth) {
            break;
        }

        // Reserve the direct-light dimensions even for BSDF-only paths.
        const float uLight = sampler.next1D();
        const Sample2 uLightPoint = sampler.next2D();
        const float u1 = sampler.next1D();
        const Sample2 u2 = sampler.next2D();
        const float uRR = sampler.next1D();

        const Vec3 N = normalize(Vec3(ctx.N));
        const Vec3 Ng(ctx.Ng);
        Vec3 tangent(ctx.dPdu);
        if (dc.anisotropic && static_cast<size_t>(hit.prim) < scene.spheres.size()) {
            // Sphere U is longitude atan2(x, z). Its derivative vanishes at the poles.
            const Vec3 p(ctx.Po);
            tangent = dc.objectToWorld.vector(Vec3(p.z, 0.0f, -p.x));
        }
        const Bsdf bsdf(ctx.m, N, Ng, tangent, hit.entering, dc.anisotropic, dc.roughnessU, dc.roughnessV);
        if (sampleLights && bsdf.hasNonDelta()) {
            L += beta * sampleDirectLight(world, count, hit, currentRay, bsdf, N, Ng, uLight, uLightPoint, useMIS);
        }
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
