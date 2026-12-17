# LiteWinTools Automated Verification & Memory Benchmark Suite
# Strictly non-invasive: never modifies or stops system SnippingTool.exe / Microsoft.Photos.exe
param(
    [string]$BinDir = "",
    [switch]$HeadlessOnly
)
$ErrorActionPreference = 'Stop'

$Root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
if ([string]::IsNullOrWhiteSpace($BinDir)) {
    $BinDir = Join-Path $Root "build\bin"
} else {
    $BinDir = [System.IO.Path]::GetFullPath($BinDir)
}
$SnipExe = Join-Path $BinDir "LiteSnip.exe"
$PhotosExe = Join-Path $BinDir "LitePhotos.exe"
$OutSnip = Join-Path $Root "build\verify_snip"
$OutPhotos = Join-Path $Root "build\verify_photos"

if (Test-Path $OutSnip) { Remove-Item -Recurse -Force $OutSnip }
if (Test-Path $OutPhotos) { Remove-Item -Recurse -Force $OutPhotos }
New-Item -ItemType Directory -Force -Path $OutSnip, $OutPhotos | Out-Null

Write-Output "============================================================"
Write-Output " LiteWinTools End-to-End Functional & Memory Verification"
Write-Output "============================================================"

# 0. Binary Sizes & Embedded VS_VERSION_INFO Metadata
Write-Output "`n[0] Binary Footprint & Win32 Version Resource:"
$snipInfo = [System.Diagnostics.FileVersionInfo]::GetVersionInfo($SnipExe)
$photosInfo = [System.Diagnostics.FileVersionInfo]::GetVersionInfo($PhotosExe)
Write-Output ("  LiteSnip.exe   : {0:N1} KB | ProductVersion={1} | Desc={2}" -f ((Get-Item $SnipExe).Length / 1KB), $snipInfo.ProductVersion, $snipInfo.FileDescription)
Write-Output ("  LitePhotos.exe : {0:N1} KB | ProductVersion={1} | Desc={2}" -f ((Get-Item $PhotosExe).Length / 1KB), $photosInfo.ProductVersion, $photosInfo.FileDescription)
if ([string]::IsNullOrWhiteSpace($snipInfo.ProductVersion) -or [string]::IsNullOrWhiteSpace($photosInfo.ProductVersion)) {
    throw "Missing embedded VS_VERSION_INFO resource on executables!"
}

# 1. Read-only system baseline (if present)
Write-Output "`n[1] System UWP Baseline (read-only snapshot, untouched):"
$sysProcs = Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.ProcessName -match "^(SnippingTool|Microsoft\.Photos)$" }
foreach ($sp in $sysProcs) {
    Write-Output ("  {0,-18} | WS={1,6:N2} MB | Private={2,6:N2} MB" -f $sp.ProcessName, ($sp.WorkingSet64/1MB), ($sp.PrivateMemorySize64/1MB))
}

# 2. LiteSnip --tray resident idle memory & delay-load verification
Write-Output "`n[2] LiteSnip --tray Resident Idle Memory & DLL Isolation:"
$pTray = Start-Process -FilePath $SnipExe -ArgumentList "--tray-test" -PassThru
Start-Sleep -Milliseconds 1200
$pTray.Refresh()
$trayWs = [math]::Round($pTray.WorkingSet64 / 1MB, 2)
$trayPriv = [math]::Round($pTray.PrivateMemorySize64 / 1MB, 2)
$trayHeavy = $pTray.Modules | Where-Object { $_.ModuleName -match "d3d11|d2d1|dxgi|dwrite|mfplat|mfreadwrite|ocr|onnxruntime|winhttp|ole32" } | Select-Object -ExpandProperty ModuleName
Write-Output "  LiteSnip --tray   | WS=$trayWs MB | Private=$trayPriv MB | HeavyDLLs=$(if ($trayHeavy) { $trayHeavy -join ',' } else { 'NONE' })"
Stop-Process -Id $pTray.Id -Force
if ($trayHeavy) { throw "LiteSnip --tray loaded forbidden heavy DLLs: $($trayHeavy -join ',')" }
if ($trayPriv -gt 3.0) { throw "LiteSnip --tray exceeded 3.0MB private memory budget: $trayPriv MB" }

