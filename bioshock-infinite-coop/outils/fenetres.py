"""Place les fenêtres des copies de test côte à côte (copie 0 à gauche, copie 1 à droite, etc.), sans voler le focus.

    python -I outils/fenetres.py

Les copies sont reconnues par leur ligne de commande (-coopinstance=<i>) ; les fenêtres sont réparties sur la largeur
de l'écran principal, alignées en haut. Une copie lancée réduite (gamepool, window minimized) est rouverte sans
activation : elle ne passe pas devant la fenêtre où travaille le joueur.
"""
import ctypes
import ctypes.wintypes as wt
import subprocess

user32 = ctypes.windll.user32
SWP_NOSIZE, SWP_NOZORDER, SWP_NOACTIVATE = 0x0001, 0x0004, 0x0010
SW_SHOWNOACTIVATE = 4


def copies_en_cours():
    """{pid: numéro de copie} des BioShockInfinite.exe lancés avec -coopinstance=."""
    sortie = subprocess.run(['powershell', '-NoProfile', '-Command',
                             "Get-CimInstance Win32_Process -Filter \"Name='BioShockInfinite.exe'\" | "
                             "ForEach-Object { \"$($_.ProcessId) $($_.CommandLine)\" }"],
                            capture_output=True, text=True).stdout
    res = {}
    for ligne in sortie.splitlines():
        pid, _, cmd = ligne.strip().partition(' ')
        if '-coopinstance=' in cmd and pid.isdigit():
            res[int(pid)] = int(cmd.split('-coopinstance=')[1].split()[0])
    return res


def fenetres(pids):
    """{pid: hwnd} de la plus grande fenêtre visible de chaque processus."""
    trouve = {}
    PROC = ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)

    def rappel(h, _):
        pid = wt.DWORD()
        user32.GetWindowThreadProcessId(h, ctypes.byref(pid))
        if pid.value in pids and user32.IsWindowVisible(h):
            r = wt.RECT()
            user32.GetWindowRect(h, ctypes.byref(r))
            aire = (r.right - r.left) * (r.bottom - r.top)
            if aire > trouve.get(pid.value, (0, 0))[1]:
                trouve[pid.value] = (h, aire)
        return True

    user32.EnumWindows(PROC(rappel), 0)
    return {p: h for p, (h, _) in trouve.items()}


def ranger():
    copies = copies_en_cours()
    h = fenetres(set(copies))
    largeur = user32.GetSystemMetrics(0)
    n = max(len(h), 1)
    for pid, hwnd in sorted(h.items(), key=lambda x: copies[x[0]]):
        i = copies[pid]
        if user32.IsIconic(hwnd):
            user32.ShowWindow(hwnd, SW_SHOWNOACTIVATE)
        user32.SetWindowPos(hwnd, None, (largeur // n) * sorted(copies[p] for p in h).index(i), 0, 0, 0,
                            SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE)
        print(f'copie {i} (pid {pid}) placée')


if __name__ == '__main__':
    ranger()
