#include "lsw/agent/system/basic_display_plan.hpp"

#include "lsw/agent/util/wide_string.hpp"

#include <cstdlib>
#include <string>

namespace lsw::agent::system {

namespace {
long long distance_to_origin(const BasicDisplayPlan::Path& path) {
    return std::llabs(path.x) + std::llabs(path.y);
}

}  // namespace

bool BasicDisplayPlan::basic_adapter(std::wstring_view adapter_path) {
    return util::WideString::lower(std::wstring{adapter_path}).find(L"\\root#basicdisplay#") !=
           std::wstring::npos;
}

std::optional<BasicDisplayPlan::Plan>
BasicDisplayPlan::without_basic(const std::vector<Path>& active) {
    Plan plan;
    for (std::size_t index = 0; index < active.size(); ++index) {
        if (!active[index].basic_display) {
            plan.keep.push_back(index);
        }
    }
    if (plan.keep.size() == active.size() || plan.keep.empty()) {
        return std::nullopt;
    }
    std::size_t nearest = plan.keep.front();
    for (const std::size_t index : plan.keep) {
        if (distance_to_origin(active[index]) < distance_to_origin(active[nearest])) {
            nearest = index;
        }
    }
    plan.shift_x = -active[nearest].x;
    plan.shift_y = -active[nearest].y;
    return plan;
}

}  // namespace lsw::agent::system
