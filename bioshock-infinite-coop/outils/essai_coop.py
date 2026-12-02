"""Essai complet du module coop sur deux copies de test, sans personne au clavier.

    python -I outils/essai_coop.py [--garder]     # --garder : laisse les copies tourner à la fin

1. Empreintes des fichiers du joueur (Steam Cloud de 8870, Documents\\My Games\\BioShock Infinite, fichiers clés de
   l'installation) ; elles doivent être identiques à la fin, sinon l'essai échoue.
2. Lance les copies 0 et 1 (tools/gamepool de coop-anything), nouvelle partie dans les deux.
3. Attend que chaque copie ait fait apparaître la marionnette de l'autre (coop.log).
4. Test du cercle : le joueur de la copie 1 décrit un cercle (pose écrite par le tube) ; on échantillonne la marionnette
   dans la copie 0. Mesures : écart pendant le mouvement, écart une fois le joueur arrêté (convergence), cadence.
5. Capture de la marionnette dans la copie 0, bilans de coop.log, arrêt des copies, comparaison des empreintes.
Sortie : local/essais/<date>/ (résultat JSON, captures, journaux).
"""
import datetime
import glob
import hashlib
import json
import math
import os
import re
import shutil
import subprocess
import sys
import threading
import time

ICI = os.path.dirname(os.path.abspath(__file__))
DEPOT = os.path.dirname(ICI)
sys.path.insert(0, ICI)
import copies  # noqa: E402
import fenetres  # noqa: E402
import marionnette as mo  # noqa: E402

bp = copies.bp
PROFIL = os.environ['USERPROFILE']
COOP_ANYTHING = os.path.join(PROFIL, 'coop-anything')
COLOMBIE = '--colombie' in sys.argv  # reprise de la sauvegarde TWN du joueur (centre d'accueil), par le vrai menu
CONFIG = os.path.join(ICI, 'gamepool_bi_menu.json' if COLOMBIE else 'gamepool_bi.json')
SAUVEGARDE_JOUEUR = os.path.join(os.environ['USERPROFILE'], 'coop-anything', 'local',
                                 'sauvegarde-steamcloud-8870-2026-10-30b', 'remote')  # copie, jamais l'original
COPIES = os.path.join(COOP_ANYTHING, 'local', 'instances', 'bioshock-infinite')
JEU = r'C:\Program Files (x86)\Steam\steamapps\common\BioShock Infinite'
# d3d11.dll du jeu n'y est pas : c'est bi_sonde, que le kit de modding du joueur recompile et recopie lui-même
CLES_JEU = ['Binaries/Win32/BioShockInfinite.exe', 'Binaries/Win32/steam_appid.txt',
            'XGame/Config/DefaultEngine.ini', 'XGame/CookedPCConsole_FR/XCore.xxx',
            'XGame/CookedPCConsole_FR/GlobalShaderCache-PC-D3D-SM5.bin']


# Index du Steam Cloud que Steam lui-même réécrit à chaque lancement du jeu (horodatages), copies de test comprises :
# le compter faisait échouer tous les essais sans que rien du joueur n'ait changé.
REECRITS_PAR_STEAM = {'remotecache.vdf'}


def empreintes():
    """sha256 des fichiers du joueur qui ne doivent pas changer."""
    h = {}
    dossiers = glob.glob(r'C:\Program Files (x86)\Steam\userdata\*\8870') + \
        [os.path.join(PROFIL, 'Documents', 'My Games', 'BioShock Infinite')]
    fichiers = [os.path.join(JEU, f) for f in CLES_JEU]
    for d in dossiers:
        for r, _, fs in os.walk(d):
            fichiers += [os.path.join(r, f) for f in fs]
    for f in fichiers:
        if os.path.basename(f).lower() in REECRITS_PAR_STEAM:
            continue
        with open(f, 'rb') as x:
            h[f] = hashlib.sha256(x.read()).hexdigest()
    return h


