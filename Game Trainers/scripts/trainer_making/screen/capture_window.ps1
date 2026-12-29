# Screenshot of one window's client area, without bringing it to the front - how an agent reads a
# game's HUD or a trainer's window. PrintWindow with PW_RENDERFULLCONTENT captures DirectX
# flip-model windows, which a grab of the desktop misses, and windows behind others.
#
#   .\scripts\trainer_making\screen\capture_window.ps1 -ProcessName <exe name without .exe> -Out shot.png
#       [-Title <part of the title>] [-Handle <hwnd>]   pick the window another way
#       [-Scale <factor>]           the image's size; by default it fits in 1280 x 1280
#       [-Crop x,y,w,h]             only this part of the client area, e.g. a HUD counter to read
#       [-Count n -IntervalMs t]    n images t ms apart, as <Out>_0.png ...; plus <Out>_sheet.png,
#                                   all of them on one image, to look at a sequence at once
#
# Coordinates (-Crop, and every coordinate input.ps1 takes) are the window's own client
# coordinates: the pixels of an image taken at -Scale 1. The script prints how to get from the
# image it wrote back to them. A window that is minimized has nothing to capture.

param(
    [string]$ProcessName,
    [string]$Title,
    [string]$Handle,
    [Parameter(Mandatory)] [string]$Out,
    [double]$Scale = 0,
    [string]$Crop,
    [int]$Count = 1,
    [int]$IntervalMs = 200
)

. (Join-Path $PSScriptRoot "screen_common.ps1")
Add-Type -AssemblyName System.Drawing

$window = Select-Window $ProcessName $Title $Handle
if ($window.Minimized) { throw "The window is minimized: $(Format-Window $window). Restore it first (window.ps1 behind)." }

$region = New-Object System.Drawing.Rectangle 0, 0, $window.Width, $window.Height
if ($Crop) {
    $c = @($Crop -split ',' | ForEach-Object { [int]$_.Trim() })
    if ($c.Count -ne 4) { throw "-Crop takes x,y,w,h" }
    $region = [System.Drawing.Rectangle]::Intersect($region, (New-Object System.Drawing.Rectangle $c[0], $c[1], $c[2], $c[3]))
    if ($region.Width -le 0 -or $region.Height -le 0) { throw "-Crop $Crop is outside the client area ($($window.Width)x$($window.Height))." }
}
if ($Scale -le 0) { $Scale = [math]::Min(1.0, 1280.0 / [math]::Max($region.Width, $region.Height)) }

function Save-Frame([string]$Path) {
    # PrintWindow draws a DPI-unaware window at its own size, into the top left of the physical one.
    $bitmap = New-Object System.Drawing.Bitmap ([math]::Max(1, $window.PhysicalWidth)), ([math]::Max(1, $window.PhysicalHeight))
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
    $hdc = $graphics.GetHdc()
    $ok = [GcmScreen]::PrintWindow($window.Handle, $hdc, 3) # PW_CLIENTONLY | PW_RENDERFULLCONTENT
    $graphics.ReleaseHdc($hdc)
    $graphics.Dispose()
    if (-not $ok) {
        $bitmap.Dispose()
        # Windows refuses a capture to a program with lower rights than the window's own.
        $why = if ([GcmScreen]::IsWindow($window.Handle)) { "it runs elevated? Start a trainer with start_trainer.ps1." } else { "it has closed." }
        throw "PrintWindow failed for $(Format-Window $window) - $why"
    }

    $image = New-Object System.Drawing.Bitmap ([math]::Max(1, [int]($region.Width * $Scale))), ([math]::Max(1, [int]($region.Height * $Scale)))
    $graphics = [System.Drawing.Graphics]::FromImage($image)
    $graphics.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $graphics.DrawImage($bitmap, (New-Object System.Drawing.Rectangle 0, 0, $image.Width, $image.Height), $region, [System.Drawing.GraphicsUnit]::Pixel)
    $graphics.Dispose()
    $bitmap.Dispose()
    $image.Save($Path, [System.Drawing.Imaging.ImageFormat]::Png)
    $image.Dispose()
}

$Out = [IO.Path]::GetFullPath($Out)
$paths = @()
if ($Count -le 1) {
    Save-Frame $Out
    $paths += $Out
} else {
    $stem = [IO.Path]::Combine([IO.Path]::GetDirectoryName($Out), [IO.Path]::GetFileNameWithoutExtension($Out))
    for ($i = 0; $i -lt $Count; $i++) {
        $path = "${stem}_$i.png"
        Save-Frame $path
        $paths += $path
        if ($i -lt $Count - 1) { Start-Sleep -Milliseconds $IntervalMs }
    }
    # The sheet: frames in reading order, three across, each half the size it was saved at.
    $frames = $paths | ForEach-Object { [System.Drawing.Image]::FromFile($_) }
    $columns = [math]::Min(3, $frames.Count)
    $w = [int]($frames[0].Width / 2); $h = [int]($frames[0].Height / 2)
    $sheet = New-Object System.Drawing.Bitmap ($w * $columns), ($h * [math]::Ceiling($frames.Count / $columns))
    $graphics = [System.Drawing.Graphics]::FromImage($sheet)
    for ($i = 0; $i -lt $frames.Count; $i++) {
        $graphics.DrawImage($frames[$i], ($i % $columns) * $w, [math]::Floor($i / $columns) * $h, $w, $h)
        $frames[$i].Dispose()
    }
    $graphics.Dispose()
    $sheet.Save("${stem}_sheet.png", [System.Drawing.Imaging.ImageFormat]::Png)
    $sheet.Dispose()
    $paths += "${stem}_sheet.png"
}

"window: $(Format-Window $window)"
$paths | ForEach-Object { "saved $_" }
$mapping = if ($Scale -eq 1) { "image pixel = client coordinate" } else { "client coordinate = image pixel / $([math]::Round($Scale, 4))" }
if ($region.X -or $region.Y) { $mapping += " + ($($region.X), $($region.Y))" }
if ($Count -gt 1) { $mapping += "; the sheet is at half the frames' size" }
$mapping
