"""Battleship Bay (sauvegarde BW2) : fait apparaître les marionnettes.

    python -I outils/vers_ponton.py

À Battleship Bay, le modèle de la marionnette (Arc_ActorBase.XIdleActor, figurant du jeu) n'est chargé qu'avec les
passants de la promenade : les deux joueurs sont avancés d'environ 1 000 unités vers elle (pose écrite par le tube,
en 4 s), puis on attend dans coop.log la création de la marionnette dans chaque copie (jusqu'à 5 min).
"""
import os
import sys
import time

ICI = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, ICI)
import copies  # noqa: E402
import essai_coop  # noqa: E402

# points d'arrivée sur la promenade (section 0), un par copie, assez loin l'un de l'autre pour que la marionnette ne
# soit pas cachée (elle l'est à moins de 40 unités)
CIBLES = {0: (63447.0, -300.0), 1: (63447.0, -584.0)}


def avancer():
    poses = {}
    for i in (0, 1):
        s = copies.sonde(i)
        p = s('lire pc Pawn')['Pawn']
        poses[i] = (s, p, s(f'lire {p} XPrivateLocalLocation')['XPrivateLocalLocation'])
    for k in range(41):
        for i, (s, p, L) in poses.items():
            x1, y1 = CIBLES[i]
            t = k / 40
            s(f'ecrire {p} XPrivateLocalLocation {L["X"] + (x1 - L["X"]) * t:.1f},{L["Y"] + (y1 - L["Y"]) * t:.1f},{L["Z"]}')
        time.sleep(0.1)


def marionnettes(delai=300.0):
    """Avance les joueurs puis attend les deux marionnettes ; rend le temps d'attente (s), ou None."""
    avancer()
    debut = time.time()
    while time.time() - debut < delai:
        if essai_coop.marionnette_de(0) and essai_coop.marionnette_de(1):
            return round(time.time() - debut, 1)
        time.sleep(2)
    return None


if __name__ == '__main__':
    t = marionnettes()
    print(f'marionnettes là après {t} s' if t is not None else 'marionnettes absentes après 5 min')
    sys.exit(0 if t is not None else 1)
