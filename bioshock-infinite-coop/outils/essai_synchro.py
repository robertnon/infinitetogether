"""Essai de la synchro des déplacements : le joueur 0 bouge avec de vrais contrôles, sa marionnette (copie 1) suit-elle ?

    python -I outils/essai_synchro.py [sauvegarde] [--deja] [--garder]
    # sauvegarde : préfixe, TWN2 par défaut (Columbia, pas d'ennemi au début) ; --deja : copies déjà lancées

Le joueur de la copie 0 est piloté par son PlayerInput (aBaseY, aStrafe, écrits à chaque tour) et par la rotation de
son contrôleur : avancer, reculer, pas de côté, courir, tourner sur place, s'arrêter ; il est reposé à son point de
départ avant chaque groupe de mouvements, regard tourné pour avoir de la place (CAP_RETOURS). Pendant ce temps, on échantillonne
sa pose (copie 0) et celle de sa marionnette (copie 1), horodatées. Pour chaque mouvement :
- retard : décalage dans le temps qui rapproche le plus la marionnette du joueur (0 à 400 ms) ;
- écart de position avec ce retard compensé (moyen, max), et sans (« brut ») ;
- à-coups : part des échantillons où la marionnette ne bouge pas alors que le joueur bouge ;
- sauts : relevés où la marionnette va bien plus vite que le joueur dans les 0,45 s d'avant (téléportation visible) ;
- bassin : écart horizontal max entre le bassin (os GenericHumanPelvis) et la marionnette (déplacement propre aux
  animations : jusqu'à 418 unités avant bZeroRootTranslation) ;
- écart de lacet entre le corps de la marionnette et le regard du joueur : attendu nul sans arme, sauf en pas de côté
  (45°, le corps se tourne à moitié vers le pas) et en avançant de biais (le corps suit la marche).
Sortie : local/essais/<date>_synchro/ (resultat.json, echantillons.json).
"""
import bisect
import datetime
import json
import math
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
import marionnette as mo  # noqa: E402

# Parcours qui revient à son point de départ (à 650 unités/s, 3 s tout droit faisaient tomber de l'île).
MOUVEMENTS = [
    ('retour_0', 1.0, 0, 0, False, 0),
    ('arret_initial', 1.5, 0, 0, False, 0),
    ('avancer', 2.0, 1, 0, False, 0),
    ('arret_1', 1.0, 0, 0, False, 0),
    ('reculer', 2.0, -1, 0, False, 0),
    ('retour_cote', 1.0, 0, 0, False, 0),
    ('pas_de_cote_droite', 2.0, 0, 1, False, 0),
    ('pas_de_cote_gauche', 2.0, 0, -1, False, 0),
    ('diagonale_avant', 1.5, 1, 1, False, 0),
    ('diagonale_arriere', 1.5, -1, -1, False, 0),
    ('retour_1', 1.0, 0, 0, False, 0),
    ('courir', 1.5, 1, 0, True, 0),
    ('reculer_retour', 1.5, -1, 0, False, 0),
    ('arret_2', 1.0, 0, 0, False, 0),
    ('tourner_sur_place', 3.0, 0, 0, False, 120),
    ('avancer_en_tournant', 3.0, 1, 0, False, 120),
    ('retour_2', 1.0, 0, 0, False, 0),
    ('sauter', 1.5, 0, 0, False, 0),
    ('accroupi_arret', 1.5, 0, 0, False, 0),
    ('accroupi_avancer', 1.5, 1, 0, False, 0),
    ('accroupi_reculer', 1.5, -1, 0, False, 0),
    ('arret_final', 1.5, 0, 0, False, 0),
]
# retour_N : le joueur est reposé à son point de départ, regard d'origine (pas mesuré). Sans ces retours, il finissait
# ses pas de côté et diagonales contre des obstacles, à un endroit qui variait d'un essai à l'autre : soit bloqué pendant
# la course (13 à 27 unités/s), soit en pleine course jusqu'à un mur (arrêt net : faux saut de la marionnette, qui le
# suit avec un peu de retard), puis sautant sous un obstacle (saut de 8 à 63 unités au lieu de 200 : pas d'animation de
# chute). Échecs relevés du 5 au 7/11 : tous dus à ce parcours (la marionnette suivait chaque fois le joueur).
# Regard de chaque retour : celui de la sauvegarde tourné de tant de degrés (plus --cap=N, pour sonder). Relevé le 7/11
# (vitesse du joueur) : à 0°, avancer et courir 700, mais pas de côté à droite 124 (bloqué) ; à 45°, pas de côté 553 et
# 476, diagonales 443 et 519, mais avancer 320 ; à 135° ou 315°, l'un des pas de côté ou des diagonales bloqué.
CAP_RETOURS = {'retour_0': 0, 'retour_cote': 45, 'retour_1': 0, 'retour_2': 0}
# action au début d'un mouvement (Pawn.DoJump, XPlayerController.ToggleCrouch)
ACTIONS = {'sauter': ['appeler {pion} DoJump 0'], 'accroupi_arret': ['appeler pc ToggleCrouch'],
           'arret_final': ['appeler pc ToggleCrouch']}
