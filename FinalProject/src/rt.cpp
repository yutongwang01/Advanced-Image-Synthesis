/*
 * rt.cpp: the renderer behind include/rt.h: the graphics state, the rt*
 * entry points and the pixel loop.
 *
 * This is a stub. Every function the scenes call is here, the ones that
 * only store something already work, and rtWorldEnd writes a black
 * image of the right size and name and prints the TIME line, so the whole
 * kit builds and runs before you have written a line. Replace the stubs
 * with your ray tracer, following the Suggested Workflow: the camera and
 * the pixel loop first (Spheres --aov raydir is the first picture, then --aov normal), then
 * spheres and triangles, lights and shadows, the Whitted model with its
 * reflection and refraction, the shaders' binding, the BVH, threads. The
 * comment on each function says what the finished version must do and
 * where the handout describes it. Split the file up as it grows: the
 * build takes every .cpp under src/.
 *
 * What is given complete, and not here: the transforms (transform.cpp,
 * the CTM behind rtTranslate and friends, which you read with ctm()),
 * writeImage and readImage (image.cpp), perlinNoise (noise.cpp), the
 * command line and the scene tables (cmdline.cpp, options.h: the options
 * land in `options`, which you read at rtWorldEnd), the timer and the time
 * budget (timer.h), the trace log and the AOV encoders (debug.h), the
 * texture table and its lookup (texture.cpp, behind rtMakeTexture and
 * rtTexture below) and the four shaders (shaders.cpp; you wrote their like
 * in HW1). Everything the scene files include is in include/ and must
 * not change: rt.h and shaders.h are the interface; scenes.h, obj.h,
 * sceneutil.h and vec.h are helpers for the scene files (vec.h is yours
 * to use too, or any vector library you like).
 *
 * The calls marked [HW3] exist now so that no header changes later:
 * store what they say; nothing reads it until HW3.
 */
#include "rt.h"
#include "final.h"

#include "camera.h"
#include "debug.h"
#include "image.h"
#include "integrator.h"
#include "options.h"
#include "scene.h"
#include "texture.h"
#include "timer.h"
#include "transform.h"
#include "warp.h"
#include "bsdf.h"
#include "tangents.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <thread>
#include <vector>

/* Everything inside this unnamed namespace is private to this file; only
 * the rt* functions below are visible to the scenes. */
namespace {

/* The graphics state. rtBegin resets it to the defaults listed at
 * rtBegin. Options and attributes persist across rtWorldBegin/End pairs;
 * the world's contents (lights, primitives) are cleared at rtWorldBegin, so a
 * scene that renders several images builds each world afresh. The
 * finished renderer keeps more here: the lights, the primitives, the
 * textures, the BVH. */
struct State {
    int xres = 640, yres = 480;
    int spp = 1;
    int maxDepth = 8;
    float ambient[3] = {0, 0, 0};
    float background[3] = {0, 0, 0};
    int environment = -1; /* rtEnvironment's map, a texture handle (-1: none, the background shows) */
    float environmentScale = 1, environmentRotateY = 0;
    float eye[3] = {0, 0, 0}, lookat[3] = {0, 0, -1}, up[3] = {0, 1, 0};
    float fovy = 45;
    std::string display = "out"; /* rtDisplay's name, without extension */
    std::string tonemap = "none"; /* rtTonemap: the PNG's tone map and exposure (stops) */
    float exposure = 0;
    float colorTint[3] = {1, 1, 1};
    float vignette = 0;

    /* The [HW3] calls, stored now and read by cook (HW3): whitted
     * renders through a pinhole, one ray per pixel center, with plain
     * ambient. */
    float lensRadius = 0, focusDistance = 1;
    std::string sampler = "independent";
    float aoDistance = 0;
    /* rtEnvironmentPortal's quad, world space: sampling the environment through
     * it is HW3 extra credit, and nothing reads it until then. */
    bool hasPortal = false;
    float portal[4][3];

    RtMaterial material;
    bool anisotropic = false;
    float roughnessU = 0.0f, roughnessV = 0.0f;
    ShaderBinding<RtShaderFn> surface;
    ShaderBinding<RtCutoutFn> cutout;

    /* The scene data structure (Workflow, step 4), see scene.h: a list of
     * draw calls (what the primitives of one rtSphere or rtTriangleMesh
     * call share), a list of spheres, a list of meshes and one of their
     * triangles, and a list of lights. The world's contents: cleared by
     * clearWorld().
     * TODO: from step 14, the BVH. */
    Scene scene;
};

State state;

/* The world's contents gone (rtWorldBegin, and rtWorldEnd when it is done). */
void clearWorld()
{
    state.scene.clear(); /* the lists of draw calls, spheres, meshes, triangles and lights */
}

RtMaterial defaultMaterial()
{
    RtMaterial m;
    m.albedo[0] = m.albedo[1] = m.albedo[2] = 0.8f;
    m.specular[0] = m.specular[1] = m.specular[2] = 0;
    m.roughness = 0.5f;
    m.metallic = 0;
    m.transmission = 0;
    m.ior = 1.5f;
    m.emission[0] = m.emission[1] = m.emission[2] = 0;
    return m;
}

/* The worker count: --threads, or every core. */
int threadCount()
{
    if (options.threads > 0)
        return options.threads;
    return std::max(1u, std::thread::hardware_concurrency());
}

} // namespace

/* session, options ------------------------------------------------------ */

/* Start a session and reset everything to these defaults:
 * 640 x 480, 1 spp, max depth 8, no ambient, a black background and no
 * environment, the camera at the origin looking down -z with +y up and
 * fovy 45, a pinhole, the independent sampler, no ambient occlusion, the
 * default material, no shaders, the CTM the identity with an empty stack.
 * rtEnd frees the textures and the geometry. */
RtVoid rtBegin(void)
{
    state = State();
    state.material = defaultMaterial();
    ctmReset();
    texturesClear();
}

RtVoid rtEnd(void)
{
    state = State();
    state.material = defaultMaterial();
    texturesClear();
}

/* The image size in pixels (--width and --height override it). */
RtVoid rtFormat(RtInt xres, RtInt yres)
{
    state.xres = std::max(1, xres);
    state.yres = std::max(1, yres);
}

/* The output name without extension: rtWorldEnd writes
 * renders/<integrator>/<name>.png, plus the .pfm with --pfm (imagePath in
 * cmdline.cpp; --out replaces the whole path). */
RtVoid rtDisplay(const char *name) { state.display = name ? name : "out"; }

/* The scene's own arguments: the numbers after its name on the command
 * line (cmdline.cpp), or the default where none was given. */
RtFloat rtSceneArg(RtInt index, RtFloat defaultValue)
{
    return index >= 0 && (size_t)index < options.sceneArgs.size() ? options.sceneArgs[(size_t)index] : defaultValue;
}

/* The PNG's look: stored here, applied by writeImage (image.cpp, given
 * complete); --tonemap and --exposure override it. */
RtVoid rtTonemap(const char *op, RtFloat exposure)
{
    state.tonemap = op ? op : "none";
    state.exposure = exposure;
}

/* The PNG grade, applied by the given image writer; AOVs bypass it. */
RtVoid rtColorGrade(RtColor tint, RtFloat vignette)
{
    std::memcpy(state.colorTint, tint, sizeof state.colorTint);
    state.vignette = vignette;
}

/* Samples per pixel. whitted renders one whatever it says; cook and
 * kajiya (HW3, HW4) use it. */
RtVoid rtPixelSamples(RtInt spp) { state.spp = std::max(1, spp); }

/* The deepest secondary ray: a ray at depth d spawns children only if
 * d < maxDepth (Whitted Illumination handout). */
RtVoid rtMaxDepth(RtInt depth) { state.maxDepth = std::max(0, depth); }

/* The ambient term: ka * albedo at every lit point (Whitted Illumination
 * handout); cook scales it by occlusion, kajiya ignores it. */
RtVoid rtAmbient(RtColor ka) { std::memcpy(state.ambient, ka, sizeof state.ambient); }

/* The radiance a ray that leaves the scene returns, at any depth, when no
 * environment map is set. */
RtVoid rtBackground(RtColor radiance) { std::memcpy(state.background, radiance, sizeof state.background); }

/* A latitude-longitude map in place of the background (Workflow, step 13):
 * loaded now as a texture (PFM or HDR, linear; an 8-bit image is decoded
 * from sRGB), looked up at render time by the direction turned by -rotateY
 * about +y (the map turns by +rotateY, as rtRotate turns a textured
 * sphere), at the sphere's u and v of that direction. NULL removes it; a
 * file that does not load leaves the background showing. */
RtVoid rtEnvironment(const char *file, RtFloat scale, RtFloat rotateY)
{
    /* NULL removes the map; a file that does not load (rtMakeTexture returns
     * -1, with a message) leaves the background showing. */
    state.environment = file ? rtMakeTexture(file, 1) : -1;
    state.environmentScale = scale;
    state.environmentRotateY = rotateY;
}

/* The camera in the world: eye, look-at, up and the full vertical field of
 * view in degrees (Viewing Geometry handout); the CTM does not apply. Stored
 * here; rtWorldEnd builds the camera's frame from it (Workflow, step 5).
 * A renderer with motion blur
 * reads it; nothing does until then.) */
RtVoid rtCamera(RtPoint eye, RtPoint lookat, RtVector up, RtFloat fovy)
{
    std::memcpy(state.eye, eye, sizeof state.eye);
    std::memcpy(state.lookat, lookat, sizeof state.lookat);
    std::memcpy(state.up, up, sizeof state.up);
    state.fovy = fovy;
}

/* lights ----------------------------------------------------------------- */

/* All three lights go through the CTM at the time of the call: the position
 * as a point, the direction as a vector (ctm().point and ctm().vector).
 * Intensities are radiometric (HW2 handout: the interface). Each adds a
 * light to the list in State (Workflow, step 9); the emissive draw calls
 * join them as stand-in point lights at rtWorldEnd (Whitted Illumination
 * handout). */