def gamepool(*args):
    r = subprocess.run([sys.executable, '-I', os.path.join(COOP_ANYTHING, 'tools', 'gamepool', 'gamepool.py'),
                        '--config', CONFIG, *args], capture_output=True, text=True, cwd=COOP_ANYTHING)
    return r.returncode, (r.stdout + r.stderr).strip()


def journal(i):
    try:
        with open(os.path.join(COPIES, str(i), 'Binaries', 'Win32', 'coop.log'), encoding='utf-8', errors='replace') as f:
            return f.read()
    except OSError:
        return ''


def pieds(s):
    """Décalage vertical attendu entre la pose du joueur et sa marionnette : Mesh.Translation.Z du pion local."""
    m = s('lire pc Pawn')['Pawn']
    return s('lire {} Translation'.format(s(f'lire {m} Mesh')['Mesh']))['Translation']['Z']


def marionnette_de(i):
    """Marionnette de la copie i d'après coop.log (la dernière créée). Pas « le premier XReactiveSkeletalMeshActor » :
    l'arme de la marionnette, la main des toniques et les corbeaux sont de la même classe ; ni toute ligne
    « coop : marionnette ... » (« marionnette visible », « marionnette traversable »...)."""
    m = re.findall(r'^coop : marionnette (\S+\.(?:XProtectionObjectiveActor|XReactiveSkeletalMeshActor)_\d+) ', journal(i),
                   re.M)  # classe ciblable par l'IA depuis les paquets v17, l'ancienne en repli
    return m[-1] if m else None


def preparer_colombie():
    """Chaque copie repart d'un SaveCloud ne contenant qu'une copie de la sauvegarde TWN et du profil du joueur."""
    for i in (0, 1):
        sc = os.path.join(COPIES, str(i), 'SaveCloud')
        if os.path.exists(sc):
            os.rename(sc, sc + '_essais_' + datetime.datetime.now().strftime('%Y%m%d_%H%M%S_%f'))
        os.makedirs(os.path.join(sc, 'SaveData'))
        shutil.copy(os.path.join(SAUVEGARDE_JOUEUR, 'profile.bin'), os.path.join(sc, 'profile.bin'))
        for f in os.listdir(os.path.join(SAUVEGARDE_JOUEUR, 'SaveData')):
            if f.startswith('TWN-0_'):
                src = os.path.join(SAUVEGARDE_JOUEUR, 'SaveData', f)
                for ext in ('.sav', '.bkm'):                  # le .sav n'existe pas toujours : même contenu que le .bkm
                    shutil.copy(src, os.path.join(sc, 'SaveData', os.path.splitext(f)[0] + ext))


def reprendre(i, res):
    try:
        import continuer
        res[i] = continuer.continuer(i)['monde']
    except Exception as e:  # noqa: BLE001
        res[i] = f'erreur : {e}'


def nouvelle_partie(i, res):
    try:
        s = copies.sonde(i, 240)
        while not s('ping').get('reflexion'):
            time.sleep(0.5)
        s('focus garder')
        bp.attendre_etat(s, lambda e: e.get('monde') == 'XEntry_P' and e.get('temps', 0) > 10, 240)
        res[i] = bp.aller(s, 'barque', 300)['monde']
    except Exception as e:  # noqa: BLE001
        res[i] = f'erreur : {e}'