# animation attendue (début du nom de séquence) sur la marionnette pendant le mouvement
# (au pas normal, la marche est un trot : marche et course mêlées, la course domine souvent ; noms comparés sans
# casse : la course du fusil à pompe s'appelle runFwd_AlternateA)
ANIMS = {'sauter': ('Falling', 'Land'), 'accroupi_arret': ('CrouchIdle',), 'accroupi_avancer': ('CrouchWalkFwd',),
         'accroupi_reculer': ('CrouchWalkBwd',), 'avancer': ('WalkFwd', 'RunFwd'), 'courir': ('RunFwd',)}
# Verdict, d'après les mesures du 31/10 (écart moyen 1,2 à 4,9 unités, aucun à-coup) avec de la marge : un mouvement
# échoue au-delà de ces seuils, ou si l'animation attendue n'a jamais été jouée.
SEUIL_ECART_MOYEN = 25.0
SEUIL_A_COUPS = 0.1


def verdict(mouvements):
    fautes = []
    for nom, r in mouvements.items():
        if r['ecart_moyen'] is not None and r['ecart_moyen'] > SEUIL_ECART_MOYEN:
            fautes.append(f'{nom} : écart moyen {r["ecart_moyen"]}')
        if r['a_coups'] > SEUIL_A_COUPS:
            fautes.append(f'{nom} : à-coups {r["a_coups"]}')
        if r['sauts']:
            fautes.append(f'{nom} : {r["sauts"]} saut(s)')
        if r['anim_ok'] is False:
            fautes.append(f'{nom} : animation attendue absente ({r["anims"]})')
    return fautes


def lacet(u):
    return (u * 360 / 65536 + 540) % 360 - 180


def ecart_angle(a, b):
    return abs((a - b + 540) % 360 - 180)


class Pilote:
    """Écrit les contrôles du joueur 0 en continu (son propre tube)."""

    def __init__(self):
        self.base_y = self.strafe = 0
        self.course = False
        self.rotation = 0.0  # degrés/s
        self.fin = threading.Event()
        self.lacet = None

    def boucle(self):
        s = copies.sonde(0)
        pi = s('lire pc PlayerInput')['PlayerInput']
        r = s('lire pc XPrivateLocalRotation')['XPrivateLocalRotation']
        self.lacet = r['Yaw']
        t, en_course = time.time(), False
        while not self.fin.is_set():
            # regard réécrit au plus toutes les 30 ms : à chaque tour, avec l'entrée, la boucle allait deux fois moins
            # vite et l'entrée n'était plus réécrite à chaque image (avancer en tournant : 92 unités/s au lieu de 700)
            if self.rotation and time.time() - t >= 0.03:
                dt, t = time.time() - t, time.time()
                self.lacet = (self.lacet + self.rotation * dt * 65536 / 360) % 65536
                s('ecrire pc XPrivateLocalRotation 0,{},0'.format(int(self.lacet)))
            elif not self.rotation:
                t = time.time()
            if self.base_y:
                s(f'ecrire {pi} aBaseY {self.base_y}')
            if self.strafe:
                s(f'ecrire {pi} aStrafe {self.strafe}')
            if self.course != en_course:  # XPlayerController.StartSprint / StopSprint
                s('appeler pc ' + ('StartSprint' if self.course else 'StopSprint'))
                en_course = self.course
            if not (self.base_y or self.strafe or self.rotation):
                time.sleep(0.01)  # immobile ; sinon pas de pause : l'entrée doit être réécrite à chaque image
                # (time.sleep(0.004) dure ~15 ms sous Windows : le joueur n'avançait qu'à 31 unités/s)
        s(f'ecrire {pi} aBaseY 0')
        s(f'ecrire {pi} aStrafe 0')


