param(
    [Parameter(Mandatory = $true)]
    [string]$SvgPath,

    [Parameter(Mandatory = $true)]
    [string]$IcoPath,

    [Parameter(Mandatory = $true)]
    [string]$PngPath
)

$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Drawing

function New-RoundedIconPath {
    param(
        [single]$X,
        [single]$Y,
        [single]$Width,
        [single]$Height,
        [single]$Radius
    )

    $diameter = $Radius * 2
    $path = [System.Drawing.Drawing2D.GraphicsPath]::new()
    $path.AddArc($X, $Y, $diameter, $diameter, 180, 90)
    $path.AddArc($X + $Width - $diameter, $Y, $diameter, $diameter, 270, 90)
    $path.AddArc($X + $Width - $diameter, $Y + $Height - $diameter, $diameter, $diameter, 0, 90)
    $path.AddArc($X, $Y + $Height - $diameter, $diameter, $diameter, 90, 90)
    $path.CloseFigure()
    return $path
}

function Convert-SvgPathToGraphicsPath {
    param(
        [string]$PathData,
        [double]$Scale
    )

    $tokens = @([System.Text.RegularExpressions.Regex]::Matches(
        $PathData, "[A-Za-z]|[-+]?(?:\d*\.\d+|\d+)"
    ) | ForEach-Object { $_.Value })
    $path = [System.Drawing.Drawing2D.GraphicsPath]::new()
    $index = 0
    $command = ""
    $x = 0.0
    $y = 0.0
    $startX = 0.0
    $startY = 0.0

    while ($index -lt $tokens.Count) {
        if ($tokens[$index] -cmatch "^[A-Za-z]$") {
            $command = $tokens[$index]
            $index++
            if ($command -ceq "z" -or $command -ceq "Z") {
                $path.CloseFigure()
                $x = $startX
                $y = $startY
                $command = ""
            }
            continue
        }

        if ($command -ceq "M" -or $command -ceq "m") {
            $nextX = [double]$tokens[$index]
            $nextY = [double]$tokens[$index + 1]
            $index += 2
            if ($command -ceq "m") {
                $nextX += $x
                $nextY += $y
                $command = "l"
            } else {
                $command = "L"
            }
            $path.StartFigure()
            $x = $nextX
            $y = $nextY
            $startX = $x
            $startY = $y
            continue
        }

        if ($command -ceq "L" -or $command -ceq "l") {
            $nextX = [double]$tokens[$index]
            $nextY = [double]$tokens[$index + 1]
            $index += 2
            if ($command -ceq "l") {
                $nextX += $x
                $nextY += $y
            }
        } elseif ($command -ceq "H" -or $command -ceq "h") {
            $nextX = [double]$tokens[$index]
            $index++
            if ($command -ceq "h") {
                $nextX += $x
            }
            $nextY = $y
        } elseif ($command -ceq "V" -or $command -ceq "v") {
            $nextY = [double]$tokens[$index]
            $index++
            if ($command -ceq "v") {
                $nextY += $y
            }
            $nextX = $x
        } else {
            throw "Unsupported SVG path command '$command' in $PathData"
        }

        $path.AddLine(
            [single]($x * $Scale), [single]($y * $Scale),
            [single]($nextX * $Scale), [single]($nextY * $Scale)
        )
        $x = $nextX
        $y = $nextY
    }

    return $path
}

