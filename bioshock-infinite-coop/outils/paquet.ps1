# Builds the player package: local\paquet\BioShockInfiniteCoop\ and BioShockInfiniteCoop.zip.
#   powershell -ExecutionPolicy Bypass -File outils\paquet.ps1
$ErrorActionPreference = 'Stop'
$Depot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
& (Join-Path $Depot 'sonde\compiler.bat')
if ($LASTEXITCODE) { throw 'build failed' }
$Sortie = Join-Path $Depot 'local\paquet'
$Dossier = Join-Path $Sortie 'BioShockInfiniteCoop'
if (Test-Path $Dossier) { Remove-Item $Dossier -Recurse -Force }
New-Item -ItemType Directory -Force $Dossier | Out-Null
Copy-Item (Join-Path $Depot 'sonde\build\joueur\d3d11.dll') $Dossier
Copy-Item (Join-Path $Depot 'joueurs\*') $Dossier
$Zip = Join-Path $Sortie 'BioShockInfiniteCoop.zip'
if (Test-Path $Zip) { Remove-Item $Zip }
Compress-Archive -Path $Dossier -DestinationPath $Zip
Get-ChildItem $Dossier | Select-Object Name, Length | Format-Table -AutoSize
Write-Host "package: $Zip"
