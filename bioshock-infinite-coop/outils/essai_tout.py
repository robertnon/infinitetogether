"""Tous les essais automatiques à la suite, avec un bilan d'une ligne par essai.

    python -I outils/essai_tout.py [--complet]
    # --complet : ajoute essai_coop (nouvelle partie, cercle) dans les trois modes de connexion : copies de test, joueurs
    #             par IP (coop.ini hôte / client) et Steam (un seul compte : ami = soi-même), puis essai_reseau
    #             (mauvaise connexion simulée) ; ~22 min de plus

Les DLL fraîchement compilées sont déposées dans les copies (outils/relancer.py), puis, une relance par sauvegarde :
1. BW2 (Battleship Bay) : essai_tirs (visée, impacts, trous de balle), essai_relance (copie 1 relancée seule),
   essai_options (menu MULTIJOUEUR au clavier : pause au alt-tab, collisions, tir allié), puis essai_toniques (les 8
   toniques lancés, rejoués chez le partenaire ; en dernier : Charge bloque ensuite les lancers du joueur 0).
2. TWN2 (Columbia, sans ennemi) : essai_synchro (mouvements de la marionnette, avec verdict).
3. TWN3 (gare, ennemis) : essai_arme (arme en main, canon, tir), puis essai_ennemis (dégâts, boucliers, morts) ;
   relance, puis ecart_ennemis (positions des ennemis pilotés par l'hôte, en combat) ; relance, puis essai_cible
   (l'IA vise la marionnette du partenaire, la lâche à sa mort ; jumeaux.essai : invisible) ; relance, puis
   essai_pilote (ennemis sans cerveau chez le client, tirs par leur vraie arme, repli quand l'hôte se tait) ; relance,
   puis essai_tourelle (tourelle détruite chez l'hôte : éteinte chez le client), puis essai_possession (tourelle
   possédée chez l'hôte : recopiée chez le client, sans dégâts en double), puis essai_actions (rechargements, pas de
   côté, manœuvres, coups de matraque des ennemis rejoués chez le client, sur place), puis essai_marche (départs, arrêts et
   marche à reculons des ennemis sans cerveau comme chez l'hôte) ; enfin essai_tourelle et essai_possession dans
   l'autre sens (--depuis 1 : tourelle détruite ou possédée chez le client).
4. Avec --complet : essai_coop (marionnette à partir d'une nouvelle partie, cercle), en mode copies de test, puis
   --mode-joueur et --mode-steam ; enfin essai_reseau (pertes, retard, gigue et coupure simulés : marionnette,
   ennemis pilotés, dégâts et morts).
Chaque essai vérifie les empreintes des fichiers du joueur et écrit son dossier dans local/essais/. Code de sortie 0 si
tous réussissent. Compter environ 40 minutes (65 avec --complet).
"""
import os
import subprocess
import sys
import time

ICI = os.path.dirname(os.path.abspath(__file__))


def lancer(nom, *args):
    t0 = time.time()
    r = subprocess.run([sys.executable, '-I', os.path.join(ICI, nom), *args], capture_output=True, text=True,
                       encoding='utf-8', errors='replace')
    sortie = (r.stdout + r.stderr).strip().splitlines()
    dossier = next((l.split(' : ', 1)[1] for l in reversed(sortie) if l.startswith('sortie : ')), '')
    print(f'{nom:18s} {" ".join(args):22s} {"OK" if r.returncode == 0 else "ÉCHEC":6s} {time.time() - t0:5.0f} s  {dossier}',
          flush=True)
    if r.returncode:
        for l in sortie[-12:]:
            print('    ' + l, flush=True)
    return r.returncode == 0


def main():
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')  # console Windows : accents des journaux
    resultats = []
    resultats.append(lancer('relancer.py', 'BW2'))
    if resultats[-1]:
        resultats.append(lancer('essai_tirs.py', '--deja', '--garder'))
        resultats.append(lancer('essai_relance.py', '--deja', '--garder'))
        resultats.append(lancer('essai_options.py', '--deja', '--garder'))
        # en dernier sur BW2 : Charge, lancé à la fin, bloque les lancers du joueur 0 (une relance après échouait)
        resultats.append(lancer('essai_toniques.py', '--deja'))
    resultats.append(lancer('essai_synchro.py', 'TWN2'))
    resultats.append(lancer('essai_arme.py', 'TWN3', '--garder'))
    resultats.append(lancer('essai_ennemis.py', 'TWN3', '--deja'))
    # après une relance : le combat qu'il engage fausserait les dégâts comptés par essai_ennemis
    if lancer('relancer.py', 'TWN3'):
        resultats.append(lancer('ecart_ennemis.py', '30', '--combat'))
    else:
        resultats.append(False)
    resultats.append(lancer('essai_cible.py'))
    resultats.append(lancer('essai_pilote.py'))
    resultats.append(lancer('essai_tourelle.py'))
    resultats.append(lancer('essai_possession.py'))
    resultats.append(lancer('essai_actions.py'))
    resultats.append(lancer('essai_marche.py'))
    resultats.append(lancer('essai_tourelle.py', '--depuis', '1'))
    resultats.append(lancer('essai_possession.py', '--depuis', '1'))
    if '--complet' in sys.argv:
        resultats.append(lancer('essai_coop.py'))
        resultats.append(lancer('essai_coop.py', '--mode-joueur'))
        resultats.append(lancer('essai_coop.py', '--mode-steam'))
        resultats.append(lancer('essai_reseau.py'))
    print(f'{sum(resultats)} sur {len(resultats)} réussis')
    sys.exit(0 if all(resultats) else 1)


if __name__ == '__main__':
    main()
