"""Essai d'un partenaire qui relance son jeu : la copie 1 est relancée seule, la copie 0 doit la reprendre.

    python -I outils/essai_relance.py [--deja] [--garder]
    # --deja : copies déjà lancées sur BW2 ; --garder : copies laissées ouvertes

1. Empreintes des fichiers du joueur (comme essai_coop.py) : identiques à la fin, sinon échec.
2. Copies sur BW2, marionnettes présentes (outils/vers_ponton.py).
3. La copie 1 est arrêtée puis relancée seule (outils/relancer_une.py) ; la copie 0 continue.
4. Dans le journal de la copie 0 : « le partenaire a relancé son jeu », marionnette de nouveau visible, aucun paquet
   rejeté dans les bilans qui suivent.
5. Le joueur 1 tire vers le sol : un trou de balle doit apparaître dans la copie 0 (ses tirs passent après la relance).
Sortie : local/essais/<date>_relance/ (resultat.json, journaux).
"""
import datetime
import json
import os
import re
import shutil
import sys
import time

ICI = os.path.dirname(os.path.abspath(__file__))
DEPOT = os.path.dirname(ICI)
sys.path.insert(0, ICI)
import continuer  # noqa: E402
import copies  # noqa: E402
import demarrer  # noqa: E402
import essai_coop  # noqa: E402
import essai_tirs  # noqa: E402
import fenetres  # noqa: E402
import relancer_une  # noqa: E402
import vers_ponton  # noqa: E402


def lignes(i):
    return essai_coop.journal(i).splitlines()


def main():
    sortie = os.path.join(DEPOT, 'local', 'essais', datetime.datetime.now().strftime('%Y%m%d_%H%M%S') + '_relance')
    os.makedirs(sortie, exist_ok=True)
    resultat = {'debut': datetime.datetime.now().isoformat(timespec='seconds')}
    avant = essai_coop.empreintes()
    try:
        if '--deja' not in sys.argv:
            resultat['mondes'] = demarrer.demarrer('BW2', 2)
        if vers_ponton.marionnettes() is None:
            raise RuntimeError('marionnettes absentes')
        depart = len(lignes(0))
        relancer_une.arreter(1)
        relancer_une.lancer(1)
        time.sleep(3)
        fenetres.ranger()
        resultat['monde_copie1'] = continuer.continuer(1)['monde']
        fenetres.ranger()
        resultat['attente_marionnettes_s'] = vers_ponton.marionnettes()
        time.sleep(11)  # deux bilans de 5 s
        neuves = lignes(0)[depart:]
        rejets = [int(m.group(1)) for l in neuves for m in [re.search(r' 5 s : .* rejetés (\d+)', l)] if m]
        visible = [k for k, l in enumerate(neuves) if 'marionnette visible' in l]
        relance = [k for k, l in enumerate(neuves) if 'relancé son jeu' in l]
        resultat['copie0'] = {'relance_vue': bool(relance), 'marionnette_revue': bool(relance and visible and visible[-1] > relance[0]),
                              'rejets_apres': rejets[-2:]}
        s0, s1 = copies.sonde(0), copies.sonde(1)
        s1(f'ecrire pc XPrivateLocalRotation {essai_tirs.degres(-45)},{essai_tirs.degres(90)},0')
        time.sleep(0.8)
        a0 = essai_tirs.trous(s0)
        essai_tirs.tirer(s1, 0.05)
        time.sleep(2.0)
        resultat['trous_copie0_apres_tir_du_1'] = essai_tirs.trous(s0) - a0
        resultat['ok'] = (resultat['copie0']['relance_vue'] and resultat['copie0']['marionnette_revue']
                          and bool(rejets[-2:]) and not any(rejets[-2:]) and resultat['trous_copie0_apres_tir_du_1'] >= 1)
    except Exception as x:  # noqa: BLE001
        resultat['erreur'] = repr(x)
        print('erreur :', x, flush=True)
    finally:
        for i in (0, 1):
            src = os.path.join(essai_coop.COPIES, str(i), 'Binaries', 'Win32')
            for n in ('coop.log', 'plantage.log'):
                if os.path.exists(os.path.join(src, n)):
                    shutil.copy(os.path.join(src, n), os.path.join(sortie, f'copie{i}_{n}'))
        if '--garder' not in sys.argv:
            resultat['arret'] = demarrer.gamepool('down')[1].splitlines()[-1:]
            relancer_une.arreter()  # la copie 1 relancée à la main : gamepool ne la connaît pas
        apres = essai_coop.empreintes()
        resultat['fichiers_du_joueur_changes'] = sorted(f for f in set(avant) | set(apres) if avant.get(f) != apres.get(f))
        resultat['resultat'] = 'OK' if (resultat.get('ok') and not resultat['fichiers_du_joueur_changes']
                                        and not resultat.get('erreur')) else 'ECHEC'
        with open(os.path.join(sortie, 'resultat.json'), 'w', encoding='utf-8') as f:
            json.dump(resultat, f, indent=1, ensure_ascii=False)
        print(json.dumps(resultat, indent=1, ensure_ascii=False))
        print('sortie :', sortie)
    sys.exit(0 if resultat['resultat'] == 'OK' else 1)


if __name__ == '__main__':
    main()
