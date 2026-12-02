"""Essai hors jeu du flux fiable d'événements d'histoire (sonde/histoire.cpp) et de la barrière de groupe.

Deux pairs simulés (hôte et client) échangent des paquets comme le vrai code : numéros de séquence, acquittements,
epochs de flux, journal d'envoi borné, saut de trou après 2 s, état de barrière. Aucune copie du jeu n'est requise,
donc cet essai tourne partout (contrairement aux autres essai_*.py, qui lancent le jeu).

Il vérifie aussi, par lecture des sources, que les correctifs v35 sont bien présents dans sonde/histoire.cpp et
sonde/coop.cpp : si quelqu'un les retire, l'essai échoue même si la simulation Python passe.

    python -I outils/essai_histoire.py

Code de sortie 0 si tout passe, 1 sinon.
"""
import os
import sys
from collections import deque

ICI = os.path.dirname(os.path.abspath(__file__))
SONDE = os.path.join(ICI, '..', 'sonde')

# --- modèle du protocole (miroir de sonde/histoire.cpp, version corrigée) -------------------------------------

JOURNAL_MAX = 256
DELAI_TROU = 2.0


class Evenement:
    __slots__ = ('seq', 'genre', 'param_u8', 'id_cible')

    def __init__(self, seq, genre, param_u8, id_cible):
        self.seq = seq
        self.genre = genre
        self.param_u8 = param_u8
        self.id_cible = id_cible


class Paquet:
    __slots__ = ('epoch', 'ack', 'est_intent', 'evenements')

    def __init__(self, epoch, ack, est_intent, evenements):
        self.epoch = epoch
        self.ack = ack
        self.est_intent = est_intent
        self.evenements = evenements


class Barriere:
    def __init__(self):
        self.active = False
        self.id = 0
        self.moi_pret = False
        self.partenaire_pret = False
        self.moi_init = False
        self.obj = 0
        self.autorisee_id = 0


