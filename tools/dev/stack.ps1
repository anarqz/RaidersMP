# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 the RaidersMP contributors. Part of RaidersMP: https://github.com/anarqz/RaidersMP
# Built on NobodyPlaysLonelyNow by anarqz, https://github.com/InfinityMP/NobodyPlaysLonelyNow (AGPL-3.0-or-later + ADDITIONAL-TERMS.md)
<#
The local stack for the two-instance test: an Identity Provider, Beholder and the RaidersMP server.

    tools/dev/stack.ps1 -Beholder <beholder checkout> [-Lan <this PC's name>.local -LanIp <its LAN address>]
    tools/dev/stack.ps1 -Stop

Without -Lan everything is on this PC only. With it the services listen on every interface and players are told the
PC's mDNS name, which another device of the network resolves by itself and the mod core counts as the home network, so
plain http:// is accepted there too: a game on a Steam Deck plays against a game on this PC.

It runs the debug builds that are there (`cargo build` in rust/, and in the beholder checkout), and makes none.
Beholder lists only DNS names or public addresses. raidersmp.localhost is one, needs no hosts entry (every *.localhost is
this PC), and the mod core counts it as local, so it accepts plain http:// there.

    Identity Provider  127.0.0.1:7999   players reach it as http://raidersmp.localhost:7999
    Beholder           127.0.0.1:7100   the mod's directory
    RaidersMP seat      127.0.0.1:7000   its endpoint: http://raidersmp.localhost:7000 (lobby 8905/8906, UDP 3478/8907/10025)

The games must be told, or the mod asks the real Infinity: INFINITY_IDENTITY=http://127.0.0.1:7999,
INFINITY_BEHOLDER=http://127.0.0.1:7100, INFINITY_RECORDS=http://127.0.0.1:9, and an INFINITY_ACCOUNTS_DIR of their own.

Everything lives in scratch/dev/. -Stop ends exactly the processes this script started (scratch/dev/pids.txt).
#>
param(
    [string]$Beholder = "",
    [string]$Lan = "",
    [string]$LanIp = "",
    [switch]$Stop
)
$ErrorActionPreference = "Stop"
$Root = (Resolve-Path "$PSScriptRoot/../..").Path
$Dev = Join-Path $Root "scratch/dev"
$Pids = Join-Path $Dev "pids.txt"
$GameId = "raidersmp"

if ($Stop) {
    if (Test-Path $Pids) {
        foreach ($p in Get-Content $Pids) {
            try { Stop-Process -Id ([int]$p) -Force -ErrorAction Stop; "stopped $p" } catch { "gone $p" }
        }
        Remove-Item $Pids
    } else { "nothing started" }
    return
}
if (-not $Beholder) { throw "-Beholder <path to a beholder checkout> is required" }
if (Test-Path $Pids) { throw "a stack is already running (tools/dev/stack.ps1 -Stop first)" }
if ([bool]$Lan -ne [bool]$LanIp) { throw "-Lan and -LanIp go together" }
if ($Lan -and $Lan -notmatch '^[A-Za-z0-9-]+\.local$') { throw "-Lan is this PC's mDNS name, such as mypc.local" }
$Bind = if ($Lan) { "0.0.0.0" } else { "127.0.0.1" }
$Name = if ($Lan) { $Lan.ToLowerInvariant() } else { "raidersmp.localhost" }
$PublicIp = if ($Lan) { $LanIp } else { "127.0.0.1" }

New-Item -ItemType Directory -Force (Join-Path $Dev "keys"), (Join-Path $Dev "logs") | Out-Null
Push-Location $Dev   # popped at the end, also on failure
trap { Pop-Location; break }
$exe = if ($IsWindows -or $env:OS -eq "Windows_NT") { ".exe" } else { "" }
$Server = Join-Path $Root "rust/target/debug/server$exe"
$BeholderExe = Join-Path $Beholder "target/debug/beholder$exe"
foreach ($e in $Server, $BeholderExe) { if (-not (Test-Path $e)) { throw "build it first: $e" } }

function Start-Logged($name, $file, $argList, $envVars = @{}) {
    $old = @{}
    foreach ($k in $envVars.Keys) { $old[$k] = [Environment]::GetEnvironmentVariable($k); [Environment]::SetEnvironmentVariable($k, $envVars[$k]) }
    try {
        # config files name their paths relative to the current folder
        $sp = @{
            FilePath               = $file
            WorkingDirectory       = (Get-Location).Path
            PassThru               = $true
            NoNewWindow            = $true
            RedirectStandardOutput = (Join-Path $Dev "logs/$name.out.log")
            RedirectStandardError  = (Join-Path $Dev "logs/$name.err.log")
        }
        if ($argList -and $argList.Count -gt 0) {
            $sp.ArgumentList = $argList
        }
        $p = Start-Process @sp
    } finally {
        foreach ($k in $old.Keys) { [Environment]::SetEnvironmentVariable($k, $old[$k]) }
    }
    Add-Content $Pids $p.Id
    "$name started (pid $($p.Id))"
}

# The Identity Provider: its key, its config (with this game in [games]), then the process.
$key = Join-Path $Dev "keys/identity.key"
if (-not (Test-Path $key)) { (& $Server keygen id1)[1] | Set-Content -NoNewline $key }
@"
[identity]
name = "Infinity (dev)"
bind = "${Bind}:7999"
public_url = "http://${Name}:7999"

[token]
kid = "id1"
private_key_file = "keys/identity.key"
ttl_secs = 600

[registry]
file = "identity.db"
reserved_names = []
expire_days = 0

[games]
$GameId = "RaidersMP"

[privacy]
enforce = false
"@ | Set-Content (Join-Path $Dev "identity.toml")
Start-Logged "identity" $Server @("identity", "identity.toml")

# Beholder, with this game.
$games = Join-Path $Dev "games.toml"
@"
[[game]]
id = "$GameId"
title = "RaidersMP"
kind = "server"
max_capacity = 100000
[game.meta]
queued = "int"
"@ | Set-Content $games
Start-Logged "beholder" $BeholderExe @() @{ BEHOLDER_BIND = "${Bind}:7100"; BEHOLDER_GAMES = $games }

Start-Sleep -Seconds 2
# The game's server. `server host` refuses to list a non-public address, so: `host --init-only` makes the keys, the
# lobby's certificate and server.toml; dev.toml is that file with every listener on 127.0.0.1, the local Beholder,
# and the Identity Provider reached at 127.0.0.1 (internal_url) while players are told raidersmp.localhost (url). Then the
# seat server and the lobby run as two processes, which is what `host` runs in one.
$data = Join-Path $Dev "server"
& $Server host --public-ip $PublicIp --name "RaidersMP dev" --seat-bind "${Bind}:7000" `
    --identity "http://${Name}:7999" --endpoint "http://${Name}:7000" --data $data --init-only | Out-Null
if ($LASTEXITCODE) { throw "server host --init-only failed" }
$toml = (Get-Content (Join-Path $data "server.toml") -Raw).Replace('"0.0.0.0', "`"$Bind")
$toml = [regex]::Replace($toml, '(?m)^\[identity\]\s*$', "[identity]`ninternal_url = `"http://127.0.0.1:7999`"")
$toml += "beholder_url = `"http://127.0.0.1:7100`"`n"   # [announce] is the file's last table
Set-Content (Join-Path $data "dev.toml") $toml
Push-Location $data
try {
    Start-Logged "seat" $Server @("seat", "dev.toml")
    Start-Logged "lobby" $Server @("lobby", "dev.toml")
} finally { Pop-Location }

Start-Sleep -Seconds 6
try {
    $list = Invoke-RestMethod "http://127.0.0.1:7100/v2/$GameId/listings"
    "Beholder lists $(@($list.items).Count) server(s) for ${GameId}:"
    $list.items | ForEach-Object { "  $($_.name)  $($_.endpoint)  identity=$($_.identity)" }
} catch { "Beholder listing failed: $_ (read scratch/dev/logs/seat.*.log and beholder.*.log)" }
"Stop with: tools/dev/stack.ps1 -Stop"
Pop-Location
