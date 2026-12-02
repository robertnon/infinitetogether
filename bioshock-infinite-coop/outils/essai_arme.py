"""Essai de l'arme et des tirs du partenaire sur deux copies de test, sans personne au clavier.

    python -I outils/essai_arme.py [sauvegarde] [--deja] [--garder]
    # sauvegarde : préfixe, TWN3 par défaut ; --deja : copies déjà lancées ; --garder : copies laissées ouvertes

1. Empreintes des fichiers du joueur (comme essai_coop.py) : identiques à la fin, sinon échec.
2. Les deux copies reprennent la sauvegarde ; on attend que la copie 1 montre l'arme du joueur 0 sur sa marionnette
   (coop.log : « arme du partenaire ... dans sa main »).
3. Le joueur 0 se tourne de profil pour la caméra de la copie 1, placée devant la marionnette : capture au repos, et
   direction des épaules de la marionnette (os GenericHumanL/RUpperarm), qui doit suivre sa visée à 20° près.
4. Le joueur 0 tire (StartFireWeapon) : captures en rafale dans la copie 1, et journaux (« premier tir ici » dans la
   copie 0, « premier tir du partenaire joué » dans la copie 1).
5. Pareil avec une arme à deux mains (NextWeapon jusqu'à la mitrailleuse).
6. La copie 1 quitte le jeu (console « exit ») : pas de plantage à la destruction des armes de la marionnette.
La santé des deux joueurs reste au maximum pendant l'essai (les ennemis de la gare tirent). Sortie :
local/essais/<date>_arme/.
"""
import datetime
import json
import math
import os
import sys
import threading
import time
import traceback

ICI = os.path.dirname(os.path.abspath(__file__))
DEPOT = os.path.dirname(ICI)
sys.path.insert(0, ICI)
import bot  # noqa: E402
import copies  # noqa: E402
import demarrer  # noqa: E402
import essai_coop  # noqa: E402
import essai_ennemis  # noqa: E402
import marionnette as mo  # noqa: E402

bp = copies.bp


def journal(i):
    try:
        with open(os.path.join(essai_coop.COPIES, str(i), 'Binaries', 'Win32', 'coop.log'), encoding='utf-8',
                  errors='replace') as f:
            return [l.rstrip() for l in f if ' s : ' not in l]
    except OSError:
        return []


def epaules(s0, s1):
    """(visée du joueur 0, direction des épaules de sa marionnette dans la copie 1), en degrés."""
    pm = essai_coop.marionnette_de(1)
    c = s1(f'lire {pm} SkeletalMeshComponent')['SkeletalMeshComponent']

    def os_(n):
        v = s1(f'appeler {c} GetBoneLocation {n} 0')['ReturnValue']
        return v['X'], v['Y']
    g, d = os_('GenericHumanLUpperarm'), os_('GenericHumanRUpperarm')
    face = math.degrees(math.atan2(d[1] - g[1], d[0] - g[0])) - 90
    visee = mo.pose(s0, mo.pion_du_joueur(s0))[1][1] * 360 / 65536
    return round((visee + 540) % 360 - 180), round((face + 540) % 360 - 180)


def arme_marionnette(s1):
    """Acteur de l'arme de la marionnette dans la copie 1 : visible, maillage d'arme vue de l'extérieur (_TP)."""
    for o in s1('objets XReactiveSkeletalMeshActor 400'):
        if not o.startswith('Master_P.') or s1(f'lire {o} bHidden')['bHidden']:
            continue
        c = s1(f'lire {o} SkeletalMeshComponent')['SkeletalMeshComponent']
        if c != 'None' and '_TP' in s1(f'lire {c} SkeletalMesh')['SkeletalMesh']:
            return o
    return None


