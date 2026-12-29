# Mouse and keyboard input to one window, for an agent driving a game or a trainer.
#
#   .\scripts\trainer_making\screen\input.ps1 <command> <values> -ProcessName <name> | -Title <part> | -Handle <hwnd> [-Real]
#
#   click x y [-Button left|right|middle] [-Double]
#   move x y
#   drag x1 y1 x2 y2 [-DurationMs 500]
#   scroll notches [x y]                     positive scrolls up
#   key <name> [-HoldMs 80]                  Enter, Escape, Space, Tab, Backspace, Delete, Left, Up,
#                                            Home, PageDown, F1..F24, A..Z, 0..9; with modifiers
#                                            joined by +, as ctrl+s or shift+tab
#   text "<characters>"
#
# x and y are the window's client coordinates: the pixels of a capture_window.ps1 image taken at
# -Scale 1 (it prints the factor for any other scale).
#
# Without -Real the input is posted to the window as messages: the user's cursor and keyboard focus
# stay where they are, and the window does not come to the front. A trainer's window takes this
# (start the trainer with start_trainer.ps1, or it runs elevated and Windows drops the messages), as
# does any program that reads input from its messages. Modifier keys do not reach a program that
# asks Windows whether they are down; send those with -Real.
#
# -Real sends input as if from the devices: the window is brought to the front first, and the
# user's cursor and focus move with it. A game that reads the mouse and keyboard through raw input
# or DirectInput, as many do, ignores posted messages and needs this. Tell the user before using it.

param(
    [Parameter(Position = 0, Mandatory)] [ValidateSet("click", "move", "drag", "scroll", "key", "text")] [string]$Command,
    [Parameter(Position = 1, ValueFromRemainingArguments)] [string[]]$Values,
    [string]$ProcessName,
    [string]$Title,
    [string]$Handle,
    [switch]$Real,
    [ValidateSet("left", "right", "middle")] [string]$Button = "left",
    [switch]$Double,
    [int]$DurationMs = 500,
    [int]$HoldMs = 80
)

. (Join-Path $PSScriptRoot "screen_common.ps1")

$window = Select-Window $ProcessName $Title $Handle
if ($window.Minimized) { throw "The window is minimized: $(Format-Window $window). Bring it back first (window.ps1 behind)." }
$Values = @($Values)

function Need([int]$count, [string]$usage) {
    if ($Values.Count -lt $count) { throw "usage: input.ps1 $usage" }
}

function Get-LParam([int]$x, [int]$y) { [IntPtr](($y -shl 16) -bor ($x -band 0xFFFF)) }

# --- Posted ---------------------------------------------------------------------------------------

$buttons = @{
    left   = @{ Down = 0x0201; Up = 0x0202; DoubleDown = 0x0203; Flag = 0x0001; RealDown = 0x0002; RealUp = 0x0004 }
    right  = @{ Down = 0x0204; Up = 0x0205; DoubleDown = 0x0206; Flag = 0x0002; RealDown = 0x0008; RealUp = 0x0010 }
    middle = @{ Down = 0x0207; Up = 0x0208; DoubleDown = 0x0209; Flag = 0x0010; RealDown = 0x0020; RealUp = 0x0040 }
}
$WM_MOUSEMOVE = 0x0200; $WM_MOUSEWHEEL = 0x020A; $WM_KEYDOWN = 0x0100; $WM_KEYUP = 0x0101; $WM_CHAR = 0x0102

# The window under the point - a control inside the window, if it has any - and the point in it.
function Get-PostTarget([int]$x, [int]$y) {
    $target = $window.Handle
    $point = New-Object GcmScreen+POINT
    $point.X = [int][math]::Round($x * $window.Scale); $point.Y = [int][math]::Round($y * $window.Scale)
    while ($true) {
        $child = [GcmScreen]::ChildWindowFromPointEx($target, $point, 0x7) # skip invisible, disabled, transparent
        if ($child -eq [IntPtr]::Zero -or $child -eq $target) { break }
        [void][GcmScreen]::MapWindowPoints($target, $child, [ref]$point, 1)
        $target = $child
    }
    if ($target -eq $window.Handle) { return @($target, $x, $y) }
    return @($target, [int][math]::Round($point.X / $window.Scale), [int][math]::Round($point.Y / $window.Scale))
}

