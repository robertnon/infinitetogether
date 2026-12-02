"""Relance UNE copie de test (l'autre continue) : pour essayer un partenaire qui relance son jeu.

    python -I outils/relancer_une.py <copie>

1. Le processus de la copie (repéré par le chemin de son exécutable, sous les copies de test : jamais le jeu du joueur)
   est arrêté.
2. La copie est relancée avec la même ligne de commande que gamepool (gamepool_bi_menu.json), sans prendre le premier
   plan, puis « Continuer » dans le menu (outils/continuer.py) et fenêtres rangées.
Une copie lancée ainsi n'est pas connue de gamepool : outils/relancer.py l'arrête quand même (voir arreter_copies).
"""
import ctypes
import json
import os
import subprocess
import sys
import time

ICI = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, ICI)
import continuer  # noqa: E402
import demarrer  # noqa: E402
import fenetres  # noqa: E402


def processus_des_copies():
    """{pid: chemin de l'exécutable} des BioShockInfinite.exe lancés depuis les copies de test."""
    r = subprocess.run(['powershell', '-NoProfile', '-Command',
                        "Get-CimInstance Win32_Process -Filter \"Name='BioShockInfinite.exe'\" | "
                        "Select-Object ProcessId, ExecutablePath | ConvertTo-Json"], capture_output=True, text=True)
    sortie = json.loads(r.stdout or '[]')
    if isinstance(sortie, dict):
        sortie = [sortie]
    racine = os.path.normcase(os.path.abspath(demarrer.COPIES)) + os.sep
    return {p['ProcessId']: p['ExecutablePath'] for p in sortie
            if p.get('ExecutablePath') and os.path.normcase(p['ExecutablePath']).startswith(racine)}


def attendre_fin(pid, delai=30.0):
    """Attend que le processus soit vraiment fini (sa poignée signalée), pas seulement absent de la liste. Un jeu tué
    garde son tube un moment : relancé trop tôt, le nouveau n'avait pas de sonde (verrou de tube_par_copie.h) et les
    essais parlaient encore à l'ancien (essai_relance, 2026-11-13)."""
    k32 = ctypes.windll.kernel32
    h = k32.OpenProcess(0x00100000, False, pid)  # SYNCHRONIZE
    if not h:
        return True  # déjà fini
    try:
        return k32.WaitForSingleObject(h, int(delai * 1000)) == 0
    finally:
        k32.CloseHandle(h)


def arreter(i=None):
    """Arrête la copie i (toutes si None) ; rend le nombre de processus arrêtés."""
    n = 0
    tues = []
    for pid, chemin in processus_des_copies().items():
        relatif = os.path.relpath(chemin, demarrer.COPIES).split(os.sep)
        if i is None or relatif[0] == str(i):
            subprocess.run(['taskkill', '/PID', str(pid), '/F'], capture_output=True)
            tues.append(pid)
            n += 1
    for pid in tues:
        if not attendre_fin(pid):
            print(f'processus {pid} toujours là 30 s après taskkill', flush=True)
    for _ in range(40):
        if not any(i is None or os.path.relpath(c, demarrer.COPIES).split(os.sep)[0] == str(i)
                   for c in processus_des_copies().values()):
            break
        time.sleep(0.25)
    return n


def lancer(i):
    with open(demarrer.CONFIG_MENU, encoding='utf-8') as f:
        cfg = json.load(f)['launch']
    dossier = os.path.join(demarrer.COPIES, str(i))
    exe = os.path.join(dossier, *cfg['exe'].split('/'))
    args = [a.replace('{i}', str(i)) for a in cfg['args']]
    si = subprocess.STARTUPINFO()
    si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    si.wShowWindow = 4  # SW_SHOWNOACTIVATE
    subprocess.Popen([exe, *args], cwd=os.path.dirname(exe), startupinfo=si,
                     creationflags=subprocess.DETACHED_PROCESS | subprocess.CREATE_NEW_PROCESS_GROUP,
                     stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def main():
    i = int(sys.argv[1])
    t0 = time.time()
    print(f'copie {i} : {arreter(i)} processus arrêté(s)', flush=True)
    lancer(i)
    time.sleep(3)
    fenetres.ranger()
    e = continuer.continuer(i)
    fenetres.ranger()
    print(f'copie {i} relancée en {time.time() - t0:.1f} s, monde {e["monde"]}')


if __name__ == '__main__':
    main()
