#include "lsw/agent/system/basic_display_plan.hpp"

#include "lsw/agent/util/wide_string.hpp"

#include <string>

namespace lsw::agent::system {

bool BasicDisplayPlan::basic_adapter(std::wstring_view adapter_path) {
    return util::WideString::lower(std::wstring{adapter_path}).find(L"\\root#basicdisplay#") !=
           std::wstring::npos;
}

}  // namespace lsw::agent::system
