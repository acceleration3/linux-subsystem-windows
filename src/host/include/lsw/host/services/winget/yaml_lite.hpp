#pragma once

#include <QByteArray>
#include <QString>
#include <nlohmann/json.hpp>
#include <optional>

namespace lsw::host::services::winget {

// The YAML that winget's CDN serves: block mappings and sequences, plain, single- and
// double-quoted scalars over several lines, literal and folded block scalars, simple flow
// sequences and empty flow collections, comments and document markers. Every scalar comes back
// as a string (no number or boolean typing); an empty value, ~ and null come back as null.
// Anchors, aliases, tags and complex keys are not YAML a manifest uses and fail the parse.
[[nodiscard]] std::optional<nlohmann::json> parse_yaml(const QByteArray& text,
                                                       QString* error = nullptr);

}  // namespace lsw::host::services::winget