# 3. LiteSnip --selftest (including Tier A + Tier B PP-OCRv4 + Tier D Mock Vision API + Multi-part JSON + Undo Stack)
Write-Output "`n[3] LiteSnip Self-Test (Annotations, Undo, Beautify, Lasso Alpha, Tier A/B/D Isolated OCR, H.264 MP4):"
$tcpProbe = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
$tcpProbe.Start()
$mockPort = ([System.Net.IPEndPoint]$tcpProbe.LocalEndpoint).Port
$tcpProbe.Stop()

$mockUrl = "http://127.0.0.1:$mockPort/v1/chat/completions"
$listener = [System.Net.HttpListener]::new()
$listener.Prefixes.Add("http://127.0.0.1:$mockPort/")
$listener.Start()

$rs = [runspacefactory]::CreateRunspace()
$rs.Open()
$psMock = [powershell]::Create()
$psMock.Runspace = $rs
$psMock.AddScript({
    param($L)
    try {
        while ($L.IsListening) {
            $ctx = $L.GetContext()
            $req = $ctx.Request
            $auth = $req.Headers["Authorization"]
            $sr = [System.IO.StreamReader]::new($req.InputStream, [System.Text.Encoding]::UTF8)
            $body = $sr.ReadToEnd()
            $sr.Close()

            $path = $req.Url.AbsolutePath
            $okAuth = ($auth -eq "Bearer lite-test-key") -and ($body -match "data:image/png;base64,")
            if (-not $okAuth -or $path -eq "/v1/fail") {
                $respJson = '{"error":{"message":"simulated upstream failure"}}'
                $ctx.Response.StatusCode = 500
            } elseif ($path -eq "/v1/empty") {
                $respJson = '{"id":"mock-empty","choices":[{"message":{"role":"assistant","content":""}}]}'
                $ctx.Response.StatusCode = 200
            } elseif ($path -eq "/v1/array") {
                $respJson = '{"id":"mock-arr","choices":[{"message":{"role":"assistant","reasoning":{"content":"IGNORE_ME"},"content":[{"type":"text","text":"PartOne\n"},{"type":"text","text":"PartTwo"}]}}]}'
                $ctx.Response.StatusCode = 200
            } else {
                $respJson = '{"id":"mock-1","choices":[{"message":{"role":"assistant","content":"LiteWinTools \u8f7b\u91cf\u622a\u56fe\u5de5\u5177\u6d4b\u8bd5\nWindows 11 Native C++20 OCR Engine"}}]}'
                $ctx.Response.StatusCode = 200
            }
            $bytes = [System.Text.Encoding]::UTF8.GetBytes($respJson)
            $ctx.Response.ContentType = "application/json; charset=utf-8"
            $ctx.Response.ContentLength64 = $bytes.Length
            $ctx.Response.OutputStream.Write($bytes, 0, $bytes.Length)
            $ctx.Response.OutputStream.Close()
        }
    } catch { }
}).AddArgument($listener) | Out-Null
$asyncHandle = $psMock.BeginInvoke()

try {
    $pSnipTest = Start-Process -FilePath $SnipExe -ArgumentList "--selftest `"$OutSnip`" `"$mockUrl`"" -PassThru -Wait
} finally {
    try { $listener.Stop(); $listener.Close() } catch { }
    try { $psMock.EndInvoke($asyncHandle) } catch { }
    $psMock.Dispose()
    $rs.Dispose()
}

Write-Output "  ExitCode = $($pSnipTest.ExitCode)"
Get-Content "$OutSnip\litesnip_selftest.txt" -Encoding UTF8 | ForEach-Object { Write-Output "  $_" }
if ($pSnipTest.ExitCode -ne 0) { throw "LiteSnip --selftest failed!" }