def echantillonner(fin, sortie_ech, marionnette):
    s0, s1 = copies.sonde(0), copies.sonde(1)
    p0 = mo.pion_du_joueur(s0)
    maillage0 = s0(f'lire {p0} Mesh')['Mesh']
    corps = s1(f'lire {marionnette} SkeletalMeshComponent')['SkeletalMeshComponent']
    # deux nœuds, enfants du nœud de mélange (fondus) : on lit celui qui domine (« Idle » : enfant 1, « Talking » : 2)
    arbre = s1(f'lire {corps} Animations')['Animations']
    noeuds = {s1(f'lire {o} NodeName')['NodeName']: o for o in s1('objets AnimNodeSequence 5000') if o.startswith(arbre + '.')}
    melange = ([o for o in s1('objets AnimNodeBlendPerBone 300') if o.startswith(arbre + '.')] or [None])[0]
    while not fin.is_set():
        t0 = time.time()
        (x, y, z), (pi_, ya, ro), sec0 = mo.pose(s0, p0)
        regard = s0('lire pc XPrivateLocalRotation')['XPrivateLocalRotation']['Yaw']
        pieds = s0(f'lire {maillage0} Translation')['Translation']['Z']  # change accroupi
        t1 = time.time()
        (mx, my, mz), (mp, myaw, mr), sec1 = mo.pose(s1, marionnette)
        b = s1(f'appeler {corps} GetBoneLocation GenericHumanPelvis 0')['ReturnValue']
        enfant2 = melange and s1(f'lire {melange} Child2Weight')['Child2Weight'] >= 0.5
        noeud = noeuds.get('Talking' if enfant2 else 'Idle') or list(noeuds.values())[0]
        anim = s1(f'lire {noeud} AnimSeqName')['AnimSeqName']
        t2 = time.time()
        if not (x or y or z) or not (mx or my or mz):
            continue  # pose lue à (0, 0, 0) de temps en temps : relevé écarté
        sortie_ech.append({'t_joueur': (t0 + t1) / 2, 'joueur': (x, y, z + pieds), 'regard': regard, 'section_joueur': sec0,
                           't_marionnette': (t1 + t2) / 2, 'marionnette': (mx, my, mz), 'lacet_marionnette': myaw,
                           'section_marionnette': sec1, 'bassin': math.dist((b['X'], b['Y']), (mx, my)), 'anim': anim})


