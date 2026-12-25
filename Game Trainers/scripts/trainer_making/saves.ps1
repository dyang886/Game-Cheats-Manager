# Finds a game's saves, backs them up before a trainer session touches the game, and puts them back.
# See docs/create_trainer.md, Step 2.
#
#   .\scripts\trainer_making\saves.ps1 find "<game dir>" [-Name <other name>, ...]
#   .\scripts\trainer_making\saves.ps1 backup "<save folder | file | HKCU\Software\...>" -Game "<Game>"
#   .\scripts\trainer_making\saves.ps1 restore "<backup folder>"
#
# find lists the places this game's saves are likely to be, most specific first, each with its file
# count, size and newest change: where its engine keeps them (Unity's LocalLow folder and registry key,
# an Unreal project's Saved folder), Steam's per-game userdata folder, and folders under the usual
# roots (Documents, My Games, Saved Games, AppData, the user's own folder) named like the game, its exe
# or its company. The names come from the install directory; add others with -Name, such as one an
# online source gives.
# It only lists candidates: open them to confirm which one changes when the game saves.
#
# backup copies a save folder, a file or a registry key (exported) to
# backups\<Game>\<date_time>\ in this repo, which git ignores, with a backup.json naming the
# source. restore puts a backup back where it came from, exactly as it was: files made since are
# removed. It backs up the current state first, so a restore can be undone. Close the game before a
# restore. Steam's sync record (remotecache.vdf) is the one file it leaves as it is now, so Steam
# sees the restored files as a local change and uploads them at the next launch through Steam.

param(
    [Parameter(Position = 0, Mandatory)] [ValidateSet("find", "backup", "restore")] [string]$Command,
    [Parameter(Position = 1, Mandatory)] [string]$Path,
    [string]$Game,
    [string[]]$Name = @(),
    [int]$Depth = 2
)

$ErrorActionPreference = "Stop"
$root = Resolve-Path (Join-Path $PSScriptRoot "..\..")
$backups = Join-Path $root "backups"

function Get-Normalized([string]$text) { ($text -replace '[^A-Za-z0-9]', '').ToLowerInvariant() }

function Get-Summary([string]$path) {
    if ($path -match '^(HKCU|HKEY_CURRENT_USER)[:\\]') {
        $key = $path -replace '^HKEY_CURRENT_USER\\', 'HKCU:\' -replace '^HKCU\\', 'HKCU:\'
        $item = Get-Item -LiteralPath $key
        return "registry key, $($item.ValueCount) values"
    }
    $item = Get-Item -LiteralPath $path -Force
    if (-not $item.PSIsContainer) { return "file, $([math]::Round($item.Length / 1KB, 1)) KB, changed $($item.LastWriteTime.ToString('yyyy-MM-dd HH:mm'))" }
    $files = @(Get-ChildItem -LiteralPath $path -File -Recurse -Force -ErrorAction SilentlyContinue)
    $size = ($files | Measure-Object Length -Sum).Sum
    $newest = ($files | Sort-Object LastWriteTime -Descending | Select-Object -First 1).LastWriteTime
    return "$($files.Count) files, $([math]::Round($size / 1KB, 1)) KB$(if ($newest) { ', newest ' + $newest.ToString('yyyy-MM-dd HH:mm') })"
}

# --- find -----------------------------------------------------------------------------------------

