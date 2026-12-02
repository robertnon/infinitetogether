"""Tourelle possédée dans une copie : recopiée dans l'autre (2026-11-03, paquets v22).

    python -I outils/essai_possession.py [--deja] [--depuis 1]

Sauvegarde TWN3 (gare, tourelle XTurret_0), deux copies (relancées, sauf --deja). Vie de la tourelle mise à 100000 des
deux côtés (les ennemis la visent une fois possédée). Dans la copie --depuis (0 par défaut : l'hôte), le joueur,
invincible, prend Possession en main (NextPlasmid) et la lance sur la tourelle, à 9 m ; là, la tourelle est ensuite
rendue muette (bFiringEnabled 0) : seule la tourelle recopiée peut toucher. Un ennemi (XHuman_3) est posé, chez l'hôte,
derrière la tourelle, à l'écart des tirs des autres ennemis sur le joueur, pendant toute la possession.
1. Possédée dans la copie « depuis » (MesmerizedByPawn) en 5 s.
2. Dans l'autre : même faction en 2 s, et la ligne « possédée chez le partenaire » au journal.
3. Dans l'autre, pendant la possession : la tourelle ne vise ni le joueur ni la marionnette.
4. Ses balles ne blessent pas : l'ennemi posé ne perd rien dans la copie « depuis » (où sa tourelle est muette), et
   l'autre a annulé au moins une touche (« N touches sans effet ici »).
5. À la fin de la possession (~21 s) : faction d'origine rendue dans l'autre en 2 s.
Écrit local/essais/<date>_possession/resultat.json ; code de sortie 0 si tout passe et que les fichiers du joueur
n'ont pas changé.
"""
import datetime
import json
import os
import re
import shutil
import sys
import time

ICI = os.path.dirname(os.path.abspath(__file__))
DEPOT = os.path.dirname(ICI)
sys.path.insert(0, ICI)
import copies  # noqa: E402
import essai_cible  # noqa: E402
import essai_coop  # noqa: E402
import essai_pilote  # noqa: E402
import essai_tourelle  # noqa: E402

T = essai_tourelle.T
P = 'Master_P.TheWorld.PersistentLevel'
CIBLE = f'{P}.XHuman_3'


def prendre_possession(s, j):
    """Possession (gabarit Plasmid_Enrage*) en main gauche ; rend l'arme, ou None."""
    for _ in range(8):
        g = s(f'lire {j} CurrentLHWeapon')['CurrentLHWeapon']
        if g != 'None' and 'Enrage' in s(f'lire {g} ObjectArchetype')['ObjectArchetype']:
            return g
        inv = s(f'lire {j} InvManager')['InvManager']
        s(f'appeler {inv} NextPlasmid')
        time.sleep(1.5)
    return None


