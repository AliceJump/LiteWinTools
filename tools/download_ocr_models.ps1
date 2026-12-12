$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

$Root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$ThirdPartyOrt = Join-Path $Root "third_party\onnxruntime"
$ModelDir = Join-Path $Root "build\bin\models\ocr"

New-Item -ItemType Directory -Force -Path $ThirdPartyOrt, $ModelDir | Out-Null

$ExpectedOrtHeaderSha256 = "b0176725a7cc6d44c9de973330422433684ae3144e6b300ec2df755a2e6bcf64"
$ExpectedOrtDllSha256    = "4cb41e89b8bf30578e1dd95e9c40292d61974a4bfcd666409302c4f0c5aa8ce0"
$ExpectedDetSha256       = "d2a7720d45a54257208b1e13e36a8479894cb74155a5efe29462512d42f49da9"
$ExpectedRecSha256       = "48fc40f24f6d2a207a2b1091d3437eb3cc3eb6b676dc3ef9c37384005483683b"
$ExpectedDictSha256      = "28b2362ad4ab2dc38769aa72feb535e3a9ddb3fd2a7585a05920e6393b1dc7f7"

function Test-FileSha256([string]$Path, [string]$ExpectedSha256) {
    if (-not (Test-Path $Path)) { return $false }
    if ([string]::IsNullOrWhiteSpace($ExpectedSha256)) {
        return ((Get-Item $Path).Length -gt 0)
    }
    $actual = (Get-FileHash -Path $Path -Algorithm SHA256).Hash.ToLowerInvariant()
    return ($actual -eq $ExpectedSha256.ToLowerInvariant())
}

function Download-IfNeeded([string]$Url, [string]$DestPath, [string]$ExpectedSha256) {
    if (Test-FileSha256 $DestPath $ExpectedSha256) {
        Write-Host "[SKIP] Verified existing SHA-256: $DestPath"
        return
    }
    $tmp = "$DestPath.tmp"
    if (Test-Path $tmp) { Remove-Item -Force $tmp }
    Write-Host "[GET] $Url -> $DestPath"
    $curl = (Get-Command curl.exe -ErrorAction SilentlyContinue).Source
    if ($curl) {
        & $curl -f -L -sS --connect-timeout 20 --max-time 600 -o $tmp $Url
        if ($LASTEXITCODE -ne 0) { throw "curl failed ($LASTEXITCODE) for $Url" }
    } else {
        Invoke-WebRequest -Uri $Url -OutFile $tmp -UseBasicParsing -TimeoutSec 300 -MaximumRedirection 5
    }
    if (-not (Test-FileSha256 $tmp $ExpectedSha256)) {
        $actual = (Get-FileHash -Path $tmp -Algorithm SHA256).Hash.ToLowerInvariant()
        Remove-Item -Force $tmp -ErrorAction SilentlyContinue
        throw "SHA256 mismatch for $DestPath (expected=$ExpectedSha256 actual=$actual)"
    }
    Move-Item -Force $tmp $DestPath
    Write-Host ("[OK] {0} ({1:N1} KB)" -f $DestPath, ((Get-Item $DestPath).Length / 1KB))
}

