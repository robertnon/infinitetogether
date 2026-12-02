"""Ennemis sans cerveau chez le client, tirs par leur vraie arme (2026-11-03, paquets v19, étapes 2 et 3).

    python -I outils/essai_pilote.py [--deja]

Sauvegarde TWN3 (gare, ennemis), deux copies (relancées, sauf --deja), joueurs soignés en continu, tourelle de la
copie 1 sans tir (étape 5 : elle tire encore pour son compte). Le joueur de la copie 1 est posé à 4 m du premier
ennemi ; celui de la copie 0 reste au départ, hors de vue. Les ennemis attaquent donc le partenaire dans les deux copies.
1. Copie 1 : au moins un ennemi sans cerveau (XAIController.bIsSuspended et Physics 0) en 25 s.
2. Ils tirent autant que chez l'hôte : balles parties en 8 s (baisse de AmmoCount, recharges écartées) dans la copie 1
   entre 0,6 et 1,2 fois celles de la copie 0.
3. Position : écart médian entre les deux copies des ennemis sans cerveau, sous 60 unités ; accroupis chez l'hôte (à
   couvert) : accroupis aussi dans la copie 1, au moins 70 % des relevés.
4. Journal de la copie 1 : tirs par la vraie arme (au plus un quart refusés), et points perdus par le joueur.
   Fichier decale.essai dans la copie 1 (point visé décalé) : « 300,0,0 », l'arme suit (point visé à moins de 80
   unités de la trajectoire, médiane) ; « 0,0,-700 », sous le sol : 90 % des balles s'arrêtent au sol.
5. Fichier muet.essai dans la copie 0 (l'hôte n'envoie plus les positions) : plus aucun ennemi sans cerveau dans la
   copie 1 en 3 s ; fichier retiré : de nouveau au moins un en 10 s.
6. Un ennemi sans cerveau tué dans la copie 0 : mort aussi dans la copie 1 en 4 s, et la copie 1 répond toujours.
Écrit local/essais/<date>_pilote/resultat.json ; code de sortie 0 si tout passe et que les fichiers du joueur n'ont
pas changé.
"""
import datetime
import json
import math
import os
import re
import statistics
import sys
import threading
import time

ICI = os.path.dirname(os.path.abspath(__file__))
DEPOT = os.path.dirname(ICI)
sys.path.insert(0, ICI)
import copies  # noqa: E402
import demarrer  # noqa: E402
import essai_cible  # noqa: E402
import essai_coop  # noqa: E402
import essai_ennemis  # noqa: E402


def sans_cerveau(s):
    """{générateur : pion} des ennemis vivants suspendus (cerveau coupé, Physics 0)."""
    r = {}
    for cle, (p, vie) in essai_ennemis.pions(s).items():
        try:
            if vie <= 0:
                continue
            c = s(f'lire {p} Controller')['Controller']
            if c != 'None' and s(f'lire {c} bIsSuspended')['bIsSuspended'] and s(f'lire {p} Physics')['Physics'] == 0:
                r[cle] = p
        except Exception:  # noqa: BLE001  (ennemi mort entre deux lectures)
            pass
    return r


def attendre(test, delai):
    fin = time.time() + delai
    while time.time() < fin:
        v = test()
        if v:
            return v
        time.sleep(0.3)
    return test()


def position(s, p):
    L = s(f'lire {p} XPrivateLocalLocation')['XPrivateLocalLocation']
    return L['X'], L['Y'], L['Z']


def tirs_decales(lignes, par_tireur=False):
    """(départ des traces, point visé, fin de trace) des tirs décalés notés au journal ; par_tireur : {ennemi: [...]}."""
    r, p = [], {}
    for l in lignes:
        m = re.search(r'(\S+) \((-?\d+),(-?\d+),(-?\d+)\) tire pour de vrai vers (-?\d+),(-?\d+),(-?\d+) \(cible \w+, '
                      r'décalée\), trace jusqu.à (-?\d+),(-?\d+),(-?\d+)', l)
        if m:
            g = [float(x) for x in m.groups()[1:]]
            if g[6:9] != [0, 0, 0]:
                t = (tuple(g[0:3]), tuple(g[3:6]), tuple(g[6:9]))
                r.append(t)
                p.setdefault(m.group(1).rsplit('.', 1)[-1], []).append(t)
    return p if par_tireur else r


