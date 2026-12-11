/* Opaque BSDF and GGX visible-normal sampling. RoughDielectric handles frosted glass. */
#include "bsdf.h"

#include "ggx_albedo.h"
#include "lights.h"
#include "warp.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace {
const float PI = 3.14159265358979323846f;

Vec3 schlick(const Vec3 &ks, float cosine)
{
    const float x = 1.0f - std::clamp(cosine, 0.0f, 1.0f);
    const float x2 = x * x;
    return ks + (Vec3(1.0f) - ks) * (x2 * x2 * x);
}

float luminance(const Vec3 &rgb)
{
    return dot(rgb, Vec3(0.2126f, 0.7152f, 0.0722f));
}
}

/* GGX ------------------------------------------------------------------- */

/* Use the transverse components for sin^2(theta) to retain precision near the pole. */
float ggxD(const Vec3 &wm, float alpha)
{
    if (wm.z <= 0.0f) {
        return 0.0f;
    }
    const double alpha2 = double(alpha) * alpha;
    const double cos2Theta = double(wm.z) * wm.z;
    const double sin2Theta = double(wm.x) * wm.x + double(wm.y) * wm.y;
    const double denom = alpha2 * cos2Theta + sin2Theta;
    return static_cast<float>(alpha2 / (PI * denom * denom));
}

float ggxLambda(const Vec3 &w, float alpha)
{
    if (w.z == 0.0f) {
        return std::numeric_limits<float>::infinity();
    }
    const double tan2Theta = (double(w.x) * w.x + double(w.y) * w.y) / (double(w.z) * w.z);
    const double a2tan2 = double(alpha) * alpha * tan2Theta;
    // Rationalized form of (sqrt(1 + a2tan2) - 1) / 2 near normal incidence.
    return static_cast<float>(a2tan2 / (2.0 * (std::sqrt(1.0 + a2tan2) + 1.0)));
}

/* Heitz (2018), visible normal sampling in the local frame. */
static Vec3 sampleGgxVisibleNormal(const Vec3 &wo, float alphaX, float alphaY, Sample2 u)
{
    const Vec3 v = normalize(Vec3(alphaX * wo.x, alphaY * wo.y, wo.z));
    const float lensq = v.x * v.x + v.y * v.y;
    const Vec3 t1 = lensq > 0.0f ? Vec3(-v.y, v.x, 0.0f) / std::sqrt(lensq) : Vec3(1, 0, 0);
    const Vec3 t2 = cross(v, t1);

    const float r = std::sqrt(u.u);
    const float phi = 2.0f * PI * u.v;
    const float p1 = r * std::cos(phi);
    const float s = 0.5f * (1.0f + v.z);
    const float p2 = (1.0f - s) * std::sqrt(std::max(0.0f, 1.0f - p1 * p1)) + s * r * std::sin(phi);

    const float p3 = std::sqrt(std::max(0.0f, 1.0f - p1 * p1 - p2 * p2));
    const Vec3 h = p1 * t1 + p2 * t2 + p3 * v;
    return normalize(Vec3(alphaX * h.x, alphaY * h.y, std::max(1e-6f, h.z)));
}

Vec3 sampleGgxVisibleNormal(const Vec3 &wo, float alpha, Sample2 u)
{
    return sampleGgxVisibleNormal(wo, alpha, alpha, u);
}

float Bsdf::distribution(const Vec3 &wm) const
{
    if (!anisotropic) return ggxD(wm, alpha);
    if (wm.z <= 0.0f) return 0.0f;
    const double x = double(wm.x) / alphaX, y = double(wm.y) / alphaY;
    const double denom = x * x + y * y + double(wm.z) * wm.z;
    return static_cast<float>(1.0 / (double(PI) * alphaX * alphaY * denom * denom));
}

float Bsdf::maskingLambda(const Vec3 &w) const
{
    if (!anisotropic) return ggxLambda(w, alpha);
    if (w.z == 0.0f) return std::numeric_limits<float>::infinity();
    const double x = double(alphaX) * w.x, y = double(alphaY) * w.y;
    const double a2tan2 = (x * x + y * y) / (double(w.z) * w.z);
    return static_cast<float>(a2tan2 / (2.0 * (std::sqrt(1.0 + a2tan2) + 1.0)));
}