RtVoid rtPointLight(RtPoint position, RtColor intensity)
{
    Light light;
    light.type = LightType::Point;
    light.position = ctm().point(Vec3(position)); /* through the CTM now, not at render time */
    light.intensity = Vec3(intensity);
    state.scene.lights.push_back(light);
}

/* direction is where the light travels (light from above has a negative y),
 * not the direction from a surface toward the light: shading uses -direction. */
RtVoid rtDirectionalLight(RtVector direction, RtColor irradiance)
{
    Light light;
    light.type = LightType::Directional;
    light.direction = normalize(ctm().vector(Vec3(direction)));
    light.intensity = Vec3(irradiance);
    state.scene.lights.push_back(light);
}

/* The cone is stored as cosines; the penumbra is clamped into the cone. */
RtVoid rtSpotLight(RtPoint position, RtVector direction, RtColor intensity, RtFloat coneAngle, RtFloat penumbraAngle,
                   RtFloat maxDistance)
{
    const float kDegToRad = 3.14159265358979323846f / 180.0f;
    const float cone = std::max(0.0f, coneAngle);
    const float penumbra = std::min(std::max(0.0f, penumbraAngle), cone); /* into [0, cone] */

    Light light;
    light.type = LightType::Spot;
    light.position = ctm().point(Vec3(position));
    light.direction = normalize(ctm().vector(Vec3(direction))); /* where the light travels */
    light.intensity = Vec3(intensity);
    light.cosOuter = std::cos(cone * kDegToRad);              /* gone at the cone angle */
    light.cosInner = std::cos((cone - penumbra) * kDegToRad); /* full strength inside cone - penumbra */
    light.maxDistance = std::max(0.0f, maxDistance);          /* 0: no limit */
    state.scene.lights.push_back(light);
}

/* attributes ------------------------------------------------------------- */

/* Attributes stay set until changed (rtTransformEnd does not restore them).
 * The material is copied now and becomes c->m at every hit on the
 * primitives drawn after it. */
RtVoid finalAnisotropy(RtFloat roughnessU, RtFloat roughnessV)
{
    state.anisotropic = !(roughnessU < 0.0f && roughnessV < 0.0f);
    state.roughnessU = std::clamp(roughnessU, 0.0f, 1.0f);
    state.roughnessV = std::clamp(roughnessV, 0.0f, 1.0f);
}

RtVoid rtMaterial(const RtMaterial *m)
{
    if (m)
        state.material = *m;
}

/* Bind a shader to the primitives that follow, copying nbytes of params
 * now: the scene's struct may be gone by the time the shader runs. A
 * binding stays until the next call, so rtSurface(NULL, NULL, 0) unbinds:
 * the bound material then reaches a hit unchanged; rtCutout(NULL, NULL, 0)
 * unbinds too, and the surface is solid everywhere. */
RtVoid rtSurface(RtShaderFn fn, const void *params, size_t nbytes) { state.surface.bind(fn, params, nbytes); }

RtVoid rtCutout(RtCutoutFn fn, const void *params, size_t nbytes) { state.cutout.bind(fn, params, nbytes); }

/* primitives ------------------------------------------------------------- */

/* The CTM is a value: ctm() is the transformation as it stands at this
 * call, and a primitive keeps its own copy, so later transform calls
 * change the CTM but not what was already drawn. A sphere keeps the copy
 * (object to world), its inverse (world to object) and its radius: a ray
 * is carried into the sphere's object space through the inverse, where
 * the sphere is the one of that radius at the origin (so an ellipsoid or
 * a sheared sphere works), and its normal comes back through the inverse
 * transpose. A mesh is baked instead: its vertices go through the CTM
 * now, its normals through the inverse transpose, and only the inverse is
 * kept, for Po (the hit point in object space, which solid shaders read)
 * and the tangents. What the primitives of one call share (the copy, its
 * inverse, the material and the shaders bound at the call) is one
 * draw-call record they name by index (Intersection handout). */

/* The tie rule: a candidate at exactly the t of the hit so far wins when
 * its primitive number is lower. Brute force tests the primitives in
 * number order, so there the earlier (lower) one keeps a tie; this makes
 * the BVH, which meets them in another order, keep the same one, and the
 * image independent of the traversal order (on a corner where a floor and
 * a wall meet, the camera ray meets both at the same t). */
bool winsTie(float t, int prim, const Ray &ray, const Hit &hit)
{
    return hit.hit && prim >= 0 && hit.prim >= 0 && prim < hit.prim && t == hit.t && t < ray.tMax;
}

/* The shade context at a hit (Intersection handout, Table 1), what the
 * shaders and the lighting read:
 *   P the hit point; Po = M^-1 P, the point in the primitive's object space;
 *   Ng, N turned by the facing rule (both toward the ray, together);
 *   u, v: a sphere's longitude and latitude of Po,
 *     u = atan2(Po.x, Po.z) / 2pi wrapped into [0, 1), v = acos(Po.y / r) / pi;
 *     a triangle's interpolated st, or (b1, b2) without st;
 *   dP/du, dP/dv: the triangle's tangents, zero for a sphere;
 *   I the ray's direction, time and depth the ray's (-1 for a shadow ray);
 *   m the material bound at the call, its albedo replaced by the
 *     interpolated vertex color when the mesh has colors.
 * params is left NULL: the caller sets the bound shader's block. Declared in
 * integrator.h: the integrators call it with their World's scene. */
void fillShadeContext(const Scene &scene, const Ray &ray, const Hit &hit, RtShadeContext &c)
{
    const float kPi = 3.14159265358979323846f;
    const DrawCall &dc = scene.drawCalls[(size_t)hit.drawCall];

    const Vec3 Po = dc.worldToObject.point(hit.P);
    const Vec3 Ng = hit.entering ? hit.Ng : -hit.Ng;
    const Vec3 N = hit.entering ? hit.N : -hit.N;
    hit.P.store(c.P);
    Po.store(c.Po);
    Ng.store(c.Ng);
    N.store(c.N);
    ray.d.store(c.I);
    c.time = ray.time;
    c.depth = ray.depth;
    c.params = nullptr;
    c.m = dc.material;

    Vec3 dPdu(0.0f), dPdv(0.0f);
    float u = 0.0f, v = 0.0f;
    const size_t nSpheres = scene.spheres.size();
    if (hit.prim >= 0 && (size_t)hit.prim < nSpheres) {
        const Sphere &sphere = scene.spheres[(size_t)hit.prim];
        u = std::atan2(Po.x, Po.z) / (2.0f * kPi);
        if (u < 0.0f)
            u += 1.0f;
        const float y = std::min(1.0f, std::max(-1.0f, Po.y / sphere.radius)); /* rounding can leave [-1, 1] */
        v = std::acos(y) / kPi;
    } else if (hit.prim >= 0) {
        const Triangle &tri = scene.triangles[(size_t)hit.prim - nSpheres];
        const Mesh &mesh = scene.meshes[(size_t)tri.mesh];
        const float w0 = 1.0f - hit.b1 - hit.b2, w1 = hit.b1, w2 = hit.b2;
        const size_t i0 = (size_t)tri.v[0], i1 = (size_t)tri.v[1], i2 = (size_t)tri.v[2];
        if (mesh.hasTexCoords()) {
            u = w0 * mesh.st[2 * i0] + w1 * mesh.st[2 * i1] + w2 * mesh.st[2 * i2];
            v = w0 * mesh.st[2 * i0 + 1] + w1 * mesh.st[2 * i1 + 1] + w2 * mesh.st[2 * i2 + 1];
        } else {
            u = hit.b1;
            v = hit.b2;
        }
        if (mesh.hasColors())
            (mesh.Cs[i0] * w0 + mesh.Cs[i1] * w1 + mesh.Cs[i2] * w2).store(c.m.albedo);
        const float *st = mesh.hasTexCoords() ? mesh.st.data() : nullptr;
        triangleTangents(mesh.P[i0], mesh.P[i1], mesh.P[i2],
                         st ? st + 2 * i0 : nullptr, st ? st + 2 * i1 : nullptr,
                         st ? st + 2 * i2 : nullptr, dPdu, dPdv);
    }
    c.u = u;
    c.v = v;
    dPdu.store(c.dPdu);
    dPdv.store(c.dPdv);
}

/* Whether a candidate hit survives the cutout shader bound at its draw call
 * (rt.h): the shader returns 0 where the surface does not exist, and the
 * ray goes on as if nothing were there. Run on every candidate of every
 * ray, shadow rays included (their depth is -1); no cutout: solid. */
bool cutoutKeeps(const Ray &ray, const Hit &candidate, const DrawCall &dc)
{
    if (!dc.cutout.fn)
        return true;
    RtShadeContext c;
    fillShadeContext(state.scene, ray, candidate, c);
    c.params = dc.cutout.data();
    return dc.cutout.fn(&c) != 0;
}

/* Ray-sphere intersection (Workflow, step 6; Intersection handout). The
 * ray is carried into the sphere's object space through the inverse CTM:
 * the origin as a point, the direction as a vector and NOT renormalized, so
 * t means the same point in both spaces. There the sphere is |P'| = r, and
 * |O' + t D'|^2 = r^2 is a t^2 + 2 b t + c = 0, solved in double. The
 * smaller root with tMin < t < min(tMax, hit.t) wins. The object-space normal P' / |P'| comes back
 * through the inverse transpose, n (M^-1)^T in the row-vector convention,
 * which stays perpendicular to the surface under a non-uniform scale.
 * Returns whether `hit` was updated; Ng and N are the outward normal,
 * hit.entering whether the ray met the outside. */
