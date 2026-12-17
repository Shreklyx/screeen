# Screeen Virtual Input: builds the driver with the Windows Driver Kit (run from a Visual Studio x64 developer
# prompt: cl and link from vcvars64), then – with -TestSign – signs it with a self-made TEST certificate.
#
# A test signature is NOT a release signature: Windows loads such a driver only with test signing turned on
# (bcdedit /set testsigning on, Secure Boot off), and anti-cheat systems refuse to run then. A release needs the
# owner's EV certificate and Microsoft's attestation signature (Partner Center); nothing here pretends otherwise.
param(
  [string]$Out = "$PSScriptRoot\..\..\..\build\vinput",
  [string]$Version = "1.0.0.0",
  [switch]$TestSign
)
$ErrorActionPreference = 'Stop'
$src = $PSScriptRoot
New-Item -ItemType Directory -Force -Path $Out | Out-Null
$Out = (Resolve-Path $Out).Path

function Newest([string]$pattern) {
  # the highest version directory that has this file
  $found = Get-ChildItem -Path $pattern -ErrorAction SilentlyContinue | Sort-Object { [version]($_.FullName -replace '.*\\(\d+\.\d+(\.\d+)*)\\.*', '$1') } -Descending
  if (-not $found) { return $null }
  return $found[0].FullName
}

$kits = "${env:ProgramFiles(x86)}\Windows Kits\10"
$ntddk = Newest "$kits\Include\*\km\ntddk.h"
if (-not $ntddk) {
  Write-Host "The Windows Driver Kit is not here (no km\ntddk.h under $kits\Include). What there is:"
  Get-ChildItem "$kits\Include" -ErrorAction SilentlyContinue | ForEach-Object { Write-Host "  $($_.Name)" }
  exit 2
}
$ver = ($ntddk -replace '.*\\Include\\([^\\]+)\\km\\ntddk\.h$', '$1')
$wdfH = Newest "$kits\Include\wdf\kmdf\*\wdf.h"
$kmdf = Split-Path (Split-Path $wdfH -Parent) -Leaf
Write-Host "WDK $ver, KMDF headers $kmdf (targeting KMDF 1.15: Windows 10 and later)"

$inc = @("$kits\Include\$ver\km", "$kits\Include\$ver\km\crt", "$kits\Include\$ver\shared", (Split-Path $wdfH -Parent), $src)
$lib = "$kits\Lib\$ver\km\x64"
$wdfLib = "$kits\Lib\wdf\kmdf\x64\$kmdf"
foreach ($f in @("$lib\ntoskrnl.lib", "$lib\vhfkm.lib", "$lib\BufferOverflowFastFailK.lib", "$wdfLib\WdfDriverEntry.lib", "$wdfLib\WdfLdr.lib")) {
  if (-not (Test-Path $f)) { Write-Host "missing: $f"; exit 2 }
}

$cflags = @('/nologo', '/c', '/kernel', '/W4', '/WX', '/O2', '/Oi', '/Gy', '/GS', '/GR-', '/Zi', '/Zp8', '/guard:cf',
  '/D_AMD64_', '/DAMD64', '/D_WIN64', '/DNTDDI_VERSION=0x0A000000', '/D_WIN32_WINNT=0x0A00', '/DWINVER=0x0A00',
  '/DPOOL_NX_OPTIN=1', '/DKMDF_VERSION_MAJOR=1', '/DKMDF_VERSION_MINOR=15', '/DKMDF_MINIMUM_VERSION_REQUIRED=15',
  "/Fo$Out\screeen_vinput.obj", "/Fd$Out\screeen_vinput_c.pdb") + ($inc | ForEach-Object { "/I$_" }) + @("$src\screeen_vinput.c")
& cl.exe @cflags
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$lflags = @('/nologo', '/DRIVER', '/SUBSYSTEM:NATIVE,10.00', '/ENTRY:FxDriverEntry', '/NODEFAULTLIB', '/RELEASE',
  '/OPT:REF', '/OPT:ICF', '/DEBUG', '/guard:cf', "/OUT:$Out\screeen_vinput.sys", "/PDB:$Out\screeen_vinput.pdb",
  "$Out\screeen_vinput.obj", "$lib\ntoskrnl.lib", "$lib\hal.lib", "$lib\BufferOverflowFastFailK.lib", "$lib\vhfkm.lib",
  "$wdfLib\WdfDriverEntry.lib", "$wdfLib\WdfLdr.lib")
& link.exe @lflags
if ($LASTEXITCODE) { exit $LASTEXITCODE }

# the INF with this build's version (DriverVer: today's date in the build, version as given)
$date = (Get-Date).ToString('MM/dd/yyyy')
(Get-Content "$src\screeen_vinput.inf") -replace '^DriverVer\s*=.*$', "DriverVer   = $date,$Version" |
  Set-Content -Encoding ascii "$Out\screeen_vinput.inf"
Write-Host "built: $Out\screeen_vinput.sys ($((Get-Item "$Out\screeen_vinput.sys").Length) bytes)"

$bin = Split-Path (Newest "$kits\bin\*\x64\signtool.exe") -Parent
$infverif = Newest "$kits\Tools\*\x64\infverif.exe"
if (-not $infverif) { $infverif = Newest "$kits\bin\*\x64\infverif.exe" }
if ($infverif) {
  & $infverif /w /v "$Out\screeen_vinput.inf"
  if ($LASTEXITCODE) { Write-Host "InfVerif found problems"; exit $LASTEXITCODE }
} else { Write-Host "InfVerif is not in this WDK: the INF was not checked" }

if (-not $TestSign) { exit 0 }

# A TEST certificate made here, for this build only. Its private key never leaves this machine's store.
$subject = 'CN=Screeen Virtual Input TEST - not for release'
$cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $subject -CertStoreLocation Cert:\CurrentUser\My `
  -KeyAlgorithm RSA -KeyLength 3072 -HashAlgorithm SHA256 -NotAfter (Get-Date).AddDays(30)
Export-Certificate -Cert $cert -FilePath "$Out\screeen_vinput_test.cer" | Out-Null
$signtool = "$bin\signtool.exe"
& $signtool sign /v /fd SHA256 /sha1 $cert.Thumbprint "$Out\screeen_vinput.sys"
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$inf2cat = Newest "$kits\bin\*\x86\Inf2Cat.exe"
& $inf2cat "/driver:$Out" /os:10_X64 /uselocaltime
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& $signtool sign /v /fd SHA256 /sha1 $cert.Thumbprint "$Out\screeen_vinput.cat"
if ($LASTEXITCODE) { exit $LASTEXITCODE }
Write-Host "test-signed with $subject ($($cert.Thumbprint)); the public part: screeen_vinput_test.cer"