def suit_le_point(lignes):
    """Point visé décalé : l'arme le suit-elle ? Médiane de tous les tirs sous 80 (critère d'origine, réussi de façon
    suivie du 4 au 12/11, de 12 à 59). Le 13/11, des valeurs de 30 à 192, avec la DLL du jour comme avec celle de la
    veille (23, 61, 164 contre 95, 52, 74) : certains ennemis restent à 150-230 unités tout le temps du décalage,
    d'autres le suivent (médiane 12). Médianes par ennemi (sans ses 2 premiers tirs, le temps de tourner) ajoutées au
    détail pour la suite de l'enquête."""
    par = tirs_decales(lignes, par_tireur=True)
    medianes = {k: round(statistics.median([ecart_trajectoire(*t) for t in v[2:]]))
                for k, v in par.items() if len(v) >= 5}
    tous = [ecart_trajectoire(*t) for v in par.values() for t in v]
    if not tous:
        return False, 'aucun tir'
    med = statistics.median(tous)
    return med < 80, f'{len(tous)} tirs, écart médian {med:.0f} ; par ennemi (sans ses 2 premiers) {medianes}'


def ecart_trajectoire(depart, vise, fin):
    """Distance du point visé à la droite départ -> fin de trace."""
    d = [fin[i] - depart[i] for i in range(3)]
    n = math.sqrt(sum(x * x for x in d)) or 1
    o = [vise[i] - depart[i] for i in range(3)]
    t = sum(o[i] * d[i] for i in range(3)) / n
    return math.sqrt(max(0.0, sum(x * x for x in o) - t * t))


def bilans(i, depuis):
    """Lignes de bilan du journal de la copie i écrites après la ligne n° depuis."""
    return [l for l in essai_coop.journal(i).splitlines()[depuis:] if 'ennemis sans cerveau ici' in l]


