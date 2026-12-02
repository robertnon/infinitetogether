"""Mauvaise connexion simulée (2026-11-13) : pertes, retard, gigue et coupure, dans les copies de test.

    python -I outils/essai_reseau.py [--mesure]

Le module des copies de test (pas la version joueurs) lit reseau.essai à côté de la DLL toutes les 0,5 s :
« perte=0.1 retard=0.15 gigue=0.05 rafale=3 ». Chaque paquet reçu est perdu (en rafales) ou retenu jusqu'à son
heure d'arrivée (voir Livrer dans sonde/coop.cpp). Profils :
  moyen   : 3 % perdus, rafales de 2, 60 ms de retard, 30 ms de gigue (bonne connexion internet)
  mauvais : 10 % perdus, rafales de 3, 150 ms de retard, 60 ms de gigue (wifi chargé, autre continent)
1. TWN2 (Columbia, sans ennemi) : la copie 1 tourne en rond (comme essai_coop), la copie 0 mesure l'écart de la
   marionnette, sans dégradation puis avec chaque profil. Pertes mesurées au journal proches du réglage.
2. Coupure : en plein cercle, plus rien ne passe pendant 3 s (perte=1), puis le réseau revient ; la marionnette doit
   rattraper le joueur (écart revenu sous le seuil) en moins de 2 s, sans « nouvelle session ».
3. TWN3 (gare, 6 ennemis), profil mauvais : essai_pilote (ennemis pilotés par l'hôte : position, tirs, repli quand
   l'hôte se tait, mort partagée), puis essai_ennemis (dégâts, boucliers et morts dans les deux sens). De
   essai_pilote, « suit le point visé » est relevé sans être jugé : juste après une relance il dépend des ennemis qui
   tirent (à 15-20 m derrière un abri, ils manquent le point décalé de 100 à 200 unités), pas du réseau (médiane 144
   sur réseau normal le 2026-11-13, 56 à 113 sur réseau mauvais ; instable ce jour-là avec l'ancienne DLL aussi, voir
   LISEZMOI) ; essai_pilote le juge dans la série.
Mesuré le 2026-11-13 (seuils à environ trois fois) : écart moyen 5 (aucun), 11 (moyen), 20 (mauvais) ; coupure
rattrapée en 0,3 à 0,6 s.
--mesure : relevés seulement (1 et 2), sans verdict, pour régler les seuils.
Écrit local/essais/<date>_reseau/resultat.json ; code de sortie 0 si tout passe et que les fichiers du joueur n'ont
pas changé. Les fichiers reseau.essai sont toujours retirés à la fin.
"""
import datetime
import json
import math
import os
import re
import statistics
import subprocess
import sys
import time

ICI = os.path.dirname(os.path.abspath(__file__))
DEPOT = os.path.dirname(ICI)
sys.path.insert(0, ICI)
import copies  # noqa: E402
import demarrer  # noqa: E402
import essai_coop  # noqa: E402
import marionnette as mo  # noqa: E402

PROFILS = {
    'moyen': 'perte=0.03 rafale=2 retard=0.06 gigue=0.03',
    'mauvais': 'perte=0.10 rafale=3 retard=0.15 gigue=0.06',
}
COUPURE = 'perte=1'
# seuils (relevés du 2026-11-13, voir LISEZMOI) : écart moyen de la marionnette pendant le cercle (84 unités/s)
SEUIL_ECART = {'aucun': 15.0, 'moyen': 30.0, 'mauvais': 60.0}
RATTRAPAGE_MAX = 2.0


def fichier(i):
    return os.path.join(demarrer.COPIES, str(i), 'Binaries', 'Win32', 'reseau.essai')


def regler(texte):
    """Même réglage dans les deux copies (chacune dégrade ce qu'elle reçoit) ; None : réseau normal."""
    for i in (0, 1):
        if texte is None:
            if os.path.exists(fichier(i)):
                os.remove(fichier(i))
        else:
            with open(fichier(i), 'w', encoding='ascii') as f:
                f.write(texte)
    time.sleep(1.2)  # relu toutes les 0,5 s


def pertes_mesurees(i, depuis):
    """Proportion perdue d'après les bilans « réseau simulé, 5 s » écrits après le caractère depuis du journal."""
    perdus = gardes = 0
    for p, r in re.findall(r'réseau simulé, 5 s : (\d+) perdus, (\d+) retardés', essai_coop.journal(i)[depuis:]):
        perdus += int(p)
        gardes += int(r)
    return round(perdus / max(perdus + gardes, 1), 3), perdus + gardes


