#include "lsw/agent/pkg/bootstrap_script.hpp"

namespace lsw::agent::pkg {

std::string BootstrapScript::text() {
    return R"PS(
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
try { [Console]::OutputEncoding = [Text.Encoding]::UTF8 } catch { }
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
$dir = Join-Path $env:TEMP ('lsw-winget-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $dir | Out-Null
try {
    $release = Invoke-RestMethod -UseBasicParsing -Headers @{ 'User-Agent' = 'lsw-guest-agent' } `
        -Uri 'https://api.github.com/repos/microsoft/winget-cli/releases/latest'
    Write-Output "Latest winget release: $($release.tag_name)"
    $bundle = $release.assets | Where-Object { $_.name -like '*.msixbundle' } | Select-Object -First 1
    $deps = $release.assets | Where-Object { $_.name -like '*Dependencies*.zip' } | Select-Object -First 1
    if (-not $bundle) { throw 'the release has no .msixbundle' }
    $arch = switch ($env:PROCESSOR_ARCHITECTURE) { 'ARM64' { 'arm64' } 'x86' { 'x86' } default { 'x64' } }
    $paths = @()
    if ($deps) {
        Write-Output "Downloading $($deps.browser_download_url)"
        Invoke-WebRequest -UseBasicParsing -Uri $deps.browser_download_url -OutFile "$dir\deps.zip"
        Expand-Archive -Path "$dir\deps.zip" -DestinationPath "$dir\deps"
        $paths = @(Get-ChildItem -Recurse -Path "$dir\deps" -Include *.appx, *.msix |
            Where-Object { $_.FullName -match "\\$arch\\" -or $_.Name -match "_$arch" } |
            ForEach-Object { $_.FullName })
    }
    Write-Output "Downloading $($bundle.browser_download_url)"
    Invoke-WebRequest -UseBasicParsing -Uri $bundle.browser_download_url -OutFile "$dir\AppInstaller.msixbundle"
    foreach ($p in $paths) {
        Write-Output "Installing $(Split-Path -Leaf $p)"
        try { Add-AppxPackage -Path $p } catch { Write-Output "  skipped: $($_.Exception.Message)" }
    }
    Write-Output 'Installing App Installer'
    Add-AppxPackage -Path "$dir\AppInstaller.msixbundle"
    Write-Output 'Successfully installed'
} catch {
    Write-Output "Failed: $($_.Exception.Message)"
    exit 1
} finally {
    Remove-Item -Recurse -Force -Path $dir -ErrorAction SilentlyContinue
}
)PS";
}

}