def canon(s0, s1):
    """Axe du canon de l'arme de la marionnette (axe X de l'acteur) contre la visée du joueur 0 : lacet, tangage et
    écart total en degrés (None sans arme visible)."""
    a = arme_marionnette(s1)
    if not a:
        return None
    p, y, _ = mo.pose(s1, a)[1]
    r = s0('lire pc XPrivateLocalRotation')['XPrivateLocalRotation']

    def deg(u):
        return (u * 360 / 65536 + 540) % 360 - 180
    dl, dt = abs((deg(y) - deg(r['Yaw']) + 540) % 360 - 180), abs(deg(p) - deg(r['Pitch']))
    return {'lacet': round(deg(y), 1), 'tangage': round(deg(p), 1), 'visee_lacet': round(deg(r['Yaw']), 1),
            'visee_tangage': round(deg(r['Pitch']), 1), 'ecart': round(math.hypot(dl, dt), 1)}


def arme_en_main(s0):
    w = s0('lire {} CurrentRHWeapon'.format(mo.pion_du_joueur(s0)))['CurrentRHWeapon']
    return w, s0(f'lire {w} ObjectArchetype')['ObjectArchetype']


def essai_une_arme(s0, s1, sortie, nom):
    """Captures au repos et au tir, mesure des épaules ; rend le compte rendu de cette arme."""
    for _ in range(4):  # juste après le chargement, la rotation écrite ne prend pas toujours du premier coup
        cadrer(s1, s0, 300)
        time.sleep(1.5)  # le corps se tourne en douceur vers la visée
        v, f = epaules(s0, s1)
        cn = canon(s0, s1)
        if abs(v + 90) < 5 and cn and cn['ecart'] <= 10:
            break
    bp.capturer(s1, os.path.join(sortie, f'{nom}_repos.png'))
    w, _ = arme_en_main(s0)
    avant = s0(f'lire {w} LastFiredTime')['LastFiredTime']
    tire = False
    for _ in range(3):  # arme pas encore prête (équipement en cours) : on réessaie
        s0('appeler pc StartFireWeapon 0')
        for k in range(4):
            time.sleep(0.06)
            bp.capturer(s1, os.path.join(sortie, f'{nom}_tir_{k}.png'))
        s0('appeler pc StopFireWeapon')
        time.sleep(0.8)
        tire = s0(f'lire {w} LastFiredTime')['LastFiredTime'] != avant
        if tire:
            break
    ecart = abs((f - v + 540) % 360 - 180)  # noté seulement : de trois quarts, les épaules ne font plus face
    # armes de la marionnette : acteurs à maillage (comme elle) portant un maillage d'arme vue de l'extérieur
    visibles = []
    for o in s1('objets XReactiveSkeletalMeshActor 400'):
        if not o.startswith('Master_P.') or s1(f'lire {o} bHidden')['bHidden']:
            continue
        c = s1(f'lire {o} SkeletalMeshComponent')['SkeletalMeshComponent']
        if c != 'None' and '_TP' in s1(f'lire {c} SkeletalMesh')['SkeletalMesh']:
            visibles.append(o)
    return {'visee': v, 'epaules': f, 'ecart_epaules': ecart, 'canon': cn, 'tir_copie0': tire,
            'armes_visibles_sur_la_marionnette': len(visibles),
            'ok': bool(cn) and cn['ecart'] <= 10 and tire and len(visibles) == 1}