def cercle(sortie, rayon=80.0, duree=12.0):
    s, c = copies.sonde(1), copies.sonde(0)
    pion = mo.pion_du_joueur(s)
    m = marionnette_de(0)
    # le joueur passe de l'écran « 1912 » (section 0) à la barque (section 1) quelques secondes après le début
    fin = time.time() + 120
    while not COLOMBIE and mo.pose(s, pion)[2] != 1 and time.time() < fin:
        time.sleep(1)
    time.sleep(2)
    centre, rot, sec = mo.pose(s, pion)
    dz = pieds(c)
    t0 = time.time()
    pendant, k = [], 0
    try:
        while time.time() - t0 < duree:
            a = 2 * math.pi * (time.time() - t0) / 6.0        # un tour en 6 s (environ 84 unités/s)
            voulu = (centre[0] + rayon * math.cos(a), centre[1] + rayon * math.sin(a), centre[2])
            s('ecrire {} XPrivateLocalLocation {:.3f},{:.3f},{:.3f}'.format(pion, *voulu))
            s(f'appeler {pion} ForceUpdateComponents 0 1')
            if k % 2 == 0:
                q, _, _ = mo.pose(c, m)
                # pose lue à (0, 0, 0) de temps en temps (sonde, comme dans essai_synchro) : relevé écarté. Le 7/11, un
                # seul (68 091 unités d'écart) faisait passer l'écart moyen de ~4 à 407, et l'essai échouait
                if any(q):
                    pendant.append(math.dist((voulu[0], voulu[1], voulu[2] + dz), q))
            k += 1
        s('ecrire {} XPrivateLocalLocation {:.3f},{:.3f},{:.3f}'.format(pion, *centre))
        s(f'appeler {pion} ForceUpdateComponents 0 1')
        time.sleep(1.0)
        q, _, sec_c = mo.pose(c, m)
        if not any(q):
            q, _, sec_c = mo.pose(c, m)
        arret = math.dist((centre[0], centre[1], centre[2] + dz), q)
        sec = mo.pose(s, pion)[2]
    finally:
        s('ecrire {} XPrivateLocalLocation {:.3f},{:.3f},{:.3f}'.format(pion, *centre))
    w = c(f'appeler {m} XGetWorldLocation')['ReturnValue']
    bp.viser(c, (w['X'], w['Y'], w['Z'] + 40), 280, 200, 80)
    bp.capturer(c, os.path.join(sortie, 'copie0_marionnette.png'))
    c('vue jeu')
    return {'ecart_moyen_pendant': round(sum(pendant) / max(len(pendant), 1), 1),
            'ecart_max_pendant': round(max(pendant, default=0), 1), 'echantillons': len(pendant),
            'ecart_apres_arret': round(arret, 2), 'meme_section': sec_c == sec}


def marche_filmee(sortie, vitesse=140.0, duree=4.0):
    """Le joueur de la copie 1 avance en ligne droite (pose écrite à ~60 Hz) pendant qu'on filme la marionnette dans la
    copie 0, caméra fixe de côté : quatre images à 0,6 s d'écart, pour voir si elle marche."""
    s, c = copies.sonde(1), copies.sonde(0)
    pion = mo.pion_du_joueur(s)
    m = marionnette_de(0)
    depart, rot, _ = mo.pose(s, pion)
    w = c(f'appeler {m} XGetWorldLocation')['ReturnValue']
    bp.viser(c, (w['X'] + vitesse * duree / 2, w['Y'], w['Z'] + 50), 420, 90, 60)
    images = []

    def filmer():
        time.sleep(0.8)
        for k in range(4):
            images.append(bp.capturer(c, os.path.join(sortie, f'marche_{k}.png'))[0])
            time.sleep(0.6)

    t = threading.Thread(target=filmer)
    t.start()
    t0 = time.time()
    while time.time() - t0 < duree:
        x = depart[0] + vitesse * (time.time() - t0)
        s('ecrire {} XPrivateLocalLocation {:.3f},{:.3f},{:.3f}'.format(pion, x, depart[1], depart[2]))
        s(f'appeler {pion} ForceUpdateComponents 0 1')
    t.join()
    s('ecrire {} XPrivateLocalLocation {:.3f},{:.3f},{:.3f}'.format(pion, *depart))
    c('vue jeu')
    anim = [l for l in journal(0).splitlines() if 'animation' in l]
    return {'images': [os.path.basename(i) for i in images], 'animation': anim[-1:] if anim else []}


