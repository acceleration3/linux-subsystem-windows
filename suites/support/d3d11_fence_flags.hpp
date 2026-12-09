#pragma once

#include <d3d11_3.h>

namespace lsw::suites {
// The Windows SDK's D3D11_FENCE_FLAG values. mingw-w64's d3d11_3.h (14.0.0) defines D3D11_FENCE_FLAG_NONE as 0x1, a
// flag Windows does not define, so a fence the suites asked for with no flags asked real D3D11 for an unknown one.
// Every CreateFence in the suites takes its flags from here.
class D3d11FenceFlags {
public:
    static constexpr D3D11_FENCE_FLAG kNone = static_cast<D3D11_FENCE_FLAG>(0x0);
    static constexpr D3D11_FENCE_FLAG kShared = static_cast<D3D11_FENCE_FLAG>(0x2);
    static constexpr D3D11_FENCE_FLAG kSharedCrossAdapter = static_cast<D3D11_FENCE_FLAG>(0x4);
    static constexpr D3D11_FENCE_FLAG kNonMonitored = static_cast<D3D11_FENCE_FLAG>(0x8);
};

static_assert(D3D11_FENCE_FLAG_SHARED == D3d11FenceFlags::kShared &&
                  D3D11_FENCE_FLAG_SHARED_CROSS_ADAPTER == D3d11FenceFlags::kSharedCrossAdapter &&
                  D3D11_FENCE_FLAG_NON_MONITORED == D3d11FenceFlags::kNonMonitored,
              "the toolchain's d3d11_3.h disagrees with the Windows SDK on a D3D11_FENCE_FLAG it otherwise gets right");
}  // namespace lsw::suites
