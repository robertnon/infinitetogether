"""Marche des ennemis sans cerveau chez le client comme chez l'hôte (2026-11-05, paquets v24 à v26, allure des ennemis).

    python -I outils/essai_marche.py [--deja] [secondes]

Sauvegarde TWN3 (gare), deux copies (relancées, sauf --deja). anims.essai posé à côté des DLL : chaque copie écrit au
journal les séquences en cours de chaque ennemi, avec l'heure (commune aux deux copies) et, chez le client, s'il est
piloté par l'hôte et si un geste de l'hôte est joué par-dessus. Joueurs invincibles, celui du client posé à 4 m d'un
ennemi : combat (90 s par défaut). Transitions de locomotion apparues pendant le pilotage, hors gestes chez le client :
1. Allure suivie (journal du client : « allure des ennemis : suivie »).
2. Départs (IdleTo...) : chez le client au plus 1,5 fois ceux de l'hôte plus 10 (v26 : toujours moins que l'hôte, sur
   sept essais ; sans l'allure, 148 à 228 contre 16 à 30, un ennemi immobile repartait et s'arrêtait sur place en
   boucle ; « freine » limité à 1 s, jusqu'à 75 arrêts contre 36).
3. Arrêts (...ToIdle) : de même.
4. Marche à reculons : si l'hôte a reculé au moins 5 fois, le client au moins une fois sur cinq (sans l'allure : jamais).
5. Cible du suiveur de face effacée et demi-tours bloqués (journal du client), et demi-tours sur place (TurnInPlace)
   chez le client au plus ceux de l'hôte plus 4 (v26 : 0 ou 1 de plus ; sans le blocage, 3 à 11 de plus, et 7 à 14
   en v25 : voir LISEZMOI).
6. Aucun plantage (plantage.log vide dans les deux copies).
Écrit local/essais/<date>_marche/resultat.json ; code de sortie 0 si tout passe et que les fichiers du joueur n'ont pas
changé.
"""
import bisect
import collections
import datetime
import json
import os
import re
import sys
import time

ICI = os.path.dirname(os.path.abspath(__file__))
DEPOT = os.path.dirname(ICI)
sys.path.insert(0, ICI)
import copies  # noqa: E402
import essai_cible  # noqa: E402
import essai_coop  # noqa: E402
import essai_ennemis  # noqa: E402
import essai_pilote  # noqa: E402

GENRES = ('départ', 'arrêt', 'demi-tour', 'à reculons')


def lignes(texte):
    """(clé, heure, séquences, piloté, geste) des lignes « coop : anims »."""
    for l in texte.splitlines():
        m = re.match(r'coop : anims (\S+) \(copie \d, ([\d.]+) s\) : (.*)', l)
        if m:
            s = m.group(3)
            seqs = set(a.split(':')[-1].replace('_untitled', '')
                       for a in s.replace(' [piloté]', '').replace(' [geste]', '').split(', '))
            yield m.group(1).split('.')[-1], float(m.group(2)), seqs, s.endswith('[piloté]'), ' [geste]' in s


def compter(journaux, depuis, jusqua):
    """Transitions par genre pour l'hôte (0) et le client (1), pendant que le client pilote l'ennemi."""
    etat = collections.defaultdict(list)  # clé -> [(heure, piloté)] chez le client
    for cle, t, _, p, _ in lignes(journaux[1]):
        etat[cle].append((t, p))
    heures = {cle: [x[0] for x in l] for cle, l in etat.items()}

    def pilote(cle, t):
        k = bisect.bisect_right(heures.get(cle, []), t) - 1
        return k >= 0 and etat[cle][k][1]

    tot = [collections.Counter(), collections.Counter()]
    for i in (0, 1):
        avant = {}
        for cle, t, seqs, _, geste in lignes(journaux[i]):
            if depuis <= t < jusqua and pilote(cle, t) and not (i == 1 and geste):
                for a in seqs - avant.get(cle, set()):
                    if re.search(r'ToIdle|IdleTo|TurnInPlace', a):
                        tot[i]['demi-tour' if 'TurnInPlace' in a else 'arrêt' if 'ToIdle' in a else 'départ'] += 1
                    if re.match(r'(Walk|Run)Bwd$', a):
                        tot[i]['à reculons'] += 1
            avant[cle] = seqs
    return tot


