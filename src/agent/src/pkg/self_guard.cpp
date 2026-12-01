#include "lsw/agent/pkg/self_guard.hpp"

#include <algorithm>
#include <cctype>

namespace lsw::agent::pkg {

namespace {

std::string lower(std::string_view s) {
    std::string out{s};
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool has_word(const std::string& text, std::string_view word) {
    std::size_t at = 0;
    while ((at = text.find(word, at)) != std::string::npos) {
        const bool left = at == 0 || std::isalnum(static_cast<unsigned char>(text[at - 1])) == 0;
        const std::size_t end = at + word.size();
        const bool right =
            end >= text.size() || std::isalnum(static_cast<unsigned char>(text[end])) == 0;
        if (left && right) {
            return true;
        }
        at = end;
    }
    return false;
}

bool contains(const std::string& text, std::string_view part) {
    return text.find(part) != std::string::npos;
}

bool starts_with(const std::string& text, std::string_view prefix) {
    return text.rfind(prefix, 0) == 0;
}

bool lsw_own(const std::string& field) {
    return has_word(field, "lsw") || contains(field, "accel-virt") ||
           contains(field, "accelvirt") || contains(field, "linux subsystem for windows");
}

// The winget id is WinFsp.WinFsp; the ARP entry is "WinFsp 2025" (or another year) by
// Navimatics LLC.
bool winfsp(const std::string& id, const std::string& name, const std::string& publisher) {
    return starts_with(id, "winfsp.") || has_word(id, "winfsp") || starts_with(name, "winfsp") ||
           contains(publisher, "navimatics");
}

// virtio-win's installers ("Virtio-win-driver-installer", "Virtio-win-guest-tools", winget
// RedHat.VirtIO) and its drivers as ARP lists them ("Windows Driver Package - Red Hat, Inc.
// (netkvm) Net ...", "Red Hat VirtIO ...").
bool virtio(const std::string& id, const std::string& name, const std::string& publisher) {
    if (contains(id, "virtio") || contains(name, "virtio")) {
        return true;
    }
    const bool red_hat = contains(publisher, "red hat") || contains(name, "red hat");
    return red_hat && (starts_with(name, "windows driver package") ||
                       contains(name, "netkvm") || contains(name, "balloon") ||
                       contains(name, "viofs") || contains(name, "vioser") ||
                       contains(name, "viostor") || contains(name, "vioscsi"));
}

}

std::optional<std::string> SelfGuard::refusal(std::string_view id, std::string_view name,
                                              std::string_view publisher) {
    const std::string i = lower(id);
    const std::string n = lower(name);
    const std::string p = lower(publisher);
    if (lsw_own(i) || lsw_own(n) || lsw_own(p)) {
        return std::string{"LSW needs this: it is LSW's own agent or driver"};
    }
    if (winfsp(i, n, p)) {
        return std::string{"LSW's shared folders need WinFsp"};
    }
    if (virtio(i, n, p)) {
        return std::string{"LSW's network, memory balloon and shared-folder drivers come from "
                           "virtio-win"};
    }
    return std::nullopt;
}

}