bool intersectSphere(const Ray &ray, const Sphere &sphere, int drawCallIndex, const DrawCall &dc, Hit &hit,
                     int prim = -1)
{
    /* 1. the ray in object space */
    const Vec3 o = dc.worldToObject.point(ray.o);
    const Vec3 d = dc.worldToObject.vector(ray.d);

    /* 2. the quadratic a t^2 + 2 b t + c = 0, in double precision against
     * cancellation in b^2 - a c (Intersection handout, section 2.2):
     * a = d'.d', b = o'.d', c = o'.o' - r^2, t0,1 = (-b -+ sqrt(b^2 - a c)) / a */
    const double ox = o.x, oy = o.y, oz = o.z, dx = d.x, dy = d.y, dz = d.z, r = sphere.radius;
    const double a = dx * dx + dy * dy + dz * dz;
    if (!(a > 0))
        return false; /* a degenerate direction */
    const double b = ox * dx + oy * dy + oz * dz;
    const double c = ox * ox + oy * oy + oz * oz - r * r;
    const double disc = b * b - a * c;
    if (disc < 0)
        return false; /* no intersection */
    const double sq = std::sqrt(disc);
    const double t0 = (-b - sq) / a; /* t0 <= t1 */
    const double t1 = (-b + sq) / a;

    /* The roots in order, t0 then t1 (the origin inside the sphere), the
     * first strictly ahead of tMin, nearer than the hit so far, and kept by
     * the cutout shader wins: both roots are candidates, so a hole cut in
     * the near side shows the inside. */
    const double tFar = std::min(ray.tMax, hit.t);
    const double roots[2] = {t0, t1};
    for (double tRoot : roots) {
        if (!(tRoot > ray.tMin && (tRoot < tFar || winsTie((float)tRoot, prim, ray, hit))))
            continue;
        const float t = (float)tRoot;

        /* 3. the hit point and the normal: Po through (M^-1)^T, normalized */
        const Vec3 pObj = o + d * t;
        const Vec3 n = normalize(dc.worldToObject.transposed().vector(pObj));

        Hit c;
        c.t = t;
        c.P = ray.at(t);
        c.Ng = n;
        c.N = n;
        c.drawCall = drawCallIndex;
        c.prim = prim;
        c.entering = dot(n, ray.d) < 0;
        c.b1 = c.b2 = 0;
        c.hit = true;
        if (!cutoutKeeps(ray, c, dc))
            continue; /* cut away: the next root */
        hit = c;
        return true;
    }
    return false;
}

/* Ray-triangle intersection. A hit needs u >= 0, v >= 0, u + v <= 1 (exact, no tolerance, as the
 * reference) and tMin < t < min(tMax, hit.t).
 * Both sides count (no back-face culling): rays inside glass hit the back.
 * Ng is the unit e1 x e2, outward by the winding rtTriangleMesh kept; N is
 * the vertex normals interpolated with the barycentrics (1 - u - v, u, v)
 * when the mesh has them (Ng then turned to N's side), else Ng. Neither is
 * turned toward the ray here; hit.entering says which side was met, and
 * hit.b1, hit.b2 keep the barycentrics.
 * Returns whether `hit` was updated. */
bool intersectTriangle(const Ray &ray, const Triangle &tri, const Mesh &mesh, Hit &hit, int prim = -1)
{
    const Vec3 p = cross(ray.d, tri.e2);
    const float det = dot(tri.e1, p);
    const Vec3 nGeom = cross(tri.e1, tri.e2);
    if (!(det * det > 1e-12f * lengthSquared(nGeom) * lengthSquared(ray.d)))
        return false;
    const float invDet = 1.0f / det;

    const Vec3 sv = ray.o - tri.p0;
    const float u = dot(sv, p) * invDet;
    if (u < 0.0f || u > 1.0f)
        return false;

    const Vec3 q = cross(sv, tri.e1);
    const float v = dot(ray.d, q) * invDet;
    if (v < 0.0f || u + v > 1.0f)
        return false;

    const float t = dot(tri.e2, q) * invDet;
    if (!(t > ray.tMin && (t < std::min(ray.tMax, hit.t) || winsTie(t, prim, ray, hit))))
        return false; /* strictly ahead of tMin (t > 0 for tMin = 0) and nearer than the hit so far */

    Vec3 ng = normalize(nGeom);
    Vec3 n = ng;
    if (mesh.hasNormals()) {
        const float w = 1.0f - u - v;
        n = normalize(mesh.N[(size_t)tri.v[0]] * w + mesh.N[(size_t)tri.v[1]] * u + mesh.N[(size_t)tri.v[2]] * v);
        /* Ng to the interpolated normal's side first, as the reference
         * does (Intersection handout, section 3.3). */
        if (dot(ng, n) < 0)
            ng = -ng;
    }

    Hit c;
    c.t = t;
    c.P = ray.at(t);
    c.Ng = ng;
    c.N = n;
    c.drawCall = mesh.drawCall;
    c.prim = prim;
    c.entering = dot(ng, ray.d) < 0; /* from Ng as stored, before the facing flip */
    c.b1 = u;
    c.b2 = v;
    c.hit = true;
    if (!cutoutKeeps(ray, c, state.scene.drawCalls[(size_t)mesh.drawCall]))
        return false; /* cut away: the ray goes on to the primitives behind */
    hit = c;
    return true;
}

/* BVH (Workflow, step 14) --------------------------------------------------
 *
 * Bounds: a triangle's box holds its three vertices; a sphere's is exact
 * for the ellipsoid it is under its CTM M (row vectors, p' = p M): its
 * center is M's origin and its half extent along world axis k is
 * r |(M[0][k], M[1][k], M[2][k])|, the largest k-coordinate of r times a
 * unit vector through M's linear part.
 *
 * Build: top down, by --bvh (options.bvh):
 *   sah (the default): binned Surface Area Heuristic. On each axis the
 *     centroids' box is cut into kSahBins bins; for each of the
 *     kSahBins - 1 planes between bins the cost of the split is
 *         C = C_trav + (A_L / A_P) N_L + (A_R / A_P) N_R,
 *     A the surface areas of the children's boxes and of the parent's, N
 *     their primitive counts, C_trav = kSahTraversalCost relative to one
 *     primitive test. The cheapest plane over the three axes wins; a node
 *     of at most kSahMaxLeafSize primitives that no split makes cheaper
 *     than testing them all (C >= N) becomes a leaf.
 *   midpoint: the longest axis of the centroids' box, cut at its middle.
 * When a split leaves one side empty (or the tree is already deep) the
 * node is split at the median instead, so the build always makes
 * progress. Up to kBvhLeafSize primitives always make a leaf.
 *
 * Traversal: a stack, nearer child first for the nearest hit, any order for
 * shadow rays (the first hit ends them). A leaf calls the same
 * intersectSphere / intersectTriangle as brute force, so the cutouts, the
 * skipped draw call and "nearer than the hit so far" are unchanged. */
const int kBvhLeafSize = 4;
const int kBvhMaxDepth = 64; /* past this, median splits only */
const int kSahBins = 12;
const float kSahTraversalCost = 0.125f; /* a node visit, relative to a primitive test (pbrt's 1/8) */
const int kSahMaxLeafSize = 16;         /* a larger node is always split */

/* The binned SAH split of bvhPrims[begin, end): the axis and the plane (a
 * bin boundary, 1 .. kSahBins - 1: primitives in bins below it go left)
 * of the cheapest split, and its cost. Returns false when no axis has any
 * extent to split. */
bool sahSplit(const Scene &scene, const std::vector<AABB> &boxes, const std::vector<Vec3> &centroids, int begin,
              int end, const AABB &bounds, const AABB &centroidBounds, int &bestAxis, int &bestPlane, float &bestCost)
{
    const float parentArea = bounds.surfaceArea();
    bestAxis = -1;
    bestPlane = -1;
    bestCost = std::numeric_limits<float>::infinity();
    if (!(parentArea > 0))
        return false;
    const Vec3 cmin = centroidBounds.min, cext = centroidBounds.extent();
    for (int axis = 0; axis < 3; ++axis) {
        if (!(cext[axis] > 0))
            continue;
        AABB binBox[kSahBins];
        int binCount[kSahBins] = {0};
        for (int i = begin; i < end; ++i) {
            const int prim = scene.bvhPrims[(size_t)i];
            int b = (int)(kSahBins * ((centroids[(size_t)prim][axis] - cmin[axis]) / cext[axis]));
            b = std::min(kSahBins - 1, std::max(0, b));
            ++binCount[b];
            binBox[b].expand(boxes[(size_t)prim]);
        }
        /* sweep from the right: the box and count of bins [plane, kSahBins) */
        float rightArea[kSahBins];
        int rightCount[kSahBins];
        AABB acc;
        int n = 0;
        for (int b = kSahBins - 1; b >= 1; --b) {
            acc.expand(binBox[b]);
            n += binCount[b];
            rightArea[b] = acc.surfaceArea();
            rightCount[b] = n;
        }
        /* sweep from the left, evaluating each plane */
        acc = AABB();
        n = 0;
        for (int plane = 1; plane < kSahBins; ++plane) {
            acc.expand(binBox[plane - 1]);
            n += binCount[plane - 1];
            if (n == 0 || rightCount[plane] == 0)
                continue;
            const float cost = kSahTraversalCost + (acc.surfaceArea() * (float)n +
                                                    rightArea[plane] * (float)rightCount[plane]) / parentArea;
            if (cost < bestCost) {
                bestCost = cost;
                bestAxis = axis;
                bestPlane = plane;
            }
        }
    }
    return bestAxis >= 0;
}
const int kBvhStackSize = 128;

AABB primBounds(const Scene &scene, int prim)
{
    AABB b;
    const size_t nSpheres = scene.spheres.size();
    if ((size_t)prim < nSpheres) {
        const Sphere &sphere = scene.spheres[(size_t)prim];
        const Mat4 &M = scene.drawCalls[(size_t)sphere.drawCall].objectToWorld;
        const Vec3 c = M.point(Vec3(0, 0, 0));
        Vec3 e;
        for (int k = 0; k < 3; ++k)
            e[k] = sphere.radius * std::sqrt(M.m[0][k] * M.m[0][k] + M.m[1][k] * M.m[1][k] + M.m[2][k] * M.m[2][k]);
        b.expand(c - e);
        b.expand(c + e);
    } else {
        const Triangle &tri = scene.triangles[(size_t)prim - nSpheres];
        b.expand(tri.p0);
        b.expand(tri.p0 + tri.e1);
        b.expand(tri.p0 + tri.e2);
    }
    return b;
}

