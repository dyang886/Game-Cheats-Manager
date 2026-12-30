# verify_payload.ps1
# Checks that a Mono trainer's payload (Mono.dll) can actually run inside its game.
#
# A payload compiles against full .NET reference assemblies, but it runs against the game's own
# Managed folder - and Unity strips that folder down to what the game itself uses, overload by
# overload. A call that compiles cleanly can still be missing in-game, and it only shows up there:
#
#   * a whole assembly missing - typically netstandard.dll, in a game built at Unity's .NET Framework
#     level. Nothing in the payload resolves, and MonoBridge reports "Failed to find class".
#   * a single member missing - e.g. Math.Min(double, double) gone while Math.Max(double, double)
#     survived. The cheat throws MissingMethodException when it reaches that line.
#   * a game update that removed something the payload uses. The build recompiles the payload when
#     the game's assemblies change, so that normally fails the compile first; this catches it in a
#     Mono.dll built before the update, such as one checked by hand.
#
# This resolves every type and member the payload references against the game's Managed folder and
# nothing else, and lists whatever does not resolve. Zero missing means every call the payload makes
# exists in the game.
#
# The build runs it after every build of a mono trainer, whether or not the payload was recompiled
# (a POST_BUILD step add_trainer() adds), and a missing reference fails that trainer's build. By hand:
#
#   .\scripts\verify_payload.ps1 "Punch The Walls Trainer"
#   .\scripts\verify_payload.ps1 -Payload <Mono.dll> -Project <Mono.csproj>
#   .\scripts\verify_payload.ps1 -Payload <Mono.dll> -Managed "<Game>_Data\Managed"
#
# The game is found through Mono.csproj's Assembly-CSharp HintPath. When it is not installed there -
# another machine, or a game since uninstalled - the check is skipped rather than failed, and so is a
# first run that cannot download Mono.Cecil.
#
# Mono.Cecil comes from NuGet, pinned by version and SHA-512, and is downloaded once into -CacheDir
# (default build\cache).
#
# Exit code 0 when everything resolves or the check was skipped, 1 when something is missing, 2 when
# it could not run.

param(
    [Parameter(Position = 0)]
    [string]$Trainer = "",

    # What the build passes; also overrides for checking a stray dll.
    [string]$Payload = "",
    [string]$Project = "",
    [string]$Managed = "",
    [string]$CacheDir = ""
)

$ErrorActionPreference = "Stop"
# Windows PowerShell's progress bar slows a download down several times over.
$ProgressPreference = "SilentlyContinue"

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
if (-not $CacheDir) {
    $CacheDir = Join-Path $repoRoot "build\cache"
}

$cecilVersion = "0.11.6"
# SHA-512 of mono.cecil.0.11.6.nupkg, as NuGet's catalog records it (there in base64).
$cecilSha512 = "1C5932246B23C9F317690A25CE3E1416D168D885871063D2F604CF997ED9E99D41BCCDD0E22D4BE6E4A5EA729D06BD92CC543686DBBD75AB0199DB60E0912FB4"

# Errors are written as "origin : error code: text", which MSBuild picks up as build errors.
function Fail([string]$message) {
    Write-Host "verify_payload : error VP0002: $message" -ForegroundColor Red
    exit 2
}

function Skip([string]$message) {
    Write-Host "Payload check skipped: $message" -ForegroundColor Yellow
    exit 0
}

# ------------------------------------------------------------------
# What to check, and against what
# ------------------------------------------------------------------

