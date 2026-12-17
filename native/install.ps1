# Local build only. No elevation, download, app startup, preference change or host shutdown.
[CmdletBinding()]
param(
    [ValidateSet('Check','Install','Uninstall')]
    [string]$Action = 'Check',
    [string]$BuildDir = (Join-Path $PSScriptRoot 'build'),
    [string]$CubaseExe = (Join-Path ([Environment]::GetFolderPath('ProgramFiles')) 'Steinberg\Cubase 15\Cubase15.exe')
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if (-not [Environment]::Is64BitProcess -or $env:OS -ne 'Windows_NT') { throw 'Run in 64-bit Windows PowerShell or PowerShell 7 x64.' }
$hostSha = '8da1ef82ab0d005ca87568308212629eb55fa4a0ae01ef0aefc720eccf373763'
$componentRoot = [Environment]::GetFolderPath('CommonProgramFiles')
$dir = Join-Path $componentRoot 'Steinberg\Shared Components'
$name = 'CodexMultiBridge.dll'
$target = Join-Path $dir $name
$receipt = Join-Path $dir 'CodexMultiBridge.private-install.json'
$owner = 'cubase-mcp/private-source-install/v1'

function Assert-PlainItem([string]$Path, [bool]$IsFolder = $false) {
    $item = Get-Item -LiteralPath $Path -Force
    if ($item.PSIsContainer -ne $IsFolder -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Expected a regular local file or folder: $Path"
    }
}
function Get-BridgeHash([string]$Path) {
    Assert-PlainItem $Path
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}
function Assert-HostsStopped {
    $busy = @(Get-Process | Where-Object { $_.ProcessName -match '^(Cubase|Nuendo)(\d+(\.\d+)*)?$' })
    if ($busy.Count -ne 0) { throw 'Save your work and close all Cubase and Nuendo hosts before installing or uninstalling.' }
}
function Read-Record([string]$Path) {
    Assert-PlainItem $Path
    return (Get-Content -LiteralPath $Path -Raw -Encoding UTF8 | ConvertFrom-Json)
}
function Test-Admin {
    $principal = [Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

Assert-PlainItem $componentRoot $true
Assert-PlainItem (Join-Path $componentRoot 'Steinberg') $true
Assert-PlainItem $dir $true
$exists = Test-Path -LiteralPath $target
$hasReceipt = Test-Path -LiteralPath $receipt
$owned = $false
if ($exists -and $hasReceipt) {
    $record = Read-Record $receipt
    $owned = $record.owner -ceq $owner -and $record.name -ceq $name -and
        $record.sha256 -ceq (Get-BridgeHash $target)
}
if ($Action -eq 'Uninstall') {
    # A host update must not prevent removal. Never take a path from the receipt.
    if (-not $owned) { throw 'No matching install receipt and DLL. No changes made.' }
    if (-not (Test-Admin)) { throw 'Open a 64-bit elevated PowerShell to uninstall.' }
    Assert-HostsStopped
    $suffix = '.' + [guid]::NewGuid().ToString('N') + '.disabled'
    if ((Get-BridgeHash $target) -cne $record.sha256) { throw 'Installed DLL changed.' }
    [IO.File]::Move($target, $target + $suffix)
    try {
        [IO.File]::Move($receipt, $receipt + $suffix)
    } catch {
        [IO.File]::Move($target + $suffix, $target)
        throw
    }
    Write-Output "Disabled the matching installation. Both files retained with suffix $suffix"
    return
}

if ([IO.Path]::GetFileName($CubaseExe) -ine 'Cubase15.exe' -or (Get-BridgeHash $CubaseExe) -cne $hostSha) {
    throw 'Cubase15.exe does not match the supported image. No changes made.'
}
$BuildDir = (Get-Item -LiteralPath $BuildDir).FullName
Assert-PlainItem $BuildDir $true
$dll = Join-Path $BuildDir $name
$manifest = Join-Path $BuildDir 'multi_bridge.manifest.json'
$build = Read-Record (Join-Path $BuildDir 'build.json')
if ($build.host_sha256 -cne $hostSha -or $build.build_id -cnotmatch '^[0-9a-f]{16}$' -or
    $build.dll_sha256 -cne (Get-BridgeHash $dll) -or $build.manifest_sha256 -cne (Get-BridgeHash $manifest) -or
    (Read-Record $manifest).build_id -cne $build.build_id) {
    throw 'Local build or manifest mismatch. Rebuild from the reviewed sources.'
}
[pscustomobject]@{
    Action = $Action
    ImageMatches = $true
    Build = $build.build_id
    DllSha256 = $build.dll_sha256
    AlreadyPresent = $exists
    ReceiptPresent = $hasReceipt
    OwnedAndUnchanged = $owned
    InstalledBuild = $(if ($owned) { $record.build_id })
    InstalledBuildMatches = ($owned -and $record.build_id -ceq $build.build_id)
    InstalledBytesMatch = ($owned -and $record.sha256 -ceq $build.dll_sha256)
    TargetFree = (-not $exists -and -not $hasReceipt)
}
if ($Action -eq 'Check') { return }
if ($exists -or $hasReceipt) { throw 'Existing installation or receipt found. Never replacing an existing file.' }
if (-not (Test-Admin)) { throw 'Install requires an elevated PowerShell after reviewing the Check output.' }
Assert-HostsStopped
$nonce = [guid]::NewGuid().ToString('N')
$staged = Join-Path $dir ("CodexMultiBridge.$nonce.staged")
$ticket = $staged + '.json'
[IO.File]::Copy($dll, $staged, $false)
if ((Get-BridgeHash $staged) -cne $build.dll_sha256) { throw 'Staged checksum mismatch. No DLL activated.' }
$payload = [ordered]@{owner=$owner; name=$name; build_id=$build.build_id; sha256=$build.dll_sha256}
$content = [Text.Encoding]::UTF8.GetBytes(($payload | ConvertTo-Json))
$file = [IO.File]::Open($ticket, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
try { $file.Write($content, 0, $content.Length) } finally { $file.Dispose() }
Assert-HostsStopped
[IO.File]::Move($ticket, $receipt)
try {
    [IO.File]::Move($staged, $target)
} catch {
    [IO.File]::Move($receipt, $ticket)
    throw
}
if ((Get-BridgeHash $target) -cne $build.dll_sha256) { throw 'Post-install checksum mismatch. Do not start Cubase.' }
Write-Output 'Installed. Check the reported build ID in an empty Hub before opening a test project.'