/* Build the subtree over bvhPrims[begin, end); returns its node's index. */
int buildBvhNode(Scene &scene, const std::vector<AABB> &boxes, const std::vector<Vec3> &centroids, int begin, int end,
                 int depth)
{
    const int index = (int)scene.bvh.size();
    scene.bvh.emplace_back();

    AABB bounds, centroidBounds;
    for (int i = begin; i < end; ++i) {
        const int prim = scene.bvhPrims[(size_t)i];
        bounds.expand(boxes[(size_t)prim]);
        centroidBounds.expand(centroids[(size_t)prim]);
    }
    scene.bvh[(size_t)index].bounds = bounds;

    const int count = end - begin;
    const Vec3 extent = centroidBounds.extent();
    const int axis = maxAxis(extent);
    if (count <= kBvhLeafSize || !(extent[axis] > 0)) { /* small, or every centroid in one place */
        scene.bvh[(size_t)index].first = begin;
        scene.bvh[(size_t)index].count = count;
        return index;
    }

    int *const prims = scene.bvhPrims.data();
    int mid = begin;
    int splitAxis = axis;
    if (depth < kBvhMaxDepth) {
        if (options.bvh == "midpoint") {
            const float split = centroidBounds.centroid()[axis];
            mid = (int)(std::partition(prims + begin, prims + end,
                                       [&](int p) { return centroids[(size_t)p][axis] < split; }) -
                        prims);
        } else { /* sah */
            int sahAxis, plane;
            float cost;
            if (sahSplit(scene, boxes, centroids, begin, end, bounds, centroidBounds, sahAxis, plane, cost)) {
                if (cost >= (float)count && count <= kSahMaxLeafSize) { /* splitting does not pay */
                    scene.bvh[(size_t)index].first = begin;
                    scene.bvh[(size_t)index].count = count;
                    return index;
                }
                splitAxis = sahAxis;
                const float cmin = centroidBounds.min[sahAxis], cext = centroidBounds.extent()[sahAxis];
                mid = (int)(std::partition(prims + begin, prims + end,
                                           [&](int p) {
                                               int b = (int)(kSahBins * ((centroids[(size_t)p][sahAxis] - cmin) / cext));
                                               b = std::min(kSahBins - 1, std::max(0, b));
                                               return b < plane;
                                           }) -
                            prims);
            }
        }
    }
    if (mid == begin || mid == end) { /* one side empty (or too deep): the median */
        const int axis = splitAxis;
        mid = begin + count / 2;
        std::nth_element(prims + begin, prims + mid, prims + end,
                         [&](int a, int b) { return centroids[(size_t)a][axis] < centroids[(size_t)b][axis]; });
    }

    buildBvhNode(scene, boxes, centroids, begin, mid, depth + 1); /* the first child: index + 1 */
    const int second = buildBvhNode(scene, boxes, centroids, mid, end, depth + 1);
    scene.bvh[(size_t)index].second = second;
    return index;
}

void buildBvh(Scene &scene)
{
    scene.bvh.clear();
    scene.bvhPrims.clear();
    const size_t n = scene.spheres.size() + scene.triangles.size();
    if (n == 0)
        return;
    std::vector<AABB> boxes(n);
    std::vector<Vec3> centroids(n);
    scene.bvhPrims.resize(n);
    for (size_t p = 0; p < n; ++p) {
        boxes[p] = primBounds(scene, (int)p);
        centroids[p] = boxes[p].centroid();
        scene.bvhPrims[p] = (int)p;
    }
    scene.bvh.reserve(2 * n);
    buildBvhNode(scene, boxes, centroids, 0, (int)n, 0);
}

/* Print statistics about the BVH structure */
void printBvhStats(const Scene& scene)
{
    if (scene.bvh.empty())
        return;

    int leaves = 0;
    int maxDepth = 0;
    long long totalPrims = 0;

    struct Entry {
        int index;
        int depth;
    };

    std::vector<Entry> stack;
    stack.push_back({0, 0});

    while (!stack.empty()) {
        Entry e = stack.back();
        stack.pop_back();

        const BVHNode& node = scene.bvh[e.index];
        maxDepth = std::max(maxDepth, e.depth);

        if (node.isLeaf()) {
            ++leaves;
            totalPrims += node.count;
        } else {
            stack.push_back({e.index + 1, e.depth + 1});
            stack.push_back({node.second, e.depth + 1});
        }
    }

    const double avg = leaves > 0
        ? double(totalPrims) / leaves : 0.0;

    std::printf(
        "BVH_STATS %s %s nodes=%zu leaves=%d "
        "maxDepth=%d avgPrimsPerLeaf=%.2f\n",
        options.scene,
        options.bvh.c_str(),
        scene.bvh.size(),
        leaves,
        maxDepth,
        avg
    );
}

/* The slab test: whether the ray meets the box within [tMin, tMax], and
 * where it enters (tEnter). The far distance is widened by 2 gamma_3 (pbrt)
 * so that rounding never drops a box whose primitive the exact test
 * would hit; a direction component of 0 tests the origin against the slab. */
bool rayHitsBox(const AABB &b, const Ray &ray, const Vec3 &invD, float tMax, float &tEnter)
{
    const float kWiden = 1.0f + 2.0f * (3.0f * 0.5f * std::numeric_limits<float>::epsilon()) /
                                    (1.0f - 3.0f * 0.5f * std::numeric_limits<float>::epsilon());
    float t0 = ray.tMin, t1 = tMax;
    for (int k = 0; k < 3; ++k) {
        if (ray.d[k] == 0.0f) {
            if (ray.o[k] < b.min[k] || ray.o[k] > b.max[k])
                return false;
            continue;
        }
        float tNear = (b.min[k] - ray.o[k]) * invD[k];
        float tFar = (b.max[k] - ray.o[k]) * invD[k];
        if (tNear > tFar)
            std::swap(tNear, tFar);
        tFar *= kWiden;
        t0 = tNear > t0 ? tNear : t0;
        t1 = tFar < t1 ? tFar : t1;
        if (t0 > t1)
            return false;
    }
    tEnter = t0;
    return true;
}

/* One primitive of a leaf, through the same tests brute force uses. */
bool intersectPrim(const Ray &ray, const Scene &scene, int prim, Hit &hit, int skipDrawCall)
{
    const size_t nSpheres = scene.spheres.size();
    if ((size_t)prim < nSpheres) {
        const Sphere &sphere = scene.spheres[(size_t)prim];
        if (sphere.drawCall == skipDrawCall)
            return false;
        return intersectSphere(ray, sphere, sphere.drawCall, scene.drawCalls[(size_t)sphere.drawCall], hit, prim);
    }
    const Triangle &triangle = scene.triangles[(size_t)prim - nSpheres];
    const Mesh &mesh = scene.meshes[(size_t)triangle.mesh];
    if (mesh.drawCall == skipDrawCall)
        return false;
    return intersectTriangle(ray, triangle, mesh, hit, prim);
}

/* Walk the BVH. anyHit: stop at the first hit (shadow rays); otherwise the
 * nearest, visiting the nearer child first and skipping boxes beyond the
 * hit so far. Returns whether `hit` was updated. */
bool traverseBvh(const Ray &ray, const Scene &scene, Hit &hit, int skipDrawCall, bool anyHit)
{
    const Vec3 invD(1.0f / ray.d.x, 1.0f / ray.d.y, 1.0f / ray.d.z);
    int stack[kBvhStackSize];
    int top = 0;
    stack[top++] = 0;
    bool found = false;
    float tEnter;
    while (top > 0) {
        const BVHNode &node = scene.bvh[(size_t)stack[--top]];
        if (!rayHitsBox(node.bounds, ray, invD, std::min(ray.tMax, hit.t), tEnter))
            continue;
        if (node.isLeaf()) {
            for (int i = node.first; i < node.first + node.count; ++i)
                if (intersectPrim(ray, scene, scene.bvhPrims[(size_t)i], hit, skipDrawCall)) {
                    found = true;
                    if (anyHit)
                        return true;
                }
            continue;
        }
        const int a = (int)(&node - scene.bvh.data()) + 1, b = node.second;
        if (top + 2 > kBvhStackSize) { /* cannot happen with kBvhMaxDepth; checked anyway */
            std::fprintf(stderr, "BVH stack overflow\n");
            std::abort();
        }
        if (anyHit) {
            stack[top++] = b;
            stack[top++] = a;
            continue;
        }
        /* nearer child on top of the stack, so it is visited first */
        float ta = 0, tb = 0;
        const float tLimit = std::min(ray.tMax, hit.t);
        const bool hitA = rayHitsBox(scene.bvh[(size_t)a].bounds, ray, invD, tLimit, ta);
        const bool hitB = rayHitsBox(scene.bvh[(size_t)b].bounds, ray, invD, tLimit, tb);
        if (hitA && hitB) {
            if (ta <= tb) {
                stack[top++] = b;
                stack[top++] = a;
            } else {
                stack[top++] = a;
                stack[top++] = b;
            }
        } else if (hitA)
            stack[top++] = a;
        else if (hitB)
            stack[top++] = b;
    }
    return found;
}

/* Whether the BVH is to be used: built, and not turned off by --no-accel. */
bool useBvh(const Scene &scene) { return !options.noAccel && !scene.bvh.empty(); }

/* The nearest hit of the ray in the whole scene, spheres and triangles
 * alike, by brute force over every primitive (no BVH yet, Workflow step
 * 14). One Hit is shared by both loops: each intersect function accepts
 * only a hit nearer than the one already there, so what is left at the end
 * is the nearest, and occlusion between spheres and triangles is right. */
