"""Un bot joue la copie 1 pendant que tu joues la copie 0 : il te suit, vise et tire sur les ennemis proches.

    python -I outils/bot.py [sauvegarde] [--deja] [--minutes=N] [--mortel] [--toi-invincible] [--arreter]
                            [--pres-des-ennemis]
    # sauvegarde : préfixe, TWN3 par défaut (gare de Columbia, 6 ennemis) ; --deja : copies déjà lancées ;
    # --minutes : durée (sinon jusqu'à Ctrl+C) ; --mortel : le bot peut mourir (sinon sa santé reste au maximum) ;
    # --toi-invincible : ta santé aussi reste au maximum ; --arreter : ferme les copies à la fin ;
    # --pres-des-ennemis : les deux joueurs posés à 4-5 m du premier ennemi vivant (le bot te suit et ne tire qu'à
    #   moins de 25 m : au départ de la gare, les ennemis sont trop loin et rien ne se passe tant que tu ne bouges pas)

Pendant que le bot joue, un contrôle compare toutes les 10 s les ennemis des deux copies (vie, bouclier, mort,
écart de position) et l'écrit dans local/essais/<date>_bot/synchro.jsonl. Bilan à la fin dans resultat.json.
Empreintes des fichiers du joueur avant et après, comme les autres essais.
"""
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

BOT, MOI = 1, 0
PORTEE = 2500.0      # distance de tir
LOIN = 600.0         # au-delà, le bot revient vers toi
TRES_LOIN = 1500.0   # au-delà, il revient même en plein combat
HAUTEUR_TORSE = 20.0  # la pose d'un pion est son centre : on vise un peu plus haut


_MONDES = {}  # WorldInfo par connexion : « objets » parcourt tous les objets du jeu, sur son fil (à-coups)


def ennemis(s):
    """Ennemis vivants (WorldInfo.PawnList, sauf le joueur) : {« niveau.générateur » : infos}."""
    if id(s) not in _MONDES:
        _MONDES[id(s)] = [o for o in s('objets WorldInfo 20') if o.startswith('Master_P.')][0]
    w = _MONDES[id(s)]
    joueur = s('lire pc Pawn')['Pawn']
    r, p = {}, s(f'lire {w} PawnList')['PawnList']
    while p != 'None':
        if p != joueur:
            si = s(f'lire {p} SpawnInfo')['SpawnInfo']
            if si.get('NameOfSpawner', 'None') != 'None' and s(f'lire {p} Controller')['Controller'] != 'None':
                pos, _, sec = mo.pose(s, p)
                r[si['ContainingLevelName'] + '.' + si['NameOfSpawner']] = {
                    'objet': p, 'vie': s(f'lire {p} XHealth')['XHealth'], 'bouclier': s(f'lire {p} XShield')['XShield'],
                    'pos': pos, 'section': sec}
        p = s(f'lire {p} NextPawn')['NextPawn']
    return r


def angles(de, vers):
    """(pitch, yaw) en unités du moteur (65536 = un tour) pour regarder de « de » vers « vers »."""
    dx, dy, dz = (vers[i] - de[i] for i in range(3))
    yaw = math.atan2(dy, dx)
    pitch = math.atan2(dz, math.hypot(dx, dy))
    return int(pitch / (2 * math.pi) * 65536) & 0xFFFF, int(yaw / (2 * math.pi) * 65536) & 0xFFFF


def distance(a, b):
    return math.dist(a[:2], b[:2])


class Commandes:
    """Ce que le bot veut faire ; un fil à part l'écrit sans arrêt dans le jeu (avance, regard, tir)."""

    def __init__(self):
        self.avance = False
        self.regard = None  # (pitch, yaw)
        self.cible = None   # ennemi à viser : sa position est relue à chaque tour, juste avant de tourner la vue
        self.tir = False
        self.fin = threading.Event()

    def boucle(self):
        s = copies.sonde(BOT)
        pi = s('lire pc PlayerInput')['PlayerInput']
        tire, depuis = False, 0.0
        while not self.fin.is_set():
            try:
                cible = self.cible
                if cible:
                    try:
                        yeux = s('etat')['camera']['locale']['position']
                        l = s(f'appeler {cible} XGetFloatingLocation')['ReturnValue']['LocalVector']
                        self.regard = angles(yeux, (l['X'], l['Y'], l['Z'] + HAUTEUR_TORSE))
                    except Exception:  # noqa: BLE001  (cible morte et détruite entre deux tours)
                        self.cible = None
                if self.regard:
                    s('ecrire pc XPrivateLocalRotation {},{},0'.format(*self.regard))
                if self.avance:
                    s(f'ecrire {pi} aBaseY 1')
                # rafales : appuyer 0,4 s, relâcher 0,2 s (marche aussi avec les armes coup par coup)
                maintenant = time.time()
                veut = self.tir and (maintenant - depuis) % 0.6 < 0.4
                if veut != tire:
                    s('appeler pc StartFireWeapon 0' if veut else 'appeler pc StopFireWeapon')
                    tire = veut
                    if veut and not depuis:
                        depuis = maintenant
                if not self.tir:
                    depuis = 0.0
                # chaque commande est jouée sur le fil du jeu : 30 tours par seconde suffisent (90 pour avancer,
                # qui doit être réécrit souvent ; sans pause, la copie du bot tombait à 10 images/s)
                time.sleep(1 / 90 if self.avance else 1 / 30)
            except Exception as x:  # noqa: BLE001
                print('bot : commande :', x, flush=True)
                time.sleep(0.5)
                pi = s('lire pc PlayerInput')['PlayerInput']
        try:
            s('appeler pc StopFireWeapon')
        except Exception:  # noqa: BLE001
            pass