function Find-Saves([string]$gameDir) {
    $gameDir = (Resolve-Path -LiteralPath $gameDir).Path
    $names = [System.Collections.Generic.List[string]]::new()
    $names.Add((Split-Path $gameDir -Leaf))
    foreach ($exe in Get-ChildItem -LiteralPath $gameDir -Filter *.exe -File) {
        if ($exe.BaseName -notmatch '^(UnityCrashHandler|unins|vc_?redist|dxsetup|setup|crashpad|CrashReport)') { $names.Add($exe.BaseName) }
    }
    $Name | ForEach-Object { $names.Add($_) }
    $found = [System.Collections.Generic.List[object]]::new()
    function Add-Candidate([string]$kind, [string]$path) {
        if ($found | Where-Object { $_.Path -eq $path }) { return }
        if (Test-Path -LiteralPath $path) { $found.Add([pscustomobject]@{ Kind = $kind; Path = $path }) }
    }

    # Unity: <Game>_Data/app.info holds the company and product names, which name the save folder
    # under LocalLow and the PlayerPrefs key in the registry.
    foreach ($info in Get-ChildItem -LiteralPath $gameDir -Filter app.info -Recurse -Depth 1 -File -ErrorAction SilentlyContinue) {
        $lines = @(Get-Content -LiteralPath $info.FullName)
        if ($lines.Count -ge 2) {
            $company, $product = $lines[0].Trim(), $lines[1].Trim()
            $names.Add($product); $names.Add($company)
            Add-Candidate "Unity save folder" (Join-Path $env:USERPROFILE "AppData\LocalLow\$company\$product")
            Add-Candidate "Unity PlayerPrefs (registry)" "HKCU:\Software\$company\$product"
        }
    }

    # Unreal: the project folder (the one with Binaries\Win64 that is not Engine) names
    # %LOCALAPPDATA%\<Project>\Saved.
    foreach ($dir in Get-ChildItem -LiteralPath $gameDir -Directory -ErrorAction SilentlyContinue) {
        if ($dir.Name -ne "Engine" -and (Test-Path -LiteralPath (Join-Path $dir.FullName "Binaries\Win64"))) {
            $names.Add($dir.Name)
            Add-Candidate "Unreal SaveGames" (Join-Path $env:LOCALAPPDATA "$($dir.Name)\Saved\SaveGames")
            Add-Candidate "Unreal Saved folder" (Join-Path $env:LOCALAPPDATA "$($dir.Name)\Saved")
            Add-Candidate "Unreal Saved folder (in the game)" (Join-Path $dir.FullName "Saved\SaveGames")
        }
    }

    # Steam: the app id, from steam_appid.txt or the library's appmanifest for this install folder;
    # userdata\<account>\<app id> is where Steam Cloud games keep their saves.
    $appId = $null
    $idFile = Join-Path $gameDir "steam_appid.txt"
    if (Test-Path -LiteralPath $idFile) { $appId = (Get-Content -LiteralPath $idFile -TotalCount 1).Trim() }
    $library = Split-Path (Split-Path $gameDir)
    if (-not $appId -and (Split-Path (Split-Path $gameDir) -Leaf) -eq "common") {
        $leaf = Split-Path $gameDir -Leaf
        foreach ($manifest in Get-ChildItem -LiteralPath $library -Filter "appmanifest_*.acf" -File -ErrorAction SilentlyContinue) {
            if ((Get-Content -LiteralPath $manifest.FullName -Raw) -match ('"installdir"\s+"' + [regex]::Escape($leaf) + '"')) {
                $appId = $manifest.BaseName -replace '^appmanifest_', ''
                break
            }
        }
    }
    # Its remotecache.vdf names every file Steam Cloud syncs for the game, relative to a root folder:
    # with Auto-Cloud the saves themselves live outside userdata, and the folder holds only that
    # record. Each name is looked for under the roots Steam uses, and the folder found is the save.
    $steam = (Get-ItemProperty -Path "HKCU:\Software\Valve\Steam" -Name SteamPath -ErrorAction SilentlyContinue).SteamPath
    $cloudFiles = [System.Collections.Generic.List[string]]::new()
    if ($appId -and $steam) {
        foreach ($account in Get-ChildItem -LiteralPath (Join-Path $steam "userdata") -Directory -ErrorAction SilentlyContinue) {
            $appData = Join-Path $account.FullName $appId
            $cache = Join-Path $appData "remotecache.vdf"
            $onlyRecord = (Test-Path -LiteralPath $cache) -and @(Get-ChildItem -LiteralPath $appData -File -Recurse -Force).Count -eq 1
            Add-Candidate $(if ($onlyRecord) { "Steam userdata: sync record only" } else { "Steam userdata (app $appId)" }) $appData
            if (-not (Test-Path -LiteralPath $cache)) { continue }
            $documents = [Environment]::GetFolderPath("MyDocuments")
            $cloudRoots = @((Join-Path $appData "remote"), $gameDir, $documents, (Join-Path $documents "My Games"), $env:APPDATA,
                $env:LOCALAPPDATA, (Join-Path $env:USERPROFILE "AppData\LocalLow"), (Join-Path $env:USERPROFILE "Saved Games"))
            foreach ($line in Get-Content -LiteralPath $cache) {
                if ($line -notmatch '^\s*"([^"]+)"\s*$' -or $Matches[1] -eq $appId) { continue }
                $file = $Matches[1]
                $cloudFiles.Add($file)
                foreach ($cloudRoot in $cloudRoots) {
                    $full = Join-Path $cloudRoot $file
                    if (Test-Path -LiteralPath $full) { Add-Candidate "Steam Cloud syncs" (Split-Path $full); break }
                }
            }
        }
    }

    # Folders named like the game under the usual roots, two levels deep (company\game).
    $keys = @($names | ForEach-Object { Get-Normalized $_ } | Where-Object { $_.Length -ge 4 } | Select-Object -Unique)
    $documents = [Environment]::GetFolderPath("MyDocuments")
    $roots = @($documents, (Join-Path $documents "My Games"), (Join-Path $env:USERPROFILE "Saved Games"),
        $env:APPDATA, $env:LOCALAPPDATA, (Join-Path $env:USERPROFILE "AppData\LocalLow")) | Where-Object { Test-Path -LiteralPath $_ }
    foreach ($base in $roots) {
        foreach ($dir in Get-ChildItem -LiteralPath $base -Directory -Recurse -Depth ($Depth - 1) -ErrorAction SilentlyContinue) {
            $n = Get-Normalized $dir.Name
            if ($n.Length -lt 4) { continue }
            if ($keys | Where-Object { $n -eq $_ -or ($n.Contains($_)) -or ($n.Length -ge 6 -and $_.Contains($n)) }) {
                Add-Candidate "named like the game" $dir.FullName
            }
        }
    }

    # Directly in the user's own folder, one level only: some older games make a folder there.
    foreach ($dir in Get-ChildItem -LiteralPath $env:USERPROFILE -Directory -ErrorAction SilentlyContinue) {
        $n = Get-Normalized $dir.Name
        if ($n.Length -ge 4 -and ($keys | Where-Object { $n.Contains($_) -or ($n.Length -ge 6 -and $_.Contains($n)) })) {
            Add-Candidate "named like the game" $dir.FullName
        }
    }

    # Inside the install directory itself.
    foreach ($dir in Get-ChildItem -LiteralPath $gameDir -Directory -Recurse -Depth 2 -ErrorAction SilentlyContinue) {
        if ($dir.Name -match '^(saves?|savegames?|save_?data|savedata|userdata|profiles?)$') { Add-Candidate "in the game's folder" $dir.FullName }
    }

    "game: $gameDir"
    "names tried: $(($names | Select-Object -Unique) -join ', ')$(if ($appId) { "; Steam app $appId" })"
    if ($cloudFiles.Count) { "Steam Cloud syncs: $(($cloudFiles | Select-Object -Unique) -join ', ')" }
    if ($found.Count -eq 0) {
        "No candidates found. Look the game up online (PCGamingWiki's 'Save game data location'), or ask the user."
        return
    }
    foreach ($candidate in $found) {
        "{0,-34} {1}`n{2,-34} {3}" -f $candidate.Kind, $candidate.Path, "", (Get-Summary $candidate.Path)
    }
}

