# Generate Win32 .res files containing Per-Monitor V2 Manifest + Fluent Icons + VS_VERSION_INFO (no rc.exe required)
param(
    [Parameter(Mandatory=$true)][string]$OutDir
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$Root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$VersionHeader = Join-Path $Root "src\core\Version.h"
$VerMajor = 0; $VerMinor = 2; $VerPatch = 0; $VerBuild = 0
$VerStr = "0.2.0"
if (Test-Path -LiteralPath $VersionHeader) {
    $vhText = Get-Content -LiteralPath $VersionHeader -Raw -Encoding UTF8
    if ($vhText -match 'LITEWINTOOLS_VER_MAJOR\s+(\d+)') { $VerMajor = [int]$Matches[1] }
    if ($vhText -match 'LITEWINTOOLS_VER_MINOR\s+(\d+)') { $VerMinor = [int]$Matches[1] }
    if ($vhText -match 'LITEWINTOOLS_VER_PATCH\s+(\d+)') { $VerPatch = [int]$Matches[1] }
    if ($vhText -match 'LITEWINTOOLS_VER_BUILD\s+(\d+)') { $VerBuild = [int]$Matches[1] }
    if ($vhText -match 'LITEWINTOOLS_VERSION_STR\s+"([^"]+)"') { $VerStr = $Matches[1] }
}
$Ver4 = "$VerMajor.$VerMinor.$VerPatch.$VerBuild"

function New-RoundedRectPath([float]$x, [float]$y, [float]$w, [float]$h, [float]$r) {
    $path = [System.Drawing.Drawing2D.GraphicsPath]::new()
    [float]$d = $r * 2.0
    $path.AddArc($x, $y, $d, $d, 180.0, 90.0)
    $path.AddArc([float]($x + $w - $d), $y, $d, $d, 270.0, 90.0)
    $path.AddArc([float]($x + $w - $d), [float]($y + $h - $d), $d, $d, 0.0, 90.0)
    $path.AddArc($x, [float]($y + $h - $d), $d, $d, 90.0, 90.0)
    $path.CloseFigure()
    return $path
}

function Render-IconPng([string]$AppKind, [int]$Size) {
    $bmp = [System.Drawing.Bitmap]::new($Size, $Size, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
    $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $g.Clear([System.Drawing.Color]::Transparent)

    [float]$pad = $Size * 0.08
    [float]$rectSize = $Size - $pad * 2.0
    [float]$radius = $Size * 0.22
    $bgPath = New-RoundedRectPath $pad $pad $rectSize $rectSize $radius

    $p0 = [System.Drawing.PointF]::new($pad, $pad)
    $p1 = [System.Drawing.PointF]::new([float]($Size - $pad), [float]($Size - $pad))

    if ($AppKind -eq "snip") {
        $brush = [System.Drawing.Drawing2D.LinearGradientBrush]::new(
            $p0, $p1,
            [System.Drawing.Color]::FromArgb(255, 0, 120, 212),
            [System.Drawing.Color]::FromArgb(255, 16, 172, 198)
        )
        $g.FillPath($brush, $bgPath)
        $brush.Dispose()

        [float]$penW = [Math]::Max(1.5, $Size * 0.07)
        $pen = [System.Drawing.Pen]::new([System.Drawing.Color]::White, $penW)
        $pen.StartCap = [System.Drawing.Drawing2D.LineCap]::Round
        $pen.EndCap = [System.Drawing.Drawing2D.LineCap]::Round
        [float]$m1 = $Size * 0.26
        [float]$m2 = $Size * 0.74
        [float]$arm = $Size * 0.16
        $g.DrawLine($pen, $m1, [float]($m1 + $arm), $m1, $m1)
        $g.DrawLine($pen, $m1, $m1, [float]($m1 + $arm), $m1)
        $g.DrawLine($pen, [float]($m2 - $arm), $m1, $m2, $m1)
        $g.DrawLine($pen, $m2, $m1, $m2, [float]($m1 + $arm))
        $g.DrawLine($pen, $m1, [float]($m2 - $arm), $m1, $m2)
        $g.DrawLine($pen, $m1, $m2, [float]($m1 + $arm), $m2)
        $g.DrawLine($pen, [float]($m2 - $arm), $m2, $m2, $m2)
        $g.DrawLine($pen, $m2, $m2, $m2, [float]($m2 - $arm))

        [float]$dotR = [Math]::Max(1.5, $Size * 0.09)
        $dotBrush = [System.Drawing.SolidBrush]::new([System.Drawing.Color]::FromArgb(245, 255, 232, 130))
        $g.FillEllipse($dotBrush, [float]($Size * 0.5 - $dotR), [float]($Size * 0.5 - $dotR), [float]($dotR * 2.0), [float]($dotR * 2.0))
        $dotBrush.Dispose()
        $pen.Dispose()
    } else {
        $brush = [System.Drawing.Drawing2D.LinearGradientBrush]::new(
            $p0, $p1,
            [System.Drawing.Color]::FromArgb(255, 36, 98, 224),
            [System.Drawing.Color]::FromArgb(255, 118, 66, 218)
        )
        $g.FillPath($brush, $bgPath)
        $brush.Dispose()

        [float]$sunR = $Size * 0.095
        $sunBrush = [System.Drawing.SolidBrush]::new([System.Drawing.Color]::FromArgb(255, 255, 214, 92))
        $g.FillEllipse($sunBrush, [float]($Size * 0.60), [float]($Size * 0.24), [float]($sunR * 2.0), [float]($sunR * 2.0))
        $sunBrush.Dispose()

        $mtn1 = [System.Drawing.PointF[]]@(
            [System.Drawing.PointF]::new([float]($Size * 0.18), [float]($Size * 0.76)),
            [System.Drawing.PointF]::new([float]($Size * 0.44), [float]($Size * 0.42)),
            [System.Drawing.PointF]::new([float]($Size * 0.70), [float]($Size * 0.76))
        )
        $mtn2 = [System.Drawing.PointF[]]@(
            [System.Drawing.PointF]::new([float]($Size * 0.48), [float]($Size * 0.76)),
            [System.Drawing.PointF]::new([float]($Size * 0.68), [float]($Size * 0.52)),
            [System.Drawing.PointF]::new([float]($Size * 0.84), [float]($Size * 0.76))
        )
        $b1 = [System.Drawing.SolidBrush]::new([System.Drawing.Color]::FromArgb(245, 255, 255, 255))
        $b2 = [System.Drawing.SolidBrush]::new([System.Drawing.Color]::FromArgb(185, 195, 230, 255))
        $g.FillPolygon($b2, $mtn2)
        $g.FillPolygon($b1, $mtn1)
        $b1.Dispose(); $b2.Dispose()
    }

    $bgPath.Dispose()
    $g.Dispose()
    $ms = [System.IO.MemoryStream]::new()
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    [byte[]]$bytes = $ms.ToArray()
    $ms.Dispose()
    return ,$bytes
}

function New-VersionNode([string]$Key, [uint16]$Type, [byte[]]$ValueBytes, [uint16]$ValueLenField, [System.Collections.Generic.List[byte[]]]$Children) {
    $ms = [System.IO.MemoryStream]::new()
    $bw = [System.IO.BinaryWriter]::new($ms)
    $bw.Write([uint16]0) # placeholder for wLength
    $bw.Write([uint16]$ValueLenField)
    $bw.Write([uint16]$Type)
    $keyBytes = [System.Text.Encoding]::Unicode.GetBytes($Key + [char]0)
    $bw.Write($keyBytes)
    while (($ms.Position % 4) -ne 0) { $bw.Write([byte]0) }
    if ($ValueBytes -and $ValueBytes.Length -gt 0) {
        $bw.Write($ValueBytes)
    }
    if ($Children -and $Children.Count -gt 0) {
        foreach ($ch in $Children) {
            while (($ms.Position % 4) -ne 0) { $bw.Write([byte]0) }
            $bw.Write([byte[]]$ch)
        }
    }
    [uint16]$totalLen = [uint16]$ms.Length
    $ms.Position = 0
    $bw.Write($totalLen)
    [byte[]]$out = $ms.ToArray()
    $bw.Dispose()
    $ms.Dispose()
    return ,$out
}

function New-VersionStringNode([string]$Name, [string]$Val) {
    $valNull = $Val + [char]0
    [byte[]]$valBytes = [System.Text.Encoding]::Unicode.GetBytes($valNull)
    [uint16]$wValLen = [uint16]$valNull.Length
    return ,(New-VersionNode $Name 1 $valBytes $wValLen $null)
}

function Build-VersionInfoBytes([string]$AppName, [string]$FileDesc) {
    $ffiMs = [System.IO.MemoryStream]::new()
    $ffiBw = [System.IO.BinaryWriter]::new($ffiMs)
    $verMS = ([uint32]$VerMajor -shl 16) -bor ([uint32]$VerMinor)
    $verLS = ([uint32]$VerPatch -shl 16) -bor ([uint32]$VerBuild)
    $ffiBw.Write([byte[]]@(0xBD, 0x04, 0xEF, 0xFE)) # dwSignature = 0xFEEF04BD
    $ffiBw.Write([uint32]0x00010000) # dwStrucVersion
    $ffiBw.Write([uint32]$verMS)     # dwFileVersionMS
    $ffiBw.Write([uint32]$verLS)     # dwFileVersionLS
    $ffiBw.Write([uint32]$verMS)     # dwProductVersionMS
    $ffiBw.Write([uint32]$verLS)     # dwProductVersionLS
    $ffiBw.Write([uint32]0x0000003F) # dwFileFlagsMask
    $ffiBw.Write([uint32]0x00000000) # dwFileFlags
    $ffiBw.Write([uint32]0x00040004) # dwFileOS = VOS_NT_WINDOWS32
    $ffiBw.Write([uint32]0x00000001) # dwFileType = VFT_APP
    $ffiBw.Write([uint32]0x00000000) # dwFileSubtype
    $ffiBw.Write([uint32]0x00000000) # dwFileDateMS
    $ffiBw.Write([uint32]0x00000000) # dwFileDateLS
    [byte[]]$ffiBytes = $ffiMs.ToArray()
    $ffiBw.Dispose(); $ffiMs.Dispose()

    $strChildren = [System.Collections.Generic.List[byte[]]]::new()
    $strChildren.Add([byte[]](New-VersionStringNode "CompanyName" "LiteWinTools"))
    $strChildren.Add([byte[]](New-VersionStringNode "FileDescription" $FileDesc))
    $strChildren.Add([byte[]](New-VersionStringNode "FileVersion" $VerStr))
    $strChildren.Add([byte[]](New-VersionStringNode "InternalName" $AppName))
    $strChildren.Add([byte[]](New-VersionStringNode "LegalCopyright" "Copyright (c) 2026 AliceJump (MIT License)"))
    $strChildren.Add([byte[]](New-VersionStringNode "OriginalFilename" "$AppName.exe"))
    $strChildren.Add([byte[]](New-VersionStringNode "ProductName" "LiteWinTools"))
    $strChildren.Add([byte[]](New-VersionStringNode "ProductVersion" $VerStr))

    [byte[]]$strTable = New-VersionNode "040904B0" 1 @() 0 $strChildren
    $sfiList = [System.Collections.Generic.List[byte[]]]::new()
    $sfiList.Add($strTable)
    [byte[]]$strFileInfo = New-VersionNode "StringFileInfo" 1 @() 0 $sfiList

    [byte[]]$transVal = [byte[]]@(0x09, 0x04, 0xB0, 0x04) # 0x0409, 1200 (UTF-16)
    [byte[]]$varTranslation = New-VersionNode "Translation" 0 $transVal 4 $null
    $vfiList = [System.Collections.Generic.List[byte[]]]::new()
    $vfiList.Add($varTranslation)
    [byte[]]$varFileInfo = New-VersionNode "VarFileInfo" 1 @() 0 $vfiList

    $rootChildren = [System.Collections.Generic.List[byte[]]]::new()
    $rootChildren.Add($strFileInfo)
    $rootChildren.Add($varFileInfo)
    return ,(New-VersionNode "VS_VERSION_INFO" 0 $ffiBytes ([uint16]$ffiBytes.Length) $rootChildren)
}

function Write-ResEntry([System.IO.BinaryWriter]$bw, [uint16]$TypeId, [uint16]$NameId, [byte[]]$Data) {
    [uint32]$dataSize = $Data.Length
    [uint32]$headerSize = 32
    $bw.Write($dataSize)
    $bw.Write($headerSize)
    $bw.Write([uint16]0xFFFF); $bw.Write($TypeId)
    $bw.Write([uint16]0xFFFF); $bw.Write($NameId)
    $bw.Write([uint32]0)
    $bw.Write([uint16]0x1030)
    $bw.Write([uint16]0x0409)
    $bw.Write([uint32]0)
    $bw.Write([uint32]0)
    if ($dataSize -gt 0) { $bw.Write($Data) }
    $pad = (4 - ($dataSize % 4)) % 4
    for ($i = 0; $i -lt $pad; $i++) { $bw.Write([byte]0) }
}

function Build-AppRes([string]$AppKind, [string]$AppName, [string]$FileDesc, [string]$OutPath) {
    $xmlDesc = [System.Security.SecurityElement]::Escape($FileDesc)
    $manifestXml = @"
<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0" xmlns:asmv3="urn:schemas-microsoft-com:asm.v3">
  <assemblyIdentity version="$Ver4" processorArchitecture="amd64" name="LiteWinTools.$AppName" type="win32"/>
  <description>$xmlDesc</description>
  <dependency>
    <dependentAssembly>
      <assemblyIdentity type="win32" name="Microsoft.Windows.Common-Controls" version="6.0.0.0" processorArchitecture="*" publicKeyToken="6595b64144ccf1df" language="*"/>
    </dependentAssembly>
  </dependency>
  <compatibility xmlns="urn:schemas-microsoft-com:compatibility.v1">
    <application>
      <supportedOS Id="{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}"/>
    </application>
  </compatibility>
  <asmv3:application>
    <asmv3:windowsSettings>
      <dpiAware xmlns="http://schemas.microsoft.com/SMI/2005/WindowsSettings">true/pm</dpiAware>
      <dpiAwareness xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">PerMonitorV2</dpiAwareness>
      <longPathAware xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">true</longPathAware>
    </asmv3:windowsSettings>
  </asmv3:application>
</assembly>
"@
    $manifestBytes = [System.Text.Encoding]::UTF8.GetBytes($manifestXml)
    $versionBytes = Build-VersionInfoBytes $AppName $FileDesc
    $sizes = @(16, 20, 24, 32, 48, 64, 256)
    $pngList = [System.Collections.Generic.List[byte[]]]::new()
    foreach ($s in $sizes) {
        [byte[]]$b = Render-IconPng $AppKind $s
        $pngList.Add($b)
    }

    $grpMs = [System.IO.MemoryStream]::new()
    $grpBw = [System.IO.BinaryWriter]::new($grpMs)
    $grpBw.Write([uint16]0)
    $grpBw.Write([uint16]1)
    $grpBw.Write([uint16]$sizes.Count)
    for ($i = 0; $i -lt $sizes.Count; $i++) {
        $sz = $sizes[$i]
        $bSz = if ($sz -ge 256) { [byte]0 } else { [byte]$sz }
        $grpBw.Write($bSz)
        $grpBw.Write($bSz)
        $grpBw.Write([byte]0)
        $grpBw.Write([byte]0)
        $grpBw.Write([uint16]1)
        $grpBw.Write([uint16]32)
        $grpBw.Write([uint32]$pngList[$i].Length)
        $grpBw.Write([uint16]($i + 1))
    }
    [byte[]]$grpBytes = $grpMs.ToArray()
    $grpBw.Dispose(); $grpMs.Dispose()

    $fs = [System.IO.File]::Create($OutPath)
    $bw = [System.IO.BinaryWriter]::new($fs)
    Write-ResEntry $bw 0 0 ([byte[]]@())
    for ($i = 0; $i -lt $sizes.Count; $i++) {
        Write-ResEntry $bw 3 ([uint16]($i + 1)) $pngList[$i]
    }
    Write-ResEntry $bw 14 101 $grpBytes
    Write-ResEntry $bw 16 1 $versionBytes
    Write-ResEntry $bw 24 1 $manifestBytes
    $bw.Dispose(); $fs.Dispose()
}

Build-AppRes "snip" "LiteSnip" "LiteSnip - Native Windows 11 Snip, Pin, OCR & Screen Recorder" (Join-Path $OutDir "LiteSnip.res")
Build-AppRes "photos" "LitePhotos" "LitePhotos - Native Windows 11 Fast Image Viewer & GPU Editor" (Join-Path $OutDir "LitePhotos.res")
Write-Output "Generated .res files (v$VerStr) in $OutDir"