def main():
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    depuis = int(sys.argv[sys.argv.index('--depuis') + 1]) if '--depuis' in sys.argv else 0
    autre = 1 - depuis
    sortie = os.path.join(DEPOT, 'local', 'essais', datetime.datetime.now().strftime('%Y%m%d_%H%M%S') + '_possession')
    os.makedirs(sortie, exist_ok=True)
    avant = essai_coop.empreintes()
    resultat = {'essais': [], 'depuis': depuis}

    def noter(nom, ok, detail):
        resultat['essais'].append({'nom': nom, 'ok': bool(ok), 'detail': detail})
        print(f'{nom:34s} {"OK" if ok else "ÉCHEC":6s} {detail}', flush=True)

    if '--deja' not in sys.argv and not essai_cible.outil('relancer.py', 'TWN3'):
        noter('relance TWN3', False, 'copies pas en jeu')
    pc = None
    try:
        sd, sa, s0 = copies.sonde(depuis), copies.sonde(autre), copies.sonde(0)
        time.sleep(4)
        n = len(essai_coop.journal(autre).splitlines())
        for s in (sd, sa):
            s(f'ecrire {T} CurrentHealth 100000')
        pc, j = essai_tourelle.joueur(sd)
        pca, ja = essai_tourelle.joueur(sa)
        sd(f'ecrire {pc} bGodMode 1')
        g = prendre_possession(sd, j)
        if not g:
            raise RuntimeError('Possession introuvable dans les toniques')
        essai_tourelle.devant(sd, pc, j, 900)
        # 1. possédée dans la copie « depuis »
        sd(f'appeler {g} StartFire 0')
        time.sleep(0.6)
        sd(f'appeler {g} StopFire 0')
        t0 = time.time()
        while time.time() - t0 < 5 and sd(f'lire {T} MesmerizedByPawn')['MesmerizedByPawn'] == 'None':
            time.sleep(0.1)
        faction = sd(f'lire {T} FactionID')['FactionID']
        par = sd(f'lire {T} MesmerizedByPawn')['MesmerizedByPawn']
        noter(f'possédée (copie {depuis})', par != 'None', f'par {par.split(".")[-1]}, faction {faction}, en {time.time() - t0:.1f} s')
        sd(f'ecrire {T} bFiringEnabled 0')
        # 2. recopiée dans l'autre
        t1 = time.time()
        while time.time() - t1 < 2 and sa(f'lire {T} FactionID')['FactionID'] != faction:
            time.sleep(0.1)
        fa = sa(f'lire {T} FactionID')['FactionID']
        time.sleep(0.3)
        lignes = [l for l in essai_coop.journal(autre).splitlines()[n:] if 'possédée chez le partenaire' in l]
        noter(f'recopiée (copie {autre})', fa == faction and lignes, f'faction {fa} en {time.time() - t1:.1f} s, {len(lignes)} ligne(s) au journal')
        # 3. et 4. pendant la possession : cibles de l'autre, ennemi posé derrière la tourelle
        Pt = essai_pilote.position(s0, T)
        vie_avant = sd(f'lire {CIBLE} XHealth')['XHealth']
        cibles = set()
        capture = False
        pertes, vie = [], vie_avant  # (secondes depuis la possession, vie) à chaque perte, copie « depuis »
        while sd(f'lire {T} MesmerizedByPawn')['MesmerizedByPawn'] != 'None' and time.time() - t0 < 40:
            cibles.add(sa(f'lire {T} TargetToFireAt')['TargetToFireAt'])
            # posé derrière la tourelle pendant toute la possession (le 7/11 : 15 s seulement ; ensuite libre dans le
            # combat, il a perdu 15 points deux fois en série complète sur une douzaine, jamais seul en 9 essais)
            s0(f'ecrire {CIBLE} XPrivateLocalLocation {Pt[0] + 150:.0f},{Pt[1] + 450:.0f},{Pt[2] - 40:.0f}')
            v = sd(f'lire {CIBLE} XHealth')['XHealth']
            if v < vie - 0.5:
                pertes.append((round(time.time() - t0, 1), round(v)))
            vie = v
            if not capture and time.time() - t0 > 8:
                capture = True
                copies.bp.capturer(sa, os.path.join(sortie, f'possession_copie{autre}.png'))
            time.sleep(0.3)
        duree = time.time() - t0
        vie_apres = sd(f'lire {CIBLE} XHealth')['XHealth']
        joueurs = {ja, sa('lire pc Pawn')['Pawn']}
        marionnettes = {c for c in cibles if 'XHuman' not in c and c != 'None'}
        noter('ne vise pas les joueurs', not (cibles & joueurs) and not marionnettes,
              f'cibles {sorted(c.split(".")[-1] for c in cibles)}')
        # 5. fin : faction rendue
        t2 = time.time()
        while time.time() - t2 < 2 and sa(f'lire {T} FactionID')['FactionID'] == faction:
            time.sleep(0.1)
        fa = sa(f'lire {T} FactionID')['FactionID']
        time.sleep(0.3)
        # la ligne de fin de la recopie (« faction N rendue (...; K touches sans effet ici) ») : pas n'importe quelle
        # ligne avec « rendue » (le 11/11 : une autre ligne lue, 0 touche annulée affichée pour 80 au journal)
        fin = [l for l in essai_coop.journal(autre).splitlines()[n:] if 'touches sans effet' in l]
        annulees = int(m.group(1)) if fin and (m := re.search(r'(\d+) touches sans effet', fin[-1])) else 0
        noter('sans dégâts', vie_apres >= vie_avant - 0.5 and annulees >= 1,
              f'ennemi posé : {vie_avant:.0f} -> {vie_apres:.0f} (copie {depuis}{f", pertes {pertes}" if pertes else ""}), '
              f'{annulees} touche(s) annulée(s) (copie {autre})')
        noter(f'rendue (copie {autre})', fa != faction and fin,
              f'possession de {duree:.0f} s ; faction {fa} en {time.time() - t2:.1f} s : {fin[-1].split(": ", 1)[-1] if fin else "pas de ligne"}')
        sd(f'ecrire {T} bFiringEnabled 1')
    except Exception as e:  # noqa: BLE001
        noter('exception', False, repr(e))
    finally:
        if pc:
            try:
                copies.sonde(depuis)(f'ecrire {pc} bGodMode 0')
            except Exception:  # noqa: BLE001
                pass
        for i in (0, 1):  # journaux gardés (le 11/11 : une possession sans aucune touche annulée, cause à chercher)
            src = os.path.join(essai_coop.COPIES, str(i), 'Binaries', 'Win32', 'coop.log')
            if os.path.exists(src):
                shutil.copy(src, os.path.join(sortie, f'copie{i}_coop.log'))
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