def main():
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    sortie = os.path.join(DEPOT, 'local', 'essais', datetime.datetime.now().strftime('%Y%m%d_%H%M%S') + '_pilote')
    os.makedirs(sortie, exist_ok=True)
    avant = essai_coop.empreintes()
    resultat = {'essais': []}

    def noter(nom, ok, detail):
        resultat['essais'].append({'nom': nom, 'ok': bool(ok), 'detail': detail})
        print(f'{nom:34s} {"OK" if ok else "ÉCHEC":6s} {detail}', flush=True)

    muet = essai_cible.fichier_essai(0, 'muet.essai')
    for c in (0, 1):
        for nom in ('mort.essai', 'jumeaux.essai', 'muet.essai', 'decale.essai'):
            if os.path.exists(essai_cible.fichier_essai(c, nom)):
                os.remove(essai_cible.fichier_essai(c, nom))
    if '--deja' not in sys.argv and not essai_cible.outil('relancer.py', 'TWN3'):
        noter('relance TWN3', False, 'copies pas en jeu')
    fin = threading.Event()
    try:
        s0, s1 = copies.sonde(0), copies.sonde(1)
        threading.Thread(target=essai_ennemis.soigner, args=([copies.sonde(0), copies.sonde(1)], fin), daemon=True).start()
        m = essai_cible.attendre_marionnette(s0)
        noter('marionnette ciblable (copie 0)', m and 'XProtectionObjectiveActor' in m, str(m))
        p0 = essai_ennemis.pions(s0)
        vivants = sorted(c for c, (_, v) in p0.items() if v > 0)
        if not (m and vivants):
            raise RuntimeError(f'{len(vivants)} ennemis vivants')
        L = position(s0, p0[vivants[0]][0])
        j1 = s1('lire {} Pawn'.format(s1('etat')['controleur']))['Pawn']
        s1(f'ecrire {j1} XPrivateLocalLocation {L[0] + 400:.0f},{L[1]:.0f},{L[2] + 50:.0f}')
        try:
            s1('ecrire S_TWN_Station_Game.TheWorld.PersistentLevel.XTurret_0 bFiringEnabled 0')
        except Exception:  # noqa: BLE001  (pas de tourelle : rien à couper)
            pass
        debut_journal = len(essai_coop.journal(1).splitlines())

        # 1. cerveaux coupés chez le client
        t0 = time.time()
        coupes = attendre(lambda: sans_cerveau(s1), 25)
        noter('sans cerveau (copie 1)', len(coupes) >= 1, f'{len(coupes)} en {time.time() - t0:.1f} s : {sorted(coupes)}')
        attendre(lambda: len(sans_cerveau(s1)) >= 4, 8)  # les autres suivent (arme sortie) : pour compter les balles
        coupes = sans_cerveau(s1) or coupes

        # 2. autant de balles des deux côtés (par leur vraie arme dans la copie 1)
        p0 = essai_ennemis.pions(s0)

        def munitions():
            r = {}
            for cle, p in coupes.items():
                if cle not in p0:
                    continue
                try:
                    w0 = s0(f'lire {p0[cle][0]} CurrentRHWeapon')['CurrentRHWeapon']
                    w1 = s1(f'lire {p} CurrentRHWeapon')['CurrentRHWeapon']
                    if w0 != 'None' and w1 != 'None':
                        r[cle] = (s0(f'lire {w0} AmmoCount')['AmmoCount'], s1(f'lire {w1} AmmoCount')['AmmoCount'])
                except Exception:  # noqa: BLE001  (mort entre deux lectures)
                    pass
            return r
        m_avant = munitions()
        time.sleep(8)
        m_apres = munitions()
        h = c = 0
        for cle, (a0, a1) in m_avant.items():
            if cle in m_apres and m_apres[cle][0] <= a0 and m_apres[cle][1] <= a1:  # pas de recharge
                h += a0 - m_apres[cle][0]
                c += a1 - m_apres[cle][1]
        noter('autant de balles des deux côtés', h >= 5 and 0.6 <= c / h <= 1.2,
              f'{c} ici pour {h} chez l\'hôte ({len(m_avant)} armes)' + (f', rapport {c / h:.2f}' if h else ''))

        # 3. écart de position avec l'hôte
        p0 = essai_ennemis.pions(s0)
        ecarts = []
        for _ in range(10):
            for cle, p in sans_cerveau(s1).items():
                if cle in p0:
                    a, b = position(s0, p0[cle][0]), position(s1, p)
                    ecarts.append(math.dist(a, b))
            time.sleep(0.3)
        med = statistics.median(ecarts) if ecarts else None
        noter('écart de position médian', med is not None and med < 60,
              f'{med:.0f} unités sur {len(ecarts)} mesures' if med is not None else 'aucune mesure')

        # 3 bis. accroupis (à couvert) chez l'hôte : accroupis aussi ici (bIsCrouched), si l'hôte en montre
        accord = {}
        t1 = time.time()
        while time.time() - t1 < 12:
            p0 = essai_ennemis.pions(s0)
            for cle, p in sans_cerveau(s1).items():
                if cle in p0:
                    try:
                        h = s0(f'lire {p0[cle][0]} bIsCrouched')['bIsCrouched']
                        c = s1(f'lire {p} bIsCrouched')['bIsCrouched']
                        accord[(h, c)] = accord.get((h, c), 0) + 1
                    except Exception:  # noqa: BLE001  (mort entre deux lectures)
                        pass
        vus = accord.get((True, True), 0) + accord.get((True, False), 0)
        noter('accroupis aussi ici', not vus or accord.get((True, True), 0) >= 0.7 * vus,
              f'{accord.get((True, True), 0)} sur {vus} relevés accroupis chez l\'hôte' if vus else 'aucun accroupi chez l\'hôte')

        # 4. journal : tirs par la vraie arme, points perdus ici, à comparer aux dégâts comptés chez l'hôte
        time.sleep(5)
        lignes = bilans(1, debut_journal)

        def somme(motif):
            return sum(float(x) for l in lignes for x in re.findall(motif, l))
        natifs, refus = somme(r'tirs par la vraie arme (\d+)'), somme(r'tirs par la vraie arme \d+ \(refusés (\d+)\)')
        perdus, comptes = somme(r'mon joueur a perdu (\d+)'), somme(r"dégâts comptés chez l'hôte (\d+)")
        noter('tirs par la vraie arme', natifs > 0 and refus <= natifs / 4, f'{natifs:.0f} (refusés {refus:.0f})')
        noter('points perdus ici', perdus > 0,
              f'{perdus:.0f}, pour {comptes:.0f} comptés chez l\'hôte' + (f' (rapport {perdus / comptes:.2f})' if comptes else ''))

        # 4 bis. point visé décalé : l'arme le suit ; sous le sol : le sol arrête les balles
        decale = essai_cible.fichier_essai(1, 'decale.essai')
        jz = position(s1, j1)[2]
        for nom, contenu in (('suit le point visé', '300,0,0'), ('le sol arrête les balles', '0,0,-700')):
            n = len(essai_coop.journal(1).splitlines())
            with open(decale, 'w') as f:
                f.write(contenu)
            time.sleep(6)
            os.remove(decale)
            time.sleep(1)
            tirs = tirs_decales(essai_coop.journal(1).splitlines()[n:])
            if contenu.startswith('300'):
                noter(nom, *suit_le_point(essai_coop.journal(1).splitlines()[n:]))
            else:
                # visé 700 sous le centre du joueur (environ 600 sous ses pieds) : la trace finit au sol, bien avant
                arretes = [t for t in tirs if t[2][2] >= t[1][2] + 300]
                sols = sorted(t[2][2] for t in arretes)
                noter(nom, tirs and len(arretes) >= 0.9 * len(tirs),
                      f'{len(arretes)} sur {len(tirs)} arrêtées avant le point visé'
                      + (f' (fin médiane z {sols[len(sols) // 2]:.0f}, joueur z {jz:.0f})' if sols else ''))
        for i, s in ((0, s0), (1, s1)):
            try:
                copies.bp.capturer(s, os.path.join(sortie, f'combat_copie{i}.png'))
            except Exception:  # noqa: BLE001
                pass

        # 5. repli quand l'hôte se tait
        open(muet, 'w').close()
        time.sleep(3)
        reste = sans_cerveau(s1)
        noter('hôte muet : IA rendue', not reste, f'{len(reste)} encore sans cerveau après 3 s')
        os.remove(muet)
        t0 = time.time()
        repris = attendre(lambda: sans_cerveau(s1), 10)
        noter('hôte revenu : repris', len(repris) >= 1, f'{len(repris)} en {time.time() - t0:.1f} s')

        # 6. mort venue de l'hôte
        p0 = essai_ennemis.pions(s0)
        communs = [c for c in repris if c in p0 and p0[c][1] > 0]
        if communs:
            cle = communs[0]
            s0(f'appeler {p0[cle][0]} XKilledBy {p0[cle][0]}')
            mort = attendre(lambda: essai_ennemis.pions(s1).get(cle, (None, 0))[1] <= 0, 4)
            noter('tué chez l\'hôte : mort ici', mort, cle)
        else:
            noter('tué chez l\'hôte : mort ici', False, 'aucun ennemi sans cerveau commun')
        noter('copie 1 répond', s1('etat').get('monde') == 'Master_P', '')
    except Exception as e:  # noqa: BLE001
        noter('exception', False, repr(e))
    finally:
        fin.set()
        for f in (muet, essai_cible.fichier_essai(1, 'decale.essai')):
            if os.path.exists(f):
                os.remove(f)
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
