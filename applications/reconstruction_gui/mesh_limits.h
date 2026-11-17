#pragma once

#include <cstddef>

// Shared by the parameter controls and reconstruction validation.
namespace mesh_limits {
constexpr int minimumClosedDepth = 6;
constexpr int maximumClosedDepth = 12;
constexpr std::size_t maximumSampledPoints = 3000000;
}
