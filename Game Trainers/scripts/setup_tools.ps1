# Sets up tools/ (gitignored): the decompilers and dumpers a game is researched with, and the native
# (RUNTIME none) toolchain. Every tool is pinned below to a version and a hash and fetched from its own
# project, so a re-run gets the same files; moving a tool to a newer version means changing its pin
# and hash together. Which runtime needs which tool: docs/create_trainer.md, Step 2. The native
# toolchain: docs/native_trainer_discovery.md.
#
#   .\scripts\setup_tools.ps1                              everything
#   .\scripts\setup_tools.ps1 -Only ilspy,native           some of it
#   .\scripts\setup_tools.ps1 -CheatEngineDir <folder>     use the Cheat Engine 7.7 installed there (remembered;
#                                                          delete tools\native\cheat_engine.json to forget it)
#   .\scripts\setup_tools.ps1 -Force                       fetch again what is already in place
#
# Runs under Windows PowerShell 5.1 and PowerShell 7. Dumper-7 is built from source, with git and the
# Visual Studio 2022 the trainer build needs anyway. Cheat Engine is not downloaded - it is the user's
# own (Game Cheats Manager's, or an install), and the script says what to do when there is none.

[CmdletBinding()]
param(
    [ValidateSet("ilspy", "il2cppdumper", "cpp2il", "dumper7", "ffdec", "gdre", "native")]
    [string[]]$Only = @("ilspy", "il2cppdumper", "cpp2il", "dumper7", "ffdec", "gdre", "native"),
    [string]$CheatEngineDir,
    [switch]$Force
)

