"""Reprend la sauvegarde la plus récente d'une copie par le vrai menu du jeu (copie lancée sans -nomovie).

    python -I outils/continuer.py <copie>

Écran « Appuyer sur une touche » -> menu principal (« Jeu principal ») -> « Continuer », chacun actionné par
AcceptOrSelect sur son film Scaleform, comme bi_pilote ferme les fenêtres modales. Avec -nomovie, ces écrans ne sont
jamais créés (le menu reste noir) : il faut la config gamepool_bi_menu.json.
"""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import copies  # noqa: E402

bp = copies.bp
ECRANS = ('XPressStartScreen', 'XMainMenu', 'XSinglePlayerMenu')


def ecran(s, classe):
    for o in s(f'objets {classe} 20'):
        if not o.startswith('Arc_'):
            return o
    return None


class EcranTitreAbsent(bp.ErreurPilote):
    """Le premier écran n'est pas venu à temps (vu le 2026-11-12 : sonde d'une ancienne copie restée ouverte)."""


def continuer(i, delai=600.0, delai_titre=None):
    """delai_titre : au-delà, sans « Appuyer sur une touche » (13,5 s d'habitude), EcranTitreAbsent."""
    debut = time.time()
    s = copies.sonde(i, 240)
    while not s('ping').get('reflexion'):
        if delai_titre and time.time() - debut > delai_titre:
            raise EcranTitreAbsent(f'copie {i} : réflexion absente après {delai_titre:.0f} s')
        time.sleep(0.5)
    s('focus garder')
    # Logos retirés de la config de la copie (demarrer.sans_intro) : plus d'attente fixe. Un écran peut exister un
    # peu avant d'écouter : on rappuie tant que le suivant n'apparaît pas.
    # on part de l'écran le plus avancé déjà affiché (une copie restée au menu principal d'un lancement précédent)
    depart = 0
    for k in range(len(ECRANS) - 1, 0, -1):
        if ecran(s, ECRANS[k]):
            depart = k
            break
    for k, classe in enumerate(ECRANS):
        if k < depart:
            continue
        suivant = ECRANS[k + 1] if k + 1 < len(ECRANS) else None
        o = None
        while not o:
            if k == 0 and delai_titre and time.time() - debut > delai_titre:
                raise EcranTitreAbsent(f'copie {i} : écran {classe} absent après {delai_titre:.0f} s')
            if time.time() - debut > delai:
                raise bp.ErreurPilote(f'copie {i} : écran {classe} jamais apparu')
            o = ecran(s, classe)
            time.sleep(0.25)
        print(f'copie {i} : {time.time() - debut:5.1f} s : {classe}', flush=True)
        if classe == 'XPressStartScreen':
            # L'écran passe d'abord deux images de 3 s (PressStartScreenDurations) avant d'écouter une touche : on
            # ramène son compte à rebours à 0,01 s (à 0, il ne passe plus à l'image suivante). Il écoute à l'état 2 ;
            # l'appui ouvre ensuite une attente de 7 s (état 13 : connexion 2K, annonce) qu'on ne sait pas raccourcir.
            while time.time() - debut < delai and not ecran(s, suivant):
                try:
                    if s(f'lire {o} CountdownTimer')['CountdownTimer'] > 0.05:
                        s(f'ecrire {o} CountdownTimer 0.01')
                    if s(f'lire {o} PressStartScreenState')['PressStartScreenState']['CurrentState'] == 2:
                        s(f'appeler {o} AcceptOrSelect')
                except bp.ErreurPilote:
                    pass  # écran fermé entre deux lectures
                time.sleep(0.1)
            continue
        # on appuie jusqu'à ce que l'écran suivant apparaisse (ou, au dernier, que le monde change)
        while time.time() - debut < delai:
            print(f'copie {i} : {time.time() - debut:5.1f} s : {classe} -> AcceptOrSelect', flush=True)
            s(f'appeler {o} AcceptOrSelect')
            fin = time.time() + (1 if suivant else 40)       # « Continuer » : la transition dure
            while time.time() < fin:
                if (suivant and ecran(s, suivant)) or (not suivant and s('etat').get('monde') != 'XEntry_P'):
                    break
                time.sleep(0.25)
            else:
                continue
            break
    bp.attendre_etat(s, lambda e: e.get('monde') == 'Master_P', delai - (time.time() - debut))
    print(f'copie {i} : {time.time() - debut:5.1f} s : monde Master_P, chargement', flush=True)
    # fenêtres d'aide et de déblocage au chargement ; elles peuvent arriver quelques secondes après (récompense
    # « Industrial Revolution » sur TWN2) : il faut 3 s de jeu sans pause d'affilée
    sans_pause = None
    while time.time() - debut < delai:
        e = s('etat')
        if e.get('pause') and not e.get('pause_sonde'):
            sans_pause = None
            try:
                bp.fermer_modales(s, calme=2, delai=30)
            except bp.ErreurPilote:
                pass
        p = e.get('camera', {}).get('position') or [0, 0, 0]
        if not e.get('pause') and abs(p[0]) + abs(p[1]) > 1 and e.get('temps', 0) > 3:
            sans_pause = sans_pause or time.time()
            if time.time() - sans_pause >= 3:
                break
        time.sleep(0.5)
    # « focus garder » referme aussi tout menu pause : on le quitte, le module coop empêche déjà la pause à la perte du
    # focus (réglage du menu MULTIJOUEUR), et le joueur peut ouvrir son menu pause
    s('focus normal')
    e = s('etat')
    print(f"copie {i} : en jeu après {time.time() - debut:.1f} s, monde {e['monde']}, t = {e['temps']:.1f} s", flush=True)
    return e


if __name__ == '__main__':
    continuer(int(sys.argv[1]))
