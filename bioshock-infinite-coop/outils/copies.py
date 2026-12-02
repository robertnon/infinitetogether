"""Pilotage des copies de test par leur tube bi_sonde (\\\\.\\pipe\\bi_sonde_<i>).

S'appuie sur pipeline/bi_pilote.py du kit de modding (classe Sonde, attendre_etat, aller...).

    python -I outils/copies.py 0 etat
    python -I outils/copies.py 1 "lire pc Pawn"
"""
import os
import sys
import threading

KIT = r'C:\coffre\bioshock-infinite-mods\pipeline'
sys.path.insert(0, KIT)
import bi_pilote as bp  # noqa: E402

TUBE_BASE = bp.TUBE
_VERROU = threading.Lock()  # bp.TUBE est global : deux fils qui se connectent en même temps se mélangeraient


def sonde(i, delai=30.0):
    """Connexion au tube de la copie i."""
    with _VERROU:
        bp.TUBE = f'{TUBE_BASE}_{i}'
        try:
            return bp.Sonde(delai)
        finally:
            bp.TUBE = TUBE_BASE


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    s = sonde(int(sys.argv[1]), 5.0)
    for c in sys.argv[2:]:
        print(s.brut(c))


if __name__ == '__main__':
    main()