/* Bsdf ------------------------------------------------------------------ */

Bsdf::Bsdf(const RtMaterial &m, const Vec3 &N, const Vec3 &Ng, const Vec3 &dPdu, bool entering,
           bool useAnisotropy, float roughnessU, float roughnessV)
{
    n = N;
    ng = Ng;
    orthonormalBasis(n, t, b);

    /* Roughness frosts a transmissive material's interface: the given
     * RoughDielectric takes it whole, here and at the top of eval, pdf and
     * sample. Keep these lines after your frame. */
    frosted = RoughDielectric::applies(m);
    if (frosted) {
        rough.set(m, t, b, n, ng, entering);
        nonDelta = true;
        return;
    }

    specular = clamp01(Vec3(m.specular));
    if (m.transmission > 0.0f) {
        smoothGlass = true;
        etaI = entering ? 1.0 : m.ior;
        etaT = entering ? m.ior : 1.0;
        const Vec3 kd = clamp01(Vec3(m.albedo));
        bodyTint = Vec3(1.0f - maxComponent(kd)) + kd;
        transmission = std::clamp(m.transmission, 0.0f, 1.0f);
        diffuse = kd * (1.0f - std::clamp(m.metallic, 0.0f, 1.0f));
        hasPigment = transmission < 1.0f && diffuse != Vec3(0.0f);
        if (hasPigment) interfaceAverage = computeInterfaceAverage();
        nonDelta = hasPigment;
        return;
    }

    diffuse = Vec3(m.albedo) * (1.0f - std::clamp(m.metallic, 0.0f, 1.0f));
    roughness = std::clamp(m.roughness, 0.0f, 1.0f);
    alpha = roughness * roughness;
    hasPigment = diffuse != Vec3(0.0f);
    hasCoat = m.transmission == 0.0f && specular != Vec3(0.0f);
    alphaX = alphaY = alpha;
    if (useAnisotropy && hasCoat && m.metallic >= 1.0f) {
        const float u = std::clamp(roughnessU, 0.0f, 1.0f);
        const float v = std::clamp(roughnessV, 0.0f, 1.0f);
        if (u * u >= MIRROR_ALPHA && v * v >= MIRROR_ALPHA) {
            alphaX = u * u;
            alphaY = v * v;
            anisotropic = u != v;
            if (anisotropic) {
                const Vec3 tangent = dPdu - n * dot(n, dPdu);
                if (lengthSquared(tangent) > 1e-12f * std::max(1.0f, lengthSquared(dPdu))) {
                    t = normalize(tangent);
                    b = cross(n, t);
                }
            } else {
                roughness = u;
                alpha = alphaX;
            }
        }
    }
    mirrorCoat = !anisotropic && alpha < MIRROR_ALPHA;
    nonDelta = hasPigment || (hasCoat && !mirrorCoat);
    if (hasCoat && hasPigment) {
        if (mirrorCoat) {
            coatAverage = specular + (Vec3(1.0f) - specular) / 21.0f;
        } else {
            for (int c = 0; c < 3; ++c) {
                coatAverage[c] = ggxAlbedoAverage(roughness, specular[c]);
            }
        }
    }
}

double Bsdf::dielectricFresnel(double c, double &cosThetaT) const
{
    c = std::min(std::abs(c), 1.0);
    if (etaI == etaT) {
        cosThetaT = c;
        return 0.0;
    }
    const double eta = etaI / etaT;
    const double sin2ThetaT = eta * eta * (1.0 - c * c);
    if (sin2ThetaT >= 1.0) {
        cosThetaT = 0.0;
        return 1.0;
    }
    cosThetaT = std::sqrt(1.0 - sin2ThetaT);
    const double rs = (eta * c - cosThetaT) / (eta * c + cosThetaT);
    const double rp = (c - eta * cosThetaT) / (c + eta * cosThetaT);
    return 0.5 * (rs * rs + rp * rp);
}