def soigner(fin, quelles):
    sondes = [copies.sonde(i) for i in quelles]
    while not fin.is_set():
        for s in sondes:
            try:
                p = s('lire pc Pawn')['Pawn']
                s('ecrire {} XHealth {}'.format(p, s(f'lire {p} XHealthMax')['XHealthMax']))
            except Exception:  # noqa: BLE001
                pass
        time.sleep(0.5)


def controler(fin, fichier, bilan):
    """Toutes les 10 s : les ennemis des deux copies sont-ils les mêmes (vie, bouclier, mort, position) ?"""
    s = [copies.sonde(0), copies.sonde(1)]
    while not fin.wait(10.0):
        try:
            e = [ennemis(s[0]), ennemis(s[1])]
        except Exception as x:  # noqa: BLE001
            print('contrôle :', x, flush=True)
            continue
        communs = sorted(set(e[0]) & set(e[1]))
        ligne = {'t': round(time.time() - bilan['debut_t'], 1), 'copie0': len(e[0]), 'copie1': len(e[1]),
                 'seulement0': sorted(set(e[0]) - set(e[1])), 'seulement1': sorted(set(e[1]) - set(e[0])),
                 'ennemis': {}}
        for k in communs:
            a, b = e[0][k], e[1][k]
            ligne['ennemis'][k] = {'vie': [round(a['vie'], 1), round(b['vie'], 1)],
                                   'bouclier': [round(a['bouclier'], 1), round(b['bouclier'], 1)],
                                   'ecart_position': round(math.dist(a['pos'], b['pos'])) if a['section'] == b['section']
                                   else None}
        ecarts = [x['ecart_position'] for x in ligne['ennemis'].values() if x['ecart_position'] is not None]
        vie_ok = sum(abs(x['vie'][0] - x['vie'][1]) < 1 for x in ligne['ennemis'].values())
        print('contrôle : {} ennemis vivants des deux côtés (seulement chez toi {}, seulement chez le bot {}), '
              'même vie {}/{}, écart de position moyen {} (max {})'.format(
                  len(communs), len(ligne['seulement0']), len(ligne['seulement1']), vie_ok, len(communs),
                  round(sum(ecarts) / len(ecarts)) if ecarts else '-', max(ecarts) if ecarts else '-'), flush=True)
        with open(fichier, 'a', encoding='utf-8') as f:
            f.write(json.dumps(ligne, ensure_ascii=False) + '\n')
        bilan['controles'] += 1
        bilan['vie_identique'] += vie_ok
        bilan['ennemis_compares'] += len(communs)
        bilan['ecarts'] += ecarts
        bilan['seulement_un_cote'] += len(ligne['seulement0']) + len(ligne['seulement1'])


def jouer(c, fin, bilan):
    """Décisions du bot, quelques fois par seconde."""
    s0, s1 = copies.sonde(MOI), copies.sonde(BOT)
    cible, e, liste_lue = None, {}, 0.0
    while not fin.is_set():
        try:
            moi, _, sec_moi = mo.pose(s0, mo.pion_du_joueur(s0))
            bot, _, sec_bot = mo.pose(s1, mo.pion_du_joueur(s1))
            if time.time() - liste_lue > 1.0:  # la liste des ennemis coûte une trentaine de commandes : une fois par s
                e, liste_lue = ennemis(s1), time.time()
        except Exception as x:  # noqa: BLE001
            print('bot :', x, flush=True)
            c.avance = c.tir = False
            time.sleep(1)
            continue
        loin = distance(moi, bot) if sec_moi == sec_bot else 0.0
        proches = sorted((distance(bot, v['pos']), k) for k, v in e.items() if v['section'] == sec_bot)
        proches = [(d, k) for d, k in proches if d < PORTEE]
        if proches and loin < TRES_LOIN:
            d, k = proches[0]
            if k != cible:
                print(f'bot : vise {k} ({d:.0f} unités)', flush=True)
                cible = k
                bilan['cibles'].add(k)
            c.cible = e[k]['objet']
            c.tir, c.avance = True, False
            if s1(f"lire {e[k]['objet']} XHealth")['XHealth'] <= 0:  # mort depuis la dernière liste
                liste_lue = 0.0
        else:
            cible = c.cible = None
            c.tir = False
            if loin > LOIN:
                c.regard = (0, angles(bot, moi)[1])  # regard à l'horizontale : il marche droit vers toi
                c.avance = True
            else:
                c.avance = False
        time.sleep(0.25)


