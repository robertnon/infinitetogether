"""La marionnette du partenaire prise pour cible par l'IA (2026-11-02, paquets v17).

    python -I outils/essai_cible.py [--deja] [--sans-jumeaux]

Sauvegarde TWN3 (gare, ennemis), deux copies (relancées, sauf --deja). La marionnette n'apparaît qu'après ~35 s (maillage
de Booker préchargé), et reste cachée, donc pas ciblable, tant que les deux joueurs sont au même endroit (départ de la
sauvegarde). Le joueur de la copie 1 est posé à 4 m du premier ennemi, celui de la copie 0 reste au départ, hors de
vue ; les deux sont soignés.
1. Dans la copie 0, au moins un ennemi a pour cible (InstancedPerception.PrimaryTarget) la marionnette du partenaire.
2. Fichier mort.essai dans la copie 1 (le partenaire « meurt ») : plus aucun ennemi ne la vise après 3 s ; fichier
   retiré : de nouveau visée.
3. Fichier jumeaux.essai dans la copie 0, relancée seule : marionnette invisible pour l'IA (ancienne classe), aucun
   ennemi ne la vise ; fichier retiré, copie 0 relancée (sauté avec --sans-jumeaux).
Écrit local/essais/<date>_cible/resultat.json ; code de sortie 0 si tout passe et que les fichiers du joueur n'ont pas
changé.
"""
import datetime
import json
import os
import subprocess
import sys
import threading
import time

ICI = os.path.dirname(os.path.abspath(__file__))
DEPOT = os.path.dirname(ICI)
sys.path.insert(0, ICI)
import copies  # noqa: E402
import demarrer  # noqa: E402
import essai_coop  # noqa: E402
import essai_ennemis  # noqa: E402


def outil(nom, *args):
    return subprocess.run([sys.executable, '-I', os.path.join(ICI, nom), *args], capture_output=True, text=True,
                          encoding='utf-8', errors='replace').returncode == 0


def fichier_essai(copie, nom):
    return os.path.join(demarrer.COPIES, str(copie), 'Binaries', 'Win32', nom)


def marionnette(s):
    """Chemin de la marionnette du partenaire dans cette copie (classe ciblable ou ancienne), ou None."""
    for classe in ('XProtectionObjectiveActor', 'XReactiveSkeletalMeshActor'):
        for o in s(f'objets {classe} 500'):
            if o.startswith('Master_P.') and s(f'lire {o} SkeletalMeshComponent')['SkeletalMeshComponent'] != 'None':
                m = s('lire {} SkeletalMeshComponent'.format(o))['SkeletalMeshComponent']
                if 'Booker' in str(s(f'lire {m} SkeletalMesh')['SkeletalMesh']):
                    return o
    return None


def attendre_marionnette(s, delai=90):
    """La marionnette n'apparaît qu'une fois le maillage de Booker préchargé (~35 s après l'arrivée en jeu)."""
    fin = time.time() + delai
    while time.time() < fin:
        m = marionnette(s)
        if m:
            return m
        time.sleep(2)
    return None


def cibles(s, pions):
    """{ennemi : PrimaryTarget} des ennemis vivants."""
    r = {}
    for cle, (p, _) in pions.items():
        try:
            c = s(f'lire {p} Controller')['Controller']
            perc = s(f'lire {c} InstancedPerception')['InstancedPerception'] if c != 'None' else 'None'
            r[cle] = s(f'lire {perc} PrimaryTarget')['PrimaryTarget'] if perc != 'None' else 'None'
        except Exception:  # noqa: BLE001  (ennemi mort entre deux lectures)
            pass
    return r


def visent(s, m, delai):
    """Nombre maximal d'ennemis qui visent m, relevé pendant delai secondes."""
    fin, n = time.time() + delai, 0
    while time.time() < fin:
        n = max(n, sum(1 for v in cibles(s, essai_ennemis.pions(s)).values() if v == m))
    return n