def tourner(s, c, pion, m, centre, dz, duree, coupure=None, rayon=80.0):
    """La copie 1 tourne en rond (un tour en 6 s) ; relevés (t, écart) de sa marionnette dans la copie 0.
    coupure = (début, fin) en secondes : réseau coupé dans les deux copies pendant ce temps."""
    t0 = time.time()
    releves, k, etat = [], 0, 'normal'
    reglage_avant = None
    if coupure and os.path.exists(fichier(0)):
        with open(fichier(0), encoding='ascii') as f:
            reglage_avant = f.read()
    while time.time() - t0 < duree:
        t = time.time() - t0
        if coupure and etat == 'normal' and t >= coupure[0]:
            for i in (0, 1):
                with open(fichier(i), 'w', encoding='ascii') as f:
                    f.write(COUPURE)
            etat = 'coupé'
        if coupure and etat == 'coupé' and t >= coupure[1]:
            for i in (0, 1):
                if reglage_avant is None:
                    os.remove(fichier(i))
                else:
                    with open(fichier(i), 'w', encoding='ascii') as f:
                        f.write(reglage_avant)
            etat = 'rendu'
        a = 2 * math.pi * t / 6.0
        voulu = (centre[0] + rayon * math.cos(a), centre[1] + rayon * math.sin(a), centre[2])
        s('ecrire {} XPrivateLocalLocation {:.3f},{:.3f},{:.3f}'.format(pion, *voulu))
        s(f'appeler {pion} ForceUpdateComponents 0 1')
        if k % 2 == 0:
            q, _, _ = mo.pose(c, m)
            if any(q):  # pose lue à (0, 0, 0) de temps en temps : écartée (voir essai_coop)
                releves.append((round(time.time() - t0, 2), round(math.dist((voulu[0], voulu[1], voulu[2] + dz), q), 1)))
        k += 1
    s('ecrire {} XPrivateLocalLocation {:.3f},{:.3f},{:.3f}'.format(pion, *centre))
    s(f'appeler {pion} ForceUpdateComponents 0 1')
    return releves


def resume(releves, debut=1.0):
    e = [x for t, x in releves if t >= debut]  # la première seconde : la marionnette part de l'arrêt
    return {'ecart_moyen': round(statistics.mean(e), 1) if e else None,
            'ecart_median': round(statistics.median(e), 1) if e else None,
            'ecart_max': max(e, default=None), 'releves': len(e)}


def lancer_essai(nom, *args):
    t0 = time.time()
    r = subprocess.run([sys.executable, '-I', os.path.join(ICI, nom), *args], capture_output=True, text=True,
                       encoding='utf-8', errors='replace')
    sortie = re.findall(r'^sortie : (.+)$', r.stdout, re.M)
    print(f'{nom} {" ".join(args)} : {"OK" if r.returncode == 0 else "ÉCHEC"} en {time.time() - t0:.0f} s', flush=True)
    return {'ok': r.returncode == 0, 'sortie': sortie[-1] if sortie else None,
            'fin': r.stdout.strip().splitlines()[-12:] if r.returncode else []}


