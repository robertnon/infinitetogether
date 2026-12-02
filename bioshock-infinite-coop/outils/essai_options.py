"""Menu MULTIJOUEUR et ses réglages à Battleship Bay : pause au alt-tab, collisions, tir allié, par le vrai menu pause.

    python -I outils/essai_options.py [--deja] [--garder]
    # --deja : copies déjà lancées sur BW2 ; --garder : copies laissées ouvertes

Les touches sont postées à la fenêtre de la copie 1 (PostMessage : elle ne prend pas le premier plan) : Échap ouvre le
menu pause, 2 flèches vers le bas + Entrée ouvrent MULTIJOUEUR (3ᵉ entrée), puis k flèches + Entrée choisissent la
k-ième entrée (le menu est rouvert curseur en haut après chaque choix), Échap referme.
1. Empreintes des fichiers du joueur (comme essai_coop.py) : identiques à la fin, sinon échec.
2. Menu : la page multijoueur est remplie (« menu pause rempli (multijoueur) »).
3. PAUSE AU ALT-TAB : sur OUI, la copie 1 qui perd le focus (WM_ACTIVATE / WM_ACTIVATEAPP / WM_KILLFOCUS postés)
   se met en pause et son heure s'arrête ; sur NON (par défaut), elle continue.
4. COLLISIONS : le joueur 1 marche droit sur le Booker du joueur 0 ; sur OUI il s'arrête à plus de 80 unités de lui,
   sur NON il le traverse (plus de 100 unités au-delà).
5. TIR ALLIÉ : le joueur 0 tire au fusil à pompe sur le Booker du joueur 1. Sur OUI : le joueur 1 perd des points,
   bouclier d'abord (encore entamé 2 s plus tard : la recharge attend 4 s après un coup), jamais sous 1 de vie, et au
   plus 2 500 points d'un coup ; sur NON : rien.
Sortie : local/essais/<date>_options/ (resultat.json, journaux).
"""
import ctypes
import datetime
import json
import math
import os
import re
import shutil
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
import essai_tirs  # noqa: E402
import fenetres  # noqa: E402
import vers_ponton  # noqa: E402

user32 = ctypes.windll.user32
VK = {'esc': 0x1B, 'down': 0x28, 'enter': 0x0D}
ENTREES = {'collisions': 0, 'tir allié': 1, 'pause au alt-tab': 2}
LIGNES = {'collisions': r'collisions avec le partenaire : (oui|non)', 'tir allié': r'tir allié : (oui|non)$',
          'pause au alt-tab': r'pause quand le jeu perd le focus : (oui|non)'}


def fenetre(copie):
    pids = fenetres.copies_en_cours()
    return {pids[p]: w for p, w in fenetres.fenetres(set(pids)).items()}[copie]


def touches(h, *noms):
    for n in noms:
        scan = user32.MapVirtualKeyW(VK[n], 0)
        user32.PostMessageW(h, 0x100, VK[n], 1 | (scan << 16))  # WM_KEYDOWN seul (avec WM_KEYUP, Échap refermait)
        time.sleep(0.8)


def reglage(h, nom):
    """État d'un réglage d'après le journal de la copie 1 (NON par défaut)."""
    m = re.findall(r'^coop : ' + LIGNES[nom], essai_coop.journal(1), re.M)
    return bool(m) and m[-1] == 'oui'


def regler(h, s1, nom, voulu):
    """Met le réglage sur voulu par le menu ; rend vrai si le journal le confirme. Une touche postée se perd parfois
    (vu une fois sur six juste après un tir) : jusqu'à trois essais, menu refermé entre deux."""
    for _ in range(3):
        if reglage(h, nom) == voulu:
            break
        touches(h, 'esc', 'down', 'down', 'enter', *(['down'] * ENTREES[nom]), 'enter', 'esc')
        time.sleep(0.5)
        if s1('etat')['pause']:  # menu resté ouvert
            touches(h, 'esc')
            time.sleep(0.5)
    if s1('etat')['pause']:
        touches(h, 'esc')
    return reglage(h, nom) == voulu


def focus(h, actif):
    if actif:
        user32.PostMessageW(h, 0x001C, 1, 0)  # WM_ACTIVATEAPP
        user32.PostMessageW(h, 0x0006, 1, 0)  # WM_ACTIVATE WA_ACTIVE
        user32.PostMessageW(h, 0x0007, 0, 0)  # WM_SETFOCUS
    else:
        user32.PostMessageW(h, 0x0006, 0, 0)
        user32.PostMessageW(h, 0x001C, 0, 0)
        user32.PostMessageW(h, 0x0008, 0, 0)  # WM_KILLFOCUS


