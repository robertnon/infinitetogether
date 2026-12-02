"""Écart de position des ennemis vivants entre les deux copies (appariés par générateur), relevé pendant un combat.

    python -I outils/ecart_ennemis.py [duree_s] [--combat | --joueur1-au-contact]

Les deux joueurs sont soignés pendant le relevé. Avec --combat, les deux joueurs sont posés côte à côte à 4 m du
premier ennemi (comme deux partenaires qui jouent ensemble) : les ennemis des deux copies se battent et bougent. Avec
--joueur1-au-contact, seul le joueur de la copie 1 y est posé : les IA des deux copies visent alors des joueurs
différents, le pire cas. Affiche, par seconde, l'écart médian et maximal (en unités : 100 = 1 m environ) et le bilan
final ; code de sortie 1 si l'écart médian dépasse 60. Écrit local/essais/<date>_ecart/resultat.json (historique).
"""
import datetime
import json
import os
import statistics
import sys
import threading
import time

ICI = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, ICI)
import copies  # noqa: E402
import essai_ennemis  # noqa: E402


def lieu(s, p):
    L = s(f'lire {p} XPrivateLocalLocation')['XPrivateLocalLocation']
    return (L['X'], L['Y'], L['Z']), s(f'lire {p} XFloatingSectionIndex')['XFloatingSectionIndex']


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    duree = float(args[0]) if args else 20.0
    debut = datetime.datetime.now().isoformat(timespec='seconds')
    cles, ecarts = [], []
    s0, s1 = copies.sonde(0), copies.sonde(1)
    fin = threading.Event()
    threading.Thread(target=essai_ennemis.soigner, args=([copies.sonde(0), copies.sonde(1)], fin), daemon=True).start()
    try:
        p0, p1 = essai_ennemis.pions(s0), essai_ennemis.pions(s1)
        cles = sorted(c for c in set(p0) & set(p1) if p0[c][1] > 0 and p1[c][1] > 0)
        print(f'{len(cles)} ennemis présents dans les deux copies', flush=True)
        if not cles:
            return 1  # (rien à écrire : pas d'ennemi commun)
        poses = {'--combat': ((s0, 0), (s1, 120)), '--joueur1-au-contact': ((s1, 0),)}
        for option, joueurs in poses.items():
            if option in sys.argv:
                (x, y, z), sec = lieu(s0, p0[cles[0]][0])
                for s, dy in joueurs:
                    j = s('lire {} Pawn'.format(s('etat')['controleur']))['Pawn']
                    s(f'ecrire {j} XPrivateLocalLocation {x + 400:.0f},{y + dy:.0f},{z + 50:.0f}')
                time.sleep(3)  # que le combat s'engage
        ecarts, t0, seconde, lot = [], time.time(), 0, []
        while time.time() - t0 < duree:
            for c in cles:
                try:
                    (a, sa), (b, sb) = lieu(s0, p0[c][0]), lieu(s1, p1[c][0])
                except Exception:  # noqa: BLE001  (ennemi mort entre deux relevés)
                    continue
                if sa == sb:
                    d = sum((u - v) ** 2 for u, v in zip(a, b)) ** 0.5
                    lot.append(d)
                    ecarts.append(d)
            if time.time() - t0 >= seconde + 1:
                seconde += 1
                if lot:
                    print(f'{seconde:3d} s : médian {statistics.median(lot):6.0f}, max {max(lot):6.0f}', flush=True)
                lot = []
            time.sleep(0.05)
    finally:
        fin.set()
    resultat = {'debut': debut, 'duree_s': duree, 'mode': [a for a in sys.argv[1:] if a.startswith('--')],
                'ennemis': len(cles), 'releves': len(ecarts)}
    if ecarts:
        med = statistics.median(ecarts)
        q9 = sorted(ecarts)[int(len(ecarts) * 0.9)]
        resultat.update(median=round(med), q90=round(q9), max=round(max(ecarts)))
        print(f'bilan : {len(ecarts)} relevés, médian {med:.0f}, 90 % sous {q9:.0f}, max {max(ecarts):.0f}')
    else:
        print('aucun relevé')
    resultat['resultat'] = 'OK' if ecarts and resultat['median'] <= 60 else 'ECHEC'
    sortie = os.path.join(os.path.dirname(ICI), 'local', 'essais', debut.replace('-', '').replace(':', '').replace('T', '_')
                          + '_ecart')
    os.makedirs(sortie, exist_ok=True)
    with open(os.path.join(sortie, 'resultat.json'), 'w', encoding='utf-8') as f:
        json.dump(resultat, f, indent=1, ensure_ascii=False)
    print('sortie :', sortie)
    return 0 if resultat['resultat'] == 'OK' else 1


if __name__ == '__main__':
    sys.exit(main())