if ($Trainer) {
    $trainerDir = Join-Path $repoRoot "trainers\$Trainer"
    if (-not (Test-Path -LiteralPath $trainerDir)) {
        Fail "Trainer folder not found: $trainerDir"
    }

    if (-not $Payload) {
        # add_trainer() builds the payload under Mono\bin and stages a copy beside the font.
        $candidates = @(
            (Join-Path $repoRoot "build\trainers\$Trainer\staged\Mono.dll"),
            (Join-Path $repoRoot "build\trainers\$Trainer\Mono\bin\Mono.dll")
        )
        $Payload = $candidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
        if (-not $Payload) {
            Fail "No Mono.dll for $Trainer. Build it first: .\build_trainers.ps1 -Trainer `"$Trainer`""
        }
    }

    if (-not $Project -and -not $Managed) {
        $Project = Join-Path $trainerDir "Mono.csproj"
    }
}

if (-not $Managed -and $Project) {
    if (-not (Test-Path -LiteralPath $Project)) {
        Fail "Project not found: $Project"
    }

    # The payload is compiled against the game's own assemblies, so Mono.csproj already says where
    # the game is.
    $hint = [regex]::Match((Get-Content -LiteralPath $Project -Raw), '<HintPath>\s*([^<]*Assembly-CSharp\.dll)\s*</HintPath>')
    if (-not $hint.Success) {
        Fail "$Project has no Assembly-CSharp HintPath; pass -Managed <Game>_Data\Managed."
    }
    # As MSBuild reads it: characters MSBuild treats specially, such as ', are written %XX.
    $hintPath = [Uri]::UnescapeDataString($hint.Groups[1].Value)
    if (-not [IO.Path]::IsPathRooted($hintPath)) {
        $hintPath = Join-Path (Split-Path -Parent $Project) $hintPath
    }
    $Managed = Split-Path -Parent $hintPath
}

if (-not $Payload -or -not $Managed) {
    Fail "Usage: verify_payload.ps1 <Trainer Name>, or -Payload <Mono.dll> with -Project <Mono.csproj> or -Managed <Managed dir>"
}
if (-not (Test-Path -LiteralPath $Payload)) {
    Fail "Payload not found: $Payload"
}
if (-not (Test-Path -LiteralPath $Managed -PathType Container)) {
    Skip "the game is not installed at $Managed"
}

$Payload = (Resolve-Path -LiteralPath $Payload).Path
$Managed = (Resolve-Path -LiteralPath $Managed).Path

# ------------------------------------------------------------------
# Mono.Cecil
# ------------------------------------------------------------------

function Get-Cecil {
    # Mono.Cecil.dll from the cache, downloaded on first use; $null when NuGet cannot be reached.
    $dir = Join-Path $CacheDir "mono.cecil\$cecilVersion"
    $dll = Join-Path $dir "Mono.Cecil.dll"
    if (Test-Path -LiteralPath $dll) {
        return $dll
    }

    Write-Host "Downloading Mono.Cecil $cecilVersion from NuGet for the payload check (once)..."
    New-Item -ItemType Directory -Path $dir -Force | Out-Null
    # Per process, so two trainers building at once cannot trip over each other's files.
    $package = Join-Path $dir "mono.cecil.$cecilVersion.$PID.nupkg"
    $staged = "$dll.$PID.tmp"

    try {
        try {
            [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
            Invoke-WebRequest -UseBasicParsing -TimeoutSec 60 -OutFile $package `
                -Uri "https://api.nuget.org/v3-flatcontainer/mono.cecil/$cecilVersion/mono.cecil.$cecilVersion.nupkg"
        }
        catch {
            # Only the exception's type: its message ("...returned an error: (404)") would read to
            # MSBuild as a build error, and this is a skip, not a failure.
            Write-Host "  download failed ($($_.Exception.GetType().Name))"
            return $null
        }

        # Not Get-FileHash: a build started from PowerShell 7 hands its own module path down to this
        # Windows PowerShell, which then does not find the command.
        $sha512 = [Security.Cryptography.SHA512]::Create()
        $hash = [BitConverter]::ToString($sha512.ComputeHash([IO.File]::ReadAllBytes($package))) -replace '-'
        if ($hash -ne $cecilSha512) {
            Fail "mono.cecil.$cecilVersion.nupkg from NuGet does not match its pinned SHA-512, so it was not used."
        }

        Add-Type -AssemblyName System.IO.Compression.FileSystem
        $zip = [IO.Compression.ZipFile]::OpenRead($package)
        try {
            [IO.Compression.ZipFileExtensions]::ExtractToFile($zip.GetEntry("lib/netstandard2.0/Mono.Cecil.dll"), $staged, $true)
        }
        finally {
            $zip.Dispose()
        }

        # Another build may have finished first; its copy is the same file.
        if (-not (Test-Path -LiteralPath $dll)) {
            Move-Item -LiteralPath $staged -Destination $dll -ErrorAction SilentlyContinue
        }
        return $dll
    }
    finally {
        Remove-Item -LiteralPath $package, $staged -Force -ErrorAction SilentlyContinue
    }
}