def perte_focus(h, s1):
    """Pause et avance de l'heure de jeu dans la seconde qui suit une perte du focus."""
    focus(h, True)
    time.sleep(0.8)
    focus(h, False)
    time.sleep(0.5)
    a = s1('etat')['temps']
    time.sleep(1.0)
    e = s1('etat')
    r = {'pause': e['pause'], 'avance_s': round(e['temps'] - a, 2)}
    if e['pause']:  # le jeu a ouvert son menu pause
        touches(h, 'esc')
    focus(h, True)
    return r


def marcher_sur_marionnette(s0, s1):
    """Le joueur 1, posé à 400 unités du joueur 0, marche droit sur sa marionnette 3 s ; rend la plus petite distance
    restante le long de la marche (négative : traversée)."""
    m = essai_cible.marionnette(s1)
    p0, p1 = s0('lire pc Pawn')['Pawn'], s1('lire pc Pawn')['Pawn']
    L0 = s0(f'lire {p0} XPrivateLocalLocation')['XPrivateLocalLocation']
    s1(f'ecrire {p1} XPrivateLocalLocation {L0["X"]:.1f},{L0["Y"] + 400:.1f},{L0["Z"]:.1f}')
    time.sleep(1.5)
    M = s1(f'lire {m} XPrivateLocalLocation')['XPrivateLocalLocation']
    L1 = s1(f'lire {p1} XPrivateLocalLocation')['XPrivateLocalLocation']
    a = math.atan2(M['Y'] - L1['Y'], M['X'] - L1['X'])
    s1('ecrire pc XPrivateLocalRotation 0,%d,0' % (int(a * 32768 / math.pi) & 0xffff))
    pi = s1('lire pc PlayerInput')['PlayerInput']
    arret = threading.Event()

    def pousser():  # l'entrée doit être réécrite à chaque image
        s = copies.sonde(1)
        while not arret.is_set():
            s(f'ecrire {pi} aBaseY 1')

    th = threading.Thread(target=pousser)
    th.start()
    d = []
    try:
        fin = time.time() + 3.0
        while time.time() < fin:
            time.sleep(0.1)
            L = s1(f'lire {p1} XPrivateLocalLocation')['XPrivateLocalLocation']
            d.append((M['X'] - L['X']) * math.cos(a) + (M['Y'] - L['Y']) * math.sin(a))
    finally:
        arret.set()
        th.join()
        s1(f'ecrire {pi} aBaseY 0')
    return round(min(d))


def tir_sur_marionnette(s0, s1):
    """Le joueur 1 à 400 unités du joueur 0, qui tire une fois sur sa marionnette ; vie et bouclier du joueur 1."""
    p0, p1 = s0('lire pc Pawn')['Pawn'], s1('lire pc Pawn')['Pawn']
    L0 = s0(f'lire {p0} XPrivateLocalLocation')['XPrivateLocalLocation']
    s1(f'ecrire {p1} XPrivateLocalLocation {L0["X"] - 400:.1f},{L0["Y"]:.1f},{L0["Z"]:.1f}')
    time.sleep(6)  # bouclier rechargé (4 s sans coup)
    lire = lambda: (s1(f'lire {p1} XShield')['XShield'], s1(f'lire {p1} XHealth')['XHealth'])  # noqa: E731
    b0, v0 = lire()
    cam = s0('etat')['camera']['locale']['position']
    L1 = s1(f'lire {p1} XPrivateLocalLocation')['XPrivateLocalLocation']
    dx, dy, dz = L1['X'] - cam[0], L1['Y'] - cam[1], L1['Z'] + 10 - cam[2]
    s0('ecrire pc XPrivateLocalRotation %d,%d,0' % (int(math.atan2(dz, math.hypot(dx, dy)) * 32768 / math.pi) & 0xffff,
                                                   int(math.atan2(dy, dx) * 32768 / math.pi) & 0xffff))
    time.sleep(0.5)
    a = len(essai_coop.journal(1))
    essai_tirs.tirer(s0, 0.1)
    time.sleep(1.0)
    b1, v1 = lire()
    time.sleep(1.0)
    b2, v2 = lire()
    return {'bouclier': [round(b0), round(b1), round(b2)], 'vie': [round(v0), round(v1), round(v2)],
            'perdu': round(b0 + v0 - b1 - v1),
            'touche_notee': 'touché par le partenaire' in essai_coop.journal(1)[a:]}


