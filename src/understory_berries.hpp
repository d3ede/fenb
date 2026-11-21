#pragma once
#include "understory.hpp"

namespace understory {

struct PlantVertex {
    Vertex mesh;
    float berry = 0;
};
static_assert(sizeof(PlantVertex) == 9*sizeof(float));

inline void AppendRedBerries(const Mesh &bush, std::vector<PlantVertex> &vertices, std::vector<WORD> &indices) {
    if (bush.indices.size() != 64*3) return;

    // Anchors on individual branches of Obj_UplesiaBush01. Barycentric positions
    // keep the berries on the loaded mesh and in the same animated bone space.
    struct Cluster {
        unsigned face;
        float u, v, radius;
        bool pair = true;
    };
    constexpr Cluster red[] = {
        {1, .469f, .234f, .030f}, {6, .141f, .422f, .026f},
        {12, .281f, .656f, .027f}, {16, .094f, .359f, .028f},
        {17, .469f, .234f, .030f}, {21, .438f, .359f, .026f, false},
        {36, .281f, .656f, .026f}, {48, .094f, .359f, .028f}
    };
    constexpr float a = .525731f, b = .850651f;
    constexpr float sphere[][3] = {
        {-a,b,0},{a,b,0},{-a,-b,0},{a,-b,0},
        {0,-a,b},{0,a,b},{0,-a,-b},{0,a,-b},
        {b,0,-a},{b,0,a},{-b,0,-a},{-b,0,a}
    };
    constexpr WORD faces[] = {
        0,11,5, 0,5,1, 0,1,7, 0,7,10, 0,10,11,
        1,5,9, 5,11,4, 11,10,2, 10,7,6, 7,1,8,
        3,9,4, 3,4,2, 3,2,6, 3,6,8, 3,8,9,
        4,9,5, 2,4,11, 6,2,10, 8,6,7, 9,8,1
    };
    auto berry = [&](const std::array<float,3> &center, float radius) {
        const auto base = static_cast<WORD>(vertices.size());
        for (const auto &normal : sphere) {
            PlantVertex vertex{};
            vertex.berry = 1;
            for (unsigned axis = 0; axis < 3; ++axis) {
                vertex.mesh.normal[axis] = normal[axis];
                vertex.mesh.position[axis] = center[axis] + radius*normal[axis];
            }
            vertices.push_back(vertex);
        }
        for (WORD index : faces) indices.push_back(static_cast<WORD>(base + index));
    };
    for (const auto &cluster : red) {
        const unsigned first = cluster.face*3;
        const auto &p = bush.vertices[bush.indices[first]].position;
        const auto &q = bush.vertices[bush.indices[first+1]].position;
        const auto &r = bush.vertices[bush.indices[first+2]].position;
        std::array<float,3> center;
        for (unsigned axis = 0; axis < 3; ++axis)
            center[axis] = cluster.u*p[axis] + cluster.v*q[axis] + (1-cluster.u-cluster.v)*r[axis];
        center[1] -= cluster.radius*.55f;
        berry(center,cluster.radius);
        if (!cluster.pair) continue;
        const float length = std::hypot(q[0]-p[0],q[2]-p[2]);
        if (length > .001f) {
            center[0] += (q[0]-p[0])/length*cluster.radius*1.25f;
            center[2] += (q[2]-p[2])/length*cluster.radius*1.25f;
        }
        center[1] -= cluster.radius*.9f;
        berry(center,cluster.radius*.78f);
    }
}

}