bool intersectScene(const Ray &ray, const Scene &scene, Hit &hit, int skipDrawCall)
{
    /* --time-limit: once the time is up, no ray finds anything, so the
     * pixel in progress ends within one ray (timer.h); the worker then
     * drops the sample it was in. */
    if (RenderBudget::timeUp()) {
        return false;
    }
    if (useBvh(scene))
        return traverseBvh(ray, scene, hit, skipDrawCall, false);

    /* --no-accel: every primitive, for checking the BVH and timing it */
    bool found = false;
    for (size_t i = 0; i < scene.spheres.size(); ++i) {
        const Sphere &sphere = scene.spheres[i];
        if (sphere.drawCall == skipDrawCall)
            continue;
        if (intersectSphere(ray, sphere, sphere.drawCall, scene.drawCalls[(size_t)sphere.drawCall], hit, (int)i))
            found = true;
    }
    for (size_t i = 0; i < scene.triangles.size(); ++i) {
        const Triangle &triangle = scene.triangles[i];
        const Mesh &mesh = scene.meshes[(size_t)triangle.mesh];
        if (mesh.drawCall == skipDrawCall)
            continue;
        if (intersectTriangle(ray, triangle, mesh, hit, (int)(scene.spheres.size() + i)))
            found = true;
    }
    return found;
}

/* kRayEpsilon, the offset that keeps a secondary ray off the surface it
 * starts on, is in integrator.h: the integrators use it too. */

/* Whether anything lies on the ray within [tMin, tMax]: an any-hit test for
 * shadow rays (Whitted Illumination handout, section 4). The first hit ends
 * the search, nearest or not. skipDrawCall names a draw call whose
 * primitives are ignored (the emitter a stand-in light sits inside), -1
 * for none. Transparent blockers block completely. Brute force, like
 * intersectScene, until the BVH. */
bool occluded(const Ray &ray, const Scene &scene, int skipDrawCall)
{
    /* --time-limit: no blocker once the time is up, as intersectScene. */
    if (RenderBudget::timeUp()) {
        return false;
    }
    if (useBvh(scene)) {
        Hit hit;
        return traverseBvh(ray, scene, hit, skipDrawCall, true);
    }

    for (size_t i = 0; i < scene.spheres.size(); ++i) {
        const Sphere &sphere = scene.spheres[i];
        if (sphere.drawCall == skipDrawCall)
            continue;
        Hit hit;
        if (intersectSphere(ray, sphere, sphere.drawCall, scene.drawCalls[(size_t)sphere.drawCall], hit, (int)i))
            return true; /* cutouts were run inside: a hole lets the shadow ray through */
    }
    for (size_t i = 0; i < scene.triangles.size(); ++i) {
        const Triangle &triangle = scene.triangles[i];
        const Mesh &mesh = scene.meshes[(size_t)triangle.mesh];
        if (mesh.drawCall == skipDrawCall)
            continue;
        Hit hit;
        if (intersectTriangle(ray, triangle, mesh, hit, (int)(scene.spheres.size() + i)))
            return true;
    }
    return false;
}

/* The irradiance E and the unit direction L (from P toward the light) that
 * one light delivers at P (Whitted Illumination handout, section 3), and
 * the distance d to it (infinite for a directional light). Returns false
 * when it delivers nothing: outside a spot's cone or past its reach. */
bool lightAt(const Light &light, const Vec3 &P, Vec3 &E, Vec3 &L, float &d)
{
    if (light.type == LightType::Directional) {
        L = -light.direction; /* direction is where the light travels */
        E = light.intensity;  /* the irradiance, the same everywhere */
        d = std::numeric_limits<float>::infinity();
        return true;
    }

    /* Point, spot (and, later, the emitters' stand-ins): I / d^2 */
    const Vec3 toLight = light.position - P;
    const float d2 = lengthSquared(toLight);
    if (!(d2 > 0))
        return false;
    d = std::sqrt(d2);
    L = toLight / d;
    E = light.intensity / d2;

    if (light.type == LightType::Emissive && light.oneSided) {
        /* a flat emitter's stand-in shines forward only: I(w) = Le A max(n . w, 0),
         * w the direction from the light toward P */
        const float c = dot(light.normal, -L);
        if (!(c > 0))
            return false;
        E = E * c;
    }

    if (light.type == LightType::Spot) {
        /* cone: 1 inside cone - penumbra, 0 outside the cone, smoothstep
         * u^2 (3 - 2u) of the cosine's position in between */
        const float c = dot(light.direction, -L); /* axis . (light toward P) */
        float cone;
        if (c >= light.cosInner)
            cone = 1.0f;
        else if (c <= light.cosOuter)
            cone = 0.0f;
        else {
            const float u = (c - light.cosOuter) / (light.cosInner - light.cosOuter);
            cone = u * u * (3.0f - 2.0f * u);
        }
        /* reach: (1 - (d / dmax)^2)^2 before dmax, 0 beyond, 1 for dmax = 0 */
        float reach = 1.0f;
        if (light.maxDistance > 0) {
            if (d >= light.maxDistance)
                reach = 0.0f;
            else {
                const float r = 1.0f - d2 / (light.maxDistance * light.maxDistance);
                reach = r * r;
            }
        }
        if (!(cone * reach > 0))
            return false;
        E = E * (cone * reach);
    }
    return true;
}

/* The shadow ray toward a light (Whitted Illumination handout, section 4):
 * from P + Ng eps, Ng facing the light, up to d - eps for a point, spot or
 * stand-in light and without end for a directional one; depth -1 marks it
 * a shadow ray (the cutout shaders' convention). */
Ray shadowRay(const Light &light, const Vec3 &P, const Vec3 &Ng, const Vec3 &L, float d)
{
    const float tMax = light.type == LightType::Directional ? std::numeric_limits<float>::infinity() : d - kRayEpsilon;
    return Ray(P + Ng * kRayEpsilon, L, 0.0f, tMax, -1);
}

/* The draw call a shadow ray toward this light ignores: a stand-in sits
 * inside its own emitter. -1 for the other lights. */
int shadowSkip(const Light &light) { return light.type == LightType::Emissive ? light.drawCall : -1; }

/* Whether light j reaches P, in the handout's order: the light's range
 * (a spot's cone and reach, a flat emitter's back), the geometric horizon
 * (Ng . L <= 0: no shadow ray), then the shadow ray. Ng faces the ray.
 * Shared by the shading and --aov shadow, so the two always agree.
 * LightReach and the declaration are in integrator.h. */
LightReach lightReach(const Scene &scene, const Light &light, const Vec3 &P, const Vec3 &Ng, Vec3 &E, Vec3 &L,
                      float &d)
{
    if (!lightAt(light, P, E, L, d))
        return LightReach::OutOfReach;
    if (dot(Ng, L) <= 0)
        return LightReach::Behind;
    if (occluded(shadowRay(light, P, Ng, L, d), scene, shadowSkip(light)))
        return LightReach::Shadowed;
    return LightReach::Visible;
}

static bool buildEnvironmentDistribution(int handle, EnvironmentDistribution &dist)
{
    dist = EnvironmentDistribution();

    int w = 0;
    int h = 0;

    if (!textureSize(handle, w, h) || w <= 0 || h <= 0)
        return false;

    dist.width = w;
    dist.height = h;

    const size_t count = size_t(w) * size_t(h);

    std::vector<double> luminance(count, 0.0);

    dist.weights.resize(count);
    dist.rowCDF.resize(size_t(h) + 1);
    dist.columnCDF.resize(size_t(h) * (size_t(w) + 1));

    // Step 2: each texel's luminance, 0.2126 R + 0.7152 G + 0.0722 B.
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            float rgba[4];
            textureTexel(handle, x, y, rgba);
            luminance[size_t(y) * w + x] = 0.2126f * rgba[0] + 0.7152f * rgba[1] + 0.0722f * rgba[2];
        }

    // Step 3: the weight, the largest luminance of the 3 x 3 neighborhood
    // (wrapping in s, clamped in t) times sin(theta) at the row's center.
    // Kept as floats (handout 11.2); every sum in double.
    const double pi = 3.14159265358979323846;
    double sum = 0.0;
    for (int y = 0; y < h; ++y) {
        const double theta = pi * (double(y) + 0.5) / double(h);
        for (int x = 0; x < w; ++x) {
            double maximum = 0.0;
            for (int dy = -1; dy <= 1; ++dy) {
                const int yy = std::clamp(y + dy, 0, h - 1);
                for (int dx = -1; dx <= 1; ++dx) {
                    const int xx = (x + dx + w) % w;
                    maximum = std::max(maximum, luminance[size_t(yy) * w + xx]);
                }
            }
            const size_t index = size_t(y) * w + x;
            dist.weights[index] = (float)(maximum * std::sin(theta));
            sum += dist.weights[index];
        }
    }

    // The floor: a millionth of the mean before it is added, and 1e-20, so
    // that no weight is zero (an all-black map then samples uniformly).
    const double floorWeight = 1e-6 * sum / double(count);
    double total = 0.0;
    for (double &weight : dist.weights) {
        weight = (float)(weight + floorWeight + 1e-20);
        total += weight;
    }
    if (!(total > 0.0))
        return false;
    dist.totalWeight = total;

    // Step 4: the marginal over rows and a conditional per row, in double,
    // each starting at 0 and ending at exactly 1.
    dist.rowCDF[0] = 0.0;
    double runningRows = 0.0;
    for (int y = 0; y < h; ++y) {
        const size_t base = size_t(y) * (size_t(w) + 1);
        dist.columnCDF[base] = 0.0;
        double runningColumns = 0.0;
        for (int x = 0; x < w; ++x) {
            runningColumns += dist.weights[size_t(y) * w + x];
            dist.columnCDF[base + x + 1] = runningColumns;
        }
        for (int x = 1; x <= w; ++x)
            dist.columnCDF[base + x] /= runningColumns; /* > 0: every weight is */
        dist.columnCDF[base + w] = 1.0;
        runningRows += runningColumns;
        dist.rowCDF[size_t(y) + 1] = runningRows / total;
    }
    dist.rowCDF[size_t(h)] = 1.0;
    return true;
}


/* The emitters' stand-in point lights, added after the scene's own lights at rtWorldEnd: one per
 * draw call whose bound material emits, with Le that emission.
 * Zero-area triangles count neither for the area, the centroid nor the
 * flatness test; a draw call with no area gets no light. */
