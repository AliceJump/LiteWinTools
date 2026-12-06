$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

$Root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$ThirdPartyOrt = Join-Path $Root "third_party\onnxruntime"
$ModelDir = Join-Path $Root "build\bin\models\ocr"

New-Item -ItemType Directory -Force -Path $ThirdPartyOrt, $ModelDir | Out-Null

function Test-FileSha256([string]$Path, [string]$ExpectedSha256) {
    if (-not (Test-Path $Path)) { return $false }
    if ([string]::IsNullOrWhiteSpace($ExpectedSha256)) {
        return ((Get-Item $Path).Length -gt 0)
    }
    $actual = (Get-FileHash -Path $Path -Algorithm SHA256).Hash.ToLowerInvariant()
    return ($actual -eq $ExpectedSha256.ToLowerInvariant())
}

function Download-IfNeeded([string]$Url, [string]$DestPath, [string]$ExpectedSha256 = "") {
    if (Test-FileSha256 $DestPath $ExpectedSha256) {
        Write-Host "[SKIP] Verified existing: $DestPath"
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

# 1. Extract onnxruntime_c_api.h and onnxruntime.dll from official NuGet 1.20.1 package
$ortHeader = Join-Path $ThirdPartyOrt "onnxruntime_c_api.h"
$ortDll = Join-Path $ModelDir "onnxruntime.dll"
if (-not (Test-Path $ortHeader) -or ((Get-Item $ortHeader).Length -eq 0) -or
    -not (Test-Path $ortDll) -or ((Get-Item $ortDll).Length -eq 0)) {
    $nupkgUrl = "https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime/1.20.1/microsoft.ml.onnxruntime.1.20.1.nupkg"
    $tmpPkg = Join-Path $env:TEMP ("ort_1.20.1_" + [guid]::NewGuid().ToString("N") + ".nupkg")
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
            [System.IO.Compression.ZipFileExtensions]::ExtractToFile($headerEntry, $ortHeader, $true)
            [System.IO.Compression.ZipFileExtensions]::ExtractToFile($dllEntry, $ortDll, $true)
            Write-Host ("[OK] Extracted onnxruntime_c_api.h ({0:N1} KB)" -f ((Get-Item $ortHeader).Length / 1KB))
            Write-Host ("[OK] Extracted onnxruntime.dll ({0:N2} MB)" -f ((Get-Item $ortDll).Length / 1MB))
        } finally {
            $zip.Dispose()
        }
    } finally {
        if (Test-Path $tmpPkg) { Remove-Item -Force $tmpPkg -ErrorAction SilentlyContinue }
    }
} else {
    Write-Host "[SKIP] Existing ORT header & DLL found."
}

# 2. Download PP-OCRv4 mobile ONNX models + dictionary
$detPath = Join-Path $ModelDir "ch_PP-OCRv4_det_mobile.onnx"
$recPath = Join-Path $ModelDir "ch_PP-OCRv4_rec_mobile.onnx"
$dictPath = Join-Path $ModelDir "ppocr_keys_v1.txt"

Download-IfNeeded `
    "https://www.modelscope.cn/models/RapidAI/RapidOCR/resolve/v3.10.0/onnx/PP-OCRv4/det/ch_PP-OCRv4_det_mobile.onnx" `
    $detPath `
    "d2a7720d45a54257208b1e13e36a8479894cb74155a5efe29462512d42f49da9"

Download-IfNeeded `
    "https://www.modelscope.cn/models/RapidAI/RapidOCR/resolve/v3.10.0/onnx/PP-OCRv4/rec/ch_PP-OCRv4_rec_mobile.onnx" `
    $recPath `
    "48fc40f24f6d2a207a2b1091d3437eb3cc3eb6b676dc3ef9c37384005483683b"

Download-IfNeeded `
    "https://www.modelscope.cn/models/RapidAI/RapidOCR/resolve/v3.10.0/paddle/PP-OCRv4/rec/ch_PP-OCRv4_rec_mobile/ppocr_keys_v1.txt" `
    $dictPath `
    ""

Write-Host "[DONE] All Tier B ONNX Runtime & PP-OCRv4 assets are ready."