def analyser(ech, debut_mvt, dz):
    """Statistiques par mouvement à partir des échantillons."""
    tj = [e['t_joueur'] for e in ech]

    def joueur_a(t):
        i = bisect.bisect_left(tj, t)
        if i <= 0 or i >= len(tj):
            return None
        a, b = ech[i - 1], ech[i]
        k = (t - a['t_joueur']) / max(b['t_joueur'] - a['t_joueur'], 1e-6)
        return [a['joueur'][j] + (b['joueur'][j] - a['joueur'][j]) * k for j in range(3)]

    def v_joueur_max(t_a, t_b):
        # vitesse la plus haute du joueur sur [t_a - 0,45 s, t_b] : la marionnette le suit avec jusqu'à 400 ms de retard
        # (comparée au joueur au même instant, elle « sautait » quand lui s'arrêtait net devant un obstacle)
        i, j = bisect.bisect_left(tj, t_a - 0.45), bisect.bisect_right(tj, t_b)
        pts = ech[max(i - 1, 0):j + 1]
        return max((math.dist(a['joueur'][:2], b['joueur'][:2]) / max(b['t_joueur'] - a['t_joueur'], 1e-3)
                    for a, b in zip(pts, pts[1:])), default=0.0)

    resultats = {}
    for n, (nom, t_debut, t_fin) in enumerate(debut_mvt):
        if nom.startswith('retour_'):
            continue
        sel = [e for e in ech if t_debut + 0.3 <= e['t_marionnette'] <= t_fin]  # 0,3 s pour entrer dans le mouvement
        if len(sel) < 5:
            continue

        def erreurs(retard):
            r = []
            for e in sel:
                j = joueur_a(e['t_marionnette'] - retard)
                if j:
                    m = e['marionnette']
                    r.append(math.dist(j, m))  # 'joueur' est déjà aux pieds (centre + Mesh.Translation du moment)
            return r
        brut = erreurs(0.0)
        meilleur = min((sum(erreurs(r / 1000)) / max(len(erreurs(r / 1000)), 1), r) for r in range(0, 401, 10))
        comp = erreurs(meilleur[1] / 1000)
        # à-coups : la marionnette ne bouge pas (< 0,5 unité entre deux échantillons) alors que le joueur bouge
        immobiles, mobiles = 0, 0
        for a, b in zip(sel, sel[1:]):
            if math.dist(a['joueur'], b['joueur']) > 2:
                mobiles += 1
                if math.dist(a['marionnette'], b['marionnette']) < 0.5:
                    immobiles += 1
        # sauts : la marionnette va bien plus vite que le joueur entre deux relevés (téléportation visible)
        sauts, v_max = 0, 0.0
        for a, b in zip(sel, sel[1:]):
            dt = b['t_marionnette'] - a['t_marionnette']
            if dt <= 0:
                continue
            vm = math.dist(a['marionnette'][:2], b['marionnette'][:2]) / dt
            vj = v_joueur_max(a['t_marionnette'], b['t_marionnette'])
            v_max = max(v_max, vm)
            if vm > 1.8 * max(vj, 300) and vm > 900:
                sauts += 1
        bassin = max(e.get('bassin', 0) for e in sel)
        anims = sorted({e.get('anim') for e in sel})
        attendue = ANIMS.get(nom)
        anim_ok = None if not attendue else any(a and a.lower().startswith(tuple(x.lower() for x in attendue)) for a in anims)
        lacets = [ecart_angle(lacet(e['lacet_marionnette']), lacet(e['regard'])) for e in sel]
        vitesse = 0.0
        if len(sel) > 1:
            vitesse = math.dist(sel[0]['joueur'], sel[-1]['joueur']) / max(sel[-1]['t_joueur'] - sel[0]['t_joueur'], 1e-6)
        resultats[nom] = {
            'echantillons': len(sel), 'vitesse_joueur': round(vitesse),
            'retard_ms': meilleur[1],
            'ecart_moyen': round(sum(comp) / len(comp), 1) if comp else None,
            'ecart_max': round(max(comp), 1) if comp else None,
            'ecart_brut_moyen': round(sum(brut) / len(brut), 1) if brut else None,
            # (au moins 10 relevés en mouvement : en « avancer en tournant », le joueur n'avance presque pas, une seule
            # image de retard de la marionnette donnait 1 sur 8)
            'a_coups': round(immobiles / mobiles, 2) if mobiles >= 10 else 0.0, 'mobiles': mobiles, 'sauts': sauts,
            'vitesse_max_marionnette': round(v_max), 'bassin_max': round(bassin, 1), 'anims': anims, 'anim_ok': anim_ok,
            'lacet_moyen': round(sum(lacets) / len(lacets), 1), 'lacet_max': round(max(lacets), 1)}
    return resultats


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    sauvegarde = args[0] if args else 'TWN2'
    sortie = os.path.join(DEPOT, 'local', 'essais', datetime.datetime.now().strftime('%Y%m%d_%H%M%S') + '_synchro')
    os.makedirs(sortie, exist_ok=True)
    resultat = {'debut': datetime.datetime.now().isoformat(timespec='seconds'), 'sauvegarde': sauvegarde}
    avant = essai_coop.empreintes()
    fin = threading.Event()
    pilote = Pilote()
    ech = []
    try:
        if '--deja' not in sys.argv:
            resultat['mondes'] = demarrer.demarrer(sauvegarde, 2)
        s1 = copies.sonde(1)
        limite = time.time() + 60
        marionnette = None
        while time.time() < limite and not marionnette:
            marionnette = essai_coop.marionnette_de(1)
            time.sleep(1)
        if not marionnette:
            raise RuntimeError('pas de marionnette dans la copie 1')
        dz = essai_coop.pieds(s1)
        time.sleep(3)
        threading.Thread(target=pilote.boucle, daemon=True).start()
        threading.Thread(target=echantillonner, args=(fin, ech, marionnette), daemon=True).start()
        time.sleep(1)
        bornes = []
        s0 = copies.sonde(0)
        pion0 = mo.pion_du_joueur(s0)
        depart = mo.pose(s0, pion0)
        cap = next((float(a.split('=')[1]) for a in sys.argv[1:] if a.startswith('--cap=')), 0.0)
        regard_sauvegarde = s0('lire pc XPrivateLocalRotation')['XPrivateLocalRotation']['Yaw']
        for nom, duree, by, st, course, rot in MOUVEMENTS:
            if nom.startswith('retour_'):
                regard0 = int(regard_sauvegarde + (cap + CAP_RETOURS[nom]) * 65536 / 360) % 65536
                mo.poser(s0, pion0, depart[0], depart[1], depart[2])
                s0(f'ecrire pc XPrivateLocalRotation 0,{regard0},0')
                pilote.lacet = regard0
            for action in ACTIONS.get(nom, []):
                s0(action.format(pion=pion0))
            pilote.base_y, pilote.strafe, pilote.course, pilote.rotation = by, st, course, rot
            t = time.time()
            time.sleep(duree)
            bornes.append((nom, t, time.time()))
            print(nom, 'fait', flush=True)
        pilote.base_y = pilote.strafe = pilote.rotation = 0
        pilote.course = False
        time.sleep(1)
        fin.set()
        pilote.fin.set()
        time.sleep(0.5)
        resultat['frequence_echantillons'] = round(len(ech) / max(ech[-1]['t_marionnette'] - ech[0]['t_marionnette'], 1), 1)
        resultat['mouvements'] = analyser(ech, bornes, dz)
        with open(os.path.join(sortie, 'echantillons.json'), 'w', encoding='utf-8') as f:
            json.dump({'bornes': bornes, 'dz': dz, 'echantillons': ech}, f)
    except Exception as x:  # noqa: BLE001
        resultat['erreur'] = repr(x)
        print('erreur :', x, flush=True)
    finally:
        fin.set()
        pilote.fin.set()
        if '--garder' not in sys.argv:
            resultat['arret'] = demarrer.gamepool('down')[1].splitlines()[-1:]
        apres = essai_coop.empreintes()
        resultat['fichiers_du_joueur_changes'] = sorted(f for f in set(avant) | set(apres) if avant.get(f) != apres.get(f))
        resultat['fautes'] = verdict(resultat.get('mouvements', {}))
        resultat['resultat'] = 'OK' if (resultat.get('mouvements') and not resultat['fautes'] and not resultat.get('erreur')
                                        and not resultat['fichiers_du_joueur_changes']) else 'ECHEC'
        with open(os.path.join(sortie, 'resultat.json'), 'w', encoding='utf-8') as f:
            json.dump(resultat, f, indent=1, ensure_ascii=False)
        for nom, r in resultat.get('mouvements', {}).items():
            print(f"{nom:22s} v={r['vitesse_joueur']:4d}  retard {r['retard_ms']:3d} ms  écart {r['ecart_moyen']} "
                  f"(max {r['ecart_max']}, brut {r['ecart_brut_moyen']})  à-coups {r['a_coups']}  sauts {r['sauts']}  bassin {r['bassin_max']}  lacet {r['lacet_moyen']} "
                  f"(max {r['lacet_max']})  anims {r['anims']}{'' if r['anim_ok'] is None else (' OK' if r['anim_ok'] else ' MANQUE')}")
        print('échantillons/s', resultat.get('frequence_echantillons'), '| fichiers du joueur changés :',
              resultat['fichiers_du_joueur_changes'] or 'aucun', '| erreur :', resultat.get('erreur'))
        print('fautes :', resultat['fautes'] or 'aucune', '| résultat :', resultat['resultat'])
        print('sortie :', sortie)
    sys.exit(0 if resultat['resultat'] == 'OK' else 1)


if __name__ == '__main__':
    main()
