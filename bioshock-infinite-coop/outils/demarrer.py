"""Démarre des copies de test sur une sauvegarde du joueur (copiée, jamais l'original), par le vrai menu.

    python -I outils/demarrer.py <préfixe de sauvegarde> [nombre de copies]
    python -I outils/demarrer.py TWN2 2

Chaque copie repart d'un SaveCloud ne contenant que cette sauvegarde (et une copie du profil) ; l'ancien SaveCloud
est rangé à côté (SaveCloud_essais_<date>). Les copies sont lancées sans -nomovie (gamepool_bi_menu.json), rangées
côte à côte, puis « Continuer » est choisi dans le menu (outils/continuer.py).
"""
import datetime
import os
import shutil
import subprocess
import sys
import threading
import time

ICI = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, ICI)
import continuer  # noqa: E402
import fenetres  # noqa: E402

PROFIL = os.environ['USERPROFILE']
COOP_ANYTHING = os.path.join(PROFIL, 'coop-anything')
COPIES = os.path.join(COOP_ANYTHING, 'local', 'instances', 'bioshock-infinite')
CONFIG_MENU = os.path.join(ICI, 'gamepool_bi_menu.json')
SAUVEGARDES = os.path.join(COOP_ANYTHING, 'local', 'sauvegarde-steamcloud-8870-2026-10-30b', 'remote')


FILM_DEMARRAGE = 'LoopingMovieUntilStartupFinishes'  # film du jeu prévu pour tourner jusqu'à la fin du démarrage


def sans_intro(i):
    """Remplace les films de démarrage (logos 2K, Irrational, Unreal : 21 s) par FILM_DEMARRAGE dans la copie i.

    Config propre à la copie (-NOHOMEDIR : XGame/Config de la copie), jamais celle du joueur. Essayé : -nomovie ou
    bForceNoMovies coupent aussi les menus Scaleform (menu noir) ; aucun StartupMovies, ou un film qui n'existe pas,
    et l'écran « Appuyer sur une touche » n'arrive jamais (le menu attend la fin d'un film). Avec un film court (ESRB
    ou celui-ci), il est là dès l'ouverture du tube : 13,5 s après le lancement au lieu de 34,6 s. Il n'écoute
    qu'environ 7 s plus tard, avec l'un ou l'autre film : c'est la fin du démarrage du jeu, pas le film.
    """
    ini = os.path.join(COPIES, str(i), 'XGame', 'Config', 'XEngine.ini')
    if not os.path.exists(ini):
        return False
    with open(ini, encoding='utf-8-sig', errors='replace', newline='') as f:
        lignes = f.readlines()
    fin = '\r\n' if lignes and lignes[0].endswith('\r\n') else '\n'
    nouvelles = []
    for l in lignes:
        if l.lstrip().startswith('StartupMovies='):
            continue
        nouvelles.append(l)
        if l.strip() == '[FullScreenMovie]':
            nouvelles.append('StartupMovies=' + FILM_DEMARRAGE + fin)
    if nouvelles != lignes:
        with open(ini, 'w', encoding='utf-8', newline='') as f:
            f.writelines(nouvelles)
    return True


def preparer(prefixe, n=2):
    """Dépose la sauvegarde <prefixe>-* du joueur dans le SaveCloud de chaque copie (et retire les logos)."""
    for i in range(n):
        sans_intro(i)
    fichiers = [f for f in os.listdir(os.path.join(SAUVEGARDES, 'SaveData')) if f.startswith(prefixe + '-')]
    if not fichiers:
        raise SystemExit(f'aucune sauvegarde {prefixe}-* dans {SAUVEGARDES}')
    for i in range(n):
        sc = os.path.join(COPIES, str(i), 'SaveCloud')
        if os.path.exists(sc):
            os.rename(sc, sc + '_essais_' + datetime.datetime.now().strftime('%Y%m%d_%H%M%S_%f'))
        os.makedirs(os.path.join(sc, 'SaveData'))
        shutil.copy(os.path.join(SAUVEGARDES, 'profile.bin'), os.path.join(sc, 'profile.bin'))
        for f in fichiers:
            for ext in ('.sav', '.bkm'):          # .sav et .bkm d'une paire sont identiques ; l'un manque parfois
                shutil.copy(os.path.join(SAUVEGARDES, 'SaveData', f),
                            os.path.join(sc, 'SaveData', os.path.splitext(f)[0] + ext))
    return fichiers


def gamepool(*args):
    r = subprocess.run([sys.executable, '-I', os.path.join(COOP_ANYTHING, 'tools', 'gamepool', 'gamepool.py'),
                        '--config', CONFIG_MENU, *args], capture_output=True, text=True, cwd=COOP_ANYTHING)
    return r.returncode, (r.stdout + r.stderr).strip()


DELAI_TITRE = 150.0  # « Appuyer sur une touche » vient en 13,5 s d'habitude
BLOCAGES = os.path.join(os.path.dirname(ICI), 'local', 'essais', 'blocages_au_demarrage')


def garder_journaux(i):
    """Copie les journaux de la copie i (bloquée au démarrage) dans local/essais/blocages_au_demarrage/<date>_<i>."""
    src = os.path.join(COPIES, str(i), 'Binaries', 'Win32')
    dst = os.path.join(BLOCAGES, datetime.datetime.now().strftime('%Y%m%d_%H%M%S') + f'_copie{i}')
    os.makedirs(dst, exist_ok=True)
    for n in os.listdir(src):
        if n.endswith('.log'):
            shutil.copy(os.path.join(src, n), dst)
    print('journaux gardés :', dst, flush=True)


def demarrer(prefixe, n=2):
    # Une copie relancée hors de gamepool (essai_relance, relancer_une) n'est pas arrêtée par « gamepool down » :
    # restée ouverte, sa sonde répondait à la place de la nouvelle copie, en jeu, et « Appuyer sur une touche »
    # n'apparaissait jamais (synchro et arme après les essais BW2, 2026-11-12). On arrête tout avant de lancer.
    import relancer_une  # noqa: PLC0415 (relancer_une importe ce module)
    gamepool('down')
    restees = relancer_une.arreter()
    if restees:
        print(f'{restees} copie(s) restée(s) ouverte(s) arrêtée(s)', flush=True)
    print('sauvegarde :', preparer(prefixe, n), flush=True)
    code, texte = gamepool('up', '--n', str(n), '--allow-foreign')
    print(texte.splitlines()[-1] if texte else '', flush=True)
    if code:
        raise SystemExit('gamepool up : ' + texte)
    fenetres.ranger()
    res = {}

    def un(i):
        try:
            try:
                res[i] = continuer.continuer(i, delai_titre=DELAI_TITRE)['monde']
            except continuer.EcranTitreAbsent as e:
                # copie bloquée au démarrage (filet, cause connue réglée plus haut) : journaux gardés, relancée une fois
                print(f'{e} : copie relancée', flush=True)
                garder_journaux(i)
                relancer_une.arreter(i)
                relancer_une.lancer(i)
                time.sleep(3)
                fenetres.ranger()
                res[i] = continuer.continuer(i)['monde']
        except Exception as e:  # noqa: BLE001
            res[i] = f'erreur : {e}'

    fils = [threading.Thread(target=un, args=(i,)) for i in range(n)]
    [f.start() for f in fils]
    [f.join() for f in fils]
    return res


if __name__ == '__main__':
    print(demarrer(sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else 2))
