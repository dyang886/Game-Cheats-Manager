# Starts a built trainer the way an agent can test it: not elevated, so input.ps1 can click it, and
# with its console output going to a log the agent reads.
#
#   .\scripts\trainer_making\start_trainer.ps1 "<Game> Trainer" [-Log <file>] [-WaitMs 15000]
#   .\scripts\trainer_making\start_trainer.ps1 "build\demo\Debug\UI Demo.exe"
#
# A trainer asks for administrator rights in its manifest, and Windows drops input that a program
# without them sends to an elevated window. The __COMPAT_LAYER=RunAsInvoker this script sets makes
# Windows start it with the agent's own rights instead, which is enough for a game the user started
# normally. A game that runs as administrator needs the trainer elevated too, and then only the user
# can click it.
#
# A Debug build is a console program: what it writes - the reason behind each refusal, the payload's
# log lines - lands in the log, build\test_logs\<Game> Trainer.log by default, line by line as it is
# written. A Release build writes none; test with Debug (.\build_trainers.ps1 -Trainer "<Game> Trainer").
#
# Stop it with  .\scripts\trainer_making\screen\window.ps1 close -ProcessName "<Game> Trainer"

param(
    [Parameter(Position = 0, Mandatory)] [string]$Trainer,
    [string]$Log,
    [int]$WaitMs = 15000
)

. (Join-Path $PSScriptRoot "screen\screen_common.ps1")

$root = Resolve-Path (Join-Path $PSScriptRoot "..\..")
if ($Trainer -match '\.exe$') {
    $exe = if ([IO.Path]::IsPathRooted($Trainer)) { $Trainer } else { Join-Path $root $Trainer }
} else {
    $name = Split-Path $Trainer.TrimEnd('\', '/') -Leaf
    $exe = Join-Path $root "build\bin\$name\$name.exe"
}
if (-not (Test-Path -LiteralPath $exe)) { throw "Not built: $exe. Build it first: .\build_trainers.ps1 -Trainer `"$Trainer`"" }
$exe = (Resolve-Path -LiteralPath $exe).Path
$name = [IO.Path]::GetFileNameWithoutExtension($exe)

$running = @(Get-Process -Name $name -ErrorAction SilentlyContinue)
if ($running) {
    throw "$name is already running (PID $($running.Id -join ', ')). One trainer at a time: close it first (screen\window.ps1 close -ProcessName `"$name`"), or ask the user to, if they started it."
}

# The PE header's subsystem: 3 is a console program (a Debug build), 2 a windowed one (Release).
$bytes = [IO.File]::ReadAllBytes($exe)
$pe = [BitConverter]::ToInt32($bytes, 0x3C)
$subsystem = [BitConverter]::ToUInt16($bytes, $pe + 24 + 68)
if ($subsystem -ne 3) {
    Write-Warning "$name.exe is a Release build: it writes nothing to the log. Build Debug to see the reasons behind refusals."
}

if (-not $Log) { $Log = Join-Path $root "build\test_logs\$name.log" }
New-Item -ItemType Directory -Force -Path (Split-Path $Log) | Out-Null
$Log = [IO.Path]::GetFullPath($Log)

# cmd does the redirection, and runs hidden, so a Debug build's console does not appear; the
# trainer's own window still does.
$env:__COMPAT_LAYER = "RunAsInvoker"
$shell = Start-Process -FilePath "cmd.exe" -ArgumentList "/c `"`"$exe`" > `"$Log`" 2>&1`"" `
    -WorkingDirectory (Split-Path $exe) -WindowStyle Hidden -PassThru
Remove-Item Env:__COMPAT_LAYER

$deadline = [DateTime]::Now.AddMilliseconds($WaitMs)
$window = $null
while ([DateTime]::Now -lt $deadline) {
    $window = @(Find-Windows -ProcessName $name) | Select-Object -First 1
    if ($window) { break }
    if ($shell.HasExited) { break }
    Start-Sleep -Milliseconds 200
}

if (-not $window) {
    $tail = if (Test-Path -LiteralPath $Log) { (Get-Content -LiteralPath $Log -Tail 20) -join "`n" } else { "" }
    throw "$name showed no window within $WaitMs ms$(if ($shell.HasExited) { ' and has exited' }). Log ($Log):`n$tail"
}

"started $(Format-Window $window), not elevated"
"log: $Log"
"stop: .\scripts\trainer_making\screen\window.ps1 close -ProcessName `"$name`""
