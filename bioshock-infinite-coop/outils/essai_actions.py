"""Actions des ennemis rejouées chez le client (2026-11-04, paquets v23).

    python -I outils/essai_actions.py [--deja] [secondes]

Sauvegarde TWN3 (gare), deux copies (relancées, sauf --deja). Joueurs invincibles ; celui du client posé à 4 m d'un
ennemi : combat (40 s par défaut). Les ennemis du client passent sans cerveau, pilotés par l'hôte ; l'hôte envoie
leurs actions (rechargement, pas de côté, manœuvres, coups de matraque...), le client les joue sur le nœud Matinee de
leur réseau Morpheme (AnimNodeSlot.PlayCustomAnim).
1. L'hôte envoie des actions (bilan : « actions envoyées », au moins 5).
2. Le client en joue (« jouées ici », au moins 5), au plus 20 % de refusées ou inconnues.
3. Vues en cours : chez le client, un nœud Matinee d'ennemi joue (bIsPlayingCustomAnim) dans au moins 3 relevés.
4. Gestes sur place : pendant ces relevés, bassin - pion à l'horizontale sous 120 unités dans 95 % des cas (au moins
   10 relevés ; avec : 74 ; sans le réglage, sans_surplace.essai : 281, jusqu'à 554 ; chez l'hôte : 37).
5. Aucun plantage (plantage.log vide dans les deux copies).
Écrit local/essais/<date>_actions/resultat.json ; code de sortie 0 si tout passe et que les fichiers du joueur n'ont
pas changé.
"""
import collections
import datetime
import json
import math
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


def bilan(i, motif):
    """Derniers nombres du bilan de la copie i après « motif »."""
    for l in reversed(essai_coop.journal(i).splitlines()):
        m = re.search(motif, l)
        if m:
            return [int(x) for x in m.groups()]
    return None


def main():
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    duree = next((float(a) for a in sys.argv[1:] if a.replace('.', '').isdigit()), 40.0)
    sortie = os.path.join(DEPOT, 'local', 'essais', datetime.datetime.now().strftime('%Y%m%d_%H%M%S') + '_actions')
    os.makedirs(sortie, exist_ok=True)
    avant = essai_coop.empreintes()
    resultat = {'essais': [], 'duree': duree}

    def noter(nom, ok, detail):
        resultat['essais'].append({'nom': nom, 'ok': bool(ok), 'detail': detail})
        print(f'{nom:34s} {"OK" if ok else "ÉCHEC":6s} {detail}', flush=True)

    if '--deja' not in sys.argv and not essai_cible.outil('relancer.py', 'TWN3'):
        noter('relance TWN3', False, 'copies pas en jeu')
    pcs = []
    try:
        s0, s1 = copies.sonde(0), copies.sonde(1)
        if not essai_cible.attendre_marionnette(s0):
            raise RuntimeError('pas de marionnette chez l\'hôte')
        n1 = len(essai_coop.journal(1).splitlines())
        p0 = essai_ennemis.pions(s0)
        viv = sorted(c for c, (_, v) in p0.items() if v > 0)
        L = essai_pilote.position(s0, p0[viv[0]][0])
        for s in (s0, s1):
            pc = s('etat')['controleur']
            pcs.append((s, pc))
            s(f'ecrire {pc} bGodMode 1')
        j1 = s1(f'lire {pcs[1][1]} Pawn')['Pawn']
        s1(f'ecrire {j1} XPrivateLocalLocation {L[0] + 400:.0f},{L[1]:.0f},{L[2] + 50:.0f}')
        # nœuds Matinee des ennemis du client
        slots = {}
        for cle, (p, v) in essai_ennemis.pions(s1).items():
            try:
                m = s1(f'lire {p} Mesh')['Mesh']
                slots[cle] = (p, m, s1(f'lire {s1(f"lire {m} Animations")["Animations"]} SlotNode')['SlotNode'])
            except Exception:  # noqa: BLE001
                pass
        vus = collections.Counter()
        ecarts = []  # bassin - pion pendant les gestes
        fin = time.time() + duree
        while time.time() < fin:
            for cle, (p, m, sl) in slots.items():
                try:
                    if s1(f'lire {sl} bIsPlayingCustomAnim')['bIsPlayingCustomAnim']:
                        vus[cle.split('.')[-1]] += 1
                        b = s1(f'appeler {m} GetBoneLocation GenericHumanPelvis 0')['ReturnValue']
                        lp = essai_pilote.position(s1, p)
                        ecarts.append(math.hypot(b['X'] - lp[0], b['Y'] - lp[1]))
                except Exception:  # noqa: BLE001
                    pass
            time.sleep(0.1)
        time.sleep(5.5)  # bilan suivant (toutes les 5 s)
        motif = r'actions envoyées (\d+), jouées ici (\d+) \(inconnues (\d+), refusées (\d+), jeux greffés (\d+)\)'
        b0, b1 = bilan(0, motif), bilan(1, motif)
        noter('envoyées par l\'hôte', b0 and b0[0] >= 5, f'{b0[0] if b0 else "?"} action(s)')
        jouees = collections.Counter(m.group(1) for l in essai_coop.journal(1).splitlines()[n1:]
                                     if (m := re.search(r'joue (\S+) comme chez l', l)))
        if b1:
            j, inc, ref, gr = b1[1], b1[2], b1[3], b1[4]
            noter('jouées chez le client', j >= 5 and inc + ref <= 0.2 * (j + inc + ref),
                  f'{j} jouées, {inc} inconnues, {ref} refusées, {gr} jeu(x) greffé(s) ; {dict(jouees)}')
        else:
            noter('jouées chez le client', False, 'pas de bilan')
        noter('vues en cours', sum(vus.values()) >= 3, f'nœud Matinee en lecture : {dict(vus)}')
        ecarts.sort()
        p95 = ecarts[int(len(ecarts) * 0.95)] if ecarts else 0
        noter('gestes sur place', len(ecarts) >= 10 and p95 <= 120,
              f'bassin - pion pendant les gestes : {len(ecarts)} relevés, 95 % sous {p95:.0f}, '
              f'au plus {ecarts[-1] if ecarts else 0:.0f} (au plus 120 dans 95 % des cas)')
        copies.bp.capturer(s1, os.path.join(sortie, 'actions_copie1.png'))
    except Exception as e:  # noqa: BLE001
        noter('exception', False, repr(e))
    finally:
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
