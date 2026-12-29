# Shared by capture_window.ps1, window.ps1, input.ps1 and ..\start_trainer.ps1, which dot-source it: finding a window, and
# the DPI arithmetic that lets all three use one coordinate system - the window's own client
# coordinates, which are the pixels of a capture_window.ps1 image at -Scale 1.
#
# Why that needs arithmetic: these scripts make themselves per-monitor DPI aware, so they see the
# screen in physical pixels. A DPI-aware window (a trainer's) agrees. A DPI-unaware one (many games)
# lives in logical pixels that Windows stretches: at 150% its 1024 x 600 client is 1536 x 900 on
# screen, PrintWindow draws it at 1024 x 600, and messages posted to it are read at 1024 x 600.
# Scale is the ratio between the two, 1 for an aware window.

$ErrorActionPreference = "Stop"

if (-not ("GcmScreen" -as [type])) {
    Add-Type @"
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

public static class GcmScreen {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [StructLayout(LayoutKind.Sequential)] public struct MOUSEINPUT { public int dx, dy; public uint mouseData, dwFlags, time; public IntPtr dwExtraInfo; }
    [StructLayout(LayoutKind.Sequential)] public struct KEYBDINPUT { public ushort wVk, wScan; public uint dwFlags, time; public IntPtr dwExtraInfo; }
    [StructLayout(LayoutKind.Explicit)] public struct INPUTUNION { [FieldOffset(0)] public MOUSEINPUT mi; [FieldOffset(0)] public KEYBDINPUT ki; }
    [StructLayout(LayoutKind.Sequential)] public struct INPUT { public uint type; public INPUTUNION u; }
    public delegate bool EnumProc(IntPtr h, IntPtr l);

    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc f, IntPtr l);
    [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr h);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern int MapWindowPoints(IntPtr from, IntPtr to, ref POINT p, uint n);
    [DllImport("user32.dll")] public static extern IntPtr ChildWindowFromPointEx(IntPtr h, POINT p, uint flags);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern IntPtr MonitorFromWindow(IntPtr h, uint flags);
    [DllImport("shcore.dll")] public static extern int GetDpiForMonitor(IntPtr monitor, int kind, out uint x, out uint y);
    [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr context);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool BringWindowToTop(IntPtr h);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int command);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int w, int height, uint flags);
    [DllImport("user32.dll")] public static extern bool AttachThreadInput(uint from, uint to, bool attach);
    [DllImport("kernel32.dll")] public static extern uint GetCurrentThreadId();
    [DllImport("user32.dll")] public static extern uint MapVirtualKeyW(uint code, uint kind);
    [DllImport("user32.dll")] public static extern bool GetCursorPos(out POINT p);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern int GetSystemMetrics(int index);
    [DllImport("user32.dll", SetLastError = true)] public static extern uint SendInput(uint count, INPUT[] inputs, int size);
    [DllImport("kernel32.dll")] static extern IntPtr OpenThread(uint access, bool inherit, uint id);
    [DllImport("kernel32.dll")] static extern uint SuspendThread(IntPtr thread);
    [DllImport("kernel32.dll")] static extern uint ResumeThread(IntPtr thread);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);

    // Posts several messages so that they arrive together: the window's thread is paused while they
    // are queued, so it cannot run a frame between two of them. A click posted one message at a time
    // can lose its point that way - see input.ps1. False when a message could not be posted.
    public static bool PostTogether(IntPtr[] windows, uint[] messages, IntPtr[] wParams, IntPtr[] lParams) {
        uint unused;
        IntPtr thread = OpenThread(0x0002 /* SUSPEND_RESUME */, false, GetWindowThreadProcessId(windows[0], out unused));
        bool paused = thread != IntPtr.Zero && SuspendThread(thread) != 0xFFFFFFFF;
        bool posted = true;
        try {
            for (int i = 0; i < messages.Length && posted; i++)
                posted = PostMessageW(windows[i], messages[i], wParams[i], lParams[i]);
        } finally {
            if (paused) ResumeThread(thread);
            if (thread != IntPtr.Zero) CloseHandle(thread);
        }
        return posted;
    }

    public static List<IntPtr> TopLevelWindows() {
        List<IntPtr> found = new List<IntPtr>();
        EnumWindows(delegate (IntPtr h, IntPtr l) { if (IsWindowVisible(h)) found.Add(h); return true; }, IntPtr.Zero);
        return found;
    }

    public static string Text(IntPtr h) { StringBuilder s = new StringBuilder(512); GetWindowTextW(h, s, s.Capacity); return s.ToString(); }
    public static string ClassName(IntPtr h) { StringBuilder s = new StringBuilder(256); GetClassNameW(h, s, s.Capacity); return s.ToString(); }

    // Built here: PowerShell sets a field of a nested struct on a copy, so it cannot fill INPUT itself.
    public static INPUT Mouse(uint flags, int dx, int dy, int data) {
        INPUT i = new INPUT(); i.type = 0;
        i.u.mi.dx = dx; i.u.mi.dy = dy; i.u.mi.mouseData = unchecked((uint)data); i.u.mi.dwFlags = flags;
        return i;
    }

    public static INPUT Key(ushort vk, ushort scan, uint flags) {
        INPUT i = new INPUT(); i.type = 1;
        i.u.ki.wVk = vk; i.u.ki.wScan = scan; i.u.ki.dwFlags = flags;
        return i;
    }

    public static void Send(INPUT[] inputs) {
        if (SendInput((uint)inputs.Length, inputs, Marshal.SizeOf(typeof(INPUT))) != inputs.Length)
            throw new Exception("SendInput was blocked (error " + Marshal.GetLastWin32Error() + "): the target runs elevated, or the desktop is locked");
    }
}
"@
}