class Pair:
    """Un joueur : hôte (fait foi) ou client (envoie des intentions)."""

    def __init__(self, est_hote, nom):
        self.est_hote = est_hote
        self.nom = nom
        self.temps = 0.0
        self.prochain_seq = 0
        self.dernier_ack_recu = 0
        self.dernier_seq_applique = 0
        self.dernier_ack_envoye = 0
        self.epoch_histoire = 1 if est_hote else 0
        self.epoch_envoi = 1
        self.epoch_hote_vu = 0
        self.epoch_client_vu = 0
        self.journal = deque()
        self.attente = {}
        self.heure_trou = 0.0
        self.journal_deborde = False
        self.barriere = Barriere()
        self.journal_log = []
        self.appliques = []

    def fait_foi(self):
        return self.est_hote

    # --- envoi -------------------------------------------------
    def ajouter_evenement(self, genre, param_u8, id_cible):
        if len(self.journal) >= JOURNAL_MAX:
            abandonne = self.journal[0].seq
            self.journal.popleft()
            if not self.journal_deborde:
                self.journal_deborde = True
                self.journal_log.append(f"outgoing journal full: dropping event {abandonne}")
        self.prochain_seq += 1
        self.journal.append(Evenement(self.prochain_seq, genre, param_u8, id_cible))

    def envoyer_fiable(self):
        """Construit le paquet à envoyer (événements non acquittés, acquittement courant)."""
        self.dernier_ack_envoye = self.dernier_seq_applique
        epoch = self.epoch_histoire if self.fait_foi() else self.epoch_envoi
        evts = [e for e in self.journal if e.seq > self.dernier_ack_recu][:8]
        return Paquet(epoch, self.dernier_seq_applique, not self.fait_foi(), evts)

    # --- réception ---------------------------------------------
    def traiter_paquet(self, p):
        if self.fait_foi():
            # flux client -> hôte : le client envoie son propre epoch, changé quand il recommence sa numérotation
            if p.est_intent and p.epoch != self.epoch_client_vu:
                self.epoch_client_vu = p.epoch
                self.attente.clear()
                self.dernier_seq_applique = 0
                self.dernier_ack_envoye = 0
                self.journal_log.append(f"client stream restarted (epoch {p.epoch})")
        else:
            if p.epoch > self.epoch_histoire:
                nouvel_epoch = p.epoch != self.epoch_hote_vu
                self.epoch_histoire = p.epoch
                self.epoch_hote_vu = p.epoch
                self.attente.clear()
                if nouvel_epoch:
                    self.dernier_seq_applique = 0
                    self.dernier_ack_envoye = 0
                self.journal_log.append(f"adopted Host Epoch {self.epoch_histoire}")
            elif p.epoch < self.epoch_histoire:
                return  # paquet périmé d'un epoch précédent

        # un acquittement ne peut pas dépasser ce qu'on a envoyé
        if p.ack > self.dernier_ack_recu and p.ack <= self.prochain_seq:
            self.dernier_ack_recu = p.ack
            while self.journal and self.journal[0].seq <= self.dernier_ack_recu:
                self.journal.popleft()
            self.journal_deborde = False

        for e in p.evenements:
            if e.seq > self.dernier_seq_applique and len(self.attente) < JOURNAL_MAX:
                self.attente[e.seq] = e

    # --- application (dans l'ordre des numéros, saut de trou après 2 s) ---
    def suivre(self):
        avant = self.dernier_seq_applique
        while self.dernier_seq_applique + 1 in self.attente:
            e = self.attente.pop(self.dernier_seq_applique + 1)
            self.appliquer(e)
            self.dernier_seq_applique += 1
        if not self.attente or self.dernier_seq_applique != avant:
            self.heure_trou = 0.0
        elif self.heure_trou == 0.0:
            self.heure_trou = self.temps
        elif self.temps - self.heure_trou >= DELAI_TROU:
            premier = min(self.attente)
            self.journal_log.append(
                f"sequence gap after {self.dernier_seq_applique}, skipping to {premier}")
            self.dernier_seq_applique = premier - 1
            self.heure_trou = 0.0

    def appliquer(self, e):
        self.appliques.append(e.seq)
        if e.genre == 'barriere' and e.param_u8 == 1:
            # nouvelle barrière du partenaire : l'état local d'une ancienne ne vaut plus
            if not self.barriere.active or self.barriere.id != e.id_cible:
                self.barriere.moi_init = False
                self.barriere.moi_pret = False
                self.barriere.obj = 0
            self.barriere.active = True
            self.barriere.id = e.id_cible
            self.barriere.partenaire_pret = True

    # --- barrière locale ---------------------------------------
    def retenir_barriere(self, id_porte):
        """Le joueur local retient une porte de transition ; rend False si elle est retenue."""
        b = self.barriere
        if b.autorisee_id == id_porte:
            return True
        if b.active and b.id == id_porte and b.partenaire_pret and b.moi_pret:
            return True
        # le « prêt » du partenaire ne vaut que pour la porte où il attend déjà
        partenaire_pret_meme_porte = b.active and b.id == id_porte and b.partenaire_pret
        b.active = True
        b.id = id_porte
        b.moi_init = True
        b.moi_pret = True
        b.partenaire_pret = partenaire_pret_meme_porte
        self.ajouter_evenement('barriere', 1, id_porte)
        return False

    def suivre_barriere(self):
        b = self.barriere
        if b.active and b.moi_pret and b.partenaire_pret:
            b.autorisee_id = b.id
            b.active = False
            self.ajouter_evenement('barriere', 3, b.id)

    # --- remises à zéro ----------------------------------------
    def reinitialiser_session(self, partenaire_relance):
        self.prochain_seq = 0
        self.dernier_ack_recu = 0
        self.journal_deborde = False
        self.epoch_envoi += 1
        if partenaire_relance:
            self.dernier_seq_applique = 0
            self.dernier_ack_envoye = 0
            self.epoch_hote_vu = 0
            self.epoch_client_vu = 0
        self.journal.clear()
        self.attente.clear()
        self.heure_trou = 0.0
        self.barriere = Barriere()
        self.epoch_histoire = (max(1, self.epoch_histoire) + 1) if self.fait_foi() else 0

    def reinitialiser_monde(self):
        if self.fait_foi():
            self.epoch_histoire += 1
            self.prochain_seq = 0
            self.dernier_ack_recu = 0
        else:
            self.epoch_histoire = 0
        self.journal.clear()
        self.attente.clear()
        self.heure_trou = 0.0
        self.barriere = Barriere()


def pas(hote, client, dt=0.02):
    """Un tour de boucle : chacun envoie, l'autre reçoit, puis chacun applique."""
    hote.temps += dt
    client.temps += dt
    client.traiter_paquet(hote.envoyer_fiable())
    hote.traiter_paquet(client.envoyer_fiable())
    hote.suivre()
    client.suivre()
    hote.suivre_barriere()
    client.suivre_barriere()


def attendre(hote, client, secondes, dt=0.02):
    for _ in range(int(secondes / dt)):
        pas(hote, client, dt)


# --- vérifications --------------------------------------------------------------------------------------------

VERIFS = 0
ECHECS = 0


def verifie(condition, message):
    global VERIFS, ECHECS
    VERIFS += 1
    if not condition:
        ECHECS += 1
        print(f"  ECHEC : {message}")