# 1. Extract and verify onnxruntime_c_api.h and onnxruntime.dll from official NuGet 1.20.1 package
$ortHeader = Join-Path $ThirdPartyOrt "onnxruntime_c_api.h"
$ortDll = Join-Path $ModelDir "onnxruntime.dll"
if (-not (Test-FileSha256 $ortHeader $ExpectedOrtHeaderSha256) -or
    -not (Test-FileSha256 $ortDll $ExpectedOrtDllSha256)) {
    $nupkgUrl = "https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime/1.20.1/microsoft.ml.onnxruntime.1.20.1.nupkg"
    $tmpPkg = Join-Path $env:TEMP ("ort_1.20.1_" + [guid]::NewGuid().ToString("N") + ".nupkg")
    $tmpHeader = "$ortHeader.tmp"
    $tmpDll = "$ortDll.tmp"
    try {
        Write-Host "[GET] $nupkgUrl"
        $curl = (Get-Command curl.exe -ErrorAction SilentlyContinue).Source
        if ($curl) {
            & $curl -f -L -sS --connect-timeout 20 --max-time 600 -o $tmpPkg $nupkgUrl
            if ($LASTEXITCODE -ne 0) { throw "curl failed ($LASTEXITCODE) for $nupkgUrl" }
        } else {
            Invoke-WebRequest -Uri $nupkgUrl -OutFile $tmpPkg -UseBasicParsing -TimeoutSec 300
        }
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        $zip = [System.IO.Compression.ZipFile]::OpenRead($tmpPkg)
        try {
            $headerEntry = $zip.Entries | Where-Object { $_.FullName -eq "build/native/include/onnxruntime_c_api.h" } | Select-Object -First 1
            $dllEntry = $zip.Entries | Where-Object { $_.FullName -eq "runtimes/win-x64/native/onnxruntime.dll" } | Select-Object -First 1
            if (-not $headerEntry -or -not $dllEntry) {
                throw "Expected ORT entries not found inside NuGet package."
            }
            [System.IO.Compression.ZipFileExtensions]::ExtractToFile($headerEntry, $tmpHeader, $true)
            [System.IO.Compression.ZipFileExtensions]::ExtractToFile($dllEntry, $tmpDll, $true)
            if (-not (Test-FileSha256 $tmpHeader $ExpectedOrtHeaderSha256)) {
                $actH = (Get-FileHash -Path $tmpHeader -Algorithm SHA256).Hash.ToLowerInvariant()
                throw "SHA256 mismatch for onnxruntime_c_api.h (expected=$ExpectedOrtHeaderSha256 actual=$actH)"
            }
            if (-not (Test-FileSha256 $tmpDll $ExpectedOrtDllSha256)) {
                $actD = (Get-FileHash -Path $tmpDll -Algorithm SHA256).Hash.ToLowerInvariant()
                throw "SHA256 mismatch for onnxruntime.dll (expected=$ExpectedOrtDllSha256 actual=$actD)"
            }
            Move-Item -Force $tmpHeader $ortHeader
            Move-Item -Force $tmpDll $ortDll
            Write-Host ("[OK] Verified onnxruntime_c_api.h ({0:N1} KB)" -f ((Get-Item $ortHeader).Length / 1KB))
            Write-Host ("[OK] Verified onnxruntime.dll ({0:N2} MB)" -f ((Get-Item $ortDll).Length / 1MB))
        } finally {
            $zip.Dispose()
        }
    } finally {
        foreach ($tf in @($tmpPkg, $tmpHeader, $tmpDll)) {
            if (Test-Path $tf) { Remove-Item -Force $tf -ErrorAction SilentlyContinue }
        }
    }
} else {
    Write-Host "[SKIP] Verified existing ORT header & DLL SHA-256."
}

# 2. Download & verify PP-OCRv4 mobile ONNX models + dictionary
$detPath = Join-Path $ModelDir "ch_PP-OCRv4_det_mobile.onnx"
$recPath = Join-Path $ModelDir "ch_PP-OCRv4_rec_mobile.onnx"
$dictPath = Join-Path $ModelDir "ppocr_keys_v1.txt"

Download-IfNeeded `
    "https://www.modelscope.cn/models/RapidAI/RapidOCR/resolve/v3.10.0/onnx/PP-OCRv4/det/ch_PP-OCRv4_det_mobile.onnx" `
    $detPath `
    $ExpectedDetSha256

Download-IfNeeded `
    "https://www.modelscope.cn/models/RapidAI/RapidOCR/resolve/v3.10.0/onnx/PP-OCRv4/rec/ch_PP-OCRv4_rec_mobile.onnx" `
    $recPath `
    $ExpectedRecSha256

Download-IfNeeded `
    "https://www.modelscope.cn/models/RapidAI/RapidOCR/resolve/v3.10.0/paddle/PP-OCRv4/rec/ch_PP-OCRv4_rec_mobile/ppocr_keys_v1.txt" `
    $dictPath `
    $ExpectedDictSha256

Write-Host "[DONE] All Tier B ONNX Runtime & PP-OCRv4 assets are SHA-256 verified and ready."
