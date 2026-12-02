"""Toniques du partenaire à Battleship Bay : le joueur 0 lance chaque tonique, la copie 1 doit le rejouer.

    python -I outils/essai_toniques.py [--deja] [--garder]
    # --deja : copies déjà lancées sur BW2 ; --garder : copies laissées ouvertes

1. Empreintes des fichiers du joueur (comme essai_coop.py) : identiques à la fin, sinon échec.
2. Les copies reprennent BW2 (la sauvegarde qui charge les 8 toniques ; la triche des copies de test les donne tous),
   les joueurs sont avancés vers la promenade (outils/vers_ponton.py). toniques.essai posé à côté des DLL : chaque
   projectile, piège, arc et effet lancé ou rejoué est écrit au journal (sinon seulement les premiers de chaque sorte).
3. Pour chaque tonique : mis en main (la fenêtre d'explication d'un premier tonique met le jeu en pause : fermée), puis
   un lancer bref et un lancer maintenu vers le sol devant. Chez le partenaire (copie 1), dans les 4 s :
   - chaque projectile lancé (« projectile lancé ici ») reçu avec le même gabarit (« projectiles : reçu ») ;
   - chaque effet envoyé (« effets de zone : X envoyé ») rejoué et allumé (« X rejoué (allumé) ») ;
   - et, par tonique : Devil's Kiss bref explose ; pièges (lancer maintenu de Possession, Devil's Kiss, corbeaux,
     Bucking Bronco, Return to Sender, Shock Jockey) posés avec leur effet d'état ; corbeaux brefs = volée (acteur) ;
     Shock Jockey bref = éclair allumé ; lancer maintenu de Shock Jockey (quatre cristaux) = au moins un arc.
   Les lancers partent chacun dans sa direction, loin du partenaire (voir LACETS).
   Charge, lancé en dernier (il bloque les lancers suivants), n'est pas encore partagé : relevé sans critère, comme
   Undertow maintenu (il attrape un ennemi : rien sans cible). Un lancer qui ne part pas chez le lanceur (le jeu en
   refuse un trop proche du précédent) est refait une fois.
4. Aucun « gabarit ... pas chargé ici », aucun plantage (plantage.log vide).
Sortie : local/essais/<date>_toniques/ (resultat.json, journaux).
"""
import collections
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
import copies  # noqa: E402
import demarrer  # noqa: E402
import essai_cible  # noqa: E402
import essai_coop  # noqa: E402
import essai_options  # noqa: E402
import vers_ponton  # noqa: E402

# (nom court du gabarit Plasmid_*, attentes du lancer bref, attentes du lancer maintenu) ; Charge en dernier
TONIQUES = [
    ('EnrageFounder', 'Possession', [], ['posé']),
    ('DevilsKiss', "Devil's Kiss", ['explosé'], ['posé']),
    ('MurderOfCrowsFounder', 'Corbeaux', ['acteur'], ['posé']),
    ('BuckingBroncoFounder', 'Bucking Bronco', [], ['posé']),
    ('ReturnToSenderInsta', 'Return to Sender', [], ['posé']),
    ('UndertowFounder', 'Undertow', [], None),  # maintenu : attrape un ennemi, rien sans cible
    ('VoltSwarmFounder', 'Shock Jockey', ['éclair'], ['posé', 'arc']),  # 4 cristaux par lancer maintenu : arcs entre eux
    ('VoltSwarmFounder', 'Shock Jockey (2e)', [], ['posé']),  # son éclair va aux cristaux du 1er : pas de planche
    ('Charge', 'Charge', None, None),
]
ATTENTE = 4.0
# Lacet des lancers de chaque tonique (degrés ; joueur 0 posé par vers_ponton, partenaire en -Y, soit vers 270°). L'éclair
# de Shock Jockey ne touche une surface (les planches, 4 m plus loin) qu'entre 170 et 180° : ces deux lacets lui sont
# gardés ; les autres partent plus à droite, chacun ailleurs (au même endroit, l'éclair touchait les pièges d'avant ;
# vers le partenaire, Possession, guidée, et l'éclair touchaient sa marionnette).
LACETS = [160, 154, 148, 142, 136, 130, 179, 172, 124]


def toniques(s0):
    """Nom court -> arme (XWeapon) des toniques du joueur 0."""
    r = {}
    for x in map(str, s0('objets XWeapon 200')):
        if 'PersistentLevel' in x:
            a = s0(f'lire {x} ObjectArchetype').get('ObjectArchetype', '')
            if 'Plasmid_' in a:
                r[a.split('Plasmid_')[1]] = x
    return r