def test_rejoindre():
    """F8 simulé (fichier rejoindre.demande) dans la copie 0 : son joueur doit finir près de celui de la copie 1."""
    s0, s1 = copies.sonde(0), copies.sonde(1)
    p0, p1 = mo.pion_du_joueur(s0), mo.pion_du_joueur(s1)
    cible = mo.pose(s1, p1)
    s1('ecrire {} XPrivateLocalLocation {:.3f},{:.3f},{:.3f}'.format(p1, cible[0][0] + 400, cible[0][1], cible[0][2]))
    s1(f'appeler {p1} ForceUpdateComponents 0 1')
    time.sleep(1.5)
    avant = math.dist(mo.pose(s0, p0)[0], mo.pose(s1, p1)[0])
    open(os.path.join(COPIES, '0', 'Binaries', 'Win32', 'rejoindre.demande'), 'w').close()
    time.sleep(2.0)
    apres = math.dist(mo.pose(s0, p0)[0], mo.pose(s1, p1)[0])
    return {'distance_avant': round(avant, 1), 'distance_apres': round(apres, 1), 'ok': apres < 150}


def endurance(minutes):
    """Les deux joueurs se baladent en même temps (pas aléatoires autour de leur départ, ~140 unités/s), avec un F8 de
    la copie 0 toutes les 2 minutes. Toutes les 5 s : écart entre chaque joueur et sa marionnette dans l'autre copie,
    une fois le joueur arrêté une seconde. Échec si une copie ne répond plus."""
    import random
    fin = time.time() + 60 * minutes
    stop = threading.Event()
    pause = {0: threading.Event(), 1: threading.Event()}
    erreurs = []

    def balade(i):
        try:
            s = copies.sonde(i)
            p = mo.pion_du_joueur(s)
            depart, _, _ = mo.pose(s, p)
            x, y, z = depart
            cap = random.uniform(0, 2 * math.pi)
            while not stop.is_set():
                if pause[i].is_set():
                    time.sleep(0.05)
                    continue
                cap += random.uniform(-0.4, 0.4)
                if math.dist((x, y), depart[:2]) > 300:
                    cap = math.atan2(depart[1] - y, depart[0] - x)
                x += 140 * 0.05 * math.cos(cap)
                y += 140 * 0.05 * math.sin(cap)
                s('ecrire {} XPrivateLocalLocation {:.3f},{:.3f},{:.3f}'.format(p, x, y, z))
                s(f'appeler {p} ForceUpdateComponents 0 1')
                time.sleep(0.05)
        except Exception as e:  # noqa: BLE001
            erreurs.append(f'balade {i} : {e}')

    fils = [threading.Thread(target=balade, args=(i,)) for i in (0, 1)]
    [f.start() for f in fils]
    mesures, k, dernier_f8 = [], 0, time.time()
    try:
        while time.time() < fin and not erreurs:
            time.sleep(5)
            for i, j in ((1, 0), (0, 1)):                    # joueur de i, marionnette dans j
                pause[i].set()
                time.sleep(1.0)
                try:
                    si, sj = copies.sonde(i, 10), copies.sonde(j, 10)
                    a = mo.pose(si, mo.pion_du_joueur(si))[0]
                    b = mo.pose(sj, marionnette_de(j))[0]
                    mesures.append(round(math.dist((a[0], a[1], a[2] + pieds(sj)), b), 1))
                except Exception as e:  # noqa: BLE001
                    erreurs.append(f'mesure {i}->{j} : {e}')
                pause[i].clear()
            if time.time() - dernier_f8 > 120:
                dernier_f8 = time.time()
                pause[0].set()
                open(os.path.join(COPIES, '0', 'Binaries', 'Win32', 'rejoindre.demande'), 'w').close()
                time.sleep(1.5)
                pause[0].clear()
                k += 1
    finally:
        stop.set()
        [f.join(10) for f in fils]
    vivantes = {}
    for i in (0, 1):
        try:
            vivantes[i] = bool(copies.sonde(i, 10)('ping').get('reflexion'))
        except Exception:  # noqa: BLE001
            vivantes[i] = False
    return {'minutes': minutes, 'mesures': len(mesures), 'ecart_max_arrete': max(mesures, default=None),
            'ecart_moyen_arrete': round(sum(mesures) / len(mesures), 1) if mesures else None, 'f8': k,
            'vivantes': vivantes, 'erreurs': erreurs[:5]}


