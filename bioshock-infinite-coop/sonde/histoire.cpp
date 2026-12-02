// Phase 3: Story, doors, level streaming, loot, RemoteEvents, and Elizabeth sync
// (host-authoritative reliable event log + periodic state convergence).
// Included directly by sonde/coop.cpp inside namespace Coop.
#pragma once

namespace Histoire
{
constexpr uint32_t MagiqueHistoire = 0x48434942;    // « BICH » : événements fiables et intents client
constexpr uint32_t MagiqueEtatMonde = 0x4D434942;   // « BICM » : convergence périodique d'état (hôte -> client)
constexpr int MaxEvenementsPaquet = 8;
constexpr int MaxEntreesEtatMonde = 48;

enum GenreEvenement : uint8_t
{
    EvtAucun = 0,
    EvtRemote = 1,       // ServerCauseRemoteEvent / ServerRemoteEvent
    EvtConsole = 2,      // ServerCauseConsoleEvent
    EvtTriggerSeq = 3,   // SequenceEvent activé (SeqEvent_Touch / XSeqEvent_Used / ...)
    EvtControlDoor = 4,  // XDoor modifiée
    EvtUseReactive = 5,  // XReactiveActor / conteneur / serrure / faille utilisé ou pillé
    EvtLootCurrency = 6, // gain d'argent / crochets (ClientAdjustCurrency, Cost > 0)
    EvtPause = 7,        // shared co-op pause toggle (ParamU8: 1=pause/0=resume, Texte=player name)
    EvtBarrier = 8,      // transition door party barrier (1=waiting, 2=arrived, 3=release)
    EvtLootGrant = 9,    // non-health loot/pickup sync (1=ClientAcquireLootItem, 2=Salts)
    EvtVote = 10,        // dialogue/choice voting (1=start, 2=cast vote, 3=commit winner)
    EvtIntentAction = 11,// client -> host world interaction intent (1=StartUsing, 2=Door, 3=SeqCheckActivate)
    EvtGameplaySection = 12, // host CurrentGameplaySection chapter convergence
    EvtMatineeStart = 13     // host started a SeqAct_Interp cleanly from frame 0
};

enum TypeEtatMonde : uint8_t
{
    EtatAucun = 0,
    EtatStreaming = 1,
    EtatDoor = 2,
    EtatReactive = 3,
    EtatMatinee = 4,
    EtatSequence = 5
};

#pragma pack(push, 1)
struct EntreeEvenement
{
    uint32_t Seq;
    uint8_t Genre;
    uint8_t ParamU8;
    uint16_t ParamU16;
    int32_t ParamI32;
    uint32_t IdCible;
    uint64_t ExtraU64;
    char Texte[64];
};

struct PaquetHistoire
{
    uint32_t Magique;
    uint32_t Version;
    uint32_t Copie;
    uint32_t Monde;
    uint32_t SessionPartenaire;
    uint32_t Epoch;
    uint32_t AckSeq;
    uint8_t EstIntent;  // 0 : hôte -> client (journal autoritaire), 1 : client -> hôte (intention)
    uint8_t Nombre;
    EntreeEvenement E[MaxEvenementsPaquet];
};

struct EntreeEtatMonde
{
    uint32_t Id;
    uint8_t Type;
    uint8_t Etat;
    uint8_t Extra;
    uint8_t Reserve;
    uint16_t ValInt;
    uint16_t Reserve2;
    float ValFloat;
};

struct PaquetEtatMonde
{
    uint32_t Magique;
    uint32_t Version;
    uint32_t Copie;
    uint32_t Monde;
    uint32_t SessionPartenaire;
    uint32_t Epoch;
    uint32_t HostSectionHash;
    uint32_t Numero;
    uint16_t Nombre;
    uint8_t ElizabethActive;
    uint8_t CutsceneActive;
    EntreeEtatMonde E[MaxEntreesEtatMonde];
};
#pragma pack(pop)

static_assert(sizeof(PaquetHistoire) <= TailleMaxPaquet, "PaquetHistoire trop grand");
static_assert(sizeof(PaquetEtatMonde) <= TailleMaxPaquet, "PaquetEtatMonde trop grand");

// --- Accès propriétés sûr ------------------------------------------------------------------------------------------
inline bool LireBoolSafe(uintptr_t O, const char* NomChamp, bool Def = false)
{
    if (!O)
        return Def;
    const uintptr_t D = Decalage(O, NomChamp), P = Champ(Classe(O), NomChamp);
    if (!D || !P)
        return Def;
    return (A<unsigned>(O + D) & A<unsigned>(P + OfsInner)) != 0;
}

inline bool EcrireBoolSafe(uintptr_t O, const char* NomChamp, bool V)
{
    if (!O)
        return false;
    const uintptr_t D = Decalage(O, NomChamp), P = Champ(Classe(O), NomChamp);
    if (!D || !P)
        return false;
    const unsigned M = A<unsigned>(P + OfsInner);
    unsigned& W = A<unsigned>(O + D);
    W = V ? (W | M) : (W & ~M);
    return true;
}

inline uint8_t LireByteSafe(uintptr_t O, const char* NomChamp, uint8_t Def = 0)
{
    const uintptr_t D = O ? Decalage(O, NomChamp) : 0;
    return D ? A<uint8_t>(O + D) : Def;
}

inline void EcrireByteSafe(uintptr_t O, const char* NomChamp, uint8_t V)
{
    if (const uintptr_t D = O ? Decalage(O, NomChamp) : 0)
        A<uint8_t>(O + D) = V;
}

inline int32_t LireIntSafe(uintptr_t O, const char* NomChamp, int32_t Def = 0)
{
    const uintptr_t D = O ? Decalage(O, NomChamp) : 0;
    return D ? A<int32_t>(O + D) : Def;
}

inline void EcrireFloatSafe(uintptr_t O, const char* NomChamp, float V)
{
    if (const uintptr_t D = O ? Decalage(O, NomChamp) : 0)
        A<float>(O + D) = V;
}

inline std::string LireFNameSafe(uintptr_t O, const char* NomChamp)
{
    const uintptr_t D = O ? Decalage(O, NomChamp) : 0;
    return D ? TexteFName(O + D) : "";
}

inline std::string LireStrSafe(uintptr_t O, const char* NomChamp)
{
    const uintptr_t D = O ? Decalage(O, NomChamp) : 0;
    if (!D)
        return "";
    const uintptr_t Data = A<uintptr_t>(O + D);
    const int32_t Num = A<int32_t>(O + D + 4);
    if (!AdressePlausible(Data) || Num <= 1 || Num > 256)
        return "";
    std::string Out;
    Out.reserve(static_cast<size_t>(Num));
    const auto* W = reinterpret_cast<const wchar_t*>(Data);
    for (int I = 0; I < Num - 1 && W[I]; ++I)
        Out.push_back((W[I] >= 32 && W[I] < 127) ? static_cast<char>(W[I]) : ' ');
    return Out;
}

inline void VersMinuscule(std::string& S)
{
    for (char& C : S)
        C = static_cast<char>(tolower(static_cast<unsigned char>(C)));
}

inline uintptr_t ResoudreFonction(const char* CheminFn)
{
    return Resoudre(CheminFn);
}

// --- Cache d'état & échos ------------------------------------------------------------------------------------------
bool AccrochePosee = false;
bool EnApplicationHistoire = false;
DWORD FilJeu = 0;

using FnPE = void(__fastcall*)(uintptr_t Objet, void* Edx, uintptr_t Fonction, void* Parms, void* Result);
FnPE VraiPE = nullptr;

uintptr_t FnServerCauseRemote = 0, FnServerCauseConsole = 0, FnServerRemote = 0;
uintptr_t FnServerStartUsing = 0, FnServerAcceptLoot = 0, FnClientAdjustCurrency = 0;
uintptr_t FnDoorControl = 0, FnSeqCheckActivate = 0, FnReactiveUseDone = 0, FnReactiveTrigger = 0;
uintptr_t FnServerUpdateLevelVis = 0;
uintptr_t FnPCSetPause = 0, FnGISetPause = 0;
uintptr_t FnClientAcquireLoot = 0, FnServerTransactLoot = 0;
uintptr_t FnChoice1 = 0, FnChoice2 = 0, FnClientSubstantiate = 0;
bool FonctionsInitialisees = false;

void InitialiserFonctions()
{
    if (FonctionsInitialisees)
        return;
    FnServerCauseRemote = ResoudreFonction("XCore.XPlayerController:ServerCauseRemoteEvent");
    FnServerCauseConsole = ResoudreFonction("XCore.XPlayerController:ServerCauseConsoleEvent");
    FnServerRemote = ResoudreFonction("XCore.XPlayerController:ServerRemoteEvent");
    FnServerStartUsing = ResoudreFonction("XCore.XPlayerController:ServerStartUsingButtonUseTarget");
    FnServerAcceptLoot = ResoudreFonction("XCore.XPlayerController:ServerAcceptLootFromContainer");
    FnClientAdjustCurrency = ResoudreFonction("XCore.XPlayerController:ClientAdjustCurrency");
    FnDoorControl = ResoudreFonction("XCore.XDoor:OnControlDoor");
    FnSeqCheckActivate = ResoudreFonction("Engine.SequenceEvent:CheckActivate");
    FnReactiveUseDone = ResoudreFonction("XCore.XReactiveActor:OnUseDurationCompleted");
    FnReactiveTrigger = ResoudreFonction("XCore.XReactiveActor:OnTriggerReactiveActor");
    FnServerUpdateLevelVis = ResoudreFonction("XCore.XPlayerController:ServerUpdateLevelVisibility");
    FnPCSetPause = ResoudreFonction("Engine.PlayerController:SetPause");
    FnGISetPause = ResoudreFonction("Engine.GameInfo:SetPause");
    FnClientAcquireLoot = ResoudreFonction("XCore.XPlayerController:ClientAcquireLootItem");
    FnServerTransactLoot = ResoudreFonction("XCore.XPlayerController:ServerTransactLootItem");
    FnChoice1 = ResoudreFonction("XCore.XPlayerController:XActivateScriptedUsePromptChoice1");
    FnChoice2 = ResoudreFonction("XCore.XPlayerController:XActivateScriptedUsePromptChoice2");
    FnClientSubstantiate = ResoudreFonction("XCore.XPlayerController:ClientOnSubstantiationRequested");
    FonctionsInitialisees = (FnServerCauseRemote || FnSeqCheckActivate || FnServerAcceptLoot);
    if (FonctionsInitialisees)
        Noter("coop: story: UE3 functions resolved (PE hook ready, Remote=%p CheckAct=%p Loot=%p)\n",
              reinterpret_cast<void*>(FnServerCauseRemote), reinterpret_cast<void*>(FnSeqCheckActivate),
              reinterpret_cast<void*>(FnServerAcceptLoot));
}

// File fiable sortante & entrante (une par session partenaire)
uint32_t ProchainSeqEnvoi = 0;
uint32_t DernierAckRecu = 0;
uint32_t DernierSeqApplique = 0;
uint32_t DernierAckEnvoye = 0;
uint32_t EpochHoteVu = 0;            // client : dernier epoch vu dans un paquet de l'hôte (0 : jamais)
uint32_t EpochEnvoi = 1;             // epoch de notre propre flux (envoyé par le client, changé à chaque remise à zéro)
uint32_t EpochClientVu = 0;          // hôte : dernier epoch de flux vu dans un paquet du client (0 : jamais)
double HeureTrou = 0.0;             // heure où l'on attend pour la première fois un numéro qui manque (0 : aucun trou)
bool JournalDeborde = false;        // le journal a débordé (noté une fois), remis à faux quand un acquittement arrive
std::deque<EntreeEvenement> JournalEnvoi;
std::unordered_map<uint32_t, EntreeEvenement> AttenteRecus;
std::unordered_map<uint32_t, double> AntiRebondEvenement;  // clé = (Genre<<24)^Id -> heure
std::unordered_map<uint32_t, double> SeqBloqueEcho;        // suppresses outgoing echo for recently received Seq triggers
double DernierEnvoiFiable = 0;
double ArriveeMondeHeure = 0;
uintptr_t MondeHistoire = 0;
uintptr_t DernierPC = 0, DernierPion = 0;
int ModeCutscene = 1;  // 0 = Off (Independent), 1 = Both Follow (Client <-> Host), 2 = Host Only

bool EstDansCutscene(uintptr_t PC, uintptr_t Pion);

// Vérifie GObjects[Idx] == O et que la page mémoire est toujours engagée (zéro exception VEH si un niveau est déchargé)
inline bool HistoireObjetValide(uintptr_t O, int32_t Idx)
{
    if (!AdressePlausible(O) || Idx < 0 || Idx >= NombreObjets() || ObjetNumero(Idx) != O)
        return false;
    MEMORY_BASIC_INFORMATION Mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(O), &Mbi, sizeof(Mbi)) != sizeof(Mbi) ||
        Mbi.State != MEM_COMMIT || (Mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
        return false;
    return true;
}

inline bool HistoireObjetPtrValide(uintptr_t O)
{
    if (!AdressePlausible(O))
        return false;
    MEMORY_BASIC_INFORMATION Mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(O), &Mbi, sizeof(Mbi)) != sizeof(Mbi) ||
        Mbi.State != MEM_COMMIT || (Mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
        return false;
    const int32_t Idx = A<int32_t>(O + 4);
    return Idx >= 0 && Idx < NombreObjets() && ObjetNumero(Idx) == O;
}

// Inventaire des objets du monde suivis
struct ObjStreaming
{
    uintptr_t Obj = 0;
    int32_t Idx = -1;
    uint32_t Id = 0;
    std::string Pkg;
    bool InitConnue = false;
    bool InitLoad = false, InitVis = false;
    uint8_t DernierEtat = 0;
    double ChangeHeure = 0;
};

struct ObjDoor
{
    uintptr_t Obj = 0;
    int32_t Idx = -1;
    uint32_t Id = 0;
    uint8_t InitEtat = 0;
    uint8_t DernierEtat = 0;
    double ChangeHeure = 0;
};

struct ObjReactive
{
    uintptr_t Obj = 0;
    int32_t Idx = -1;
    uint32_t Id = 0;
    uint8_t InitEtat = 0, InitExtra = 0;
    uint8_t DernierEtat = 0, DernierExtra = 0;
    double ChangeHeure = 0;
    bool EstSante = false;
};
struct ObjAirlock
{
    uintptr_t Obj = 0;
    int32_t Idx = -1;
    float Pos[3] = {};
    int32_t Sec = 0;
};

struct ObjMatinee
{
    uintptr_t Obj = 0;
    int32_t Idx = -1;
    uint32_t Id = 0;
    uint8_t InitEtat = 0;
    uint8_t DernierEtat = 0;
    float DernierePos = 0;
    double ChangeHeure = 0;
};

struct ObjSeqEvt
{
    uintptr_t Obj = 0;
    int32_t Idx = -1;
    uint32_t Id = 0;
    uint16_t DernierCount = 0;
    uint8_t DernierEtat = 0;
    double ChangeHeure = 0;
};

std::vector<ObjStreaming> ListeStreaming;
std::vector<ObjDoor> ListeDoors;
std::vector<ObjReactive> ListeReactives;
std::vector<ObjMatinee> ListeMatinees;
std::vector<ObjSeqEvt> ListeSeqEvts;
std::vector<ObjAirlock> ListeAirlocks;

std::unordered_map<uint32_t, EntreeEtatMonde> EtatHoteRecu;
std::unordered_map<uint32_t, uint8_t> DernierStreamEnvoyeClient;
std::unordered_map<uint32_t, uint8_t> DernierMatineeApplique;
std::unordered_map<uintptr_t, int> CacheClassesObj;  // 0=autre, 1=Door, 2=Reactive, 3=Matinee, 4=SeqEvt, 5=Airlock
double DernierInventaire = -100, DernierEnvoiMonde = 0;
uint32_t NumeroEtatMonde = 0;
size_t RotationMonde = 0;
int ElizabethHoteVue = -1;
int ElizabethLocaleVue = -1;
std::string DernierGameplaySection;
uint32_t EpochHistoire = 1;
bool HoteCutsceneVue = false;
double HeureFinCutsceneHote = -100.0;
unsigned CompteurEventsEnvoyes = 0, CompteurEventsAppliques = 0, CompteurEtatsAppliques = 0;

// Phase B: Party Barrier state (#5)
struct EtatBarriere
{
    bool Active = false;
    uint32_t Id = 0;
    uint8_t Genre = 0;  // 1=Door(ServerStartUsing), 2=Button/Reactive, 3=SeqEvt, 4=DoorCtrl
    uintptr_t Obj = 0;
    int32_t ObjIdx = -1;
    uintptr_t ActionArg = 0;
    int32_t ActionIdx = -1;
    float Pos[3] = {};
    int32_t Sec = 0;
    std::string Label;
    bool MoiInit = false;
    bool MoiPret = false;
    bool PartenairePret = false;
    double Debut = 0.0;
    uint32_t AutoriseeId = 0;
    double AutoriseeJusqua = 0.0;
} Barriere;

// Phase C: Choice Voting state (#4)
struct EtatVote
{
    bool Active = false;
    uint32_t Id = 0;
    uintptr_t Act = 0;
    int32_t ActIdx = -1;
    std::string Prompt;
    std::string Opt1 = "Choice 1";
    std::string Opt2 = "Choice 2";
    uint8_t MoiVote = 0;
    uint8_t PartenaireVote = 0;
    double Debut = 0.0;
    uint32_t CommitId = 0;
    double CommitJusqua = 0.0;
} Vote;

// Files d'événements : vidées à chaque changement de monde ou de session.
void ReinitialiserFlux()
{
    JournalEnvoi.clear();
    AttenteRecus.clear();
    AntiRebondEvenement.clear();
    SeqBloqueEcho.clear();
    HeureTrou = 0.0;
}

// Barrière, vote et état du monde reçu : ce qui ne vaut plus après un changement de monde ou de session.
void ReinitialiserEtat()
{
    EtatHoteRecu.clear();
    Barriere = EtatBarriere{};
    BarriereHudActive = false;
    Vote = EtatVote{};
    VoteHudActive = false;
    DemandeVoteMoi = 0;
}

// Nouvelle session. Ce qu'on envoie repart de 1 avec un nouvel epoch, que le partenaire voit et qui lui fait remettre
// à zéro ce qu'il reçoit de nous (sinon il ignorerait nos événements, numéros trop petits pour lui, et le flux
// resterait bloqué). `PartenaireRelance` : le partenaire a relancé son jeu, sa numérotation repart de 1 elle aussi.
// Sinon (réseau arrêté puis relancé depuis le menu) : ce qu'on reçoit de lui continue comme avant.
void ReinitialiserSession(bool PartenaireRelance)
{
    ProchainSeqEnvoi = 0;
    DernierAckRecu = 0;
    JournalDeborde = false;
    ++EpochEnvoi;
    if (PartenaireRelance)
    {
        DernierSeqApplique = 0;
        DernierAckEnvoye = 0;
        EpochHoteVu = 0;
        EpochClientVu = 0;
    }
    ReinitialiserFlux();
    ReinitialiserEtat();
    EpochHistoire = FaitFoi() ? (std::max)(1u, EpochHistoire) + 1u : 0u;
    StoryEpochHud = EpochHistoire;
}

// Changement de monde. Les numéros du flux client -> hôte restent monotones : l'hôte ne les remet pas à zéro de son
// côté (il ignorerait sinon les intentions du client, dont les numéros repartiraient de 1). Le flux hôte -> client,
// lui, repart de 1 avec le nouvel epoch de l'hôte, que le client adopte.
void ReinitialiserMonde()
{
    if (FaitFoi())
    {
        if (MondeHistoire != 0)
            ++EpochHistoire;
        ProchainSeqEnvoi = 0;
        DernierAckRecu = 0;
    }
    else
        EpochHistoire = 0;  // adopté de nouveau au prochain paquet de l'hôte (même epoch : numéros reçus conservés)
    StoryEpochHud = EpochHistoire;
    HostSectionHud[0] = '\0';
    HoteCutsceneVue = false;
    HeureFinCutsceneHote = -100.0;
    MondeHistoire = Monde();
    ArriveeMondeHeure = Heure();
    DernierPC = 0;
    DernierPion = 0;
    ListeStreaming.clear();
    ListeDoors.clear();
    ListeReactives.clear();
    ListeMatinees.clear();
    ListeSeqEvts.clear();
    ListeAirlocks.clear();
    DernierStreamEnvoyeClient.clear();
    DernierMatineeApplique.clear();
    DernierInventaire = -100;
    ElizabethHoteVue = -1;
    ElizabethLocaleVue = -1;
    DernierGameplaySection.clear();
    ReinitialiserFlux();
    ReinitialiserEtat();
}

inline uint8_t PackDoorState(uintptr_t D)
{
    const uint8_t DS = LireByteSafe(D, "DoorState", 0) & 0x0F;
    const uint8_t Dir = (LireByteSafe(D, "OpenedFromDirection", 0) & 0x03) << 4;
    const uint8_t Lock = LireBoolSafe(D, "bDoorLocked") ? 0x40 : 0;
    const uint8_t Scr = LireBoolSafe(D, "bDoorScriptManaged") ? 0x80 : 0;
    return DS | Dir | Lock | Scr;
}

inline uint8_t PackReactiveState(uintptr_t R, uint8_t& OutExtra)
{
    const uint8_t Loot = LireByteSafe(R, "CurrentLootableState", 0) & 0x07;
    const uint8_t Dis = LireBoolSafe(R, "bUseDisabled") ? 0x08 : 0;
    const uint8_t Shut = LireBoolSafe(R, "bIsShutDown") ? 0x10 : 0;
    const uint8_t Pick = LireBoolSafe(R, "HasBeenLockpicked") ? 0x20 : 0;
    const uint8_t Multi = LireBoolSafe(R, "bIsMultiUseCompleted") ? 0x40 : 0;
    const uint8_t Hid = LireBoolSafe(R, "bHidden") ? 0x80 : 0;
    OutExtra = LireByteSafe(R, "ReplicatedSubstantiationState", 0);
    return Loot | Dis | Shut | Pick | Multi | Hid;
}

inline uint8_t PackMatineeState(uintptr_t M)
{
    const uint8_t Pl = LireBoolSafe(M, "bIsPlaying") ? 0x01 : 0;
    const uint8_t Pa = LireBoolSafe(M, "bPaused") ? 0x02 : 0;
    const uint8_t Rv = LireBoolSafe(M, "bReversePlayback") ? 0x04 : 0;
    const uint8_t Cnt = static_cast<uint8_t>((LireIntSafe(M, "ActivateCount") & 0x1F) << 3);
    return Pl | Pa | Rv | Cnt;
}

inline bool CheminIgnorePourHistoire(const std::string& C)
{
    return C.find("AdaptiveTraining") != std::string::npos || C.find("Default__") != std::string::npos ||
           C.find("RewardCode") != std::string::npos || C.find("MemDump") != std::string::npos ||
           C.find("Debug") != std::string::npos || C.find("DontShowBackup") != std::string::npos ||
           C.find("Achievement_") != std::string::npos;
}

void AjouterEvenementSortant(uint8_t Genre, uint8_t U8, uint16_t U16, int32_t I32, uint32_t IdCible,
                             const std::string& Texte, double DebounceSec = 0.0, uint64_t ExtraU64 = 0)
{
    const double Maintenant = Heure();
    const uint32_t Cle = (static_cast<uint32_t>(Genre) << 24) ^ IdCible ^ (U16 << 8) ^ static_cast<uint32_t>(ExtraU64);
    if (DebounceSec > 0.0)
    {
        const auto It = AntiRebondEvenement.find(Cle);
        if (It != AntiRebondEvenement.end() && Maintenant - It->second < DebounceSec)
            return;
        AntiRebondEvenement[Cle] = Maintenant;
    }
    if (JournalEnvoi.size() >= 256)
    {
        // Le partenaire n'acquitte plus (ailleurs, au menu, coupé) : on abandonne le plus ancien. Le receveur saute
        // le trou au bout de 2 s (voir SuivreHistoire), sinon tout ce qui suit resterait bloqué chez lui.
        const uint32_t Abandonne = JournalEnvoi.front().Seq;
        JournalEnvoi.pop_front();
        if (!JournalDeborde)
        {
            JournalDeborde = true;
            Noter("coop: story: outgoing journal full (partner not acknowledging): dropping event %u\n", Abandonne);
        }
    }
    EntreeEvenement E{};
    E.Seq = ++ProchainSeqEnvoi;
    E.Genre = Genre;
    E.ParamU8 = U8;
    E.ParamU16 = U16;
    E.ParamI32 = I32;
    E.IdCible = IdCible;
    E.ExtraU64 = ExtraU64;
    if (!Texte.empty())
        strncpy_s(E.Texte, Texte.c_str(), sizeof(E.Texte) - 1);
    JournalEnvoi.push_back(E);
    ++CompteurEventsEnvoyes;
}

void EnvoyerPausePartagee(bool Etat, const char* Qui)
{
    if (!SessionPartenaire)
        return;
    AjouterEvenementSortant(EvtPause, Etat ? 1 : 0, 0, 0, Etat ? 1u : 2u, Qui ? Qui : "", 0.05);
}

// --- Phase B helpers: Health filter (#7) & Transition Door Party Barrier (#5) --------------------------------------
bool LireCoordActor(uintptr_t O, float Out[3], int32_t& OutSec)
{
    if (!HistoireObjetPtrValide(O))
        return false;
    const uintptr_t DLoc = Decalage(O, "XPrivateLocalLocation") ? Decalage(O, "XPrivateLocalLocation") : Decalage(O, "Location");
    if (!DLoc)
        return false;
    memcpy(Out, reinterpret_cast<void*>(O + DLoc), 12);
    OutSec = LireIntSafe(O, "XFloatingSectionIndex", 0);
    return PositionSaine(Out);
}

void VersMondeAbsoluHist(int32_t Sec, const float In[3], double Out[3])
{
    Out[0] = In[0];
    Out[1] = In[1];
    Out[2] = In[2];
    if (const float* M = Sec ? MatriceSection(Sec) : nullptr)
    {
        double Tmp[3];
        ParSection(M, Out, Tmp, true);
        memcpy(Out, Tmp, sizeof(Tmp));
    }
}

double DistanceEntrePoints(const float A_[3], int32_t SecA, const float B_[3], int32_t SecB)
{
    double WA[3], WB[3];
    VersMondeAbsoluHist(SecA, A_, WA);
    VersMondeAbsoluHist(SecB, B_, WB);
    const double DX = WA[0] - WB[0], DY = WA[1] - WB[1], DZ = WA[2] - WB[2];
    return std::sqrt(DX * DX + DY * DY + DZ * DZ);
}

bool EstObjetSante(uintptr_t O, const std::string& Ch)
{
    std::string Comb = Ch;
    if (O && HistoireObjetPtrValide(O))
    {
        if (const uintptr_t Arch = LireObjet(O, "ObjectArchetype"))
            Comb += " " + Chemin(Arch);
        const std::string UseS = LireStrSafe(O, "UseDisplayString");
        if (!UseS.empty())
            Comb += " " + UseS;
    }
    VersMinuscule(Comb);
    static const char* const NonSante[] = {"salt", "vigor", "infusion", "gear", "lockpick", "coin", "silver",
                                           "dollar", "money", "ammo", "weapon", "plasmid", "nostrum", "voxophone"};
    for (const char* K : NonSante)
        if (Comb.find(K) != std::string::npos)
            return false;
    static const char* const MotsSante[] = {
        "health", "medkit", "med_kit", "medical", "bandage", "apple", "pineapple", "potato", "peach",
        "banana", "orange", "cottoncandy", "popcorn", "hotdog", "sandwich", "cracker", "chocolate", "cheese",
        "cake", "bread", "food", "fruit", "snack", "soda", "coffee", "alcohol", "beer", "whiskey", "wine",
        "absinthe", "cigarette", "heal"
    };
    for (const char* K : MotsSante)
        if (Comb.find(K) != std::string::npos)
            return true;
    return false;
}

bool PresDAirlock(const float Pos[3], int32_t Sec)
{
    for (const auto& A_ : ListeAirlocks)
    {
        if (HistoireObjetValide(A_.Obj, A_.Idx) && DistanceEntrePoints(Pos, Sec, A_.Pos, A_.Sec) <= 750.0)
            return true;
    }
    return false;
}

bool EstPorteTransition(uintptr_t D, const std::string& Ch, std::string& OutNom)
{
    if (!D || !HistoireObjetPtrValide(D) || !EstA(D, "XDoor") ||
        (A<unsigned>(D + OfsDrapeaux) & (RF_ClassDefaultObject | RF_ArchetypeObject)))
        return false;
    bool EstTrans = LireBoolSafe(D, "bWaitingForStreamingLevels");
    if (!EstTrans)
    {
        if (const uintptr_t DBlk = Decalage(D, "BlockOnLevelFullyStreamedIn"))
        {
            const int32_t Num = A<int32_t>(D + DBlk + 4);
            if (Num > 0 && Num < 128)
                EstTrans = true;
        }
    }
    std::string Low = Ch + " " + LireStrSafe(D, "UseDisplayString");
    VersMinuscule(Low);
    if (!EstTrans)
    {
        static const char* const Cues[] = {"airlock", "elevator", "gondola", "barge", "zeppelin",
                                           "turnstile", "chapter", "airship", "transition", "skyline_gate"};
        for (const char* K : Cues)
            if (Low.find(K) != std::string::npos)
            {
                EstTrans = true;
                break;
            }
    }
    float Pos[3] = {};
    int32_t Sec = 0;
    if (!EstTrans && LireCoordActor(D, Pos, Sec) && PresDAirlock(Pos, Sec))
        EstTrans = true;
    if (!EstTrans)
        return false;
    OutNom = LireStrSafe(D, "UseDisplayString");
    if (OutNom.empty())
        OutNom = "Transition Door";
    return true;
}

bool EstDeclencheurTransition(uintptr_t O, const std::string& Ch, std::string& OutNom)
{
    if (!O || !HistoireObjetPtrValide(O) ||
        (A<unsigned>(O + OfsDrapeaux) & (RF_ClassDefaultObject | RF_ArchetypeObject)))
        return false;
    if (EstA(O, "XDoor"))
        return EstPorteTransition(O, Ch, OutNom);
    std::string Low = Ch;
    const std::string UseS = LireStrSafe(O, "UseDisplayString");
    if (!UseS.empty())
        Low += " " + UseS;
    if (const uintptr_t Arch = LireObjet(O, "ObjectArchetype"))
        Low += " " + Chemin(Arch);
    VersMinuscule(Low);
    static const char* const Ign[] = {"vending", "vendor", "slotmachine", "radio", "kinetoscope",
                                      "coin", "health", "food", "medkit", "salt", "lock", "tear"};
    for (const char* K : Ign)
        if (Low.find(K) != std::string::npos)
            return false;
    bool EstTrans = EstA(O, "XSeqEvent_AirlockLevelStreamingVolumeEvent");
    if (!EstTrans)
    {
        static const char* const Cues[] = {"airlock", "elevator", "gondola", "barge", "airship",
                                           "zeppelin", "turnstile", "load_", "mapchange", "nextchapter",
                                           "leveltransition"};
        for (const char* K : Cues)
            if (Low.find(K) != std::string::npos)
            {
                EstTrans = true;
                break;
            }
    }
    if (!EstTrans)
        return false;
    OutNom = !UseS.empty() ? UseS : "Level Transition";
    return true;
}

bool VerifierOuRetenirBarriere(uint32_t Id, uint8_t Genre, uintptr_t Obj, uintptr_t ActionArg,
                               const std::string& NomHud)
{
    if (!BarrierePorteActive || EnApplicationHistoire || !EnLigneActif(Heure()))
        return true;  // allow immediately
    if (Barriere.AutoriseeId == Id && Heure() <= Barriere.AutoriseeJusqua)
        return true;  // unlocked by barrier release
    if (Barriere.Active && Barriere.Id == Id && Barriere.PartenairePret && Barriere.MoiPret)
        return true;

    float Pos[3] = {};
    int32_t Sec = 0;
    if (!LireCoordActor(Obj, Pos, Sec) && DernierPion)
        LireCoordActor(DernierPion, Pos, Sec);

    // Check if partner is already right beside the barrier (< 500 UU)
    if (PartenaireIci && Marionnette && !Cachee && OfsLoc && OfsSection && ObjetToujoursLa(Marionnette))
    {
        const float* ML = reinterpret_cast<const float*>(Marionnette + OfsLoc);
        const int32_t SecM = A<int32_t>(Marionnette + OfsSection);
        const double D = DistanceEntrePoints(Pos, Sec, ML, SecM);
        if (D <= 500.0)
            return true;
        BarriereDistPartenaireM = D / 100.0;
    }
    else
        BarriereDistPartenaireM = 999.0;

    // Le « prêt » du partenaire ne vaut que pour la porte où il attend : celui d'une ancienne barrière ne doit pas
    // libérer la nouvelle. Mais s'il attend déjà à cette porte-ci, il reste prêt (sinon on l'oublierait en retenant
    // la même porte que lui, et la barrière ne se relâcherait plus). À lire avant de modifier Barriere ci-dessous.
    const bool PartenairePretMemePorte = Barriere.Active && Barriere.Id == Id && Barriere.PartenairePret;

    // Hold transition and wait for partner
    Barriere.Active = true;
    Barriere.Id = Id;
    Barriere.Genre = Genre;
    Barriere.Obj = Obj;
    Barriere.ObjIdx = HistoireObjetPtrValide(Obj) ? A<int32_t>(Obj + 4) : -1;
    Barriere.ActionArg = ActionArg;
    Barriere.ActionIdx = HistoireObjetPtrValide(ActionArg) ? A<int32_t>(ActionArg + 4) : -1;
    memcpy(Barriere.Pos, Pos, sizeof(Pos));
    Barriere.Sec = Sec;
    Barriere.Label = NomHud.substr(0, 32);
    Barriere.MoiInit = true;
    Barriere.MoiPret = true;
    Barriere.PartenairePret = PartenairePretMemePorte;
    Barriere.Debut = Heure();

    BarriereHudActive = true;
    BarriereMoiPret = true;
    BarrierePartenairePret = Barriere.PartenairePret;
    memcpy(BarriereHudPos, Pos, sizeof(Pos));
    BarriereHudSec = Sec;
    strncpy_s(BarriereHudLabel, Barriere.Label.c_str(), sizeof(BarriereHudLabel) - 1);

    char Payload[64];
    sprintf_s(Payload, "%.24s@%.0f,%.0f,%.0f", Barriere.Label.c_str(), Pos[0], Pos[1], Pos[2]);
    AjouterEvenementSortant(EvtBarrier, 1 /*Waiting*/, Genre, Sec, Id, Payload, 0.4);
    Noter("coop: barrier: holding '%s' (dist=%.1fm), waiting for partner\n", Barriere.Label.c_str(),
          BarriereDistPartenaireM);
    return false;
}

// --- Détour ProcessEvent (capture temps réel sans polling) ---------------------------------------------------------
void __fastcall DetourProcessEvent(uintptr_t Objet, void* Edx, uintptr_t Fonction, void* Parms, void* Result)
{
    if (!Actif || !ReflexionValide || EnApplicationHistoire || GetCurrentThreadId() != FilJeu || !Monde() ||
        NomDuMonde() == "XEntry_P")
    {
        VraiPE(Objet, Edx, Fonction, Parms, Result);
        return;
    }

    if ((Fonction == FnChoice1 || Fonction == FnChoice2) && VoteChoixActif && SessionPartenaire &&
        EnLigneActif(Heure()))
    {
        const uintptr_t Act = DernierPC ? LireObjet(DernierPC, "ScriptedUsePromptAction") : 0;
        const uint32_t IdP = (Act && HistoireObjetPtrValide(Act)) ? Empreinte(Chemin(Act)) : (Vote.Active ? Vote.Id : 1u);
        if (Vote.CommitId != IdP || Heure() > Vote.CommitJusqua)
        {
            const uint8_t Choix = (Fonction == FnChoice1) ? 1 : 2;
            if (!Vote.Active && Act && HistoireObjetPtrValide(Act))
            {
                Vote.Active = true;
                Vote.Id = IdP;
                Vote.Act = Act;
                Vote.ActIdx = A<int32_t>(Act + 4);
                Vote.Debut = Heure();
                Vote.MoiVote = 0;
                Vote.PartenaireVote = 0;
                Vote.Prompt = LireStrSafe(Act, "PromptToDisplay");
                const std::string O1 = LireFNameSafe(Act, "Choice1InputAlias");
                const std::string O2 = LireFNameSafe(Act, "Choice2InputAlias");
                Vote.Opt1 = (!O1.empty() && O1 != "None") ? O1.substr(0, 24) : "Choice 1";
                Vote.Opt2 = (!O2.empty() && O2 != "None") ? O2.substr(0, 24) : "Choice 2";
                char Buf[64];
                sprintf_s(Buf, "%.18s|%.18s|%.22s", Vote.Opt1.c_str(), Vote.Opt2.c_str(), Vote.Prompt.c_str());
                AjouterEvenementSortant(EvtVote, 1 /*Start*/, 0, 0, Vote.Id, Buf, 0.3);
            }
            if (Vote.Active)
            {
                Vote.MoiVote = Choix;
                AjouterEvenementSortant(EvtVote, 2 /*Cast*/, Choix, 0, Vote.Id, "", 0.05);
                Noter("coop: vote: local choice %u recorded for prompt 0x%08x\n", Choix, Vote.Id);
            }
            if (Parms)
                if (const uintptr_t PR = Champ(Fonction, "ReturnValue"))
                {
                    const unsigned M = A<unsigned>(PR + OfsInner);
                    A<unsigned>(reinterpret_cast<uintptr_t>(Parms) + A<int>(PR + OfsOffset)) &= ~M;
                }
            return;
        }
    }

    if ((Fonction == FnPCSetPause || Fonction == FnGISetPause) && Parms && SessionPartenaire && OnlineNoPause &&
        !SharedPauseActif)
    {
        bool bPause = false;
        if (const uintptr_t PB = Champ(Fonction, "bPause"))
            bPause = (A<unsigned>(reinterpret_cast<uintptr_t>(Parms) + A<int>(PB + OfsOffset)) & A<unsigned>(PB + OfsInner)) != 0;
        if (bPause)
        {
            if (const uintptr_t PR = Champ(Fonction, "ReturnValue"))
            {
                const unsigned M = A<unsigned>(PR + OfsInner);
                A<unsigned>(reinterpret_cast<uintptr_t>(Parms) + A<int>(PR + OfsOffset)) &= ~M;
            }
            return;  // Suppress UE3 pause while online unless SharedPauseActif is active
        }
    }

    if (Fonction == FnServerCauseRemote || Fonction == FnServerCauseConsole || Fonction == FnServerRemote)
    {
        std::string EvtName;
        if (Parms)
            if (const uintptr_t P = Champ(Fonction, "EventName"))
                EvtName = TexteFName(reinterpret_cast<uintptr_t>(Parms) + A<int>(P + OfsOffset));
        VraiPE(Objet, Edx, Fonction, Parms, Result);
        bool Ok = true;
        if (Parms)
            if (const uintptr_t R = Champ(Fonction, "ReturnValue"))
                Ok = (A<unsigned>(reinterpret_cast<uintptr_t>(Parms) + A<int>(R + OfsOffset)) & A<unsigned>(R + OfsInner)) != 0;
        if (Ok && FaitFoi() && !EvtName.empty() && !CheminIgnorePourHistoire(EvtName))
        {
            const uint8_t Genre = (Fonction == FnServerCauseConsole) ? EvtConsole : EvtRemote;
            Noter("coop: story: captured %s('%s')\n", Genre == EvtConsole ? "ConsoleEvent" : "RemoteEvent",
                  EvtName.c_str());
            AjouterEvenementSortant(Genre, 0, 0, 0, Empreinte(EvtName), EvtName, 0.5);
        }
        return;
    }

    if (Fonction == FnSeqCheckActivate && Parms)
    {
        bool bTest = false;
        uintptr_t InOrig = 0, InInst = 0;
        if (const uintptr_t PT = Champ(Fonction, "bTest"))
            bTest = (A<unsigned>(reinterpret_cast<uintptr_t>(Parms) + A<int>(PT + OfsOffset)) & A<unsigned>(PT + OfsInner)) != 0;
        if (const uintptr_t PO = Champ(Fonction, "InOriginator"))
            InOrig = A<uintptr_t>(reinterpret_cast<uintptr_t>(Parms) + A<int>(PO + OfsOffset));
        if (const uintptr_t PI = Champ(Fonction, "InInstigator"))
            InInst = A<uintptr_t>(reinterpret_cast<uintptr_t>(Parms) + A<int>(PI + OfsOffset));
        const bool ParJoueurLocal = (DernierPion && (InInst == DernierPion || InOrig == DernierPion)) ||
                                    (DernierPC && InInst == DernierPC);
        if (!bTest && ParJoueurLocal && ObjetToujoursLa(Objet))
        {
            const std::string Ch = Chemin(Objet);
            std::string NomBar;
            if (!CheminIgnorePourHistoire(Ch) && EstDeclencheurTransition(Objet, Ch, NomBar) &&
                !VerifierOuRetenirBarriere(Empreinte(Ch), 3 /*Seq*/, Objet, InOrig ? InOrig : InInst, NomBar))
            {
                if (const uintptr_t PR = Champ(Fonction, "ReturnValue"))
                {
                    const unsigned M = A<unsigned>(PR + OfsInner);
                    A<unsigned>(reinterpret_cast<uintptr_t>(Parms) + A<int>(PR + OfsOffset)) &= ~M;
                }
                return;
            }
            if (MondeAutoriteHote && !FaitFoi() && SessionPartenaire && EnLigneActif(Heure()) &&
                Heure() - ArriveeMondeHeure > 3.0 &&
                Ch.find("Vending") == std::string::npos && Ch.find("Vendor") == std::string::npos &&
                Ch.find("SlotMachine") == std::string::npos && !CheminIgnorePourHistoire(Ch) &&
                (EstA(Objet, "XSeqEvent_Used") || EstA(Objet, "SeqEvent_Touch") ||
                 EstA(Objet, "XSeqEvent_AirlockLevelStreamingVolumeEvent")))
            {
                const uint32_t Id = Empreinte(Ch);
                Noter("coop: story: client intent gated Seq '%s' -> host\n", Ch.c_str());
                AjouterEvenementSortant(EvtIntentAction, 3 /*Seq*/, 0, 0, Id, Ch, 0.4);
                if (const uintptr_t PR = Champ(Fonction, "ReturnValue"))
                {
                    const unsigned M = A<unsigned>(PR + OfsInner);
                    A<unsigned>(reinterpret_cast<uintptr_t>(Parms) + A<int>(PR + OfsOffset)) &= ~M;
                }
                return;
            }
        }
        VraiPE(Objet, Edx, Fonction, Parms, Result);
        bool RetOk = false;
        if (const uintptr_t PR = Champ(Fonction, "ReturnValue"))
            RetOk = (A<unsigned>(reinterpret_cast<uintptr_t>(Parms) + A<int>(PR + OfsOffset)) & A<unsigned>(PR + OfsInner)) != 0;
        if (ModeCutscene != 0 && (ModeCutscene == 1 || FaitFoi()) && !bTest && RetOk && SessionPartenaire &&
            Heure() - ArriveeMondeHeure > 3.0 && ObjetToujoursLa(Objet) &&
            (EstA(Objet, "XSeqEvent_Used") || EstA(Objet, "SeqEvent_Used")))
        {
            if (ParJoueurLocal)
            {
                const std::string Ch = Chemin(Objet);
                if (!CheminIgnorePourHistoire(Ch) && Ch.find("Vending") == std::string::npos &&
                    Ch.find("Vendor") == std::string::npos && Ch.find("SlotMachine") == std::string::npos)
                {
                    const uint32_t Id = Empreinte(Ch);
                    const auto ItEcho = SeqBloqueEcho.find(Id);
                    if (ItEcho == SeqBloqueEcho.end() || Heure() - ItEcho->second >= 8.0)
                    {
                        Noter("coop: story: captured interactive cutscene/use '%s'\n", Ch.c_str());
                        AjouterEvenementSortant(EvtTriggerSeq, 0, 0, 0, Id, Ch, 6.0);
                    }
                }
            }
        }
        return;
    }

    if (Fonction == FnClientAcquireLoot && Parms)
    {
        uint64_t ItemId = 0;
        int32_t Amount = 0;
        uintptr_t ItemCls = 0;
        if (const uintptr_t PDef = Champ(Fonction, "ItemDefinitionToBeLooted"))
        {
            const uintptr_t StDef = A<uintptr_t>(PDef + OfsInner);
            const uintptr_t Base = reinterpret_cast<uintptr_t>(Parms) + A<int>(PDef + OfsOffset);
            if (StDef)
            {
                if (const uintptr_t PID = Champ(StDef, "ItemLookupID"))
                    ItemId = A<uint64_t>(Base + A<int>(PID + OfsOffset));
                if (const uintptr_t PAmt = Champ(StDef, "ItemAmount"))
                    Amount = A<int32_t>(Base + A<int>(PAmt + OfsOffset));
                if (const uintptr_t PCls = Champ(StDef, "Cached_ItemClass"))
                    ItemCls = A<uintptr_t>(Base + A<int>(PCls + OfsOffset));
            }
        }
        VraiPE(Objet, Edx, Fonction, Parms, Result);
        const bool DansVending = DernierPC && LireObjet(DernierPC, "CurrentVendingMachine") != 0;
        if (PartageObjetsSaufSante && !DansVending && SessionPartenaire && Heure() - ArriveeMondeHeure > 4.0 &&
            (ItemId != 0 || ItemCls != 0))
        {
            const std::string ChCls = ItemCls ? Chemin(ItemCls) : "";
            if (!EstObjetSante(ItemCls, ChCls))
            {
                Noter("coop: loot: sharing item '%s' (id=%llu, amt=%d)\n", ChCls.c_str(), ItemId, Amount);
                AjouterEvenementSortant(EvtLootGrant, 1 /*ClientAcquireLoot*/, 0, Amount,
                                        ChCls.empty() ? static_cast<uint32_t>(ItemId) : Empreinte(ChCls), ChCls, 0.05,
                                        ItemId);
            }
            else
                Noter("coop: loot: skipped health item '%s' (non-shared)\n", ChCls.c_str());
        }
        return;
    }

    if (Fonction == FnServerAcceptLoot && Parms)
    {
        uintptr_t Container = 0;
        int32_t LootIdx = 0;
        if (const uintptr_t PC = Champ(Fonction, "Container"))
            Container = A<uintptr_t>(reinterpret_cast<uintptr_t>(Parms) + A<int>(PC + OfsOffset));
        if (const uintptr_t PL = Champ(Fonction, "LootIndex"))
            LootIdx = A<int32_t>(reinterpret_cast<uintptr_t>(Parms) + A<int>(PL + OfsOffset));
        VraiPE(Objet, Edx, Fonction, Parms, Result);
        if (Container && ObjetToujoursLa(Container))
        {
            const std::string Ch = Chemin(Container);
            if (!EstObjetSante(Container, Ch))
            {
                uint8_t Extra = 0;
                const uint8_t St = PackReactiveState(Container, Extra);
                Noter("coop: story: captured AcceptLoot '%s' (idx=%d, state=0x%02x)\n", Ch.c_str(), LootIdx, St);
                AjouterEvenementSortant(EvtUseReactive, 1, static_cast<uint16_t>(St | (Extra << 8)), LootIdx, Empreinte(Ch), "", 0.1);
            }
        }
        return;
    }

    if (Fonction == FnServerStartUsing && Parms)
    {
        uintptr_t Usable = 0;
        if (const uintptr_t PU = Champ(Fonction, "UsableObject"))
            Usable = A<uintptr_t>(reinterpret_cast<uintptr_t>(Parms) + A<int>(PU + OfsOffset));
        if (Usable && ObjetToujoursLa(Usable))
        {
            const std::string Ch = Chemin(Usable);
            std::string NomBar;
            if (!CheminIgnorePourHistoire(Ch) && EstDeclencheurTransition(Usable, Ch, NomBar) &&
                !VerifierOuRetenirBarriere(Empreinte(Ch), EstA(Usable, "XDoor") ? 1 : 2, Usable, 0, NomBar))
                return;
            const bool EstConteneurOuVending =
                EstA(Usable, "XVendingMachine") || EstA(Usable, "XLootContainerStaticMeshActor") ||
                EstA(Usable, "XLootContainerKActor") || EstA(Usable, "XLootContainerKAsset") ||
                EstA(Usable, "XDeadBody") || Ch.find("Vending") != std::string::npos ||
                Ch.find("Vendor") != std::string::npos || EstObjetSante(Usable, Ch);
            if (MondeAutoriteHote && !FaitFoi() && !EstConteneurOuVending && !CheminIgnorePourHistoire(Ch) &&
                SessionPartenaire && EnLigneActif(Heure()) && Heure() - ArriveeMondeHeure > 3.0 &&
                (EstA(Usable, "XDoor") || EstA(Usable, "XReactiveInterpActor") || EstA(Usable, "XReactiveStaticMeshActor") ||
                 EstA(Usable, "XDLCCPickableLockActor")))
            {
                Noter("coop: story: client intent gated Use '%s' -> host\n", Ch.c_str());
                AjouterEvenementSortant(EvtIntentAction, EstA(Usable, "XDoor") ? 2 : 1, 0, 0, Empreinte(Ch), Ch, 0.25);
                return;
            }
        }
        const int SelsAvant = (DernierPC && SelsVerifies == 1) ? A<int>(DernierPC + OfsSelsControleur) : -1;
        VraiPE(Objet, Edx, Fonction, Parms, Result);
        const int SelsApres = (DernierPC && SelsVerifies == 1) ? A<int>(DernierPC + OfsSelsControleur) : -1;
        if (PartageObjetsSaufSante && SelsAvant >= 0 && SelsApres > SelsAvant && SessionPartenaire &&
            Heure() - ArriveeMondeHeure > 4.0 && !(DernierPC && LireObjet(DernierPC, "CurrentVendingMachine")))
        {
            const int DeltaSels = SelsApres - SelsAvant;
            Noter("coop: loot: sharing ground salts +%d\n", DeltaSels);
            AjouterEvenementSortant(EvtLootGrant, 2 /*Salts*/, 0, DeltaSels, 0, "", 0.05);
        }
        if (Usable && ObjetToujoursLa(Usable))
        {
            const std::string Ch = Chemin(Usable);
            if (!CheminIgnorePourHistoire(Ch) && (!PartageObjetsSaufSante || !EstObjetSante(Usable, Ch)))
            {
                uint8_t Extra = 0;
                const uint8_t St = PackReactiveState(Usable, Extra);
                AjouterEvenementSortant(EvtUseReactive, 2, static_cast<uint16_t>(St | (Extra << 8)), 0, Empreinte(Ch), "", 0.25);
            }
        }
        return;
    }

    if (Fonction == FnReactiveUseDone || Fonction == FnReactiveTrigger)
    {
        const int SelsAvant = (DernierPC && SelsVerifies == 1) ? A<int>(DernierPC + OfsSelsControleur) : -1;
        VraiPE(Objet, Edx, Fonction, Parms, Result);
        const int SelsApres = (DernierPC && SelsVerifies == 1) ? A<int>(DernierPC + OfsSelsControleur) : -1;
        if (PartageObjetsSaufSante && SelsAvant >= 0 && SelsApres > SelsAvant && SessionPartenaire &&
            Heure() - ArriveeMondeHeure > 4.0 && !(DernierPC && LireObjet(DernierPC, "CurrentVendingMachine")))
        {
            const int DeltaSels = SelsApres - SelsAvant;
            Noter("coop: loot: sharing reactive salts +%d\n", DeltaSels);
            AjouterEvenementSortant(EvtLootGrant, 2 /*Salts*/, 0, DeltaSels, 0, "", 0.05);
        }
        if (ObjetToujoursLa(Objet))
        {
            const std::string Ch = Chemin(Objet);
            if (!CheminIgnorePourHistoire(Ch) && (!PartageObjetsSaufSante || !EstObjetSante(Objet, Ch)))
            {
                uint8_t Extra = 0;
                const uint8_t St = PackReactiveState(Objet, Extra);
                AjouterEvenementSortant(EvtUseReactive, 3, static_cast<uint16_t>(St | (Extra << 8)), 0, Empreinte(Ch), "", 0.25);
            }
        }
        return;
    }

    if (Fonction == FnDoorControl)
    {
        uintptr_t Act = 0;
        if (Parms)
            if (const uintptr_t PA = Champ(Fonction, "Action"))
                Act = A<uintptr_t>(reinterpret_cast<uintptr_t>(Parms) + A<int>(PA + OfsOffset));
        if (ObjetToujoursLa(Objet))
        {
            const std::string Ch = Chemin(Objet);
            std::string NomBar;
            if (EstPorteTransition(Objet, Ch, NomBar) &&
                !VerifierOuRetenirBarriere(Empreinte(Ch), 4 /*DoorCtrl*/, Objet, Act, NomBar))
                return;
        }
        VraiPE(Objet, Edx, Fonction, Parms, Result);
        if (ObjetToujoursLa(Objet))
        {
            const uint8_t St = PackDoorState(Objet);
            const std::string Ch = Chemin(Objet);
            Noter("coop: story: captured XDoor '%s' (state=0x%02x)\n", Ch.c_str(), St);
            AjouterEvenementSortant(EvtControlDoor, St, 0, 0, Empreinte(Ch), "", 0.1);
        }
        return;
    }

    if (Fonction == FnClientAdjustCurrency && Parms)
    {
        uint8_t CurType = 0;
        int32_t Cost = 0;
        if (const uintptr_t PT = Champ(Fonction, "CurrencyType"))
            CurType = A<uint8_t>(reinterpret_cast<uintptr_t>(Parms) + A<int>(PT + OfsOffset));
        if (const uintptr_t PCost = Champ(Fonction, "Cost"))
            Cost = A<int32_t>(reinterpret_cast<uintptr_t>(Parms) + A<int>(PCost + OfsOffset));
        VraiPE(Objet, Edx, Fonction, Parms, Result);
        // Share only positive pickups (coins / lockpicks), never shop purchases (Cost <= 0) or load-in restore
        if (Cost > 0 && Cost < 2000 && Heure() - ArriveeMondeHeure > 4.0)
        {
            Noter("coop: story: sharing currency type=%u amount=+%d\n", CurType, Cost);
            AjouterEvenementSortant(EvtLootCurrency, CurType, 0, Cost, 0, "", 0.0);
        }
        return;
    }

    if (Fonction == FnServerUpdateLevelVis)
    {
        VraiPE(Objet, Edx, Fonction, Parms, Result);
        const double Cible = Heure() - 4.2;
        if (DernierInventaire > Cible)
            DernierInventaire = Cible;
        return;
    }

    VraiPE(Objet, Edx, Fonction, Parms, Result);
}

void PoserAccroche()
{
    if (AccrochePosee)
        return;
    AccrochePosee = true;
    static const unsigned char ProloguePE[] = {0x55, 0x8B, 0xEC, 0x6A, 0xFF};  // push ebp; mov ebp, esp; push -1
    VraiPE = reinterpret_cast<FnPE>(Detourner(AdrProcessEvent, ProloguePE, 5, reinterpret_cast<void*>(&DetourProcessEvent)));
    if (VraiPE)
        Noter("coop: story: ProcessEvent hooked (%p)\n", reinterpret_cast<void*>(VraiPE));
    else
        Noter("coop: story: unexpected ProcessEvent prologue, state-only fallback\n");
}

// --- Application côté receveur (dans EnApplicationHistoire = true) --------------------------------------------------
struct GardeApplication
{
    bool Ancien;
    GardeApplication() : Ancien(EnApplicationHistoire) { EnApplicationHistoire = true; }
    ~GardeApplication() { EnApplicationHistoire = Ancien; }
};

void InventorierMonde(uintptr_t WI, double Maintenant);

void RafraichirSiAbsent(double Maintenant)
{
    static double DernierForce = -10.0;
    if (Maintenant - DernierForce < 0.5)
        return;
    DernierForce = Maintenant;
    DernierInventaire = -100;
    InventorierMonde(WorldInfo(), Maintenant);
}

uintptr_t TrouverDoorParId(uint32_t Id)
{
    for (const auto& D : ListeDoors)
        if (D.Id == Id && HistoireObjetValide(D.Obj, D.Idx))
            return D.Obj;
    RafraichirSiAbsent(Heure());
    for (const auto& D : ListeDoors)
        if (D.Id == Id && HistoireObjetValide(D.Obj, D.Idx))
            return D.Obj;
    return 0;
}

uintptr_t TrouverReactiveParId(uint32_t Id)
{
    for (const auto& R : ListeReactives)
        if (R.Id == Id && HistoireObjetValide(R.Obj, R.Idx))
            return R.Obj;
    RafraichirSiAbsent(Heure());
    for (const auto& R : ListeReactives)
        if (R.Id == Id && HistoireObjetValide(R.Obj, R.Idx))
            return R.Obj;
    return 0;
}

uintptr_t TrouverMatineeParId(uint32_t Id)
{
    for (const auto& M : ListeMatinees)
        if (M.Id == Id && HistoireObjetValide(M.Obj, M.Idx))
            return M.Obj;
    return 0;
}

uintptr_t TrouverSeqEvtParId(uint32_t Id)
{
    for (const auto& S : ListeSeqEvts)
        if (S.Id == Id && HistoireObjetValide(S.Obj, S.Idx))
            return S.Obj;
    RafraichirSiAbsent(Heure());
    for (const auto& S : ListeSeqEvts)
        if (S.Id == Id && HistoireObjetValide(S.Obj, S.Idx))
            return S.Obj;
    return 0;
}

void AppliquerDoor(uintptr_t D, uint8_t Packed)
{
    if (!HistoireObjetPtrValide(D))
        return;
    const uint8_t DS = Packed & 0x0F;
    const uint8_t Dir = (Packed >> 4) & 0x03;
    const bool Lock = (Packed & 0x40) != 0;
    const bool Scr = (Packed & 0x80) != 0;

    if (PackDoorState(D) == Packed)
        return;

    GardeApplication Garde;
    EcrireByteSafe(D, "DoorState", DS);
    EcrireByteSafe(D, "OpenedFromDirection", Dir);
    EcrireBoolSafe(D, "bDoorLocked", Lock);
    EcrireBoolSafe(D, "bDoorScriptManaged", Scr);

    if (const uintptr_t P = Champ(Classe(D), "ServerState"))
    {
        const uintptr_t St = A<uintptr_t>(P + OfsInner);
        const uintptr_t Base = D + A<int>(P + OfsOffset);
        if (St)
        {
            if (const uintptr_t PD = Champ(St, "DoorState"))
                A<uint8_t>(Base + A<int>(PD + OfsOffset)) = DS;
            if (const uintptr_t PO = Champ(St, "OpenedFromDirection"))
                A<uint8_t>(Base + A<int>(PO + OfsOffset)) = Dir;
            if (const uintptr_t PW = Champ(St, "bWaitingForStreamingLevels"))
            {
                const unsigned M = A<unsigned>(PW + OfsInner);
                A<unsigned>(Base + A<int>(PW + OfsOffset)) &= ~M;
            }
        }
    }
    Appeler(D, "XReplicatedEvent", {"ServerState"});
    Appeler(D, "ReplicatedEvent", {"ServerState"});
    ++CompteurEtatsAppliques;
}

void AppliquerReactive(uintptr_t R, uint8_t Packed, uint8_t Extra)
{
    if (!HistoireObjetPtrValide(R) || LireBoolSafe(R, "bDeleteMe") || LireBoolSafe(R, "bPendingDelete"))
        return;
    uint8_t CurExtra = 0;
    const uint8_t Cur = PackReactiveState(R, CurExtra);
    if (Cur == Packed && CurExtra == Extra)
        return;

    GardeApplication Garde;
    const uint8_t Loot = Packed & 0x07;
    const bool Dis = (Packed & 0x08) != 0;
    const bool Shut = (Packed & 0x10) != 0;
    const bool Pick = (Packed & 0x20) != 0;
    const bool Multi = (Packed & 0x40) != 0;
    const bool Hid = (Packed & 0x80) != 0;

    const uint8_t OldLoot = LireByteSafe(R, "CurrentLootableState", 0);
    const bool OldPick = LireBoolSafe(R, "HasBeenLockpicked");
    const bool OldHid = LireBoolSafe(R, "bHidden");
    const bool OldShut = LireBoolSafe(R, "bIsShutDown");

    if (OldLoot != Loot)
    {
        EcrireByteSafe(R, "CurrentLootableState", Loot);
        Appeler(R, "XReplicatedEvent", {"CurrentLootableState"});
    }
    EcrireBoolSafe(R, "bUseDisabled", Dis);
    EcrireBoolSafe(R, "bIsMultiUseCompleted", Multi);
    if (OldPick != Pick)
        EcrireBoolSafe(R, "HasBeenLockpicked", Pick);
    if (CurExtra != Extra)
    {
        EcrireByteSafe(R, "ReplicatedSubstantiationState", Extra);
        Appeler(R, "XReplicatedEvent", {"ReplicatedSubstantiationState"});
    }
    if (OldHid != Hid)
        EcrireBoolSafe(R, "bHidden", Hid);
    if (!OldShut && Shut)
        Appeler(R, "ShutDown", {});
    ++CompteurEtatsAppliques;
}

bool EstDansCutscene(uintptr_t PC, uintptr_t Pion)
{
    if (!PC)
        return false;
    if (LireBoolSafe(PC, "bCinematicMode") || LireIntSafe(PC, "bIgnoreMoveInput", 0) > 0)
        return true;
    if (Pion)
    {
        const uintptr_t VT = LireObjet(PC, "ViewTarget");
        if (VT && VT != Pion)
            return true;
    }
    return false;
}

void UnstickCutscene(uintptr_t PC, uintptr_t Pion)
{
    if (!PC)
        return;
    GardeApplication Garde;
    EcrireBoolSafe(PC, "bCinematicMode", false);
    if (const uintptr_t D = Decalage(PC, "bIgnoreMoveInput"))
        A<int32_t>(PC + D) = 0;
    if (const uintptr_t D = Decalage(PC, "bIgnoreLookInput"))
        A<int32_t>(PC + D) = 0;
    Appeler(PC, "ResetPlayerMovementInput", {});
    Appeler(PC, "ResetCameraMode", {});
    if (Pion)
    {
        if (const uintptr_t D = Decalage(PC, "ViewTarget"))
            A<uintptr_t>(PC + D) = Pion;
    }
    Noter("coop: story: reset cutscene/camera locks cleanly\n");
}

void AppliquerMatinee(uint32_t /*Id*/, uintptr_t /*M*/, uint8_t /*Packed*/, float /*HostPos*/)
{
    // Disabled intentionally: poking SeqAct_Interp.Position / ForceActivateInput skips UE3 event keyframes
    // that restore player controls & camera after cutscenes (Lighthouse phone / rocket capsule).
}

void DeclencherSequence(uintptr_t S, uintptr_t Pion)
{
    if (!HistoireObjetPtrValide(S) || !Pion)
        return;
    GardeApplication Garde;
    const uintptr_t Orig = LireObjet(S, "Originator");
    const uintptr_t CibleOrig = Orig ? Orig : Pion;
    AppelerAvec(S, "CheckActivate", [&](Parametres& P) {
        P.Mettre("InOriginator", &CibleOrig, sizeof(CibleOrig));
        P.Mettre("InInstigator", &Pion, sizeof(Pion));
        P.Booleen("bTest", false);
        P.Booleen("bPushTop", false);
    });
    ++CompteurEtatsAppliques;
}

void AppliquerEvenement(const EntreeEvenement& E, uintptr_t PC, uintptr_t Pion)
{
    GardeApplication Garde;
    switch (E.Genre)
    {
    case EvtRemote:
        if (PC && E.Texte[0])
        {
            const std::string Ev(E.Texte);
            AppelerAvec(PC, "ServerCauseRemoteEvent", [&](Parametres& P) {
                int32_t FN[2] = {0, 0};
                CreerFName(Ev, FN);
                P.Mettre("EventName", FN, sizeof(FN));
                P.Booleen("OnlyIfShownAsConsoleEvent", false);
            });
            Noter("coop: story: applied RemoteEvent('%s') (seq %u)\n", Ev.c_str(), E.Seq);
            ++CompteurEventsAppliques;
        }
        break;
    case EvtConsole:
        if (PC && E.Texte[0])
        {
            const std::string Ev(E.Texte);
            AppelerAvec(PC, "ServerCauseConsoleEvent", [&](Parametres& P) {
                int32_t FN[2] = {0, 0};
                CreerFName(Ev, FN);
                P.Mettre("EventName", FN, sizeof(FN));
            });
            Noter("coop: story: applied ConsoleEvent('%s') (seq %u)\n", Ev.c_str(), E.Seq);
            ++CompteurEventsAppliques;
        }
        break;
    case EvtTriggerSeq:
        if (ModeCutscene != 0 && (ModeCutscene == 1 || !FaitFoi()))
        {
            if (EstDansCutscene(PC, Pion))
            {
                Noter("coop: story: skipped partner trigger '%s' (already in cutscene, seq %u)\n",
                      E.Texte[0] ? E.Texte : "seq", E.Seq);
            }
            else if (const uintptr_t S = TrouverSeqEvtParId(E.IdCible))
            {
                SeqBloqueEcho[E.IdCible] = Heure();
                DeclencherSequence(S, Pion);
                Noter("coop: story: followed partner trigger '%s' (seq %u)\n", Chemin(S).c_str(), E.Seq);
                ++CompteurEventsAppliques;
            }
        }
        break;
    case EvtControlDoor:
        if (const uintptr_t D = TrouverDoorParId(E.IdCible))
        {
            AppliquerDoor(D, E.ParamU8);
            Noter("coop: story: applied XDoor '%s' (state 0x%02x, seq %u)\n", Chemin(D).c_str(), E.ParamU8, E.Seq);
            ++CompteurEventsAppliques;
        }
        break;
    case EvtUseReactive:
        if (const uintptr_t R = TrouverReactiveParId(E.IdCible))
        {
            if (FaitFoi() && E.ParamU8 == 1 && PC && LireByteSafe(R, "CurrentLootableState", 0) != 4)
            {
                AppelerAvec(PC, "ServerAcceptLootFromContainer", [&](Parametres& P) {
                    P.Mettre("Container", &R, sizeof(R));
                    P.Mettre("LootIndex", &E.ParamI32, sizeof(E.ParamI32));
                });
            }
            else if (FaitFoi() && E.ParamU8 == 2 && PC)
            {
                AppelerAvec(PC, "ServerStartUsingButtonUseTarget", [&](Parametres& P) {
                    P.Mettre("UsableObject", &R, sizeof(R));
                });
            }
            AppliquerReactive(R, static_cast<uint8_t>(E.ParamU16 & 0xFF), static_cast<uint8_t>((E.ParamU16 >> 8) & 0xFF));
            ++CompteurEventsAppliques;
        }
        break;
    case EvtLootCurrency:
        if (PC && E.ParamI32 > 0 && E.ParamI32 < 2000)
        {
            AppelerAvec(PC, "ClientAdjustCurrency", [&](Parametres& P) {
                const uint8_t CT = E.ParamU8;
                P.Mettre("CurrencyType", &CT, 1);
                P.Mettre("Cost", &E.ParamI32, sizeof(E.ParamI32));
            });
            Noter("coop: story: received currency type=%u +%d (seq %u)\n", E.ParamU8, E.ParamI32, E.Seq);
            ++CompteurEventsAppliques;
        }
        break;
    case EvtPause:
        BasculerPausePartagee(E.ParamU8 != 0, E.Texte[0] ? E.Texte : "Partner", false);
        ++CompteurEventsAppliques;
        break;
    case EvtBarrier:
    {
        if (E.ParamU8 == 1)  // partner is waiting at barrier
        {
            // Nouvelle barrière du partenaire : l'état local d'une ancienne ne vaut plus. Sans cela, « prêt » reste
            // vrai, la barrière est relâchée tout de suite et l'action de l'ancienne porte est rejouée.
            if (!Barriere.Active || Barriere.Id != E.IdCible)
            {
                Barriere.MoiInit = false;
                Barriere.MoiPret = false;
                Barriere.Obj = 0;
                Barriere.ObjIdx = -1;
                Barriere.ActionArg = 0;
                Barriere.ActionIdx = -1;
            }
            Barriere.Active = true;
            Barriere.Id = E.IdCible;
            Barriere.Genre = static_cast<uint8_t>(E.ParamU16 & 0xFF);
            Barriere.Sec = E.ParamI32;
            Barriere.PartenairePret = true;
            Barriere.Debut = Heure();
            std::string Raw(E.Texte);
            const size_t At = Raw.find('@');
            Barriere.Label = (At == std::string::npos) ? Raw : Raw.substr(0, At);
            if (At != std::string::npos)
                sscanf_s(Raw.c_str() + At + 1, "%f,%f,%f", &Barriere.Pos[0], &Barriere.Pos[1], &Barriere.Pos[2]);
            BarriereHudActive = true;
            BarrierePartenairePret = true;
            BarriereMoiPret = Barriere.MoiPret;
            memcpy(BarriereHudPos, Barriere.Pos, sizeof(Barriere.Pos));
            BarriereHudSec = Barriere.Sec;
            strncpy_s(BarriereHudLabel, Barriere.Label.c_str(), sizeof(BarriereHudLabel) - 1);
            Noter("coop: barrier: partner waiting at '%s'\n", Barriere.Label.c_str());
        }
        else if (E.ParamU8 == 2 && Barriere.Active && Barriere.Id == E.IdCible)
        {
            Barriere.PartenairePret = true;
            BarrierePartenairePret = true;
            Noter("coop: barrier: partner arrived at '%s'\n", Barriere.Label.c_str());
        }
        else if (E.ParamU8 == 3)
        {
            Barriere.AutoriseeId = E.IdCible;
            Barriere.AutoriseeJusqua = Heure() + 8.0;
            Barriere.Active = false;
            BarriereHudActive = false;
            Noter("coop: barrier: released for id 0x%08x\n", E.IdCible);
        }
        ++CompteurEventsAppliques;
        break;
    }
    case EvtLootGrant:
    {
        if (!PartageObjetsSaufSante)
            break;
        if (E.ParamU8 == 1 && PC && FnClientAcquireLoot)
        {
            const uintptr_t ItemCls = E.Texte[0] ? ResoudreVite(E.Texte) : 0;
            const uintptr_t PDef = Champ(FnClientAcquireLoot, "ItemDefinitionToBeLooted");
            const uintptr_t StDef = PDef ? A<uintptr_t>(PDef + OfsInner) : 0;
            if (StDef && (E.ExtraU64 != 0 || ItemCls != 0))
            {
                std::vector<unsigned char> Buf(A<unsigned short>(FnClientAcquireLoot + OfsParmsSize) + 16, 0);
                const uintptr_t Base = reinterpret_cast<uintptr_t>(Buf.data()) + A<int>(PDef + OfsOffset);
                if (const uintptr_t PID = Champ(StDef, "ItemLookupID"))
                    A<uint64_t>(Base + A<int>(PID + OfsOffset)) = E.ExtraU64;
                if (const uintptr_t PAmt = Champ(StDef, "ItemAmount"))
                    A<int32_t>(Base + A<int>(PAmt + OfsOffset)) = E.ParamI32;
                if (const uintptr_t PCls = Champ(StDef, "Cached_ItemClass"))
                    A<uintptr_t>(Base + A<int>(PCls + OfsOffset)) = ItemCls;
                if (const uintptr_t POnly = Champ(StDef, "OnlyValidForPlayer"))
                    A<uintptr_t>(Base + A<int>(POnly + OfsOffset)) = PC;
                ProcessEventProtege(PC, FnClientAcquireLoot, Buf.data());
                Noter("coop: loot: granted shared item '%s' x%d\n", E.Texte, E.ParamI32);
                ++CompteurEventsAppliques;
            }
        }
        else if (E.ParamU8 == 2 && PC && Pion && SelsVerifies == 1 && E.ParamI32 > 0)
        {
            const int Max = LireMaxSels(Pion);
            int& Sels = A<int>(PC + OfsSelsControleur);
            Sels = (std::min)(Max, Sels + E.ParamI32);
            Noter("coop: loot: granted shared salts +%d (now %d)\n", E.ParamI32, Sels);
            ++CompteurEventsAppliques;
        }
        break;
    }
    case EvtVote:
    {
        if (E.ParamU8 == 1)  // Start vote from partner
        {
            if (!Vote.Active || Vote.Id != E.IdCible)
            {
                Vote.Active = true;
                Vote.Id = E.IdCible;
                Vote.Debut = Heure();
                Vote.MoiVote = 0;
                Vote.PartenaireVote = 0;
                std::string Raw(E.Texte);
                const size_t P1 = Raw.find('|');
                const size_t P2 = (P1 == std::string::npos) ? std::string::npos : Raw.find('|', P1 + 1);
                Vote.Opt1 = (P1 == std::string::npos || P1 == 0) ? "Choice 1" : Raw.substr(0, P1);
                Vote.Opt2 = (P1 == std::string::npos) ? "Choice 2"
                          : (P2 == std::string::npos) ? Raw.substr(P1 + 1)
                                                      : Raw.substr(P1 + 1, P2 - P1 - 1);
                if (Vote.Opt2.empty())
                    Vote.Opt2 = "Choice 2";
                Vote.Prompt = (P2 != std::string::npos) ? Raw.substr(P2 + 1) : "";
                Noter("coop: vote: started (%s vs %s)\n", Vote.Opt1.c_str(), Vote.Opt2.c_str());
            }
        }
        else if (E.ParamU8 == 2 && Vote.Active && Vote.Id == E.IdCible)
        {
            Vote.PartenaireVote = static_cast<uint8_t>(E.ParamU16 & 0xFF);
            Noter("coop: vote: partner voted %u\n", Vote.PartenaireVote);
        }
        else if (E.ParamU8 == 3)
        {
            const uint8_t Winner = static_cast<uint8_t>(E.ParamU16 & 0xFF);
            Vote.CommitId = E.IdCible;
            Vote.CommitJusqua = Heure() + 8.0;
            Vote.Active = false;
            VoteHudActive = false;
            if (PC)
            {
                GardeApplication Garde;
                Appeler(PC, Winner == 2 ? "XActivateScriptedUsePromptChoice2" : "XActivateScriptedUsePromptChoice1", {});
            }
            Noter("coop: vote: committed winner=%u (prompt 0x%08x)\n", Winner, E.IdCible);
        }
        ++CompteurEventsAppliques;
        break;
    }
    case EvtIntentAction:
    {
        if (!FaitFoi())
            break;
        if (E.ParamU8 == 1 || E.ParamU8 == 2)
        {
            const uintptr_t Target = (E.ParamU8 == 2) ? TrouverDoorParId(E.IdCible) : TrouverReactiveParId(E.IdCible);
            if (Target && PC)
            {
                Noter("coop: story: host executing client intent Use '%s'\n", E.Texte[0] ? E.Texte : Chemin(Target).c_str());
                AppelerAvec(PC, "ServerStartUsingButtonUseTarget", [&](Parametres& P) {
                    P.Mettre("UsableObject", &Target, sizeof(Target));
                });
                ++CompteurEventsAppliques;
            }
        }
        else if (E.ParamU8 == 3)
        {
            if (const uintptr_t S = TrouverSeqEvtParId(E.IdCible); S && Pion)
            {
                Noter("coop: story: host executing client intent Seq '%s'\n", E.Texte[0] ? E.Texte : Chemin(S).c_str());
                const uintptr_t Orig = LireObjet(S, "Originator");
                const uintptr_t CibleOrig = Orig ? Orig : Pion;
                AppelerAvec(S, "CheckActivate", [&](Parametres& P) {
                    P.Mettre("InOriginator", &CibleOrig, sizeof(CibleOrig));
                    P.Mettre("InInstigator", &Pion, sizeof(Pion));
                    P.Booleen("bTest", false);
                    P.Booleen("bPushTop", false);
                });
                ++CompteurEventsAppliques;
            }
        }
        break;
    }
    case EvtGameplaySection:
    {
        if (!FaitFoi() && E.Texte[0])
        {
            strncpy_s(HostSectionHud, E.Texte, sizeof(HostSectionHud) - 1);
            if (const uintptr_t WI = WorldInfo())
            {
                if (const uintptr_t DGS = Decalage(WI, "CurrentGameplaySection"))
                {
                    int32_t FN[2] = {0, 0};
                    CreerFName(E.Texte, FN);
                    if (FN[0] != 0)
                        memcpy(reinterpret_cast<void*>(WI + DGS), FN, sizeof(FN));
                }
            }
            DernierGameplaySection = E.Texte;
            DernierInventaire = -100;  // re-scan newly relevant section actors immediately
            Noter("coop: story: converged GameplaySection -> '%s'\n", E.Texte);
            ++CompteurEventsAppliques;
        }
        break;
    }
    case EvtMatineeStart:
    {
        if (!FaitFoi() && ModeCutscene != 0)
        {
            if (const uintptr_t M = TrouverMatineeParId(E.IdCible))
            {
                if (!LireBoolSafe(M, "bIsPlaying"))
                {
                    GardeApplication Garde;
                    Appeler(M, "ForceActivateInput", {"0"});
                    Noter("coop: story: started Matinee '%s' from Host\n", Chemin(M).c_str());
                    ++CompteurEventsAppliques;
                }
            }
        }
        break;
    }
    default:
        break;
    }
}

// --- Inventaire & Suivi du monde ----------------------------------------------------------------------------------
void InventorierMonde(uintptr_t WI, double Maintenant)
{
    if (Maintenant - DernierInventaire < 5.0)
        return;
    DernierInventaire = Maintenant;

    // 1) Streaming levels depuis WorldInfo
    std::unordered_map<uint32_t, ObjStreaming> AncienStream;
    for (auto& S : ListeStreaming)
        AncienStream[S.Id] = S;
    ListeStreaming.clear();
    if (WI)
    {
        const uintptr_t FnLen = Champ(Classe(WI), "XGetStreamingLevelsLength");
        const uintptr_t FnAt = Champ(Classe(WI), "XGetStreamingLevelAt");
        if (FnLen && FnAt)
        {
            Parametres PL{FnLen, std::vector<unsigned char>(A<unsigned short>(FnLen + OfsParmsSize) + 16, 0)};
            const uintptr_t PRet = Champ(FnLen, "ReturnValue");
            if (PRet && ProcessEventProtege(WI, FnLen, PL.Octets.data()))
            {
                const int N = *reinterpret_cast<const int32_t*>(PL.Octets.data() + A<int>(PRet + OfsOffset));
                for (int I = 0; I < N && I < 512; ++I)
                {
                    Parametres PA{FnAt, std::vector<unsigned char>(A<unsigned short>(FnAt + OfsParmsSize) + 16, 0)};
                    PA.Mettre("Index", &I, sizeof(I));
                    if (ProcessEventProtege(WI, FnAt, PA.Octets.data()))
                    {
                        const uintptr_t LS = PA.Objet("ReturnValue");
                        if (LS && ObjetToujoursLa(LS) && !EstA(LS, "LevelStreamingAlwaysLoaded") &&
                            !EstA(LS, "LevelStreamingPersistent"))
                        {
                            const std::string Pkg = LireFNameSafe(LS, "PackageName");
                            if (!Pkg.empty() && Pkg != "None")
                            {
                                const uint32_t Id = Empreinte(Pkg);
                                const int32_t ObjIdx = A<int32_t>(LS + 4);
                                const bool Sbl = LireBoolSafe(LS, "bShouldBeLoaded");
                                const bool Sbv = LireBoolSafe(LS, "bShouldBeVisible");
                                const uint8_t Et = (Sbl ? 1 : 0) | (Sbv ? 2 : 0);
                                ObjStreaming E{LS, ObjIdx, Id, Pkg, true, Sbl, Sbv, Et, 0.0};
                                const auto Old = AncienStream.find(Id);
                                if (Old != AncienStream.end())
                                {
                                    E.InitLoad = Old->second.InitLoad;
                                    E.InitVis = Old->second.InitVis;
                                    E.ChangeHeure = (Old->second.DernierEtat != Et) ? Maintenant : Old->second.ChangeHeure;
                                }
                                ListeStreaming.push_back(std::move(E));
                            }
                        }
                    }
                }
            }
        }
    }

    // 2) Acteurs interactifs, portes, matinees et SeqEvent
    std::unordered_map<uint32_t, ObjDoor> OldDoors;
    for (auto& D : ListeDoors) OldDoors[D.Id] = D;
    std::unordered_map<uint32_t, ObjReactive> OldRx;
    for (auto& R : ListeReactives) OldRx[R.Id] = R;
    std::unordered_map<uint32_t, ObjMatinee> OldMat;
    for (auto& M : ListeMatinees) OldMat[M.Id] = M;
    std::unordered_map<uint32_t, ObjSeqEvt> OldSeq;
    for (auto& S : ListeSeqEvts) OldSeq[S.Id] = S;

    ListeDoors.clear();
    ListeReactives.clear();
    ListeMatinees.clear();
    ListeSeqEvts.clear();
    ListeAirlocks.clear();

    for (int K = 0, Total = NombreObjets(); K < Total; ++K)
    {
        const uintptr_t O = ObjetNumero(K);
        if (!O || !ClasseSaine(O) || (A<unsigned>(O + OfsDrapeaux) & (RF_ClassDefaultObject | RF_ArchetypeObject)))
            continue;
        const uintptr_t C = Classe(O);
        int Genre = -1;
        if (const auto It = CacheClassesObj.find(C); It != CacheClassesObj.end())
            Genre = It->second;
        else
        {
            if (EstA(O, "XDoor"))
                Genre = 1;
            else if ((EstA(O, "XLootContainerStaticMeshActor") || EstA(O, "XLootContainerKActor") ||
                      EstA(O, "XLootContainerKAsset") || EstA(O, "XDLCCPickableLockActor") ||
                      EstA(O, "XReactiveInterpActor") || EstA(O, "XReactiveStaticMeshActor") ||
                      EstA(O, "XDeadBody")) &&
                     !EstA(O, "XPawn") && !EstA(O, "XProtectionObjectiveActor"))
                Genre = 2;
            else if (EstA(O, "SeqAct_Interp"))
                Genre = 3;
            else if (EstA(O, "SeqEvent_Touch") || EstA(O, "XSeqEvent_Used") || EstA(O, "XSeqEvent_DoorFinishedOpening"))
                Genre = 4;
            else if (EstA(O, "XAirlockLevelStreamingVolume"))
                Genre = 5;
            else
                Genre = 0;
            CacheClassesObj[C] = Genre;
        }
        if (Genre <= 0)
            continue;
        if ((Genre == 1 || Genre == 2) && LireBoolSafe(O, "bDeleteMe"))
            continue;
        if (Genre == 5)
        {
            float P[3] = {};
            int32_t S = 0;
            if (LireCoordActor(O, P, S))
                ListeAirlocks.push_back(ObjAirlock{O, K, {P[0], P[1], P[2]}, S});
            continue;
        }
        const std::string Ch = Chemin(O);
        if (CheminIgnorePourHistoire(Ch))
            continue;
        const uint32_t Id = Empreinte(Ch);

        if (Genre == 1)
        {
            const uint8_t St = PackDoorState(O);
            ObjDoor D{O, K, Id, St, St, 0.0};
            if (const auto It = OldDoors.find(Id); It != OldDoors.end())
            {
                D.InitEtat = It->second.InitEtat;
                D.ChangeHeure = (It->second.DernierEtat != St) ? Maintenant : It->second.ChangeHeure;
            }
            ListeDoors.push_back(D);
        }
        else if (Genre == 2)
        {
            uint8_t Extra = 0;
            const uint8_t St = PackReactiveState(O, Extra);
            ObjReactive R{O, K, Id, St, Extra, St, Extra, 0.0, EstObjetSante(O, Ch)};
            if (const auto It = OldRx.find(Id); It != OldRx.end())
            {
                R.InitEtat = It->second.InitEtat;
                R.InitExtra = It->second.InitExtra;
                R.ChangeHeure = (It->second.DernierEtat != St || It->second.DernierExtra != Extra) ? Maintenant : It->second.ChangeHeure;
            }
            ListeReactives.push_back(R);
        }
        else if (Genre == 3)
        {
            const uint8_t St = PackMatineeState(O);
            const float Pos = LireFloat(O, "Position");
            ObjMatinee M{O, K, Id, St, St, Pos, 0.0};
            if (const auto It = OldMat.find(Id); It != OldMat.end())
            {
                M.InitEtat = It->second.InitEtat;
                M.ChangeHeure = (It->second.DernierEtat != St) ? Maintenant : It->second.ChangeHeure;
            }
            ListeMatinees.push_back(M);
        }
        else if (Genre == 4 && !LireBoolSafe(O, "bClientSideOnly"))
        {
            const uint16_t Cnt = static_cast<uint16_t>(LireIntSafe(O, "TriggerCount", 0));
            const uint8_t En = LireBoolSafe(O, "bEnabled", true) ? 1 : 0;
            ObjSeqEvt S{O, K, Id, Cnt, En, 0.0};
            if (const auto It = OldSeq.find(Id); It != OldSeq.end())
            {
                S.DernierCount = It->second.DernierCount;
                S.ChangeHeure = (It->second.DernierCount != Cnt || It->second.DernierEtat != En) ? Maintenant : It->second.ChangeHeure;
            }
            ListeSeqEvts.push_back(S);
        }
    }
}

void VerifierChangementsLocaux(uintptr_t WI, uintptr_t PC, uintptr_t Pion, double Maintenant)
{
    const bool Hote = FaitFoi();
    const int32_t SecJoueur = Pion ? LireIntSafe(Pion, "XFloatingSectionIndex", 0) : 0;
    const bool DansCutscene = EstDansCutscene(PC, Pion);

    // 1) Log local Elizabeth & GameplaySection
    if (WI)
    {
        const int Liz = LireObjet(WI, "ActiveElizabethPawn") ? 1 : 0;
        if (Liz != ElizabethLocaleVue)
        {
            ElizabethLocaleVue = Liz;
            Noter("coop: story: local Elizabeth %s\n", Liz ? "active" : "absent");
        }
        const std::string GS = LireFNameSafe(WI, "CurrentGameplaySection");
        if (!GS.empty() && GS != "None" && GS != DernierGameplaySection)
        {
            DernierGameplaySection = GS;
            Noter("coop: story: gameplay section '%s'\n", GS.c_str());
            if (Hote)
            {
                strncpy_s(HostSectionHud, GS.c_str(), sizeof(HostSectionHud) - 1);
                if (SessionPartenaire && Maintenant - ArriveeMondeHeure > 3.0)
                    AjouterEvenementSortant(EvtGameplaySection, 0, 0, 0, Empreinte(GS), GS, 0.5);
            }
        }
    }

    // 1b) Host Matinee triggers & client cutscene convergence unstick guard (#3)
    if (Hote)
    {
        for (auto& M : ListeMatinees)
        {
            if (!HistoireObjetValide(M.Obj, M.Idx))
                continue;
            const uint8_t Cur = PackMatineeState(M.Obj);
            const bool WasPlay = (M.DernierEtat & 1) != 0;
            const bool NowPlay = (Cur & 1) != 0;
            if (Cur != M.DernierEtat)
            {
                if (!WasPlay && NowPlay && SessionPartenaire && Maintenant - ArriveeMondeHeure > 3.0)
                    AjouterEvenementSortant(EvtMatineeStart, 0, 0, 0, M.Id, "", 1.0);
                M.DernierEtat = Cur;
                M.DernierePos = LireFloat(M.Obj, "Position");
                M.ChangeHeure = Maintenant;
            }
        }
    }
    else if (MondeAutoriteHote && ModeCutscene != 0 && DansCutscene && !HoteCutsceneVue && HeureFinCutsceneHote > 0.0 &&
             Maintenant - HeureFinCutsceneHote > 3.5 && !Vote.Active)
    {
        HeureFinCutsceneHote = -100.0;
        UnstickCutscene(PC, Pion);
        Noter("coop: story: auto-released stuck client cutscene after Host returned to gameplay\n");
    }

    // 2) Streaming levels: on client, apply host state (never unload current section or any level mid-cutscene!)
    for (auto& S : ListeStreaming)
    {
        if (!HistoireObjetValide(S.Obj, S.Idx))
            continue;
        const uint8_t Cur = (LireBoolSafe(S.Obj, "bShouldBeLoaded") ? 1 : 0) |
                            (LireBoolSafe(S.Obj, "bShouldBeVisible") ? 2 : 0);
        if (Cur != S.DernierEtat)
        {
            S.DernierEtat = Cur;
            S.ChangeHeure = Maintenant;
        }
        if (!Hote)
        {
            const auto It = EtatHoteRecu.find(S.Id);
            if (It != EtatHoteRecu.end() && It->second.Type == EtatStreaming)
            {
                const uint8_t HSt = It->second.Etat & 3;
                const auto Prev = DernierStreamEnvoyeClient.find(S.Id);
                if (Prev == DernierStreamEnvoyeClient.end() || Prev->second != HSt)
                {
                    const bool HLoad = (HSt & 1) != 0;
                    const bool HVis = (HSt & 2) != 0;
                    const int32_t SecSub = LireIntSafe(S.Obj, "XFloatingSectionIndex", 0);
                    const bool Protege = DansCutscene || (SecSub != 0 && SecSub == SecJoueur) ||
                                         S.Pkg.rfind("S_Light", 0) == 0;
                    const bool CL = LireBoolSafe(S.Obj, "bShouldBeLoaded");
                    const bool CV = LireBoolSafe(S.Obj, "bShouldBeVisible");
                    if (DansCutscene && (!HLoad || !HVis))
                        continue;  // defer unloading until cutscene finishes
                    DernierStreamEnvoyeClient[S.Id] = HSt;
                    bool Applique = false;
                    if ((HLoad && !CL) || (!HLoad && CL && !Protege))
                        Applique |= EcrireBoolSafe(S.Obj, "bShouldBeLoaded", HLoad);
                    if ((HVis && !CV) || (!HVis && CV && !Protege))
                        Applique |= EcrireBoolSafe(S.Obj, "bShouldBeVisible", HVis);
                    if (Applique && (HLoad != CL || HVis != CV))
                        ++CompteurEtatsAppliques;
                }
            }
        }
    }

    // 3) Doors (XDoor)
    for (auto& D : ListeDoors)
    {
        if (!HistoireObjetValide(D.Obj, D.Idx))
            continue;
        const uint8_t Cur = PackDoorState(D.Obj);
        if (Cur != D.DernierEtat)
        {
            D.DernierEtat = Cur;
            D.ChangeHeure = Maintenant;
            if (!Hote && !EnApplicationHistoire)
            {
                const auto It = EtatHoteRecu.find(D.Id);
                if (It == EtatHoteRecu.end() || It->second.Etat != Cur)
                    AjouterEvenementSortant(EvtControlDoor, Cur, 0, 0, D.Id, "", 0.15);
            }
        }
        if (!Hote)
        {
            const auto It = EtatHoteRecu.find(D.Id);
            if (It != EtatHoteRecu.end() && It->second.Type == EtatDoor && It->second.Etat != Cur)
                AppliquerDoor(D.Obj, It->second.Etat);
        }
    }

    // 4) Reactives / loot containers / lockpicks / tears (skip Health items when filtering #7)
    for (auto& R : ListeReactives)
    {
        if (!HistoireObjetValide(R.Obj, R.Idx) || (PartageObjetsSaufSante && R.EstSante))
            continue;
        uint8_t Extra = 0;
        const uint8_t Cur = PackReactiveState(R.Obj, Extra);
        if (Cur != R.DernierEtat || Extra != R.DernierExtra)
        {
            R.DernierEtat = Cur;
            R.DernierExtra = Extra;
            R.ChangeHeure = Maintenant;
            if (!Hote && !EnApplicationHistoire)
            {
                const auto It = EtatHoteRecu.find(R.Id);
                if (It == EtatHoteRecu.end() || It->second.Etat != Cur || It->second.Extra != Extra)
                    AjouterEvenementSortant(EvtUseReactive, (Cur & 0x07) == 4 ? 1 : 2,
                                            static_cast<uint16_t>(Cur | (Extra << 8)), 0, R.Id, "", 0.2);
            }
        }
        if (!Hote)
        {
            const auto It = EtatHoteRecu.find(R.Id);
            if (It != EtatHoteRecu.end() && It->second.Type == EtatReactive &&
                (It->second.Etat != Cur || It->second.Extra != Extra))
            {
                AppliquerReactive(R.Obj, It->second.Etat, It->second.Extra);
                uint8_t NExtra = 0;
                R.DernierEtat = PackReactiveState(R.Obj, NExtra);
                R.DernierExtra = NExtra;
            }
        }
    }
}

void EnvoyerFiable(double Maintenant)
{
    if (!SessionPartenaire)
        return;
    const bool BesoinAck = DernierSeqApplique > DernierAckEnvoye;
    const bool NonAcquittes = !JournalEnvoi.empty() && JournalEnvoi.front().Seq > DernierAckRecu;
    if (!BesoinAck && !NonAcquittes)
        return;
    const double MinInterval = NonAcquittes ? 0.04 : 0.12;
    if (Maintenant - DernierEnvoiFiable < MinInterval)
        return;
    DernierEnvoiFiable = Maintenant;
    DernierAckEnvoye = DernierSeqApplique;

    PaquetHistoire P{MagiqueHistoire, VersionPaquet, static_cast<uint32_t>(Moi), Empreinte(NomDuMonde()),
                     SessionPartenaire, FaitFoi() ? EpochHistoire : EpochEnvoi, DernierSeqApplique,
                     static_cast<uint8_t>(FaitFoi() ? 0 : 1), 0, {}};
    for (const auto& E : JournalEnvoi)
    {
        if (E.Seq <= DernierAckRecu)
            continue;
        P.E[P.Nombre++] = E;
        if (P.Nombre >= MaxEvenementsPaquet)
            break;
    }
    EnvoyerOctets(&P, static_cast<int>(offsetof(PaquetHistoire, E) + P.Nombre * sizeof(EntreeEvenement)));
}

void EnvoyerEtatMonde(uintptr_t WI, double Maintenant)
{
    if (!FaitFoi() || !SessionPartenaire || Maintenant - DernierEnvoiMonde < 0.35)
        return;
    DernierEnvoiMonde = Maintenant;

    std::vector<EntreeEtatMonde> Urgents, Normaux;
    auto Push = [&](const EntreeEtatMonde& E, double ChangeHeure, bool Interessant) {
        if (Maintenant - ChangeHeure < 4.0)
            Urgents.push_back(E);
        else if (Interessant)
            Normaux.push_back(E);
    };

    for (const auto& S : ListeStreaming)
        Push({S.Id, EtatStreaming, S.DernierEtat, 0, 0, 0, 0, 0.0f}, S.ChangeHeure,
             S.DernierEtat != 0 || S.InitLoad || S.InitVis);

    for (const auto& D : ListeDoors)
        Push({D.Id, EtatDoor, D.DernierEtat, 0, 0, 0, 0, 0.0f}, D.ChangeHeure, D.DernierEtat != D.InitEtat);

    for (const auto& R : ListeReactives)
        if (!PartageObjetsSaufSante || !R.EstSante)
            Push({R.Id, EtatReactive, R.DernierEtat, R.DernierExtra, 0, 0, 0, 0.0f}, R.ChangeHeure,
                 R.DernierEtat != R.InitEtat || R.DernierExtra != R.InitExtra);

    for (const auto& M : ListeMatinees)
        Push({M.Id, EtatMatinee, M.DernierEtat, 0, 0, 0, 0, M.DernierePos}, M.ChangeHeure,
             M.DernierEtat != M.InitEtat || (M.DernierEtat & 1));

    for (const auto& S : ListeSeqEvts)
        Push({S.Id, EtatSequence, S.DernierEtat, 0, 0, S.DernierCount, 0, 0.0f}, S.ChangeHeure, S.DernierCount > 0);

    if (Urgents.empty() && Normaux.empty())
        return;

    const uintptr_t PC_ = ControleurLocal();
    const uintptr_t Pion_ = PC_ ? LireObjet(PC_, "Pawn") : 0;
    const uint8_t CutAct = (EstDansCutscene(PC_, Pion_)) ? 1 : 0;
    PaquetEtatMonde P{MagiqueEtatMonde, VersionPaquet, static_cast<uint32_t>(Moi), Empreinte(NomDuMonde()),
                      SessionPartenaire, EpochHistoire, Empreinte(DernierGameplaySection), ++NumeroEtatMonde, 0,
                      static_cast<uint8_t>((WI && LireObjet(WI, "ActiveElizabethPawn")) ? 1 : 0), CutAct, {}};
    for (size_t I = 0; I < Urgents.size() && P.Nombre < MaxEntreesEtatMonde; ++I)
        P.E[P.Nombre++] = Urgents[I];
    const size_t Reste = Normaux.size() < static_cast<size_t>(MaxEntreesEtatMonde - P.Nombre)
                             ? Normaux.size()
                             : static_cast<size_t>(MaxEntreesEtatMonde - P.Nombre);
    for (size_t I = 0; I < Reste; ++I)
        P.E[P.Nombre++] = Normaux[(RotationMonde + I) % Normaux.size()];
    if (!Normaux.empty())
        RotationMonde = (RotationMonde + Reste) % Normaux.size();

    EnvoyerOctets(&P, static_cast<int>(offsetof(PaquetEtatMonde, E) + P.Nombre * sizeof(EntreeEtatMonde)));
}

void TraiterPaquetHistoire(const void* Donnees, int N)
{
    const auto& P = *static_cast<const PaquetHistoire*>(Donnees);
    if (N < static_cast<int>(offsetof(PaquetHistoire, E)) || P.Version != VersionPaquet ||
        static_cast<int>(P.Copie) == Moi || P.Nombre > MaxEvenementsPaquet ||
        N != static_cast<int>(offsetof(PaquetHistoire, E) + P.Nombre * sizeof(EntreeEvenement)) ||
        P.SessionPartenaire != MaSession || P.Monde != Empreinte(NomDuMonde()))
        return;

    if (FaitFoi())
    {
        // Flux client -> hôte : le client envoie son propre epoch, changé quand il recommence sa numérotation
        // (réseau relancé depuis son menu). Sans cela, ses intentions resteraient ignorées (numéros trop petits).
        if (P.EstIntent && P.Epoch != EpochClientVu)
        {
            EpochClientVu = P.Epoch;
            AttenteRecus.clear();
            DernierSeqApplique = 0;
            DernierAckEnvoye = 0;
            Noter("coop: story: client stream restarted (epoch %u)\n", P.Epoch);
        }
    }
    else
    {
        if (P.Epoch > EpochHistoire)
        {
            // L'hôte ne recommence sa numérotation qu'avec un nouvel epoch. Réadopter le même (après notre propre
            // changement de monde) ne doit pas faire repartir les numéros reçus de zéro : on garderait un trou.
            const bool NouvelEpoch = P.Epoch != EpochHoteVu;
            EpochHistoire = P.Epoch;
            EpochHoteVu = P.Epoch;
            StoryEpochHud = EpochHistoire;
            EtatHoteRecu.clear();
            AttenteRecus.clear();
            if (NouvelEpoch)
            {
                DernierSeqApplique = 0;
                DernierAckEnvoye = 0;
            }
            Noter("coop: story: adopted Host Epoch %u\n", EpochHistoire);
        }
        else if (P.Epoch < EpochHistoire)
            return;  // drop stale packet from previous epoch
    }

    // Un acquittement ne peut pas dépasser ce qu'on a envoyé : après une remise à zéro, l'ancien acquittement du
    // partenaire (encore en vol) ne doit pas faire croire que nos nouveaux événements sont déjà reçus.
    if (P.AckSeq > DernierAckRecu && P.AckSeq <= ProchainSeqEnvoi)
    {
        DernierAckRecu = P.AckSeq;
        while (!JournalEnvoi.empty() && JournalEnvoi.front().Seq <= DernierAckRecu)
            JournalEnvoi.pop_front();
        JournalDeborde = false;
    }

    for (int K = 0; K < P.Nombre; ++K)
    {
        const EntreeEvenement& E = P.E[K];
        if (E.Seq > DernierSeqApplique && AttenteRecus.size() < 256)
            AttenteRecus.emplace(E.Seq, E);
    }
}

void TraiterPaquetEtatMonde(const void* Donnees, int N)
{
    if (FaitFoi())
        return;  // l'hôte fait foi
    const auto& P = *static_cast<const PaquetEtatMonde*>(Donnees);
    if (N < static_cast<int>(offsetof(PaquetEtatMonde, E)) || P.Version != VersionPaquet ||
        static_cast<int>(P.Copie) == Moi || P.Nombre > MaxEntreesEtatMonde ||
        N != static_cast<int>(offsetof(PaquetEtatMonde, E) + P.Nombre * sizeof(EntreeEtatMonde)) ||
        P.SessionPartenaire != MaSession || P.Monde != Empreinte(NomDuMonde()))
        return;

    if (P.Epoch > EpochHistoire)
    {
        // Même règle que pour les événements : seul un epoch vraiment nouveau (hôte qui a recommencé sa
        // numérotation) remet à zéro les numéros reçus.
        const bool NouvelEpoch = P.Epoch != EpochHoteVu;
        EpochHistoire = P.Epoch;
        EpochHoteVu = P.Epoch;
        StoryEpochHud = EpochHistoire;
        EtatHoteRecu.clear();
        AttenteRecus.clear();
        if (NouvelEpoch)
        {
            DernierSeqApplique = 0;
            DernierAckEnvoye = 0;
        }
        Noter("coop: story: state sync adopted Host Epoch %u\n", EpochHistoire);
    }
    else if (P.Epoch < EpochHistoire)
        return;

    const bool CutNow = (P.CutsceneActive != 0);
    if (HoteCutsceneVue && !CutNow)
        HeureFinCutsceneHote = Heure();
    HoteCutsceneVue = CutNow;

    if (P.ElizabethActive != ElizabethHoteVue)
    {
        ElizabethHoteVue = P.ElizabethActive;
        Noter("coop: story: host Elizabeth %s\n", ElizabethHoteVue ? "active" : "absent");
    }
    for (int K = 0; K < P.Nombre; ++K)
        EtatHoteRecu[P.E[K].Id] = P.E[K];
}

void SuivreBarriere(uintptr_t PC, uintptr_t Pion, double Maintenant)
{
    if (!Barriere.Active)
    {
        DemandeForcerBarriere = false;
        BarriereHudActive = false;
        return;
    }
    if (!BarrierePorteActive || !EnLigneActif(Maintenant))
    {
        Barriere.Active = false;
        BarriereHudActive = false;
        return;
    }
    if (DemandeForcerBarriere)
    {
        DemandeForcerBarriere = false;
        Barriere.MoiPret = true;
        Barriere.PartenairePret = true;
    }
    if (Pion)
    {
        float PosMoi[3] = {};
        int32_t SecMoi = 0;
        if (LireCoordActor(Pion, PosMoi, SecMoi))
        {
            const double DMoi = DistanceEntrePoints(PosMoi, SecMoi, Barriere.Pos, Barriere.Sec);
            if (!Barriere.MoiPret && DMoi <= 480.0)
            {
                Barriere.MoiPret = true;
                AjouterEvenementSortant(EvtBarrier, 2 /*Arrived*/, Barriere.Genre, Barriere.Sec, Barriere.Id, "", 0.2);
                Noter("coop: barrier: local player arrived at '%s'\n", Barriere.Label.c_str());
            }
        }
    }
    if (PartenaireIci && Marionnette && !Cachee && OfsLoc && OfsSection && ObjetToujoursLa(Marionnette))
    {
        const float* ML = reinterpret_cast<const float*>(Marionnette + OfsLoc);
        const int32_t SecM = A<int32_t>(Marionnette + OfsSection);
        const double DPart = DistanceEntrePoints(ML, SecM, Barriere.Pos, Barriere.Sec);
        BarriereDistPartenaireM = DPart / 100.0;
        if (!Barriere.PartenairePret && DPart <= 480.0)
            Barriere.PartenairePret = true;
    }
    else
        BarriereDistPartenaireM = 999.0;

    BarriereHudActive = true;
    BarriereMoiPret = Barriere.MoiPret;
    BarrierePartenairePret = Barriere.PartenairePret;

    if (Barriere.MoiPret && Barriere.PartenairePret)
    {
        const uint32_t IdLib = Barriere.Id;
        const uint8_t Gen = Barriere.Genre;
        const uintptr_t Obj = Barriere.Obj;
        const int32_t ObjIdx = Barriere.ObjIdx;
        const uintptr_t Act = Barriere.ActionArg;
        const int32_t ActIdx = Barriere.ActionIdx;
        const bool MoiInit = Barriere.MoiInit;
        Barriere.AutoriseeId = IdLib;
        Barriere.AutoriseeJusqua = Maintenant + 8.0;
        Barriere.Active = false;
        BarriereHudActive = false;
        AjouterEvenementSortant(EvtBarrier, 3 /*Release*/, Gen, 0, IdLib, "", 0.1);
        Noter("coop: barrier: both players ready, proceeding '%s'\n", Barriere.Label.c_str());

        if (MoiInit && Obj && HistoireObjetValide(Obj, ObjIdx))
        {
            if ((Gen == 1 || Gen == 2) && PC)
            {
                AppelerAvec(PC, "ServerStartUsingButtonUseTarget", [&](Parametres& P) {
                    P.Mettre("UsableObject", &Obj, sizeof(Obj));
                });
            }
            else if (Gen == 3 && Pion)
            {
                AppelerAvec(Obj, "CheckActivate", [&](Parametres& P) {
                    P.Mettre("InOriginator", &Obj, sizeof(Obj));
                    P.Mettre("InInstigator", &Pion, sizeof(Pion));
                    P.Booleen("bTest", false);
                    P.Booleen("bPushTop", false);
                });
            }
            else if (Gen == 4 && FnDoorControl)
            {
                const uintptr_t ValidAct = (Act && HistoireObjetValide(Act, ActIdx)) ? Act : 0;
                AppelerAvec(Obj, "OnControlDoor", [&](Parametres& P) {
                    if (ValidAct)
                        P.Mettre("Action", &ValidAct, sizeof(ValidAct));
                });
            }
        }
    }
}

void SuivreVote(uintptr_t PC, double Maintenant)
{
    if (!VoteChoixActif || !EnLigneActif(Maintenant))
    {
        Vote.Active = false;
        VoteHudActive = false;
        DemandeVoteMoi = 0;
        return;
    }

    const uintptr_t Act = PC ? LireObjet(PC, "ScriptedUsePromptAction") : 0;
    const bool PromptVisible = Act && HistoireObjetPtrValide(Act) && LireBoolSafe(Act, "IsDisplayed");
    if (!Vote.Active && PromptVisible)
    {
        const uint32_t IdP = Empreinte(Chemin(Act));
        if (Vote.CommitId != IdP || Maintenant > Vote.CommitJusqua)
        {
            Vote.Active = true;
            Vote.Id = IdP;
            Vote.Act = Act;
            Vote.ActIdx = A<int32_t>(Act + 4);
            Vote.Debut = Maintenant;
            Vote.MoiVote = 0;
            Vote.PartenaireVote = 0;
            Vote.Prompt = LireStrSafe(Act, "PromptToDisplay");
            const std::string O1 = LireFNameSafe(Act, "Choice1InputAlias");
            const std::string O2 = LireFNameSafe(Act, "Choice2InputAlias");
            Vote.Opt1 = (!O1.empty() && O1 != "None") ? O1.substr(0, 24) : "Choice 1";
            Vote.Opt2 = (!O2.empty() && O2 != "None") ? O2.substr(0, 24) : "Choice 2";
            char Buf[64];
            sprintf_s(Buf, "%.18s|%.18s|%.22s", Vote.Opt1.c_str(), Vote.Opt2.c_str(), Vote.Prompt.c_str());
            AjouterEvenementSortant(EvtVote, 1 /*Start*/, 0, 0, Vote.Id, Buf, 0.3);
            Noter("coop: vote: detected choice prompt '%s' (%s vs %s)\n", Vote.Prompt.c_str(), Vote.Opt1.c_str(),
                  Vote.Opt2.c_str());
        }
    }

    if (!Vote.Active)
    {
        VoteHudActive = false;
        DemandeVoteMoi = 0;
        return;
    }

    if (PromptVisible)
        EcrireFloatSafe(Act, "TimeRemaining", 15.0f);  // prevent native prompt timeout mid-vote

    if (DemandeVoteMoi == 1 || DemandeVoteMoi == 2)
    {
        Vote.MoiVote = DemandeVoteMoi;
        DemandeVoteMoi = 0;
        AjouterEvenementSortant(EvtVote, 2 /*Cast*/, Vote.MoiVote, 0, Vote.Id, "", 0.05);
        Noter("coop: vote: cast choice %u via hotkey/UI\n", Vote.MoiVote);
    }

    VoteHudActive = true;
    VoteHudMoi = Vote.MoiVote;
    VoteHudPartenaire = Vote.PartenaireVote;
    VoteHudResteS = (std::max)(0.0f, 10.0f - static_cast<float>(Maintenant - Vote.Debut));
    strncpy_s(VoteHudPrompt, Vote.Prompt.c_str(), sizeof(VoteHudPrompt) - 1);
    strncpy_s(VoteHudOpt1, Vote.Opt1.c_str(), sizeof(VoteHudOpt1) - 1);
    strncpy_s(VoteHudOpt2, Vote.Opt2.c_str(), sizeof(VoteHudOpt2) - 1);

    if (FaitFoi())
    {
        const bool LesDeuxOntVote = (Vote.MoiVote != 0 && Vote.PartenaireVote != 0);
        const bool Expire = (Maintenant - Vote.Debut >= 10.0);
        if (LesDeuxOntVote || Expire)
        {
            uint8_t Winner = 1;
            if (Vote.MoiVote != 0)
                Winner = Vote.MoiVote;  // agreement or Host tie-breaker
            else if (Vote.PartenaireVote != 0)
                Winner = Vote.PartenaireVote;
            Vote.CommitId = Vote.Id;
            Vote.CommitJusqua = Maintenant + 8.0;
            Vote.Active = false;
            VoteHudActive = false;
            AjouterEvenementSortant(EvtVote, 3 /*Commit*/, Winner, 0, Vote.Id, "", 0.1);
            if (PC)
            {
                GardeApplication Garde;
                Appeler(PC, Winner == 2 ? "XActivateScriptedUsePromptChoice2" : "XActivateScriptedUsePromptChoice1", {});
            }
            Noter("coop: vote: resolved winner=%u (host=%u client=%u)\n", Winner, Vote.MoiVote, Vote.PartenaireVote);
        }
    }
    else if (Maintenant - Vote.Debut >= 15.0)
    {
        Vote.Active = false;
        VoteHudActive = false;
    }
}

void SuivreHistoire(uintptr_t PC, uintptr_t Pion, double Maintenant)
{
    FilJeu = GetCurrentThreadId();
    DernierPC = PC;
    DernierPion = Pion;
    PoserAccroche();
    InitialiserFonctions();

    const uintptr_t W = Monde();
    if (!W || NomDuMonde() == "XEntry_P")
        return;
    if (W != MondeHistoire)
        ReinitialiserMonde();

    const uintptr_t WI = WorldInfo();
    InventorierMonde(WI, Maintenant);

    // Dépiler les événements ordonnés en attente
    const uint32_t SeqAvant = DernierSeqApplique;
    while (true)
    {
        const auto It = AttenteRecus.find(DernierSeqApplique + 1);
        if (It == AttenteRecus.end())
            break;
        AppliquerEvenement(It->second, PC, Pion);
        AttenteRecus.erase(It);
        ++DernierSeqApplique;
    }
    if (AttenteRecus.empty() || DernierSeqApplique != SeqAvant)
        HeureTrou = 0.0;
    else if (HeureTrou == 0.0)
        HeureTrou = Maintenant;  // un numéro manque : on attend (paquet perdu, retransmis d'ici quelques images)
    else if (Maintenant - HeureTrou >= 2.0)
    {
        // Il ne viendra pas (journal de l'envoyeur plein, numérotation repartie d'un seul côté). Sans ce saut, tout
        // ce qui suit resterait bloqué : on saute le trou et on continue au premier numéro reçu.
        uint32_t Premier = 0xFFFFFFFFu;
        for (const auto& Paire : AttenteRecus)
            Premier = (std::min)(Premier, Paire.first);
        Noter("coop: story: sequence gap after %u, skipping to %u (%u event(s) lost)\n", DernierSeqApplique, Premier,
              Premier - DernierSeqApplique - 1);
        DernierSeqApplique = Premier - 1;
        HeureTrou = 0.0;
    }

    SuivreBarriere(PC, Pion, Maintenant);
    SuivreVote(PC, Maintenant);
    VerifierChangementsLocaux(WI, PC, Pion, Maintenant);
    EnvoyerFiable(Maintenant);
    EnvoyerEtatMonde(WI, Maintenant);
}
}  // namespace Histoire
