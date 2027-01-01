#include <catch2/catch_all.hpp>

#include <test_utils.hpp>

#include <libslic3r/AABBTreeIndirect.hpp>
#include <libslic3r/AABBTreeWide.hpp>
#include <libslic3r/GCode/GpuVisibility.hpp>
#include <libslic3r/Point.hpp>
#include <libslic3r/TriangleMesh.hpp>

#include <igl/Hit.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

using namespace Slic3r;

TEST_CASE("The GPU finds the occluded rays that the CPU finds", "[GpuVisibility]")
{
    // A software device does as well here.
#ifdef _WIN32
    _putenv_s("ORCA_GPU", "any");
#else
    setenv("ORCA_GPU", "any", 1);
#endif
    const std::string device = GpuVisibility::wait_for_device();
    if (device.empty())
        SKIP("There is no GPU");
    INFO("Device: " << device);

    const TriangleMesh mesh = GENERATE(make_cube(20., 20., 20.), make_sphere(20., 0.1), load_model("extruder_idler.obj"), load_model("frog_legs.obj"));
    const indexed_triangle_set &its = mesh.its;
    const auto tree = AABBTreeIndirect::build_aabb_tree_over_indexed_triangle_set(its.vertices, its.indices);
    const AABBTreeIndirect::WideRayTree wide_tree(tree);

    std::mt19937 rng(11);
    std::uniform_real_distribution<float> unit(-1.f, 1.f);
    std::uniform_int_distribution<size_t> pick(0, its.indices.size() - 1);
    const auto direction = [&]() -> Vec3f { return Vec3f(unit(rng), unit(rng), unit(rng) + 0.01f).normalized(); };
    // Along the axes too, where a ray can run along a box or a triangle.
    std::vector<Vec3f> directions { Vec3f::UnitX(), Vec3f::UnitY(), Vec3f::UnitZ() };
    while (directions.size() < 25)
        directions.push_back(direction());

    std::vector<GpuVisibility::Sample> samples;
    for (size_t i = 0; i < 2000; ++ i) {
        const auto &face   = its.indices[pick(rng)];
        const Vec3f center = (its.vertices[face(0)] + its.vertices[face(1)] + its.vertices[face(2)]) / 3.f;
        // From just above a triangle, or from anywhere near it.
        const Vec3f origin = center + (i % 2 == 0 ? Vec3f(0.01f * its_face_normal(its, face)) : Vec3f(5.f * direction()));
        const Vec3f z      = i % 4 < 2 ? direction() : Vec3f(Vec3f::UnitZ());
        const Vec3f y      = i % 4 < 2 ? Vec3f(z.cross(Vec3f::UnitX()).normalized()) : Vec3f(Vec3f::UnitY());
        const Vec3f x      = y.cross(z);
        samples.push_back({ { origin.x(), origin.y(), origin.z() }, { x.x(), x.y(), x.z() }, { y.x(), y.y(), y.z() }, { z.x(), z.y(), z.z() } });
    }

    const auto scene = GpuVisibility::make_scene(wide_tree, its, directions);
    REQUIRE(scene != nullptr);
    std::vector<GpuVisibility::Rays> rays;
    REQUIRE(scene->cast(samples.data(), samples.size(), rays));
    REQUIRE(rays.size() == samples.size());

    size_t blocked = 0, uncertain = 0, different = 0;
    for (size_t s = 0; s < samples.size(); ++ s) {
        const auto  to_vec = [](const std::array<float, 3> &v) { return Vec3f(v[0], v[1], v[2]); };
        for (size_t i = 0; i < directions.size(); ++ i) {
            if ((rays[s].uncertain >> i & 1) != 0) {
                ++ uncertain;
                continue;
            }
            const Vec3f dir = directions[i].x() * to_vec(samples[s].x) + directions[i].y() * to_vec(samples[s].y) + directions[i].z() * to_vec(samples[s].z);
            igl::Hit<float> hit;
            const bool expected = wide_tree.intersect_ray_first_hit(its.vertices, its.indices, to_vec(samples[s].origin).cast<double>(), dir.cast<double>(), hit) &&
                                  its_face_normal(its, hit.id).dot(dir) <= 0;
            blocked   += expected;
            different += expected != ((rays[s].blocked >> i & 1) != 0);
        }
    }
    CAPTURE(uncertain);
    CHECK(blocked > 0);
    CHECK(different == 0);
    // Else the GPU is of little use.
    CHECK(uncertain < samples.size() * directions.size() / 50);
}