def sans_pause(s, delai=90.0, calme=1.0, copie=0):
    """Un premier tonique en main ouvre une vidéo d'explication puis une fenêtre de texte, qui mettent le jeu en pause :
    validées jusqu'à ce que le jeu tourne calme secondes de suite. D'abord par la touche Entrée postée à la fenêtre de
    la copie (sans premier plan) ; en secours, AcceptOrSelect sur les écrans trouvés par la sonde (sa commande « objets »
    échoue tant que GObjects a des entrées abîmées : vu plus de 90 s après Charge mis en main). fermer_modales du kit ne
    regarde que les fenêtres « Modal » et abandonne après 20 s (vidéo puis texte : plus long)."""
    fin, depuis, tour = time.time() + delai, None, 0
    h = None
    while time.time() < fin:
        try:
            e = s('etat')
        except Exception:  # noqa: BLE001
            time.sleep(0.5)
            continue
        if not e.get('pause'):
            depuis = depuis or time.time()
            if time.time() - depuis >= calme:
                return True
        else:
            depuis = None
            tour += 1
            if h is None:
                h = essai_options.fenetre(copie)
            essai_options.touches(h, 'enter')
            if tour % 4 == 0:
                try:
                    for m in s('objets XGFXMovie 400'):
                        if m.startswith('Transient.') and ('Modal' in m or 'Training' in m):
                            if s(f'appeler {m} IsMoviePlaying').get('ReturnValue'):
                                s(f'appeler {m} AcceptOrSelect')
                except Exception:  # noqa: BLE001
                    pass
        time.sleep(0.5)
    raise RuntimeError(f'le jeu reste en pause après {delai:.0f} s')


def mettre_en_main(s0, pion, inv, arme):
    for _ in range(4):
        s0(f'appeler {inv} EquipWeapon {arme}')
        time.sleep(1.5)
        sans_pause(s0)
        if s0(f'lire {pion} CurrentLHWeapon')['CurrentLHWeapon'] == arme:
            return True
    return False


def lancer(s0, lacet, duree):
    """Lancer vers le sol devant (15° sous l'horizon) ; rend les nouveautés des deux journaux après ATTENTE s."""
    a = [len(essai_coop.journal(i)) for i in (0, 1)]
    s0('ecrire pc XPrivateLocalRotation %d,%d,0' % (int(-15 / 360 * 65536) & 0xffff, lacet))
    time.sleep(0.4)
    s0('appeler pc StartFirePlasmid')
    time.sleep(duree)
    s0('appeler pc StopFirePlasmid')
    time.sleep(ATTENTE)
    return a


def gabarit(chemin):
    return chemin.rsplit('.', 1)[-1]


def juger(j0, j1, attentes):
    """Ce que le lanceur a envoyé, ce que le partenaire a rejoué, et les manques."""
    lances = collections.Counter(gabarit(m) for m in re.findall(r'^coop : projectile lancé ici : \S+ \((\S+)\)', j0, re.M))
    recus = collections.Counter(gabarit(m) for m in re.findall(r'^coop : projectiles : reçu \d+ : (\S+) ', j1, re.M))
    envoyes = set(re.findall(r'^coop : effets de zone : (\S+) envoyé', j0, re.M))
    rejoues = set(re.findall(r'^coop : effets de zone : (\S+) rejoué \(allumé\)', j1, re.M))
    manques = [f'projectile {g} : {recus[g]} reçu(s) pour {n}' for g, n in lances.items() if recus[g] < n]
    manques += [f'effet {e} pas rejoué' for e in sorted(envoyes - rejoues)]
    vus = {
        'posé': bool(re.search(r"^coop : projectiles : \S+ posé, effet d'état lancé", j1, re.M)),
        'explosé': bool(re.search(r'^coop : projectiles : \d+ explosé', j1, re.M)),
        'acteur': bool(re.search(r'^coop : projectiles : reçu \d+ : \S+ \(acteur\)', j1, re.M)),
        'éclair': bool(re.search(r'^coop : effets de zone : éclair vers .*\(allumé\)', j1, re.M)),
        'arc': bool(re.search(r'^coop : projectiles : arc \d+ -> \d+ : \S+XParticleSystemComponent', j1, re.M)),
    }
    manques += [f'pas de « {a} » chez le partenaire' for a in attentes or [] if not vus[a]]
    rien = not lances and not envoyes
    if rien and attentes is not None:
        manques.append('rien lancé chez le lanceur')
    return {'lances': dict(lances), 'recus': dict(recus), 'effets_envoyes': sorted(envoyes),
            'effets_rejoues': sorted(rejoues), 'vus': [k for k, v in vus.items() if v], 'manques': manques}


