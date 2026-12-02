"""Tourelle détruite dans une copie : éteinte dans l'autre (2026-11-03, paquets v21).

    python -I outils/essai_tourelle.py [--deja] [--depuis 1]

Sauvegarde TWN3 (gare, tourelle XTurret_0), deux copies (relancées, sauf --deja). Dans la copie --depuis (0 par
défaut : l'hôte), le joueur, invincible, est posé à 9 m de la tourelle et lui tire dessus (pistolet, vie de la tourelle
abaissée à 60 pour aller vite) jusqu'à la détruire (vraie destruction : épave, état 6).
1. Détruite dans cette copie (CurrentHealth <= 0) en 10 s.
2. Dans l'autre copie : vie à 0 en 3 s, et la ligne « tourelle … éteinte ici » au journal.
3. Dans l'autre copie, joueur vulnérable posé devant elle 4 s : aucune cible, aucune rafale, aucun dégât de la tourelle.
Écrit local/essais/<date>_tourelle/resultat.json ; code de sortie 0 si tout passe et que les fichiers du joueur n'ont
pas changé.
"""
import datetime
import json
import math
import os
import sys
import time

ICI = os.path.dirname(os.path.abspath(__file__))
DEPOT = os.path.dirname(ICI)
sys.path.insert(0, ICI)
import copies  # noqa: E402
import essai_cible  # noqa: E402
import essai_coop  # noqa: E402
import essai_pilote  # noqa: E402

T = 'S_TWN_Station_Game.TheWorld.PersistentLevel.XTurret_0'


def joueur(s):
    pc = s('etat')['controleur']
    return pc, s(f'lire {pc} Pawn')['Pawn']


def devant(s, pc, j, recul):
    """Joueur posé à recul unités de la tourelle (au sud), regard sur elle."""
    P = essai_pilote.position(s, T)
    s(f'ecrire {j} XPrivateLocalLocation {P[0]:.0f},{P[1] - recul:.0f},{P[2] - 60:.0f}')
    time.sleep(0.8)
    J = essai_pilote.position(s, j)
    lacet = int(math.atan2(P[1] - J[1], P[0] - J[0]) * 32768 / math.pi) & 0xFFFF
    tangage = int(math.atan2(P[2] + 40 - (J[2] + 60), math.hypot(P[0] - J[0], P[1] - J[1])) * 32768 / math.pi) & 0xFFFF
    s(f'ecrire {pc} XPrivateLocalRotation {tangage},{lacet},0')


def main():
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    depuis = int(sys.argv[sys.argv.index('--depuis') + 1]) if '--depuis' in sys.argv else 0
    autre = 1 - depuis
    sortie = os.path.join(DEPOT, 'local', 'essais', datetime.datetime.now().strftime('%Y%m%d_%H%M%S') + '_tourelle')
    os.makedirs(sortie, exist_ok=True)
    avant = essai_coop.empreintes()
    resultat = {'essais': [], 'depuis': depuis}

    def noter(nom, ok, detail):
        resultat['essais'].append({'nom': nom, 'ok': bool(ok), 'detail': detail})
        print(f'{nom:34s} {"OK" if ok else "ÉCHEC":6s} {detail}', flush=True)

    if '--deja' not in sys.argv and not essai_cible.outil('relancer.py', 'TWN3'):
        noter('relance TWN3', False, 'copies pas en jeu')
    try:
        sd, sa = copies.sonde(depuis), copies.sonde(autre)
        time.sleep(5)
        n = len(essai_coop.journal(autre).splitlines())
        # 1. détruite dans la copie « depuis »
        pc, j = joueur(sd)
        sd(f'ecrire {pc} bGodMode 1')
        sd(f'ecrire {T} CurrentHealth 60')
        devant(sd, pc, j, 900)
        w = sd(f'lire {j} CurrentRHWeapon')['CurrentRHWeapon']
        fin = time.time() + 10
        while time.time() < fin and sd(f'lire {T} CurrentHealth')['CurrentHealth'] > 0:
            devant(sd, pc, j, 900)
            sd(f'appeler {w} StartFire 0')
            time.sleep(0.15)
            sd(f'appeler {w} StopFire 0')
            time.sleep(0.3)
        vie = sd(f'lire {T} CurrentHealth')['CurrentHealth']
        noter(f'détruite (copie {depuis})', vie <= 0, f'vie {vie:.0f}, état {sd(f"lire {T} ReplicatedTurretState")["ReplicatedTurretState"]}')
        sd(f'ecrire {pc} bGodMode 0')
        # 2. éteinte dans l'autre
        t0 = time.time()
        while time.time() - t0 < 3 and sa(f'lire {T} CurrentHealth')['CurrentHealth'] > 0:
            time.sleep(0.2)
        vie = sa(f'lire {T} CurrentHealth')['CurrentHealth']
        lignes = [l for l in essai_coop.journal(autre).splitlines()[n:] if 'éteinte ici' in l]
        noter(f'éteinte (copie {autre})', vie <= 0 and lignes, f'vie {vie:.0f} en {time.time() - t0:.1f} s, {len(lignes)} ligne(s) au journal')
        # 3. ne tire plus sur le joueur de l'autre copie
        pca, ja = joueur(sa)
        sa(f'ecrire {T} bFiringEnabled 1')
        devant(sa, pca, ja, 900)
        sa(f'ecrire {ja} LastDamager None')
        vus = set()
        for _ in range(13):
            vus.add((sa(f'lire {T} TargetToFireAt')['TargetToFireAt'], sa(f'lire {T} ReplicatedBurstShots')['ReplicatedBurstShots']))
            time.sleep(0.3)
        par = sa(f'lire {ja} LastDamager')['LastDamager']
        noter('ne tire plus', vus == {('None', 0)} and 'XTurret' not in par, f'cibles et rafales vues {sorted(vus)}, dernier coup reçu de {par}')
        copies.bp.capturer(sa, os.path.join(sortie, f'tourelle_copie{autre}.png'))
        copies.bp.capturer(sd, os.path.join(sortie, f'tourelle_copie{depuis}.png'))
    except Exception as e:  # noqa: BLE001
        noter('exception', False, repr(e))
    finally:
        apres = essai_coop.empreintes()
        changes = sorted(f for f in set(avant) | set(apres) if avant.get(f) != apres.get(f))
        resultat['fichiers_du_joueur_changes'] = changes
        resultat['resultat'] = 'OK' if not changes and resultat['essais'] and all(
            x['ok'] for x in resultat['essais']) else 'ECHEC'
        with open(os.path.join(sortie, 'resultat.json'), 'w', encoding='utf-8') as f:
            json.dump(resultat, f, indent=1, ensure_ascii=False)
        print(resultat['resultat'])
        print('sortie :', sortie)
    sys.exit(0 if resultat['resultat'] == 'OK' else 1)


if __name__ == '__main__':
    main()
