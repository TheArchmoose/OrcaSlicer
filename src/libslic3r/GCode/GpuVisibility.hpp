#ifndef slic3r_GpuVisibility_hpp_
#define slic3r_GpuVisibility_hpp_

#include "libslic3r/AABBTreeWide.hpp"
#include "libslic3r/Point.hpp"
#include "libslic3r/TriangleMesh.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Slic3r {

// Casts the visibility rays of the seam placer on a GPU of any vendor, over Direct3D 12, Vulkan or Metal.
//
// A GPU calculates in single precision, where the CPU tests the triangles in double precision. To place the same seams, the
// shader bounds its rounding errors, and leaves the few rays that they could decide, mostly those that pass an edge, to the CPU.
//
// Everything here may fail at any time, for instance because there is no GPU or its driver restarts. The caller casts the rays
// on the CPU then.
class GpuVisibility
{
public:
    // A point to cast the rays from, and the frame of their directions.
    struct Sample
    {
        std::array<float, 3> origin;
        std::array<float, 3> x, y, z;
    };
    // Bit i belongs to the ray i.
    struct Rays
    {
        // The rays that hit the front of a triangle first.
        uint32_t blocked;
        // The rays whose first hit is too close to call, never in blocked.
        uint32_t uncertain;
    };
    static constexpr size_t MAX_RAYS = 32;
    // The most samples of one cast(). Few enough to keep a slow GPU responsive.
    static constexpr size_t MAX_SAMPLES = 8192;

    // The triangles to cast rays at, in the memory of the GPU.
    class Scene
    {
    public:
        virtual ~Scene() = default;
        // Casts the rays of all directions, which are relative to the frame of each sample. Returns false if the GPU failed.
        virtual bool cast(const Sample *samples, size_t count, std::vector<Rays> &out) = 0;
    };

    // Starts looking for a GPU on another thread, the first time it is called.
    static void prepare();
    // Waits for prepare(). Returns the name of the GPU, or an empty string when there is none to use.
    static std::string wait_for_device();
    // Returns null if there is no GPU ready to use, or the scene does not fit it.
    static std::unique_ptr<Scene> make_scene(const AABBTreeIndirect::WideRayTree &tree, const indexed_triangle_set &triangles,
                                             const std::vector<Vec3f> &directions);
};

} // namespace Slic3r

#endif // slic3r_GpuVisibility_hpp_
