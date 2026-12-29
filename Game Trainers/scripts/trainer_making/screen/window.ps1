# Finds windows and changes their state, for an agent driving a game or a trainer.
#
#   .\scripts\trainer_making\screen\window.ps1 list [-ProcessName <name>] [-Title <part>]
#   .\scripts\trainer_making\screen\window.ps1 <command> -ProcessName <name> | -Title <part> | -Handle <hwnd>
#
#   list    visible windows: handle, process, title, client size and how it is scaled
#   info    the one window a command would act on (the largest match)
#   front   bring it to the front and give it the keyboard - this takes the focus from the user
#   behind  put it behind every other window, without taking the focus. Restores a minimized one, so
#           that it can be captured and take posted input while the user works on
#   wake    tell it, by posted messages, that it is the active window, without taking the focus. A
#           game that stops running frames when it loses focus runs again; one that checks the
#           real foreground window instead does not, and needs front.
#   sleep   tell it that it lost the focus, undoing wake
#   close   ask it to close, as its close button would, and wait up to -WaitMs for the process to
#           end. A trainer switches its cheats off and takes its hooks out on the way.
#
# A trainer's process name is its folder name, e.g. -ProcessName "Angry Birds Space Trainer".

param(
    [Parameter(Position = 0)] [ValidateSet("list", "info", "front", "behind", "wake", "sleep", "close")] [string]$Command = "list",
    [string]$ProcessName,
    [string]$Title,
    [string]$Handle,
    [int]$WaitMs = 10000
)

. (Join-Path $PSScriptRoot "screen_common.ps1")

$WM_ACTIVATE = 0x0006; $WM_SETFOCUS = 0x0007; $WM_KILLFOCUS = 0x0008; $WM_CLOSE = 0x0010; $WM_ACTIVATEAPP = 0x001C

if ($Command -eq "list") {
    $windows = @(Find-Windows $ProcessName $Title $Handle | Where-Object { $_.Title -or $ProcessName -or $Handle })
    if ($windows.Count -eq 0) { "no windows match"; exit 0 }
    $windows | Sort-Object Process | ForEach-Object { Format-Window $_ }
    exit 0
}

$window = Select-Window $ProcessName $Title $Handle
$h = $window.Handle
switch ($Command) {
    "info" { Format-Window $window }
    "front" {
        if (Set-WindowFront $window) { "in front: $(Format-Window (Get-WindowInfo $h))" }
        else { throw "Windows kept $(Format-Window $window) behind the window in front. Click it yourself, or ask the user to." }
    }
    "behind" {
        if ($window.Minimized) { [void][GcmScreen]::ShowWindow($h, 4) } # SW_SHOWNOACTIVATE
        [void][GcmScreen]::SetWindowPos($h, [IntPtr]1, 0, 0, 0, 0, 0x13) # HWND_BOTTOM; SWP_NOSIZE | NOMOVE | NOACTIVATE
        "behind the others: $(Format-Window (Get-WindowInfo $h))"
    }
    "wake" {
        [void][GcmScreen]::PostMessageW($h, $WM_ACTIVATEAPP, [IntPtr]1, [IntPtr]0)
        [void][GcmScreen]::PostMessageW($h, $WM_ACTIVATE, [IntPtr]1, [IntPtr]0)  # WA_ACTIVE
        [void][GcmScreen]::PostMessageW($h, $WM_SETFOCUS, [IntPtr]0, [IntPtr]0)
        "told it is active: $(Format-Window $window)"
    }
    "sleep" {
        [void][GcmScreen]::PostMessageW($h, $WM_ACTIVATE, [IntPtr]0, [IntPtr]0)  # WA_INACTIVE
        [void][GcmScreen]::PostMessageW($h, $WM_KILLFOCUS, [IntPtr]0, [IntPtr]0)
        [void][GcmScreen]::PostMessageW($h, $WM_ACTIVATEAPP, [IntPtr]0, [IntPtr]0)
        "told it lost the focus: $(Format-Window $window)"
    }
    "close" {
        $process = Get-Process -Id $window.Pid
        [void][GcmScreen]::PostMessageW($h, $WM_CLOSE, [IntPtr]0, [IntPtr]0)
        if ($process.WaitForExit($WaitMs)) { "closed: $($window.Process) (PID $($window.Pid))" }
        elseif (-not [GcmScreen]::IsWindow($h)) { "window closed; $($window.Process) (PID $($window.Pid)) is still running" }
        else { throw "$(Format-Window $window) is still open after $WaitMs ms - it may be asking something (a save prompt): capture it." }
    }
}
