"""Essai des tirs du partenaire à Battleship Bay : visée, impacts, trous de balle. Le joueur 0 tire, la copie 1 regarde.

    python -I outils/essai_tirs.py [--deja] [--garder]
    # --deja : copies déjà lancées sur BW2 ; --garder : copies laissées ouvertes

1. Empreintes des fichiers du joueur (comme essai_coop.py) : identiques à la fin, sinon échec.
2. Les copies reprennent BW2, les joueurs sont avancés vers la promenade (outils/vers_ponton.py) ; le joueur 0 prend le
   fusil à pompe.
3. Visée sans tirer : le joueur 0 regarde à 0°, +30° et -30° ; le canon de l'arme de sa marionnette (copie 1) doit
   suivre à 6° près (pose de visée des PNJ, corps de trois quarts).
4. Fusil à pompe vers le plancher : la copie 1 doit jouer le tir (« premier tir du partenaire joué »), rejouer les
   impacts du tireur (« effets de zone : ... rejoué ») et poser autant de trous de balle que la copie 0 en a.
5. Mitrailleuse, rafale de 2 s : même nombre de trous de balle des deux côtés (à 2 près).
Sortie : local/essais/<date>_tirs/ (resultat.json, journaux).
"""
import datetime
import json
import os
import shutil
import sys
import time

ICI = os.path.dirname(os.path.abspath(__file__))
DEPOT = os.path.dirname(ICI)
sys.path.insert(0, ICI)
import copies  # noqa: E402
import demarrer  # noqa: E402
import essai_arme  # noqa: E402
import essai_coop  # noqa: E402
import marionnette as mo  # noqa: E402
import vers_ponton  # noqa: E402


def degres(d):
    return int(d / 360 * 65536) & 0xffff


def trous(s):
    """Trous de balle posés (décalques attachés du gestionnaire du jeu, avec un matériau)."""
    n = 0
    for c in s('objets DecalComponent 3000'):
        if 'DecalManager' in c and s(f'lire {c} bAttached')['bAttached'] and s(f'lire {c} DecalMaterial')['DecalMaterial'] != 'None':
            n += 1
    return n


def prendre(s0, mot, essais=6):
    for _ in range(essais):
        if mot in essai_arme.arme_en_main(s0)[1]:
            return True
        s0('appeler pc NextWeapon')
        time.sleep(2.5)
    return mot in essai_arme.arme_en_main(s0)[1]


def regarder(s0, tangage, lacet=90):
    s0(f'ecrire pc XPrivateLocalRotation {degres(tangage)},{degres(lacet)},0')


def tirer(s0, duree):
    s0('appeler pc StartFireWeapon 0')
    time.sleep(duree)
    s0('appeler pc StopFireWeapon')


def visee(s0, s1):
    r = {}
    for t in (0, 30, -30):
        regarder(s0, t)
        time.sleep(2.5)
        r[str(t)] = essai_arme.canon(s0, s1)
    r['ok'] = all(c and c['ecart'] <= 6 for c in r.values())
    return r


def rafale(s0, s1, duree, tangage):
    """Trous de balle apparus dans chaque copie pendant un tir (attente comprise)."""
    regarder(s0, tangage)
    time.sleep(0.8)
    a0, a1 = trous(s0), trous(s1)
    tirer(s0, duree)
    time.sleep(2.0)
    return trous(s0) - a0, trous(s1) - a1


def main():
    sortie = os.path.join(DEPOT, 'local', 'essais', datetime.datetime.now().strftime('%Y%m%d_%H%M%S') + '_tirs')
    os.makedirs(sortie, exist_ok=True)
    resultat = {'debut': datetime.datetime.now().isoformat(timespec='seconds')}
    avant = essai_coop.empreintes()
    try:
        if '--deja' not in sys.argv:
            resultat['mondes'] = demarrer.demarrer('BW2', 2)
        resultat['attente_marionnettes_s'] = vers_ponton.marionnettes()
        if resultat['attente_marionnettes_s'] is None:
            raise RuntimeError('marionnettes absentes')
        s0, s1 = copies.sonde(0), copies.sonde(1)
        resultat['fusil_a_pompe_en_main'] = prendre(s0, 'Shotgun')
        time.sleep(3)  # tenue de la marionnette changée, corps tourné
        resultat['visee'] = visee(s0, s1)
        n0, n1 = rafale(s0, s1, 0.05, -45)
        j1 = essai_arme.journal(1)
        resultat['pompe'] = {'trous_copie0': n0, 'trous_copie1': n1,
                             'tir_joue': any('premier tir du partenaire joué' in l for l in j1),
                             'impacts_rejoues': any('effets de zone' in l and 'rejoué (allumé)' in l for l in j1)}
        resultat['pompe']['ok'] = (n0 >= 1 and n1 == n0 and resultat['pompe']['tir_joue']
                                   and resultat['pompe']['impacts_rejoues'])
        resultat['mitrailleuse_en_main'] = prendre(s0, 'MachineGun')
        time.sleep(3)
        m0, m1 = rafale(s0, s1, 2.0, -35)
        resultat['mitrailleuse'] = {'trous_copie0': m0, 'trous_copie1': m1, 'ok': m0 >= 5 and abs(m1 - m0) <= 2}
        regarder(s0, 0)
    except Exception as x:  # noqa: BLE001
        resultat['erreur'] = repr(x)
        print('erreur :', x, flush=True)
    finally:
        for i in (0, 1):
            src = os.path.join(essai_coop.COPIES, str(i), 'Binaries', 'Win32')
            for n in ('coop.log', 'plantage.log'):
                if os.path.exists(os.path.join(src, n)):
                    shutil.copy(os.path.join(src, n), os.path.join(sortie, f'copie{i}_{n}'))
                    if n == 'plantage.log' and os.path.getsize(os.path.join(src, n)):
                        resultat[f'plantage_{i}'] = True
        if '--garder' not in sys.argv:
            resultat['arret'] = demarrer.gamepool('down')[1].splitlines()[-1:]
        apres = essai_coop.empreintes()
        resultat['fichiers_du_joueur_changes'] = sorted(f for f in set(avant) | set(apres) if avant.get(f) != apres.get(f))
        resultat['resultat'] = 'OK' if (all(resultat.get(k, {}).get('ok') for k in ('visee', 'pompe', 'mitrailleuse'))
                                        and not resultat['fichiers_du_joueur_changes'] and not resultat.get('erreur')
                                        and not any(k.startswith('plantage') for k in resultat)) else 'ECHEC'
        with open(os.path.join(sortie, 'resultat.json'), 'w', encoding='utf-8') as f:
            json.dump(resultat, f, indent=1, ensure_ascii=False)
        print(json.dumps(resultat, indent=1, ensure_ascii=False))
        print('sortie :', sortie)
    sys.exit(0 if resultat['resultat'] == 'OK' else 1)


if __name__ == '__main__':
    main()
