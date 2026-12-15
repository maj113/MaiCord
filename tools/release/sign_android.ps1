#requires -Version 5.1
# Signs an APK of tools\build.cmd -Android (which signs it with a debug key) with the release key in place of that
# signature (tools/pack_apk.java --sign: scheme v2, no padding, the entries unchanged), and checks the result with
# apksigner: the version the release names, and one signer, the release certificate. Android installs an update only
# over an APK signed with the same key, so any other certificate stops the step.
#
#   -Apk FILE       the APK of the build
#   -Output FILE    the signed APK: MaiCord-<version>-android-arm64.apk
#   -Version V      its version: versionName V and versionCode the updater's number of V (rules/android.txt)
#
# Environment: MAICORD_ANDROID_KEYSTORE (the release keystore, PKCS #12 with one key, in base64),
# MAICORD_ANDROID_KEYSTORE_PASSWORD and MAICORD_ANDROID_CERTIFICATE_SHA256 (the SHA-256 of the release certificate, 64 hex
# digits): tools/release/README.md. The newest build-tools of the Android SDK (ANDROID_HOME, else C:\Android) and a JDK
# on PATH.
param(
    [Parameter(Mandatory = $true)][string]$Apk,
    [Parameter(Mandatory = $true)][string]$Output,
    [Parameter(Mandatory = $true)][string]$Version
)
$ErrorActionPreference = 'Stop'
foreach ($name in 'MAICORD_ANDROID_KEYSTORE', 'MAICORD_ANDROID_KEYSTORE_PASSWORD', 'MAICORD_ANDROID_CERTIFICATE_SHA256') {
    if (![Environment]::GetEnvironmentVariable($name)) { throw "$name is not set (tools/release/README.md)." }
}
if ($Version -notmatch '^(\d+)\.(\d+)\.(\d+)(?:-dev\.(\d+))?$') { throw "$Version is not X.Y.Z or X.Y.Z-dev.N." }
$sequence = if ($Matches[4]) { [long]$Matches[4] } else { 999 }
$code = (([long]$Matches[1] * 1000 + [long]$Matches[2]) * 1000 + [long]$Matches[3]) * 1000 + $sequence
$sdk = if ($env:ANDROID_HOME) { $env:ANDROID_HOME } else { 'C:\Android' }
$tools = Get-ChildItem -LiteralPath (Join-Path $sdk 'build-tools') -Directory |
    Sort-Object { [version]($_.Name -replace '-.*', '') } | Select-Object -Last 1
$apksigner = @('--enable-native-access=ALL-UNNAMED', '-jar', (Join-Path $tools.FullName 'lib\apksigner.jar'))

$badging = @(& (Join-Path $tools.FullName 'aapt2.exe') dump badging $Apk)
if ($LASTEXITCODE) { throw "aapt2 dump badging exited with $LASTEXITCODE." }
if ($badging[0] -notmatch "versionCode='$code' versionName='$([regex]::Escape($Version))'") {
    throw "$Apk is not version $Version ($code): $($badging[0])"
}

$keystore = New-TemporaryFile
try {
    [IO.File]::WriteAllBytes($keystore.FullName, [Convert]::FromBase64String($env:MAICORD_ANDROID_KEYSTORE))
    & java (Join-Path $PSScriptRoot '..\pack_apk.java') --sign $Apk $keystore.FullName `
        env:MAICORD_ANDROID_KEYSTORE_PASSWORD $Output
    if ($LASTEXITCODE) { throw "pack_apk --sign exited with $LASTEXITCODE." }
} finally {
    Remove-Item -LiteralPath $keystore.FullName -Force
}

$certificates = @(& java @apksigner verify --print-certs --min-sdk-version 33 $Output)
if ($LASTEXITCODE) { throw "apksigner verify exited with $LASTEXITCODE." }
$digests = @($certificates | Select-String -Pattern 'certificate SHA-256 digest: ([0-9a-f]{64})' |
    ForEach-Object { $_.Matches[0].Groups[1].Value } | Sort-Object -Unique)
$expected = $env:MAICORD_ANDROID_CERTIFICATE_SHA256.Trim().ToLowerInvariant()
if ($digests.Count -ne 1 -or $digests[0] -ne $expected) {
    throw "$Output is signed by $($digests -join ', '), not the release certificate $expected."
}
Write-Host "Signed $Output ($Version, versionCode $code) with the release certificate $expected."
