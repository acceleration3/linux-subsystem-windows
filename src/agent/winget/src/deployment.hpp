#pragma once

#include "async_operation.hpp"
#include "lsw/winget/records.hpp"
#include "lsw/winget/request.hpp"

#include <functional>
#include <string>
#include <vector>

namespace lsw::winget {
// The Windows Package Manager's COM API (Microsoft.Management.Deployment) from its out-of-process
// server, which App Installer registers for the logged-on user.
class Deployment {
public:
    using ProgressSink = std::function<void(const ProgressRecord&)>;

    struct Found {
        std::vector<ComPtr<abi::ICatalogPackage>> packages;
        // Per package: the field the query matched, as Records::match_field names it.
        std::vector<std::string> matches;
        bool truncated = false;
    };

    [[nodiscard]] static Deployment activate();

    [[nodiscard]] std::string version() const;

    // Remote catalogs (one by name, or every configured one) joined with what is installed.
    [[nodiscard]] ComPtr<abi::IPackageCatalog> connect(const std::string& source, abi::CompositeSearchBehavior behavior,
                                                       Scope installed_scope) const;

    [[nodiscard]] Found find(abi::IPackageCatalog* catalog, const Request& request) const;
    [[nodiscard]] static PackageRecord describe(abi::ICatalogPackage* package, bool with_versions);
    // describe() plus the default version's manifest and the scopes and architectures that have
    // an installer.
    [[nodiscard]] PackageRecord details(abi::ICatalogPackage* package, bool with_versions) const;

    [[nodiscard]] ResultRecord install(abi::ICatalogPackage* package, const Request& request, Operation op,
                                       const ProgressSink& sink, CancelSource& cancel) const;
    [[nodiscard]] ResultRecord uninstall(abi::ICatalogPackage* package, const Request& request,
                                         const ProgressSink& sink, CancelSource& cancel) const;

private:
    explicit Deployment(ComPtr<abi::IPackageManager> manager) : manager_{std::move(manager)} {}

    template<class I>
    [[nodiscard]] static ComPtr<I> create(const CLSID& clsid, const char* what);

    [[nodiscard]] static ComPtr<abi::IPackageVersionId> pick_version(abi::ICatalogPackage* package,
                                                                     const std::string& version);
    [[nodiscard]] ComPtr<abi::IPackageMatchFilter> filter(abi::PackageMatchField field, abi::PackageFieldMatchOption option,
                                                          const std::string& value) const;

    ComPtr<abi::IPackageManager> manager_;
};

}
