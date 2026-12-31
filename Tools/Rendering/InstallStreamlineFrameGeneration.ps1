# Installs the production x64 SR, RR, Frame Generation and Reflex runtime for the pinned SDK.
# https://github.com/NVIDIA-RTX/Streamline/releases/tag/v2.11.1
param([Parameter(Mandatory)][string]$SdkZip)
$ErrorActionPreference = 'Stop'
$sdk = Join-Path $PSScriptRoot '../../External/Streamline'
$bin = Join-Path $sdk 'bin/x64'
$header = Get-Content -LiteralPath (Join-Path $sdk 'include/sl_version.h') -Raw
foreach ($part in @{ MAJOR=2; MINOR=11; PATCH=1 }.GetEnumerator()) {
    if ($header -notmatch "(?m)^#define\s+SL_VERSION_$($part.Key)\s+$($part.Value)\s*$") {
        throw 'Expected the engine Streamline 2.11.1 headers'
    }
}
$zip = (Resolve-Path -LiteralPath $SdkZip).ProviderPath
if ((Get-FileHash -LiteralPath $zip).Hash -ne '0c1d562e59557434cabfb8997157cb8c04fc7d23f077c8bdf5260975b73dfb89') {
    throw 'Expected NVIDIA streamline-sdk-v2.11.1.zip with the published SHA-256 digest'
}
Add-Type -AssemblyName System.IO.Compression.FileSystem
$archive = [IO.Compression.ZipFile]::OpenRead($zip)
$temp = [IO.Directory]::CreateDirectory((Join-Path ([IO.Path]::GetTempPath()) ([Guid]::NewGuid().ToString('N'))))
$plugins = @(
    'sl.interposer.dll','sl.common.dll','sl.dlss.dll','nvngx_dlss.dll','nvngx_dlss.license.txt'
    'sl.dlss_d.dll','nvngx_dlssd.dll'
    'sl.dlss_g.dll','sl.pcl.dll','sl.reflex.dll','NvLowLatencyVk.dll','nvngx_dlssg.dll','reflex.license.txt'
)
try {
    foreach ($file in $plugins) {
        $entry = $archive.GetEntry("bin/x64/$file")
        $local = Join-Path $temp.FullName $file
        [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $local)
        $installed = Join-Path $bin $file
        if ((Test-Path -LiteralPath $installed) -and
            (Get-FileHash -LiteralPath $installed).Hash -ne (Get-FileHash -LiteralPath $local).Hash) {
            throw "Refusing to mix different SDK builds ($file)"
        }
        if ($file -like '*.dll') {
            $sig = Get-AuthenticodeSignature -LiteralPath $local
            if ($sig.Status -ne 'Valid' -or $sig.SignerCertificate.Subject -notlike 'CN=NVIDIA Corporation,*') {
                throw "NVIDIA signature verification failed for $file"
            }
        }
    }
    [void][IO.Directory]::CreateDirectory($bin)
    foreach ($file in $plugins) {
        $dst = Join-Path $bin $file
        if (!(Test-Path -LiteralPath $dst)) { [IO.File]::Copy((Join-Path $temp.FullName $file), $dst, $false) }
        Get-FileHash -LiteralPath $dst
    }
} finally {
    $archive.Dispose()
    foreach ($file in $plugins) { [IO.File]::Delete((Join-Path $temp.FullName $file)) }
    $temp.Delete()
}
