# Generate src/ui_font_pixel.h: 16px 1bpp pixel glyphs.
# CJK from SimSun 16px (bitmap strike), Latin from Monocraft 16px.
param(
  [string]$SrcDir = "$PSScriptRoot\..\src",
  [string]$OutFile = "$PSScriptRoot\..\src\ui_font_pixel.h",
  [string]$MonoFont = "$env:LOCALAPPDATA\Microsoft\Windows\Fonts\Monocraft-no-ligatures.ttc",
  [string]$MonoFamily = "Monocraft"
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing

$pfc = New-Object System.Drawing.Text.PrivateFontCollection
if (Test-Path $MonoFont) {
  $pfc.AddFontFile($MonoFont)
} else {
  $MonoFont = "$env:WINDIR\Fonts\consola.ttf"
  $MonoFamily = "Consolas"
}
$cjkFamily = 'SimSun'

$uiFont = Join-Path $SrcDir 'ui_font.h'
$txt = [IO.File]::ReadAllText($uiFont)
$m = [regex]::Match($txt, 'ui_font_index\[(\d+)\] = \{')
if (-not $m.Success) { throw 'ui_font_index not found' }
$start = $m.Index + $m.Length
$end = $txt.IndexOf('};', $start)
$raw = $txt.Substring($start, $end - $start)
$charset = [regex]::Matches($raw, '\{(\d+),') | ForEach-Object { [int]$_.Groups[1].Value } | Sort-Object -Unique

$size = 16
$monoFont = [System.Drawing.Font]::new($monoFamily, $size, [System.Drawing.GraphicsUnit]::Pixel)
$cjkFont = [System.Drawing.Font]::new($cjkFamily, $size, [System.Drawing.GraphicsUnit]::Pixel)
$canvas = New-Object System.Drawing.Bitmap 64, 64
$g = [System.Drawing.Graphics]::FromImage($canvas)
$g.TextRenderingHint = [System.Drawing.Text.TextRenderingHint]::SingleBitPerPixelGridFit
$g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::None
$g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::Half
$rect = New-Object System.Drawing.Rectangle 0, 0, 64, 64
$buf = New-Object byte[] (64 * 64 * 4)
$stride = 64 * 4

function Get-Ink([string]$ch, $font) {
  $g.Clear([System.Drawing.Color]::Black)
  $g.DrawString($ch, $font, [System.Drawing.Brushes]::White, 0, 0)
  $g.Flush()
  $bmpData = $canvas.LockBits($rect, [System.Drawing.Imaging.ImageLockMode]::ReadOnly, [System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
  $stride = $bmpData.Stride
  [System.Runtime.InteropServices.Marshal]::Copy($bmpData.Scan0, $buf, 0, $stride * 64)
  $canvas.UnlockBits($bmpData)
  $minX = 99; $maxX = -1; $minY = 99; $maxY = -1
  for ($y = 0; $y -lt 64; $y++) {
    $row = $y * $stride
    for ($x = 0; $x -lt 64; $x++) {
      if ($buf[$row + $x * 4] -gt 127) {
        if ($x -lt $minX) { $minX = $x }
        if ($x -gt $maxX) { $maxX = $x }
        if ($y -lt $minY) { $minY = $y }
        if ($y -gt $maxY) { $maxY = $y }
      }
    }
  }
  [pscustomobject]@{ minX = $minX; maxX = $maxX; minY = $minY; maxY = $maxY }
}

function Get-Baseline($font) {
  $h = Get-Ink 'H' $font
  return ($h.maxY + 1)
}

$monoBase = Get-Baseline $monoFont
$cjkBase = Get-Baseline $cjkFont
Write-Output "baseline mono=$monoBase cjk=$cjkBase"

$sf = [System.Drawing.StringFormat]::GenericTypographic

$sb = New-Object System.Text.StringBuilder
[void]$sb.AppendLine('/* Auto-generated 16px pixel font (SimSun CJK + Monocraft Latin). Do not edit.')
[void]$sb.AppendLine('   Regenerate with tools/gen_pixel_font.ps1 */')
[void]$sb.AppendLine('#ifndef UI_FONT_PIXEL_H')
[void]$sb.AppendLine('#define UI_FONT_PIXEL_H')
[void]$sb.AppendLine('#define PX_FONT_LINE 20')
[void]$sb.AppendLine('typedef struct { unsigned int cp; unsigned char adv, w, h; signed char ox, oy;')
[void]$sb.AppendLine('                 const unsigned short *rows; } pxglyph_t;')

$glyphs = New-Object System.Collections.ArrayList
$idx = 0
foreach ($cp in $charset) {
  $ch = [char]::ConvertFromUtf32($cp)
  $isCjk = ($cp -ge 0x2E80)
  $font = if ($isCjk) { $cjkFont } else { $monoFont }
  $base = if ($isCjk) { $cjkBase } else { $monoBase }
  $adv = [int][math]::Round($g.MeasureString($ch, $font, 1000, $sf).Width)
  $ink = Get-Ink $ch $font
  if ($ink.maxX -lt 0) {
    [void]$glyphs.Add([pscustomobject]@{ cp = $cp; adv = $adv; w = 0; h = 0; ox = 0; oy = 0; rows = @() })
    continue
  }
  $w = $ink.maxX - $ink.minX + 1
  $h = $ink.maxY - $ink.minY + 1
  $rows = New-Object 'System.Collections.Generic.List[int]'
  for ($y = 0; $y -lt $h; $y++) {
    $bits = 0
    $row = ($ink.minY + $y) * $stride
    for ($x = 0; $x -lt $w; $x++) {
      if ($buf[$row + ($ink.minX + $x) * 4] -gt 127) { $bits = $bits -bor (1 -shl $x) }
    }
    $rows.Add($bits)
  }
  [void]$glyphs.Add([pscustomobject]@{
    cp = $cp; adv = $adv; w = $w; h = $h
    ox = $ink.minX; oy = ($ink.minY - $base); rows = $rows.ToArray()
  })
  $idx++
  if ($idx % 50 -eq 0) { Write-Output "  $idx/$($charset.Count)" }
}

$n = 0
foreach ($gl in $glyphs) {
  if ($gl.h -eq 0) { continue }
  $vals = ($gl.rows | ForEach-Object { '0x{0:x4}' -f $_ }) -join ','
  [void]$sb.AppendLine("static const unsigned short px_g$n[] = {$vals};")
  $n++
}
[void]$sb.AppendLine("static const pxglyph_t px_index[$($glyphs.Count)] = {")
$n = 0
foreach ($gl in $glyphs) {
  $ptr = if ($gl.h -eq 0) { '0' } else { "px_g$n" }
  if ($gl.h -ne 0) { $n++ }
  [void]$sb.AppendLine("  {$($gl.cp),$($gl.adv),$($gl.w),$($gl.h),$($gl.ox),$($gl.oy),$ptr},")
}
[void]$sb.AppendLine('};')
[void]$sb.AppendLine('#endif')
[IO.File]::WriteAllText($OutFile, $sb.ToString(), (New-Object System.Text.UTF8Encoding $false))
$g.Dispose(); $canvas.Dispose()
Write-Output "wrote $OutFile glyphs=$($glyphs.Count)"