# Why a post failed: the window went away (a dialog dismissed, the program quit), or it refuses
# input from a program with lower rights than its own.
function Get-PostFailure([IntPtr]$target) {
    if (-not [GcmScreen]::IsWindow($target)) {
        return "Posting to the window failed - it has closed."
    }
    return "Posting to the window failed - it runs elevated? Start a trainer with start_trainer.ps1."
}

function Send-Posted([IntPtr]$target, [uint32]$message, [IntPtr]$wParam, [IntPtr]$lParam) {
    if (-not [GcmScreen]::PostMessageW($target, $message, $wParam, $lParam)) {
        throw (Get-PostFailure $target)
    }
}

# A click is posted whole: move, press, move, release, arriving together (PostTogether). Posted one
# at a time, a frame can run between the move and the press, and a program that learns from Windows
# that the real cursor is elsewhere moves its mouse back there: Dear ImGui, which draws the trainers,
# does, so the press would land where the user's cursor is. Together, the press is read at the point
# and the release a frame later, still there.
function Invoke-PostedClick([int]$x, [int]$y) {
    $target, $tx, $ty = Get-PostTarget $x $y
    $b = $buttons[$Button]
    $l = Get-LParam $tx $ty
    $messages = @($WM_MOUSEMOVE, $b.Down, $WM_MOUSEMOVE, $b.Up)
    $wParams = @(0, $b.Flag, $b.Flag, 0)
    if ($Double) {
        $messages += @($WM_MOUSEMOVE, $b.DoubleDown, $WM_MOUSEMOVE, $b.Up)
        $wParams += @(0, $b.Flag, $b.Flag, 0)
    }
    $ok = [GcmScreen]::PostTogether([IntPtr[]](@($target) * $messages.Count), [uint32[]]$messages,
        [IntPtr[]]($wParams | ForEach-Object { [IntPtr]$_ }), [IntPtr[]](@($l) * $messages.Count))
    if (-not $ok) { throw (Get-PostFailure $target) }
}

# --- Real -----------------------------------------------------------------------------------------

function New-MouseInput([uint32]$flags, [int]$dx = 0, [int]$dy = 0, [int]$data = 0) {
    return [GcmScreen]::Mouse($flags, $dx, $dy, $data)
}

function New-KeyInput([uint16]$scan, [uint32]$flags, [uint16]$vk = 0) {
    return [GcmScreen]::Key($vk, $scan, $flags)
}

# A move to a point on the physical screen, as an absolute position over the whole desktop, which
# raw input reports as mouse movement too.
function New-MoveTo([int]$sx, [int]$sy) {
    $left = [GcmScreen]::GetSystemMetrics(76); $top = [GcmScreen]::GetSystemMetrics(77)
    $width = [GcmScreen]::GetSystemMetrics(78); $height = [GcmScreen]::GetSystemMetrics(79)
    $nx = [int][math]::Round(($sx - $left) * 65535.0 / [math]::Max(1, $width - 1))
    $ny = [int][math]::Round(($sy - $top) * 65535.0 / [math]::Max(1, $height - 1))
    return New-MouseInput 0xC001 $nx $ny # MOVE | VIRTUALDESK | ABSOLUTE
}

function Enter-Real {
    if (-not (Set-WindowFront $window)) { throw "Windows kept $(Format-Window $window) behind the window in front, so real input would go elsewhere." }
}

# --- Keys -----------------------------------------------------------------------------------------

Add-Type -AssemblyName System.Windows.Forms
$aliases = @{ esc = "Escape"; return = "Enter"; backspace = "Back"; del = "Delete"; ins = "Insert"; pgup = "PageUp"; pgdn = "PageDown"
              ctrl = "ControlKey"; control = "ControlKey"; shift = "ShiftKey"; alt = "Menu"; win = "LWin" }