def scenario_flux_normal():
    print("1. flux normal hôte -> client")
    hote, client = Pair(True, 'hote'), Pair(False, 'client')
    for k in range(20):
        hote.ajouter_evenement('remote', 0, k)
    attendre(hote, client, 2.0)
    verifie(client.dernier_seq_applique == 20, f"client a appliqué {client.dernier_seq_applique}, attendu 20")
    verifie(len(hote.journal) == 0, f"journal hôte non vidé ({len(hote.journal)})")


def scenario_journal_plein():
    print("2. journal plein (partenaire muet) : le trou est sauté")
    hote, client = Pair(True, 'hote'), Pair(False, 'client')
    for k in range(300):
        hote.ajouter_evenement('remote', 0, k)
    verifie(any('outgoing journal full' in l for l in hote.journal_log), "débordement non noté chez l'hôte")
    attendre(hote, client, 8.0)
    verifie(any('sequence gap' in l for l in client.journal_log), "trou non sauté chez le client")
    verifie(client.dernier_seq_applique == 300, f"client bloqué à {client.dernier_seq_applique}, attendu 300")
    verifie(len(hote.journal) == 0, "journal hôte non vidé après acquittements")


def scenario_relance_client():
    print("3. le client relance son réseau depuis le menu : l'hôte doit reprendre son flux")
    hote, client = Pair(True, 'hote'), Pair(False, 'client')
    for k in range(4):
        hote.ajouter_evenement('remote', 0, k)   # flux hôte -> client en cours
    for k in range(5):
        client.ajouter_evenement('intent', 0, k)
    attendre(hote, client, 1.0)
    verifie(hote.dernier_seq_applique == 5, f"hôte a appliqué {hote.dernier_seq_applique}, attendu 5")
    verifie(client.dernier_seq_applique == 4, f"client a appliqué {client.dernier_seq_applique}, attendu 4")
    client.reinitialiser_session(False)  # Déconnecter / Connecter depuis le menu
    verifie(client.dernier_seq_applique == 4, "le flux hôte -> client ne doit pas repartir")
    for k in range(3):
        client.ajouter_evenement('intent', 0, k)
    attendre(hote, client, 1.0)
    verifie(any('client stream restarted' in l for l in hote.journal_log), "redémarrage non vu chez l'hôte")
    verifie(hote.dernier_seq_applique == 3, f"hôte bloqué à {hote.dernier_seq_applique}, attendu 3")


def scenario_relance_hote():
    print("4. l'hôte relance son réseau depuis le menu : le client doit reprendre")
    hote, client = Pair(True, 'hote'), Pair(False, 'client')
    for k in range(4):
        hote.ajouter_evenement('remote', 0, k)
    attendre(hote, client, 1.0)
    hote.reinitialiser_session(False)
    for k in range(2):
        hote.ajouter_evenement('remote', 0, k)
    attendre(hote, client, 1.0)
    verifie(client.dernier_seq_applique == 2, f"client bloqué à {client.dernier_seq_applique}, attendu 2")


def scenario_changement_monde():
    print("5. changements de monde d'un seul côté")
    hote, client = Pair(True, 'hote'), Pair(False, 'client')
    for k in range(3):
        hote.ajouter_evenement('remote', 0, k)
    attendre(hote, client, 1.0)
    client.reinitialiser_monde()  # le client change de monde seul : il réadopte le même epoch de l'hôte
    for k in range(3):
        hote.ajouter_evenement('remote', 0, k)
    attendre(hote, client, 1.0)
    verifie(client.dernier_seq_applique == 6,
            f"client reparti de zéro à tort ({client.dernier_seq_applique}, attendu 6)")
    # l'hôte change de monde : nouvel epoch, le client repart de 1
    hote.reinitialiser_monde()
    for k in range(2):
        hote.ajouter_evenement('remote', 0, k)
    attendre(hote, client, 1.0)
    verifie(client.dernier_seq_applique == 2, f"client n'a pas suivi le nouvel epoch ({client.dernier_seq_applique})")


def scenario_ack_perime():
    print("6. acquittement périmé après une remise à zéro")
    hote, client = Pair(True, 'hote'), Pair(False, 'client')
    for k in range(5):
        hote.ajouter_evenement('remote', 0, k)
    attendre(hote, client, 1.0)
    # l'hôte remet son flux à zéro ; un ancien acquittement (5) encore en vol ne doit pas être accepté
    hote.reinitialiser_session(False)
    hote.traiter_paquet(Paquet(hote.epoch_histoire, 5, False, []))
    verifie(hote.dernier_ack_recu == 0, f"acquittement périmé accepté ({hote.dernier_ack_recu})")