double Bsdf::computeInterfaceAverage() const
{
    if (etaI == etaT) return 0.0;
    const double ratio = etaT / etaI;
    const double critical = etaI > etaT ? std::sqrt(1.0 - ratio * ratio) : 0.0;
    // Below the critical cosine F is one. Integrate the rest with mu quadratic in s.
    const double span = 1.0 - critical;
    constexpr int intervals = 32;
    double sum = 0.0;
    for (int i = 1; i <= intervals; ++i) { // g(0) is zero
        const double s = double(i) / intervals;
        const double mu = critical + span * s * s;
        double cosThetaT;
        const double g = 4.0 * dielectricFresnel(mu, cosThetaT) * mu * span * s;
        const int weight = i == intervals ? 1 : (i % 2 == 0 ? 2 : 4);
        sum += weight * g;
    }
    return critical * critical + sum / (3.0 * intervals);
}

void Bsdf::dielectricProbabilities(double F, double &pr, double &pt, double &pd) const
{
    const double wd = luminance(diffuse) * (1.0 - F);
    double pc = 1.0;
    if (wd > 0.0) {
        pc = F == 0.0 ? 0.0 : std::clamp(F / (F + wd), 0.25, 0.75);
    }
    pr = transmission * F + (1.0 - transmission) * pc;
    pt = transmission * (1.0 - F);
    pd = (1.0 - transmission) * (1.0 - pc);
}

Vec3 Bsdf::coatAlbedo(float mu) const
{
    if (mirrorCoat) {
        return schlick(specular, mu);
    }
    return Vec3(ggxAlbedo(roughness, mu, specular.x), ggxAlbedo(roughness, mu, specular.y),
                ggxAlbedo(roughness, mu, specular.z));
}

float Bsdf::coatProbability(float mu) const
{
    if (!hasCoat) return 0.0f;
    if (!hasPigment) return 1.0f;
    const Vec3 E = coatAlbedo(mu);
    const float ws = luminance(E);
    const float wd = luminance(diffuse * (Vec3(1.0f) - E));
    if (wd <= 0.0f) return 1.0f;
    if (ws == 0.0f) return 0.0f;
    return std::clamp(ws / (ws + wd), 0.25f, 0.75f);
}

Vec3 Bsdf::eval(const Vec3 &wo, const Vec3 &wi) const
{
    if (frosted) {
        return rough.eval(wo, wi);
    }
    if (!nonDelta || !aboveSurface(wo) || !aboveSurface(wi)) {
        return Vec3(0.0f);
    }
    if (smoothGlass) {
        if (interfaceAverage >= 1.0) return Vec3(0.0f);
        double cosThetaT;
        const double Fo = dielectricFresnel(dot(n, wo), cosThetaT);
        const double Fi = dielectricFresnel(dot(n, wi), cosThetaT);
        const double factor = (1.0 - Fo) * (1.0 - Fi) / (1.0 - interfaceAverage);
        return diffuse * static_cast<float>((1.0 - transmission) * factor / PI);
    }
    if (!hasCoat) return diffuse / PI;
    const Vec3 lo = toLocal(wo), li = toLocal(wi);
    Vec3 f(0.0f);
    if (hasPigment) {
        const Vec3 Eo = coatAlbedo(lo.z), Ei = coatAlbedo(li.z);
        for (int c = 0; c < 3; ++c) {
            const float denom = 1.0f - coatAverage[c];
            if (denom > 1e-7f) {
                f[c] = (diffuse[c] / PI) * (1.0f - Eo[c]) * (1.0f - Ei[c]) / denom;
            }
        }
    }
    if (!mirrorCoat) {
        const Vec3 wm = normalize(lo + li);
        const float G2 = 1.0f / (1.0f + maskingLambda(lo) + maskingLambda(li));
        f += schlick(specular, dot(lo, wm)) * (distribution(wm) * G2 / (4.0f * lo.z * li.z));
    }
    return f;
}