function Get-VirtualKey([string]$name) {
    $n = $name.Trim()
    if ($aliases.ContainsKey($n.ToLower())) { $n = $aliases[$n.ToLower()] }
    elseif ($n -match '^\d$') { $n = "D$n" }
    $key = [System.Windows.Forms.Keys]::None
    if (-not [Enum]::TryParse([System.Windows.Forms.Keys], $n, $true, [ref]$key) -or $key -eq [System.Windows.Forms.Keys]::None) {
        throw "Unknown key '$name'. Keys are named as in System.Windows.Forms.Keys (Enter, Escape, F5, A, D1 ...), or 0-9."
    }
    return [int]$key
}

# Scan code and whether it is an extended key (the arrows, Insert, Home ... on their own block).
function Get-Scan([int]$vk) {
    $code = [GcmScreen]::MapVirtualKeyW([uint32]$vk, 4) # MAPVK_VK_TO_VSC_EX
    return @([int]($code -band 0xFF), [bool](($code -band 0xFF00) -eq 0xE000))
}

function Send-Keys([int[]]$vks) {
    if ($Real) {
        $down = @(); $up = @()
        foreach ($vk in $vks) {
            $scan, $extended = Get-Scan $vk
            $flags = 0x0008 -bor $(if ($extended) { 0x0001 } else { 0 }) # SCANCODE [| EXTENDEDKEY]
            $down += New-KeyInput $scan $flags
            $up = @(New-KeyInput $scan ($flags -bor 0x0002)) + $up        # KEYUP, in reverse order
        }
        [GcmScreen]::Send([GcmScreen+INPUT[]]$down)
        Start-Sleep -Milliseconds $HoldMs
        [GcmScreen]::Send([GcmScreen+INPUT[]]$up)
        return
    }
    foreach ($vk in $vks) {
        $scan, $extended = Get-Scan $vk
        Send-Posted $window.Handle $WM_KEYDOWN ([IntPtr]$vk) ([IntPtr](1 -bor ($scan -shl 16) -bor ([int]$extended -shl 24)))
    }
    Start-Sleep -Milliseconds $HoldMs
    [array]::Reverse($vks)
    foreach ($vk in $vks) {
        $scan, $extended = Get-Scan $vk
        Send-Posted $window.Handle $WM_KEYUP ([IntPtr]$vk) ([IntPtr]([int64]1 -bor ($scan -shl 16) -bor ([int]$extended -shl 24) -bor (3L -shl 30)))
    }
}

# --- Commands -------------------------------------------------------------------------------------