def main():
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    sortie = os.path.join(DEPOT, 'local', 'essais', datetime.datetime.now().strftime('%Y%m%d_%H%M%S') + '_options')
    os.makedirs(sortie, exist_ok=True)
    resultat = {'debut': datetime.datetime.now().isoformat(timespec='seconds'), 'essais': []}
    avant = essai_coop.empreintes()

    def noter(nom, ok, detail):
        resultat['essais'].append({'nom': nom, 'ok': bool(ok), 'detail': detail})
        print(f'{nom:28s} {"OK" if ok else "ÉCHEC":6s} {detail}', flush=True)

    try:
        if '--deja' not in sys.argv:
            resultat['mondes'] = demarrer.demarrer('BW2', 2)
        if vers_ponton.marionnettes() is None:
            raise RuntimeError('marionnettes absentes')
        s0, s1 = copies.sonde(0), copies.sonde(1)
        s1('focus normal')
        h = fenetre(1)
        a = len(essai_coop.journal(1))
        for essai in range(3):  # une touche postée se perd parfois (juste après l'essai des tirs) : menu refermé, on refait
            touches(h, 'esc', 'down', 'down', 'enter')
            ok = 'menu pause rempli (multijoueur)' in essai_coop.journal(1)[a:]
            touches(h, 'esc')
            time.sleep(0.5)
            for _ in range(2):
                if s1('etat')['pause']:
                    touches(h, 'esc')
                    time.sleep(0.5)
            if ok:
                break
        noter('page MULTIJOUEUR', ok, f'remplie (essai {essai + 1})' if ok else 'pas de page multijoueur en 3 essais')
        # alt-tab
        ok = regler(h, s1, 'pause au alt-tab', True)
        r = perte_focus(h, s1)
        noter('alt-tab, réglage OUI', ok and r['pause'] and r['avance_s'] < 0.2, f'réglé {ok}, {r}')
        ok = regler(h, s1, 'pause au alt-tab', False)
        r = perte_focus(h, s1)
        noter('alt-tab, réglage NON', ok and not r['pause'] and r['avance_s'] > 0.5, f'réglé {ok}, {r}')
        # collisions
        ok = regler(h, s1, 'collisions', True)
        d = marcher_sur_marionnette(s0, s1)
        noter('collisions OUI', ok and d > 80, f'réglé {ok}, arrêté à {d} unités')
        ok = regler(h, s1, 'collisions', False)
        d = marcher_sur_marionnette(s0, s1)
        noter('collisions NON', ok and d < -100, f'réglé {ok}, plus près {d} unités (négatif : traversé)')
        # tir allié
        if not essai_tirs.prendre(s0, 'Shotgun'):
            raise RuntimeError('pas de fusil à pompe pour le joueur 0')
        time.sleep(3)
        ok = regler(h, s1, 'tir allié', True)
        t = tir_sur_marionnette(s0, s1)
        b, v = t['bouclier'], t['vie']
        noter('tir allié OUI', ok and t['touche_notee'] and 0 < t['perdu'] <= 2500 and b[1] < b[0] and b[2] < b[0] - 1
              and v[2] >= 1 and (v[1] == v[0] or b[1] < 1), f'réglé {ok}, {t}')
        ok = regler(h, s1, 'tir allié', False)
        t = tir_sur_marionnette(s0, s1)
        noter('tir allié NON', ok and t['perdu'] <= 0 and not t['touche_notee'], f'réglé {ok}, {t}')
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
        resultat['resultat'] = 'OK' if (len(resultat['essais']) == 7 and all(e['ok'] for e in resultat['essais'])
                                        and not resultat['fichiers_du_joueur_changes'] and not resultat.get('erreur')
                                        and not any(k.startswith('plantage') for k in resultat)) else 'ECHEC'
        with open(os.path.join(sortie, 'resultat.json'), 'w', encoding='utf-8') as f:
            json.dump(resultat, f, indent=1, ensure_ascii=False)
        print(resultat['resultat'])
        print('sortie :', sortie)
    sys.exit(0 if resultat['resultat'] == 'OK' else 1)


if __name__ == '__main__':
    main()
