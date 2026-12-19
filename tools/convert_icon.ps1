param(
    [Parameter(Mandatory = $true)]
    [string]$Source,
    [string]$OutIco = "",
    [string]$OutPng = "",
    [double]$SmallCropBottomRatio = 0.0
)

$ErrorActionPreference = "Stop"

$RootDir = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($OutIco)) { $OutIco = Join-Path $RootDir "assets\udon.ico" }
if ([string]::IsNullOrWhiteSpace($OutPng)) { $OutPng = Join-Path $RootDir "assets\udon_256.png" }

$resolvedSrc = (Resolve-Path $Source).Path
if ((Get-Item $resolvedSrc).Length -eq 0) {
    throw "Source image is empty (0 bytes): $resolvedSrc"
}

Add-Type -AssemblyName PresentationCore
Add-Type -AssemblyName System.Drawing

# Decode via WIC (supports PNG, JPG, WebP, BMP) into BGRA32
$uri = New-Object System.Uri($resolvedSrc)
$decoder = [System.Windows.Media.Imaging.BitmapDecoder]::Create(
    $uri,
    [System.Windows.Media.Imaging.BitmapCreateOptions]::PreservePixelFormat,
    [System.Windows.Media.Imaging.BitmapCacheOption]::OnLoad
)
$frame = $decoder.Frames[0]
$conv = New-Object System.Windows.Media.Imaging.FormatConvertedBitmap($frame, [System.Windows.Media.PixelFormats]::Bgra32, $null, 0)
$w = $conv.PixelWidth
$h = $conv.PixelHeight
$stride = $w * 4
$pixels = New-Object byte[] ($stride * $h)
$conv.CopyPixels($pixels, $stride, 0)

# Flood-fill near-white exterior pixels from the 4 corners to transparent
$visited = New-Object bool[] ($w * $h)
$queue = New-Object System.Collections.Generic.Queue[int]
$threshold = 242

function Try-Enqueue([int]$x, [int]$y) {
    if ($x -lt 0 -or $x -ge $w -or $y -lt 0 -or $y -ge $h) { return }
    $idx = $y * $w + $x
    if ($visited[$idx]) { return }
    $off = $idx * 4
    $b = $pixels[$off]
    $g = $pixels[$off + 1]
    $r = $pixels[$off + 2]
    $a = $pixels[$off + 3]
    if ($a -lt 10 -or ($r -ge $threshold -and $g -ge $threshold -and $b -ge $threshold)) {
        $visited[$idx] = $true
        $queue.Enqueue($idx)
    }
}

Try-Enqueue 0 0
Try-Enqueue ($w - 1) 0
Try-Enqueue 0 ($h - 1)
Try-Enqueue ($w - 1) ($h - 1)

while ($queue.Count -gt 0) {
    $idx = $queue.Dequeue()
    $off = $idx * 4
    $pixels[$off + 3] = 0
    $x = $idx % $w
    $y = [int]($idx / $w)
    Try-Enqueue ($x - 1) $y
    Try-Enqueue ($x + 1) $y
    Try-Enqueue $x ($y - 1)
    Try-Enqueue $x ($y + 1)
}

# Soft 1px feather on pixels bordering the transparent exterior
$alphaCopy = New-Object byte[] ($w * $h)
for ($i = 0; $i -lt $w * $h; $i++) { $alphaCopy[$i] = $pixels[$i * 4 + 3] }
for ($y = 1; $y -lt $h - 1; $y++) {
    for ($x = 1; $x -lt $w - 1; $x++) {
        $i = $y * $w + $x
        if ($alphaCopy[$i] -eq 0) { continue }
        $tNeighbors = 0
        if ($alphaCopy[$i - 1] -eq 0) { $tNeighbors++ }
        if ($alphaCopy[$i + 1] -eq 0) { $tNeighbors++ }
        if ($alphaCopy[$i - $w] -eq 0) { $tNeighbors++ }
        if ($alphaCopy[$i + $w] -eq 0) { $tNeighbors++ }
        if ($tNeighbors -gt 0) {
            $off = $i * 4
            $lum = ($pixels[$off] + $pixels[$off + 1] + $pixels[$off + 2]) / 3.0
            if ($lum -gt 210) {
                $pixels[$off + 3] = [byte]([Math]::Max(0, [int]($pixels[$off + 3] * (1.0 - 0.18 * $tNeighbors))))
            }
        }
    }
}