void addEmitterLights()
{
    const float kPi = 3.14159265358979323846f;
    Scene &scene = state.scene;

    const size_t firstEmitter = scene.lights.size();

    for (size_t dci = 0; dci < scene.drawCalls.size(); ++dci) {
        const DrawCall &dc = scene.drawCalls[dci];
        if (!dc.emissive)
            continue;
        const Vec3 Le(dc.material.emission);

        Light light;
        light.type = LightType::Emissive;
        light.drawCall = (int)dci;
        light.emission = Le; // HW3
        bool made = false;

        for (size_t si = 0; si < scene.spheres.size(); ++si) {
            const Sphere &sphere = scene.spheres[si];

            if (sphere.drawCall != (int)dci)
                continue;

            const Mat4 &M = dc.objectToWorld;
            const float meanScale = (length(M.vector(Vec3(1, 0, 0))) + length(M.vector(Vec3(0, 1, 0))) +
                                     length(M.vector(Vec3(0, 0, 1)))) / 3.0f;
            const float r = sphere.radius * meanScale;
            if (!(r > 0))
                break;
            light.position = M.point(Vec3(0, 0, 0));

            light.sphereEmitter = true;
            light.emitterSphere = static_cast<int>(si);
            light.sphereRadius = r;
            light.extent = r; // HW3 Step 12

            light.intensity = Le * (kPi * r * r);
            made = true;
            break;
        }

        for (size_t mi = 0; mi < scene.meshes.size(); ++mi) {
            const Mesh &mesh = scene.meshes[mi];

            if (made || mesh.drawCall != (int)dci)
                continue;
            float area = 0;
            Vec3 centroid(0.0f), n0(0.0f);
            bool haveN0 = false, flat = true;
            for (int k = mesh.firstTriangle; k < mesh.firstTriangle + mesh.triangleCount; ++k) {
                const Triangle &tri = scene.triangles[(size_t)k];
                const Vec3 c = cross(tri.e1, tri.e2);
                const float a = 0.5f * length(c);
                if (!(a > 0))
                    continue; /* zero area: skipped */
                const Vec3 ni = c / (2.0f * a);
                if (!haveN0) {
                    n0 = ni;
                    haveN0 = true;
                } else if (!(dot(ni, n0) > 0.9998f))
                    flat = false;
                area += a;

                // HW3: keep triangle order and cumulative areas.
                light.emitterTriangles.push_back(k);
                light.cumulativeAreas.push_back(area);

                centroid += (tri.p0 + (tri.e1 + tri.e2) / 3.0f) * a;
            }
            if (!(area > 0))
                break;

            // HW3: mesh emitter information.
            light.meshEmitter = true;
            light.emitterMesh = (int)mi;
            light.totalArea = area;

            light.position = centroid / area;

            // HW3 Step 12: the farthest vertex of the emitter's triangles from the centroid.
            for (int k : light.emitterTriangles) {
                const Triangle &tri = scene.triangles[(size_t)k];
                const Vec3 v[3] = {tri.p0, tri.p0 + tri.e1, tri.p0 + tri.e2};
                for (const Vec3 &p : v)
                    light.extent = std::max(light.extent, length(p - light.position));
            }
            if (flat) {
                light.oneSided = true;
                light.normal = n0;
                light.intensity = Le * area;
            } else
                light.intensity = Le * (area / 4.0f);
            made = true;
            break;
        }

        if (made)
            scene.lights.push_back(light);
        else
            std::fprintf(stderr, "%s: emissive draw call %zu has no area, no light made for it\n", options.scene, dci);
    }

    std::stable_partition(
        scene.lights.begin() + firstEmitter,
        scene.lights.end(),
        [](const Light &light) {
            return light.sphereEmitter;
        }
    );
}

/* What a ray that leaves the scene returns, at any depth (Whitted
 * Illumination handout, section 9): the background, or with rtEnvironment
 * the latitude-longitude map's radiance in the ray's direction. The
 * direction is turned by -rotateY about +y (the map turns by +rotateY, as
 * rtRotate turns a textured sphere), then looked up at the sphere's u and
 * v of that direction (Intersection handout, section 2.4):
 *     u = fract(atan2(d.x, d.z) / 2pi),  v = acos(clamp(d.y, -1, 1)) / pi,
 * and scaled by rtEnvironment's scale. The map and the background come from
 * the World (integrator.h), which rtWorldEnd fills from the graphics state. */
Vec3 environmentRadiance(const World &world, const Vec3 &dir)
{
    if (world.environment < 0)
        return world.background;

    const float kPi = 3.14159265358979323846f;
    const Vec3 d = normalize(Mat4::rotate(-world.environmentRotateY, 0, 1, 0).vector(dir));
    float u = std::atan2(d.x, d.z) / (2.0f * kPi);
    u -= std::floor(u); /* fract: into [0, 1) */
    const float v = std::acos(std::min(1.0f, std::max(-1.0f, d.y))) / kPi;

    float rgba[4];
    textureLookupLatLong(world.environment, u, v, rgba);
    return Vec3(rgba[0], rgba[1], rgba[2]) * world.environmentScale;
}

/* The shading (traceRay of HW2) is in the integrators: whittedRadiance in
 * whitted.cpp and cookRadiance in cook.cpp, behind integrator.h. */

/* A sphere of the given radius at the CTM's origin. */
RtVoid rtSphere(RtFloat radius)
{
    if (!(radius > 0)) {
        std::fprintf(stderr, "%s: rtSphere with radius %g, skipped\n", options.scene, radius);
        return;
    }
    /* The draw call: everything copied now, since the CTM, the material and
     * the shaders may change after this call. */
    DrawCall dc;
    dc.objectToWorld = ctm();
    dc.worldToObject = dc.objectToWorld.inverse();
    dc.material = state.material;
    dc.anisotropic = state.anisotropic;
    dc.roughnessU = state.roughnessU;
    dc.roughnessV = state.roughnessV;
    dc.surface = state.surface;
    dc.cutout = state.cutout;
    dc.emissive = state.material.emission[0] > 0 || state.material.emission[1] > 0 ||
                  state.material.emission[2] > 0;
    state.scene.drawCalls.push_back(dc);

    /* The sphere, naming the draw call just added. */
    Sphere sphere;
    sphere.radius = radius;
    sphere.drawCall = (int)state.scene.drawCalls.size() - 1;
    state.scene.spheres.push_back(sphere);
}

/* ntris triangles over nverts vertices, counterclockwise from outside; N,
 * st and Cs may be NULL. Vertices go through the CTM, normals through its
 * inverse transpose; each triangle keeps its first vertex, two edges and
 * constant tangents (Intersection handout). A mirroring CTM (a negative
 * determinant, ctm().determinant3()) swaps the winding so the outside
 * stays outside; a bad index skips the triangle. */
RtVoid rtTriangleMesh(RtInt nverts, const RtPoint P[], const RtNormal N[], const RtFloat st[], const RtColor Cs[],
                      RtInt ntris, const RtInt indices[])
{
    if (nverts <= 0 || ntris <= 0 || !P || !indices)
        return;
    /* The draw call: everything copied now, as in rtSphere. */
    DrawCall dc;
    dc.objectToWorld = ctm();
    dc.worldToObject = dc.objectToWorld.inverse();
    dc.material = state.material;
    dc.anisotropic = state.anisotropic;
    dc.roughnessU = state.roughnessU;
    dc.roughnessV = state.roughnessV;
    dc.surface = state.surface;
    dc.cutout = state.cutout;
    dc.emissive = state.material.emission[0] > 0 || state.material.emission[1] > 0 ||
                  state.material.emission[2] > 0;
    state.scene.drawCalls.push_back(dc);
    const int drawCallIndex = (int)state.scene.drawCalls.size() - 1;

    /* The mesh, baked to world space. */
    const Mat4 &toWorld = dc.objectToWorld;
    const Mat4 normalMatrix = dc.worldToObject.transposed();

    Mesh mesh;
    mesh.drawCall = drawCallIndex;
    mesh.P.resize((size_t)nverts);
    for (int i = 0; i < nverts; ++i)
        mesh.P[(size_t)i] = toWorld.point(Vec3(P[i]));
    if (N) {
        mesh.N.resize((size_t)nverts);
        for (int i = 0; i < nverts; ++i)
            mesh.N[(size_t)i] = normalize(normalMatrix.vector(Vec3(N[i])));
    }
    if (st)
        mesh.st.assign(st, st + 2 * (size_t)nverts);
    if (Cs) {
        mesh.Cs.resize((size_t)nverts);
        for (int i = 0; i < nverts; ++i)
            mesh.Cs[(size_t)i] = Vec3(Cs[i]);
    }

    /* The triangles. */
    const bool mirrored = toWorld.determinant3() < 0;
    const int meshIndex = (int)state.scene.meshes.size();
    mesh.firstTriangle = (int)state.scene.triangles.size();
    int skipped = 0;
    for (int k = 0; k < ntris; ++k) {
        int i0 = indices[3 * k], i1 = indices[3 * k + 1], i2 = indices[3 * k + 2];
        if (i0 < 0 || i0 >= nverts || i1 < 0 || i1 >= nverts || i2 < 0 || i2 >= nverts) {
            ++skipped;
            continue;
        }
        if (mirrored)
            std::swap(i1, i2);

        Triangle tri;
        tri.p0 = mesh.P[(size_t)i0];
        tri.e1 = mesh.P[(size_t)i1] - tri.p0;
        tri.e2 = mesh.P[(size_t)i2] - tri.p0;

        /* The tangents dP/ds and dP/dt from e1 = ds1 dPdu + dt1 dPdv,
         * e2 = ds2 dPdu + dt2 dPdv (world space, as e1 and e2 are); zero
         * without st or when the st are degenerate. */
        tri.dPdu = Vec3(0, 0, 0);
        tri.dPdv = Vec3(0, 0, 0);
        if (mesh.hasTexCoords()) {
            const float ds1 = mesh.st[2 * (size_t)i1] - mesh.st[2 * (size_t)i0];
            const float ds2 = mesh.st[2 * (size_t)i2] - mesh.st[2 * (size_t)i0];
            const float dt1 = mesh.st[2 * (size_t)i1 + 1] - mesh.st[2 * (size_t)i0 + 1];
            const float dt2 = mesh.st[2 * (size_t)i2 + 1] - mesh.st[2 * (size_t)i0 + 1];
            const float det = ds1 * dt2 - dt1 * ds2;
            if (std::fabs(det) > 1e-12f) {
                const float inv = 1.0f / det;
                tri.dPdu = (tri.e1 * dt2 - tri.e2 * dt1) * inv;
                tri.dPdv = (tri.e2 * ds1 - tri.e1 * ds2) * inv;
            }
        }
        tri.v[0] = i0;
        tri.v[1] = i1;
        tri.v[2] = i2;
        tri.mesh = meshIndex;
        state.scene.triangles.push_back(tri);
    }
    mesh.triangleCount = (int)state.scene.triangles.size() - mesh.firstTriangle;
    if (skipped > 0)
        std::fprintf(stderr, "%s: rtTriangleMesh: %d of %d triangles have an index outside [0, %d), skipped\n",
                     options.scene, skipped, (int)ntris, (int)nverts);

    state.scene.meshes.push_back(std::move(mesh));
}

