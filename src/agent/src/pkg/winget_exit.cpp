#include "lsw/agent/pkg/winget_exit.hpp"

#include "lsw/agent/pkg/winget_output.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <utility>

namespace lsw::agent::pkg {

namespace {

constexpr unsigned int kUpdateNotApplicable = 0x8A15002BU;
constexpr unsigned int kPackageAlreadyInstalled = 0x8A150061U;
constexpr unsigned int kProhibitsElevation = 0x8A150056U;
constexpr unsigned int kAdminContextProhibited = 0x8A15007DU;
constexpr unsigned int kRebootToFinish = 0x8A150109U;
constexpr unsigned int kRebootInitiated = 0x8A15010BU;
constexpr unsigned int kCancelledByUser = 0x8A15010CU;
constexpr int kRestartRequired = 3010;
constexpr int kRestartInitiated = 1641;

// From microsoft/winget-cli doc/windows/package-manager/winget/returnCodes.md.
constexpr std::pair<unsigned int, std::string_view> kCodes[] = {
    {0x8A150001U, "Internal Error"},
    {0x8A150002U, "Invalid command line arguments"},
    {0x8A150003U, "Executing command failed"},
    {0x8A150004U, "Opening manifest failed"},
    {0x8A150005U, "Cancellation signal received"},
    {0x8A150006U, "Running ShellExecute failed"},
    {0x8A150007U, "Cannot process manifest. The manifest version is higher than supported. Please update the client."},
    {0x8A150008U, "Downloading installer failed"},
    {0x8A150009U, "Cannot write to index; it is a higher schema version"},
    {0x8A15000AU, "The index is corrupt"},
    {0x8A15000BU, "The configured source information is corrupt"},
    {0x8A15000CU, "The source name is already configured"},
    {0x8A15000DU, "The source type is invalid"},
    {0x8A15000EU, "The MSIX file is a bundle, not a package"},
    {0x8A15000FU, "Data required by the source is missing"},
    {0x8A150010U, "None of the installers are applicable for the current system"},
    {0x8A150011U, "The installer file's hash does not match the manifest"},
    {0x8A150012U, "The source name does not exist"},
    {0x8A150013U, "The source location is already configured under another name"},
    {0x8A150014U, "No packages found"},
    {0x8A150015U, "No sources are configured"},
    {0x8A150016U, "Multiple packages found matching the criteria"},
    {0x8A150017U, "No manifest found matching the criteria"},
    {0x8A150018U, "Failed to get Public folder from source package"},
    {0x8A150019U, "Command requires administrator privileges to run"},
    {0x8A15001AU, "The source location is not secure"},
    {0x8A15001BU, "The Microsoft Store client is blocked by policy"},
    {0x8A15001CU, "The Microsoft Store app is blocked by policy"},
    {0x8A15001DU, "The feature is currently under development. It can be enabled using winget settings."},
    {0x8A15001EU, "Failed to install the Microsoft Store app"},
    {0x8A15001FU, "Failed to perform auto complete"},
    {0x8A150020U, "Failed to initialize YAML parser"},
    {0x8A150021U, "Encountered an invalid YAML key"},
    {0x8A150022U, "Encountered a duplicate YAML key"},
    {0x8A150023U, "Invalid YAML operation"},
    {0x8A150024U, "Failed to build YAML doc"},
    {0x8A150025U, "Invalid YAML emitter state"},
    {0x8A150026U, "Invalid YAML data"},
    {0x8A150027U, "LibYAML error"},
    {0x8A150028U, "Manifest validation succeeded with warning"},
    {0x8A150029U, "Manifest validation failed"},
    {0x8A15002AU, "Manifest is invalid"},
    {0x8A15002BU, "No applicable update found"},
    {0x8A15002CU, "winget upgrade --all completed with failures"},
    {0x8A15002DU, "Installer failed security check"},
    {0x8A15002EU, "Download size does not match expected content length"},
    {0x8A15002FU, "Uninstall command not found"},
    {0x8A150030U, "Running uninstall command failed"},
    {0x8A150031U, "ICU break iterator error"},
    {0x8A150032U, "ICU casemap error"},
    {0x8A150033U, "ICU regex error"},
    {0x8A150034U, "Failed to install one or more imported packages"},
    {0x8A150035U, "Could not find one or more requested packages"},
    {0x8A150036U, "Json file is invalid"},
    {0x8A150037U, "The source location is not remote"},
    {0x8A150038U, "The configured rest source is not supported"},
    {0x8A150039U, "Invalid data returned by rest source"},
    {0x8A15003AU, "Operation is blocked by Group Policy"},
    {0x8A15003BU, "Rest API internal error"},
    {0x8A15003CU, "Invalid rest source url"},
    {0x8A15003DU, "Unsupported MIME type returned by rest API"},
    {0x8A15003EU, "Invalid rest source contract version"},
    {0x8A15003FU, "The source data is corrupted or tampered"},
    {0x8A150040U, "Error reading from the stream"},
    {0x8A150041U, "Package agreements were not agreed to"},
    {0x8A150042U, "Error reading input in prompt"},
    {0x8A150043U, "The search request is not supported by one or more sources"},
    {0x8A150044U, "The rest API endpoint is not found."},
    {0x8A150045U, "Failed to open the source."},
    {0x8A150046U, "Source agreements were not agreed to"},
    {0x8A150047U, "Header size exceeds the allowable limit of 1024 characters. Please reduce the size and try again."},
    {0x8A150048U, "Missing resource file"},
    {0x8A150049U, "Running MSI install failed"},
    {0x8A15004AU, "Arguments for msiexec are invalid"},
    {0x8A15004BU, "Failed to open one or more sources"},
    {0x8A15004CU, "Failed to validate dependencies"},
    {0x8A15004DU, "One or more package is missing"},
    {0x8A15004EU, "Invalid table column"},
    {0x8A15004FU, "The upgrade version is not newer than the installed version"},
    {0x8A150050U, "Upgrade version is unknown and override is not specified"},
    {0x8A150051U, "ICU conversion error"},
    {0x8A150052U, "Failed to install portable package"},
    {0x8A150053U, "Volume does not support reparse points"},
    {0x8A150054U, "Portable package from a different source already exists."},
    {0x8A150055U, "Unable to create symlink, path points to a directory."},
    {0x8A150056U, "The installer cannot be run from an administrator context."},
    {0x8A150057U, "Failed to uninstall portable package"},
    {0x8A150058U, "Failed to validate DisplayVersion values against index."},
    {0x8A150059U, "One or more arguments are not supported."},
    {0x8A15005AU, "Embedded null characters are disallowed for SQLite"},
    {0x8A15005BU, "Failed to find the nested installer in the archive."},
    {0x8A15005CU, "Failed to extract archive."},
    {0x8A15005DU, "Invalid relative file path to nested installer provided."},
    {0x8A15005EU, "The server certificate did not match any of the expected values."},
    {0x8A15005FU, "Install location must be provided."},
    {0x8A150060U, "Archive malware scan failed."},
    {0x8A150061U, "Found at least one version of the package installed."},
    {0x8A150062U, "A pin already exists for the package."},
    {0x8A150063U, "There is no pin for the package."},
    {0x8A150064U, "Unable to open the pin database."},
    {0x8A150065U, "One or more applications failed to install"},
    {0x8A150066U, "One or more applications failed to uninstall"},
    {0x8A150067U, "One or more queries did not return exactly one match"},
    {0x8A150068U, "The package has a pin that prevents upgrade."},
    {0x8A150069U, "The package currently installed is the stub package"},
    {0x8A15006AU, "Application shutdown signal received"},
    {0x8A15006BU, "Failed to download package dependencies."},
    {0x8A15006CU, "Failed to download package. Download for offline installation is prohibited."},
    {0x8A15006DU, "A required service is busy or unavailable. Try again later."},
    {0x8A15006EU, "The guid provided does not correspond to a valid resume state."},
    {0x8A15006FU, "The current client version did not match the client version of the saved state."},
    {0x8A150070U, "The resume state data is invalid."},
    {0x8A150071U, "Unable to open the checkpoint database."},
    {0x8A150072U, "Exceeded max resume limit."},
    {0x8A150073U, "Invalid authentication info."},
    {0x8A150074U, "Authentication method not supported."},
    {0x8A150075U, "Authentication failed."},
    {0x8A150076U, "Authentication failed. Interactive authentication required."},
    {0x8A150077U, "Authentication failed. User cancelled."},
    {0x8A150078U, "Authentication failed. Authenticated account is not the desired account."},
    {0x8A150079U, "Repair command not found."},
    {0x8A15007AU, "Repair operation is not applicable."},
    {0x8A15007BU, "Repair operation failed."},
    {0x8A15007CU, "The installer technology in use doesn't support repair."},
    {0x8A15007DU, "The requested operation is not permitted from an administrator context on packages installed within the user scope."},
    {0x8A15007EU, "The SQLite connection was terminated to prevent corruption."},
    {0x8A15007FU, "Failed to get Microsoft Store package catalog."},
    {0x8A150080U, "No applicable Microsoft Store package found from Microsoft Store package catalog."},
    {0x8A150081U, "Failed to get Microsoft Store package download information."},
    {0x8A150082U, "No applicable Microsoft Store package download information found."},
    {0x8A150083U, "Failed to retrieve Microsoft Store package license."},
    {0x8A150084U, "The Microsoft Store package does not support download."},
    {0x8A150085U, "Failed to retrieve Microsoft Store package license. The Microsoft Entra Id account does not have the required privilege."},
    {0x8A150086U, "Downloaded zero byte installer; ensure that your network connection is working properly."},
    {0x8A150087U, "Failed installing one or more fonts."},
    {0x8A150088U, "Font file is not supported and cannot be installed."},
    {0x8A150089U, "Font package is already installed."},
    {0x8A15008AU, "Font file not found."},
    {0x8A15008BU, "Font uninstall failed. The font may not be in a good state. Try uninstalling after a restart."},
    {0x8A15008CU, "Font validation failed."},
    {0x8A15008DU, "Font rollback failed. The font may not be in a good state. Try uninstalling after a restart."},
    {0x8A15008EU, "An upgrade is available but uses a different install technology than the current installation"},
    {0x8A150101U, "Application is currently running. Exit the application then try again."},
    {0x8A150102U, "Another installation is already in progress. Try again later."},
    {0x8A150103U, "One or more file is being used. Exit the application then try again."},
    {0x8A150104U, "This package has a dependency missing from your system."},
    {0x8A150105U, "There's no more space on your PC. Make space, then try again."},
    {0x8A150106U, "There's not enough memory available to install. Close other applications then try again."},
    {0x8A150107U, "This application requires internet connectivity. Connect to a network then try again."},
    {0x8A150108U, "This application encountered an error during installation. Contact support."},
    {0x8A150109U, "Restart your PC to finish installation."},
    {0x8A15010AU, "Installation failed. Restart your PC then try again."},
    {0x8A15010BU, "Your PC will restart to finish installation."},
    {0x8A15010CU, "You cancelled the installation."},
    {0x8A15010DU, "Another version of this application is already installed."},
    {0x8A15010EU, "A higher version of this application is already installed."},
    {0x8A15010FU, "Organization policies are preventing installation. Contact your admin."},
    {0x8A150110U, "Failed to install package dependencies."},
    {0x8A150111U, "Application is currently in use by another application."},
    {0x8A150112U, "Invalid parameter."},
    {0x8A150113U, "Package not supported by the system."},
    {0x8A150114U, "The installer does not support upgrading an existing package."},
    {0x8A150115U, "Installation failed with a custom installer error."},
    {0x8A150201U, "The Apps and Features Entry for the package could not be found."},
    {0x8A150203U, "The install location could not be found."},
    {0x8A150204U, "The hash of the existing file did not match."},
    {0x8A150205U, "File not found."},
    {0x8A150207U, "The file could not be accessed."},
};

std::string lower(std::string_view s) {
    std::string out{s};
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string sentence(std::string_view text) {
    std::string out{text};
    while (!out.empty() && (out.back() == '.' || out.back() == ' ')) {
        out.pop_back();
    }
    if (!out.empty()) {
        out[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(out[0])));
    }
    return out;
}

std::string reason_of(int exit_code) {
    switch (static_cast<unsigned int>(exit_code)) {
    case 0x8A150014U:
    case 0x8A150017U:
        return reason::kNotFound;
    case 0x8A150010U:
    case 0x8A150113U:
        return reason::kNoApplicableInstaller;
    case 0x8A150008U:
    case 0x8A15002EU:
    case 0x8A150086U:
        return reason::kDownloadFailed;
    case 0x8A150011U:
        return reason::kHashMismatch;
    case 0x8A150101U:
    case 0x8A150103U:
    case 0x8A150111U:
    case 0x8A150102U:
        return reason::kInUse;
    case 0x8A150068U:
        return reason::kPinned;
    case 0x8A150107U:
        return reason::kNoNetwork;
    case 0x8A150105U:
        return reason::kDiskFull;
    case 0x8A15003AU:
    case 0x8A15010FU:
    case 0x8A15001BU:
    case 0x8A15001CU:
        return reason::kBlockedByPolicy;
    default:
        break;
    }
    if (exit_code > 0 || (static_cast<unsigned int>(exit_code) & 0xFFFFFF00U) == 0x8A150100U ||
        static_cast<unsigned int>(exit_code) == 0x8A150049U) {
        return reason::kInstallerFailed;
    }
    return reason::kWingetFailed;
}

bool restart_code(int code) {
    return code == kRestartRequired || code == kRestartInitiated ||
           static_cast<unsigned int>(code) == kRebootToFinish ||
           static_cast<unsigned int>(code) == kRebootInitiated;
}

}

std::optional<std::string_view> WingetExit::describe(unsigned int hresult) {
    for (const auto& [code, text] : kCodes) {
        if (code == hresult) {
            return text;
        }
    }
    return std::nullopt;
}

std::string WingetExit::hex(int code) {
    char buffer[16] = {};
    std::snprintf(buffer, sizeof(buffer), "0x%08X", static_cast<unsigned int>(code));
    return buffer;
}

bool WingetExit::refuses_elevation(int exit_code, std::string_view output) {
    const auto code = static_cast<unsigned int>(exit_code);
    if (code == kProhibitsElevation || code == kAdminContextProhibited) {
        return true;
    }
    const std::string text = lower(output);
    return exit_code != 0 && (text.find("administrator context") != std::string::npos ||
                              text.find("cannot be run elevated") != std::string::npos ||
                              text.find("run as administrator is not supported") !=
                                  std::string::npos);
}

ExitVerdict WingetExit::classify(int exit_code, std::string_view output, Action action,
                                 std::string_view account, std::optional<int> installer_code) {
    ExitVerdict v;
    if (exit_code < 0) {
        v.hresult = hex(exit_code);
    }
    const auto code = static_cast<unsigned int>(exit_code);
    if (exit_code == 0) {
        v.state = ItemState::Done;
        return v;
    }
    const auto installer = installer_code ? installer_code : WingetOutput::installer_exit_code(output);
    if (restart_code(exit_code) || (installer && restart_code(*installer))) {
        v.state = ItemState::RestartNeeded;
        v.message = "Windows needs a restart to finish";
        v.reason = reason::kRestartNeeded;
        return v;
    }
    if (code == kUpdateNotApplicable && action != Action::Uninstall) {
        v.state = ItemState::Done;
        v.message = action == Action::Upgrade ? "already up to date"
                                              : "already installed and up to date";
        v.reason = reason::kUpToDate;
        return v;
    }
    if (code == kPackageAlreadyInstalled && action == Action::Install) {
        v.state = ItemState::Done;
        v.message = "already installed";
        v.reason = reason::kAlreadyInstalled;
        return v;
    }
    v.state = code == kCancelledByUser ? ItemState::Cancelled : ItemState::Failed;
    if (refuses_elevation(exit_code, output)) {
        const std::string who = account.empty() ? std::string{"the user"} : std::string{account};
        if (code == kAdminContextProhibited) {
            v.message = std::string{"it is installed for one user, and winget does not "} +
                        std::string{action_name(action)} + " it as administrator; retry as " + who;
        } else {
            v.message = std::string{action == Action::Uninstall ? "the uninstaller" : "the installer"} +
                        " refuses to run as administrator; retry as " + who;
        }
        v.reason = reason::kRefusesElevation;
        return v;
    }
    std::string message;
    if (const auto text = describe(code)) {
        message = sentence(*text);
    } else if (exit_code < 0) {
        message = "winget failed with " + hex(exit_code);
    } else {
        message = "the installer failed with exit code " + std::to_string(exit_code);
    }
    if (installer && *installer != exit_code) {
        message += " (installer exit code " + std::to_string(*installer) + ")";
    }
    v.message = std::move(message);
    v.reason = v.state == ItemState::Cancelled ? std::string{reason::kCancelled}
                                               : reason_of(exit_code);
    return v;
}

}
