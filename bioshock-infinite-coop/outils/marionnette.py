"""Premier jalon coop : le Booker d'une copie apparaît comme marionnette dans l'autre.

Tout passe par les tubes bi_sonde des copies (outils/copies.py) ; pas encore de réseau.

    python -I outils/marionnette.py creer 0            # fait apparaître la marionnette dans la copie 0
    python -I outils/marionnette.py suivre 1 0 60       # pendant 60 s, la marionnette de 0 suit le joueur de 1
    python -I outils/marionnette.py cercle 1 0          # test : le joueur de 1 fait un cercle, la marionnette suit

Positions : BioShock place les acteurs dans des « sections flottantes » (barque, îles de Columbia). On copie la
position et la rotation locales et l'indice de section : la marionnette suit la même section dans l'autre copie.
Les fonctions de déplacement du jeu (XSetLocalLocationAndMoveActor, Move) renvoient False quand on les appelle par
le tube ; on écrit donc XPrivateLocalLocation / XPrivateLocalRotation, puis ForceUpdateComponents.
"""
import json
import math
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import copies  # noqa: E402

CLASSE = 'XCore.XHuman'
ARCHETYPE = 'Arc_XPlayer.XPlayerPawn'      # pion du joueur : mêmes composants
MAILLAGE = 'Booker.Booker_MESH'             # Booker complet (l'archétype porte le modèle à la première personne)
ETAT = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'local', 'marionnettes.json')


def pion_du_joueur(s):
    return s('lire pc Pawn')['Pawn']


def pose(s, pion):
    """(x, y, z), (pitch, yaw, roll) locaux, indice de section."""
    l = s(f'appeler {pion} XGetFloatingLocation')['ReturnValue']
    r = s(f'appeler {pion} XGetFloatingRotation')['ReturnValue']
    v, o = l['LocalVector'], r['LocalRotator']
    return (v['X'], v['Y'], v['Z']), (o['Pitch'], o['Yaw'], o['Roll']), l['SectionIndex']


def poser(s, acteur, position, rotation, section=None):
    """Place un acteur par écriture directe de sa pose locale (et change de section si besoin)."""
    if section is not None and s(f'appeler {acteur} GetFloatingSectionIndex')['ReturnValue'] != section:
        s(f'appeler {acteur} MoveToFloatingSection {section}')
    s('ecrire {} XPrivateLocalLocation {:.3f},{:.3f},{:.3f}'.format(acteur, *position))
    s('ecrire {} XPrivateLocalRotation {},{},{}'.format(acteur, *(int(a) for a in rotation)))
    s(f'appeler {acteur} ForceUpdateComponents 0 1')


def lire_etat():
    try:
        with open(ETAT, encoding='utf-8') as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def creer(i):
    """Fait apparaître la marionnette à côté du joueur de la copie i ; renvoie son chemin."""
    s = copies.sonde(i)
    p, r, sec = pose(s, pion_du_joueur(s))
    m = s('appeler pc Spawn {} None None {:.3f},{:.3f},{:.3f} {},{},{} {} 1 {}'.format(
        CLASSE, p[0] + 80, p[1], p[2], *(int(a) for a in r), ARCHETYPE, sec))['ReturnValue']
    if not m or m == 'None':
        raise SystemExit('Spawn a échoué')
    maillage = s(f'lire {m} Mesh')['Mesh']
    s(f'appeler {maillage} SetSkeletalMesh {MAILLAGE}')
    s(f'appeler {m} SetCollision 0 0 0')
    s(f'ecrire {m} bCollideWorld 0')
    e = lire_etat()
    e[str(i)] = m
    os.makedirs(os.path.dirname(ETAT), exist_ok=True)
    with open(ETAT, 'w', encoding='utf-8') as f:
        json.dump(e, f, indent=1)
    print(f'copie {i} : marionnette {m}')
    return m


def marionnette_de(i):
    m = lire_etat().get(str(i))
    if not m:
        raise SystemExit(f'pas de marionnette dans la copie {i} (lancer « creer {i} »)')
    return m


def suivre(source, cible, duree):
    """La marionnette de la copie cible suit le joueur de la copie source pendant duree secondes."""
    s, c = copies.sonde(source), copies.sonde(cible)
    pion, m = pion_du_joueur(s), marionnette_de(cible)
    fin, n, t0 = time.time() + duree, 0, time.time()
    while time.time() < fin:
        poser(c, m, *pose(s, pion))
        n += 1
    print(f'{n} mises à jour en {time.time() - t0:.1f} s ({n / (time.time() - t0):.1f} par seconde)')


def cercle(source, cible, rayon=60.0, tours=2, pas=24, tolerance=1.0):
    """Test de sortie : le joueur de source décrit un cercle ; à chaque pas, la marionnette de cible doit être à
    sa position (écart < tolerance unités UE3) et dans la même section. Le joueur revient à sa place à la fin."""
    s, c = copies.sonde(source), copies.sonde(cible)
    pion, m = pion_du_joueur(s), marionnette_de(cible)
    centre, rot, sec = pose(s, pion)
    ecarts, t0 = [], time.time()
    try:
        for k in range(tours * pas):
            a = 2 * math.pi * k / pas
            voulu = (centre[0] + rayon * math.cos(a), centre[1] + rayon * math.sin(a), centre[2])
            poser(s, pion, voulu, (rot[0], (rot[1] + int(65536 * k / pas)) % 65536, rot[2]))
            p, r, sec_s = pose(s, pion)                       # ce que le jeu de source a vraiment pris
            poser(c, m, p, r, sec_s)
            q, rq, sec_c = pose(c, m)
            ecarts.append((math.dist(p, q), abs(((r[1] - rq[1]) + 32768) % 65536 - 32768), sec_s == sec_c,
                           math.dist(p, voulu)))
    finally:
        poser(s, pion, centre, rot)
    duree = time.time() - t0
    pos = max(e[0] for e in ecarts)
    lacet = max(e[1] for e in ecarts)
    sections = all(e[2] for e in ecarts)
    suivi_source = max(e[3] for e in ecarts)
    ok = pos < tolerance and lacet <= 1 and sections and suivi_source < tolerance
    print(json.dumps({'pas': len(ecarts), 'duree_s': round(duree, 1), 'par_seconde': round(len(ecarts) / duree, 1),
                      'ecart_position_max': round(pos, 3), 'ecart_lacet_max': lacet, 'memes_sections': sections,
                      'source_suit_le_cercle_max': round(suivi_source, 3), 'resultat': 'OK' if ok else 'ECHEC'}))
    return ok


def main():
    a = sys.argv[1:]
    if not a:
        sys.exit(__doc__)
    if a[0] == 'creer':
        creer(int(a[1]))
    elif a[0] == 'suivre':
        suivre(int(a[1]), int(a[2]), float(a[3]) if len(a) > 3 else 30.0)
    elif a[0] == 'cercle':
        sys.exit(0 if cercle(int(a[1]), int(a[2])) else 1)
    else:
        sys.exit(__doc__)


if __name__ == '__main__':
    main()