def main():
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    sortie = os.path.join(DEPOT, 'local', 'essais', datetime.datetime.now().strftime('%Y%m%d_%H%M%S') + '_toniques')
    os.makedirs(sortie, exist_ok=True)
    resultat = {'debut': datetime.datetime.now().isoformat(timespec='seconds'), 'lancers': {}}
    avant = essai_coop.empreintes()
    temoins = [essai_cible.fichier_essai(i, 'toniques.essai') for i in (0, 1)]
    try:
        for f in temoins:
            open(f, 'w').close()
        if '--deja' not in sys.argv:
            resultat['mondes'] = demarrer.demarrer('BW2', 2)
        resultat['attente_marionnettes_s'] = vers_ponton.marionnettes()
        if resultat['attente_marionnettes_s'] is None:
            raise RuntimeError('marionnettes absentes')
        s0 = copies.sonde(0)
        sans_pause(s0, calme=1.5)
        time.sleep(6)  # la triche donne les toniques 5 s après l'arrivée en jeu avec un tonique en main
        pion = s0('lire pc Pawn')['Pawn']
        inv = s0(f'lire {pion} InvManager')['InvManager']
        # lacet de chaque lancer (degrés) : voir LACETS
        lacet0 = 32768
        armes = toniques(s0)
        resultat['toniques_du_joueur'] = sorted(armes)
        for k, (cle, nom, bref, maintenu) in enumerate(TONIQUES):
            lacet = int(LACETS[k] / 360 * 65536) & 0xffff
            if cle not in armes:
                resultat['lancers'][nom] = {'manques': [f'{cle} absent de l\'inventaire du joueur 0']}
                print(f'{nom:20s} ÉCHEC  absent', flush=True)
                continue
            r = {'en_main': mettre_en_main(s0, pion, inv, armes[cle])}
            for mode, duree, attentes in (('bref', 0.1, bref), ('maintenu', 1.6, maintenu)):
                def nouveau(a):
                    return [essai_coop.journal(i)[a[i]:] for i in (0, 1)]
                a = lancer(s0, lacet, duree)
                r[mode] = juger(*nouveau(a), attentes)
                if 'rien lancé chez le lanceur' in r[mode]['manques']:  # refusé par le jeu : refait une fois
                    time.sleep(3)
                    a = lancer(s0, lacet, duree)
                    r[mode] = juger(*nouveau(a), attentes)
                    r[mode]['refait'] = True
                elif r[mode]['manques']:  # arcs de Shock Jockey : parfois après les 4 s (cristaux reliés plus tard)
                    time.sleep(3)
                    r[mode] = juger(*nouveau(a), attentes)
                    r[mode]['attente_s'] = ATTENTE + 3
            r['manques'] = ([] if r['en_main'] else ['pas en main']) + [
                f'{m} : {x}' for m in ('bref', 'maintenu') for x in r[m]['manques']]
            for m, attentes in (('bref', bref), ('maintenu', maintenu)):
                if attentes is None:  # Charge, Undertow maintenu : relevé seulement
                    r[m]['note'] = 'relevé sans critère'
            r['manques'] = [x for x in r['manques'] if not any(
                x.startswith(m + ' : ') and a is None for m, a in (('bref', bref), ('maintenu', maintenu)))]
            resultat['lancers'][nom] = r
            print(f'{nom:20s} {"OK" if not r["manques"] else "ÉCHEC":6s} {"; ".join(r["manques"])[:160]}', flush=True)
            time.sleep(2)
        s0('ecrire pc XPrivateLocalRotation 0,%d,0' % lacet0)
        j1 = essai_coop.journal(1)
        resultat['gabarits_absents'] = re.findall(r'^coop : (?:projectiles|toniques) : [^\n]*pas chargé ici[^\n]*', j1, re.M)
    except Exception as x:  # noqa: BLE001
        resultat['erreur'] = repr(x)
        print('erreur :', x, flush=True)
    finally:
        for f in temoins:
            if os.path.exists(f):
                os.remove(f)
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
        lancers = resultat['lancers']
        resultat['resultat'] = 'OK' if (len(lancers) == len(TONIQUES) and not any(r['manques'] for r in lancers.values())
                                        and not resultat.get('gabarits_absents', ['?'])
                                        and not resultat['fichiers_du_joueur_changes'] and not resultat.get('erreur')
                                        and not any(k.startswith('plantage') for k in resultat)) else 'ECHEC'
        with open(os.path.join(sortie, 'resultat.json'), 'w', encoding='utf-8') as f:
            json.dump(resultat, f, indent=1, ensure_ascii=False)
        print(resultat['resultat'])
        print('sortie :', sortie)
    sys.exit(0 if resultat['resultat'] == 'OK' else 1)


if __name__ == '__main__':
    main()
