"""Essai des ennemis partagés sur deux copies de test, sans personne au clavier.

    python -I outils/essai_ennemis.py [sauvegarde] [--garder] [--deja] [--mode-steam] [--sans-nettoyage]
    # sauvegarde : préfixe, TWN3 par défaut ; --deja : copies déjà lancées sur cette sauvegarde ;
    # --mode-steam : réseau Steam (coop.ini role=steam, ami = mon propre SteamID, comme essai_coop.py)

1. Empreintes des fichiers du joueur (comme essai_coop.py) : identiques à la fin, sinon échec.
2. Les deux copies reprennent la même sauvegarde (outils/demarrer.py), où des ennemis sont déjà là.
3. Les ennemis des deux copies sont appariés par leur générateur (SpawnInfo : niveau + NameOfSpawner).
4. Dégâts : la copie 1 retire 100 points de vie à un ennemi (écriture de XHealth par le tube, comme un tir) ;
   l'ennemi jumeau de la copie 0 doit perdre 100 points. Puis l'inverse, de la copie 0 vers la copie 1.
5. Morts : la copie 1 tue un ennemi (XKilledBy), son jumeau doit mourir dans la copie 0 ; puis l'inverse.
6. Boucliers : deux ennemis reçoivent un bouclier de 300 points dans les deux copies. La copie 1 en retire 100
   (le bouclier du jumeau doit tomber à 200, vie intacte) ; la copie 0 en retire 400 à l'autre (bouclier vidé et
   100 points de vie en moins chez le jumeau).
7. Nettoyage (sauf --sans-nettoyage) : le joueur 0 meurt, puis la copie 0 tue tous ses ennemis pendant 40 s ; aucun
   ne doit rester vivant dans la copie 1 s'il est mort dans la copie 0.
Pendant l'essai, la santé des deux joueurs est remise au maximum (les ennemis les attaquent ; un joueur mort ferait
reprendre de la vie aux ennemis). Sortie : local/essais/<date>_ennemis/.
"""
import datetime
import glob
import json
import os
import sys
import threading
import time

ICI = os.path.dirname(os.path.abspath(__file__))
DEPOT = os.path.dirname(ICI)
sys.path.insert(0, ICI)
import copies  # noqa: E402
import demarrer  # noqa: E402
import essai_coop  # noqa: E402

bp = copies.bp


def pions(s):
    """Pions du monde (WorldInfo.PawnList), sauf le joueur : {« niveau.générateur » : (objet, santé)}."""
    w = [o for o in s('objets WorldInfo 20') if o.startswith('Master_P.')][0]
    joueur = s('lire {} Pawn'.format(s('etat')['controleur']))['Pawn']
    r, p = {}, s(f'lire {w} PawnList')['PawnList']
    while p != 'None':
        if p != joueur:
            si = s(f'lire {p} SpawnInfo')['SpawnInfo']
            if si.get('NameOfSpawner', 'None') != 'None':
                r[si['ContainingLevelName'] + '.' + si['NameOfSpawner']] = (p, s(f'lire {p} XHealth')['XHealth'])
        p = s(f'lire {p} NextPawn')['NextPawn']
    return r


def soigner(sondes, fin):
    """Santé des joueurs au maximum jusqu'à fin."""
    while not fin.is_set():
        for s in sondes:
            try:
                p = s('lire {} Pawn'.format(s('etat')['controleur']))['Pawn']
                s('ecrire {} XHealth {}'.format(p, s(f'lire {p} XHealthMax')['XHealthMax']))
            except Exception:  # noqa: BLE001
                pass
        time.sleep(0.5)