# Per-monitor aware (v2), or system aware where that is refused; either way physical pixels.
if (-not [GcmScreen]::SetProcessDpiAwarenessContext([IntPtr]-4)) { [void][GcmScreen]::SetProcessDPIAware() }

$ConsoleClasses = @("ConsoleWindowClass", "PseudoConsoleWindow")

# One visible top-level window as an object: who owns it, its client size on screen (physical) and
# in its own coordinates (Width, Height), and Scale between the two.
function Get-WindowInfo([IntPtr]$Handle) {
    $windowPid = [uint32]0
    [void][GcmScreen]::GetWindowThreadProcessId($Handle, [ref]$windowPid)
    $process = Get-Process -Id $windowPid -ErrorAction SilentlyContinue
    $rect = New-Object GcmScreen+RECT
    [void][GcmScreen]::GetClientRect($Handle, [ref]$rect)
    $windowDpi = [GcmScreen]::GetDpiForWindow($Handle)
    if ($windowDpi -eq 0) { $windowDpi = 96 }
    $monitorDpi = [uint32]0
    $unused = [uint32]0
    $monitor = [GcmScreen]::MonitorFromWindow($Handle, 2) # MONITOR_DEFAULTTONEAREST
    if ([GcmScreen]::GetDpiForMonitor($monitor, 0, [ref]$monitorDpi, [ref]$unused) -ne 0) { $monitorDpi = $windowDpi }
    $scale = [double]$monitorDpi / $windowDpi
    [pscustomobject]@{
        Handle         = $Handle
        Pid            = $windowPid
        Process        = if ($process) { $process.ProcessName } else { "?" }
        Class          = [GcmScreen]::ClassName($Handle)
        Title          = [GcmScreen]::Text($Handle)
        PhysicalWidth  = $rect.R - $rect.L
        PhysicalHeight = $rect.B - $rect.T
        Width          = [int][math]::Round(($rect.R - $rect.L) / $scale)
        Height         = [int][math]::Round(($rect.B - $rect.T) / $scale)
        Scale          = $scale
        Minimized      = [GcmScreen]::IsIconic($Handle)
        Foreground     = [GcmScreen]::GetForegroundWindow() -eq $Handle
    }
}