float Bsdf::pdf(const Vec3 &wo, const Vec3 &wi) const
{
    if (frosted) {
        return rough.pdf(wo, wi);
    }
    if (!nonDelta || !aboveSurface(wo) || !aboveSurface(wi)) {
        return 0.0f;
    }
    const Vec3 lo = toLocal(wo);
    if (smoothGlass) {
        double cosThetaT, pr, pt, pd;
        dielectricProbabilities(dielectricFresnel(lo.z, cosThetaT), pr, pt, pd);
        return static_cast<float>(pd * cosineHemispherePdf(dot(n, wi)));
    }
    const float ps = coatProbability(lo.z);
    float density = 0.0f;
    if (hasPigment) {
        density = (1.0f - ps) * cosineHemispherePdf(dot(n, wi));
    }
    if (hasCoat && !mirrorCoat) {
        const Vec3 wm = normalize(lo + toLocal(wi));
        const float G1 = 1.0f / (1.0f + maskingLambda(lo));
        density += ps * G1 * distribution(wm) / (4.0f * lo.z);
    }
    return density;
}

bool Bsdf::sample(const Vec3 &wo, float u1, Sample2 u2, BsdfSample &bs) const
{
    if (frosted) {
        return rough.sample(wo, u1, u2, bs);
    }
    if (!aboveSurface(wo)) return false;
    const Vec3 lo = toLocal(wo);
    if (smoothGlass) {
        const double c = std::min(1.0, double(lo.z));
        double cosThetaT;
        const double F = dielectricFresnel(c, cosThetaT);
        double pr, pt, pd;
        dielectricProbabilities(F, pr, pt, pd);
        if (u1 < pr) {
            bs.wi = toWorld(Vec3(-lo.x, -lo.y, lo.z));
            if (dot(ng, bs.wi) <= 0.0f) return false;
            bs.pdf = static_cast<float>(pr);
            bs.f = specular * static_cast<float>(F / c);
        } else if (u1 < pr + pt) {
            const double eta = etaI / etaT;
            bs.wi = toWorld(normalize(Vec3(-eta * lo.x, -eta * lo.y, -cosThetaT)));
            if (dot(ng, bs.wi) >= 0.0f) return false;
            bs.pdf = static_cast<float>(pt);
            bs.f = bodyTint * static_cast<float>(pt * eta * eta / std::max(cosThetaT, 1e-6));
        } else {
            bs.wi = toWorld(sampleCosineHemisphere(u2));
            if (pd <= 0.0 || !aboveSurface(bs.wi)) return false;
            bs.pdf = static_cast<float>(pd * cosineHemispherePdf(dot(n, bs.wi)));
            bs.f = eval(wo, bs.wi);
            bs.delta = false;
            return bs.pdf > 0.0f;
        }
        bs.delta = true;
        return true;
    }
    if (!hasPigment && !hasCoat) return false;
    const float ps = coatProbability(lo.z);
    if (u1 < ps) {
        if (mirrorCoat) {
            bs.wi = toWorld(Vec3(-lo.x, -lo.y, lo.z));
            if (!aboveSurface(bs.wi)) return false;
            bs.f = schlick(specular, lo.z) / lo.z;
            bs.pdf = ps;
            bs.delta = true;
            return true;
        }
        const Vec3 wm = sampleGgxVisibleNormal(lo, alphaX, alphaY, u2);
        bs.wi = toWorld(reflect(-lo, wm));
    } else {
        if (!hasPigment) return false;
        bs.wi = toWorld(sampleCosineHemisphere(u2));
    }
    bs.pdf = pdf(wo, bs.wi);
    if (bs.pdf == 0.0f) {
        return false;
    }
    bs.f = eval(wo, bs.wi);
    bs.delta = false;
    return true;
}

void Bsdf::deltaMasses(const Vec3 &wo, Vec3 &reflected, Vec3 &transmitted) const
{
    reflected = transmitted = Vec3(0, 0, 0);
    if (smoothGlass) {
        if (!aboveSurface(wo)) return;
        double cosThetaT;
        const double F = dielectricFresnel(dot(n, wo), cosThetaT);
        reflected = specular * static_cast<float>(F);
        transmitted = bodyTint * static_cast<float>(transmission * (1.0 - F));
        return;
    }
    if (!frosted && hasCoat && mirrorCoat && aboveSurface(wo) && aboveSurface(reflect(-wo, n))) {
        reflected = schlick(specular, dot(n, wo));
    }
}
