#ifndef slic3r_AABBTreeWide_hpp_
#define slic3r_AABBTreeWide_hpp_

#include "AABBTreeIndirect.hpp"

#include <Eigen/Core>
#include <igl/Hit.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace Slic3r {
namespace AABBTreeIndirect {

// Four-way ray casting tree, made by dropping every other level of a binary Tree3f.
// One step tests four boxes at once in single precision. The boxes are padded, so that rounding only ever visits
// more leaves, and the triangles are tested in double precision by the same code as intersect_ray_first_hit().
// Children are searched nearest first. Of the triangles hit at the same distance, the first one in the order of
// the binary tree wins, which is the triangle intersect_ray_first_hit() returns. Only a ray that touches the edge or
// corner of a box can differ: rounding may cost intersect_ray_first_hit() that hit, but not this tree.
class WideRayTree
{
public:
    explicit WideRayTree(const Tree3f &tree)
    {
        if (tree.empty())
            return;
        const auto &bbox = tree.node(0).bbox;
        // Covers rounding the origin to float and subtracting it from a box face.
        m_pad = 1e-6f * std::max(bbox.min().cwiseAbs().maxCoeff(), bbox.max().cwiseAbs().maxCoeff()) + 1e-6f;
        build(tree, 0);
    }

    template<typename VertexType, typename IndexedFaceType>
    bool intersect_ray_first_hit(const std::vector<VertexType> &vertices, const std::vector<IndexedFaceType> &faces,
        const Eigen::Vector3d &origin, const Eigen::Vector3d &dir, igl::Hit<float> &hit, const double eps = 0.000001) const
    {
        if (m_nodes.empty())
            return false;

        const Eigen::Vector3f origin_f = origin.cast<float>();
        Eigen::Vector3f       inv_dir;
        std::array<int, 3>    enter, leave;
        for (int i = 0; i < 3; ++ i) {
            // Finite for an axis aligned ray too, so that no slab distance is NaN.
            const double inv = 1. / dir(i);
            inv_dir(i) = std::abs(inv) < 1e30 ? float(inv) : std::copysign(1e30f, float(dir(i)));
            enter[i]   = inv_dir(i) < 0.f ? i + 3 : i;
            leave[i]   = inv_dir(i) < 0.f ? i : i + 3;
        }

        struct Entry { int32_t node; float t; };
        // Each level of the tree leaves at most three siblings waiting.
        std::array<Entry, 3 * 32 + 4> stack;
        size_t   stack_size = 0;
        float    min_t      = std::numeric_limits<float>::infinity();
        int32_t  best_leaf  = -1;
        stack[stack_size ++] = { 0, 0.f };
        while (stack_size > 0) {
            const Entry entry = stack[-- stack_size];
            // A leaf at the very distance of the hit may still come first in the order of the binary tree.
            if (entry.t > min_t)
                continue;
            if (entry.node < 0) {
                const int32_t leaf = ~ entry.node;
                const auto   &face = faces[m_leaves[leaf]];
                double t, u, v;
                if (detail::intersect_triangle(origin, dir, vertices[face(0)], vertices[face(1)], vertices[face(2)], t, u, v, eps) && t > 0.) {
                    const float t_f = float(t);
                    if (t_f < min_t || (t_f == min_t && leaf < best_leaf)) {
                        hit       = igl::Hit<float>{ int(m_leaves[leaf]), -1, float(u), float(v), t_f };
                        min_t     = t_f;
                        best_leaf = leaf;
                    }
                }
                continue;
            }
            const Node  &node  = m_nodes[entry.node];
            const Lanes  t_in  = ((node.planes[enter[0]] - origin_f.x()) * inv_dir.x())
                                    .max((node.planes[enter[1]] - origin_f.y()) * inv_dir.y())
                                    .max((node.planes[enter[2]] - origin_f.z()) * inv_dir.z())
                                    .max(0.f) * (1.f - 1e-6f);
            const Lanes  t_out = ((node.planes[leave[0]] - origin_f.x()) * inv_dir.x())
                                    .min((node.planes[leave[1]] - origin_f.y()) * inv_dir.y())
                                    .min((node.planes[leave[2]] - origin_f.z()) * inv_dir.z()) * (1.f + 1e-6f);
            // Keep the pushed children sorted, the nearest on top.
            const size_t first = stack_size;
            for (int i = 0; i < node.num_children; ++ i)
                if (t_in(i) <= t_out(i) && t_in(i) <= min_t) {
                    size_t pos = stack_size ++;
                    for (; pos > first && stack[pos - 1].t < t_in(i); -- pos)
                        stack[pos] = stack[pos - 1];
                    stack[pos] = { node.children[i], t_in(i) };
                }
            assert(stack_size <= stack.size());
        }
        return best_leaf >= 0;
    }

    using Lanes = Eigen::Array<float, 4, 1>;

    struct Node {
        // min x, y, z, max x, y, z of the four children
        std::array<Lanes, 6>   planes;
        // Index into m_nodes, or ~index into m_leaves.
        std::array<int32_t, 4> children;
        int32_t                num_children { 0 };
    };

    const std::vector<Node>&   nodes() const { return m_nodes; }
    // Indices of the faces.
    const std::vector<size_t>& leaves() const { return m_leaves; }

private:
    int32_t build(const Tree3f &tree, size_t root)
    {
        const int32_t idx = int32_t(m_nodes.size());
        m_nodes.emplace_back();
        for (Lanes &plane : m_nodes[idx].planes)
            plane.setZero();

        std::array<size_t, 4> sources;
        int                   num_sources = 0;
        if (tree.node(root).is_leaf())
            sources[num_sources ++] = root;
        else
            for (const size_t child : { Tree3f::left_child_idx(root), Tree3f::right_child_idx(root) })
                if (tree.node(child).is_leaf())
                    sources[num_sources ++] = child;
                else {
                    sources[num_sources ++] = Tree3f::left_child_idx(child);
                    sources[num_sources ++] = Tree3f::right_child_idx(child);
                }

        for (int i = 0; i < num_sources; ++ i) {
            const Tree3f::Node &source = tree.node(sources[i]);
            int32_t             child;
            // Leaves are numbered in the order of the binary tree.
            if (source.is_leaf()) {
                child = ~ int32_t(m_leaves.size());
                m_leaves.emplace_back(source.idx);
            } else
                child = build(tree, sources[i]);
            // m_nodes may have been reallocated by the recursion.
            Node &node = m_nodes[idx];
            for (int axis = 0; axis < 3; ++ axis) {
                node.planes[axis](i)     = source.bbox.min()(axis) - m_pad;
                node.planes[axis + 3](i) = source.bbox.max()(axis) + m_pad;
            }
            node.children[i]  = child;
            node.num_children = i + 1;
        }
        return idx;
    }

    std::vector<Node>   m_nodes;
    std::vector<size_t> m_leaves;
    float               m_pad { 0.f };
};

} // namespace AABBTreeIndirect
} // namespace Slic3r

#endif // slic3r_AABBTreeWide_hpp_