$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"   # Windows PowerShell's progress bar slows Invoke-WebRequest to a crawl
[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
Add-Type -AssemblyName System.IO.Compression.FileSystem

# --- Pins ----------------------------------------------------------------------------------------

# ilspycmd's self-contained win-x64 build (no .NET needed), published to NuGet by the ILSpy team:
# https://github.com/icsharpcode/ILSpy. The hash is NuGet's own packageHash for this package.
$ILSpy = @{
    Version = "11.2.0.10050"
    Url     = "https://api.nuget.org/v3-flatcontainer/ilspycmd.win-x64/11.2.0.10050/ilspycmd.win-x64.11.2.0.10050.nupkg"
    Sha512  = "4084da6b97ffcdb19dfaa5f42d12c051a1213d30a1c069c2b50b39de0ea3e4e8dac4f1a64663478f866ceeeb34d994d26d7e811aea7bde8b2bd135704bec7e0e"
}

# https://github.com/Perfare/Il2CppDumper - the .NET Framework build (x64 and x86 exes).
$Il2CppDumper = @{
    Version = "6.7.46"
    Url     = "https://github.com/Perfare/Il2CppDumper/releases/download/v6.7.46/Il2CppDumper-win-v6.7.46.zip"
    Sha256  = "f5fc60dfc5c034c1ff3fc651514416ebd47658a63493207734537fd25fa2dea2"
}

# https://github.com/SamboyCoding/Cpp2IL - the self-contained Windows exe. The hash is GitHub's digest for the asset.
$Cpp2IL = @{
    Version = "2022.1.0-pre-release.21"
    Url     = "https://github.com/SamboyCoding/Cpp2IL/releases/download/2022.1.0-pre-release.21/Cpp2IL-2022.1.0-pre-release.21-Windows.exe"
    Sha256  = "663fb432433b4371fd1ee0ebc321a8fff2a9aac5ac4230c843f9e03ddee4e04c"
}

# https://github.com/jindrapetrik/jpexs-decompiler - JPEXS FFDec, the Flash (SWF) decompiler, for a game
# that runs a SWF inside its page through Ruffle. The portable zip; it runs on the user's own Java (8 or
# later). The hash is GitHub's digest for the asset.
$FFDec = @{
    Version = "26.6.0"
    Url     = "https://github.com/jindrapetrik/jpexs-decompiler/releases/download/version26.6.0/ffdec_26.6.0.zip"
    Sha256  = "91ca988d223ba111e0c73b70b2c4929e1d042083cae9c5be13bf605c5f5c2615"
}

# https://github.com/GDRETools/gdsdecomp - GDRE Tools, the Godot decompiler: a pack's GDScript, scenes and
# resources. The hash is GitHub's digest for the asset.
$Gdre = @{
    Version = "2.7.4"
    Url     = "https://github.com/GDRETools/gdsdecomp/releases/download/v2.7.4/GDRE_tools-v2.7.4-windows.zip"
    Sha256  = "af24c563eee501effb194d83595de64696c32547b2246034dbfb891a24bfa0ad"
}

# https://github.com/Encryqed/Dumper-7 - no releases, so a commit on main, which git verifies by its hash.
$Dumper7 = @{
    Repo   = "https://github.com/Encryqed/Dumper-7.git"
    Commit = "f5292d3d44c939fccbac04ae2de0acfed6c01d68"   # 2026-12-06
}

# https://github.com/CheatEngineNet/CheatEngine.Mcp - the Cheat Engine plugin and its MCP gateway.
# The hash is the release's SHA256SUMS.txt entry, which is also GitHub's digest for the asset.
$CheatEngineMcp = @{
    Version = "2.0.0-beta.4"
    Url     = "https://github.com/CheatEngineNet/CheatEngine.Mcp/releases/download/v2.0.0-beta.4/CheatEngine.Mcp-2.0.0-beta.4-win-x64.zip"
    Sha256  = "c741492305edc4f12d055d2068adb39e155a0544628abf4bc210b14555f3155c"
}

# The plugin runs on .NET 10 with all three frameworks: the newest 10.0 patch, installed privately into
# tools/native/dotnet by Microsoft's dotnet-install.ps1, whose Microsoft signature is checked first.
$DotNetChannel = "10.0"

# The Cheat Engine that CheatEngine.Mcp targets. The user gets it through Game Cheats Manager or from
# https://www.cheatengine.org/downloads.php; this script only finds it.
$CheatEngineVersion = "7.7"

# --- Helpers -------------------------------------------------------------------------------------

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$toolsDir = Join-Path $repoRoot "tools"
$stampName = ".setup-version"   # marks a folder this script filled; a folder without it is never emptied

function Get-RepoPath([string]$Path) {
    if ($Path.StartsWith($repoRoot, [StringComparison]::OrdinalIgnoreCase)) { return $Path.Substring($repoRoot.Length).TrimStart('\') }
    return $Path
}

# A failure the user has to act on. Its message says exactly what to do.
function New-UserStep([string]$Message) {
    $exception = [InvalidOperationException]::new($Message)
    $exception.Data["UserStep"] = $true
    return $exception
}

function Save-Download([string]$Url, [string]$Path, [string]$Algorithm, [string]$Hash) {
    Write-Host "  downloading $Url"
    $partial = "$Path.$PID.part"
    try {
        Invoke-WebRequest -Uri $Url -OutFile $partial -UseBasicParsing
        $actual = (Get-FileHash -LiteralPath $partial -Algorithm $Algorithm).Hash
        if ($actual -ne $Hash) { throw "the $Algorithm of $Url is $actual, not the pinned $Hash - it is not the file this script was written for." }
        Move-Item -LiteralPath $partial -Destination $Path -Force
    } finally {
        if (Test-Path -LiteralPath $partial) { Remove-Item -LiteralPath $partial -Force }
    }
}

# Native tools write progress to stderr, which Windows PowerShell can turn into a terminating error.
function Invoke-Native([string]$What, [scriptblock]$Command) {
    $saved = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try { & $Command | Out-Host } finally { $ErrorActionPreference = $saved }
    if ($LASTEXITCODE -ne 0) { throw "$What failed (exit code $LASTEXITCODE)." }
}

function Get-Stamp([string]$Dir) {
    $stamp = Join-Path $Dir $stampName
    if (Test-Path -LiteralPath $stamp) { return (Get-Content -LiteralPath $stamp -Raw).Trim() }
    return $null
}

function Test-Current([string]$Dir, [string]$Version) {
    return (-not $Force) -and ((Get-Stamp $Dir) -eq $Version)
}

function Set-Stamp([string]$Dir, [string]$Version) {
    Set-Content -LiteralPath (Join-Path $Dir $stampName) -Value $Version -Encoding ascii
}

# Empties a tool's folder for a fresh install, keeping the names in -Keep. Only a folder this script
# filled is emptied: anything else there was put in place by hand, and moving it is the user's call.
function Reset-ToolDir([string]$Dir, [string[]]$Keep = @()) {
    if (Test-Path -LiteralPath $Dir) {
        if ($null -eq (Get-Stamp $Dir)) {
            throw (New-UserStep ("$(Get-RepoPath $Dir) was not set up by this script, so it is left alone. " +
                "Move it out of tools\ or delete it, then run .\scripts\setup_tools.ps1 again."))
        }
        Get-ChildItem -LiteralPath $Dir -Force | Where-Object { $Keep -notcontains $_.Name } | Remove-Item -Recurse -Force
    } else {
        New-Item -ItemType Directory -Path $Dir | Out-Null
    }
}

function Write-TextFile([string]$Path, [string]$Text) {
    [IO.File]::WriteAllText($Path, $Text, [Text.UTF8Encoding]::new($false))
}

function Set-JsonValue($Object, [string[]]$Path, $Value) {
    $node = $Object
    for ($i = 0; $i -lt $Path.Count - 1; $i++) {
        if (-not $node.PSObject.Properties[$Path[$i]]) { $node | Add-Member -NotePropertyName $Path[$i] -NotePropertyValue ([pscustomobject]@{}) }
        $node = $node.($Path[$i])
    }
    $leaf = $Path[-1]
    if ($node.PSObject.Properties[$leaf]) { $node.$leaf = $Value } else { $node | Add-Member -NotePropertyName $leaf -NotePropertyValue $Value }
}

# --- Decompilers and dumpers ---------------------------------------------------------------------

function Install-ILSpy {
    $dir = Join-Path $toolsDir "ILSpy"
    $exe = Join-Path $dir "ilspycmd.exe"
    if ((Test-Current $dir $ILSpy.Version) -and (Test-Path -LiteralPath $exe)) { Write-Host "  already set up"; return Get-RepoPath $exe }

    Reset-ToolDir $dir
    $package = Join-Path $dir "ilspycmd.nupkg"
    Save-Download $ILSpy.Url $package SHA512 $ILSpy.Sha512
    $zip = [IO.Compression.ZipFile]::OpenRead($package)
    try {
        $entry = $zip.GetEntry("tools/any/win-x64/ilspycmd.exe")
        if ($null -eq $entry) { throw "the package has no tools/any/win-x64/ilspycmd.exe" }
        [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $exe, $true)
    } finally {
        $zip.Dispose()
    }
    Remove-Item -LiteralPath $package
    Set-Stamp $dir $ILSpy.Version
    return Get-RepoPath $exe
}

function Install-Il2CppDumper {
    $dir = Join-Path $toolsDir "Il2CppDumper"
    $exe = Join-Path $dir "Il2CppDumper.exe"
    if ((Test-Current $dir $Il2CppDumper.Version) -and (Test-Path -LiteralPath $exe)) { Write-Host "  already set up"; return Get-RepoPath $exe }

    Reset-ToolDir $dir
    $zip = Join-Path $dir "Il2CppDumper.zip"
    Save-Download $Il2CppDumper.Url $zip SHA256 $Il2CppDumper.Sha256
    [IO.Compression.ZipFile]::ExtractToDirectory($zip, $dir)
    Remove-Item -LiteralPath $zip
    Set-Stamp $dir $Il2CppDumper.Version
    return Get-RepoPath $exe
}

function Install-FFDec {
    $dir = Join-Path $toolsDir "FFDec"
    $jar = Join-Path $dir "ffdec.jar"
    if ((Test-Current $dir $FFDec.Version) -and (Test-Path -LiteralPath $jar)) { Write-Host "  already set up" }
    else {
        Reset-ToolDir $dir
        $zip = Join-Path $dir "ffdec.zip"
        Save-Download $FFDec.Url $zip SHA256 $FFDec.Sha256
        [IO.Compression.ZipFile]::ExtractToDirectory($zip, $dir)
        Remove-Item -LiteralPath $zip
        if (-not (Test-Path -LiteralPath $jar)) { throw "the zip has no ffdec.jar" }
        Set-Stamp $dir $FFDec.Version
    }
    if (-not (Get-Command java -ErrorAction SilentlyContinue)) {
        throw (New-UserStep ("FFDec is in $(Get-RepoPath $dir), but it runs on Java, which is not on PATH. " +
            "Install a Java runtime (8 or later), then run .\scripts\setup_tools.ps1 -Only ffdec again."))
    }
    return "$(Get-RepoPath $jar) - run it with java -jar"
}

function Install-Gdre {
    $dir = Join-Path $toolsDir "GDRE"
    $exe = Join-Path $dir "gdre_tools.exe"
    if ((Test-Current $dir $Gdre.Version) -and (Test-Path -LiteralPath $exe)) { Write-Host "  already set up"; return Get-RepoPath $exe }

    Reset-ToolDir $dir
    $zip = Join-Path $dir "gdre.zip"
    Save-Download $Gdre.Url $zip SHA256 $Gdre.Sha256
    [IO.Compression.ZipFile]::ExtractToDirectory($zip, $dir)
    Remove-Item -LiteralPath $zip
    if (-not (Test-Path -LiteralPath $exe)) { throw "the zip has no gdre_tools.exe" }
    Set-Stamp $dir $Gdre.Version
    return Get-RepoPath $exe
}

function Install-Cpp2IL {
    $dir = Join-Path $toolsDir "Cpp2IL"
    $exe = Join-Path $dir "Cpp2IL.exe"
    if ((Test-Current $dir $Cpp2IL.Version) -and (Test-Path -LiteralPath $exe)) { Write-Host "  already set up"; return Get-RepoPath $exe }

    Reset-ToolDir $dir
    Save-Download $Cpp2IL.Url $exe SHA256 $Cpp2IL.Sha256
    Set-Stamp $dir $Cpp2IL.Version
    return Get-RepoPath $exe
}

# Upstream builds Dumper-7 from its Visual Studio project, written for Visual Studio 2026 (toolset v145)
# and C++23; its CMake files still say C++20 and no longer compile it. The project builds unchanged with
# Visual Studio 2022's toolset (v143), whose compiler has the C++23 it uses as /std:c++23preview - so
# that is what is used, from the Visual Studio 2022 the trainer build needs anyway.
function Find-MSBuild2022 {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path -LiteralPath $vswhere) {
        $found = & $vswhere -version "[17.0,18.0)" -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find "MSBuild\**\Bin\MSBuild.exe" | Select-Object -First 1
        if ($found) { return $found }
    }
    throw (New-UserStep ("Dumper-7 is built with Visual Studio 2022's C++ tools, and none were found. Install Visual Studio 2022 with the " +
        "'Desktop development with C++' workload (the trainer build needs it too), then run .\scripts\setup_tools.ps1 -Only dumper7."))
}

function Install-Dumper7 {
    $dir = Join-Path $toolsDir "Dumper-7"
    $dll = Join-Path $dir "x64\Release\Dumper-7.dll"
    if (-not (Get-Command git -ErrorAction SilentlyContinue)) {
        throw (New-UserStep "Dumper-7 is fetched with git, which is not on PATH. Install Git for Windows, then run .\scripts\setup_tools.ps1 -Only dumper7.")
    }
    $msbuild = Find-MSBuild2022

    $fetched = $false
    if (-not (Test-Current $dir $Dumper7.Commit)) {
        if ((Get-Stamp $dir) -and (Test-Path -LiteralPath (Join-Path $dir ".git"))) {
            $changes = git -C $dir status --porcelain --untracked-files=no
            if ($changes) {
                throw (New-UserStep ("$(Get-RepoPath $dir) has local changes to Dumper-7's own files, which a fresh checkout would lose:`n" +
                    (($changes | ForEach-Object { "    $_" }) -join "`n") + "`n" +
                    "Keep them elsewhere (git -C `"$dir`" diff > dumper7.patch) or drop them (git -C `"$dir`" checkout -- .), " +
                    "then run .\scripts\setup_tools.ps1 -Only dumper7."))
            }
        }
        Reset-ToolDir $dir
        Set-Stamp $dir "fetching"   # the folder is the script's from here on, even if the fetch fails
        Write-Host "  fetching $($Dumper7.Repo) at $($Dumper7.Commit)"
        Invoke-Native "git init" { git init -q $dir }
        Invoke-Native "git remote add" { git -C $dir remote add origin $Dumper7.Repo }
        Invoke-Native "git fetch" { git -C $dir fetch -q --depth 1 origin $Dumper7.Commit }
        Invoke-Native "git checkout" { git -C $dir -c advice.detachedHead=false checkout -q --detach FETCH_HEAD }
        $head = "$(git -C $dir rev-parse HEAD)".Trim()
        if ($head -ne $Dumper7.Commit) { throw "checked out $head, not the pinned $($Dumper7.Commit)" }
        Set-Stamp $dir $Dumper7.Commit
        $fetched = $true
    }

    if ($fetched -or -not (Test-Path -LiteralPath $dll)) {
        # Only the Dumper-7 target: the solution also lists an SDKTest project that is not in the repository.
        Write-Host "  building Dumper-7 (Release, x64, Visual Studio 2022 toolset)"
        $solution = Join-Path $dir "Dumper-7.sln"
        Invoke-Native "building Dumper-7" {
            & $msbuild $solution -t:Dumper-7 -nologo -verbosity:minimal -maxCpuCount -p:Configuration=Release -p:Platform=x64 -p:PlatformToolset=v143
        }
        if (-not (Test-Path -LiteralPath $dll)) { throw "the build finished, but $(Get-RepoPath $dll) is not there" }
    } else {
        Write-Host "  already set up"
    }
    return Get-RepoPath $dll
}

# --- Native: .NET 10, CheatEngine.Mcp, and the user's own Cheat Engine ----------------------------

$nativeDir = Join-Path $toolsDir "native"
# The Cheat Engine set up last, which scripts/trainer_making/native/ce_start.ps1 starts, and whether
# the user chose it.
$cheatEngineFile = Join-Path $nativeDir "cheat_engine.json"

# Goes into Cheat Engine's autorun folder. It loads the plugin only for a Cheat Engine that
# scripts/trainer_making/native/ce_start.ps1 started, which names the plugin in GCM_CE_MCP_PLUGIN;
# every other launch finds no variable, and the script does nothing.
$autorunLua = @'
-- Written by Game Trainers' scripts/setup_tools.ps1. Loads the CheatEngine.Mcp plugin only when
-- GCM_CE_MCP_PLUGIN names it, which Game Trainers' scripts/trainer_making/native/ce_start.ps1 sets
-- for the Cheat Engine it starts; any other launch of Cheat Engine skips it. Deleting this file
-- removes the hook.
local dll = os.getenv('GCM_CE_MCP_PLUGIN')
if dll ~= nil and dll ~= '' then
  if loadPlugin(dll) == nil then
    print('CheatEngine.Mcp: loadPlugin failed for ' .. dll)
  end
end
'@ -replace "`r?`n", "`r`n"

function Install-DotNet {
    $dir = Join-Path $nativeDir "dotnet"
    $frameworks = "Microsoft.NETCore.App", "Microsoft.AspNetCore.App", "Microsoft.WindowsDesktop.App"
    $missing = @($frameworks | Where-Object { -not (Test-Path (Join-Path $dir "shared\$_\$DotNetChannel.*")) })
    if ($missing.Count -eq 0 -and -not $Force) { Write-Host "  .NET $DotNetChannel already set up"; return }

    if (Test-Path -LiteralPath $dir) {
        if ($null -eq (Get-Stamp $dir)) { Reset-ToolDir $dir }   # put there by hand: Reset-ToolDir says so and stops
    } else {
        New-Item -ItemType Directory -Path $dir | Out-Null
    }
    Set-Stamp $dir $DotNetChannel

    $installer = Join-Path $dir "dotnet-install.ps1"
    Write-Host "  downloading https://dot.net/v1/dotnet-install.ps1"
    Invoke-WebRequest -Uri "https://dot.net/v1/dotnet-install.ps1" -OutFile $installer -UseBasicParsing
    $signature = Get-AuthenticodeSignature -LiteralPath $installer
    if ($signature.Status -ne "Valid" -or $signature.SignerCertificate.Subject -notlike "*O=Microsoft Corporation*") {
        Remove-Item -LiteralPath $installer
        throw "dotnet-install.ps1 does not carry a valid Microsoft signature ($($signature.Status))."
    }
    foreach ($runtime in "dotnet", "aspnetcore", "windowsdesktop") {
        Write-Host "  installing the newest .NET $DotNetChannel $runtime runtime"
        & $installer -Channel $DotNetChannel -Runtime $runtime -Architecture x64 -InstallDir $dir -NoPath | Out-Host
    }
    Remove-Item -LiteralPath $installer
}

function Install-CheatEngineMcp {
    $dir = Join-Path $nativeDir "CheatEngine.Mcp"
    $plugin = Join-Path $dir "CheatEngine.Mcp.dll"
    if ((Test-Current $dir $CheatEngineMcp.Version) -and (Test-Path -LiteralPath $plugin)) {
        Write-Host "  CheatEngine.Mcp already set up"
    } else {
        # data\ holds personal settings and logs, files\ and tables\ are the plugin's file roots: they survive an update.
        Reset-ToolDir $dir -Keep "data", "files", "tables"
        $zip = Join-Path $dir "CheatEngine.Mcp.zip"
        Save-Download $CheatEngineMcp.Url $zip SHA256 $CheatEngineMcp.Sha256
        [IO.Compression.ZipFile]::ExtractToDirectory($zip, $dir)
        Remove-Item -LiteralPath $zip
        Set-Stamp $dir $CheatEngineMcp.Version
    }

    # The plugin writes files, and loads or saves tables, only inside these roots. Only the two roots
    # are set, so other settings survive a re-run and a moved checkout is fixed up.
    $dataDir = Join-Path $dir "data"
    $filesDir = Join-Path $dir "files"
    $tablesDir = Join-Path $dir "tables"
    New-Item -ItemType Directory -Force -Path $dataDir, $filesDir, $tablesDir | Out-Null
    $settingsFile = Join-Path $dataDir "appsettings.json"
    $settings = if (Test-Path -LiteralPath $settingsFile) { Get-Content -LiteralPath $settingsFile -Raw | ConvertFrom-Json } else { [pscustomobject]@{} }
    Set-JsonValue $settings "Mcp", "Files", "AllowedRoots" @($filesDir)
    Set-JsonValue $settings "CheatEngineClient", "AllowedTableRoots" @($tablesDir)
    Write-TextFile $settingsFile ($settings | ConvertTo-Json -Depth 10)
}

# The Cheat Engine folder Game Cheats Manager is set to use: cePath in its settings. Only that value is
# read, because the settings can hold keys that differ only in case (an old "WeModPath" beside
# "weModPath"), which ConvertFrom-Json refuses; the value itself is decoded as the JSON string it is.
function Get-GcmCheatEnginePath {
    $file = Join-Path $env:APPDATA "GCM Settings\settings.json"
    if (-not (Test-Path -LiteralPath $file)) { return $null }
    $match = [regex]::Match((Get-Content -LiteralPath $file -Raw -Encoding UTF8), '"cePath"\s*:\s*("(?:[^"\\]|\\.)*")')
    if (-not $match.Success) { return $null }
    return $match.Groups[1].Value | ConvertFrom-Json
}

# Picks the Cheat Engine to use. A folder given as -CheatEngineDir is the user's choice and is kept for
# later runs. Otherwise it is the first Cheat Engine 7.7 of: the one Game Cheats Manager is set to use
# (its settings' cePath, also where GCM's own download goes), the one an installer registered, and the
# default folder - looked up again on every run. Says exactly what to do when there is none.
function Find-CheatEngine {
    $candidates = [Collections.Generic.List[object]]::new()
    if ($CheatEngineDir) {
        $candidates.Add(@{ Dir = $CheatEngineDir; From = "-CheatEngineDir"; Chosen = $true })
    } else {
        if (Test-Path -LiteralPath $cheatEngineFile) {
            $saved = Get-Content -LiteralPath $cheatEngineFile -Raw | ConvertFrom-Json
            if ($saved.Chosen) { $candidates.Add(@{ Dir = $saved.Dir; From = "chosen earlier with -CheatEngineDir"; Chosen = $true }) }
        }
        $gcmPath = Get-GcmCheatEnginePath
        if ($gcmPath) { $candidates.Add(@{ Dir = $gcmPath; From = "Game Cheats Manager's Cheat Engine"; Chosen = $false }) }
        $uninstallKeys = "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*",
            "HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\*",
            "HKCU:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*"
        Get-ItemProperty -Path $uninstallKeys -ErrorAction SilentlyContinue |
            Where-Object { $_.DisplayName -like "Cheat Engine*" -and $_.InstallLocation } |
            ForEach-Object { $candidates.Add(@{ Dir = $_.InstallLocation; From = "its installer's registry entry"; Chosen = $false }) }
        $candidates.Add(@{ Dir = (Join-Path $env:ProgramFiles "Cheat Engine"); From = "the default folder"; Chosen = $false })
    }

    $seen = [Collections.Generic.List[string]]::new()
    $looked = [Collections.Generic.List[string]]::new()
    $wrongVersion = $null
    foreach ($candidate in $candidates) {
        $dir = "$($candidate.Dir)".TrimEnd('\')
        if (-not $dir -or $seen -contains $dir) { continue }
        $seen.Add($dir)
        $looked.Add("$dir ($($candidate.From))")
        $exe = Join-Path $dir "cheatengine-x86_64.exe"
        if (-not (Test-Path -LiteralPath $exe)) { continue }
        $version = (Get-Item -LiteralPath $exe).VersionInfo.ProductVersion
        if ($version -like "$CheatEngineVersion*") {
            return @{ Dir = (Resolve-Path -LiteralPath $dir).Path; From = $candidate.From; Chosen = $candidate.Chosen }
        }
        if (-not $wrongVersion) { $wrongVersion = "$dir ($($candidate.From)) has Cheat Engine $version" }
    }

    $problem = if ($wrongVersion) {
        "$wrongVersion, and CheatEngine.Mcp $($CheatEngineMcp.Version) needs Cheat Engine $CheatEngineVersion (64-bit)."
    } elseif ($CheatEngineDir) {
        "-CheatEngineDir `"$CheatEngineDir`" has no cheatengine-x86_64.exe."
    } else {
        "Cheat Engine $CheatEngineVersion was not found. Looked in:`n" + (($looked | ForEach-Object { "    $_" }) -join "`n")
    }
    throw (New-UserStep ($problem + "`n" +
        "  1. Get Cheat Engine $CheatEngineVersion (64-bit), either way:`n" +
        "     - in Game Cheats Manager: search for Cheat Engine and download it. GCM records where it put it, and this script reads that;`n" +
        "     - or from https://www.cheatengine.org/downloads.php: install it. The default folder is fine, and the installer's offers of`n" +
        "       unrelated software can be declined.`n" +
        "  2. Run .\scripts\setup_tools.ps1 -Only native`n" +
        "If it is somewhere else, point at that folder once - it is remembered:`n" +
        "     .\scripts\setup_tools.ps1 -Only native -CheatEngineDir `"<the folder with cheatengine-x86_64.exe>`""))
}

function Test-AutorunCurrent([string]$Path) {
    return (Test-Path -LiteralPath $Path) -and ([IO.File]::ReadAllText($Path) -eq $autorunLua)
}

# Puts the plugin hook into Cheat Engine's autorun folder. Under Program Files that takes administrator
# rights, so the copy is retried elevated; Windows asks the user first.
function Connect-CheatEngine {
    $found = Find-CheatEngine
    $ceDir = $found.Dir
    Write-Host "  Cheat Engine $CheatEngineVersion`: $ceDir ($($found.From))"
    Write-TextFile $cheatEngineFile ([ordered]@{ Dir = $ceDir; Chosen = [bool]$found.Chosen } | ConvertTo-Json)

    $staged = Join-Path $nativeDir "gcm_mcp.lua"
    Write-TextFile $staged $autorunLua
    $autorunDir = Join-Path $ceDir "autorun"
    $target = Join-Path $autorunDir "gcm_mcp.lua"
    if (Test-AutorunCurrent $target) { Write-Host "  the plugin hook is already in its autorun folder"; return $ceDir }

    try { Copy-Item -LiteralPath $staged -Destination $target -Force -ErrorAction Stop } catch { }
    if (-not (Test-AutorunCurrent $target)) {
        Write-Host "  Cheat Engine's autorun folder needs administrator rights; Windows will ask to allow this one copy:"
        Write-Host "    $staged -> $target"
        $quote = { param($text) "'" + ($text -replace "'", "''") + "'" }
        $command = "New-Item -ItemType Directory -Force -Path $(& $quote $autorunDir) | Out-Null; " +
            "Copy-Item -LiteralPath $(& $quote $staged) -Destination $(& $quote $target) -Force"
        $encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($command))
        try {
            Start-Process -FilePath "powershell.exe" -Verb RunAs -Wait -WindowStyle Hidden -ArgumentList "-NoProfile -NonInteractive -EncodedCommand $encoded"
        } catch {
            Write-Host "  the elevated copy did not run: $($_.Exception.Message)"
        }
    }
    if (-not (Test-AutorunCurrent $target)) {
        throw (New-UserStep ("Cheat Engine needs the plugin hook in its autorun folder, and writing there takes administrator rights.`n" +
            "From a PowerShell run as administrator:`n" +
            "     Copy-Item -LiteralPath '$staged' -Destination '$target'`n" +
            "then run .\scripts\setup_tools.ps1 -Only native again."))
    }
    return $ceDir
}

function Install-Native {
    New-Item -ItemType Directory -Force -Path $nativeDir | Out-Null
    Install-DotNet
    Install-CheatEngineMcp
    $ceDir = Connect-CheatEngine
    return "tools\native, with the Cheat Engine in $ceDir - start it with .\scripts\trainer_making\native\ce_start.ps1"
}

# --- Run -----------------------------------------------------------------------------------------

$steps = [ordered]@{
    ilspy        = @{ Title = "ILSpy (ilspycmd) $($ILSpy.Version)"; Run = { Install-ILSpy } }
    il2cppdumper = @{ Title = "Il2CppDumper $($Il2CppDumper.Version)"; Run = { Install-Il2CppDumper } }
    cpp2il       = @{ Title = "Cpp2IL $($Cpp2IL.Version)"; Run = { Install-Cpp2IL } }
    dumper7      = @{ Title = "Dumper-7 $($Dumper7.Commit.Substring(0, 7))"; Run = { Install-Dumper7 } }
    ffdec        = @{ Title = "JPEXS FFDec $($FFDec.Version)"; Run = { Install-FFDec } }
    gdre         = @{ Title = "GDRE Tools $($Gdre.Version)"; Run = { Install-Gdre } }
    native       = @{ Title = "native: .NET $DotNetChannel, CheatEngine.Mcp $($CheatEngineMcp.Version), Cheat Engine $CheatEngineVersion"; Run = { Install-Native } }
}

New-Item -ItemType Directory -Force -Path $toolsDir | Out-Null
$results = foreach ($key in $steps.Keys) {
    if ($Only -notcontains $key) { continue }
    $step = $steps[$key]
    Write-Host ""
    Write-Host "== $($step.Title)" -ForegroundColor Cyan
    try {
        $where = & $step.Run
        [pscustomobject]@{ Title = $step.Title; State = "ok"; Detail = "$where" }
    } catch {
        $state = if ($_.Exception.Data["UserStep"]) { "NEEDS YOU" } else { "FAILED" }
        [pscustomobject]@{ Title = $step.Title; State = $state; Detail = $_.Exception.Message }
    }
}

Write-Host ""
Write-Host "== Summary: $toolsDir" -ForegroundColor Cyan
foreach ($result in $results) {
    $color = switch ($result.State) { "ok" { "Green" } "NEEDS YOU" { "Yellow" } default { "Red" } }
    Write-Host ("  {0,-10} {1}" -f $result.State, $result.Title) -ForegroundColor $color
    foreach ($line in ($result.Detail -split "`n")) { Write-Host "             $line" }
}
if ($CheatEngineDir -and $Only -notcontains "native") { Write-Host "  -CheatEngineDir is for native, which was not part of this run." }
if ($results | Where-Object { $_.State -ne "ok" }) { exit 1 }