def scenario_barriere():
    print("7. barrière de groupe : l'état d'une ancienne barrière ne doit pas déborder")
    hote, client = Pair(True, 'hote'), Pair(False, 'client')
    verifie(not hote.retenir_barriere(1), "porte 1 non retenue")
    verifie(hote.barriere.active and hote.barriere.moi_pret and not hote.barriere.partenaire_pret,
            "état de barrière incohérent après retenue")
    # le partenaire arrive à la porte 1
    hote.appliquer(Evenement(99, 'barriere', 2, 1))
    hote.barriere.partenaire_pret = True
    hote.suivre_barriere()
    verifie(not hote.barriere.active and hote.barriere.autorisee_id == 1, "porte 1 non relâchée")
    # nouvelle porte 3 : le « prêt » de la porte 1 ne vaut pas
    verifie(not hote.retenir_barriere(3), "porte 3 non retenue")
    verifie(not hote.barriere.partenaire_pret, "le prêt de la porte 1 déborde sur la porte 3")
    # le partenaire propose la porte 2 : l'état local de la porte 3 ne doit pas être rejoué
    verifie(not client.retenir_barriere(2), "porte 2 non retenue côté client")
    attendre(hote, client, 0.3)
    verifie(hote.barriere.active and hote.barriere.id == 2, "la barrière du partenaire n'a pas été adoptée")
    verifie(not hote.barriere.moi_pret, "l'hôte est prêt sans être allé à la porte")
    verifie(not hote.barriere.moi_init, "l'action de l'ancienne porte serait rejouée")


def scenario_barriere_meme_porte():
    print("8. même porte : le « prêt » du partenaire reste acquis")
    hote, client = Pair(True, 'hote'), Pair(False, 'client')
    verifie(not client.retenir_barriere(5), "porte 5 non retenue côté client")
    attendre(hote, client, 0.3)
    verifie(hote.barriere.active and hote.barriere.id == 5 and hote.barriere.partenaire_pret
            and not hote.barriere.moi_pret, "le partenaire n'est pas prêt côté hôte")
    verifie(not hote.retenir_barriere(5), "l'hôte retient la même porte")
    verifie(hote.barriere.partenaire_pret, "le prêt du partenaire a été oublié sur la même porte")
    hote.suivre_barriere()
    verifie(not hote.barriere.active and hote.barriere.autorisee_id == 5, "porte 5 non relâchée")


# --- vérifications sur les sources C++ (les correctifs doivent être présents) --------------------------------

def verifie_sources():
    print("9. correctifs présents dans les sources C++")
    with open(os.path.join(SONDE, 'histoire.cpp'), encoding='utf-8') as f:
        histo = f.read()
    with open(os.path.join(SONDE, 'coop.cpp'), encoding='utf-8') as f:
        coop = f.read()
    verifie('EpochClientVu' in histo and 'EpochEnvoi' in histo and 'EpochHoteVu' in histo,
            "epochs de flux absents de histoire.cpp")
    verifie('HeureTrou' in histo and 'sequence gap' in histo, "saut de trou absent de histoire.cpp")
    verifie('P.AckSeq <= ProchainSeqEnvoi' in histo, "garde-fou d'acquittement absent de histoire.cpp")
    verifie('PartenairePretMemePorte' in histo, "barrière : prêt conservé sur la même porte absent")
    verifie('ReinitialiserSession(bool' in histo, "ReinitialiserSession(bool) absent de histoire.cpp")
    verifie('ReinitialiserSession(false)' in coop and 'ReinitialiserSession(true)' in coop,
            "appels ReinitialiserSession(false/true) absents de coop.cpp")
    verifie('Empreinte(Nom(Modele))' in coop, "arme de la marionnette : nom court absent de coop.cpp")
    verifie('VersionPaquet = 35' in coop, "VersionPaquet n'est pas 35 dans coop.cpp")
    verifie('T - DernierFlush >= 500' in coop, "flush borné du journal absent de coop.cpp")
    verifie('MondeCache' in coop, "cache de NomDuMonde absent de coop.cpp")


def main():
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    scenario_flux_normal()
    scenario_journal_plein()
    scenario_relance_client()
    scenario_relance_hote()
    scenario_changement_monde()
    scenario_ack_perime()
    scenario_barriere()
    scenario_barriere_meme_porte()
    verifie_sources()
    print(f"{VERIFS} vérifications, {ECHECS} échec(s)")
    sys.exit(0 if ECHECS == 0 else 1)


if __name__ == '__main__':
    main()
