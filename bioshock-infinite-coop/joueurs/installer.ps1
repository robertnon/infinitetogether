# Install BioShock Infinite Co-op into the game (Steam build 10404041).
#
#   Steam P2P (recommended, no VPN/port forwarding):
#     powershell -ExecutionPolicy Bypass -File installer.ps1 -Role steam -Friend <PartnerSteamID64>
#   Host (Radmin VPN / LAN / UDP):
#     powershell -ExecutionPolicy Bypass -File installer.ps1 -Role host [-Port 7777]
#   Client:
#     powershell -ExecutionPolicy Bypass -File installer.ps1 -Role client -Server 1.2.3.4[:7777]
#   Custom game folder: add -Game "D:\SteamLibrary\steamapps\common\BioShock Infinite"
#
# What this script does:
# - Verifies the game version (SHA-256 hash of BioShockInfinite.exe) and checks the game is closed;
# - Backs up any pre-existing d3d11.dll (ReShade or another mod) as d3d11.dll.before-coop;
# - Copies d3d11.dll (the mod) and writes coop.ini into Binaries\Win32.
# Run desinstaller.ps1 to revert everything cleanly. No save files or game settings are modified.
param(
    [Parameter(Mandatory)][ValidateSet('steam', 'host', 'hote', 'client')][string]$Role,
    [int]$Port = 7777,
    [Alias('Hote')][string]$Server = '',
    [Alias('Ami')][string]$Friend = '',
    [Alias('Jeu')][string]$Game = ''
)
$ErrorActionPreference = 'Stop'
$ExpectedExe = 'C20A42529C4181B1D10EED416D9847A823F9453DD267CA478EFB3A10014A0E77'
$Here = Split-Path -Parent $MyInvocation.MyCommand.Path

function Find-Game {
    $steam = (Get-ItemProperty 'HKCU:\Software\Valve\Steam' -ErrorAction SilentlyContinue).SteamPath
    $libs = @()
    if ($steam) {
        $libs += $steam
        $vdf = Join-Path $steam 'steamapps\libraryfolders.vdf'
        if (Test-Path $vdf) {
            $libs += Select-String -Path $vdf -Pattern '"path"\s+"([^"]+)"' | ForEach-Object { $_.Matches[0].Groups[1].Value -replace '\\\\', '\' }
        }
    }
    $libs += 'C:\Program Files (x86)\Steam'
    foreach ($b in $libs | Select-Object -Unique) {
        $d = Join-Path $b 'steamapps\common\BioShock Infinite'
        if (Test-Path (Join-Path $d 'Binaries\Win32\BioShockInfinite.exe')) { return $d }
    }
    return $null
}

if (-not $Game) { $Game = Find-Game }
if (-not $Game -or -not (Test-Path (Join-Path $Game 'Binaries\Win32\BioShockInfinite.exe'))) {
    throw "BioShock Infinite folder not found. Re-run with -Game `"<game folder>`"."
}
$Bin = Join-Path $Game 'Binaries\Win32'
$Exe = Join-Path $Bin 'BioShockInfinite.exe'
Write-Host "Game: $Game"

if (Get-Process BioShockInfinite -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $Exe }) {
    throw 'Close BioShock Infinite before installing.'
}
$h = (Get-FileHash $Exe -Algorithm SHA256).Hash
if ($h -ne $ExpectedExe) {
    throw "Game binary hash mismatch ($h). This mod targets the current Steam build (10404041)."
}
if ($Role -eq 'hote') { $Role = 'host' }
if ($Role -eq 'client' -and -not $Server) { throw 'Client mode requires host address via -Server <ip>[:port].' }
$Account = (Get-ItemProperty 'HKCU:\Software\Valve\Steam\ActiveProcess' -ErrorAction SilentlyContinue).ActiveUser
if ($Account) { Write-Host ("Your SteamID64 (share with your partner): {0}" -f (76561197960265728 + [int64]$Account)) }
if ($Role -eq 'steam' -and $Friend -notmatch '^7656\d{13}$') {
    throw 'Steam mode requires your partner SteamID64 via -Friend 7656119xxxxxxxxxx (17 digits).'
}

$Dll = Join-Path $Bin 'd3d11.dll'
$Marker = Join-Path $Bin 'coop_installe.txt'
$Backup = Join-Path $Bin 'd3d11.dll.before-coop'
$Source = Join-Path $Here 'd3d11.dll'
if (-not (Test-Path $Source)) { throw "Mod d3d11.dll not found next to script ($Source)." }

if ((Test-Path $Dll) -and -not (Test-Path $Marker)) {
    if (Test-Path $Backup) { throw "$Backup already exists: uninstall first or move that file manually." }
    Move-Item $Dll $Backup
    Write-Host "Existing d3d11.dll backed up to: $Backup"
}
if (Test-Path $Dll) { Remove-Item $Dll }
Copy-Item $Source $Dll
$SubSrc = Join-Path $Here 'thai_subtitles.tsv'
$SubDst = Join-Path $Bin 'thai_subtitles.tsv'
if (Test-Path $SubSrc) { Copy-Item $SubSrc $SubDst -Force }
Set-Content -Path $Marker -Encoding UTF8 -Value ("BioShock Infinite Co-op installed on {0}`r`nd3d11.dll {1}" -f (Get-Date -Format s), (Get-FileHash $Dll).Hash)

$Ini = Join-Path $Bin 'coop.ini'
if ($Role -eq 'steam') {
    $text = "[coop]`r`nrole=steam`r`nfriend=$Friend`r`n"
} elseif ($Role -eq 'host') {
    $text = "[coop]`r`nrole=host`r`nport=$Port`r`n"
} else {
    if ($Server -notmatch ':\d+$') { $Server = "${Server}:$Port" }
    $text = "[coop]`r`nrole=client`r`nhost=$Server`r`n"
}
Set-Content -Path $Ini -Encoding ASCII -Value $text
Write-Host "Installed ($Role). Config: $Ini"
if ($Role -eq 'host') {
    Write-Host "Make sure your partner can reach this PC on UDP port $Port (Radmin VPN / ZeroTier / Tailscale, or port forward)."
    Write-Host "On first launch, allow BioShock Infinite through Windows Firewall if prompted."
}