function Get-IconDibBytes {
    param(
        [Parameter(Mandatory = $true)]
        [System.Drawing.Bitmap]$Bitmap
    )

    $width = $Bitmap.Width
    $height = $Bitmap.Height
    $rect = [System.Drawing.Rectangle]::new(0, 0, $width, $height)
    $locked = $Bitmap.LockBits(
        $rect,
        [System.Drawing.Imaging.ImageLockMode]::ReadOnly,
        [System.Drawing.Imaging.PixelFormat]::Format32bppArgb
    )
    try {
        $stride = $locked.Stride
        $pixels = New-Object byte[] ($stride * $height)
        [System.Runtime.InteropServices.Marshal]::Copy($locked.Scan0, $pixels, 0, $pixels.Length)
    } finally {
        $Bitmap.UnlockBits($locked)
    }

    $andStride = [int]([Math]::Ceiling($width / 32.0) * 4)
    $xorSize = $width * 4 * $height
    $stream = [System.IO.MemoryStream]::new()
    $writer = [System.IO.BinaryWriter]::new($stream)
    try {
        $writer.Write([UInt32]40)
        $writer.Write([Int32]$width)
        $writer.Write([Int32]($height * 2))
        $writer.Write([UInt16]1)
        $writer.Write([UInt16]32)
        $writer.Write([UInt32]0)
        $writer.Write([UInt32]($xorSize + $andStride * $height))
        $writer.Write([Int32]0)
        $writer.Write([Int32]0)
        $writer.Write([UInt32]0)
        $writer.Write([UInt32]0)
        for ($y = $height - 1; $y -ge 0; $y--) {
            $writer.Write($pixels, $y * $stride, $width * 4)
        }
        for ($y = $height - 1; $y -ge 0; $y--) {
            $mask = New-Object byte[] $andStride
            for ($x = 0; $x -lt $width; $x++) {
                if ($pixels[$y * $stride + $x * 4 + 3] -lt 128) {
                    $index = $x -shr 3
                    $mask[$index] = $mask[$index] -bor [byte](0x80 -shr ($x -band 7))
                }
            }
            $writer.Write($mask, 0, $andStride)
        }
        $writer.Flush()
        return $stream.ToArray()
    } finally {
        $writer.Dispose()
        $stream.Dispose()
    }
}

$svg = [xml][System.IO.File]::ReadAllText($SvgPath)
$viewBox = $svg.DocumentElement.GetAttribute("viewBox") -split "\s+"
if ($viewBox.Count -ne 4 -or [double]$viewBox[2] -le 0) {
    throw "The icon SVG needs a valid square viewBox."
}
$scale = 1024.0 / [double]$viewBox[2]
$outputDirectory = [System.IO.Path]::GetDirectoryName([System.IO.Path]::GetFullPath($IcoPath))
[System.IO.Directory]::CreateDirectory($outputDirectory) | Out-Null