def bilans(i):
    return [l for l in journal(i).splitlines() if ' s : envoyés ' in l][-3:]


def main():
    garder = '--garder' in sys.argv
    sortie = os.path.join(DEPOT, 'local', 'essais', datetime.datetime.now().strftime('%Y%m%d_%H%M%S'))
    os.makedirs(sortie, exist_ok=True)
    resultat = {'debut': datetime.datetime.now().isoformat(timespec='seconds')}
    avant = empreintes()
    resultat['fichiers_proteges'] = len(avant)
    inis = [os.path.join(COPIES, str(i), 'Binaries', 'Win32', 'coop.ini') for i in (0, 1)]
    if '--mode-joueur' in sys.argv:                           # réglage des joueurs : hôte + client par coop.ini
        with open(inis[0], 'w', encoding='utf-8') as f:
            f.write('[coop]\nrole=hote\nport=7790\n')
        with open(inis[1], 'w', encoding='utf-8') as f:
            f.write('[coop]\nrole=client\nhote=127.0.0.1:7790\n')
        resultat['mode'] = 'joueur (coop.ini : hôte port 7790, client 127.0.0.1:7790)'
    if '--mode-steam' in sys.argv:                            # réseau Steam ; un seul compte ici : ami = soi-même
        compte = os.path.basename(glob.glob(r'C:\Program Files (x86)\Steam\userdata\*\8870')[0].rsplit('\\', 1)[0])
        ami = 76561197960265728 + int(compte)
        for ini in inis:
            with open(ini, 'w', encoding='utf-8') as f:
                f.write(f'[coop]\nrole=steam\nami={ami}\n')
        resultat['mode'] = f'steam (ami = mon propre SteamID {ami})'
    try:
        if COLOMBIE:
            preparer_colombie()
        # copies laissées ouvertes par un essai précédent (série essai_tout) : arrêtées, sinon « nouvelle partie »
        # attendait 240 s le menu d'accueil d'une copie déjà en jeu
        gamepool('down')
        code, texte = gamepool('up', '--n', '2', '--allow-foreign')
        resultat['lancement'] = texte.splitlines()[-2:]
        if code:
            raise RuntimeError('gamepool up : ' + texte)
        fenetres.ranger()                                     # côte à côte, pour suivre l'essai à l'écran
        res = {}
        th = [threading.Thread(target=reprendre if COLOMBIE else nouvelle_partie, args=(i, res)) for i in (0, 1)]
        [t.start() for t in th]
        [t.join() for t in th]
        resultat['parties'] = res
        fin = time.time() + 60
        while time.time() < fin and not (marionnette_de(0) and marionnette_de(1)):
            time.sleep(1)
        resultat['marionnettes'] = {0: marionnette_de(0), 1: marionnette_de(1)}
        if marionnette_de(0) and marionnette_de(1):
            time.sleep(6)                                     # un bilan de coop.log complet
            if '--sans-cercle' in sys.argv:                   # diagnostic : marionnettes immobiles 2 minutes
                time.sleep(120)
                resultat['immobile_120s'] = {i: bool(copies.sonde(i, 5)('ping').get('reflexion')) for i in (0, 1)}
            else:
                resultat['cercle'] = cercle(sortie)
                if COLOMBIE:
                    resultat['marche'] = marche_filmee(sortie)
                    resultat['rejoindre'] = test_rejoindre()
                    for a in sys.argv:
                        if a.startswith('--endurance='):
                            resultat['endurance'] = endurance(float(a.split('=')[1]))
                time.sleep(60)                                # tenue : les deux copies doivent encore répondre
                resultat['vivantes_apres_60s'] = {i: bool(copies.sonde(i, 5)('ping').get('reflexion')) for i in (0, 1)}
            time.sleep(5)
        resultat['bilans'] = {0: bilans(0), 1: bilans(1)}
        resultat['animation'] = {i: ([l for l in journal(i).splitlines() if l.startswith('coop : animation')] or ['aucune'])[-1]
                                 for i in (0, 1)}
    except Exception as e:  # noqa: BLE001
        resultat['erreur'] = str(e)
    finally:
        for i in (0, 1):
            src = os.path.join(COPIES, str(i), 'Binaries', 'Win32')
            for n in ('coop.log', 'bi_sonde.log', 'garde_fichiers.log', 'stockage_steam.log', 'plantage.log'):
                if os.path.exists(os.path.join(src, n)):
                    shutil.copy(os.path.join(src, n), os.path.join(sortie, f'copie{i}_{n}'))
        if not garder:
            resultat['arret'] = gamepool('down')[1].splitlines()[-1:]
            time.sleep(3)
            for ini in inis:                                  # les essais suivants repartent en mode copies de test
                if os.path.exists(ini):
                    os.remove(ini)
        resultat['reseau'] = {i: [l for l in journal(i).splitlines()
                                  if l.startswith(('coop : hôte', 'coop : client', 'coop : Steam', 'coop : attention',
                                                   'coop : steam', 'coop : interfaces'))][:3]
                              for i in (0, 1)}
        apres = empreintes()
        changes = sorted(f for f in set(avant) | set(apres) if avant.get(f) != apres.get(f))
        resultat['fichiers_du_joueur_changes'] = [f.replace(PROFIL, '%USERPROFILE%') for f in changes]
        c = resultat.get('cercle', {})
        # Steam avec un seul compte : les deux copies ont le même SteamID et Steam remet chaque paquet à celle qui lit
        # la première (vu 2026-11-12 : copie 0 à 0-9 paquets reçus par 5 s, copie 1 à 130). L'écart de la marionnette
        # dépend alors du hasard : on juge seulement que Steam porte les paquets (bilans), pas la synchro.
        steam_seul = '--mode-steam' in sys.argv
        if steam_seul:
            recus = {i: sum(int(n) for n in re.findall(r'reçus (\d+)', ' '.join(resultat.get('bilans', {}).get(i, []))))
                     for i in (0, 1)}
            resultat['steam_un_compte'] = {'recus_par_steam': recus, 'synchro': 'non jugée (un seul compte)'}
        synchro_ok = (sum(recus.values()) >= 100) if steam_seul else (
            c and c['ecart_apres_arret'] < 1.0 and c['ecart_moyen_pendant'] < 40)
        resultat['resultat'] = 'OK' if (not changes and c and synchro_ok and c['meme_section']
                                        and not any(str(v).startswith('erreur') for v in resultat.get('parties', {}).values())
                                        and all(resultat.get('vivantes_apres_60s', {}).values())
                                        and (not resultat.get('endurance') or (all(resultat['endurance']['vivantes'].values())
                                             and not resultat['endurance']['erreurs'] and (resultat['endurance']['ecart_max_arrete'] or 0) < 5))
                                        and (not COLOMBIE or not any(' 0 nœuds' in a or a == 'aucune' for a in resultat.get('animation', {}).values()))) else 'ECHEC'
        with open(os.path.join(sortie, 'resultat.json'), 'w', encoding='utf-8') as f:
            json.dump(resultat, f, indent=1, ensure_ascii=False)
        print(json.dumps(resultat, indent=1, ensure_ascii=False))
        print('sortie :', sortie)
    sys.exit(0 if resultat['resultat'] == 'OK' else 1)


if __name__ == '__main__':
    main()