# 4. LitePhotos --selftest
Write-Output "`n[4] LitePhotos Self-Test (PBM/16-bit PPM/TGA/GIF/PNG/JPG, Native D2D SVG, Prefetch Hit, GPU Edit Bake, Isolated OCR):"
$pPhotoTest = Start-Process -FilePath $PhotosExe -ArgumentList "--selftest `"$OutPhotos`"" -PassThru -Wait
Write-Output "  ExitCode = $($pPhotoTest.ExitCode)"
Get-Content "$OutPhotos\litephotos_selftest.txt" -Encoding UTF8 | ForEach-Object { Write-Output "  $_" }
if ($pPhotoTest.ExitCode -ne 0) { throw "LitePhotos --selftest failed!" }

# 5. Live GUI Window Active Memory, Visual Frame Capture & Clean WM_CLOSE Exit-to-0MB
if (-not $HeadlessOnly) {
    Write-Output "`n[5] Live GUI Window Memory, Real SwapChain UI Snapshot & Clean Exit-to-0MB:"
    $samplePng = Join-Path $OutPhotos "sample_1080p.png"
    $annotPng = Join-Path $OutSnip "snip_annotated_beautified.png"

    function Test-GuiLifecycle([string]$Label, [string]$Exe, [string]$ArgStr, [string]$SnapPath) {
        $sw = [System.Diagnostics.Stopwatch]::StartNew()
        $p = Start-Process -FilePath $Exe -ArgumentList $ArgStr -PassThru
        $p.WaitForInputIdle(3000) | Out-Null
        $readyMs = $sw.ElapsedMilliseconds
        Start-Sleep -Milliseconds 650
        $wsMB = 0.0; $privMB = 0.0
        if (-not $p.HasExited) {
            $p.Refresh()
            $wsMB = [math]::Round($p.WorkingSet64 / 1MB, 2)
            $privMB = [math]::Round($p.PrivateMemorySize64 / 1MB, 2)
        }
        $ok = $p.WaitForExit(5000)
        if (-not $ok) {
            Stop-Process -Id $p.Id -Force
            throw "$Label did not exit cleanly after WM_CLOSE!"
        }
        $snapOk = if ($SnapPath) { (Test-Path $SnapPath) -and ((Get-Item $SnapPath).Length -gt 2000) } else { $true }
        if (-not $snapOk) { throw "$Label UI snapshot missing or invalid: $SnapPath" }
        Write-Output ("  {0,-28} | Ready={1,3}ms | WS={2,5:N2} MB | Priv={3,5:N2} MB | ExitCode={4} (0 MB resident)" -f $Label, $readyMs, $wsMB, $privMB, $p.ExitCode)
    }

    $uiPhotosInfo = Join-Path $OutPhotos "ui_litephotos_info.png"
    $uiPhotosEdit = Join-Path $OutPhotos "ui_litephotos_edit.png"
    $uiPhotosWipe = Join-Path $OutPhotos "ui_litephotos_wipe.png"
    $uiSnipEditor = Join-Path $OutSnip "ui_litesnip_editor.png"
    $uiSnipSettings = Join-Path $OutSnip "ui_litesnip_settings.png"

    Test-GuiLifecycle "LitePhotos (empty GUI)" $PhotosExe "--verify-gui `"`" 900" ""
    Test-GuiLifecycle "LitePhotos (1080p + Info)" $PhotosExe "`"$samplePng`" --verify-gui `"$uiPhotosInfo`" 1100 --info" $uiPhotosInfo
    Test-GuiLifecycle "LitePhotos (1080p + Edit)" $PhotosExe "`"$samplePng`" --verify-gui `"$uiPhotosEdit`" 1100 --edit" $uiPhotosEdit
    Test-GuiLifecycle "LitePhotos (Wipe Compare)" $PhotosExe "`"$samplePng`" --verify-gui `"$uiPhotosWipe`" 1100 --compare" $uiPhotosWipe
    Test-GuiLifecycle "LiteSnip --edit (annotated)" $SnipExe "--edit `"$annotPng`" --verify-gui `"$uiSnipEditor`" 1100" $uiSnipEditor
    Test-GuiLifecycle "LiteSnip --settings (OCR)" $SnipExe "--settings --tab-ocr --verify-gui `"$uiSnipSettings`" 900" $uiSnipSettings
}

Write-Output "`n============================================================"
Write-Output " ALL VERIFICATION CHECKS PASSED!"
Write-Output "============================================================"
