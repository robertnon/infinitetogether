# Uninstalls BioShock Infinite Co-op: removes mod d3d11.dll and coop.ini, restores original d3d11.dll if backed up.
#
#   powershell -ExecutionPolicy Bypass -File desinstaller.ps1 [-Game "<game folder>"]
param([Alias('Jeu')][string]$Game = '')
$ErrorActionPreference = 'Stop'
if (-not $Game) {
    $steam = (Get-ItemProperty 'HKCU:\Software\Valve\Steam' -ErrorAction SilentlyContinue).SteamPath
    foreach ($b in @($steam, 'C:\Program Files (x86)\Steam')) {
        if ($b -and (Test-Path (Join-Path $b 'steamapps\common\BioShock Infinite\Binaries\Win32'))) {
            $Game = Join-Path $b 'steamapps\common\BioShock Infinite'; break
        }
    }
}
$Bin = Join-Path $Game 'Binaries\Win32'
if (-not (Test-Path (Join-Path $Bin 'coop_installe.txt'))) { throw "Mod is not installed in $Game." }
if (Get-Process BioShockInfinite -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq (Join-Path $Bin 'BioShockInfinite.exe') }) {
    throw 'Close BioShock Infinite before uninstalling.'
}
foreach ($f in 'd3d11.dll', 'thai_subtitles.tsv', 'coop.ini', 'coop.log', 'coop_installe.txt') {
    $p = Join-Path $Bin $f
    if (Test-Path $p) { Remove-Item $p }
}
foreach ($bakName in 'd3d11.dll.before-coop', 'd3d11.dll.avant-coop') {
    $Backup = Join-Path $Bin $bakName
    if (Test-Path $Backup) {
        Move-Item $Backup (Join-Path $Bin 'd3d11.dll')
        Write-Host 'Original d3d11.dll restored.'
        break
    }
}
Write-Host "Uninstalled from $Game."