def main():
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    duree = next((float(a) for a in sys.argv[1:] if a.replace('.', '').isdigit()), 90.0)
    sortie = os.path.join(DEPOT, 'local', 'essais', datetime.datetime.now().strftime('%Y%m%d_%H%M%S') + '_marche')
    os.makedirs(sortie, exist_ok=True)
    avant = essai_coop.empreintes()
    resultat = {'essais': [], 'duree': duree}

    def noter(nom, ok, detail):
        resultat['essais'].append({'nom': nom, 'ok': bool(ok), 'detail': detail})
        print(f'{nom:34s} {"OK" if ok else "ÉCHEC":6s} {detail}', flush=True)

    temoins = [essai_cible.fichier_essai(i, 'anims.essai') for i in (0, 1)]
    pcs = []
    try:
        for f in temoins:
            open(f, 'w').close()
        if '--deja' not in sys.argv and not essai_cible.outil('relancer.py', 'TWN3'):
            noter('relance TWN3', False, 'copies pas en jeu')
        s0, s1 = copies.sonde(0), copies.sonde(1)
        if not essai_cible.attendre_marionnette(s0):
            raise RuntimeError('pas de marionnette chez l\'hôte')
        p0 = essai_ennemis.pions(s0)
        viv = sorted(c for c, (_, v) in p0.items() if v > 0)
        L = essai_pilote.position(s0, p0[viv[0]][0])
        for s in (s0, s1):
            pc = s('etat')['controleur']
            pcs.append((s, pc))
            s(f'ecrire {pc} bGodMode 1')
        j1 = s1(f'lire {pcs[1][1]} Pawn')['Pawn']
        s1(f'ecrire {j1} XPrivateLocalLocation {L[0] + 400:.0f},{L[1]:.0f},{L[2] + 50:.0f}')
        t0 = time.monotonic()  # même horloge que GetTickCount64 (heure des lignes du journal)
        time.sleep(duree)
        t1 = time.monotonic()
        journaux = [essai_coop.journal(i) for i in (0, 1)]
        noter('allure suivie', 'allure des ennemis : suivie' in journaux[1],
              next((l for l in journaux[1].splitlines() if 'allure des ennemis' in l), 'aucune ligne'))
        h, c = compter(journaux, t0, t1)
        resultat['transitions'] = {g: [h[g], c[g]] for g in GENRES}
        for g, nom in (('départ', 'départs'), ('arrêt', 'arrêts')):
            noter(nom, c[g] <= 1.5 * h[g] + 10, f'hôte {h[g]}, client {c[g]} (au plus {1.5 * h[g] + 10:.0f})')
        g = 'à reculons'
        noter('marche à reculons', h[g] < 5 or c[g] * 5 >= h[g],
              f'hôte {h[g]}, client {c[g]}' + (' (hôte trop peu à reculons : pas de critère)' if h[g] < 5 else ''))
        noter('cible de face effacée', 'suiveur de face des ennemis : effacée' in journaux[1],
              next((l for l in journaux[1].splitlines() if 'suiveur de face' in l), 'aucune ligne'))
        noter('demi-tours bloqués', 'demi-tours sur place des ennemis pilotés : bloqués' in journaux[1],
              next((l for l in journaux[1].splitlines() if 'demi-tours sur place des ennemis' in l), 'aucune ligne'))
        g = 'demi-tour'
        noter('demi-tours sur place', c[g] <= h[g] + 4, f'hôte {h[g]}, client {c[g]} (au plus {h[g] + 4})')
        copies.bp.capturer(s1, os.path.join(sortie, 'marche_copie1.png'))
    except Exception as e:  # noqa: BLE001
        noter('exception', False, repr(e))
    finally:
        for f in temoins:
            if os.path.exists(f):
                os.remove(f)
        for s, pc in pcs:
            try:
                s(f'ecrire {pc} bGodMode 0')
            except Exception:  # noqa: BLE001
                pass
        tailles = [os.path.getsize(f) if os.path.exists(f) else 0
                   for f in (essai_cible.fichier_essai(i, 'plantage.log') for i in (0, 1))]
        noter('aucun plantage', not any(tailles), f'plantage.log : {tailles} octets')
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