def cadrer(s1, s0, distance=170.0):
    """Caméra de la copie 1 devant la marionnette, le joueur 0 de profil pour elle. Rend la pose de la marionnette."""
    m = essai_coop.marionnette_de(1)
    mp = mo.pose(s1, m)[0]
    p1 = mo.pion_du_joueur(s1)
    z1 = mo.pose(s1, p1)[0][2]
    oeil = (mp[0] + distance, mp[1] + 40, z1)
    s1('ecrire {} XPrivateLocalLocation {:.1f},{:.1f},{:.1f}'.format(p1, *oeil))
    # le joueur 0 regarde vers -Y (de profil, canon vers la gauche de l'image)
    s0('ecrire pc XPrivateLocalRotation 0,{},0'.format(int(-math.pi / 2 / (2 * math.pi) * 65536) & 0xffff))
    time.sleep(0.5)
    yeux = s1('etat')['camera']['locale']['position']
    s1('ecrire pc XPrivateLocalRotation {},{},0'.format(*bot.angles(yeux, (mp[0], mp[1], mp[2] + 100))))
    time.sleep(0.4)
    return mp


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    sauvegarde = args[0] if args else 'TWN3'
    sortie = os.path.join(DEPOT, 'local', 'essais', datetime.datetime.now().strftime('%Y%m%d_%H%M%S') + '_arme')
    os.makedirs(sortie, exist_ok=True)
    resultat = {'debut': datetime.datetime.now().isoformat(timespec='seconds'), 'sauvegarde': sauvegarde}
    avant = essai_coop.empreintes()
    fin = threading.Event()
    try:
        if '--deja' not in sys.argv:
            resultat['mondes'] = demarrer.demarrer(sauvegarde, 2)
        threading.Thread(target=essai_ennemis.soigner, args=([copies.sonde(0), copies.sonde(1)], fin),
                         daemon=True).start()
        s0, s1 = copies.sonde(0), copies.sonde(1)
        limite = time.time() + 90
        while time.time() < limite and not any('arme du partenaire' in l for l in journal(1)):
            time.sleep(2)
        # première arme (le pistolet à la gare), puis une arme à deux mains par NextWeapon
        time.sleep(5)  # copies tout juste en jeu : arme en train d'être équipée
        resultat['armes'] = {'premiere': essai_une_arme(s0, s1, sortie, 'arme1')}
        for k in range(5):
            s0('appeler pc NextWeapon')
            time.sleep(3)
            if 'MachineGun' in arme_en_main(s0)[1] or 'Carbine' in arme_en_main(s0)[1]:
                break
        resultat['armes']['deuxieme_modele'] = arme_en_main(s0)[1]
        time.sleep(2)
        resultat['armes']['deuxieme'] = essai_une_arme(s0, s1, sortie, 'arme2')
        resultat['arme_copie1'] = [l for l in journal(1) if 'arme' in l or 'tenue' in l]
        resultat['journal_tirs'] = {i: [l for l in journal(i) if 'tir' in l] for i in (0, 1)}
        resultat['ok_arme'] = sum('dans sa main' in l for l in resultat['arme_copie1']) >= 2
        resultat['ok_tir'] = any('premier tir du partenaire' in l for l in resultat['journal_tirs'][1])  # coop.cpp, ArmeEtTirs
        resultat['ok_visee'] = resultat['armes']['premiere']['ok'] and resultat['armes']['deuxieme']['ok']
        # fin du monde avec les armes de la marionnette en place (quitter le jeu) : la copie 1 doit se fermer sans
        # plantage (un vrai modèle d'arme sans arme plantait à sa destruction)
        if '--garder' not in sys.argv:
            try:
                s1('appeler pc ConsoleCommand exit 0')
            except Exception:  # noqa: BLE001 (le jeu se ferme pendant la réponse)
                pass
            time.sleep(8)
    except Exception as x:  # noqa: BLE001
        resultat['erreur'] = repr(x)
        resultat['trace'] = traceback.format_exc().splitlines()[-6:]
        print('erreur :', x, flush=True)
    finally:
        fin.set()
        for i in (0, 1):
            p = os.path.join(essai_coop.COPIES, str(i), 'Binaries', 'Win32', 'plantage.log')
            if os.path.exists(p) and os.path.getsize(p):
                with open(p, encoding='utf-8', errors='replace') as f:
                    resultat[f'plantage_{i}'] = f.read()[:600]
        if '--garder' not in sys.argv:
            resultat['arret'] = demarrer.gamepool('down')[1].splitlines()[-1:]
        apres = essai_coop.empreintes()
        resultat['fichiers_du_joueur_changes'] = sorted(f for f in set(avant) | set(apres) if avant.get(f) != apres.get(f))
        resultat['resultat'] = 'OK' if (resultat.get('ok_arme') and resultat.get('ok_tir') and resultat.get('ok_visee') and
                                        not resultat['fichiers_du_joueur_changes'] and
                                        not any(k.startswith('plantage') for k in resultat)) else 'ECHEC'
        with open(os.path.join(sortie, 'resultat.json'), 'w', encoding='utf-8') as f:
            json.dump(resultat, f, indent=1, ensure_ascii=False)
        print(json.dumps(resultat, indent=1, ensure_ascii=False))
        print('sortie :', sortie)
    sys.exit(0 if resultat['resultat'] == 'OK' else 1)


if __name__ == '__main__':
    main()
