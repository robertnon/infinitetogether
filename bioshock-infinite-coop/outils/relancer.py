"""Relance les copies de test avec les DLL fraîchement compilées, sur une sauvegarde du joueur, jusqu'en jeu.

    python -I outils/relancer.py [sauvegarde] [n]      # BW2 et 2 par défaut

1. Arrêt des copies (gamepool down).
2. sonde/build/d3d11.dll et dinput8.dll déposées dans chaque copie (gamepool ne les recopie pas : sans cette étape,
   une copie relancée tourne avec l'ancienne version).
3. demarrer.demarrer : sauvegarde copiée, copies lancées sans prendre le premier plan (-coopsansfocus), son coupé
   (-coopmuet), fenêtres côte à côte, « Continuer » dans le menu.
Durées de chaque étape affichées à la fin.
"""
import os
import shutil
import sys
import time

ICI = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, ICI)
import demarrer  # noqa: E402
import relancer_une  # noqa: E402

BUILD = os.path.join(os.path.dirname(ICI), 'sonde', 'build')
DLL = ('d3d11.dll', 'dinput8.dll')


def deposer(n):
    for i in range(n):
        dossier = os.path.join(demarrer.COPIES, str(i), 'Binaries', 'Win32')
        for nom in DLL:
            shutil.copy(os.path.join(BUILD, nom), os.path.join(dossier, nom))


def main():
    args = sys.argv[1:]
    sauvegarde = args[0] if args else 'BW2'
    n = int(args[1]) if len(args) > 1 else 2
    t0 = time.time()
    print(demarrer.gamepool('down')[1].splitlines()[-1:], flush=True)
    # copies relancées une à une (relancer_une.py) : gamepool ne les connaît pas
    restes = relancer_une.arreter()
    if restes:
        print(f'{restes} copie(s) lancée(s) hors de gamepool arrêtée(s)', flush=True)
    # les processus mettent un instant à libérer leurs DLL
    for essai in range(20):
        try:
            deposer(n)
            break
        except PermissionError:
            time.sleep(0.5)
    else:
        raise SystemExit('DLL encore utilisées par une copie')
    t1 = time.time()
    res = demarrer.demarrer(sauvegarde, n)
    print(res)
    print(f'arrêt et DLL {t1 - t0:.1f} s, lancement jusqu\'en jeu {time.time() - t1:.1f} s, total {time.time() - t0:.1f} s')
    sys.exit(0 if all(v == 'Master_P' for v in res.values()) else 1)


if __name__ == '__main__':
    main()