/* textures --------------------------------------------------------------- */

/* The texture table is given (texture.h): textureLoad reads the file
 * through readImage (image.h: PNG, JPEG, BMP, TGA, HDR and PFM as linear
 * floats, the 8-bit color channels decoded from sRGB when asked), trying
 * the path as given and then under textures/, and returns a handle (-1
 * with a message when it cannot); handles live until rtEnd. */
RtInt rtMakeTexture(const char *file, RtInt srgb) { return textureLoad(file ? file : "", srgb != 0); }

/* Bilinear lookup with repeat wrap; s left to right, t top to bottom (t = 0
 * is the top row); alpha 1 when the image has none. Given (texture.h). */
RtVoid rtTexture(RtInt handle, RtFloat s, RtFloat t, RtFloat rgba[4]) { textureLookup(handle, s, t, rgba); }

/* [HW3] calls ------------------------------------------------------------- */

/* Stored in the graphics state; whitted ignores all four. cook (HW3)
 * reads the lens, the sampler and the AO distance; the portal is HW3 extra
 * credit, read by no integrator yet. */
RtVoid rtLens(RtFloat radius, RtFloat focusDistance)
{
    state.lensRadius = std::max(0.0f, radius);
    state.focusDistance = focusDistance > 0 ? focusDistance : 1;
}

RtVoid rtSampler(const char *name)
{
    const std::string s = name ? name : "";
    if (s == "independent" || s == "stratified" || s == "halton" || s == "sobol")
        state.sampler = s;
    else
        std::fprintf(stderr, "%s: rtSampler(\"%s\"): not a sampler, keeping %s\n", options.scene, s.c_str(),
                     state.sampler.c_str());
}

RtVoid rtAmbientOcclusion(RtFloat maxDistance) { state.aoDistance = std::max(0.0f, maxDistance); }

RtVoid rtEnvironmentPortal(const RtPoint corners[4])
{
    state.hasPortal = corners != NULL;
    for (int i = 0; corners && i < 4; i++) {
        const Vec3 p = ctm().point(Vec3(corners[i]));
        state.portal[i][0] = p.x;
        state.portal[i][1] = p.y;
        state.portal[i][2] = p.z;
    }
}

/* --warptest (HW3) and --bsdftest (HW4): cmdline.cpp calls these instead of
 * rendering. Until those homeworks they only say so. */
int warpTest(const Options &o)
{
    return runWarpTest(o); /* warptest.cpp, given: N samples of the warp, for tools/warptest.py */
}

int bsdfTest(const Options &o)
{   
   return runBsdfTest(o);
}

/* The shading function of an integrator's name (integrator.h): the one
 * place a name becomes an integrator. cmdline.cpp has already refused a
 * name of a later homework. */
ShadingFn integratorFor(const std::string &name)
{
    if (name == "whitted")
        return whittedRadiance;
    if (name == "cook")
        return cookRadiance;
    if (name == "kajiya")
        return kajiyaRadiance;
    return nullptr;
}

/* world ------------------------------------------------------------------ */

/* rtWorldBegin starts a world: the lights and primitives drawn from here to
 * rtWorldEnd are what the image shows. The options and attributes set so
 * far carry over. Returns whether --frames wants this frame; a movie skips
 * the draw calls of one it does not (rt.h). */
RtInt rtWorldBegin(RtInt frame)
{
    clearWorld();
    return options.frameFirst < 0 || (frame >= options.frameFirst && frame <= options.frameLast);
}

/* Build the acceleration structure, render, write the image and print the
 * TIME line (HW2 handout: timing):
 *     TIME <scene> build=<s> render=<s> total=<s> threads=<n>
 * build is the light list and the BVH, render the pixel loop, total
 * includes writing the image; all three come from timer.h's Timer. The
 * command line overrides the scene's format, samples and depth here
 * (options.width, .height, .spp, .maxDepth, .ambient; options.aov picks
 * a debug image, options.lens the lens).
 *
 * The finished pixel loop (Workflow, steps 5 and 15): 16 x 16 tiles handed out from an atomic
 * counter to a pool of std::thread workers, each writing only its tile,
 * so the image is the same at any thread count; traceBegin(px, py) before
 * a pixel and traceEnd() after it (debug.h); the time budget of timer.h
 * (RenderBudget: its tileOrder, expired() before each tile and row, done()
 * per row, report() after the TIME line). Under whitted one ray through
 * each pixel's center, time 0. */
/* The debug images this renderer writes (--aov; debug.h has the encoders).
 * HW3 adds ao. */
static bool isAov(const std::string &name)
{
    static const char *const names[] = {"raydir", "normal", "ng", "depth", "uv", "albedo", "cost", "shadow"};
    for (const char *n : names)
        if (name == n)
            return true;
    return false;
}