switch ($Command) {
    "click" {
        Need 2 "click x y"
        $x = [int]$Values[0]; $y = [int]$Values[1]
        if ($Real) {
            Enter-Real
            $sx, $sy = ConvertTo-ScreenPoint $window $x $y
            $b = $buttons[$Button]
            $clicks = if ($Double) { 2 } else { 1 }
            $inputs = @(New-MoveTo $sx $sy)
            for ($i = 0; $i -lt $clicks; $i++) { $inputs += New-MouseInput $b.RealDown; $inputs += New-MouseInput $b.RealUp }
            [GcmScreen]::Send([GcmScreen+INPUT[]]$inputs)
        } else {
            Invoke-PostedClick $x $y
        }
        "$(if ($Double) { 'double-' })clicked $Button at $x,$y $(if ($Real) { '(real)' } else { '(posted)' }) in $(Format-Window $window)"
    }
    "move" {
        Need 2 "move x y"
        $x = [int]$Values[0]; $y = [int]$Values[1]
        if ($Real) {
            Enter-Real
            $sx, $sy = ConvertTo-ScreenPoint $window $x $y
            [GcmScreen]::Send([GcmScreen+INPUT[]]@(New-MoveTo $sx $sy))
        } else {
            $target, $tx, $ty = Get-PostTarget $x $y
            Send-Posted $target $WM_MOUSEMOVE ([IntPtr]0) (Get-LParam $tx $ty)
        }
        "moved to $x,$y"
    }
    "drag" {
        Need 4 "drag x1 y1 x2 y2"
        $x1, $y1, $x2, $y2 = $Values[0..3] | ForEach-Object { [int]$_ }
        $steps = [math]::Max(2, [int]($DurationMs / 25))
        $b = $buttons[$Button]
        if ($Real) {
            Enter-Real
            $sx, $sy = ConvertTo-ScreenPoint $window $x1 $y1
            [GcmScreen]::Send([GcmScreen+INPUT[]]@((New-MoveTo $sx $sy), (New-MouseInput $b.RealDown)))
            for ($i = 1; $i -le $steps; $i++) {
                Start-Sleep -Milliseconds 25
                $sx, $sy = ConvertTo-ScreenPoint $window ([int]($x1 + ($x2 - $x1) * $i / $steps)) ([int]($y1 + ($y2 - $y1) * $i / $steps))
                [GcmScreen]::Send([GcmScreen+INPUT[]]@(New-MoveTo $sx $sy))
            }
            Start-Sleep -Milliseconds 100
            [GcmScreen]::Send([GcmScreen+INPUT[]]@(New-MouseInput $b.RealUp))
        } else {
            $target, $tx, $ty = Get-PostTarget $x1 $y1
            $dx = $tx - $x1; $dy = $ty - $y1 # from the window's coordinates to the target's
            Send-Posted $target $WM_MOUSEMOVE ([IntPtr]0) (Get-LParam $tx $ty)
            Send-Posted $target $b.Down ([IntPtr]$b.Flag) (Get-LParam $tx $ty)
            for ($i = 1; $i -le $steps; $i++) {
                Start-Sleep -Milliseconds 25
                $l = Get-LParam ([int]($x1 + ($x2 - $x1) * $i / $steps) + $dx) ([int]($y1 + ($y2 - $y1) * $i / $steps) + $dy)
                Send-Posted $target $WM_MOUSEMOVE ([IntPtr]$b.Flag) $l
            }
            Start-Sleep -Milliseconds 100
            Send-Posted $target $b.Up ([IntPtr]0) (Get-LParam ($x2 + $dx) ($y2 + $dy))
        }
        "dragged $x1,$y1 -> $x2,$y2 over $DurationMs ms $(if ($Real) { '(real)' } else { '(posted)' })"
    }
    "scroll" {
        Need 1 "scroll notches [x y]"
        $notches = [int]$Values[0]
        $x = if ($Values.Count -ge 3) { [int]$Values[1] } else { [int]($window.Width / 2) }
        $y = if ($Values.Count -ge 3) { [int]$Values[2] } else { [int]($window.Height / 2) }
        $sx, $sy = ConvertTo-ScreenPoint $window $x $y
        if ($Real) {
            Enter-Real
            [GcmScreen]::Send([GcmScreen+INPUT[]]@((New-MoveTo $sx $sy), (New-MouseInput 0x0800 0 0 ($notches * 120))))
        } else {
            # The wheel message carries a screen position, in the window's own scale.
            $l = Get-LParam ([int]($sx / $window.Scale)) ([int]($sy / $window.Scale))
            Send-Posted $window.Handle $WM_MOUSEWHEEL ([IntPtr](($notches * 120) -shl 16)) $l
        }
        "scrolled $notches at $x,$y"
    }
    "key" {
        Need 1 "key <name>"
        if ($Real) { Enter-Real }
        $vks = @($Values[0] -split '\+' | Where-Object { $_ } | ForEach-Object { Get-VirtualKey $_ })
        Send-Keys $vks
        "pressed $($Values[0]) $(if ($Real) { '(real)' } else { '(posted)' })"
    }
    "text" {
        Need 1 "text `"<characters>`""
        $text = $Values -join " "
        if ($Real) {
            Enter-Real
            $inputs = @()
            foreach ($c in $text.ToCharArray()) {
                $inputs += New-KeyInput ([uint16]$c) 0x0004          # UNICODE
                $inputs += New-KeyInput ([uint16]$c) 0x0006          # UNICODE | KEYUP
            }
            [GcmScreen]::Send([GcmScreen+INPUT[]]$inputs)
        } else {
            foreach ($c in $text.ToCharArray()) { Send-Posted $window.Handle $WM_CHAR ([IntPtr][int]$c) ([IntPtr]1) }
        }
        "typed $($text.Length) characters $(if ($Real) { '(real)' } else { '(posted)' })"
    }
}