def attendre(test, delai=3.0):
    fin = time.time() + delai
    while time.time() < fin:
        v = test()
        if v:
            return v
        time.sleep(0.1)
    return test()


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    sauvegarde = args[0] if args else 'TWN3'
    sortie = os.path.join(DEPOT, 'local', 'essais', datetime.datetime.now().strftime('%Y%m%d_%H%M%S') + '_ennemis')
    os.makedirs(sortie, exist_ok=True)
    resultat = {'debut': datetime.datetime.now().isoformat(timespec='seconds'), 'sauvegarde': sauvegarde}
    avant = essai_coop.empreintes()
    arret = threading.Event()
    inis = [os.path.join(essai_coop.COPIES, str(i), 'Binaries', 'Win32', 'coop.ini') for i in (0, 1)]
    if '--mode-steam' in sys.argv:
        compte = os.path.basename(glob.glob(r'C:\Program Files (x86)\Steam\userdata\*\8870')[0].rsplit('\\', 1)[0])
        ami = 76561197960265728 + int(compte)
        for ini in inis:
            with open(ini, 'w', encoding='utf-8') as f:
                f.write(f'[coop]\nrole=steam\nami={ami}\n')
        resultat['mode'] = f'steam (ami = mon propre SteamID {ami})'
    try:
        if '--deja' not in sys.argv:
            resultat['mondes'] = demarrer.demarrer(sauvegarde, 2)
        print('copies en jeu', flush=True)
        s = [copies.sonde(0), copies.sonde(1)]
        threading.Thread(target=soigner, args=([copies.sonde(0), copies.sonde(1)], arret), daemon=True).start()
        time.sleep(5)
        e = [pions(s[0]), pions(s[1])]
        communs = sorted(k for k in set(e[0]) & set(e[1]) if e[0][k][1] > 150 and e[1][k][1] > 150)
        resultat['ennemis'] = {'copie0': len(e[0]), 'copie1': len(e[1]), 'communs': len(communs)}
        print(resultat['ennemis'], flush=True)
        if len(communs) < 6:
            raise RuntimeError(f'pas assez d\'ennemis communs : {communs}')
        essais = []
        # dégâts, de 1 vers 0 puis de 0 vers 1
        for k, (de, vers) in zip(communs[:2], ((1, 0), (0, 1))):
            hd, hv = pions(s[de])[k][1], pions(s[vers])[k][1]
            s[de](f'ecrire {e[de][k][0]} XHealth {hd - 100}')
            attendre(lambda: abs(hv - pions(s[vers])[k][1] - 100) < 1)
            h = pions(s[vers])[k][1]
            essais.append({'test': f'dégâts {de}->{vers}', 'ennemi': k, 'avant': hv, 'apres': h,
                           'ok': abs(hv - h - 100) < 1})
            print(essais[-1], flush=True)
        # morts
        for k, (de, vers) in zip(communs[2:4], ((1, 0), (0, 1))):
            p = e[de][k][0]
            s[de](f'appeler {p} XKilledBy {p}')
            # l'ennemi visé lui-même : mort, disparu, ou remplacé (le générateur en fait réapparaître un autre, parfois
            # dans la seconde : compter le générateur faisait échouer l'essai alors que la mort était bien passée)
            visee = e[vers][k][0]
            mort = attendre(lambda: (lambda e: k not in e or e[k][0] != visee or e[k][1] <= 0)(pions(s[vers])))
            essais.append({'test': f'mort {de}->{vers}', 'ennemi': k, 'ok': bool(mort)})
            print(essais[-1], flush=True)
        # boucliers (les ennemis de TWN3 n'en ont pas : on leur en donne un de 300 points dans les deux copies)
        def bouclier(i, k):
            p = e[i][k][0]
            return s[i](f'lire {p} XShield')['XShield'], s[i](f'lire {p} XHealth')['XHealth']
        for k, (de, vers), (b_apres, pv_retire) in zip(communs[4:6], ((1, 0), (0, 1)), ((200, 0), (0, 100))):
            for i in (0, 1):
                s[i](f'ecrire {e[i][k][0]} XShieldMax 300')
                s[i](f'ecrire {e[i][k][0]} XShield 300')
            time.sleep(0.5)
            b0, h0 = bouclier(vers, k)
            hd = bouclier(de, k)[1]
            s[de](f'ecrire {e[de][k][0]} XShield {b_apres}')     # un tir dans le bouclier
            if pv_retire:
                s[de](f'ecrire {e[de][k][0]} XHealth {hd - pv_retire}')  # qui le traverse
            attendre(lambda: (lambda b, h: abs(b - b_apres) < 1 and abs(h0 - h - pv_retire) < 1)(*bouclier(vers, k)))
            b, h = bouclier(vers, k)
            essais.append({'test': f'bouclier {de}->{vers}', 'ennemi': k, 'avant': [b0, h0], 'apres': [b, h],
                           'ok': b0 == 300 and abs(b - b_apres) < 1 and abs(h0 - h - pv_retire) < 1})
            print(essais[-1], flush=True)
        # nettoyage, comme un joueur qui finit le combat : le joueur 0 meurt (le jeu remplace alors des ennemis vivants
        # de sa seule copie), puis la copie 0 tue tous ses ennemis pendant 40 s, vagues comprises. À la fin, aucun ennemi
        # ne doit rester vivant dans la copie 1 s'il est mort dans la copie 0.
        if '--sans-nettoyage' not in sys.argv:
            j = s[0]('lire pc Pawn')['Pawn']
            s[0](f'appeler {j} XKilledBy {j}')
            time.sleep(4)
            tues, fin_nettoyage = set(), time.time() + 40
            while time.time() < fin_nettoyage:
                for k, (p, h) in pions(s[0]).items():
                    if h > 0:
                        try:
                            s[0](f'appeler {p} XKilledBy {p}')
                            tues.add(k)
                        except Exception:  # noqa: BLE001
                            pass
                time.sleep(1)
            time.sleep(4)
            vivants = [{k for k, (p, h) in pions(x).items() if h > 0} for x in s]
            # un ennemi vivant chez 1 dont le générateur n'a rien fait apparaître chez 0 (vague lancée d'un seul côté)
            # n'est pas une erreur de partage : il est noté à part
            essais.append({'test': 'nettoyage 0->1', 'generateurs_tues_copie0': sorted(tues),
                           'vivants_copie0': sorted(vivants[0]), 'restes_copie1': sorted(vivants[1] & tues),
                           'seulement_chez_1': sorted(vivants[1] - tues - vivants[0]),
                           'ok': bool(tues) and not (vivants[1] & tues)})
            print(essais[-1], flush=True)
        # la marionnette du partenaire porte-t-elle le maillage de Booker ? (TWN3 ne le charge pas de lui-même)
        for i in (0, 1):
            ms = [m for m in [essai_coop.marionnette_de(i)] if m]
            maillage = s[i]('lire {} SkeletalMesh'.format(s[i](f'lire {ms[0]} SkeletalMeshComponent')
                                                         ['SkeletalMeshComponent']))['SkeletalMesh'] if ms else None
            essais.append({'test': f'marionnette Booker copie {i}', 'maillage': maillage,
                           'ok': maillage == 'Booker.Booker_MESH'})
            print(essais[-1], flush=True)
        resultat['essais'] = essais
        for i in (0, 1):
            bp.capturer(s[i], os.path.join(sortie, f'copie{i}.png'))
    except Exception as x:  # noqa: BLE001
        resultat['erreur'] = repr(x)
        print('erreur :', x, flush=True)
    finally:
        arret.set()
        for i in (0, 1):
            log = os.path.join(essai_coop.COPIES, str(i), 'Binaries', 'Win32', 'coop.log')
            try:
                with open(log, encoding='utf-8', errors='replace') as f:
                    resultat[f'coop_log_{i}'] = [l.rstrip() for l in f if 'ennemi' in l and ' s : ' not in l][-12:]
            except OSError:
                pass
        if '--garder' not in sys.argv:
            resultat['arret'] = demarrer.gamepool('down')[1].splitlines()[-1:]
            for ini in inis:                                  # les essais suivants repartent en mode copies de test
                if '--mode-steam' in sys.argv and os.path.exists(ini):
                    os.remove(ini)
        apres = essai_coop.empreintes()
        changes = sorted(f for f in set(avant) | set(apres) if avant.get(f) != apres.get(f))
        resultat['fichiers_du_joueur_changes'] = changes
        resultat['resultat'] = 'OK' if (not changes and resultat.get('essais') and
                                        all(x['ok'] for x in resultat['essais'])) else 'ECHEC'
        with open(os.path.join(sortie, 'resultat.json'), 'w', encoding='utf-8') as f:
            json.dump(resultat, f, indent=1, ensure_ascii=False)
        print(json.dumps(resultat, indent=1, ensure_ascii=False))
        print('sortie :', sortie)
    sys.exit(0 if resultat['resultat'] == 'OK' else 1)


if __name__ == '__main__':
    main()