# Build full RGBA System.Drawing.Bitmap
$fullBmp = New-Object System.Drawing.Bitmap($w, $h, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
$rect = New-Object System.Drawing.Rectangle(0, 0, $w, $h)
$bmpData = $fullBmp.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::WriteOnly, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
[System.Runtime.InteropServices.Marshal]::Copy($pixels, 0, $bmpData.Scan0, $pixels.Length)
$fullBmp.UnlockBits($bmpData)

# Find tight opaque bounding box
$minX = $w; $minY = $h; $maxX = -1; $maxY = -1
for ($y = 0; $y -lt $h; $y++) {
    for ($x = 0; $x -lt $w; $x++) {
        if ($pixels[($y * $w + $x) * 4 + 3] -gt 8) {
            if ($x -lt $minX) { $minX = $x }
            if ($x -gt $maxX) { $maxX = $x }
            if ($y -lt $minY) { $minY = $y }
            if ($y -gt $maxY) { $maxY = $y }
        }
    }
}
if ($maxX -lt $minX -or $maxY -lt $minY) {
    $fullBmp.Dispose()
    throw "No non-transparent pixels found after background removal."
}

$cropW = $maxX - $minX + 1
$cropH = $maxY - $minY + 1
$side = [Math]::Max($cropW, $cropH)
$srcFullRect = New-Object System.Drawing.Rectangle($minX, $minY, $cropW, $cropH)

# Focused crop for small icons (16..48px): remove bottom text strip & zoom into bowl + keycap
$smallCropH = [int]([Math]::Max(16, $cropH * (1.0 - $SmallCropBottomRatio)))
$smallTrimX = [int]($cropW * 0.05)
$smallTrimTop = [int]($cropH * 0.03)
$srcSmallRect = New-Object System.Drawing.Rectangle(
    ($minX + $smallTrimX),
    ($minY + $smallTrimTop),
    [Math]::Max(16, $cropW - 2 * $smallTrimX),
    [Math]::Max(16, $smallCropH - $smallTrimTop)
)

function Render-PngFrame([System.Drawing.Bitmap]$src, [System.Drawing.Rectangle]$srcRect, [int]$targetSize, [bool]$roundClip = $false) {
    $dst = New-Object System.Drawing.Bitmap($targetSize, $targetSize, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
    $g = [System.Drawing.Graphics]::FromImage($dst)
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::HighQuality
    $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    $g.Clear([System.Drawing.Color]::Transparent)

    $scale = [Math]::Min($targetSize / [double]$srcRect.Width, $targetSize / [double]$srcRect.Height)
    $dw = $srcRect.Width * $scale
    $dh = $srcRect.Height * $scale
    $dx = ($targetSize - $dw) / 2.0
    $dy = ($targetSize - $dh) / 2.0

    if ($roundClip) {
        $gp = New-Object System.Drawing.Drawing2D.GraphicsPath
        $rad = [Math]::Max(3.0, $targetSize * 0.22)
        $diam = $rad * 2.0
        $gp.AddArc([float]$dx, [float]$dy, [float]$diam, [float]$diam, 180, 90)
        $gp.AddArc([float]($dx + $dw - $diam), [float]$dy, [float]$diam, [float]$diam, 270, 90)
        $gp.AddArc([float]($dx + $dw - $diam), [float]($dy + $dh - $diam), [float]$diam, [float]$diam, 0, 90)
        $gp.AddArc([float]$dx, [float]($dy + $dh - $diam), [float]$diam, [float]$diam, 90, 90)
        $gp.CloseFigure()
        $g.SetClip($gp)
        $gp.Dispose()
    }

    $dstRect = New-Object System.Drawing.RectangleF([float]$dx, [float]$dy, [float]$dw, [float]$dh)
    $g.DrawImage($src, $dstRect, $srcRect, [System.Drawing.GraphicsUnit]::Pixel)

    if ($roundClip) {
        $g.ResetClip()
        $pen = New-Object System.Drawing.Pen([System.Drawing.Color]::FromArgb(180, 111, 78, 151), [float]([Math]::Max(1.0, $targetSize * 0.03)))
        $gp2 = New-Object System.Drawing.Drawing2D.GraphicsPath
        $rad2 = [Math]::Max(3.0, $targetSize * 0.22)
        $diam2 = $rad2 * 2.0
        $inset = 0.5
        $gp2.AddArc([float]($dx + $inset), [float]($dy + $inset), [float]$diam2, [float]$diam2, 180, 90)
        $gp2.AddArc([float]($dx + $dw - $diam2 - $inset), [float]($dy + $inset), [float]$diam2, [float]$diam2, 270, 90)
        $gp2.AddArc([float]($dx + $dw - $diam2 - $inset), [float]($dy + $dh - $diam2 - $inset), [float]$diam2, [float]$diam2, 0, 90)
        $gp2.AddArc([float]($dx + $inset), [float]($dy + $dh - $diam2 - $inset), [float]$diam2, [float]$diam2, 90, 90)
        $gp2.CloseFigure()
        $g.DrawPath($pen, $gp2)
        $gp2.Dispose()
        $pen.Dispose()
    }

    $g.Dispose()

    $ms = New-Object System.IO.MemoryStream
    $dst.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $dst.Dispose()
    return ,($ms.ToArray())
}

# Ensure output directories exist
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $OutIco) | Out-Null
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $OutPng) | Out-Null

