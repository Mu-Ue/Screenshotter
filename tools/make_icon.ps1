# Writes src\app.ico: graphite rounded square with four white viewfinder brackets, PNG frames at the sizes Windows asks for.
# Run once after changing the design: powershell -NoProfile -File tools\make_icon.ps1
Add-Type -AssemblyName System.Drawing
$sizes = 16, 20, 24, 32, 40, 48, 64, 256
$frames = foreach ($s in $sizes) {
    $bmp = New-Object System.Drawing.Bitmap $s, $s
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.SmoothingMode = 'AntiAlias'
    $k = $s / 256  # the design is drawn on a 256 grid
    $r = 120 * $k  # corner diameter
    $p = New-Object System.Drawing.Drawing2D.GraphicsPath
    $p.AddArc(0, 0, $r, $r, 180, 90); $p.AddArc($s - $r, 0, $r, $r, 270, 90)
    $p.AddArc($s - $r, $s - $r, $r, $r, 0, 90); $p.AddArc(0, $s - $r, $r, $r, 90, 90); $p.CloseFigure()
    $brush = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(30, 35, 45))
    $g.FillPath($brush, $p)
    $brush.Dispose()
    $p.Dispose()
    $pen = New-Object System.Drawing.Pen ([System.Drawing.Color]::White), ([Math]::Max(1.5, 22 * $k))
    $pen.StartCap = 'Round'; $pen.EndCap = 'Round'; $pen.LineJoin = 'Round'
    $a = 60; $b = 196; $l = 40  # bracket box and arm length
    foreach ($c in @(@($a, $a, 1, 1), @($b, $a, -1, 1), @($b, $b, -1, -1), @($a, $b, 1, -1))) {
        $x = $c[0]; $y = $c[1]
        $pts = [System.Drawing.PointF[]]@(
            (New-Object System.Drawing.PointF (($x * $k), (($y + $c[3] * $l) * $k))),
            (New-Object System.Drawing.PointF (($x * $k), ($y * $k))),
            (New-Object System.Drawing.PointF ((($x + $c[2] * $l) * $k), ($y * $k))))
        $g.DrawLines($pen, $pts)
    }
    $pen.Dispose()
    $g.Dispose()
    $ms = New-Object System.IO.MemoryStream
    $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
    , $ms.ToArray()
    $ms.Dispose()
}
$out = New-Object System.IO.MemoryStream
$bw = New-Object System.IO.BinaryWriter $out
$bw.Write([UInt16]0); $bw.Write([UInt16]1); $bw.Write([UInt16]$sizes.Count)
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
    $d = if ($sizes[$i] -ge 256) { 0 } else { $sizes[$i] }  # 0 means 256
    $bw.Write([byte]$d); $bw.Write([byte]$d); $bw.Write([byte]0); $bw.Write([byte]0)
    $bw.Write([UInt16]1); $bw.Write([UInt16]32); $bw.Write([UInt32]$frames[$i].Length); $bw.Write([UInt32]$offset)
    $offset += $frames[$i].Length
}
foreach ($f in $frames) { $bw.Write($f) }
[System.IO.File]::WriteAllBytes((Join-Path $PSScriptRoot '..\src\app.ico'), $out.ToArray())
$bw.Dispose()
