param(
    [ValidateSet("All", "Core", "Snip", "Photos", "Clean")]
    [string]$Target = "All",
    [ValidateSet("Release", "Debug")]
    [string]$Config = "Release",
    [string]$OutBinDir = "",
    [string]$VcVars = $env:LITEWINTOOLS_VCVARS,
    [switch]$Rebuild
)

$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $MyInvocation.MyCommand.Path
$BuildDir = Join-Path $Root "build"
$ObjDir = Join-Path $BuildDir "obj\$Config"
$BinDir = if (-not [string]::IsNullOrWhiteSpace($OutBinDir)) {
    [System.IO.Path]::GetFullPath($OutBinDir)
} elseif ($Config -eq "Debug") {
    Join-Path $BuildDir "bin\Debug"
} else {
    Join-Path $BuildDir "bin"
}
$ResDir = Join-Path $BuildDir "res"
$Utf8NoBom = [System.Text.UTF8Encoding]::new($false)

if ($Target -eq "Clean") {
    if (Test-Path $BuildDir) { Remove-Item -Recurse -Force $BuildDir }
    Write-Output "Cleaned build directory."
    exit 0
}

New-Item -ItemType Directory -Force -Path $ObjDir, "$ObjDir\core", "$ObjDir\snip", "$ObjDir\photos", $BinDir, $ResDir | Out-Null

# Optional untracked local override (build.local.ps1)
$LocalOverride = Join-Path $Root "build.local.ps1"
if ([string]::IsNullOrWhiteSpace($VcVars) -and (Test-Path -LiteralPath $LocalOverride)) {
    . $LocalOverride
}

# Auto-discover Visual Studio / Build Tools if cl.exe is not already in PATH
$HasClInPath = [bool](Get-Command cl.exe -CommandType Application -ErrorAction SilentlyContinue)
if (-not $HasClInPath -and [string]::IsNullOrWhiteSpace($VcVars)) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path -LiteralPath $vswhere) {
        $vsInstall = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1
        if ($vsInstall) {
            $candidate = Join-Path $vsInstall "VC\Auxiliary\Build\vcvars64.bat"
            if (Test-Path -LiteralPath $candidate) {
                $VcVars = $candidate
            }
        }
    }
}

if (-not $HasClInPath -and ([string]::IsNullOrWhiteSpace($VcVars) -or -not (Test-Path -LiteralPath $VcVars))) {
    throw "MSVC toolchain not found. Run inside a Visual Studio x64 Developer Command Prompt, install VS 2022 C++ Build Tools, or pass -VcVars <path-to-vcvars64.bat>."
}