$canvas = [System.Drawing.Bitmap]::new(1024, 1024, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
$graphics = [System.Drawing.Graphics]::FromImage($canvas)
$graphics.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
$graphics.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
$graphics.Clear([System.Drawing.Color]::Transparent)

try {
    foreach ($element in $svg.DocumentElement.ChildNodes) {
        if ($element -isnot [System.Xml.XmlElement]) {
            continue
        }

        if ($element.LocalName -eq "rect") {
            $x = [single]([double]$element.GetAttribute("x") * $scale)
            $y = [single]([double]$element.GetAttribute("y") * $scale)
            $width = [single]([double]$element.GetAttribute("width") * $scale)
            $height = [single]([double]$element.GetAttribute("height") * $scale)
            $radius = [single]([double]$element.GetAttribute("rx") * $scale)
            $shape = New-RoundedIconPath -X $x -Y $y -Width $width -Height $height -Radius $radius
        } elseif ($element.LocalName -eq "path") {
            $shape = Convert-SvgPathToGraphicsPath -PathData $element.GetAttribute("d") -Scale $scale
        } else {
            throw "Unsupported SVG element '$($element.LocalName)' in the application icon."
        }

        $fill = $element.GetAttribute("fill")
        if ([string]::IsNullOrWhiteSpace($fill)) {
            $fill = $svg.DocumentElement.GetAttribute("fill")
        }
        if (-not [string]::IsNullOrWhiteSpace($fill) -and $fill -ne "none") {
            $brush = [System.Drawing.SolidBrush]::new([System.Drawing.ColorTranslator]::FromHtml($fill))
            $graphics.FillPath($brush, $shape)
            $brush.Dispose()
        }

        $stroke = $element.GetAttribute("stroke")
        if ([string]::IsNullOrWhiteSpace($stroke)) {
            $stroke = $svg.DocumentElement.GetAttribute("stroke")
        }
        if (-not [string]::IsNullOrWhiteSpace($stroke) -and $stroke -ne "none") {
            $widthText = $element.GetAttribute("stroke-width")
            if ([string]::IsNullOrWhiteSpace($widthText)) {
                $widthText = $svg.DocumentElement.GetAttribute("stroke-width")
            }
            $pen = [System.Drawing.Pen]::new(
                [System.Drawing.ColorTranslator]::FromHtml($stroke),
                [single]([double]$widthText * $scale)
            )
            $lineCap = $element.GetAttribute("stroke-linecap")
            if ([string]::IsNullOrWhiteSpace($lineCap)) {
                $lineCap = $svg.DocumentElement.GetAttribute("stroke-linecap")
            }
            if ($lineCap -eq "round") {
                $pen.StartCap = [System.Drawing.Drawing2D.LineCap]::Round
                $pen.EndCap = [System.Drawing.Drawing2D.LineCap]::Round
            }
            $lineJoin = $element.GetAttribute("stroke-linejoin")
            if ([string]::IsNullOrWhiteSpace($lineJoin)) {
                $lineJoin = $svg.DocumentElement.GetAttribute("stroke-linejoin")
            }
            if ($lineJoin -eq "round") {
                $pen.LineJoin = [System.Drawing.Drawing2D.LineJoin]::Round
            }
            $graphics.DrawPath($pen, $shape)
            $pen.Dispose()
        }

        $shape.Dispose()
    }

    $canvas.Save($PngPath, [System.Drawing.Imaging.ImageFormat]::Png)

    # Windows Explorer requests small icons even when no window exists.
    # 16-128 使用传统 32 位 BMP 图标项，仅 256 使用 PNG：小尺寸 PNG 图标项在部分
    # Windows 外壳路径（桌面、资源管理器、图标缓存）兼容性差，会显示旧图标或通用图标。
    $sizes = @(16, 20, 24, 32, 40, 48, 64, 128, 256)
    $entries = @()
    foreach ($size in $sizes) {
        $bitmap = [System.Drawing.Bitmap]::new($size, $size, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
        $g = [System.Drawing.Graphics]::FromImage($bitmap)
        try {
            $g.Clear([System.Drawing.Color]::Transparent)
            $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
            $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::Half
            $g.DrawImage($canvas, 0, 0, $size, $size)
            if ($size -ge 256) {
                $stream = [System.IO.MemoryStream]::new()
                try {
                    $bitmap.Save($stream, [System.Drawing.Imaging.ImageFormat]::Png)
                    $entries += [pscustomobject]@{ Size = $size; Data = $stream.ToArray() }
                } finally {
                    $stream.Dispose()
                }
            } else {
                $entries += [pscustomobject]@{ Size = $size; Data = (Get-IconDibBytes -Bitmap $bitmap) }
            }
        } finally {
            $g.Dispose()
            $bitmap.Dispose()
        }
    }

    $icoStream = [System.IO.MemoryStream]::new()
    $writer = [System.IO.BinaryWriter]::new($icoStream)
    try {
        $writer.Write([UInt16]0)
        $writer.Write([UInt16]1)
        $writer.Write([UInt16]$entries.Count)
        $offset = 6 + 16 * $entries.Count
        foreach ($entry in $entries) {
            # ICO encodes 256 as zero in the one-byte dimensions.
            $writer.Write([byte]($entry.Size % 256))
            $writer.Write([byte]($entry.Size % 256))
            $writer.Write([byte]0)
            $writer.Write([byte]0)
            $writer.Write([UInt16]1)
            $writer.Write([UInt16]32)
            $writer.Write([UInt32]$entry.Data.Length)
            $writer.Write([UInt32]$offset)
            $offset += $entry.Data.Length
        }
        foreach ($entry in $entries) {
            $writer.Write([byte[]]$entry.Data)
        }
        $writer.Flush()
        [System.IO.File]::WriteAllBytes($IcoPath, $icoStream.ToArray())
    } finally {
        $writer.Dispose()
        $icoStream.Dispose()
    }
}
finally {
    $graphics.Dispose()
    $canvas.Dispose()
}