# --- backup / restore -----------------------------------------------------------------------------

function Get-RegistryName([string]$path) {
    # reg.exe takes HKCU\..., PowerShell HKCU:\...
    return ($path -replace '^HKCU:\\', 'HKCU\' -replace '^HKEY_CURRENT_USER\\', 'HKCU\')
}

function Backup-Saves([string]$source, [string]$game, [string]$suffix = "") {
    if (-not $game) { throw "Name the game: -Game `"<Game>`". The backup goes to backups\<Game>\." }
    $stamp = (Get-Date).ToString("yyyy-MM-dd_HHmmss") + $suffix
    $dest = Join-Path $backups (Join-Path $game $stamp)
    for ($n = 2; Test-Path -LiteralPath $dest; $n++) { $dest = Join-Path $backups (Join-Path $game "$stamp-$n") } # two in one second
    New-Item -ItemType Directory -Force -Path $dest | Out-Null
    if ($source -match '^(HKCU|HKEY_CURRENT_USER)[:\\]') {
        $key = Get-RegistryName $source
        $out = Join-Path $dest "registry.reg"
        & reg.exe export $key $out /y | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "reg export failed for $key" }
        $kind = "registry"
        $source = $key
    } else {
        $source = (Resolve-Path -LiteralPath $source).Path
        $item = Get-Item -LiteralPath $source -Force
        if ($item.PSIsContainer) {
            Copy-Item -LiteralPath $source -Destination (Join-Path $dest "files") -Recurse -Force
            $kind = "folder"
        } else {
            New-Item -ItemType Directory -Force -Path (Join-Path $dest "files") | Out-Null
            Copy-Item -LiteralPath $source -Destination (Join-Path $dest "files") -Force
            $kind = "file"
        }
    }
    [ordered]@{ source = $source; kind = $kind; made = (Get-Date).ToString("s") } | ConvertTo-Json |
        Set-Content -LiteralPath (Join-Path $dest "backup.json") -Encoding UTF8
    "backed up $kind $source"
    "  to $dest ($(if ($kind -eq 'registry') { 'exported' } else { Get-Summary (Join-Path $dest 'files') }))"
    return
}

function Restore-Saves([string]$backup) {
    $backup = (Resolve-Path -LiteralPath $backup).Path
    $manifest = Join-Path $backup "backup.json"
    if (-not (Test-Path -LiteralPath $manifest)) { throw "$backup has no backup.json: not a backup this script made." }
    $info = Get-Content -LiteralPath $manifest -Raw | ConvertFrom-Json
    $game = Split-Path (Split-Path $backup) -Leaf

    # The current state first, so the restore can be undone.
    $exists = if ($info.kind -eq "registry") { Test-Path -LiteralPath ($info.source -replace '^HKCU\\', 'HKCU:\') } else { Test-Path -LiteralPath $info.source }
    if ($exists) { Backup-Saves $info.source $game "_before_restore" }

    switch ($info.kind) {
        "folder" {
            New-Item -ItemType Directory -Force -Path $info.source | Out-Null
            # Steam's sync record stays as it is now. Put back, it would say the cloud's copy is newer
            # than the restored files, and the next launch would download the cloud's over them.
            & robocopy.exe (Join-Path $backup "files") $info.source /MIR /XF remotecache.vdf /NFL /NDL /NJH /NJS /NP | Out-Null
            if ($LASTEXITCODE -ge 8) { throw "robocopy failed ($LASTEXITCODE) restoring $($info.source)" }
            $global:LASTEXITCODE = 0   # 1-7 report what robocopy changed, not a failure; callers read nonzero as one
        }
        "file" {
            $file = Get-ChildItem -LiteralPath (Join-Path $backup "files") -File | Select-Object -First 1
            Copy-Item -LiteralPath $file.FullName -Destination $info.source -Force
        }
        "registry" {
            if ($exists) { & reg.exe delete $info.source /f | Out-Null }
            & reg.exe import (Join-Path $backup "registry.reg") 2>&1 | Out-Null
            if ($LASTEXITCODE -ne 0) { throw "reg import failed for $($info.source)" }
        }
    }
    "restored $($info.kind) $($info.source)"
    "  from $backup (made $($info.made))"
}

switch ($Command) {
    "find" { Find-Saves $Path }
    "backup" { Backup-Saves $Path $Game }
    "restore" { Restore-Saves $Path }
}