function Invoke-VcCmd([string]$CmdLine) {
    $tmpBat = Join-Path $BuildDir "_run_vc.cmd"
    $vcInit = ""
    if (-not [string]::IsNullOrWhiteSpace($VcVars)) {
        $vcInit = "call `"$VcVars`" >nul`r`nif defined WINSDK_ROOT if exist `"%WINSDK_ROOT%\sdk\include\cppwinrt`" set `"INCLUDE=%INCLUDE%;%WINSDK_ROOT%\sdk\include\cppwinrt`"`r`nif defined WINSDK_ROOT set `"CL=%CL% /d1trimfile:`"%WINSDK_ROOT%`"`"`r`nif defined MSVC_ROOT set `"CL=%CL% /d1trimfile:`"%MSVC_ROOT%`"`"`r`n"
    }
    $batContent = "@echo off`r`nchcp 65001 >nul`r`n$vcInit$CmdLine 2>&1`r`nexit /b %ERRORLEVEL%`r`n"
    [System.IO.File]::WriteAllText($tmpBat, $batContent, $Utf8NoBom)
    & cmd.exe /d /c "`"$tmpBat`"" | Out-Host
    if ($LASTEXITCODE -ne 0) {
        throw "Command failed with exit code $LASTEXITCODE : $CmdLine"
    }
}

# Step 1: Generate .res & .res.obj (icons + VS_VERSION_INFO + Win11 Per-Monitor V2 Manifest, no rc.exe required)
$snipResObj = Join-Path $ResDir "LiteSnip.res.obj"
$photosResObj = Join-Path $ResDir "LitePhotos.res.obj"
$genResScript = Join-Path $Root "tools\gen_res.ps1"
$versionHeader = Join-Path $Root "src\core\Version.h"
$resInputTime = (Get-Item $genResScript).LastWriteTime
if ((Test-Path $versionHeader) -and ((Get-Item $versionHeader).LastWriteTime -gt $resInputTime)) {
    $resInputTime = (Get-Item $versionHeader).LastWriteTime
}
if ($Rebuild -or -not (Test-Path $snipResObj) -or -not (Test-Path $photosResObj) -or
    ($resInputTime -gt (Get-Item $snipResObj).LastWriteTime)) {
    Write-Output "[RES] Generating native Win32 resources (Icons + VersionInfo + DPI Manifest)..."
    & $genResScript -OutDir $ResDir
    Invoke-VcCmd "cvtres.exe /MACHINE:X64 /NOLOGO /OUT:`"$snipResObj`" `"$ResDir\LiteSnip.res`""
    Invoke-VcCmd "cvtres.exe /MACHINE:X64 /NOLOGO /OUT:`"$photosResObj`" `"$ResDir\LitePhotos.res`""
}

$CommonCFlags = @(
    "/nologo", "/std:c++20", "/EHsc", "/W4", "/wd4100", "/wd4201", "/wd4324", "/wd4458",
    "/utf-8", "/MP", "/permissive-", "/Zc:__cplusplus", "/bigobj",
    "/DUNICODE", "/D_UNICODE", "/DNOMINMAX", "/DWIN32_LEAN_AND_MEAN", "/D_WIN32_WINNT=0x0A00",
    "/I`"$Root\src`"", "/I`"$Root\third_party\onnxruntime`""
)

if ($Config -eq "Release") {
    $CommonCFlags += @("/O2", "/Oi", "/Gy", "/Gw", "/guard:cf", "/MT", "/DNDEBUG", "/Brepro", "/d1trimfile:`"$Root`"")
    $LinkOptFlags = @("/OPT:REF", "/OPT:ICF", "/INCREMENTAL:NO", "/GUARD:CF", "/CETCOMPAT", "/BREPRO")
} else {
    $CommonCFlags += @("/Od", "/Zi", "/MTd", "/D_DEBUG")
    $LinkOptFlags = @("/DEBUG")
}

function Compile-Sources([string[]]$Files, [string]$OutSubDir, [string[]]$HeaderDirs, [string[]]$ExtraFlags = @()) {
    $newestHeader = (Get-Item $PSCommandPath).LastWriteTime
    foreach ($hd in $HeaderDirs) {
        $hs = Get-ChildItem $hd -Filter "*.h" -ErrorAction SilentlyContinue
        if ($hs) {
            $t = ($hs | Sort-Object LastWriteTime -Descending | Select-Object -First 1).LastWriteTime
            if ($t -gt $newestHeader) { $newestHeader = $t }
        }
    }

    $toBuild = @()
    $allObjs = @()
    foreach ($f in $Files) {
        $base = [System.IO.Path]::GetFileNameWithoutExtension($f)
        $obj = Join-Path $OutSubDir "$base.obj"
        $allObjs += $obj
        $need = $Rebuild -or (-not (Test-Path $obj))
        if (-not $need) {
            $objTime = (Get-Item $obj).LastWriteTime
            if ((Get-Item $f).LastWriteTime -gt $objTime -or $newestHeader -gt $objTime) {
                $need = $true
            }
        }
        if ($need) { $toBuild += $f }
    }

    if ($toBuild.Count -gt 0) {
        Write-Host "[CC] Compiling $($toBuild.Count) file(s) -> $OutSubDir"
        $flagsStr = ($CommonCFlags + $ExtraFlags) -join " "
        $srcStr = ($toBuild | ForEach-Object { "`"$_`"" }) -join " "
        $foDir = $OutSubDir.Replace('\', '/') + "/"
        Invoke-VcCmd "cl.exe /c $flagsStr /Fo`"$foDir`" $srcStr"
    }
    return $allObjs
}

function Test-NeedLink([string]$OutExe, [string[]]$Inputs) {
    if ($Rebuild -or (-not (Test-Path $OutExe))) { return $true }
    $exeTime = (Get-Item $OutExe).LastWriteTime
    if ((Get-Item $PSCommandPath).LastWriteTime -gt $exeTime) { return $true }
    foreach ($inp in $Inputs) {
        if (-not (Test-Path $inp) -or ((Get-Item $inp).LastWriteTime -gt $exeTime)) {
            return $true
        }
    }
    return $false
}

$CoreLib = Join-Path $ObjDir "LiteCore.lib"

if ($Target -in @("All", "Core", "Snip", "Photos")) {
    $coreSrc = Get-ChildItem (Join-Path $Root "src\core") -Filter "*.cpp" -ErrorAction SilentlyContinue | Sort-Object Name | ForEach-Object { $_.FullName }
    if ($coreSrc.Count -gt 0) {
        $coreObjs = Compile-Sources $coreSrc "$ObjDir\core" @((Join-Path $Root "src\core"))
        $needLib = $Rebuild -or (-not (Test-Path $CoreLib))
        if (-not $needLib) {
            $libTime = (Get-Item $CoreLib).LastWriteTime
            foreach ($o in $coreObjs) {
                if ((Get-Item $o).LastWriteTime -gt $libTime) { $needLib = $true; break }
            }
        }
        if ($needLib) {
            Write-Output "[LIB] Archiving LiteCore.lib..."
            $objArgs = ($coreObjs | ForEach-Object { "`"$_`"" }) -join " "
            Invoke-VcCmd "lib.exe /nologo /OUT:`"$CoreLib`" $objArgs"
        }
    }
}

$CommonLibs = @(
    "user32.lib", "gdi32.lib", "shell32.lib", "advapi32.lib", "ole32.lib", "oleaut32.lib",
    "uuid.lib", "comctl32.lib", "comdlg32.lib", "shlwapi.lib", "dwmapi.lib", "uxtheme.lib",
    "d3d11.lib", "d2d1.lib", "dxgi.lib", "dxguid.lib", "dwrite.lib", "windowscodecs.lib", "propsys.lib",
    "psapi.lib", "runtimeobject.lib", "windowsapp.lib", "winhttp.lib", "delayimp.lib"
)

if ($Target -in @("All", "Snip")) {
    $snipSrc = Get-ChildItem (Join-Path $Root "src\snip") -Filter "*.cpp" -ErrorAction SilentlyContinue | Sort-Object Name | ForEach-Object { $_.FullName }
    if ($snipSrc.Count -gt 0) {
        $snipObjs = Compile-Sources $snipSrc "$ObjDir\snip" @((Join-Path $Root "src\core"), (Join-Path $Root "src\snip"))
        $outExe = Join-Path $BinDir "LiteSnip.exe"
        $linkInputs = $snipObjs + @($CoreLib, $snipResObj)
        if (Test-NeedLink $outExe $linkInputs) {
            Write-Host "[LINK] Linking LiteSnip.exe (with /DELAYLOAD + CFG/CET for <2MB tray idle)..."
            $delayFlags = @(
                "/DELAYLOAD:d3d11.dll", "/DELAYLOAD:d2d1.dll", "/DELAYLOAD:dxgi.dll",
                "/DELAYLOAD:dwrite.dll", "/DELAYLOAD:dwmapi.dll",
                "/DELAYLOAD:mfplat.dll", "/DELAYLOAD:mfreadwrite.dll",
                "/DELAYLOAD:comdlg32.dll", "/DELAYLOAD:ole32.dll", "/DELAYLOAD:oleaut32.dll",
                "/DELAYLOAD:winhttp.dll",
                "/DELAYLOAD:api-ms-win-core-winrt-l1-1-0.dll"
            )
            $snipLibs = $CommonLibs + @("mfplat.lib", "mfreadwrite.lib", "mfuuid.lib", "winmm.lib")
            $objArgs = ($linkInputs | ForEach-Object { "`"$_`"" }) -join " "
            $linkFlagsStr = (@("/nologo", "/SUBSYSTEM:WINDOWS", "/MANIFEST:NO", "/OUT:`"$outExe`"") + $LinkOptFlags + $delayFlags + $snipLibs) -join " "
            Invoke-VcCmd "link.exe $linkFlagsStr $objArgs"
        }
        Write-Host "[OK] Built $outExe ($([math]::Round((Get-Item $outExe).Length / 1KB, 1)) KB)"
    }
}

if ($Target -in @("All", "Photos")) {
    $photosSrc = Get-ChildItem (Join-Path $Root "src\photos") -Filter "*.cpp" -ErrorAction SilentlyContinue | Sort-Object Name | ForEach-Object { $_.FullName }
    if ($photosSrc.Count -gt 0) {
        $photosObjs = Compile-Sources $photosSrc "$ObjDir\photos" @((Join-Path $Root "src\core"), (Join-Path $Root "src\photos"))
        $outExe = Join-Path $BinDir "LitePhotos.exe"
        $linkInputs = $photosObjs + @($CoreLib, $photosResObj)
        if (Test-NeedLink $outExe $linkInputs) {
            Write-Host "[LINK] Linking LitePhotos.exe..."
            $delayFlags = @(
                "/DELAYLOAD:winhttp.dll",
                "/DELAYLOAD:api-ms-win-core-winrt-l1-1-0.dll"
            )
            $objArgs = ($linkInputs | ForEach-Object { "`"$_`"" }) -join " "
            $linkFlagsStr = (@("/nologo", "/SUBSYSTEM:WINDOWS", "/MANIFEST:NO", "/OUT:`"$outExe`"") + $LinkOptFlags + $delayFlags + $CommonLibs) -join " "
            Invoke-VcCmd "link.exe $linkFlagsStr $objArgs"
        }
        Write-Host "[OK] Built $outExe ($([math]::Round((Get-Item $outExe).Length / 1KB, 1)) KB)"
    }
}