RtVoid rtWorldEnd(void)
{
    const bool guides = options.aov == "albedo,normal" &&
                        options.integrator == "kajiya";
    if (guides) {
        /* so the pixel loop renders the frame, not a debug image */
        options.aov.clear();
    }
    Timer total;

    const int w = options.width > 0 ? options.width : state.xres;
    const int h = options.height > 0 ? options.height : state.yres;
    const Camera camera = makeCamera(Vec3(state.eye), Vec3(state.lookat), Vec3(state.up), state.fovy, w, h);
    /* The thin lens (workflow step 7): --lens over rtLens's radius (options.lens
     * is -1 unless given; cmdline.cpp refuses a negative one), always the
     * scene's focus distance. cook only; whitted and the --aov images keep the
     * pinhole. */
    const float lensRadius = options.lens >= 0.0f ? options.lens : state.lensRadius;
    const float focusDistance = state.focusDistance;
    const int threads = threadCount();
    if (!options.aov.empty() && !isAov(options.aov)) {
        std::fprintf(stderr, "%s: --aov %s: not an image this renderer writes; it has raydir, normal, ng, depth, uv, albedo, "
                             "cost and shadow\n", options.scene, options.aov.c_str());
        std::exit(1);
    }

    /* Build: the light list gets the emissive draw calls' stand-ins after the
     * scene's own lights (Whitted Illumination handout, section 3); then the
     * BVH over every primitive (midpoint split), unless --no-accel asks for
     * brute force. */
    // addEmitterLights();
    // if (!options.noAccel)
    //     buildBvh(state.scene);
    // const double build = total.seconds();
    addEmitterLights();
    if (!options.noAccel)
        buildBvh(state.scene);

    const double build = total.seconds();

    if (!options.noAccel)
        printBvhStats(state.scene);

    /* The World the integrator reads (integrator.h), with the command line
     * already applied: --ambient over rtAmbient, --max-depth over
     * rtMaxDepth. */
    World world;
    world.scene = &state.scene;
    world.guides = guides;
    world.ambient = options.ambientSet ? Vec3(options.ambient) : Vec3(state.ambient);
    world.background = Vec3(state.background);
    world.environment = state.environment;
    world.environmentScale = state.environmentScale;
    world.environmentRotateY = state.environmentRotateY;
    world.maxDepth = options.maxDepth >= 0 ? options.maxDepth : state.maxDepth;
    world.lightSamples = std::max(1, options.lightSamples);
    world.isStrategy = options.isStrategy;
    world.envSampling = options.envSampling;
    world.aoDistance = state.aoDistance;

    /* The integrator --integrator names (cook by default at RT_HOMEWORK 3). */
    const ShadingFn radiance = integratorFor(options.integrator);
    if (!radiance) {
        std::fprintf(stderr, "%s: --integrator %s: this renderer has no such integrator (whitted, cook)\n",
                     options.scene, options.integrator.c_str());
        std::exit(1);
    }

    /* Build the environment map's sampling distribution once per image. */
    if ((radiance == cookRadiance || radiance == kajiyaRadiance) && world.environment >= 0)
        buildEnvironmentDistribution(world.environment, world.environmentDist);

    /* What every worker's sampler is made for (Suggested Workflow, step 2):
     * the command line over the scene, --sampler over rtSampler, --spp over
     * rtPixelSamples; --seed is 0 unless given. */
    const std::string samplerName = !options.sampler.empty() ? options.sampler : state.sampler;
    world.independentSampler = (samplerName == "independent");
    const int spp = options.spp > 0 ? options.spp : state.spp;
    const uint64_t seed = options.seed;

    /* TODO: render (Workflow, step 5 on): the pixel loop, one ray through
     * each pixel's center, shaded by the Whitted model. For now, a black
     * image. */
    Timer render;
    std::vector<float> rgb((size_t)w * h * 3, 0.0f);
    std::vector<float> albedo(guides ? rgb.size() : 0, 0.0f);
    std::vector<float> normal(guides ? rgb.size() : 0, 0.0f);
    RenderBudget budget(options.timeLimit); /* --time-limit: the clock starts here (timer.h) */
    if (options.progress)
        budget.progress((long long)w * h); /* --progress: a line every two seconds */
    /* One pixel: its camera ray through the center, and what the image
     * shows there (a debug image by --aov, or the radiance). traceBegin and
     * traceEnd around it, so --trace logs the one pixel it names. */
    /* Whether this run's pixels take spp samples: cook and kajiya beauty images. whitted
     * and the --aov images take one ray through each pixel's center. */
    const bool sampledPixels = options.aov.empty() && (radiance == cookRadiance || radiance == kajiyaRadiance);

    /* Returns whether the pixel was finished. Under --time-limit it is not
     * when the time ran out inside it: the sample in progress is dropped
     * (the searches stopped finding hits, so its value is wrong), the
     * budget is told how many samples had finished (cut), and the pixel is
     * left black, as every pixel never reached. */
    auto renderPixel = [&](Worker &worker, int x, int y) -> bool {
        bool finished = true;
        /* Sample 0, for whitted and the --aov images, which take one ray
         * through the pixel's center and draw nothing from the sampler.
         * cook's beauty image restarts the sampler for each of its spp
         * samples below. */
        worker.sampler->startPixelSample(x, y, 0);
        traceBegin(x, y);

        const Ray ray = generateCameraRay(camera, x, y, w, h);

        const size_t index = 3 * ((size_t)y * w + x);

        RT_TRACE("pixel (%d, %d): camera ray o=(%g, %g, %g) d=(%g, %g, %g)", x, y, RT_V3(ray.o), RT_V3(ray.d));

        // --aov raydir: the camera ray's direction as a color. The beauty image stays black until shading exists.
        if (options.aov == "raydir") {
            float dir[3];
            ray.d.store(dir);
            aovNormalColor(dir, rgb.data() + index);
        } else if (options.aov == "normal") {
            // The nearest hit among every sphere and triangle.
            Hit hit;
            intersectScene(ray, state.scene, hit);

            // The shading normal as a color; a miss stays black.
            if (hit.hit) {
                float n[3];
                hit.N.store(n);
                aovNormalColor(n, rgb.data() + index);
            }
        } else if (options.aov == "depth") {
            Hit hit;
            if (intersectScene(ray, state.scene, hit)) {
                aovDepthColor(hit.t, rgb.data() + index);
            }
        } else if (options.aov == "uv" || options.aov == "albedo") {
            Hit hit;
            if (intersectScene(ray, state.scene, hit)) {
                RtShadeContext ctx;
                fillShadeContext(state.scene, ray, hit, ctx);

                const DrawCall& dc =
                    state.scene.drawCalls[(size_t)hit.drawCall];

                if (dc.surface.fn) {
                    ctx.params = dc.surface.data();
                    dc.surface.fn(&ctx);
                }

                if (options.aov == "uv") {
                    aovUvColor(ctx.u, ctx.v, rgb.data() + index);
                } else {
                    rgb[index]     = ctx.m.albedo[0];
                    rgb[index + 1] = ctx.m.albedo[1];
                    rgb[index + 2] = ctx.m.albedo[2];
                }
            }
        } else if (options.aov == "shadow") {
            Hit hit;
            if (intersectScene(ray, state.scene, hit)) {
                const Vec3 Ng = hit.entering ? hit.Ng : -hit.Ng; // the facing rule
                int unblocked = 0;
                for (const Light &light : state.scene.lights) {
                    Vec3 E, L;
                    float d;
                    if (lightReach(state.scene, light, hit.P, Ng, E, L, d) == LightReach::Visible)
                        ++unblocked;
                }
                aovShadowColor(unblocked, (int)state.scene.lights.size(), rgb.data() + index);
            }
        } else if (sampledPixels) {
            /* Sampled beauty images: spp samples,
             * each a ray through a jittered point of the pixel, averaged in
             * linear radiance (the box filter; the tone map comes later, in
             * writeImage). Every sample draws its dimensions in the fixed
             * order of the Samplers handout, Section 3: the film sample, then
             * the lens sample, drawn even for a pinhole (dimensions 2 and 3,
             * which the thin lens of step 7 reads), then the integrator's dimensions at each hit. */
            Vec3 sum(0.0f);
            Vec3 albedoSum(0.0f);
            Vec3 normalSum(0.0f);
            for (int s = 0; s < spp && finished; ++s) {
                worker.sampler->startPixelSample(x, y, s);
                const Sample2 film = worker.sampler->next2D();
                const Sample2 lens = worker.sampler->next2D();
                const Ray sampleRay = generateThinLensCameraRay(camera, x + film.u, y + film.v, w, h, lens,
                                                                lensRadius, focusDistance);
                RT_TRACE("pixel (%d, %d) sample %d: film (%g %g) lens (%g %g) time 0, ray o=(%g, %g, %g) "
                         "d=(%g, %g, %g)", x, y, s, (double)film.u, (double)film.v, (double)lens.u, (double)lens.v,
                         RT_V3(sampleRay.o), RT_V3(sampleRay.d));
                worker.firstHit = false;
                const Vec3 Ls = radiance(world, sampleRay, 0, worker);
                /* --time-limit: asked after each sample and before adding it,
                 * since a sample the time ran out in is wrong. s samples of
                 * this pixel had finished before it. */
                if (budget.expired()) {
                    budget.cut(s);
                    finished = false;
                    break;
                }
                sum += Ls;
                if (guides && worker.firstHit) {
                    albedoSum += worker.firstAlbedo;
                    float n[3], color[3];
                    worker.firstNormal.store(n);
                    aovNormalColor(n, color);
                    normalSum += Vec3(color);
                }
            }
            if (finished) {
                if (guides) {
                    (albedoSum / (float)spp).store(albedo.data() + index);
                    (normalSum / (float)spp).store(normal.data() + index);
                }
                const Vec3 L = sum / (float)spp;
                L.store(rgb.data() + index);
                RT_TRACE("pixel (%d, %d): value (%g, %g, %g)", x, y, RT_V3(L));
            }
        } else if (options.aov.empty()) {
            // The beauty image under whitted: one ray through the pixel's center, whatever --spp says.
            const Vec3 L = radiance(world, ray, 0, worker);
            /* --time-limit: after whitted's one ray; none had finished before it. */
            if (budget.expired()) {
                budget.cut(0);
                finished = false;
            } else {
                L.store(rgb.data() + index);
                RT_TRACE("pixel (%d, %d): value (%g, %g, %g)", x, y, RT_V3(L));
            }
        }

        /* --aov images are one ray too, written in place above: undone if the
         * time ran out during it. */
        if (finished && !options.aov.empty() && budget.expired()) {
            rgb[index] = rgb[index + 1] = rgb[index + 2] = 0.0f;
            budget.cut(0);
            finished = false;
        }

        traceEnd();
        return finished;
    };

    /* The pixel loop (Workflow, step 15): the image is cut into 16 x 16 tiles
     * (single pixels under --time-limit, budget.tileSize), handed out from an
     * atomic counter, in the order the budget gives (shuffled under
     * --time-limit), to a pool of std::thread workers, one per thread. A
     * worker writes only the pixels of its own tiles, so the image is the
     * same at any thread count. Under a time limit a worker stops before a
     * new tile or row once the budget has expired, and inside a pixel when
     * renderPixel reports it cut short; each finished pixel is reported to
     * the budget (progress and the LIMIT line). */
    const int kTile = budget.tileSize(16);
    const int tilesX = (w + kTile - 1) / kTile, tilesY = (h + kTile - 1) / kTile;
    const int nTiles = tilesX * tilesY;
    const std::vector<int> order = budget.tileOrder(nTiles);
    std::atomic<int> nextTile(0);
    auto worker = [&]() {
        /* This thread's own Worker and sampler, made once. */
        Worker self;
        self.sampler = makeSampler(samplerName, spp, seed);
        for (;;) {
            if (budget.expired())
                return;
            const int k = nextTile.fetch_add(1);
            if (k >= nTiles)
                return;
            const int tile = order[(size_t)k];
            const int x0 = (tile % tilesX) * kTile, y0 = (tile / tilesX) * kTile;
            const int x1 = std::min(w, x0 + kTile), y1 = std::min(h, y0 + kTile);
            for (int y = y0; y < y1; ++y) {
                if (budget.expired())
                    return;
                for (int x = x0; x < x1; ++x) {
                    if (!renderPixel(self, x, y))
                        return; /* the time ran out inside this pixel: stop the worker */
                    budget.done(1);
                }
            }
        }
    };
    std::vector<std::thread> pool;
    pool.reserve((size_t)threads);
    for (int i = 0; i < threads; ++i)
        pool.emplace_back(worker);
    for (std::thread &t : pool)
        t.join();
    budget.finish();
    const double renderTime = render.seconds();

    /* The scene's tone map and exposure, unless the command line says
     * otherwise; a debug image (--aov) is written as it is. */
    const bool aov = !options.aov.empty();
    const std::string tonemap = aov ? "none" : options.tonemap.empty() ? state.tonemap : options.tonemap;
    const float exposure = aov ? 0.0f : options.exposureSet ? options.exposure : state.exposure;
    writeImage(imagePath(state.display), w, h, rgb.data(), options.pfm, tonemap, exposure, options.format,
               aov ? nullptr : state.colorTint, aov ? 0.0f : state.vignette);
    if (guides) {
        const std::string out = options.out;
        const float *guide[2] = {albedo.data(), normal.data()};
        const char *name[2] = {"albedo", "normal"};
        for (int k = 0; k < 2; k++) {
            if (!out.empty()) {
                options.out = out + "_" + name[k];
            }
            const std::string image = std::string(state.display) + "_" + name[k];
            writeImage(imagePath(image), w, h, guide[k], options.pfm);
        }
        options.out = out;
        options.aov = "albedo,normal";
    }

    const char *sceneName = options.scene[0] ? options.scene : state.display.c_str(); /* the simple main sets none */
    std::printf("TIME %s build=%.3f render=%.3f total=%.3f threads=%d\n", sceneName, build, renderTime,
                total.seconds(), threads);
    budget.report(sceneName, renderTime, (long long)w * h, sampledPixels ? spp : 1);
    std::fflush(stdout);

    clearWorld();
}
