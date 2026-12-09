# Starts Cheat Engine with the CheatEngine.Mcp plugin, for native (RUNTIME none) trainer discovery -
# see docs/native_trainer_discovery.md. .\scripts\setup_tools.ps1 -Only native prepares it: .NET 10 and
# the plugin in tools/native/ (gitignored), and the plugin hook in Cheat Engine's autorun folder.
#
#   .\scripts\trainer_making\native\ce_start.ps1
#
# The Cheat Engine is the one setup chose (tools/native/cheat_engine.json). Everything here is set for
# this launch only, so starting Cheat Engine any other way is unchanged: the hook finds no
# GCM_CE_MCP_PLUGIN and does nothing.

$ErrorActionPreference = "Stop"

$nativeDir = Join-Path (Resolve-Path (Join-Path $PSScriptRoot "..\..\..")) "tools\native"   # the repo root's tools/
$dotnetDir = Join-Path $nativeDir "dotnet"
$mcpDir = Join-Path $nativeDir "CheatEngine.Mcp"
$plugin = Join-Path $mcpDir "CheatEngine.Mcp.dll"
$choiceFile = Join-Path $nativeDir "cheat_engine.json"

$setup = "Run .\scripts\setup_tools.ps1 -Only native first."
if (-not (Test-Path -LiteralPath $choiceFile)) { throw "No Cheat Engine has been set up. $setup" }
$ceDir = (Get-Content -LiteralPath $choiceFile -Raw | ConvertFrom-Json).Dir
$ceExe = Join-Path $ceDir "cheatengine-x86_64.exe"
if (-not (Test-Path -LiteralPath $ceExe)) { throw "Cheat Engine is no longer in $ceDir. $setup" }
# A GCM update of Cheat Engine replaces its folder, hook included.
if (-not (Test-Path -LiteralPath (Join-Path $ceDir "autorun\gcm_mcp.lua"))) { throw "Cheat Engine in $ceDir has no plugin hook in its autorun folder. $setup" }
if (-not (Test-Path -LiteralPath $plugin)) { throw "CheatEngine.Mcp is not in $mcpDir. $setup" }
if (-not (Test-Path -LiteralPath (Join-Path $dotnetDir "dotnet.exe"))) { throw ".NET is not in $dotnetDir. $setup" }

# Cheat Engine hosts .NET itself, as its own ce.runtimeconfig.json asks: .NET 9 in 7.7. The plugin needs
# .NET 10, so this launch points Cheat Engine at the private .NET 10 (DOTNET_ROOT) and lets the request
# roll forward to it (DOTNET_ROLL_FORWARD) - no file of Cheat Engine's is edited. The variables reach
# Cheat Engine because it runs asInvoker; launched elevated, it would lose them.
$env:DOTNET_ROOT = $dotnetDir
$env:DOTNET_ROLL_FORWARD = "Major"
$env:MCP_DATA_DIRECTORY = Join-Path $mcpDir "data"
$env:GCM_CE_MCP_PLUGIN = $plugin
# Not Start-Process, which reads brackets in a path ("[Dark Byte] Cheat Engine", GCM's folder) as a wildcard.
$start = [Diagnostics.ProcessStartInfo]::new($ceExe)
$start.WorkingDirectory = $ceDir
$start.UseShellExecute = $false   # inherits this process's environment, the variables above included
[void][Diagnostics.Process]::Start($start)