def main():
    mesure = '--mesure' in sys.argv
    sortie = os.path.join(DEPOT, 'local', 'essais', datetime.datetime.now().strftime('%Y%m%d_%H%M%S') + '_reseau')
    os.makedirs(sortie, exist_ok=True)
    avant = essai_coop.empreintes()
    resultat = {'debut': datetime.datetime.now().isoformat(timespec='seconds'), 'profils': PROFILS, 'essais': []}

    def noter(nom, ok, detail):
        resultat['essais'].append({'nom': nom, 'ok': bool(ok), 'detail': detail})
        print(f'{nom:42} {"OK" if ok else "ÉCHEC"}  {detail}', flush=True)

    try:
        regler(None)
        r = lancer_essai('relancer.py', 'TWN2')  # dépose aussi la d3d11.dll compilée dans les copies
        if not r['ok']:
            raise RuntimeError('relancer.py TWN2 : ' + ' | '.join(r['fin']))
        s, c = copies.sonde(1), copies.sonde(0)
        pion = mo.pion_du_joueur(s)
        fin = time.time() + 120
        while not essai_coop.marionnette_de(0) and time.time() < fin:
            time.sleep(1)
        m = essai_coop.marionnette_de(0)
        time.sleep(3)
        centre = mo.pose(s, pion)[0]
        dz = essai_coop.pieds(c)
        cercles = {}
        for nom in ('aucun', 'moyen', 'mauvais'):
            regler(PROFILS.get(nom))
            depuis = len(essai_coop.journal(0))
            r = resume(tourner(s, c, pion, m, centre, dz, 14.0))
            r['pertes_copie0'] = pertes_mesurees(0, depuis) if nom != 'aucun' else None
            cercles[nom] = r
            voulu = float(re.search(r'perte=([\d.]+)', PROFILS[nom]).group(1)) if nom != 'aucun' else 0
            ok_pertes = nom == 'aucun' or (r['pertes_copie0'][1] >= 100 and abs(r['pertes_copie0'][0] - voulu) <= 0.04)
            noter(f'cercle, réseau {nom}', (r['ecart_moyen'] or 1e9) <= SEUIL_ECART[nom] and ok_pertes,
                  f"écart moyen {r['ecart_moyen']} (médian {r['ecart_median']}, max {r['ecart_max']}, "
                  f"au plus {SEUIL_ECART[nom]}), pertes mesurées {r['pertes_copie0']}")
            time.sleep(1.5)
        resultat['cercles'] = cercles
        # coupure de 3 s au milieu d'un cercle, réseau moyen autour
        regler(PROFILS['moyen'])
        debut_journal = [len(essai_coop.journal(i)) for i in (0, 1)]
        rel = tourner(s, c, pion, m, centre, dz, 14.0, coupure=(5.0, 8.0))
        seuil = SEUIL_ECART['moyen']
        apres = [(t, e) for t, e in rel if t >= 8.0]
        # rattrapé : premier relevé sous le seuil après lequel il n'y en a plus aucun au-dessus de 2 fois le seuil
        rattrape = next((t - 8.0 for j, (t, e) in enumerate(apres)
                         if e <= seuil and all(x <= 2 * seuil for _, x in apres[j:])), None)
        pendant = [e for t, e in rel if 5.5 <= t < 8.0]
        relance = [i for i in (0, 1) if 'a relancé son jeu' in essai_coop.journal(i)[debut_journal[i]:]]
        resultat['coupure'] = {'ecart_max_pendant': max(pendant, default=None), 'rattrapage_s': rattrape,
                               'releves': rel, 'nouvelle_session_vue_par': relance}
        noter('coupure de 3 s puis retour', rattrape is not None and rattrape <= RATTRAPAGE_MAX and not relance,
              f'écart max pendant {max(pendant, default=None)}, rattrapé en {rattrape} s (au plus {RATTRAPAGE_MAX}), '
              f'nouvelle session vue par {relance or "aucune copie"}')
        regler(None)
        if not mesure:
            # ennemis sous réseau mauvais (les essais relancent leurs copies ; reseau.essai reste dans les dossiers)
            demarrer.gamepool('down')
            regler(PROFILS['mauvais'])
            for nom, args in (('relancer.py', ('TWN3',)), ('essai_pilote.py', ('--deja',)), ('relancer.py', ('TWN3',)),
                              ('essai_ennemis.py', ('TWN3', '--deja'))):
                r = lancer_essai(nom, *args)
                if nom == 'essai_pilote.py' and r['sortie']:
                    # « suit le point visé » (point décalé de 300 unités) dépend des ennemis qui tirent, pas du réseau :
                    # juste après une relance, des ennemis à 15-20 m derrière un abri le manquent de 100 à 200 unités
                    # (médiane 144 sur réseau normal le 2026-11-13, 74 sur réseau mauvais) ; relevé, pas jugé ici
                    with open(os.path.join(r['sortie'], 'resultat.json'), encoding='utf-8') as f:
                        rp = json.load(f)
                    juges = [e for e in rp.get('essais', []) if e['nom'] != 'suit le point visé']
                    vise = [e['detail'] for e in rp.get('essais', []) if e['nom'] == 'suit le point visé']
                    rates = [e['nom'] for e in juges if not e['ok']]
                    noter('essai_pilote, réseau mauvais', juges and not rates and not rp.get('erreur'),
                          f"{len(juges) - len(rates)} sur {len(juges)} ; ratés {rates or 'aucun'} ; point visé "
                          f"décalé (non jugé) : {vise[0] if vise else '?'}")
                elif nom != 'relancer.py':
                    noter(f'{nom[:-3]}, réseau mauvais', r['ok'], r['sortie'] or r['fin'])
    except Exception as x:  # noqa: BLE001
        resultat['erreur'] = repr(x)
        print('erreur :', x, flush=True)
    finally:
        regler(None)
        for i in (0, 1):
            src = os.path.join(demarrer.COPIES, str(i), 'Binaries', 'Win32', 'coop.log')
            if os.path.exists(src):
                with open(src, encoding='utf-8', errors='replace') as f, \
                        open(os.path.join(sortie, f'copie{i}_coop.log'), 'w', encoding='utf-8') as g:
                    g.write(f.read())
        resultat['arret'] = demarrer.gamepool('down')[1].splitlines()[-1:]
        apres_f = essai_coop.empreintes()
        resultat['fichiers_du_joueur_changes'] = sorted(f for f in set(avant) | set(apres_f)
                                                        if avant.get(f) != apres_f.get(f))
        resultat['resultat'] = 'MESURE' if mesure else (
            'OK' if (resultat['essais'] and all(e['ok'] for e in resultat['essais'])
                     and not resultat['fichiers_du_joueur_changes'] and not resultat.get('erreur')) else 'ECHEC')
        with open(os.path.join(sortie, 'resultat.json'), 'w', encoding='utf-8') as f:
            json.dump(resultat, f, indent=1, ensure_ascii=False)
        print(resultat['resultat'])
        print('sortie :', sortie)
    sys.exit(0 if resultat['resultat'] in ('OK', 'MESURE') else 1)


if __name__ == '__main__':
    main()
