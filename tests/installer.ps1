param(
    [Parameter(Mandatory = $true)][string]$Setup,
    [Parameter(Mandatory = $true)][string]$App
)

$ErrorActionPreference = 'Stop'
$testRoot = Join-Path ([IO.Path]::GetTempPath()) ('Notch setup % & ' + [guid]::NewGuid())
$install = Join-Path $testRoot 'Programs\WacOS Notch'
$testKeys = 'HKCU:\Software\WacOSNotchSetupTest'
$oldRoot = $env:WACOS_SETUP_TEST_ROOT

function Assert-Condition($Condition, [string]$Message) {
    if (-not $Condition) { throw $Message }
}

function Get-Sha256([string]$Path) {
    $algorithm = [Security.Cryptography.SHA256]::Create()
    $file = [IO.File]::OpenRead($Path)
    try {
        [Convert]::ToBase64String($algorithm.ComputeHash($file))
    } finally {
        $file.Dispose()
        $algorithm.Dispose()
    }
}

function Invoke-Setup([string]$Path, [string]$Arguments, [int]$Expected = 0) {
    $process = Start-Process -FilePath $Path -ArgumentList "--silent $Arguments" -WindowStyle Hidden -PassThru
    try {
        if (-not $process.WaitForExit(15000)) {
            $process.Kill()
            throw "Setup timed out ($Arguments)"
        }
        Assert-Condition ($process.ExitCode -eq $Expected) "Unexpected setup exit code $($process.ExitCode) ($Arguments)"
    } finally {
        $process.Dispose()
    }
}

if (Test-Path -LiteralPath $testKeys) {
    throw "The installer test registry key is already in use: $testKeys"
}

try {
    New-Item -ItemType Directory -Path $testRoot | Out-Null
    $env:WACOS_SETUP_TEST_ROOT = $testRoot
    $appPath = Join-Path $install 'WacOSNotch.exe'
    $installedSetup = Join-Path $install 'WacOSNotch-Setup.exe'
    $settings = Join-Path $testRoot 'Settings\StandaloneWacOSNotch'
    $shortcut = Join-Path $testRoot 'StartMenu\WacOS Notch.lnk'
    $registry = Join-Path $testKeys 'Uninstall'
    $runKey = Join-Path $testKeys 'Run'
    $expectedHash = Get-Sha256 $App

    Invoke-Setup $Setup ''
    Assert-Condition ((Get-Sha256 $appPath) -eq $expectedHash) 'The embedded app differs from the configured build.'
    Assert-Condition (Test-Path -LiteralPath (Join-Path $install 'LICENSE')) 'The license was not installed.'
    Assert-Condition (Test-Path -LiteralPath $shortcut) 'The Start menu shortcut was not created.'
    $registration = Get-ItemProperty -LiteralPath $registry
    Assert-Condition ($registration.InstallLocation -eq $install) 'The installer registered the wrong location.'
    Assert-Condition ($registration.UninstallString -eq ('"' + $installedSetup + '" --uninstall')) 'The uninstaller command is incorrect.'

    New-Item -ItemType Directory -Path $settings | Out-Null
    Set-Content -LiteralPath (Join-Path $settings 'settings.ini') -Value 'keep me'
    Remove-ItemProperty -LiteralPath $runKey -Name 'WacOSNotch'
    Remove-Item -LiteralPath $shortcut
    Set-Content -LiteralPath $appPath -Value 'replace on update'
    Invoke-Setup $Setup ''
    Assert-Condition ((Get-Sha256 $appPath) -eq $expectedHash) 'Update did not replace the application.'
    Assert-Condition (-not (Test-Path -LiteralPath $shortcut)) 'Update recreated a disabled shortcut.'
    Assert-Condition (-not (Get-ItemProperty -LiteralPath $runKey -Name 'WacOSNotch' -ErrorAction SilentlyContinue)) 'Update reenabled startup.'

    $locked = [IO.File]::Open($appPath, 'Open', 'Read', 'Read')
    try {
        Invoke-Setup $Setup '' 1
        Invoke-Setup $Setup '--uninstall' 1
        Assert-Condition (Test-Path -LiteralPath $registry) 'A failed uninstall removed its registration.'
    } finally {
        $locked.Dispose()
    }
    Assert-Condition ((Get-Sha256 $appPath) -eq $expectedHash) 'A failed update damaged the application.'

    Invoke-Setup $Setup ('--dir="' + (Join-Path $testRoot 'Other folder') + '"') 1
    Invoke-Setup $installedSetup '--uninstall'
    $deadline = (Get-Date).AddSeconds(10)
    while ((Test-Path -LiteralPath $install) -and (Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 100
    }
    Assert-Condition (-not (Test-Path -LiteralPath $install)) 'Self-uninstall left the installation folder.'
    Assert-Condition (-not (Test-Path -LiteralPath $registry)) 'Uninstall left its Windows registration.'
    Assert-Condition ((Get-Content -LiteralPath (Join-Path $settings 'settings.ini')) -eq 'keep me') 'Uninstall did not preserve user settings.'

    $blocked = Join-Path $testRoot 'Blocked folder'
    Set-Content -LiteralPath $blocked -Value 'keep this file'
    Invoke-Setup $Setup ('--dir="' + $blocked + '"') 1
    Assert-Condition ((Get-Content -LiteralPath $blocked) -eq 'keep this file') 'Failed setup modified an unrelated file.'

    $unrelated = Join-Path $testRoot 'Unrelated folder'
    New-Item -ItemType Directory -Path $unrelated | Out-Null
    $unrelatedLicense = Join-Path $unrelated 'LICENSE'
    Set-Content -LiteralPath $unrelatedLicense -Value 'unrelated license'
    Invoke-Setup $Setup ('--uninstall --dir="' + $unrelated + '"') 1
    Assert-Condition ((Get-Content -LiteralPath $unrelatedLicense) -eq 'unrelated license') 'Uninstall removed a file from an unrelated folder.'

    Invoke-Setup $Setup ''
    Invoke-Setup $Setup '--uninstall --delete-data'
    Assert-Condition (-not (Test-Path -LiteralPath $settings)) 'Explicit data removal left settings behind.'
} finally {
    $env:WACOS_SETUP_TEST_ROOT = $oldRoot
    if (Test-Path -LiteralPath $testKeys) { Remove-Item -LiteralPath $testKeys -Recurse -Force }
    if ((Test-Path -LiteralPath $testRoot) -and
        (Resolve-Path -LiteralPath $testRoot).Path -eq $testRoot.TrimEnd('\')) {
        Remove-Item -LiteralPath $testRoot -Recurse -Force
    }
}