# Visible top-level windows with a client area, console windows left out, filtered by any of
# -ProcessName (without .exe; a trainer's is its folder name), -Title (a substring) or -Handle.
function Find-Windows([string]$ProcessName, [string]$Title, [string]$Handle) {
    $all = foreach ($h in [GcmScreen]::TopLevelWindows()) { Get-WindowInfo $h }
    $all = @($all | Where-Object { $ConsoleClasses -notcontains $_.Class -and ($_.PhysicalWidth -gt 0 -or $_.Minimized) })
    if ($Handle) {
        $value = if ($Handle -match '^0x') { [Convert]::ToInt64($Handle.Substring(2), 16) } else { [int64]$Handle }
        $all = @($all | Where-Object { $_.Handle.ToInt64() -eq $value })
    }
    if ($ProcessName) {
        $name = $ProcessName -replace '\.exe$', ''
        $all = @($all | Where-Object { $_.Process -eq $name })
    }
    if ($Title) { $all = @($all | Where-Object { $_.Title -like "*$Title*" }) }
    return $all
}

# The window a command acts on: the largest match. Throws, naming what is open, when none matches.
function Select-Window([string]$ProcessName, [string]$Title, [string]$Handle) {
    if (-not ($ProcessName -or $Title -or $Handle)) { throw "Name the window: -ProcessName, -Title or -Handle." }
    $found = @(Find-Windows $ProcessName $Title $Handle)
    if ($found.Count -eq 0) {
        $open = (Find-Windows | Where-Object { $_.Title } | ForEach-Object { "  $($_.Process): $($_.Title)" }) -join "`n"
        throw "No window matches. Windows open:`n$open"
    }
    return $found | Sort-Object { $_.PhysicalWidth * $_.PhysicalHeight } -Descending | Select-Object -First 1
}

# Brings a window to the front, past the foreground lock Windows puts on background processes.
function Set-WindowFront($Window) {
    if ($Window.Minimized) { [void][GcmScreen]::ShowWindow($Window.Handle, 9) } # SW_RESTORE
    $foreground = [GcmScreen]::GetForegroundWindow()
    $unused = [uint32]0
    $theirs = [GcmScreen]::GetWindowThreadProcessId($foreground, [ref]$unused)
    $ours = [GcmScreen]::GetCurrentThreadId()
    $attached = $theirs -ne 0 -and $theirs -ne $ours -and [GcmScreen]::AttachThreadInput($ours, $theirs, $true)
    [void][GcmScreen]::BringWindowToTop($Window.Handle)
    [void][GcmScreen]::SetForegroundWindow($Window.Handle)
    if ($attached) { [void][GcmScreen]::AttachThreadInput($ours, $theirs, $false) }
    Start-Sleep -Milliseconds 150
    return [GcmScreen]::GetForegroundWindow() -eq $Window.Handle
}

# A point in the window's own client coordinates, on the physical screen.
function ConvertTo-ScreenPoint($Window, [int]$X, [int]$Y) {
    $origin = New-Object GcmScreen+POINT
    [void][GcmScreen]::ClientToScreen($Window.Handle, [ref]$origin)
    return @([int][math]::Round($origin.X + $X * $Window.Scale), [int][math]::Round($origin.Y + $Y * $Window.Scale))
}

function Format-Window($Window) {
    $size = "$($Window.Width)x$($Window.Height)"
    if ($Window.Scale -ne 1) { $size += " (shown at $($Window.PhysicalWidth)x$($Window.PhysicalHeight), scale $($Window.Scale))" }
    $state = @()
    if ($Window.Foreground) { $state += "in front" }
    if ($Window.Minimized) { $state += "minimized" }
    return "0x{0:X}  {1} (PID {2})  `"{3}`"  client {4}{5}" -f $Window.Handle.ToInt64(), $Window.Process, $Window.Pid, $Window.Title, $size, $(if ($state) { "  [" + ($state -join ", ") + "]" } else { "" })
}