def poser_pres_des_ennemis():
    """Toi à 4 m, le bot à 5,5 m du premier ennemi vivant (positions de la copie 0), comme essai_pilote."""
    import essai_cible  # noqa: PLC0415
    import essai_ennemis  # noqa: PLC0415
    s0, s1 = copies.sonde(MOI), copies.sonde(BOT)
    essai_cible.attendre_marionnette(s0)
    pions = essai_ennemis.pions(s0)
    vivants = sorted(c for c, (_, v) in pions.items() if v > 0)
    if not vivants:
        print('aucun ennemi vivant : joueurs laissés où ils sont', flush=True)
        return
    L = s0(f'lire {pions[vivants[0]][0]} XPrivateLocalLocation')['XPrivateLocalLocation']
    for s, dx in ((s0, 400), (s1, 550)):
        j = s('lire {} Pawn'.format(s('etat')['controleur']))['Pawn']
        s(f"ecrire {j} XPrivateLocalLocation {L['X'] + dx:.0f},{L['Y']:.0f},{L['Z'] + 50:.0f}")
    print(f'joueurs posés près de {vivants[0]}', flush=True)


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    sauvegarde = args[0] if args else 'TWN3'
    minutes = next((float(a.split('=')[1]) for a in sys.argv if a.startswith('--minutes=')), None)
    sortie = os.path.join(DEPOT, 'local', 'essais', datetime.datetime.now().strftime('%Y%m%d_%H%M%S') + '_bot')
    os.makedirs(sortie, exist_ok=True)
    resultat = {'debut': datetime.datetime.now().isoformat(timespec='seconds'), 'sauvegarde': sauvegarde}
    bilan = {'debut_t': time.time(), 'controles': 0, 'vie_identique': 0, 'ennemis_compares': 0, 'ecarts': [],
             'seulement_un_cote': 0, 'cibles': set()}
    avant = essai_coop.empreintes()
    fin = threading.Event()
    c = Commandes()
    try:
        if '--deja' not in sys.argv:
            resultat['mondes'] = demarrer.demarrer(sauvegarde, 2)
        if '--pres-des-ennemis' in sys.argv:
            poser_pres_des_ennemis()
        print('\nC\'est parti : tu joues la fenêtre de gauche (copie 0), le bot joue celle de droite (copie 1).'
              '\nCtrl+C ici pour arrêter le bot.\n', flush=True)
        fils = [threading.Thread(target=c.boucle, daemon=True),
                threading.Thread(target=controler, args=(fin, os.path.join(sortie, 'synchro.jsonl'), bilan),
                                 daemon=True)]
        quelles = ([] if '--mortel' in sys.argv else [BOT]) + ([MOI] if '--toi-invincible' in sys.argv else [])
        if quelles:
            fils.append(threading.Thread(target=soigner, args=(fin, quelles), daemon=True))
        for f in fils:
            f.start()
        threading.Thread(target=jouer, args=(c, fin, bilan), daemon=True).start()
        limite = time.time() + minutes * 60 if minutes else None
        while not limite or time.time() < limite:
            time.sleep(0.5)
    except KeyboardInterrupt:
        print('arrêt demandé', flush=True)
    except Exception as x:  # noqa: BLE001
        resultat['erreur'] = repr(x)
        print('erreur :', x, flush=True)
    finally:
        fin.set()
        c.fin.set()
        c.avance = c.tir = False
        time.sleep(1.0)
        for i in (0, 1):
            log = os.path.join(essai_coop.COPIES, str(i), 'Binaries', 'Win32', 'coop.log')
            try:
                with open(log, encoding='utf-8', errors='replace') as f:
                    resultat[f'coop_log_{i}'] = [l.rstrip() for l in f if 'ennemi' in l and ' s : ' not in l][-30:]
            except OSError:
                pass
        if '--arreter' in sys.argv:
            resultat['arret'] = demarrer.gamepool('down')[1].splitlines()[-1:]
        e = bilan['ecarts']
        resultat['synchro'] = {
            'controles': bilan['controles'],
            'vie_identique': f"{bilan['vie_identique']}/{bilan['ennemis_compares']}",
            'ecart_position_moyen': round(sum(e) / len(e)) if e else None,
            'ecart_position_max': max(e) if e else None,
            'ennemis_vivants_d_un_seul_cote': bilan['seulement_un_cote'],
            'cibles_du_bot': sorted(bilan['cibles'])}
        apres = essai_coop.empreintes()
        resultat['fichiers_du_joueur_changes'] = sorted(f for f in set(avant) | set(apres) if avant.get(f) != apres.get(f))
        with open(os.path.join(sortie, 'resultat.json'), 'w', encoding='utf-8') as f:
            json.dump(resultat, f, indent=1, ensure_ascii=False)
        print(json.dumps(resultat['synchro'], indent=1, ensure_ascii=False))
        print('fichiers du joueur changés :', resultat['fichiers_du_joueur_changes'] or 'aucun')
        print('sortie :', sortie)


if __name__ == '__main__':
    main()
