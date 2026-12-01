#include "deployment.hpp"

#include <objbase.h>

namespace lsw::winget {

namespace {

// The production CLSIDs of winget's out-of-process server (winget-cli
// src/Microsoft.Management.Deployment/Public/ComClsids.h, USE_PROD_CLSIDS).
constexpr CLSID kPackageManager{0xC53A4F16, 0x787E, 0x42A4, {0xB3, 0x04, 0x29, 0xEF, 0xFB, 0x4B, 0xF5, 0x97}};
constexpr CLSID kFindPackagesOptions{0x572DED96, 0x9C60, 0x4526, {0x8F, 0x92, 0xEE, 0x7D, 0x91, 0xD3, 0x8C, 0x1A}};
constexpr CLSID kCreateCompositePackageCatalogOptions{
    0x526534B8, 0x7E46, 0x47C8, {0x84, 0x16, 0xB1, 0x68, 0x5C, 0x32, 0x7D, 0x37}};
constexpr CLSID kInstallOptions{0x1095F097, 0xEB96, 0x453B, {0xB4, 0xE6, 0x16, 0x13, 0x63, 0x7F, 0x3B, 0x14}};
constexpr CLSID kUninstallOptions{0xE1D9A11E, 0x9F85, 0x4D87, {0x9C, 0x17, 0x2B, 0x93, 0x14, 0x3A, 0xDB, 0x8D}};
constexpr CLSID kPackageMatchFilter{0xD02C9DAF, 0x99DC, 0x429C, {0xB5, 0x03, 0x4E, 0x50, 0x4E, 0x4A, 0xB0, 0x00}};

// Records names these enums by their values.
static_assert(static_cast<int>(abi::InstallResultStatus::PackageAgreementsNotAccepted) == 10);
static_assert(static_cast<int>(abi::UninstallResultStatus::ManifestError) == 6);
static_assert(static_cast<int>(abi::PackageInstallProgressState::Finished) == 4);
static_assert(static_cast<int>(abi::PackageUninstallProgressState::Finished) == 3);
static_assert(static_cast<int>(abi::ConnectResultStatus::SourceAgreementsNotAccepted) == 2);
static_assert(static_cast<int>(abi::FindPackagesResultStatus::AccessDenied) == 6);
static_assert(sizeof(abi::InstallProgress) == 40 && sizeof(abi::UninstallProgress) == 16);

template<class Vector, class Item>
std::vector<ComPtr<Item>> items_of(Vector* view, const char* stage) {
    std::vector<ComPtr<Item>> out;
    if (view == nullptr) {
        return out;
    }
    uint32_t size = 0;
    check(view->get_Size(&size), stage, "IVectorView::get_Size");
    out.reserve(size);
    for (uint32_t i = 0; i < size; ++i) {
        ComPtr<Item> item;
        check(view->GetAt(i, item.GetAddressOf()), stage, "IVectorView::GetAt");
        out.push_back(std::move(item));
    }
    return out;
}

std::string metadata(abi::IPackageVersionInfo* info, abi::PackageVersionMetadataField field) {
    HString value;
    if (info == nullptr || FAILED(info->GetMetadata(field, value.put()))) {
        return {};
    }
    return value.utf8();
}

std::string catalog_name(abi::IPackageVersionInfo* info) {
    ComPtr<abi::IPackageCatalog> catalog;
    if (info == nullptr || FAILED(info->get_PackageCatalog(catalog.GetAddressOf())) || !catalog) {
        return {};
    }
    ComPtr<abi::IPackageCatalogInfo> catalog_info;
    if (FAILED(catalog->get_Info(catalog_info.GetAddressOf()))) {
        return {};
    }
    return read_string(catalog_info.Get(), &abi::IPackageCatalogInfo::get_Name);
}

abi::PackageInstallScope install_scope(Scope scope) {
    switch (scope) {
    case Scope::User:
        return abi::PackageInstallScope::User;
    case Scope::Machine:
        return abi::PackageInstallScope::System;
    case Scope::Any:
        break;
    }
    return abi::PackageInstallScope::Any;
}

void put_string(abi::IInstallOptions* options, HRESULT (STDMETHODCALLTYPE abi::IInstallOptions::*setter)(HSTRING),
                const std::string& value, const char* what) {
    if (!value.empty()) {
        HString text{value};
        check((options->*setter)(text.get()), "options", what);
    }
}

}

template<class I>
ComPtr<I> Deployment::create(const CLSID& clsid, const char* what) {
    ComPtr<I> out;
    check(::CoCreateInstance(clsid, nullptr, CLSCTX_LOCAL_SERVER, abi::iid_of<I>,
                             reinterpret_cast<void**>(out.GetAddressOf())),
          "create", what);
    return out;
}

Deployment Deployment::activate() {
    ComPtr<abi::IPackageManager> manager;
    check(::CoCreateInstance(kPackageManager, nullptr, CLSCTX_LOCAL_SERVER, abi::iid_of<abi::IPackageManager>,
                             reinterpret_cast<void**>(manager.GetAddressOf())),
          "activate", "CoCreateInstance(PackageManager)");
    // Lets an installer the server starts take the foreground, as winget's own callers do.
    ::CoAllowSetForegroundWindow(manager.Get(), nullptr);
    return Deployment{std::move(manager)};
}

std::string Deployment::version() const {
    return read_string(try_query<abi::IPackageManager7>(manager_.Get()).Get(), &abi::IPackageManager7::get_Version);
}

ComPtr<abi::IPackageCatalog> Deployment::connect(const std::string& source, abi::CompositeSearchBehavior behavior,
                                                 Scope installed_scope) const {
    auto options = create<abi::ICreateCompositePackageCatalogOptions>(kCreateCompositePackageCatalogOptions,
                                                                      "CoCreateInstance(CreateCompositePackageCatalogOptions)");
    ComPtr<abi::IVector_PackageCatalogReference> catalogs;
    check(options->get_Catalogs(catalogs.GetAddressOf()), "connect", "get_Catalogs");
    const auto add = [&](abi::IPackageCatalogReference* reference) {
        // winget.exe runs with --accept-source-agreements; so does this.
        if (auto agreements = try_query<abi::IPackageCatalogReference3>(reference)) {
            agreements->put_AcceptSourceAgreements(TRUE);
        }
        check(catalogs->Append(reference), "connect", "IVector::Append");
    };
    if (!source.empty()) {
        ComPtr<abi::IPackageCatalogReference> reference;
        HString name{source};
        const HRESULT hr = manager_->GetPackageCatalogByName(name.get(), reference.GetAddressOf());
        if (FAILED(hr) || !reference) {
            throw ComError{FAILED(hr) ? hr : E_INVALIDARG, "connect",
                           "no source named '" + source + "'"};
        }
        add(reference.Get());
    } else {
        ComPtr<abi::IVectorView_PackageCatalogReference> all;
        check(manager_->GetPackageCatalogs(all.GetAddressOf()), "connect", "GetPackageCatalogs");
        for (const auto& reference :
             items_of<abi::IVectorView_PackageCatalogReference, abi::IPackageCatalogReference>(all.Get(), "connect")) {
            add(reference.Get());
        }
    }
    check(options->put_CompositeSearchBehavior(behavior), "connect", "put_CompositeSearchBehavior");
    if (installed_scope != Scope::Any) {
        if (auto scoped = try_query<abi::ICreateCompositePackageCatalogOptions2>(options.Get())) {
            check(scoped->put_InstalledScope(install_scope(installed_scope)), "connect", "put_InstalledScope");
        }
    }
    ComPtr<abi::IPackageCatalogReference> composite;
    check(manager_->CreateCompositePackageCatalog(options.Get(), composite.GetAddressOf()), "connect",
          "CreateCompositePackageCatalog");
    ComPtr<abi::IConnectResult> result;
    check(composite->Connect(result.GetAddressOf()), "connect", "IPackageCatalogReference::Connect");
    auto status = abi::ConnectResultStatus::Ok;
    check(result->get_Status(&status), "connect", "IConnectResult::get_Status");
    if (status != abi::ConnectResultStatus::Ok) {
        HRESULT extended = S_OK;
        if (auto detail = try_query<abi::IConnectResult2>(result.Get())) {
            detail->get_ExtendedErrorCode(&extended);
        }
        throw ComError{extended, "connect",
                       "catalog connect: " + std::string{Records::connect_status(static_cast<int>(status))}};
    }
    ComPtr<abi::IPackageCatalog> catalog;
    check(result->get_PackageCatalog(catalog.GetAddressOf()), "connect", "IConnectResult::get_PackageCatalog");
    return catalog;
}

ComPtr<abi::IPackageMatchFilter> Deployment::filter(abi::PackageMatchField field, abi::PackageFieldMatchOption option,
                                                    const std::string& value) const {
    auto filter = create<abi::IPackageMatchFilter>(kPackageMatchFilter, "CoCreateInstance(PackageMatchFilter)");
    HString text{value};
    check(filter->put_Field(field), "find", "IPackageMatchFilter::put_Field");
    check(filter->put_Option(option), "find", "IPackageMatchFilter::put_Option");
    check(filter->put_Value(text.get()), "find", "IPackageMatchFilter::put_Value");
    return filter;
}

Deployment::Found Deployment::find(abi::IPackageCatalog* catalog, const Request& request) const {
    auto options = create<abi::IFindPackagesOptions>(kFindPackagesOptions, "CoCreateInstance(FindPackagesOptions)");
    if (!request.id.empty()) {
        ComPtr<abi::IVector_PackageMatchFilter> filters;
        check(options->get_Filters(filters.GetAddressOf()), "find", "get_Filters");
        auto by_id = filter(abi::PackageMatchField::Id, abi::PackageFieldMatchOption::EqualsCaseInsensitive, request.id);
        check(filters->Append(by_id.Get()), "find", "IVector::Append");
    }
    if (!request.query.empty()) {
        ComPtr<abi::IVector_PackageMatchFilter> selectors;
        check(options->get_Selectors(selectors.GetAddressOf()), "find", "get_Selectors");
        const auto option = request.exact ? abi::PackageFieldMatchOption::EqualsCaseInsensitive
                                          : abi::PackageFieldMatchOption::ContainsCaseInsensitive;
        auto by_query = filter(abi::PackageMatchField::CatalogDefault, option, request.query);
        check(selectors->Append(by_query.Get()), "find", "IVector::Append");
    }
    if (request.limit != 0) {
        check(options->put_ResultLimit(request.limit), "find", "put_ResultLimit");
    }
    ComPtr<abi::IFindPackagesResult> result;
    check(catalog->FindPackages(options.Get(), result.GetAddressOf()), "find", "IPackageCatalog::FindPackages");
    auto status = abi::FindPackagesResultStatus::Ok;
    check(result->get_Status(&status), "find", "IFindPackagesResult::get_Status");
    if (status != abi::FindPackagesResultStatus::Ok) {
        HRESULT extended = S_OK;
        if (auto detail = try_query<abi::IFindPackagesResult2>(result.Get())) {
            detail->get_ExtendedErrorCode(&extended);
        }
        throw ComError{extended, "find", "find: " + std::string{Records::find_status(static_cast<int>(status))}};
    }
    ComPtr<abi::IVectorView_MatchResult> matches;
    check(result->get_Matches(matches.GetAddressOf()), "find", "IFindPackagesResult::get_Matches");
    Found found;
    for (const auto& match : items_of<abi::IVectorView_MatchResult, abi::IMatchResult>(matches.Get(), "find")) {
        ComPtr<abi::ICatalogPackage> package;
        check(match->get_CatalogPackage(package.GetAddressOf()), "find", "IMatchResult::get_CatalogPackage");
        found.packages.push_back(std::move(package));
        std::string field;
        ComPtr<abi::IPackageMatchFilter> criteria;
        if (SUCCEEDED(match->get_MatchCriteria(criteria.GetAddressOf())) && criteria) {
            auto value = abi::PackageMatchField::CatalogDefault;
            if (SUCCEEDED(criteria->get_Field(&value))) {
                field = Records::match_field(static_cast<int>(value));
            }
        }
        found.matches.push_back(std::move(field));
    }
    boolean exceeded = FALSE;
    result->get_WasLimitExceeded(&exceeded);
    found.truncated = exceeded != FALSE;
    return found;
}

PackageRecord Deployment::describe(abi::ICatalogPackage* package, bool with_versions) {
    PackageRecord p;
    p.id = read_string(package, &abi::ICatalogPackage::get_Id);
    p.name = read_string(package, &abi::ICatalogPackage::get_Name);

    ComPtr<abi::IPackageVersionInfo> installed;
    if (SUCCEEDED(package->get_InstalledVersion(installed.GetAddressOf())) && installed) {
        p.installed = true;
        p.installed_version = read_string(installed.Get(), &abi::IPackageVersionInfo::get_Version);
        p.scope = std::string{Records::installed_scope(metadata(installed.Get(), abi::PackageVersionMetadataField::InstalledScope))};
        p.location = metadata(installed.Get(), abi::PackageVersionMetadataField::InstalledLocation);
        p.publisher = metadata(installed.Get(), abi::PackageVersionMetadataField::PublisherDisplayName);
        p.installer_type = metadata(installed.Get(), abi::PackageVersionMetadataField::InstallerType);
    }
    ComPtr<abi::IPackageVersionInfo> latest;
    if (SUCCEEDED(package->get_DefaultInstallVersion(latest.GetAddressOf())) && latest) {
        p.latest_version = read_string(latest.Get(), &abi::IPackageVersionInfo::get_Version);
        p.source = catalog_name(latest.Get());
        if (p.publisher.empty()) {
            p.publisher = metadata(latest.Get(), abi::PackageVersionMetadataField::PublisherDisplayName);
        }
    }
    boolean update = FALSE;
    if (SUCCEEDED(package->get_IsUpdateAvailable(&update))) {
        p.update_available = update != FALSE;
    }
    if (with_versions) {
        ComPtr<abi::IVectorView_PackageVersionId> versions;
        if (SUCCEEDED(package->get_AvailableVersions(versions.GetAddressOf())) && versions) {
            for (const auto& id :
                 items_of<abi::IVectorView_PackageVersionId, abi::IPackageVersionId>(versions.Get(), "describe")) {
                p.versions.push_back(read_string(id.Get(), &abi::IPackageVersionId::get_Version));
            }
        }
    }
    return p;
}

namespace {

// Windows.System.ProcessorArchitecture values, and winget's names for them.
struct Architecture {
    int32_t value;
    const char* name;
};
constexpr Architecture kArchitectures[] = {{9, "x64"}, {0, "x86"}, {12, "arm64"}};

std::vector<std::string> strings_of(abi::IVectorView_String* view) {
    std::vector<std::string> out;
    uint32_t size = 0;
    if (view == nullptr || FAILED(view->get_Size(&size))) {
        return out;
    }
    for (uint32_t i = 0; i < size; ++i) {
        HString item;
        if (SUCCEEDED(view->GetAt(i, item.put()))) {
            out.push_back(item.utf8());
        }
    }
    return out;
}

}

PackageRecord Deployment::details(abi::ICatalogPackage* package, bool with_versions) const {
    PackageRecord p = describe(package, with_versions);
    p.detailed = true;
    ComPtr<abi::IPackageVersionInfo> latest;
    if (FAILED(package->get_DefaultInstallVersion(latest.GetAddressOf())) || !latest) {
        return p;
    }
    if (auto v4 = try_query<abi::IPackageVersionInfo4>(latest.Get())) {
        ComPtr<abi::ICatalogPackageMetadata> manifest;
        if (SUCCEEDED(v4->GetCatalogPackageMetadata(manifest.GetAddressOf())) && manifest) {
            if (const auto publisher = read_string(manifest.Get(), &abi::ICatalogPackageMetadata::get_Publisher);
                !publisher.empty()) {
                p.publisher = publisher;
            }
            p.description = read_string(manifest.Get(), &abi::ICatalogPackageMetadata::get_Description);
            if (p.description.empty()) {
                p.description = read_string(manifest.Get(), &abi::ICatalogPackageMetadata::get_ShortDescription);
            }
            p.license = read_string(manifest.Get(), &abi::ICatalogPackageMetadata::get_License);
            p.license_url = read_string(manifest.Get(), &abi::ICatalogPackageMetadata::get_LicenseUrl);
            p.homepage = read_string(manifest.Get(), &abi::ICatalogPackageMetadata::get_PackageUrl);
            p.release_notes_url = read_string(manifest.Get(), &abi::ICatalogPackageMetadata::get_ReleaseNotesUrl);
            ComPtr<abi::IVectorView_String> tags;
            if (SUCCEEDED(manifest->get_Tags(tags.GetAddressOf()))) {
                p.tags = strings_of(tags.Get());
            }
        }
        auto options = create<abi::IInstallOptions>(kInstallOptions, "CoCreateInstance(InstallOptions)");
        ComPtr<abi::IPackageInstallerInfo> installer;
        if (SUCCEEDED(v4->GetApplicableInstaller(options.Get(), installer.GetAddressOf())) && installer) {
            auto type = abi::PackageInstallerType::Unknown;
            if (SUCCEEDED(installer->get_InstallerType(&type))) {
                p.installer_type = Records::installer_type(static_cast<int>(type));
            }
        }
    }
    auto v3 = try_query<abi::IPackageVersionInfo3>(latest.Get());
    if (!v3) {
        return p;
    }
    const auto applies = [&](abi::IInstallOptions* options) {
        boolean has = FALSE;
        return SUCCEEDED(v3->HasApplicableInstaller(options, &has)) && has != FALSE;
    };
    for (const auto& [scope, name] : {std::pair{abi::PackageInstallScope::User, "user"},
                                      std::pair{abi::PackageInstallScope::System, "machine"}}) {
        auto options = create<abi::IInstallOptions>(kInstallOptions, "CoCreateInstance(InstallOptions)");
        if (SUCCEEDED(options->put_PackageInstallScope(scope)) && applies(options.Get())) {
            p.scopes.emplace_back(name);
        }
    }
    for (const auto& arch : kArchitectures) {
        auto options = create<abi::IInstallOptions>(kInstallOptions, "CoCreateInstance(InstallOptions)");
        auto v2 = try_query<abi::IInstallOptions2>(options.Get());
        ComPtr<abi::IVector_ProcessorArchitecture> allowed;
        if (!v2 || FAILED(v2->get_AllowedArchitectures(allowed.GetAddressOf())) || !allowed) {
            break;
        }
        allowed->Clear();
        if (SUCCEEDED(allowed->Append(arch.value)) && applies(options.Get())) {
            p.architectures.emplace_back(arch.name);
        }
    }
    return p;
}

ComPtr<abi::IPackageVersionId> Deployment::pick_version(abi::ICatalogPackage* package, const std::string& version) {
    ComPtr<abi::IVectorView_PackageVersionId> versions;
    check(package->get_AvailableVersions(versions.GetAddressOf()), "version", "get_AvailableVersions");
    for (auto& id : items_of<abi::IVectorView_PackageVersionId, abi::IPackageVersionId>(versions.Get(), "version")) {
        if (read_string(id.Get(), &abi::IPackageVersionId::get_Version) == version) {
            return id;
        }
    }
    throw ComError{static_cast<HRESULT>(0x8A150014), "version", "the package has no version '" + version + "'"};
}

ResultRecord Deployment::install(abi::ICatalogPackage* package, const Request& request, Operation op,
                                 const ProgressSink& sink, CancelSource& cancel) const {
    auto options = create<abi::IInstallOptions>(kInstallOptions, "CoCreateInstance(InstallOptions)");
    check(options->put_PackageInstallMode(request.interactive ? abi::PackageInstallMode::Interactive
                                                              : abi::PackageInstallMode::Silent),
          "options", "put_PackageInstallMode");
    check(options->put_PackageInstallScope(install_scope(request.scope)), "options", "put_PackageInstallScope");

    ResultRecord r{.op = op, .id = request.id, .version = request.version};
    if (!request.version.empty()) {
        auto version = pick_version(package, request.version);
        check(options->put_PackageVersionId(version.Get()), "options", "put_PackageVersionId");
    } else {
        r.version = describe(package, false).latest_version;
    }
    put_string(options.Get(), &abi::IInstallOptions::put_PreferredInstallLocation, request.location,
               "put_PreferredInstallLocation");
    put_string(options.Get(), &abi::IInstallOptions::put_LogOutputPath, request.log_path, "put_LogOutputPath");
    put_string(options.Get(), &abi::IInstallOptions::put_ReplacementInstallerArguments, request.override_args,
               "put_ReplacementInstallerArguments");
    if (request.force) {
        auto forced = try_query<abi::IInstallOptions4>(options.Get());
        if (!forced) {
            throw ComError{E_NOINTERFACE, "options", "this winget has no --force for installs"};
        }
        check(forced->put_Force(TRUE), "options", "put_Force");
    }
    if (auto newer = try_query<abi::IInstallOptions5>(options.Get())) {
        // winget.exe runs with --accept-package-agreements; so does this.
        check(newer->put_AcceptPackageAgreements(TRUE), "options", "put_AcceptPackageAgreements");
        if (!request.custom_args.empty()) {
            HString custom{request.custom_args};
            check(newer->put_AdditionalInstallerArguments(custom.get()), "options", "put_AdditionalInstallerArguments");
        }
    } else if (!request.custom_args.empty()) {
        throw ComError{E_NOINTERFACE, "options", "this winget has no --custom"};
    }

    ComPtr<abi::IAsyncOperationWithProgress_InstallResult_InstallProgress> operation;
    if (op == Operation::Upgrade) {
        auto manager3 = try_query<abi::IPackageManager3>(manager_.Get());
        if (!manager3) {
            throw ComError{E_NOINTERFACE, "install", "this winget has no UpgradePackageAsync"};
        }
        check(manager3->UpgradePackageAsync(package, options.Get(), operation.GetAddressOf()), "install",
              "UpgradePackageAsync");
    } else {
        check(manager_->InstallPackageAsync(package, options.Get(), operation.GetAddressOf()), "install",
              "InstallPackageAsync");
    }

    const auto outcome = wait_for<abi::IInstallResult*, abi::InstallProgress>(
        operation.Get(),
        [&sink, op](const abi::InstallProgress& p) {
            sink(ProgressRecord{op, static_cast<int>(p.State), p.BytesDownloaded, p.BytesRequired, p.DownloadProgress,
                                p.InstallationProgress});
        },
        cancel);
    if (outcome.status == abi::wf::AsyncStatus::Canceled) {
        r.cancelled = true;
        return r;
    }
    if (outcome.status != abi::wf::AsyncStatus::Completed) {
        throw ComError{outcome.error, "install", "the operation ended in error"};
    }
    ComPtr<abi::IInstallResult> result;
    check(operation->GetResults(result.GetAddressOf()), "install", "GetResults");
    auto status = abi::InstallResultStatus::Ok;
    check(result->get_Status(&status), "install", "IInstallResult::get_Status");
    r.status = static_cast<int>(status);
    boolean reboot = FALSE;
    result->get_RebootRequired(&reboot);
    r.reboot_required = reboot != FALSE;
    HRESULT extended = S_OK;
    result->get_ExtendedErrorCode(&extended);
    r.extended_error = extended;
    if (auto detail = try_query<abi::IInstallResult2>(result.Get())) {
        detail->get_InstallerErrorCode(&r.installer_error);
    }
    return r;
}

ResultRecord Deployment::uninstall(abi::ICatalogPackage* package, const Request& request, const ProgressSink& sink,
                                   CancelSource& cancel) const {
    auto manager3 = try_query<abi::IPackageManager3>(manager_.Get());
    if (!manager3) {
        throw ComError{E_NOINTERFACE, "uninstall", "this winget has no UninstallPackageAsync"};
    }
    auto options = create<abi::IUninstallOptions>(kUninstallOptions, "CoCreateInstance(UninstallOptions)");
    check(options->put_PackageUninstallMode(request.interactive ? abi::PackageUninstallMode::Interactive
                                                                : abi::PackageUninstallMode::Silent),
          "options", "put_PackageUninstallMode");
    if (!request.version.empty()) {
        auto version = pick_version(package, request.version);
        check(options->put_PackageVersionId(version.Get()), "options", "put_PackageVersionId");
    }
    if (!request.log_path.empty()) {
        HString log{request.log_path};
        check(options->put_LogOutputPath(log.get()), "options", "put_LogOutputPath");
    }
    if (request.force || request.scope != Scope::Any) {
        auto newer = try_query<abi::IUninstallOptions2>(options.Get());
        if (!newer) {
            throw ComError{E_NOINTERFACE, "options", "this winget has no uninstall --force or --scope"};
        }
        if (request.force) {
            check(newer->put_Force(TRUE), "options", "put_Force");
        }
        if (request.scope != Scope::Any) {
            check(newer->put_PackageUninstallScope(request.scope == Scope::User ? abi::PackageUninstallScope::User
                                                                                : abi::PackageUninstallScope::System),
                  "options", "put_PackageUninstallScope");
        }
    }

    ResultRecord r{.op = Operation::Uninstall, .id = request.id, .version = describe(package, false).installed_version};
    ComPtr<abi::IAsyncOperationWithProgress_UninstallResult_UninstallProgress> operation;
    check(manager3->UninstallPackageAsync(package, options.Get(), operation.GetAddressOf()), "uninstall",
          "UninstallPackageAsync");
    const auto outcome = wait_for<abi::IUninstallResult*, abi::UninstallProgress>(
        operation.Get(),
        [&sink](const abi::UninstallProgress& p) {
            sink(ProgressRecord{Operation::Uninstall, static_cast<int>(p.State), 0, 0, 0.0, p.UninstallationProgress});
        },
        cancel);
    if (outcome.status == abi::wf::AsyncStatus::Canceled) {
        r.cancelled = true;
        return r;
    }
    if (outcome.status != abi::wf::AsyncStatus::Completed) {
        throw ComError{outcome.error, "uninstall", "the operation ended in error"};
    }
    ComPtr<abi::IUninstallResult> result;
    check(operation->GetResults(result.GetAddressOf()), "uninstall", "GetResults");
    auto status = abi::UninstallResultStatus::Ok;
    check(result->get_Status(&status), "uninstall", "IUninstallResult::get_Status");
    r.status = static_cast<int>(status);
    boolean reboot = FALSE;
    result->get_RebootRequired(&reboot);
    r.reboot_required = reboot != FALSE;
    HRESULT extended = S_OK;
    result->get_ExtendedErrorCode(&extended);
    r.extended_error = extended;
    result->get_UninstallerErrorCode(&r.installer_error);
    return r;
}

}