def main():
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    sortie = os.path.join(DEPOT, 'local', 'essais', datetime.datetime.now().strftime('%Y%m%d_%H%M%S') + '_cible')
    os.makedirs(sortie, exist_ok=True)
    avant = essai_coop.empreintes()
    resultat = {'essais': []}

    def noter(nom, ok, detail):
        resultat['essais'].append({'nom': nom, 'ok': bool(ok), 'detail': detail})
        print(f'{nom:28s} {"OK" if ok else "ÉCHEC":6s} {detail}', flush=True)

    for nom in ('mort.essai', 'jumeaux.essai'):
        for c in (0, 1):
            if os.path.exists(fichier_essai(c, nom)):
                os.remove(fichier_essai(c, nom))
    if '--deja' not in sys.argv and not outil('relancer.py', 'TWN3'):
        noter('relance TWN3', False, 'copies pas en jeu')
    fin = threading.Event()
    try:
        s0, s1 = copies.sonde(0), copies.sonde(1)
        threading.Thread(target=essai_ennemis.soigner, args=([copies.sonde(0), copies.sonde(1)], fin), daemon=True).start()
        m = attendre_marionnette(s0)
        noter('marionnette ciblable', m and 'XProtectionObjectiveActor' in m, str(m))
        p0 = essai_ennemis.pions(s0)
        vivants = sorted(c for c, (_, v) in p0.items() if v > 0)  # le générateur 0 est au sol, en vue (le 10 : balcon)
        if m and vivants:
            p = p0[vivants[0]][0]
            L = s0(f'lire {p} XPrivateLocalLocation')['XPrivateLocalLocation']
            j1 = s1('lire {} Pawn'.format(s1('etat')['controleur']))['Pawn']
            s1(f'ecrire {j1} XPrivateLocalLocation {L["X"] + 400:.0f},{L["Y"]:.0f},{L["Z"] + 50:.0f}')
            n = visent(s0, m, 8)
            noter('ennemis qui la visent', n >= 1, f'{n} sur {len(vivants)} en 8 s')
            open(fichier_essai(1, 'mort.essai'), 'w').close()
            time.sleep(3)
            n = visent(s0, m, 3)
            noter('partenaire mort : lâchée', n == 0, f'{n} la visent encore')
            os.remove(fichier_essai(1, 'mort.essai'))
            n = visent(s0, m, 6)
            noter('partenaire revenu : reprise', n >= 1, f'{n} la visent')
        else:
            noter('ennemis vivants', False, f'{len(vivants)} vivants')
        if '--sans-jumeaux' not in sys.argv:
            open(fichier_essai(0, 'jumeaux.essai'), 'w').close()
            ok = outil('relancer_une.py', '0')
            s0 = copies.sonde(0)
            m = attendre_marionnette(s0)
            n = visent(s0, m, 6) if m else 0
            noter('jumeaux.essai : invisible', ok and m and 'XReactiveSkeletalMeshActor' in m and n == 0,
                  f'{m}, {n} la visent')
            os.remove(fichier_essai(0, 'jumeaux.essai'))
            noter('copie 0 relancée sans', outil('relancer_une.py', '0'), '')
        for i, s in ((0, copies.sonde(0)), (1, copies.sonde(1))):
            try:
                copies.bp.capturer(s, os.path.join(sortie, f'copie{i}.png'))
            except Exception:  # noqa: BLE001
                pass
    except Exception as e:  # noqa: BLE001
        noter('exception', False, repr(e))
    finally:
        fin.set()
        for nom in ('mort.essai', 'jumeaux.essai'):
            for c in (0, 1):
                if os.path.exists(fichier_essai(c, nom)):
                    os.remove(fichier_essai(c, nom))
        apres = essai_coop.empreintes()
        changes = sorted(f for f in set(avant) | set(apres) if avant.get(f) != apres.get(f))
        resultat['fichiers_du_joueur_changes'] = changes
        resultat['resultat'] = 'OK' if not changes and resultat['essais'] and all(
            x['ok'] for x in resultat['essais']) else 'ECHEC'
        with open(os.path.join(sortie, 'resultat.json'), 'w', encoding='utf-8') as f:
            json.dump(resultat, f, indent=1, ensure_ascii=False)
        print(resultat['resultat'])
        print('sortie :', sortie)
    sys.exit(0 if resultat['resultat'] == 'OK' else 1)


if __name__ == '__main__':
    main()