# Write 256x256 PNG preview
$png256 = Render-PngFrame $fullBmp $srcFullRect 256 $false
[System.IO.File]::WriteAllBytes($OutPng, $png256)

# Write multi-resolution ICO (PNG-encoded entries: optional zoomed crop only when SmallCropBottomRatio > 0)
$sizes = @(256, 128, 64, 48, 32, 24, 16)
$frames = @()
foreach ($sz in $sizes) {
    if ($sz -ge 64 -or $SmallCropBottomRatio -le 0.0) {
        $frames += ,@($sz, (Render-PngFrame $fullBmp $srcFullRect $sz $false))
    } else {
        $frames += ,@($sz, (Render-PngFrame $fullBmp $srcSmallRect $sz $true))
    }
}
$fullBmp.Dispose()

$icoStream = New-Object System.IO.MemoryStream
$bw = New-Object System.IO.BinaryWriter($icoStream)
$bw.Write([UInt16]0)             # reserved
$bw.Write([UInt16]1)             # type = 1 (icon)
$bw.Write([UInt16]$frames.Count) # count

$offset = 6 + 16 * $frames.Count
foreach ($fr in $frames) {
    $sz = $fr[0]
    $bytes = $fr[1]
    $dimByte = if ($sz -ge 256) { [byte]0 } else { [byte]$sz }
    $bw.Write($dimByte)          # width
    $bw.Write($dimByte)          # height
    $bw.Write([byte]0)           # color count
    $bw.Write([byte]0)           # reserved
    $bw.Write([UInt16]1)         # planes
    $bw.Write([UInt16]32)        # bpp
    $bw.Write([UInt32]$bytes.Length)
    $bw.Write([UInt32]$offset)
    $offset += $bytes.Length
}
foreach ($fr in $frames) {
    $bw.Write($fr[1])
}
$bw.Flush()
[System.IO.File]::WriteAllBytes($OutIco, $icoStream.ToArray())
$bw.Dispose()

Write-Host "Generated ICO ($($icoStream.Length) bytes) -> $OutIco"
Write-Host "Generated PNG ($($png256.Length) bytes) -> $OutPng"