$cecil = Get-Cecil
if (-not $cecil) {
    Skip "Mono.Cecil $cecilVersion could not be downloaded from NuGet"
}
Add-Type -Path $cecil

# ------------------------------------------------------------------
# Check
# ------------------------------------------------------------------

$resolver = New-Object Mono.Cecil.DefaultAssemblyResolver
foreach ($dir in @($resolver.GetSearchDirectories())) { $resolver.RemoveSearchDirectory($dir) }
$resolver.AddSearchDirectory($Managed)

$readerParams = New-Object Mono.Cecil.ReaderParameters
$readerParams.AssemblyResolver = $resolver

# Read from memory so the dll is not held open against the next build.
$module = [Mono.Cecil.ModuleDefinition]::ReadModule(
    [IO.MemoryStream]::new([IO.File]::ReadAllBytes($Payload)), $readerParams)

# When the game's folder comes up empty, Cecil's resolver falls back to the .NET runtime it is running
# on - PowerShell's - and would quietly supply exactly the netstandard.dll the game lacks. So resolving
# is not enough: a reference only counts if it lands in the game's own files (or in the payload).
$managedPrefix = $Managed.TrimEnd('\') + '\'
function Test-InGame($definition) {
    if (-not $definition) { return $false }
    if ($definition.Module -eq $module) { return $true }
    $file = $definition.Module.FileName
    return [bool]$file -and $file.StartsWith($managedPrefix, [StringComparison]::OrdinalIgnoreCase)
}

Write-Host "Payload check: $Payload"
Write-Host "  against:     $Managed"

# Whole assemblies first: one missing reference here explains everything below it.
$missingAssemblies = @(
    $module.AssemblyReferences |
        Where-Object { -not (Test-Path -LiteralPath (Join-Path $Managed ($_.Name + ".dll"))) } |
        ForEach-Object { $_.Name }
)

$missing = New-Object System.Collections.Generic.List[string]
$checked = 0

foreach ($type in $module.GetTypeReferences()) {
    $checked++
    $resolved = $null
    try { $resolved = $type.Resolve() } catch { }
    if (-not (Test-InGame $resolved)) { $missing.Add("type $($type.FullName) [$($type.Scope.Name)]") }
}

foreach ($member in $module.GetMemberReferences()) {
    $checked++
    $resolved = $null
    try { $resolved = $member.Resolve() } catch { }
    if (-not (Test-InGame $resolved)) { $missing.Add("member $($member.FullName)") }
}

$resolver.Dispose()
$module.Dispose()

foreach ($name in $missingAssemblies) {
    Write-Host "verify_payload : error VP0001: missing assembly $name.dll - the payload references it and the game does not ship it" -ForegroundColor Red
}
foreach ($line in ($missing | Sort-Object -Unique)) {
    Write-Host "verify_payload : error VP0001: missing $line" -ForegroundColor Red
}

if ($missingAssemblies -contains "netstandard") {
    Write-Host ""
    Write-Host "The game has no netstandard.dll: it is built at Unity's .NET Framework level. Target net472 in" -ForegroundColor Yellow
    Write-Host "Mono.csproj (with GenerateTargetFrameworkAttribute false) - see 'The payload' in docs/create_trainer.md." -ForegroundColor Yellow
}

if ($missing.Count -eq 0 -and $missingAssemblies.Count -eq 0) {
    Write-Host "OK - all $checked references resolve in the game." -ForegroundColor Green
    exit 0
}

$summary = "$($missing.Count) of $checked references missing"
if ($missingAssemblies.Count -gt 0) {
    $summary += ", plus $($missingAssemblies.Count) whole assembl$(if ($missingAssemblies.Count -eq 1) { 'y' } else { 'ies' })"
}
Write-Host "$summary. Each one fails in-game, not at build time: update the payload for this version of the game." -ForegroundColor Red
exit 1
