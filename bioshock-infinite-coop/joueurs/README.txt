BioShock Infinite Co-op - v0.16 (packets v35)
==========================================

Features
--------
- Real-time partner Booker visible in your world (30 Hz network sync, 120 Hz smooth interpolation),
  overhead player nameplate with distance, full walking/running/crouching/jumping/aiming/Sky-Line
  animations, weapons, Vigors, muzzle flashes, tracers, and bullet impacts.
- Shared AI enemies (Host-authoritative AI movement, firing, damage, shields, deaths, turrets,
  and Possession), with optional Friendly Fire and Partner Collisions toggles.
- Story & World Sync (Phase 3):
  - Doors, locks, switches, lockpicks, and Tears sync both ways.
  - Loot containers and money/lockpick pickups share cleanly between both players.
  - Sublevel streaming and RemoteEvents sync from Host to Client.
  - Safe against first-person cutscenes, plus an "Unstick Cutscene / Camera" button & F8 Warp.

Requirements
------------
- BioShock Infinite on Steam (current build 10404041).
- Same mod version (d3d11.dll) on both PCs.
- Two PCs and two Steam accounts owning the game.

Quick Install (Drag & Drop + In-Game Menu F9 / Insert)
------------------------------------------------------
1. Copy d3d11.dll into:
     <BioShock Infinite folder>\Binaries\Win32\
   (right next to BioShockInfinite.exe).
2. Launch the game. Press F9 or Insert at any time to open the Co-op overlay:
   - Enter "Your Name" (defaults to your Steam name).
   - Host (Radmin / LAN): shows your Radmin VPN IP (26.x.x.x) with "Copy IP". Click "Start Hosting".
   - Join (Client): enter the Host's Radmin IP (default UDP port 7777) and click "Connect".
   - Steam P2P: shows your SteamID64. Enter your friend's SteamID64 and click "Connect".
   - Check "Save settings to coop.ini" to auto-connect on future launches.

Or Install via PowerShell
-------------------------
Close the game first, open a terminal in this folder, and run:
- Host (Radmin / LAN):
    powershell -ExecutionPolicy Bypass -File installer.ps1 -Role host
- Client:
    powershell -ExecutionPolicy Bypass -File installer.ps1 -Role client -Server 26.12.34.56
- Steam P2P:
    powershell -ExecutionPolicy Bypass -File installer.ps1 -Role steam -Friend 7656119xxxxxxxxxx

To uninstall, run desinstaller.ps1 (or simply delete d3d11.dll, coop.ini, coop.log).

Playing Together
----------------
1. Launch BioShock Infinite through Steam on both PCs.
2. Start a New Game or load a save at the same chapter on both PCs (saves are local per player).
3. Wait a few seconds after loading for your partner's Booker to spawn.
4. Useful shortcuts:
   - F9 / Insert: Open or close the Co-op overlay menu.
   - F8 (or "Warp to Partner" in overlay / pause menu): Teleport next to your partner and clear
     any stuck camera/cutscene lock.
   - ESC -> MULTIPLAYER: Toggle Partner Collisions, Friendly Fire, Pause on Alt-Tab, Unlimited
     Vigors, or Warp to Partner.
