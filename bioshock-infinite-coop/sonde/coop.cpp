// Module coop du d3d11.dll des copies : marionnette du partenaire, synchronisée à chaque image.
//
// Ce fichier inclut pilote.cpp de bi_sonde (jonction externe_bi_sonde) pour réutiliser sa réflexion UE3
// (GNames/GObjects, Champ, Decalage, Appeler, ProcessEvent...) sans modifier ses sources : pilote.cpp n'est donc
// plus compilé à part. Sa fonction Pilote::TickJeu (appelée par bi_sonde sur le thread de jeu, depuis l'accroche
// de PeekMessageW) est renommée TickJeu_Pilote ; la nôtre l'appelle, puis fait le tick coop.
//
// Réseau : UDP. Deux façons de le régler, la première trouvée gagne :
// - coop.ini à côté de la DLL (joueurs) :
//     [coop]
//     role=hote            ; ou client
//     port=7777            ; hôte : port UDP écouté (à ouvrir sur la box, ou VPN type Radmin/ZeroTier)
//     hote=1.2.3.4:7777    ; client : adresse de l'hôte (nom ou IP)
//   L'hôte répond à l'adresse d'où viennent les paquets du client : seul l'hôte doit être joignable.
// - copies de test sur un PC : -coopinstance=<i> -coopports=<port copie 0>,<port copie 1>[,...] (127.0.0.1).
// Chaque copie envoie la pose de son joueur 30 fois par seconde à ses pairs ; elle fait apparaître une
// marionnette (XCore.XProtectionObjectiveActor, maillage Booker.Booker_MESH) pour la première autre copie qui lui parle, dans le
// même monde, et la place (jusqu'à 120 fois par seconde) par interpolation entre les deux derniers paquets reçus.
// Pose = position et rotation locales à la section flottante + indice de section (voir outils/marionnette.py).
// Ennemis partagés : voir SuivreEnnemis (dégâts, boucliers compris, et morts échangés 10 fois par seconde).
#define TickJeu TickJeu_Pilote
#include "pilote.cpp"
#undef TickJeu

#include <winsock2.h>
#include <ws2tcpip.h>
#ifndef COOP_JOUEUR
#include <audiopolicy.h>
#include <mmdeviceapi.h>
#pragma comment(lib, "ole32.lib")
#endif

#include <intrin.h>
#include <d3d11.h>
#include <dxgi.h>

#include "imgui.h"
#include "backends/imgui_impl_dx11.h"
#include "backends/imgui_impl_win32.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#pragma comment(lib, "ws2_32.lib")

namespace
{
namespace Coop
{
constexpr uint32_t Magique = 0x50434942;  // "BICP"
constexpr uint32_t VersionPaquet = 35;  // 35: arme de la marionnette identifiée par le nom court de son archétype (v34 : chemin complet)
constexpr double PeriodeEnvoi = 1.0 / 30.0;
constexpr double Silence = 2.0;           // plus de paquet depuis ce délai : la marionnette reste où elle est

#pragma pack(push, 1)
struct Paquet
{
    uint32_t Magique;
    uint32_t Version;
    uint32_t Copie;     // numéro de la copie qui envoie
    uint32_t Sequence;
    uint32_t Monde;     // empreinte du nom du monde (Master_P...)
    int32_t Section;
    float Position[3];  // locale à la section
    int32_t Rotation[3];
    uint32_t Arme;      // empreinte du modèle d'arme vu de l'extérieur (ThirdPersonModelDefinitionArchetype), 0 : rien
    uint16_t Tirs;      // tirs depuis le lancement (LastFiredTime de l'arme en main qui change)
    uint32_t TempsMs;   // heure d'envoi, en ms depuis le lancement du module qui envoie : interpolation à la réception
    uint8_t Etats;      // EnLAir, Accroupi
    uint32_t Vigueur;   // empreinte du modèle à la première personne du tonique en main gauche, 0 : aucun
    uint16_t Lancers;   // lancers de tonique depuis le lancement (LastFiredTime de la main gauche qui change)
    float DegatsAmi;    // dégâts faits au partenaire depuis le lancement (tir allié : il applique ce qui manque)
    float Impact[3];      // last hit point (local to SectionImpact), 0: none
    int32_t SectionImpact;
    uint32_t ArmeGabarit; // archetype hash of equipped weapon (impact sound)
    uint32_t Session;     // random session id per launch
    float Vie;            // current local XHealth
    float VieMax;         // max local XHealth (observed/attrib)
    float Bouclier;       // current local XShield
    float BouclierMax;    // max local XShield (0 if locked)
    char Nom[24];         // player display name (UTF-8, null-terminated)
};
constexpr uint8_t EnLAir = 1, Accroupi = 2, SurRail = 4,  // SurRail : suspendu à un aérotram (voir SurUnRail)
                  JoueurMort = 8,                         // vie à 0 (écran de mort) : marionnette plus ciblable
                  PausePartagee = 16;                     // session currently paused via shared co-op pause
#pragma pack(pop)

// ennemis partagés : par générateur, nombre de morts et dégâts faits à l'ennemi en vie, 10 fois par seconde
constexpr uint32_t MagiqueEnnemis = 0x45434942;  // « BICE »
constexpr int MaxEntrees = 100;                   // 1026 octets : sous la limite des paquets non fiables de Steam (1200)
constexpr double PeriodeEnnemis = 0.1;

#pragma pack(push, 1)
struct EntreeEnnemi
{
    uint32_t Id;     // empreinte de « niveau.générateur » (voir Identifier)
    uint16_t Morts;  // ennemis de ce générateur morts chez la copie qui envoie
    float Degats;    // dégâts cumulés (bouclier + vie) faits par elle à l'ennemi suivant, celui en vie
};

struct PaquetEnnemis
{
    uint32_t Magique;
    uint32_t Version;
    uint32_t Copie;
    uint32_t Sequence;
    uint32_t Monde;
    uint32_t SessionPartenaire;  // session du destinataire que l'envoyeur connaît : ses compteurs valent pour elle
    uint16_t Nombre;
    EntreeEnnemi E[MaxEntrees];
};
#pragma pack(pop)

// tampon de réception : nos paquets tiennent tous dedans, sous 1200 octets (au-delà, un paquet risque d'être coupé en
// route sur internet). Il valait la taille du paquet des ennemis ; celui des positions l'a dépassé en v27 (Numero).
constexpr int TailleMaxPaquet = 1200;
static_assert(sizeof(PaquetEnnemis) <= TailleMaxPaquet, "paquet des ennemis trop grand pour le tampon");

struct Recu
{
    Paquet P;
    double Heure;  // heure locale de réception
};
// derniers paquets de pose reçus, dans l'ordre : la marionnette est placée entre les deux qui encadrent
// l'instant affiché (horloge de l'envoyeur), comme un tampon de gigue
std::deque<Recu> Historique;
double Envoi(const Paquet& P) { return P.TempsMs / 1000.0; }  // heure d'envoi (s), horloge de l'envoyeur
double EcartHorloge = 0, Gigue = 0;
double MargeAffichage = 0.1;  // retard de l'instant affiché sur le paquet le plus récent (voir Placer)
// heure d'envoi des paquets (pose, projectiles), en ms depuis le premier envoi : même horloge pour les deux
uint32_t TempsEnvoiMs(double Maintenant)
{
    static const double Depart = Maintenant;
    return static_cast<uint32_t>((Maintenant - Depart) * 1000.0);
}

FILE* Journal = nullptr;
bool Actif = false, Pret = false;
int Moi = -1;                  // identité dans les paquets : numéro de copie (essais), 0 hôte, 1 client (joueurs)
std::vector<int> Ports;        // essais : port de chaque copie sur 127.0.0.1
enum class Role { Essai, Hote, Client, Steam } MonRole = Role::Essai;
bool DemarrerSteam();
void EnvoyerSteam(const void* Donnees, int N);
// appRealloc du moteur (GMalloc->Realloc, exécutable Steam) : pour les tableaux et chaînes que le moteur libérera
using FnRealloc = void*(__cdecl*)(void*, unsigned, unsigned);
const FnRealloc ReallocMoteur = reinterpret_cast<FnRealloc>(0x00482ab0);
extern uint64_t Ami;
int PortLocal = 0;
std::string AdresseHote;       // client : « nom:port »
std::vector<sockaddr_in> Pairs;  // à qui envoyer ; l'hôte apprend son client à la réception
SOCKET Prise = INVALID_SOCKET;
uint32_t Sequence = 0;
double DernierEnvoi = 0, DernierBilan = 0;
LARGE_INTEGER Frequence;

// partenaire suivi
int Partenaire = -1;
Recu Avant{}, Apres{};
int NombreRecus = 0;
// Session : tirée au lancement, envoyée avec chaque pose. Avant, un partenaire qui relançait son jeu repartait de la
// séquence 1 et tous ses paquets étaient rejetés comme « en retard » : on ne le revoyait plus sans relancer aussi.
// Une autre session = on repart avec lui (historique, compteurs de tirs, effets, compteurs d'ennemis).
uint32_t MaSession = 0, SessionPartenaire = 0;
bool RelanceAPurger = false;
uint32_t VersionAutre = 0;           // dernier paquet d'une autre version du mod (menu, journal)
double HeureVersionAutre = -1e9;
bool PartenaireIci = false;          // fresh packets and same world
char MonNomJoueur[24] = "";          // local player name (Steam Persona -> coop.ini -> Windows user -> Booker)
char NomPartenaire[24] = "Partner";  // received partner display name
float ViePartenaire = 0.0f, VieMaxPartenaire = 0.0f;
float BouclierPartenaire = 0.0f, BouclierMaxPartenaire = 0.0f;
bool SanteIndependante = true;       // keep player HP/Shield independent (no Host->Client phantom damage)

const char* LireNomSteamLocal()
{
    static char NomSteam[24] = "";
    if (NomSteam[0])
        return NomSteam;
    const HMODULE S = GetModuleHandleW(L"steam_api.dll");
    if (!S)
        return "";
    using FnIface = void*(__cdecl*)();
    using FnPersona = const char*(__cdecl*)(void*);
    const auto FriendsFn = reinterpret_cast<FnIface>(GetProcAddress(S, "SteamAPI_SteamFriends_v017"));
    const auto NameFn = reinterpret_cast<FnPersona>(GetProcAddress(S, "SteamAPI_ISteamFriends_GetPersonaName"));
    void* Fr = FriendsFn ? FriendsFn() : nullptr;
    const char* N = (Fr && NameFn) ? NameFn(Fr) : nullptr;
    if (N && N[0])
        strncpy_s(NomSteam, N, sizeof(NomSteam) - 1);
    return NomSteam;
}

void InitialiserNomLocal()
{
    if (MonNomJoueur[0])
        return;
    const char* S = LireNomSteamLocal();
    if (S && S[0])
    {
        strncpy_s(MonNomJoueur, S, sizeof(MonNomJoueur) - 1);
        return;
    }
    const DWORD N = GetEnvironmentVariableA("USERNAME", MonNomJoueur, sizeof(MonNomJoueur));
    if (N == 0 || N >= sizeof(MonNomJoueur) || !MonNomJoueur[0])
        strncpy_s(MonNomJoueur, "Booker", sizeof(MonNomJoueur) - 1);
}

// marionnette
uintptr_t Marionnette = 0, MondeMarionnette = 0, ForceUpdate = 0, MoveToSection = 0;
uintptr_t OfsLoc = 0, OfsRot = 0, OfsSection = 0;
std::vector<unsigned char> ParmsForceUpdate;
double DernierePlace = 0;
bool Cachee = false;
bool CibleIA = true;          // marionnette ciblable par l'IA (coop.ini : ennemis=jumeaux pour revenir à l'ancienne)
bool PiloteIA = true;         // ennemis de l'hôte sans cerveau chez le client (ennemis=cible : seulement l'étape 1)
bool TirNatif = true;         // leurs tirs par leur vraie arme chez le client (ennemis=pilote : seulement l'étape 2)
bool MarionnetteCiblable = false;  // créée avec la classe ciblable
int CiblablePose = -1;        // dernier bTargetableForAI écrit (voir MettreCiblable)
constexpr double PeriodePlace = 1.0 / 120.0;  // au plus 120 mises à jour de la marionnette par seconde

// compteurs du bilan
unsigned Envoyes = 0, Recus = 0, Rejetes = 0, Appliques = 0;
unsigned ProjectilesLances = 0, ProjectilesVus = 0, EffetsJoues = 0;  // bilan

inline void EcrireObjet(uintptr_t O, const char* NomChamp, uintptr_t V)
{
    if (const uintptr_t D = O ? Decalage(O, NomChamp) : 0)
        A<uintptr_t>(O + D) = V;
}

// Phase A: online no-pause (ESC & vending machines) + shared multiplayer pause + enemy HUD / damage popups
bool OnlineNoPause = true;
bool SharedPauseActif = false;
char PauserNom[24] = "";
bool AfficherEnnemiHP = true;
bool AfficherDegatsFlottants = true;
bool AfficherDegatsPartenaire = false;

// Phase B: transition door party barrier (#5) & shared ground pickups except health (#7)
bool BarrierePorteActive = true;
bool PartageObjetsSaufSante = true;
bool BarriereHudActive = false;
bool BarriereMoiPret = false;
bool BarrierePartenairePret = false;
double BarriereDistPartenaireM = 0.0;
float BarriereHudPos[3] = {};
int32_t BarriereHudSec = 0;
char BarriereHudLabel[64] = "";
bool DemandeForcerBarriere = false;

// Phase C: Shared Elizabeth (#1) & Choice Voting (#4)
bool SharedElizabethActif = true;
bool VoteChoixActif = true;
bool VoteHudActive = false;
char VoteHudPrompt[64] = "";
char VoteHudOpt1[32] = "Choice 1";
char VoteHudOpt2[32] = "Choice 2";
uint8_t VoteHudMoi = 0;
uint8_t VoteHudPartenaire = 0;
float VoteHudResteS = 0.0f;
uint8_t DemandeVoteMoi = 0;

// Phase D: Host-Authoritative World & Story Sync (#3)
bool MondeAutoriteHote = true;
uint32_t StoryEpochHud = 1;
char HostSectionHud[48] = "";

struct EnnemiHUD
{
    float Pos[3];
    int32_t Section;
    float Health;
    float HealthMax;
    float Shield;
    float ShieldMax;
    double LastHitTime;
    float Dist;
};
struct DmgPopupHUD
{
    float Pos[3];
    int32_t Section;
    float Amount;
    bool HitShield;
    bool FromPartner;
    double SpawnTime;
};
std::vector<EnnemiHUD> EnnemisHUDCapture;
std::deque<DmgPopupHUD> DegatsHUDCapture;

namespace Histoire
{
void EnvoyerPausePartagee(bool Etat, const char* Qui);
}

void Noter(const char* Format, ...)
{
    if (!Journal)
        return;
    va_list A;
    va_start(A, Format);
    vfprintf(Journal, Format, A);
    va_end(A);
    // fflush à chaque ligne = un appel disque par message de journal : micro-saccades en jeu (le journal est
    // écrit depuis le fil du jeu). On vide au plus deux fois par seconde ; le journal reste exploitable en cas
    // de plantage, à 0,5 s de lignes près.
    static DWORD DernierFlush = 0;
    const DWORD T = GetTickCount();
    if (T - DernierFlush >= 500)
    {
        DernierFlush = T;
        fflush(Journal);
    }
}

double Heure()
{
    LARGE_INTEGER T;
    QueryPerformanceCounter(&T);
    return static_cast<double>(T.QuadPart) / static_cast<double>(Frequence.QuadPart);
}

// coordonnées reçues : finies et dans le monde (une section absurde ou un NaN reçu ne doit jamais arriver au moteur)
bool PositionSaine(const float* V)
{
    for (int K = 0; K < 3; ++K)
        if (!std::isfinite(V[K]) || std::fabs(V[K]) > 2.0e6f)
            return false;
    return true;
}

uint32_t Empreinte(const std::string& S)
{
    uint32_t H = 2166136261u;  // FNV-1a
    for (const char C : S)
        H = (H ^ static_cast<unsigned char>(tolower(C))) * 16777619u;
    return H;
}

uintptr_t Monde()
{
    return A<uintptr_t>(AdrGWorld);
}

std::string NomDuMonde()
{
    const uintptr_t W = Monde();
    // Mis en cache par monde : le nom ne change pas pour un monde donné, et cette fonction est appelée à chaque
    // image (empreinte du monde dans Envoyer, EnLigneActif...) : reconstruire la chaîne à chaque fois coûtait cher.
    static uintptr_t MondeCache = 0;
    static std::string NomCache;
    if (W != MondeCache)
    {
        MondeCache = W;
        NomCache = W ? Nom(A<uintptr_t>(W + OfsOuter)) : "";
    }
    return NomCache;
}

inline bool EnLigneActif(double Maintenant)
{
    return Actif && NombreRecus > 0 && (Maintenant - Apres.Heure < Silence) && NomDuMonde() != "XEntry_P";
}

std::wstring DossierDll()
{
    HMODULE Module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&Journal), &Module);
    wchar_t Chemin[MAX_PATH];
    GetModuleFileNameW(Module, Chemin, MAX_PATH);
    if (wchar_t* Fin = wcsrchr(Chemin, L'\\'))
        Fin[1] = 0;
    return Chemin;
}

// coop.ini (next to d3d11.dll); returns false if missing
bool LireIni()
{
    const std::wstring Ini = DossierDll() + L"coop.ini";
    if (GetFileAttributesW(Ini.c_str()) == INVALID_FILE_ATTRIBUTES)
        return false;
    wchar_t R[32], H[256], N[64];
    GetPrivateProfileStringW(L"coop", L"role", L"", R, 32, Ini.c_str());
    GetPrivateProfileStringW(L"coop", L"host", L"", H, 256, Ini.c_str());
    if (!H[0])
        GetPrivateProfileStringW(L"coop", L"hote", L"", H, 256, Ini.c_str());
    PortLocal = static_cast<int>(GetPrivateProfileIntW(L"coop", L"port", 7777, Ini.c_str()));
    GetPrivateProfileStringW(L"coop", L"name", L"", N, 64, Ini.c_str());
    if (N[0])
        WideCharToMultiByte(CP_UTF8, 0, N, -1, MonNomJoueur, sizeof(MonNomJoueur), nullptr, nullptr);
    wchar_t En[32];
    GetPrivateProfileStringW(L"coop", L"enemies", L"", En, 32, Ini.c_str());
    if (!En[0])
        GetPrivateProfileStringW(L"coop", L"ennemis", L"", En, 32, Ini.c_str());
    CibleIA = (_wcsicmp(En, L"twins") != 0 && _wcsicmp(En, L"jumeaux") != 0);
    PiloteIA = CibleIA && (_wcsicmp(En, L"target") != 0 && _wcsicmp(En, L"cible") != 0);
    TirNatif = PiloteIA && (_wcsicmp(En, L"puppet") != 0 && _wcsicmp(En, L"pilote") != 0);
    char Hote[512];
    WideCharToMultiByte(CP_UTF8, 0, H, -1, Hote, sizeof(Hote), nullptr, nullptr);
    if (_wcsicmp(R, L"host") == 0 || _wcsicmp(R, L"hote") == 0 || _wcsicmp(R, L"hôte") == 0)
    {
        MonRole = Role::Hote;
        Moi = 0;
    }
    else if (_wcsicmp(R, L"client") == 0 && Hote[0])
    {
        MonRole = Role::Client;
        Moi = 1;
        AdresseHote = Hote;
        PortLocal = 0;  // ephemeral client port: host replies to sender address
    }
    else if (_wcsicmp(R, L"steam") == 0)
    {
        wchar_t A[32];
        GetPrivateProfileStringW(L"coop", L"friend", L"", A, 32, Ini.c_str());
        if (!A[0])
            GetPrivateProfileStringW(L"coop", L"ami", L"", A, 32, Ini.c_str());
        Ami = _wcstoui64(A, nullptr, 10);
        if (!Ami)
            return true;
        MonRole = Role::Steam;
        if (const wchar_t* I = wcsstr(GetCommandLineW(), L"-coopinstance="))
            Moi = _wtoi(I + wcslen(L"-coopinstance="));  // local test instances
    }
    else
        return true;    // incomplete config: module stays disabled until configured in F9 overlay
    Actif = true;
    return true;
}

// sans coop.ini ni -coopinstance= et -coopports=, le module reste éteint
void Configurer()
{
    QueryPerformanceFrequency(&Frequence);
    if (LireIni())
        return;
    const wchar_t* L = GetCommandLineW();
    const wchar_t* I = wcsstr(L, L"-coopinstance=");
    const wchar_t* P = wcsstr(L, L"-coopports=");
    if (!I || !P)
        return;
    Moi = _wtoi(I + wcslen(L"-coopinstance="));
    for (const wchar_t* C = P + wcslen(L"-coopports="); *C && *C != L' ';)
    {
        Ports.push_back(_wtoi(C));
        while (*C && *C != L',' && *C != L' ')
            ++C;
        if (*C == L',')
            ++C;
    }
    if (Moi < 0 || Moi >= static_cast<int>(Ports.size()))
        return;
    PortLocal = Ports[Moi];
    Actif = true;
}

sockaddr_in Boucle(int Port)
{
    sockaddr_in A{};
    A.sin_family = AF_INET;
    A.sin_port = htons(static_cast<u_short>(Port));
    A.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return A;
}

// « nom:port » -> adresse IPv4 (résolution DNS comprise)
bool ResoudreAdresse(const std::string& Texte, sockaddr_in& Sortie)
{
    const size_t D = Texte.rfind(':');
    const std::string Nom = D == std::string::npos ? Texte : Texte.substr(0, D);
    const std::string Port = D == std::string::npos ? "7777" : Texte.substr(D + 1);
    addrinfo Indice{}, *R = nullptr;
    Indice.ai_family = AF_INET;
    Indice.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(Nom.c_str(), Port.c_str(), &Indice, &R) != 0 || !R)
        return false;
    Sortie = *reinterpret_cast<sockaddr_in*>(R->ai_addr);
    freeaddrinfo(R);
    return true;
}

std::string TexteAdresse(const sockaddr_in& A)
{
    char T[64];
    inet_ntop(AF_INET, &A.sin_addr, T, sizeof(T));
    return std::string(T) + ":" + std::to_string(ntohs(A.sin_port));
}

#ifndef COOP_JOUEUR
// Copies de test lancées avec -coopmuet (config gamepool des essais) : le son du jeu est coupé dans le mixeur de
// Windows, pour ce processus seulement (sessions audio dont il est le propriétaire). Le moteur audio ouvre sa session
// un peu après le démarrage : on repasse toutes les 2 s pendant une minute, sur un thread à part (COM).
DWORD WINAPI CouperSon(void*)
{
    const HRESULT Init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    unsigned Coupees = 0;
    // toutes les sorties actives : le jeu ne joue pas forcément sur la sortie par défaut (plusieurs cartes, GoXLR...)
    auto Sortie = [&](IMMDevice* Peripherique) {
        IAudioSessionManager2* Gestion = nullptr;
        IAudioSessionEnumerator* Sessions = nullptr;
        int N = 0;
        if (SUCCEEDED(Peripherique->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr,
                                             reinterpret_cast<void**>(&Gestion))) &&
            SUCCEEDED(Gestion->GetSessionEnumerator(&Sessions)) && SUCCEEDED(Sessions->GetCount(&N)))
            for (int I = 0; I < N; ++I)
            {
                IAudioSessionControl* Controle = nullptr;
                IAudioSessionControl2* Controle2 = nullptr;
                ISimpleAudioVolume* Volume = nullptr;
                DWORD Processus = 0;
                BOOL Muet = FALSE;
                if (SUCCEEDED(Sessions->GetSession(I, &Controle)) &&
                    SUCCEEDED(Controle->QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void**>(&Controle2))) &&
                    SUCCEEDED(Controle2->GetProcessId(&Processus)) && Processus == GetCurrentProcessId() &&
                    SUCCEEDED(Controle->QueryInterface(__uuidof(ISimpleAudioVolume), reinterpret_cast<void**>(&Volume))) &&
                    SUCCEEDED(Volume->GetMute(&Muet)) && !Muet && SUCCEEDED(Volume->SetMute(TRUE, nullptr)))
                    ++Coupees;
                if (Volume)
                    Volume->Release();
                if (Controle2)
                    Controle2->Release();
                if (Controle)
                    Controle->Release();
            }
        if (Sessions)
            Sessions->Release();
        if (Gestion)
            Gestion->Release();
    };
    for (int Tour = 0; Tour < 30; ++Tour, Sleep(2000))
    {
        IMMDeviceEnumerator* Enum = nullptr;
        IMMDeviceCollection* Liste = nullptr;
        UINT Nombre = 0;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                    reinterpret_cast<void**>(&Enum))))
            continue;
        if (SUCCEEDED(Enum->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &Liste)) && SUCCEEDED(Liste->GetCount(&Nombre)))
            for (UINT K = 0; K < Nombre; ++K)
            {
                IMMDevice* Peripherique = nullptr;
                if (SUCCEEDED(Liste->Item(K, &Peripherique)))
                {
                    Sortie(Peripherique);
                    Peripherique->Release();
                }
            }
        if (Liste)
            Liste->Release();
        Enum->Release();
    }
    Noter("coop: audio muted (-coopmuet): %u audio session(s) muted\n", Coupees);
    if (SUCCEEDED(Init))
        CoUninitialize();
    return 0;
}
#endif

// au premier tick (thread de jeu, hors du verrou du chargeur) : journal et prise UDP
bool Demarrer()
{
    {
        LARGE_INTEGER T;
        QueryPerformanceCounter(&T);
        MaSession = static_cast<uint32_t>(T.QuadPart) ^ (GetCurrentProcessId() * 2654435761u) ^ GetTickCount();
        MaSession = MaSession ? MaSession : 1;
    }
    if (!Journal)
        Journal = _wfsopen((DossierDll() + L"coop.log").c_str(), L"w", _SH_DENYWR);
#ifndef COOP_JOUEUR
    static bool SonCoupeLance = false;
    if (!SonCoupeLance && wcsstr(GetCommandLineW(), L"-coopmuet"))
    {
        SonCoupeLance = true;
        if (const HANDLE Fil = CreateThread(nullptr, 0, CouperSon, nullptr, 0, nullptr))
            CloseHandle(Fil);
    }
#endif

    Pairs.clear();
    if (MonRole == Role::Steam)
        return DemarrerSteam();
    WSADATA W;
    if (WSAStartup(MAKEWORD(2, 2), &W) != 0)
    {
        Noter("coop: WSAStartup failed\n");
        return false;
    }
    Prise = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in Adresse{};
    Adresse.sin_family = AF_INET;
    Adresse.sin_port = htons(static_cast<u_short>(PortLocal));
    Adresse.sin_addr.s_addr = htonl(MonRole == Role::Essai ? INADDR_LOOPBACK : INADDR_ANY);
    u_long NonBloquant = 1;
    if (Prise == INVALID_SOCKET || bind(Prise, reinterpret_cast<sockaddr*>(&Adresse), sizeof(Adresse)) != 0 ||
        ioctlsocket(Prise, FIONBIO, &NonBloquant) != 0)
    {
        Noter("coop: cannot bind UDP port %d (%d)\n", PortLocal, WSAGetLastError());
        return false;
    }
    // ignore ICMP port unreachable on Windows UDP socket
    BOOL Non = FALSE;
    DWORD Octets = 0;
    WSAIoctl(Prise, _WSAIOW(IOC_VENDOR, 12) /* SIO_UDP_CONNRESET */, &Non, sizeof(Non), nullptr, 0, &Octets, nullptr, nullptr);
    if (MonRole == Role::Essai)
    {
        for (int I = 0; I < static_cast<int>(Ports.size()); ++I)
            if (I != Moi)
                Pairs.push_back(Boucle(Ports[I]));
        Noter("coop: test instance %d, listening 127.0.0.1:%d, %u instances total, thread %lu\n", Moi, PortLocal,
              static_cast<unsigned>(Ports.size()), GetCurrentThreadId());
    }
    else if (MonRole == Role::Hote)
        Noter("coop: host listening on UDP port %d, waiting for client\n", PortLocal);
    else
    {
        sockaddr_in H;
        if (!ResoudreAdresse(AdresseHote, H))
        {
            Noter("coop: host address not found: %s\n", AdresseHote.c_str());
            return false;
        }
        Pairs.push_back(H);
        Noter("coop: client, host %s (%s)\n", AdresseHote.c_str(), TexteAdresse(H).c_str());
    }
    return true;
}

// à tous les pairs (UDP) ou à l'ami (Steam)
void EnvoyerOctets(const void* Donnees, int N)
{
    if (MonRole == Role::Steam)
    {
        EnvoyerSteam(Donnees, N);
        return;
    }
    for (const sockaddr_in& Vers : Pairs)
    {
        if (sendto(Prise, static_cast<const char*>(Donnees), N, 0, reinterpret_cast<const sockaddr*>(&Vers),
                   sizeof(Vers)) == N)
            ++Envoyes;
    }
}

bool LireBooleen(uintptr_t O, const char* Nom_)
{
    const uintptr_t D = Decalage(O, Nom_), Prop = Champ(Classe(O), Nom_);
    return D && Prop && (A<unsigned>(O + D) & A<unsigned>(Prop + OfsInner));
}

// --- arme et tirs du joueur local ------------------------------------------------------------------------------
// Arme en main droite : XPawn.CurrentRHWeapon (la gauche, CurrentLHWeapon, porte la vigueur). Son modèle vu de
// l'extérieur : XWeapon.ThirdPersonModelDefinitionArchetype (par ex. Arc_XPistol.Models_ThirdPerson.Pistol_TPModel),
// envoyé par empreinte de son chemin. Un tir : XWeapon.LastFiredTime qui change (vérifié à chaque image).
uint32_t ArmeLocale = 0;
uint16_t TirsLocaux = 0;
uintptr_t ArmeEnMain = 0;
float DernierTirLocal = -1;

float DegatsAmiLocaux = 0;  // tir allié : voir TirAllie
float ImpactLocal[3] = {0, 0, 0};  // dernière balle : voir Balle
int SectionImpactLocale = 0;
uint32_t ArmeGabaritLocale = 0;
void TirAllie(uintptr_t Pion, uintptr_t Arme);  // plus bas

void SuivreArmeLocale(uintptr_t Pion)
{
    const uintptr_t W = LireObjet(Pion, "CurrentRHWeapon");
    if (W != ArmeEnMain)
    {
        ArmeEnMain = W;
        const uintptr_t Modele = W ? LireObjet(W, "ThirdPersonModelDefinitionArchetype") : 0;
        // Nom court de l'archétype (Repeater_TPModel, Pistol_TPModel...) : stable d'une copie à l'autre, alors que le
        // chemin complet dépend de la chaîne d'outers (paquet/groupe), qui peut différer et faire rater la recherche
        // du modèle chez le partenaire (la marionnette gardait alors l'arme précédente : mitrailleuse vue en pistolet).
        ArmeLocale = Modele ? Empreinte(Nom(Modele)) : 0;
        const uintptr_t Gab = W ? LireObjet(W, "ObjectArchetype") : 0;
        ArmeGabaritLocale = Gab ? Empreinte(Chemin(Gab)) : 0;
        DernierTirLocal = W ? LireFloat(W, "LastFiredTime") : -1;
        Noter("coop: equipped weapon %s (3rd-person %s)\n", W ? Chemin(W).c_str() : "none",
              Modele ? Chemin(Modele).c_str() : "none");
        return;
    }
    if (!W)
        return;
    const float T = LireFloat(W, "LastFiredTime");
    if (T != DernierTirLocal && T > 0)
    {
        if (++TirsLocaux == 1)
            Noter("coop: first local shot (LastFiredTime %.2f)\n", T);
        TirAllie(Pion, W);
        if (const uintptr_t D = Decalage(W, "LastTraceShotEndLocation"))  // { LocalVector, SectionIndex }
        {
            memcpy(ImpactLocal, reinterpret_cast<void*>(W + D), sizeof(ImpactLocal));
            SectionImpactLocale = A<int32_t>(W + D + 12);
        }
    }
    DernierTirLocal = T;
}

// Tonique en main gauche (XPawn.CurrentLHWeapon) : son modèle à la première personne
// (FirstPersonModelDefinitionArchetype, par ex. Arc_XMesmerize.Models_FirstPerson.Plasmid_Enrage_FPModel), le seul
// qui porte les effets visuels (les modèles vus de l'extérieur n'ont plus que le son : leurs visuels étaient pour le
// mode coop coupé). Un lancer : LastFiredTime de la main gauche qui change.
uint32_t VigueurLocale = 0;
uint16_t LancersLocaux = 0;
uintptr_t VigueurEnMain = 0;
float DernierLancerLocal = -1;

void SuivreVigueurLocale(uintptr_t Pion)
{
    const uintptr_t W = LireObjet(Pion, "CurrentLHWeapon");
    if (W != VigueurEnMain)
    {
        VigueurEnMain = W;
        const uintptr_t Modele = W ? LireObjet(W, "FirstPersonModelDefinitionArchetype") : 0;
        VigueurLocale = Modele ? Empreinte(Chemin(Modele)) : 0;
        DernierLancerLocal = W ? LireFloat(W, "LastFiredTime") : -1;
        Noter("coop: equipped vigor %s (model %s)\n", W ? Chemin(W).c_str() : "none", Modele ? Chemin(Modele).c_str() : "none");
        return;
    }
    if (!W)
        return;
    const float T = LireFloat(W, "LastFiredTime");
    if (T != DernierLancerLocal && T > 0 && ++LancersLocaux == 1)
        Noter("coop: first local vigor cast (LastFiredTime %.2f)\n", T);
    DernierLancerLocal = T;
}

bool SurUnRail(uintptr_t Pion, double Maintenant);  // aérotram du joueur, plus bas

void Envoyer(uintptr_t Pion, double Maintenant)
{
    if (Maintenant - DernierEnvoi < PeriodeEnvoi)
        return;
    DernierEnvoi = Maintenant;
    const uintptr_t L = Decalage(Pion, "XPrivateLocalLocation"), R = Decalage(Pion, "XPrivateLocalRotation"),
                    S = Decalage(Pion, "XFloatingSectionIndex");
    if (!L || !R || !S)
        return;
    Paquet P{Magique, VersionPaquet, static_cast<uint32_t>(Moi), ++Sequence, Empreinte(NomDuMonde()), A<int32_t>(Pion + S)};
    memcpy(P.Position, reinterpret_cast<void*>(Pion + L), sizeof(P.Position));
    memcpy(P.Rotation, reinterpret_cast<void*>(Pion + R), sizeof(P.Rotation));
    // tangage du regard (celui du contrôleur ; le pion reste droit) : il oriente l'arme de la marionnette, qui, elle,
    // reste droite (Placer annule son tangage)
    if (const uintptr_t C = LireObjet(Pion, "Controller"))
        if (const uintptr_t RC = Decalage(C, "XPrivateLocalRotation"))
            P.Rotation[0] = A<int32_t>(C + RC);
    // Pieds plutôt que centre du cylindre : centre + Mesh.Translation du moment (accroupi, le centre descend et le
    // corps est remonté d'autant : les pieds restent au sol).
    if (const uintptr_t Maillage = LireObjet(Pion, "Mesh"))
        if (const uintptr_t T = Decalage(Maillage, "Translation"))
            P.Position[2] += A<float>(Maillage + T + 8);
    if (const uintptr_t Ph = Decalage(Pion, "Physics"))
        P.Etats |= A<uint8_t>(Pion + Ph) == 2 ? EnLAir : 0;  // PHYS_Falling : saut ou chute
    if (LireBooleen(Pion, "bIsCrouched"))
        P.Etats |= Accroupi;
    // copies de test : fichier rail.essai à côté de la DLL, comme si le joueur était sur un aérotram
    static double DernierEssaiRail = 0;
    static bool RailForce = false, MortForce = false;  // mort.essai : comme si le joueur était sur l'écran de mort
    if (MonRole == Role::Essai && Maintenant - DernierEssaiRail > 1.0)
    {
        DernierEssaiRail = Maintenant;
        RailForce = GetFileAttributesW((DossierDll() + L"rail.essai").c_str()) != INVALID_FILE_ATTRIBUTES;
        MortForce = GetFileAttributesW((DossierDll() + L"mort.essai").c_str()) != INVALID_FILE_ATTRIBUTES;
    }
    if (RailForce || SurUnRail(Pion, Maintenant))
        P.Etats |= SurRail;
    if (const uintptr_t V = Decalage(Pion, "XHealth"))
        P.Etats |= A<float>(Pion + V) <= 0 || MortForce ? JoueurMort : 0;
    if (SharedPauseActif)
        P.Etats |= PausePartagee;
    {
        static uintptr_t MondeSanteVu = 0;
        static float MaxVieLocale = 0.0f, MaxBouclierLocale = 0.0f;
        const uintptr_t W = Monde();
        if (W != MondeSanteVu || NomDuMonde() == "XEntry_P")
        {
            MondeSanteVu = W;
            MaxVieLocale = 0.0f;
            MaxBouclierLocale = 0.0f;
        }
        float VieLoc = 0.0f, BouclierLoc = 0.0f;
        if (const uintptr_t DV = Decalage(Pion, "XHealth"))
            VieLoc = (std::max)(0.0f, A<float>(Pion + DV));
        if (const uintptr_t DS = Decalage(Pion, "XShield"))
            BouclierLoc = (std::max)(0.0f, A<float>(Pion + DS));
        if (MaxVieLocale < 100.0f && VieLoc > 0.0f)
            MaxVieLocale = (std::max)(1600.0f, VieLoc);
        else if (VieLoc > MaxVieLocale)
            MaxVieLocale = VieLoc;
        if (BouclierLoc > MaxBouclierLocale)
            MaxBouclierLocale = BouclierLoc;
        P.Vie = MortForce ? 0.0f : VieLoc;
        P.VieMax = MaxVieLocale;
        P.Bouclier = BouclierLoc;
        P.BouclierMax = MaxBouclierLocale;
    }
    P.Arme = ArmeLocale;
    P.Tirs = TirsLocaux;
    P.Vigueur = VigueurLocale;
    P.Lancers = LancersLocaux;
    P.DegatsAmi = DegatsAmiLocaux;
    memcpy(P.Impact, ImpactLocal, sizeof(P.Impact));
    P.SectionImpact = SectionImpactLocale;
    P.ArmeGabarit = ArmeGabaritLocale;
    P.Session = MaSession;
    InitialiserNomLocal();
    memset(P.Nom, 0, sizeof(P.Nom));
    strncpy_s(P.Nom, MonNomJoueur, sizeof(P.Nom) - 1);
    P.TempsMs = TempsEnvoiMs(Maintenant);
    EnvoyerOctets(&P, sizeof(P));
}

bool Valide(const Paquet& P, int N)
{
    return N == sizeof(P) && P.Magique == Magique && P.Version == VersionPaquet && static_cast<int>(P.Copie) != Moi &&
           P.Session && PositionSaine(P.Position) && std::isfinite(P.DegatsAmi) && P.DegatsAmi >= 0 && P.DegatsAmi < 1e8f &&
           std::isfinite(P.Vie) && std::isfinite(P.VieMax) && std::isfinite(P.Bouclier) && std::isfinite(P.BouclierMax);
}

// Les compteurs d'un paquet d'ennemis valent pour une session de ce jeu-ci : ceux d'avant notre relance (le partenaire
// ne l'a pas encore vue) tueraient d'office les ennemis réapparus ici.
bool ValideEnnemis(const PaquetEnnemis& P, int N)
{
    return N >= static_cast<int>(offsetof(PaquetEnnemis, E)) && P.Magique == MagiqueEnnemis &&
           P.Version == VersionPaquet && static_cast<int>(P.Copie) != Moi && P.Nombre <= MaxEntrees &&
           N == static_cast<int>(offsetof(PaquetEnnemis, E) + P.Nombre * sizeof(EntreeEnnemi)) &&
           P.SessionPartenaire == MaSession;
}

void TraiterEnnemis(const PaquetEnnemis& P);
void TraiterProjectiles(const void* Donnees, int N, double Maintenant);
void TraiterEclats(const void* Donnees, int N, double Maintenant);
constexpr uint32_t MagiqueEclatsTete = 0x5A434942;  // « BICZ » (voir effets de zone des toniques)
void TraiterPositions(const void* Donnees, int N, double Maintenant);
constexpr uint32_t MagiquePositionsTete = 0x58434942;  // « BICX » (voir positions des ennemis)
constexpr uint32_t MagiqueProjectilesTete = 0x4A434942;  // « BICJ » (voir projectiles partagés)
constexpr uint32_t MagiqueTourellesTete = 0x54434942;  // « BICT » (voir tourelles)
void TraiterTourelles(const void* Donnees, int N, double Maintenant);
constexpr uint32_t MagiqueVigueursTete = 0x56434942;   // « BICV » (unlocked vigors sync)
void TraiterVigueurs(const void* Donnees, int N);
constexpr uint32_t MagiqueHistoireTete = 0x48434942;   // « BICH » (histoire : événements fiables)
constexpr uint32_t MagiqueEtatMondeTete = 0x4D434942;  // « BICM » (état du monde : portes, streaming, butin, triggers)
constexpr uint32_t MagiqueElizabethTete = 0x4C434942;  // « BICL » (shared Elizabeth position, velocity, actions)
void TraiterElizabeth(const void* Donnees, int N, double Maintenant);
namespace Histoire
{
void TraiterPaquetHistoire(const void* Donnees, int N);
void TraiterPaquetEtatMonde(const void* Donnees, int N);
}

// un paquet reçu (par UDP ou par Steam) : pose du partenaire, ou ennemis
void Traiter(const void* Donnees, int N, double Maintenant)
{
    // Magique, Version : en tête de tous nos paquets
    const uint32_t* Tete = static_cast<const uint32_t*>(Donnees);
    if (N >= static_cast<int>(2 * sizeof(uint32_t)) &&
        (Tete[0] == Magique || Tete[0] == MagiqueEnnemis || Tete[0] == MagiquePositionsTete ||
         Tete[0] == MagiqueProjectilesTete || Tete[0] == MagiqueEclatsTete || Tete[0] == MagiqueTourellesTete ||
         Tete[0] == MagiqueVigueursTete || Tete[0] == MagiqueHistoireTete || Tete[0] == MagiqueEtatMondeTete ||
         Tete[0] == MagiqueElizabethTete) &&
        Tete[1] != VersionPaquet)
    {
        if (VersionAutre != Tete[1])
            Noter("coop: partner is on a different mod version (packets v%u, local v%u): install the same version\n",
                  Tete[1], VersionPaquet);
        VersionAutre = Tete[1];
        HeureVersionAutre = Maintenant;
        ++Rejetes;
        return;
    }
    if (N >= static_cast<int>(sizeof(uint32_t)) && *static_cast<const uint32_t*>(Donnees) == MagiqueVigueursTete)
    {
        TraiterVigueurs(Donnees, N);
        return;
    }
    if (N >= static_cast<int>(sizeof(uint32_t)) && *static_cast<const uint32_t*>(Donnees) == MagiqueHistoireTete)
    {
        Histoire::TraiterPaquetHistoire(Donnees, N);
        return;
    }
    if (N >= static_cast<int>(sizeof(uint32_t)) && *static_cast<const uint32_t*>(Donnees) == MagiqueEtatMondeTete)
    {
        Histoire::TraiterPaquetEtatMonde(Donnees, N);
        return;
    }
    if (N >= static_cast<int>(sizeof(uint32_t)) && *static_cast<const uint32_t*>(Donnees) == MagiqueElizabethTete)
    {
        TraiterElizabeth(Donnees, N, Maintenant);
        return;
    }
    if (N >= static_cast<int>(sizeof(uint32_t)) && *static_cast<const uint32_t*>(Donnees) == MagiquePositionsTete)
    {
        TraiterPositions(Donnees, N, Maintenant);
        return;
    }
    if (N >= static_cast<int>(sizeof(uint32_t)) && *static_cast<const uint32_t*>(Donnees) == MagiqueTourellesTete)
    {
        TraiterTourelles(Donnees, N, Maintenant);
        return;
    }
    if (N >= static_cast<int>(sizeof(uint32_t)) && *static_cast<const uint32_t*>(Donnees) == MagiqueProjectilesTete)
    {
        TraiterProjectiles(Donnees, N, Maintenant);
        return;
    }
    if (N >= static_cast<int>(sizeof(uint32_t)) && *static_cast<const uint32_t*>(Donnees) == MagiqueEclatsTete)
    {
        TraiterEclats(Donnees, N, Maintenant);
        return;
    }
    if (N >= static_cast<int>(sizeof(uint32_t)) && *static_cast<const uint32_t*>(Donnees) == MagiqueEnnemis)
    {
        const auto& E = *static_cast<const PaquetEnnemis*>(Donnees);
        if (ValideEnnemis(E, N))
            TraiterEnnemis(E);
        else
            ++Rejetes;
        return;
    }
    const auto& P = *static_cast<const Paquet*>(Donnees);
    if (!Valide(P, N))
    {
        ++Rejetes;
        return;
    }
    if (Partenaire < 0)
    {
        Partenaire = static_cast<int>(P.Copie);
        Noter("coop: partner = peer %d\n", Partenaire);
    }
    if (static_cast<int>(P.Copie) == Partenaire && P.Session != SessionPartenaire)
    {
        if (SessionPartenaire)
        {
            Noter("coop: partner restarted their game (new session): resetting session state\n");
            NombreRecus = 0;
            Historique.clear();
            RelanceAPurger = true;
        }
        SessionPartenaire = P.Session;
    }
    if (static_cast<int>(P.Copie) != Partenaire || (NombreRecus && P.Sequence <= Apres.P.Sequence))
    {
        ++Rejetes;
        return;
    }
    if (P.Nom[0])
    {
        char BufNom[sizeof(P.Nom)];
        memcpy(BufNom, P.Nom, sizeof(BufNom));
        BufNom[sizeof(BufNom) - 1] = '\0';
        strncpy_s(NomPartenaire, BufNom, sizeof(NomPartenaire) - 1);
    }
    ViePartenaire = (std::max)(0.0f, P.Vie);
    VieMaxPartenaire = (std::max)(0.0f, P.VieMax);
    BouclierPartenaire = (std::max)(0.0f, P.Bouclier);
    BouclierMaxPartenaire = (std::max)(0.0f, P.BouclierMax);
    ++Recus;
    Avant = NombreRecus ? Apres : Recu{P, Maintenant};
    Apres = Recu{P, Maintenant};
    ++NombreRecus;
    Historique.push_back(Apres);
    while (Historique.size() > 64)
        Historique.pop_front();
    // écart d'horloge : le plus petit (réception - envoi) récent est le trajet le plus court ; la gigue est l'écart
    // entre ce minimum et le 90e centile
    std::vector<double> Ecarts;
    for (const Recu& R : Historique)
        Ecarts.push_back(R.Heure - Envoi(R.P));
    std::sort(Ecarts.begin(), Ecarts.end());
    EcartHorloge = Ecarts.front();
    Gigue = Ecarts[Ecarts.size() * 9 / 10] - Ecarts.front();
}

// --- réseau dégradé simulé (essais seulement, pas dans la version joueurs) ---------------------------------------
// reseau.essai à côté de la DLL : « perte=0.1 retard=0.15 gigue=0.05 rafale=3 » (proportion, secondes, paquets). Chaque
// paquet reçu est perdu avec la probabilité perte (une perte en entraîne en moyenne rafale - 1 autres, comme les
// pertes en rafale d'internet), sinon gardé jusqu'à son heure d'arrivée : retard + gigue × hasard (l'ordre peut
// changer). Relu toutes les 0,5 s : un essai peut couper le réseau (perte=1) puis le rendre en cours de partie.
#ifndef COOP_JOUEUR
struct
{
    double Perte = 0, Retard = 0, GigueSimulee = 0, Rafale = 1;
    bool Actif = false;
    double Lu = -10;
    std::string Texte;
} Degradation;
struct PaquetRetenu
{
    double Heure;
    std::vector<char> Octets;
};
std::vector<PaquetRetenu> Retenus;
uint32_t GraineReseau = 0x9E3779B9u;
unsigned PerdusSimules = 0, RetenusSimules = 0, RafaleEnCours = 0;
double DernierBilanReseau = 0;

double HasardReseau()
{
    GraineReseau ^= GraineReseau << 13;
    GraineReseau ^= GraineReseau >> 17;
    GraineReseau ^= GraineReseau << 5;
    return (GraineReseau >> 8) / 16777216.0;
}

void LireDegradation()
{
    const double T = GetTickCount64() / 1000.0;
    if (T - Degradation.Lu < 0.5)
        return;
    Degradation.Lu = T;
    std::string Texte;
    if (FILE* F = _wfopen((DossierDll() + L"reseau.essai").c_str(), L"rb"))
    {
        char B[256] = {};
        Texte.assign(B, fread(B, 1, sizeof(B) - 1, F));
        fclose(F);
    }
    if (Texte == Degradation.Texte)
        return;
    Degradation.Texte = Texte;
    auto Valeur = [&Texte](const char* Cle, double Defaut) {
        const size_t P = Texte.find(Cle);
        return P == std::string::npos ? Defaut : atof(Texte.c_str() + P + strlen(Cle));
    };
    Degradation.Perte = (std::min)(1.0, (std::max)(0.0, Valeur("perte=", 0)));
    Degradation.Retard = (std::max)(0.0, Valeur("retard=", 0));
    Degradation.GigueSimulee = (std::max)(0.0, Valeur("gigue=", 0));
    Degradation.Rafale = (std::max)(1.0, Valeur("rafale=", 1));
    Degradation.Actif = !Texte.empty();
    Noter("coop: net sim: %s (loss %.0f %%, burst %.1f, delay %.0f ms, jitter %.0f ms)\n",
          Degradation.Actif ? "active" : "off", Degradation.Perte * 100, Degradation.Rafale,
          Degradation.Retard * 1000, Degradation.GigueSimulee * 1000);
}
#endif

void Traiter(const void* Donnees, int N, double Maintenant);

// un paquet reçu passe ici avant Traiter : tel quel, ou retenu / perdu par le réseau simulé
void Livrer(const void* Donnees, int N, double Maintenant)
{
#ifndef COOP_JOUEUR
    if (Degradation.Actif)
    {
        // pertes en rafale : une perte ouvre une rafale de longueur moyenne Rafale ; la probabilité d'en ouvrir une est
        // réglée pour que la proportion totale perdue reste Perte
        bool Perdu = false;
        if (RafaleEnCours)
        {
            --RafaleEnCours;
            Perdu = true;
        }
        else if (Degradation.Perte >= 1 ||
                 HasardReseau() < Degradation.Perte / (Degradation.Rafale * (1 - Degradation.Perte) + Degradation.Perte))
        {
            Perdu = true;
            const double Suite = Degradation.Rafale - 1;  // pertes de plus en moyenne, tirées une à une
            while (HasardReseau() < Suite / (Suite + 1) && RafaleEnCours < 100)
                ++RafaleEnCours;
        }
        if (Perdu)
        {
            ++PerdusSimules;
            return;
        }
        const double Arrivee = Maintenant + Degradation.Retard + Degradation.GigueSimulee * HasardReseau();
        Retenus.push_back({Arrivee, std::vector<char>(static_cast<const char*>(Donnees),
                                                      static_cast<const char*>(Donnees) + N)});
        ++RetenusSimules;
        return;
    }
#endif
    Traiter(Donnees, N, Maintenant);
}

// les paquets retenus dont l'heure est venue, dans l'ordre de leur heure d'arrivée
void LivrerRetenus(double Maintenant)
{
#ifndef COOP_JOUEUR
    LireDegradation();
    if (!Retenus.empty())
    {
        std::stable_sort(Retenus.begin(), Retenus.end(),
                         [](const PaquetRetenu& A, const PaquetRetenu& B) { return A.Heure < B.Heure; });
        size_t K = 0;
        // réseau rendu (fichier retiré) : tout ce qui est retenu arrive maintenant
        while (K < Retenus.size() && (!Degradation.Actif || Retenus[K].Heure <= Maintenant))
        {
            alignas(4) char Copie[TailleMaxPaquet];
            const size_t N = (std::min)(Retenus[K].Octets.size(), sizeof(Copie));
            memcpy(Copie, Retenus[K].Octets.data(), N);
            Traiter(Copie, static_cast<int>(N), Maintenant);
            ++K;
        }
        Retenus.erase(Retenus.begin(), Retenus.begin() + static_cast<ptrdiff_t>(K));
    }
    if (Degradation.Actif && Maintenant - DernierBilanReseau >= 5)
    {
        DernierBilanReseau = Maintenant;
        Noter("coop: net sim 5s: %u dropped, %u delayed, %u in-flight\n", PerdusSimules, RetenusSimules,
              static_cast<unsigned>(Retenus.size()));
        PerdusSimules = RetenusSimules = 0;
    }
#endif
}

void RecevoirSteam(double Maintenant);

void Recevoir(double Maintenant)
{
    LivrerRetenus(Maintenant);
    if (MonRole == Role::Steam)
    {
        RecevoirSteam(Maintenant);
        return;
    }
    alignas(4) char Tampon[TailleMaxPaquet];
    for (;;)
    {
        sockaddr_in De{};
        int Taille = sizeof(De);
        const int N = recvfrom(Prise, Tampon, sizeof(Tampon), 0, reinterpret_cast<sockaddr*>(&De), &Taille);
        if (N <= 0)
            break;
        // l'hôte répond à l'adresse du client (son NAT laisse passer la réponse) ; elle peut changer en route
        if (MonRole == Role::Hote && Valide(*reinterpret_cast<const Paquet*>(Tampon), N) &&
            (Pairs.empty() || Pairs[0].sin_addr.s_addr != De.sin_addr.s_addr || Pairs[0].sin_port != De.sin_port))
        {
            Pairs.assign(1, De);
            Noter("coop: client connected from %s\n", TexteAdresse(De).c_str());
        }
        Livrer(Tampon, N, Maintenant);
    }
}

// --- transport Steam (role=steam) : réseau P2P de Steam, par l'API plate de steam_api.dll -------------------
// Chacun indique le SteamID64 de l'autre (ami=) ; Steam relaie les paquets, sans port à ouvrir ni VPN.
// Les sessions sont acceptées sans rappel Steam : AcceptP2PSessionWithUser(ami) chaque seconde.
using FnInterface = void*(__cdecl*)();
using FnGetSteamID = uint64_t(__cdecl*)(void*);
using FnSend = bool(__cdecl*)(void*, uint64_t, const void*, uint32_t, int, int);
using FnAvailable = bool(__cdecl*)(void*, uint32_t*, int);
using FnRead = bool(__cdecl*)(void*, void*, uint32_t, uint32_t*, uint64_t*, int);
using FnAccept = bool(__cdecl*)(void*, uint64_t);
using FnRelay = bool(__cdecl*)(void*, bool);
struct
{
    void* Reseau = nullptr;
    FnSend Envoyer = nullptr;
    FnAvailable Disponible = nullptr;
    FnRead Lire = nullptr;
    FnAccept Accepter = nullptr;
} Steam;
uint64_t MonSteamID = 0, Ami = 0;
double DerniereAcceptation = 0;

bool DemarrerSteam()
{
    const HMODULE S = GetModuleHandleW(L"steam_api.dll");
    auto F = [S](const char* N) { return S ? GetProcAddress(S, N) : nullptr; };
    const auto Reseau = reinterpret_cast<FnInterface>(F("SteamAPI_SteamNetworking_v006"));
    const auto Utilisateur = reinterpret_cast<FnInterface>(F("SteamAPI_SteamUser_v020"));
    const auto GetSteamID = reinterpret_cast<FnGetSteamID>(F("SteamAPI_ISteamUser_GetSteamID"));
    const auto Relais = reinterpret_cast<FnRelay>(F("SteamAPI_ISteamNetworking_AllowP2PPacketRelay"));
    Steam.Envoyer = reinterpret_cast<FnSend>(F("SteamAPI_ISteamNetworking_SendP2PPacket"));
    Steam.Disponible = reinterpret_cast<FnAvailable>(F("SteamAPI_ISteamNetworking_IsP2PPacketAvailable"));
    Steam.Lire = reinterpret_cast<FnRead>(F("SteamAPI_ISteamNetworking_ReadP2PPacket"));
    Steam.Accepter = reinterpret_cast<FnAccept>(F("SteamAPI_ISteamNetworking_AcceptP2PSessionWithUser"));
    if (!Reseau || !Utilisateur || !GetSteamID || !Relais || !Steam.Envoyer || !Steam.Disponible || !Steam.Lire ||
        !Steam.Accepter)
    {
        Noter("coop: steam_api.dll missing expected flat API\n");
        return false;
    }
    void* U = Utilisateur();
    Steam.Reseau = Reseau();
    if (!U || !Steam.Reseau)
    {
        Noter("coop: Steam interfaces unavailable (is Steam running?)\n");
        return false;
    }
    MonSteamID = GetSteamID(U);
    Relais(Steam.Reseau, true);
    if (Moi < 0)
        Moi = MonSteamID < Ami ? 0 : 1;
    Noter("coop: Steam P2P, my SteamID64 %llu, friend %llu, peer %d\n", MonSteamID, Ami, Moi);
    if (MonSteamID == Ami)
        Noter("coop: warning, friend equals my own SteamID64 (Steam will not relay self-packets)\n");
    return true;
}

void EnvoyerSteam(const void* Donnees, int N)
{
    if (Steam.Envoyer(Steam.Reseau, Ami, Donnees, static_cast<uint32_t>(N), 0 /* k_EP2PSendUnreliable */, 0))
        ++Envoyes;
}

void RecevoirSteam(double Maintenant)
{
    if (Maintenant - DerniereAcceptation >= 1.0)
    {
        DerniereAcceptation = Maintenant;
        Steam.Accepter(Steam.Reseau, Ami);
    }
    uint32_t Taille = 0;
    std::vector<unsigned char> Tampon;
    for (int K = 0; K < 256 && Steam.Disponible(Steam.Reseau, &Taille, 0); ++K)
    {
        Tampon.resize(Taille ? Taille : 1);  // tout paquet est lu, même trop gros, pour ne pas bloquer la file
        uint32_t Lu = 0;
        uint64_t De = 0;
        if (!Steam.Lire(Steam.Reseau, Tampon.data(), static_cast<uint32_t>(Tampon.size()), &Lu, &De, 0))
            break;
        if (De != Ami || Lu > TailleMaxPaquet)
        {
            ++Rejetes;
            continue;
        }
        alignas(4) char Copie[TailleMaxPaquet];
        memcpy(Copie, Tampon.data(), Lu);
        Livrer(Copie, static_cast<int>(Lu), Maintenant);
    }
}

int AngleProche(int De, int Vers, double T)
{
    int D = (Vers - De) & 0xffff;
    if (D > 0x8000)
        D -= 0x10000;
    return De + static_cast<int>(std::lround(D * T));
}

// --- animation : attente / marche / course ----------------------------------------------------------------
// L'arbre du figurant (GenMale_AnimTrees.Idle_Base_AT) a deux nœuds AnimNodeMorphemeSequence. On y joue les
// séquences du jeu de locomotion des hommes (GenMale_UA_Locomotion_AnimSet), greffé au tableau AnimSets du
// composant à la création (allocateur du moteur). Ce jeu n'est chargé que là où des passants marchent (Columbia,
// pas le phare) : sans lui, la marionnette reste en attente.
uintptr_t ResoudreVite(const std::string& Texte);  // voir la fin du fichier : chemins en cache
const char* const JeuLocomotion = "GenMale_Unarmed_Animations.GenMale_UA_Locomotion_AnimSet";
// Arme en main : locomotion des soldats, arme tenue prête (chargées là où il y en a, la gare par exemple). Les noms se
// répètent d'un jeu à l'autre (IdleBase_untitled dans les trois) ; le moteur prend le jeu le plus récent du tableau
// AnimSets. On range donc, à chaque changement d'arme : sans arme [UA] ; arme à deux mains [UA, MG] ; pistolet
// [UA, MG, PI] (le pistolet n'a ni marche ni course avant : WalkFwd vient de MG, la course est runFwd_AlternateA) ;
// fusil à pompe [UA, MG, SG] (les PNJ à fusil à pompe n'ont que leur attente et leur visée : marche et course MG).
enum class Tenue { SansArme, DeuxMains, Pistolet, FusilAPompe };
const char* const JeuDeuxMains = "GenMale_MachineGun_Animations.GenMale_MG_Locomotion_AnimSet";
const char* const JeuPistolet = "GenMale_Pistol_Animations.GenMale_PI_Locomotion_AnimSet";
const char* const JeuFusilAPompe = "GenMale_Shotgun_Animations.GenMale_SG_Locomotion_AnimSet";
const char* const ArmeFusilAPompe = "GenMale_Shotgun_Animations.GenMale_SG_Weapon_AnimSet";
// poses de visée (AimPoses_untitled) et tir, rangées après la locomotion de la même arme
const char* const ArmeDeuxMains = "GenMale_MachineGun_Animations.GenMale_MG_Weapon_AnimSet";
const char* const ArmePistolet = "GenMale_Pistol_Animations.GenMale_PI_Weapon_AnimSet";
// accroupi (CrouchIdle, CrouchWalkFwd / Bwd) : sans arme, et MG pour les armes (le pistolet n'en a pas)
const char* const AccroupiSansArme = "GenMale_Unarmed_Animations.GenMale_UA_Crouch_AnimSet";
// Aérotram : les PNJ (policiers des rails) suspendus au crochet ; chargé avec les niveaux à rails (TWN, ...). On en joue
// la pose arrêtée (Tbar_StoppedIdle) : les poses de course (TBar_Additive*RidingIdle) sont additives, et l'arbre de la
// marionnette n'a pas de nœud pour les ajouter.
const char* const JeuRail = "GenMale_Unarmed_Animations.GenMale_UA_SkyLine_AnimSet";
const char* const SequenceRail = "Tbar_StoppedIdle_untitled";
bool RailGreffe = false;  // jeu de l'aérotram greffé sur le composant de la marionnette
const char* const AccroupiArme = "GenMale_MachineGun_Animations.GenMale_MG_Crouch_AnimSet";
const char* const SequencesTenue[4][3] = {{"IdleBase_untitled", "WalkFwd_untitled", "RunFwd_untitled"},
                                          {"IdleBase_untitled", "WalkFwd_untitled", "RunFwd_untitled"},
                                          {"IdleBase_untitled", "WalkFwd_untitled", "runFwd_AlternateA_untitled"},
                                          {"IdleBase_untitled", "WalkFwd_untitled", "RunFwd_untitled"}};
Tenue TenueVoulue = Tenue::SansArme, TenueJouee = Tenue::SansArme;
const float VitesseReference[3] = {1.0f, 210.0f, 691.0f};  // unités/s à vitesse 1 : WalkFwd, RunFwd (mesuré)
const float VitesseAccroupi = 150.0f;                      // CrouchWalkFwd (estimé)
const char* SequenceJouee = nullptr;  // séquence en cours sur les nœuds de la marionnette (nullptr : à rejouer)
// Fondu entre animations. L'arbre du figurant : AnimNodeBlendPerBone « IsTalking », enfant 1 « Idle » (tout le corps),
// enfant 2 « Talking » (quelques os, pour parler). On met ses 90 poids par os à 1 : l'enfant 2 couvre tout le corps,
// et chaque nouvelle séquence part sur l'enfant inactif, le nœud y passe en BlendTime (SetBlendTarget). Avant,
// SetAnim changeait la pose d'un coup sur les deux nœuds.
uintptr_t NoeudMelange = 0, NoeudsEnfants[2] = {0, 0};
int EnfantActif = 0;
bool SigneJoue = false;
std::vector<uintptr_t> NoeudsAnim;
uintptr_t OfsRate = 0;
int EtatAnim = -1;
bool Locomotion = false;
double VitesseLissee = 0, DernierRate = 0;
float CapMarche = 0;  // lacet (degrés UE3 65536) dans le sens du déplacement
// Sens de la marche par rapport au regard : 0 en avant (le corps suit la marche), 1 en arrière (le corps regarde, la
// marche est jouée à reculons), 2 de côté (le corps se tourne de 45° vers le pas : les hommes du jeu n'ont pas de
// pas chassé). Les jeux sans arme n'ont que des marches avant ; MG a WalkBwd / RunBwd.
int SensMarche = 0, CoteMarche = 1;
double DebutAir = -1;       // heure d'envoi du premier paquet « en l'air » d'affilée
int Trot = 0;               // 0 : non ; 1 : course seule (fondu d'entrée) ; 2 : course (EnfantActif) + marche (l'autre)
double DebutTrot = 0;
float PartCourse = 0.5f, PartJouee = -1;  // part de la course dans le trot : voulue, et dernière envoyée au mélange
unsigned ChangementsAnim = 0;             // séquences lancées (bilan)
// À l'arrêt, arme en main : pose de visée des PNJ (AimPoses_untitled de la tenue : planche de poses, haut à 1/30 s,
// milieu à 4/30, bas à 7/30), figée ; un enfant au milieu, l'autre en haut ou en bas, mélangés selon le tangage du
// regard. Les tirs des PNJ (Fire_untitled) sont additifs et cet arbre n'a pas de nœud pour les ajouter : la visée et
// le recul de l'arme en tiennent lieu. Avant, seulement 1,2 s après un tir : la marionnette ne suivait pas la visée du
// partenaire entre deux tirs.
const char* const SequenceVisee = "AimPoses_untitled";
bool EnVisee = false;
float PoidsVisee = -1;
int LigneVisee = 0;     // 1 : pose extrême en haut ; -1 : en bas ; 0 : pas encore posée (fondu d'entrée)
int MilieuVisee = 0;    // enfant (0 ou 1) qui tient la pose du milieu
double DebutVisee = 0;  // début du fondu d'entrée (de la locomotion vers la pose du milieu)
constexpr double FonduVisee = 0.2;
std::unordered_map<uintptr_t, float> DureesSequences;
bool ObjetToujoursLa(uintptr_t O);  // plus bas

// durée (s) de la séquence jouée par un nœud (AnimNodeSequence.AnimSeq.SequenceLength)
float DureeSequence(uintptr_t Noeud)
{
    if (!ObjetToujoursLa(Noeud))
        return 1.0f;
    const uintptr_t Seq = LireObjet(Noeud, "AnimSeq");
    if (!Seq || !ObjetToujoursLa(Seq))
        return 1.0f;
    const auto I = DureesSequences.find(Seq);
    if (I != DureesSequences.end())
        return I->second;
    const float L = LireFloat(Seq, "SequenceLength");
    return DureesSequences[Seq] = L > 0.05f ? L : 1.0f;
}

struct TableauObjets
{
    uintptr_t* Data;
    int Num;
    int Max;
};
struct TableauFlottants
{
    float* Data;
    int Num;
    int Max;
};

bool GrefferJeuAnimations(uintptr_t Composant, uintptr_t Jeu)
{
    if (!ObjetToujoursLa(Composant) || !ObjetToujoursLa(Jeu) || !EstA(Jeu, "AnimSet"))
        return false;
    const uintptr_t D = Decalage(Composant, "AnimSets");
    if (!D)
        return false;
    TableauObjets& T = A<TableauObjets>(Composant + D);
    if (T.Num < 0 || T.Max < T.Num || (T.Num > 0 && !T.Data))
        return false;
    for (int I = 0; I < T.Num; ++I)
        if (T.Data[I] == Jeu)
            return true;
    if (T.Num >= T.Max)
    {
        const int Max = T.Num + 4;
        auto* Data = static_cast<uintptr_t*>(ReallocMoteur(T.Data, static_cast<unsigned>(Max * sizeof(uintptr_t)), 8));
        if (!Data)
            return false;
        T.Data = Data;
        T.Max = Max;
    }
    T.Data[T.Num++] = Jeu;
    return true;
}

// range les jeux de la tenue à la fin du tableau AnimSets (les autres jeux du composant restent devant)
bool RangerJeux(uintptr_t Composant, Tenue T)
{
    const uintptr_t D = Decalage(Composant, "AnimSets");
    if (!D)
        return false;
    // dans l'ordre : sans arme (locomotion, accroupi), deux mains (locomotion, visée, accroupi), pistolet, fusil à pompe
    const uintptr_t Jeux[9] = {ResoudreVite(JeuLocomotion), ResoudreVite(AccroupiSansArme), ResoudreVite(JeuDeuxMains),
                               ResoudreVite(ArmeDeuxMains), ResoudreVite(AccroupiArme), ResoudreVite(JeuPistolet),
                               ResoudreVite(ArmePistolet),  ResoudreVite(JeuFusilAPompe), ResoudreVite(ArmeFusilAPompe)};
    TableauObjets& Tab = A<TableauObjets>(Composant + D);
    int N = 0;
    for (int I = 0; I < Tab.Num; ++I)
        if (std::find(std::begin(Jeux), std::end(Jeux), Tab.Data[I]) == std::end(Jeux))
            Tab.Data[N++] = Tab.Data[I];
    Tab.Num = N;
    const int Combien = T == Tenue::SansArme ? 2 : 5;
    bool Tout = true;
    for (int K = 0; K < Combien; ++K)
        Tout = (Jeux[K] && GrefferJeuAnimations(Composant, Jeux[K])) && Tout;
    // jeux propres à l'arme, après ceux des deux mains (le moteur prend le plus récent)
    for (int K = T == Tenue::Pistolet ? 5 : (T == Tenue::FusilAPompe ? 7 : 9), Fin = K + 2; K < Fin && K < 9; ++K)
        Tout = (Jeux[K] && GrefferJeuAnimations(Composant, Jeux[K])) && Tout;
    return Tout;
}

void MettreBooleen(uintptr_t O, const char* Nom_, bool Valeur);  // voir plus bas


// Garde des balayages de GObjects : un objet en cours de création ou de destruction peut y avoir une classe fausse
// (0xCCCCCCCC, 0xFFFFFFFF relevés le 2026-11-11 dans la série d'essais, après un tonique mis en main pour la première
// fois) ; lire son nom (EstA, Nom(Classe(O))) plantait à chaque balayage : trois exceptions du tick, module éteint.
// On saute tout objet dont l'indice propre (+4) ne le désigne pas, ou dont la classe n'est pas elle-même un objet vivant
// de GObjects. Relevé suivant (série du 2026-11-11, après Charge mis en main) : plusieurs entrées de GObjects pointaient
// sur de la mémoire qui n'était plus un objet (flottants à la place des champs), pendant plus de 90 s.
bool ObjetToujoursLa(uintptr_t O);  // plus bas

// adresse plausible d'un objet (exe « large address aware » : objets vus au-delà de 0x80000000) ; lue seulement si oui,
// sinon chaque entrée abîmée levait une exception (rattrapée, mais notée dans plantage.log, qui s'arrête à 8 entrées)
inline bool AdressePlausible(uintptr_t O)
{
    return O >= 0x10000 && O < 0xFFFE0000 && !(O & 3);
}

// objets mis en racine par le préchargement de Booker : adresse -> (indice, classe et nom complet), pour savoir si une
// entrée de GObjects abîmée en vient
std::unordered_map<uintptr_t, std::pair<int, std::string>> ObjetsGardes;

bool ClasseSaine(uintptr_t O)
{
    if (ObjetToujoursLa(O) && ObjetToujoursLa(Classe(O)))
        return true;
    static uintptr_t DejaVu = 0;
    static int Notes = 0;
    if (O != DejaVu && Notes < 5)
    {
        DejaVu = O;
        ++Notes;
        MEMORY_BASIC_INFORMATION M = {};
        const bool Lisible = VirtualQuery(reinterpret_cast<void*>(O), &M, sizeof(M)) && M.State == MEM_COMMIT &&
                             (M.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE)) &&
                             !(M.Protect & PAGE_GUARD);
        if (Lisible)
            Noter("coop: skipped corrupt GObjects entry %p (idx %d, class %p, outer %p, flags %08x; "
                  "%08x %08x %08x %08x)\n",
                  reinterpret_cast<void*>(O), A<int>(O + 4), reinterpret_cast<void*>(Classe(O)),
                  reinterpret_cast<void*>(A<uintptr_t>(O + OfsOuter)), A<unsigned>(O + 0x08),  // drapeaux (OfsDrapeaux, plus bas)
                  A<unsigned>(O), A<unsigned>(O + 0x0c), A<unsigned>(O + 0x10), A<unsigned>(O + 0x14));
        else
            Noter("coop: skipped unreadable GObjects entry %p (state %lx)\n", reinterpret_cast<void*>(O), M.State);
        // vient-elle du préchargement de Booker (objets mis en racine) ? sinon, l'objet gardé le plus proche en mémoire
        const auto G = ObjetsGardes.find(O);
        if (G != ObjetsGardes.end())
            Noter("coop:   kept by preload: index %d, %s\n", G->second.first, G->second.second.c_str());
        else
        {
            uintptr_t Proche = 0;
            for (const auto& [Adresse, Info] : ObjetsGardes)
                if (!Proche || (Adresse > O ? Adresse - O : O - Adresse) < (Proche > O ? Proche - O : O - Proche))
                    Proche = Adresse;
            if (Proche)
                Noter("coop:   not kept by preload (%u kept; closest %p, index %d, %s)\n",
                      static_cast<unsigned>(ObjetsGardes.size()), reinterpret_cast<void*>(Proche),
                      ObjetsGardes[Proche].first, ObjetsGardes[Proche].second.c_str());
            else
                Noter("coop:   no preloaded objects kept\n");
        }
    }
    return false;
}

void PreparerAnimation(uintptr_t M)
{
    NoeudsAnim.clear();
    EtatAnim = -1;
    SequenceJouee = nullptr;
    VitesseLissee = 0;
    TenueJouee = Tenue::SansArme;  // composant neuf : seule la locomotion sans arme est greffée
    RailGreffe = false;
    const uintptr_t Composant = LireObjet(M, "SkeletalMeshComponent");
    const uintptr_t Arbre = Composant ? LireObjet(Composant, "Animations") : 0;
    if (!Arbre)
        return;
    for (int I = 0, N = NombreObjets(); I < N; ++I)
    {
        const uintptr_t O = ObjetNumero(I);
        if (O && !ClasseSaine(O))
            continue;
        if (O && A<uintptr_t>(O + OfsOuter) == Arbre && EstA(O, "AnimNodeSequence"))
        {
            // Les marches des hommes du jeu portent leur propre déplacement (root motion) : le corps partait jusqu'à
            // 418 unités devant la marionnette, puis revenait d'un coup quand la séquence repartait (les
            // « téléportations » vues en jouant). C'est la pose reçue qui déplace la marionnette : translation de la
            // racine annulée (le bassin reste à 0 à 7 unités de l'acteur, son balancement).
            MettreBooleen(O, "bZeroRootTranslation", true);
            NoeudsAnim.push_back(O);
        }
    }
    OfsRate = NoeudsAnim.empty() ? 0 : Decalage(NoeudsAnim[0], "Rate");
    NoeudMelange = NoeudsEnfants[0] = NoeudsEnfants[1] = 0;
    EnfantActif = 0;
    Trot = 0;
    for (const uintptr_t N : NoeudsAnim)
    {
        const std::string Nom_ = TexteFName(N + Decalage(N, "NodeName"));
        if (Nom_ == "Idle")
            NoeudsEnfants[0] = N;
        else if (Nom_ == "Talking")
            NoeudsEnfants[1] = N;
    }
    for (int I = 0, N = NombreObjets(); I < N && NoeudsEnfants[0] && NoeudsEnfants[1]; ++I)
    {
        const uintptr_t O = ObjetNumero(I);
        if (O && !ClasseSaine(O))
            continue;
        if (O && A<uintptr_t>(O + OfsOuter) == Arbre && EstA(O, "AnimNodeBlendPerBone"))
        {
            if (const uintptr_t D = Decalage(O, "Child2PerBoneWeight"))
            {
                const TableauFlottants& Poids = A<TableauFlottants>(O + D);
                for (int K = 0; K < Poids.Num; ++K)
                    Poids.Data[K] = 1.0f;
                NoeudMelange = Poids.Num > 0 ? O : 0;
            }
            break;
        }
    }
    Locomotion = GrefferJeuAnimations(Composant, ResoudreVite(JeuLocomotion));
    GrefferJeuAnimations(Composant, ResoudreVite(AccroupiSansArme));
    Noter("coop: animation: %u nodes, locomotion %s\n", static_cast<unsigned>(NoeudsAnim.size()),
          Locomotion ? "grafted" : "not yet loaded (waiting for AnimSet)");
}

// arme en main, à l'arrêt et debout (EtatAnim à jour) : pose de visée
bool VeutViser(const Paquet& P1)
{
    return TenueJouee != Tenue::SansArme && TenueVoulue == TenueJouee && EtatAnim == 0 && NoeudMelange &&
           NoeudsEnfants[0] && NoeudsEnfants[1] && !(P1.Etats & (EnLAir | Accroupi | SurRail));
}

void Animer(const Paquet& P0, const Paquet& P1, double Duree)
{
    if (NoeudsAnim.empty() || !Locomotion)
        return;
    double V = 0;
    if (Duree > 0.001 && P0.Section == P1.Section)
    {
        const double DX = P1.Position[0] - P0.Position[0], DY = P1.Position[1] - P0.Position[1];
        V = std::sqrt(DX * DX + DY * DY) / Duree;
        if (V > 40)
            CapMarche = static_cast<float>(std::atan2(DY, DX) * 32768.0 / 3.14159265358979323846);
    }
    VitesseLissee = VitesseLissee * 0.8 + V * 0.2;
    // Marche jusqu'au sprint, course au-delà (hystérésis : on ne change d'état qu'avec une marge). Le joueur va à
    // 480-680 unités/s en temps normal, ~1 000 en sprint ; vitesses propres mesurées (déplacement de la racine joué sur
    // place) : WalkFwd 210, RunFwd 691, SprintFwd 1 006. Le joueur trouvait que RunFwd, au pas normal, faisait course :
    // marche accélérée (au plus x2,4, les pieds glissent un peu) au pas normal, RunFwd en sprint.
    int Etat = EtatAnim < 0 ? 0 : EtatAnim;
    if (!Locomotion)
        Etat = 0;
    else if (Etat == 0 && VitesseLissee > 45)
        Etat = 1;
    else if (Etat == 1 && VitesseLissee < 25)
        Etat = 0;
    else if (Etat == 1 && VitesseLissee > 850)
        Etat = 2;
    else if (Etat == 2 && VitesseLissee < 780)
        Etat = 1;
    float Rate = 1.0f;
    if (Etat > 0)
    {
        Rate = static_cast<float>(VitesseLissee / VitesseReference[Etat]);
        Rate = std::clamp(Rate, 0.6f, Etat == 1 ? 2.4f : 1.8f);
        // angle entre la marche et le regard (avec 10° de marge pour ne pas osciller aux frontières)
        const double Rel = std::remainder((CapMarche - P1.Rotation[1]) * 360.0 / 65536.0, 360.0);
        const double A = std::fabs(Rel);
        const int Avant_ = SensMarche;
        SensMarche = A >= (Avant_ == 1 ? 110 : 130) ? 1 : (A > (Avant_ == 0 ? 70 : 50) ? 2 : 0);
        CoteMarche = Rel > 0 ? 1 : -1;
    }
    else
        SensMarche = 0;
    EtatAnim = Etat;
    if (VeutViser(P1))
        return;  // pose de visée (voir Viser), pas d'attente
    if (EnVisee)
    {
        // en marche : la locomotion reprend en fondu, sur le nœud de la pose extrême (celui qui pèse le moins)
        EnVisee = false;
        EnfantActif = MilieuVisee;
        SequenceJouee = SequenceVisee;
        Trot = 0;
    }
    // l'arme a changé : jeux rangés pour la nouvelle tenue, séquence rejouée
    if (TenueVoulue != TenueJouee && Locomotion)
        if (const uintptr_t Composant = LireObjet(Marionnette, "SkeletalMeshComponent"))
        {
            const bool Complet = RangerJeux(Composant, TenueVoulue);
            Noter("coop: animation: stance %s%s\n",
                  TenueVoulue == Tenue::SansArme      ? "unarmed"
                  : TenueVoulue == Tenue::Pistolet    ? "pistol"
                  : TenueVoulue == Tenue::FusilAPompe ? "shotgun"
                                                      : "two-handed",
                  Complet ? "" : " (some AnimSets not loaded yet)");
            TenueJouee = TenueVoulue;
            SequenceJouee = nullptr;
        }
    // Séquence : en l'air (saut, chute), atterrissage, accroupi, debout. « En l'air » seulement après 0,15 s : en
    // descendant une marche ou une pente, le pion passe quelques images en chute, et la chute rejouée par à-coups
    // cassait la marche.
    const bool AirRecu = (P1.Etats & EnLAir) != 0, Bas = (P1.Etats & Accroupi) != 0;
    if (!AirRecu)
        DebutAir = -1;
    else if (DebutAir < 0)
        DebutAir = Envoi(P1);
    const bool Air = AirRecu && Envoi(P1) - DebutAir >= 0.15;
    // sur l'aérotram : pose suspendue des PNJ (jeu greffé au premier passage, s'il est chargé ici)
    bool Rail = (P1.Etats & SurRail) != 0;
    if (Rail && !RailGreffe)
        if (const uintptr_t Composant = LireObjet(Marionnette, "SkeletalMeshComponent"))
        {
            RailGreffe = GrefferJeuAnimations(Composant, ResoudreVite(JeuRail));
            Noter("coop: animation: Sky-Line %s\n", RailGreffe ? "grafted" : "not loaded (using falling pose)");
        }
    Rail = Rail && RailGreffe;
    // Pas d'animation d'atterrissage : LandLight, avec la translation de la racine annulée (bZeroRootTranslation),
    // écrasait le corps au sol (« un truc chelou » à l'atterrissage sur place). Le fondu de la chute vers la
    // séquence suivante suffit.
    const char* Sequence = SequencesTenue[static_cast<int>(TenueJouee)][Etat];
    const char* Marche = nullptr;  // trot : marche mélangée à la course (Sequence), voir plus bas
    if (Rail)
    {
        Sequence = SequenceRail;
        Rate = 1.0f;
    }
    else if (Air || (P1.Etats & SurRail))
    {
        Sequence = "Falling_untitled";
        Rate = 1.0f;
    }
    else if (Bas)
    {
        Sequence = Etat == 0 ? "CrouchIdle_untitled" : (SensMarche == 1 ? "CrouchWalkBwd_untitled" : "CrouchWalkFwd_untitled");
        Rate = Etat == 0 ? 1.0f : std::clamp(static_cast<float>(VitesseLissee / VitesseAccroupi), 0.6f, 2.0f);
    }
    else if (Etat > 0 && SensMarche == 1)
    {
        if (TenueJouee != Tenue::SansArme)
            Sequence = Etat == 1 ? "WalkBwd_untitled" : "RunBwd_untitled";
        else
            Rate = -Rate;  // marche avant jouée à l'envers
    }
    // Trot : le jeu n'a que marche, course et sprint ; la marche accélérée faisait raide (« trottiner plutôt que
    // marcher, mais pas courir »). Au pas normal, la course et la marche jouent en même temps, à la même cadence (un
    // cycle de pas en Periode), mélangées selon la vitesse : un peu plus de course quand on va plus vite.
    if (Etat == 1 && !Air && !Bas && !(P1.Etats & SurRail))
    {
        const bool Recul = SensMarche == 1 && TenueJouee != Tenue::SansArme;
        Marche = Recul ? "WalkBwd_untitled" : SequencesTenue[static_cast<int>(TenueJouee)][1];
        Sequence = Recul ? "RunBwd_untitled" : SequencesTenue[static_cast<int>(TenueJouee)][2];
        PartCourse = static_cast<float>(std::clamp((VitesseLissee - 250.0) / 450.0, 0.2, 0.9));
    }
    const bool Signe = Rate < 0;
    const double Ici = Heure();
    const bool MemeCourse = NoeudMelange && Sequence == SequenceJouee && Signe == SigneJoue;
    if (MemeCourse && Trot && !Marche)
    {
        // trot -> sprint (même course) : la marche s'efface, la course continue
        Appeler(NoeudMelange, "SetBlendTarget", {EnfantActif ? "1" : "0", "0.25"});
        Trot = 0;
        ++ChangementsAnim;
    }
    else if (MemeCourse && !Trot && Marche)
    {
        Trot = 1;  // sprint -> trot : la marche rejoint la course tout de suite
        DebutTrot = Ici - 1.0;
        ++ChangementsAnim;
    }
    else if (Sequence != SequenceJouee || Signe != SigneJoue)
    {
        const bool Premiere = SequenceJouee == nullptr;
        SequenceJouee = Sequence;
        SigneJoue = Signe;
        ++ChangementsAnim;
        char Vitesse[16];
        sprintf_s(Vitesse, "%.2f", Rate);
        if (NoeudMelange && !Premiere)
        {
            // fondu : nouvelle séquence sur l'enfant qui pèse le moins (l'inactif, ou au sortir du trot celui des
            // deux qui compte le moins), le nœud de mélange y passe en douceur
            EnfantActif = Trot == 2 && PartCourse < 0.5f ? EnfantActif : 1 - EnfantActif;
            const uintptr_t N = NoeudsEnfants[EnfantActif];
            Appeler(N, "SetAnim", {Sequence});
            Appeler(N, "PlayAnim", {"1", Vitesse, "0"});
            Appeler(NoeudMelange, "SetBlendTarget", {EnfantActif ? "1" : "0", "0.2"});
        }
        else
        {
            for (const uintptr_t N : NoeudsAnim)
            {
                Appeler(N, "SetAnim", {Sequence});
                Appeler(N, "PlayAnim", {"1", Vitesse, "0"});
            }
            if (NoeudMelange)
                Appeler(NoeudMelange, "SetBlendTarget", {"0", "0"});
        }
        // trot : la course d'abord (fondu habituel), la marche la rejoint une fois le fondu fini (TrotMarche)
        Trot = Marche ? 1 : 0;
        DebutTrot = Ici;
        DernierRate = 1e9;  // vitesses du trot posées tout de suite
    }
    if (Trot && NoeudMelange && OfsRate)
    {
        // un cycle de pas (gauche + droite) avance de vitesse propre × durée : 237 unités en marche, 415 en course
        const uintptr_t Course = NoeudsEnfants[EnfantActif], AutreNoeud = NoeudsEnfants[1 - EnfantActif];
        const float DureeCourse = DureeSequence(Course), DureeMarche = Trot == 2 ? DureeSequence(AutreNoeud) : 1.13f;
        const double Pas = (1.0 - PartCourse) * VitesseReference[1] * DureeMarche + PartCourse * VitesseReference[2] * DureeCourse;
        const double Periode = Pas / (std::max)(VitesseLissee, 60.0);
        const float S = Signe ? -1.0f : 1.0f;
        A<float>(Course + OfsRate) = S * static_cast<float>(DureeCourse / Periode);
        if (Trot == 1 && Ici - DebutTrot >= 0.22)
        {
            // la marche part sur l'autre enfant, calée sur la phase de la course
            const uintptr_t D = Decalage(Course, "CurrentTime");
            const float Phase = D && DureeCourse > 0 ? A<float>(Course + D) / DureeCourse : 0.0f;
            char Vitesse[16], Position[16];
            sprintf_s(Vitesse, "%.3f", S * DureeMarche / Periode);
            Appeler(AutreNoeud, "SetAnim", {Marche});
            Appeler(AutreNoeud, "PlayAnim", {"1", Vitesse, "0"});
            const float DureeM = DureeSequence(AutreNoeud);
            sprintf_s(Position, "%.3f", Phase * DureeM);
            Appeler(AutreNoeud, "SetPosition", {Position, "0"});
            Trot = 2;
            PartJouee = -1;
        }
        if (Trot == 2)
        {
            A<float>(AutreNoeud + OfsRate) = S * static_cast<float>(DureeSequence(AutreNoeud) / Periode);
            if (std::fabs(PartCourse - PartJouee) > 0.03f)
            {
                // Child2Weight : poids de l'enfant 2 (NoeudsEnfants[1])
                char Cible[16];
                sprintf_s(Cible, "%.3f", EnfantActif == 1 ? PartCourse : 1.0f - PartCourse);
                Appeler(NoeudMelange, "SetBlendTarget", {Cible, PartJouee < 0 ? "0.25" : "0.15"});
                PartJouee = PartCourse;
            }
        }
    }
    else if (OfsRate && std::fabs(Rate - DernierRate) > 0.05)
    {
        if (NoeudMelange)
            A<float>(NoeudsEnfants[EnfantActif] + OfsRate) = Rate;
        else
            for (const uintptr_t N : NoeudsAnim)
                A<float>(N + OfsRate) = Rate;
    }
    DernierRate = Trot ? 0 : Rate;
}

// Modèle de la marionnette, cherché avant chaque création : il n'est chargé qu'une fois le monde prêt (une copie qui
// finissait de charger Columbia a créé une marionnette sans modèle, donc sans animation).
uintptr_t ModeleMarionnette = 0;
double DerniereRecherche = 0, PremiereEnvie = 0;
float DecalagePieds = 0;  // voir LireDecalagePieds
bool PiedsLus = false;
// Lacet du canon (axe X de l'arme, tenue par l'os R_Grip) moins celui du corps, lissé ; NAN : pas encore mesuré
float LacetCanon = NAN;
float TangageCanon = NAN;  // tangage du canon (unités du moteur), pour la visée au tir
int DecalageLacetCorps[4] = {0, -10923, -11469, -10923};  // par tenue (sans arme, deux mains -60°, pistolet -63°, fusil à pompe) : voir Placer

// Maillage de Booker : il n'est rangé que dans les niveaux du phare (S_Light_Capsule, S_Light_Geo,
// S_Lut_LighthouseInf2_Geo). Ailleurs (la gare de Columbia...), le jeu ne le charge pas, et SetSkeletalMesh laisse le
// maillage d'erreur violet du gabarit (Shared_Textures.CharacterWrong). DynamicLoadObject ne charge pas de paquet dans
// ce jeu, et STREAMMAP remplace les niveaux en cours (le joueur tombe dans le vide). Mais
// PlayerController.ClientPrepareMapChange charge le niveau de la capsule (3 Mo) en mémoire sans le montrer : le maillage
// est là en moins d'une seconde. On annule ensuite ce changement de niveau ; la marionnette garde le maillage.
// Pas tout de suite après l'arrivée en jeu : une copie qui venait de reprendre sa sauvegarde, et chargeait encore les
// niveaux de la gare, a planté dans le chargeur en arrière-plan (lecture à 0x28 en 006109A0, juste après
// ClientPrepareMapChange). Une minute après le chargement, aucun souci.
// Annuler ce changement de niveau ne suffit pas : le ramasse-miettes suivant (une minute plus tard) libère une partie de
// ce qui a été chargé, et le jeu plante en calculant les os de la marionnette (lecture à 0x200 en 00686CE1, deux fois
// sur deux). Sans annulation, pas de plantage en 200 s ; mais Master_P se sert lui-même de PrepareMapChange et
// CommitMapChange (39 actions Kismet de chaque) : on ne peut pas laisser le nôtre en attente. Donc on marque comme
// racines (jamais ramassés) les objets que le préchargement a apportés, sauf les acteurs et composants des niveaux
// (sous un « TheWorld »), puis on annule.
// ObjectFlags : 32 bits à +0x08 ; RF_RootSet = 0x4000 (relevé : présent sur une classe, un Default__ et le paquet
// Core ; absent d'un contrôleur, d'un gabarit et du maillage de Booker fraîchement chargé).
constexpr double AttenteAvantPrechargement = 15.0;
constexpr uintptr_t OfsDrapeaux = 0x08;
constexpr unsigned RF_RootSet = 0x4000;
uintptr_t MaillageBooker = 0;
bool PrechargementLance = false, BookerAbandonne = false, MarionnetteHabillee = false;
bool LocomotionPrechargeLance = false, LocomotionAbandonnee = false;
double DebutPrechargement = 0, DerniereRechercheBooker = 0, ArriveeEnJeu = 0;
std::vector<uintptr_t> ObjetsAvantPrechargement;

// objets de la capsule déjà chargés par la gare : le préchargement les recharge-t-il ? (_Linker +0x0C, indice +0x10)
void NoterDoublons(const char* Quand)
{
    for (const char* Chemin_ : {"SinglePlayerHands_FP.SinglePlayerHands_RIG", "PlayerCameraANIM.PlayerCamera_RIG",
                                "GenMale_AnimTrees.SingleAnim_AT"})
        if (const uintptr_t O = Resoudre(std::string(Chemin_)))
            Noter("coop: preload check %s %s: obj %08x, linker %08x, idx %d, flags %08x\n", Quand, Chemin_,
                  static_cast<unsigned>(O), A<unsigned>(O + 0xC), A<int>(O + 0x10), A<unsigned>(O + OfsDrapeaux));
}

unsigned GarderObjetsCharges()
{
    unsigned N = 0;
    for (int I = 0, T = NombreObjets(); I < T; ++I)
    {
        const uintptr_t O = ObjetNumero(I);
        if (O && !ClasseSaine(O))
            continue;
        if (!O || (I < static_cast<int>(ObjetsAvantPrechargement.size()) && ObjetsAvantPrechargement[I] == O))
            continue;
        bool DansUnNiveau = false;
        uintptr_t Haut = O;
        for (uintptr_t P = O; P; P = A<uintptr_t>(P + OfsOuter))
        {
            DansUnNiveau = DansUnNiveau || Nom(P) == "TheWorld";
            Haut = P;
        }
        const std::string Paquet = Nom(Haut);
        if (DansUnNiveau || Paquet == "Transient" || Paquet == "Master_P")
            continue;  // acteurs des niveaux, et ce que le jeu a créé pendant ce temps
        A<unsigned>(O + OfsDrapeaux) |= RF_RootSet;
        ObjetsGardes[O] = {I, Nom(Classe(O)) + " " + Chemin(O)};
        ++N;
    }
    return N;
}

void ChargerBooker(uintptr_t PC, double Maintenant)
{
    if (!ArriveeEnJeu)
        ArriveeEnJeu = Maintenant;
    const bool PreloadBusy = PrechargementLance || LocomotionPrechargeLance;
    if (Maintenant - DerniereRechercheBooker < (PreloadBusy ? 0.25 : 1.0))
        return;
    DerniereRechercheBooker = Maintenant;

    // 1) Preload Booker.Booker_MESH from S_Light_Capsule if missing
    if (!MaillageBooker && !BookerAbandonne)
    {
        const uintptr_t Trouve = ResoudreVite("Booker.Booker_MESH");
        if (Trouve && PrechargementLance &&
            Appeler(WorldInfo(), "IsMapChangeReady", {}).find("\"ReturnValue\":true") == std::string::npos)
        {
            if (Maintenant - DebutPrechargement > 20.0)
            {
                Appeler(PC, "ClientCancelPendingMapChange", {});
                PrechargementLance = false;
                BookerAbandonne = true;
                Noter("coop: S_Light_Capsule preload timed out after 20s, puppet without Booker mesh\n");
            }
            return;
        }
        MaillageBooker = Trouve;
        if (MaillageBooker)
        {
            if (PrechargementLance)
            {
                NoterDoublons("after");
                const unsigned Gardes = GarderObjetsCharges();
                Appeler(PC, "ClientCancelPendingMapChange", {});
                PrechargementLance = false;
                ObjetsAvantPrechargement.clear();
                ObjetsAvantPrechargement.shrink_to_fit();
                Noter("coop: Booker mesh loaded in %.1fs (S_Light_Capsule preloaded, %u objects rooted)\n",
                      Maintenant - DebutPrechargement, Gardes);
            }
            // fall through to check locomotion preload below
        }
        else if (PrechargementLance)
        {
            if (Maintenant - DebutPrechargement > 20.0)
            {
                Appeler(PC, "ClientCancelPendingMapChange", {});
                PrechargementLance = false;
                BookerAbandonne = true;
                Noter("coop: Booker mesh not found after 20s preload\n");
            }
            return;
        }
        else
        {
            if (Maintenant - ArriveeEnJeu < AttenteAvantPrechargement)
                return;
            if (Appeler(WorldInfo(), "IsPreparingMapChange", {}).find("\"ReturnValue\":true") != std::string::npos)
                return;
            NoterDoublons("before");
            ObjetsAvantPrechargement.resize(NombreObjets());
            for (size_t I = 0; I < ObjetsAvantPrechargement.size(); ++I)
                ObjetsAvantPrechargement[I] = ObjetNumero(static_cast<int>(I));
            Appeler(PC, "ClientPrepareMapChange", {"S_Light_Capsule", "1", "1"});
            PrechargementLance = true;
            DebutPrechargement = Maintenant;
            return;
        }
    }

    // 2) Preload GenMale_UA_Locomotion_AnimSet from S_TWN_Alley_Game if not loaded (e.g. Lighthouse)
    if (ResoudreVite(JeuLocomotion))
    {
        if (LocomotionPrechargeLance)
        {
            if (Appeler(WorldInfo(), "IsMapChangeReady", {}).find("\"ReturnValue\":true") == std::string::npos)
            {
                if (Maintenant - DebutPrechargement > 20.0)
                {
                    Appeler(PC, "ClientCancelPendingMapChange", {});
                    LocomotionPrechargeLance = false;
                    LocomotionAbandonnee = true;
                    Noter("coop: S_TWN_Alley_Game preload timed out\n");
                }
                return;
            }
            const unsigned Gardes = GarderObjetsCharges();
            Appeler(PC, "ClientCancelPendingMapChange", {});
            LocomotionPrechargeLance = false;
            ObjetsAvantPrechargement.clear();
            ObjetsAvantPrechargement.shrink_to_fit();
            Noter("coop: locomotion AnimSet preloaded in %.1fs (S_TWN_Alley_Game, %u objects rooted)\n",
                  Maintenant - DebutPrechargement, Gardes);
        }
        return;
    }
    if (LocomotionAbandonnee || PrechargementLance)
        return;
    if (LocomotionPrechargeLance)
    {
        if (Maintenant - DebutPrechargement > 20.0)
        {
            Appeler(PC, "ClientCancelPendingMapChange", {});
            LocomotionPrechargeLance = false;
            LocomotionAbandonnee = true;
            Noter("coop: locomotion AnimSet not found after 20s preload\n");
        }
        return;
    }
    if (Maintenant - ArriveeEnJeu < 5.0)
        return;
    if (Appeler(WorldInfo(), "IsPreparingMapChange", {}).find("\"ReturnValue\":true") != std::string::npos)
        return;
    ObjetsAvantPrechargement.resize(NombreObjets());
    for (size_t I = 0; I < ObjetsAvantPrechargement.size(); ++I)
        ObjetsAvantPrechargement[I] = ObjetNumero(static_cast<int>(I));
    Appeler(PC, "ClientPrepareMapChange", {"S_TWN_Alley_Game", "1", "1"});
    LocomotionPrechargeLance = true;
    DebutPrechargement = Maintenant;
}

void Viser(const Paquet& P1)
{
    if (!VeutViser(P1))
    {
        if (EnVisee)
        {
            EnVisee = false;
            EnfantActif = MilieuVisee;
            SequenceJouee = SequenceVisee;  // le prochain paquet joue sa séquence en fondu sur l'autre enfant
        }
        return;
    }
    // Entrée : la pose du milieu part sur l'enfant inactif, en fondu depuis la marche ou l'attente ; la pose extrême
    // ne prend l'autre enfant qu'une fois le fondu fini (il ne pèse plus rien). Avant, les deux enfants changeaient de
    // séquence d'un coup.
    if (!EnVisee)
    {
        EnVisee = true;
        Trot = 0;
        LigneVisee = 0;
        PoidsVisee = -1;
        // l'enfant qui pèse le moins (au trot, les deux comptent)
        const uintptr_t D = Decalage(NoeudMelange, "Child2Weight");
        MilieuVisee = D ? (A<float>(NoeudMelange + D) < 0.5f ? 1 : 0) : 1 - EnfantActif;
        const uintptr_t N = NoeudsEnfants[MilieuVisee];
        Appeler(N, "SetAnim", {SequenceVisee});
        Appeler(N, "PlayAnim", {"0", "0", "0"});
        Appeler(N, "SetPosition", {"0.1333", "0"});
        Appeler(NoeudMelange, "SetBlendTarget", {MilieuVisee ? "1" : "0", "0.2"});
        DebutVisee = Heure();
        ++ChangementsAnim;
        return;
    }
    if (Heure() - DebutVisee < FonduVisee)
        return;
    // tangage du regard, -32768..32767 (positif : vers le haut) ; poses extrêmes de la planche mesurées sur le canon de
    // la mitrailleuse : +55° en haut, -63° en bas (à mi-poids, le canon suit le regard à quelques degrés près)
    const int Tangage = ((P1.Rotation[0] + 32768) & 0xffff) - 32768;
    const int Ligne = Tangage >= 0 ? 1 : -1;
    const float Etendue = Ligne > 0 ? 10012.0f : 11469.0f;
    // les planches diffèrent d'une arme à l'autre (le fusil à pompe visait -41° pour -30°) : estimation, puis
    // correction d'après le tangage mesuré du canon, une fois le mélange posé
    static float Correction = 0;
    static double DebutLigne = 0;
    if (Ligne != LigneVisee)
    {
        Correction = 0;
        DebutLigne = Heure();
    }
    else if (!std::isnan(TangageCanon) && Heure() - DebutLigne > 0.15)
        Correction = std::clamp(Correction + 0.15f * (Tangage - TangageCanon) * Ligne / Etendue, -0.6f, 0.6f);
    const float Poids = std::clamp(static_cast<float>(std::abs(Tangage)) / Etendue + Correction, 0.0f, 1.0f);
    const uintptr_t Extreme = NoeudsEnfants[1 - MilieuVisee];
    if (LigneVisee == 0)
    {
        Appeler(Extreme, "SetAnim", {SequenceVisee});
        Appeler(Extreme, "PlayAnim", {"0", "0", "0"});
    }
    if (Ligne != LigneVisee)
    {
        LigneVisee = Ligne;
        Appeler(Extreme, "SetPosition", {Ligne > 0 ? "0.0333" : "0.2333", "0"});
    }
    if (std::fabs(Poids - PoidsVisee) > 0.03f)
    {
        // Child2Weight : poids de l'enfant 2 (NoeudsEnfants[1])
        char Texte[16];
        sprintf_s(Texte, "%.3f", MilieuVisee == 0 ? Poids : 1.0f - Poids);
        Appeler(NoeudMelange, "SetBlendTarget", {Texte, PoidsVisee < 0 ? "0.12" : "0.05"});
        PoidsVisee = Poids;
    }
}

// vrai quand on peut créer : modèle trouvé, et maillage de Booker trouvé (ou 40 s d'attente sans lui). Pas de
// marionnette sans le modèle du figurant : sans son arbre d'animation, Booker reste en T-pose. À Battleship Bay, le
// modèle n'arrive qu'avec les passants des rues voisines, parfois plusieurs minutes après l'arrivée ; on l'attend (un
// arbre de remplacement à un seul nœud, sans fondu ni trot, faisait des animations raides).
bool PretACreer(double Maintenant)
{
    if (!PremiereEnvie)
        PremiereEnvie = Maintenant;
    // recherche par nom dans tous les objets : toutes les 2 s, puis toutes les 5 s si l'attente dure
    if (!ModeleMarionnette && Maintenant - DerniereRecherche > (Maintenant - PremiereEnvie > 60.0 ? 5.0 : 2.0))
    {
        DerniereRecherche = Maintenant;
        const uintptr_t M = ResoudreVite("Arc_ActorBase.XIdleActor");
        ModeleMarionnette = M && EstA(M, "XReactiveSkeletalMeshActor") ? M : 0;
        if (ModeleMarionnette)
            Noter("coop: puppet template loaded after %.0fs\n", Maintenant - PremiereEnvie);
    }
    return ModeleMarionnette &&
           (MaillageBooker || BookerAbandonne || Maintenant - PremiereEnvie > AttenteAvantPrechargement + 25.0);
}

void MettreBooleen(uintptr_t O, const char* Nom_, bool Valeur)
{
    const uintptr_t D = Decalage(O, Nom_), Prop = Champ(Classe(O), Nom_);
    if (!D || !Prop)
        return;
    if (Valeur)
        A<unsigned>(O + D) |= A<unsigned>(Prop + OfsInner);
    else
        A<unsigned>(O + D) &= ~A<unsigned>(Prop + OfsInner);
}

// Maillage de Booker posé sur le composant de la marionnette. Os calculés même hors de vue, et tout de suite : la
// marionnette naît avec le maillage d'erreur du gabarit (peu d'os) ; sans calcul avant le premier rendu, le fil de
// rendu recevait un tableau d'os vide pour une portion de Booker à 55 os et plantait (lecture à 0x200 en 00686CE1,
// dans les deux copies à la fois).
void PoserBooker(uintptr_t Composant)
{
    Appeler(Composant, "SetSkeletalMesh", {"Booker.Booker_MESH"});
    MettreBooleen(Composant, "bUpdateSkelWhenNotRendered", true);
    MettreBooleen(Composant, "bTickAnimNodesWhenNotRendered", true);
    Appeler(Composant, "ForceSkelUpdate", {});
}

// fait apparaître la marionnette à la pose reçue (Spawn de bi_sonde : arguments en texte, comme par le tube)
bool Creer(uintptr_t Controleur)
{
    const Paquet& P = Apres.P;
    char Position[96], Rotation[64], Section[16];
    sprintf_s(Position, "%.3f,%.3f,%.3f", P.Position[0], P.Position[1], P.Position[2]);  // pieds
    sprintf_s(Rotation, "0,%d,0", P.Rotation[1]);  // droite : Rotation[0] est le tangage du regard
    sprintf_s(Section, "%d", P.Section);
    // Pas un XHuman : un second XHuman sans contrôleur fait planter le jeu au bout de quelques dizaines de secondes,
    // même immobile et quel que soit l'archétype (écriture par un pointeur nul dans FUN_00bd35b0, appelée par
    // FUN_00bda3f0 depuis FUN_009735f0, sur le thread de jeu). Un acteur à maillage n'a ni tick de pion, ni IA, ni
    // physique : maillage de Booker en pose de référence. XReactiveSkeletalMeshActor plutôt que
    // Engine.SkeletalMeshActorSpawnable : son XSkeletalMeshComponent reçoit l'éclairage des personnages (volumes
    // d'irradiance) ; avec le composant de base, Booker est bleuté et plat.
    // Modèle : le figurant générique Arc_ActorBase.XIdleActor (même classe), dont le composant porte l'arbre
    // GenMale_AnimTrees.Idle_Base_AT : avec le maillage de Booker, il se tient debout, bras le long du corps, au lieu
    // de la pose de référence. Sans ce modèle (pas chargé), création sans modèle.
    // Ciblable par l'IA (2026-11-02) : XProtectionObjectiveActor, la même classe plus une faction (FactionID 0 :
    // Players) et bTargetableForAI. Elle s'inscrit seule au registre des factions ; les ennemis la voient, la prennent
    // pour cible, lui tirent dessus et la poursuivent comme un joueur (vérifié à la gare, TWN3), sans jamais lui faire
    // de dégâts (balles, matraque, roquette : sa vie ne bouge pas). Avec le gabarit, bTargetableForAI arrive à faux
    // (champs propres à la classe pas copiés) : on l'écrit (MettreCiblable). bBlockAIVision (vrai dans cette famille)
    // cacherait aux ennemis ce qui est derrière elle. La collision du gabarit compte : sans elle, l'IA ne tire presque
    // plus (1 tir en 15 s au lieu de 36 à 129). Repli : l'ancienne classe, que l'IA ne voit pas.
    const uintptr_t Modele = ModeleMarionnette;
    char ModeleTexte[16] = "None";
    if (Modele)
        sprintf_s(ModeleTexte, "0x%08x", static_cast<unsigned>(Modele));
    bool Ciblable = CibleIA;
    if (Ciblable && MonRole == Role::Essai &&
        GetFileAttributesW((DossierDll() + L"jumeaux.essai").c_str()) != INVALID_FILE_ATTRIBUTES)
        Ciblable = false;  // copies de test : fichier jumeaux.essai à côté de la DLL, comme ennemis=jumeaux
    uintptr_t M = 0;
    std::string R;
    for (int Essai = Ciblable ? 0 : 1; Essai < 2 && !M; ++Essai)
    {
        R = Appeler(Controleur, "Spawn", {Essai == 0 ? "XCore.XProtectionObjectiveActor" : "XCore.XReactiveSkeletalMeshActor",
                                          "None", "None", Position, Rotation, ModeleTexte, "1", Section});
        const size_t I = R.find("\"ReturnValue\":\"");
        M = I == std::string::npos ? 0 : Resoudre(R.substr(I + 15, R.find('"', I + 15) - I - 15));
        Ciblable = M && Essai == 0;
    }
    if (!M)
    {
        Noter("coop: puppet Spawn failed: %s\n", R.c_str());
        return false;
    }
    MarionnetteCiblable = Ciblable;
    CiblablePose = -1;
    if (Ciblable)
    {
        MettreBooleen(M, "bBlockAIVision", false);
        if (const uintptr_t F = Decalage(M, "FactionID"))
            A<uint8_t>(M + F) = 0;  // Players
    }
    MarionnetteHabillee = false;
    if (const uintptr_t Maillage = LireObjet(M, "SkeletalMeshComponent"))
    {
        PoserBooker(Maillage);
        MarionnetteHabillee = MaillageBooker != 0;
    }
    Appeler(M, "SetCollision", {"0", "0", "0"});
    MettreBooleen(M, "bCollideWorld", false);
    Marionnette = M;
    MondeMarionnette = Monde();
    Cachee = false;
    OfsLoc = Decalage(M, "XPrivateLocalLocation");
    OfsRot = Decalage(M, "XPrivateLocalRotation");
    OfsSection = Decalage(M, "XFloatingSectionIndex");
    ForceUpdate = Champ(Classe(M), "ForceUpdateComponents");
    MoveToSection = Champ(Classe(M), "MoveToFloatingSection");
    const uintptr_t Transformation = ForceUpdate ? Champ(ForceUpdate, "bTransformOnly") : 0;
    if (!Transformation)
    {
        Noter("coop: ForceUpdateComponents missing bTransformOnly parameter\n");
        return false;
    }
    ParmsForceUpdate.assign(A<unsigned short>(ForceUpdate + OfsParmsSize) + 16, 0);
    A<unsigned>(reinterpret_cast<uintptr_t>(ParmsForceUpdate.data()) + A<int>(Transformation + OfsOffset)) |=
        A<unsigned>(Transformation + OfsInner);
    Noter("coop: puppet %s (peer %d, template %s, %s)\n", Chemin(M).c_str(), Partenaire, ModeleTexte,
          Ciblable ? "AI targetable" : "hidden from AI");
    PreparerAnimation(M);
    return OfsLoc && OfsRot && OfsSection && ForceUpdate && MoveToSection;
}

void LireDecalagePieds(uintptr_t Pion)
{
    if (PiedsLus)
        return;
    PiedsLus = true;
    const uintptr_t Maillage = LireObjet(Pion, "Mesh");
    const uintptr_t T = Maillage ? Decalage(Maillage, "Translation") : 0;
    DecalagePieds = T ? A<float>(Maillage + T + 8) : -133.0f;
    Noter("coop: puppet feet %.0f units below received pose (local pawn Mesh.Translation)\n", -DecalagePieds);
}

void Placer(double Maintenant)
{
    // Instant affiché, dans l'horloge de l'envoyeur : un peu derrière le paquet le plus récent (marge = gigue mesurée,
    // au moins une période d'envoi et demie), entre les deux paquets de l'historique qui l'encadrent. Avant :
    // 60 ms derrière la réception, entre les deux derniers paquets seulement ; l'instant visé tombait presque
    // toujours avant l'avant-dernier, la marionnette avançait par sauts (figée 11 à 22 % du temps en marche).
    // La marge suit la gigue, mais en douceur : au plus 5 % du temps écoulé (l'affichage ralentit ou accélère d'autant).
    // Sans cela, un paquet en retard qui entrait dans la fenêtre de mesure (ou en sortait) faisait bondir la marge, et
    // l'instant affiché avec elle : saut de ~40 unités en 0,1 s.
    double& Marge = MargeAffichage;  // les projectiles du partenaire sont rejoués avec la même marge
    static double DernierPlacer = 0;
    const double Voulue = std::clamp(Gigue + 0.01, 1.5 * PeriodeEnvoi, 0.2);
    const double Pas = 0.05 * std::clamp(Maintenant - DernierPlacer, 0.0, 0.1);
    DernierPlacer = Maintenant;
    Marge += std::clamp(Voulue - Marge, -Pas, Pas);
    const double Cible = Maintenant - EcartHorloge - Marge;
    size_t K = 1;
    while (K + 1 < Historique.size() && Envoi(Historique[K].P) < Cible)
        ++K;
    const Recu& R0 = Historique.size() >= 2 ? Historique[K - 1] : Avant;
    const Recu& R1 = Historique.size() >= 2 ? Historique[K] : Apres;
    double T = 1.0;
    const double E0 = Envoi(R0.P), E1 = Envoi(R1.P);
    if (E1 > E0)
        T = (Cible - E0) / (E1 - E0);
    // paquet en retard : on prolonge le mouvement au plus 100 ms, puis on attend
    const double TMax = E1 > E0 ? 1.0 + 0.1 / (E1 - E0) : 1.0;
    T = T < 0 ? 0 : (T > TMax ? TMax : T);
    const Paquet& P0 = R0.P;
    const Paquet& P1 = R1.P;
    const bool MemeSection = P0.Section == P1.Section;
    float* Loc = reinterpret_cast<float*>(Marionnette + OfsLoc);
    int* Rot = reinterpret_cast<int*>(Marionnette + OfsRot);
    if (A<int32_t>(Marionnette + OfsSection) != P1.Section)
    {
        struct { int Index; } Parms{P1.Section};
        ProcessEvent(Marionnette, MoveToSection, &Parms);
    }
    for (int K = 0; K < 3; ++K)
    {
        Loc[K] = MemeSection ? static_cast<float>(P0.Position[K] + (P1.Position[K] - P0.Position[K]) * T) : P1.Position[K];
        Rot[K] = MemeSection ? AngleProche(P0.Rotation[K], P1.Rotation[K], T) & 0xffff : P1.Rotation[K];
    }
    static double DerniereTentative = 0;
    if ((NoeudsAnim.empty() || !Locomotion) && Maintenant - DerniereTentative > 1.0)
    {
        DerniereTentative = Maintenant;
        if (NoeudsAnim.empty())
            PreparerAnimation(Marionnette);
        else if (const uintptr_t Composant = LireObjet(Marionnette, "SkeletalMeshComponent"))
        {
            if ((Locomotion = GrefferJeuAnimations(Composant, ResoudreVite(JeuLocomotion))))
            {
                GrefferJeuAnimations(Composant, ResoudreVite(AccroupiSansArme));
                Noter("coop: animation: locomotion grafted\n");
                SequenceJouee = nullptr;
            }
        }
    }
    // une fois par paquet reçu : état d'animation d'après la vitesse
    static uint32_t DerniereSequence = 0;
    if (P1.Sequence != DerniereSequence)
    {
        DerniereSequence = P1.Sequence;
        Animer(P0, P1, Envoi(P1) - Envoi(P0));
    }
    // Ni tangage ni roulis. Lacet du corps : le regard à l'arrêt et à reculons, le sens de la marche en avant, 45° vers
    // le pas de côté (voir SensMarche) ; il y va en douceur (sans à-coup au changement de sens)
    Rot[0] = Rot[2] = 0;
    {
        static int CapAffiche = 0;
        const int Regard = Rot[1];
        int Voulu = Regard;
        if (EtatAnim > 0)
            Voulu = SensMarche == 0 ? static_cast<int>(CapMarche)
                                    : (SensMarche == 1 ? static_cast<int>(CapMarche) + 32768 : Regard + CoteMarche * 8192);
        if (EtatAnim > 0 && (P1.Etats & SurRail))
            Voulu = static_cast<int>(CapMarche);  // sur le rail : face à la course, quel que soit le regard
        CapAffiche = AngleProche(CapAffiche, Voulu, EtatAnim > 0 ? 0.2 : 0.5) & 0xffff;
        Rot[1] = CapAffiche;
    }
    // Les poses « en garde » tournent le corps : épaules à +63° du lacet de l'acteur au pistolet, +60° à la mitrailleuse
    // (mesuré sur les os GenericHumanL/RUpperarm ; sans arme, le corps suit le lacet). Les soldats compensent par leurs poses de visée ; la marionnette n'en a pas, on tourne
    // donc l'acteur pour que les épaules fassent face à la visée.
    static bool Lu = false;
    if (!Lu)
    {
        Lu = true;
        if (const char* V = std::getenv("COOP_CORPS"))  // essai : « deux mains,pistolet » en unités du moteur
            sscanf_s(V, "%d,%d,%d", &DecalageLacetCorps[1], &DecalageLacetCorps[2], &DecalageLacetCorps[3]);
    }
    // À l'arrêt, arme en main : le corps se tourne (de trois quarts, selon la pose) pour que le canon pointe où le
    // partenaire regarde, mesuré sur l'arme tenue (LacetCanon). En marche : décalage fixe des épaules, comme avant.
    // On passe de l'un à l'autre en douceur.
    {
        static float DecalageAffiche = 0;
        float Voulu = static_cast<float>(DecalageLacetCorps[static_cast<int>(TenueJouee)]);
        if (TenueJouee != Tenue::SansArme && EtatAnim == 0 && !std::isnan(LacetCanon))
            Voulu = -LacetCanon;
        if (P1.Etats & SurRail)
            Voulu = 0;  // arme rangée sur le rail : pas d'épaules à tourner
        DecalageAffiche += 0.15f * static_cast<float>(std::remainder(Voulu - DecalageAffiche, 65536.0));
        Rot[1] = (Rot[1] + static_cast<int>(DecalageAffiche)) & 0xffff;
    }
    Viser(P1);
    // ForceUpdateComponents(bCollisionUpdate = False, bTransformOnly = True) : les valeurs par défaut des paramètres
    // optionnels ne s'appliquent qu'aux appels de script ; avec des paramètres à zéro, le moteur réattache tous les
    // composants (sons compris) et la mémoire de Wwise finit par déborder (« Fatal error » dans AK::MemoryMgr).
    ProcessEvent(Marionnette, ForceUpdate, ParmsForceUpdate.data());
    ++Appliques;
}

// --- arme et tirs du partenaire, sur la marionnette -------------------------------------------------------------
// L'arme vue de l'extérieur (maillage du gabarit XWeaponModelThirdPerson reçu, sur un acteur à maillage : voir
// MontrerArme) suit l'os R_Grip de la main droite. Chez un soldat de la gare, le jeu le pose par SetBase(pion, , corps, R_Grip) avec un écart nul : l'arme a la
// position et la rotation de l'os. Ici, SetBase ne fait rien (ni sur la marionnette, ni sur un soldat, même par le
// tube) : on recopie la pose de l'os à chaque image (GetBoneLocation / GetBoneQuaternion, espace monde, ramenés dans la
// section de la marionnette).
// Un tir : l'effet MuzzleFlashPrimary du modèle (flamme au socket « muzzle » et son du tir). Les scripts ne savent
// jouer un effet que par une interface XRPCPlayEffectInterface : XPlayerController.ClientScriptedPlayEffect(acteur,
// interface) joue le champ Effect d'une action Kismet XSeqAct_PlayEffect. On en prête une le temps de l'appel (son
// Effect est remis aussitôt).
constexpr unsigned RF_ArchetypeObject = 0x400;
uintptr_t ActeurArme = 0, ModeleArme = 0, SupportEffet = 0;
uintptr_t ActeurMainGauche = 0;  // toniques : voir Toniques
uintptr_t ActeurCrochet = 0;     // aérotram : crochet dans la main gauche (voir ArmeEtTirs)
double DernierRecul = -1;         // heure du dernier tir du partenaire joué : recul de l'arme (voir Balle)
uint16_t LancersVus = 0;
bool LancersConnus = false;
std::unordered_map<uint32_t, uintptr_t> ModelesVigueurs;
std::unordered_map<uintptr_t, std::vector<uintptr_t>> ParticulesVigueurs;  // systèmes de particules par modèle de tonique
struct Allume
{
    uintptr_t Composant;
    double Fin;
    bool Arret = false;
    uintptr_t Proprietaire = 0;  // acteur auquel il est rattaché (main gauche, arme)
    bool Fixe = false;           // traçante : reste où elle a été posée (sinon recollée à la main)
};
std::vector<Allume> ParticulesAllumees;  // composants de particules allumés à la main gauche, à éteindre à Fin
bool ObjetToujoursLa(uintptr_t O);       // plus bas
void ScannerRessources(double Maintenant);
template <class Pred>
uintptr_t ChercherRessource(std::unordered_map<uint32_t, uintptr_t>& Cache, uint32_t Cle, double Maintenant, Pred&& Valide)
{
    auto I = Cache.find(Cle);
    if (I != Cache.end())
    {
        if (I->second && ObjetToujoursLa(I->second) && Valide(I->second))
            return I->second;
        Cache.erase(I);
    }
    ScannerRessources(Maintenant);
    I = Cache.find(Cle);
    return (I != Cache.end() && I->second && ObjetToujoursLa(I->second) && Valide(I->second)) ? I->second : 0;
}
uint32_t ArmeAffichee = 0;
uint16_t TirsVus = 0;
bool TirsConnus = false;
std::unordered_map<uint32_t, uintptr_t> ModelesArmes;
std::unordered_map<uint32_t, uintptr_t> ActeursArmes;  // modèles déjà créés sur cette marionnette, par arme

uintptr_t TrouverModeleArme(uint32_t E, double Maintenant)
{
    return ChercherRessource(ModelesArmes, E, Maintenant, [](uintptr_t O) { return EstA(O, "XWeaponModelThirdPerson"); });
}

void OublierArme()
{
    ActeurArme = ModeleArme = SupportEffet = 0;
    ActeurMainGauche = ActeurCrochet = 0;
    LancersConnus = false;
    ModelesVigueurs.clear();
    ParticulesVigueurs.clear();
    ParticulesAllumees.clear();
    ArmeAffichee = 0;
    TirsConnus = false;
    ModelesArmes.clear();
    ActeursArmes.clear();
    TenueVoulue = Tenue::SansArme;
}

// appel d'une fonction du corps qui prend (BoneName, Space) : rend l'adresse de ReturnValue dans Parms
const unsigned char* AppelOs(uintptr_t Corps, uintptr_t F, int Os, std::vector<unsigned char>& Parms)
{
    Parms.assign(A<unsigned short>(F + OfsParmsSize) + 16, 0);
    const uintptr_t Nom_ = Champ(F, "BoneName"), Retour = Champ(F, "ReturnValue");
    if (!Nom_ || !Retour)
        return nullptr;
    const int NomOs[2] = {Os, 0};
    memcpy(Parms.data() + A<int>(Nom_ + OfsOffset), NomOs, sizeof(NomOs));  // Space = 0 : monde
    ProcessEvent(Corps, F, Parms.data());
    return Parms.data() + A<int>(Retour + OfsOffset);
}

int DecalageVisee[3] = {0, 0, 0};  // axe du canon dans le maillage de l'arme (réglé à l'essai)

// place Acteur sur l'os NomOs de la marionnette ; Regard : rotation du regard du partenaire plutôt que celle de l'os
bool PlacerSurOs(uintptr_t Acteur, const char* NomOs, bool Regard, float* Monde_ = nullptr)  // Monde_ : position de l'os (monde)
{
    static uintptr_t ClasseCorps = 0, FnPosition = 0, FnRotation = 0;
    const uintptr_t Corps = LireObjet(Marionnette, "SkeletalMeshComponent");
    if (!Acteur || !Corps)
        return false;
    if (Classe(Corps) != ClasseCorps)
    {
        ClasseCorps = Classe(Corps);
        FnPosition = Champ(ClasseCorps, "GetBoneLocation");
        FnRotation = Champ(ClasseCorps, "GetBoneQuaternion");
    }
    static std::unordered_map<std::string, int> OsConnus;  // ChercherNom parcourt toute la table des noms
    const auto Connu = OsConnus.find(NomOs);
    const int Os = Connu != OsConnus.end() ? Connu->second : (OsConnus[NomOs] = ChercherNom(NomOs));
    if (!FnPosition || !FnRotation || Os < 0)
        return false;
    std::vector<unsigned char> P1, P2;
    const float* L = reinterpret_cast<const float*>(AppelOs(Corps, FnPosition, Os, P1));
    const float* Q = reinterpret_cast<const float*>(AppelOs(Corps, FnRotation, Os, P2));
    if (!L || !Q)
        return false;
    if (Monde_)
        memcpy(Monde_, L, 3 * sizeof(float));
    // quaternion (X, Y, Z, W) -> axes, comme FQuatRotationTranslationMatrix
    const double X = Q[0], Y = Q[1], Z = Q[2], W = Q[3];
    const double XX = 2 * X * X, YY = 2 * Y * Y, ZZ = 2 * Z * Z, XY = 2 * X * Y, XZ = 2 * X * Z, YZ = 2 * Y * Z;
    const double WX = 2 * W * X, WY = 2 * W * Y, WZ = 2 * W * Z;
    double Ax[3] = {1 - (YY + ZZ), XY + WZ, XZ - WY}, Ay[3] = {XY - WZ, 1 - (XX + ZZ), YZ + WX},
           Az[3] = {XZ + WY, YZ - WX, 1 - (XX + YY)}, Pos[3] = {L[0], L[1], L[2]};
    const int Section = A<int32_t>(Marionnette + OfsSection);
    if (const float* Mi = MatriceInverseSection(Section))
    {
        double Ax2[3], Ay2[3], Az2[3], Pos2[3];
        ParSection(Mi, Ax, Ax2, false);
        ParSection(Mi, Ay, Ay2, false);
        ParSection(Mi, Az, Az2, false);
        ParSection(Mi, Pos, Pos2, true);
        memcpy(Ax, Ax2, sizeof(Ax));
        memcpy(Ay, Ay2, sizeof(Ay));
        memcpy(Az, Az2, sizeof(Az));
        memcpy(Pos, Pos2, sizeof(Pos));
    }
    int R[3];
    Rotateur(Ax, Ay, Az, R);
    if (Acteur == ActeurArme && !Regard)
    {
        const int Corps = A<int32_t>(Marionnette + OfsRot + 4);
        const float Rel = static_cast<float>(std::remainder(std::atan2(Ax[1], Ax[0]) * 32768.0 / 3.14159265358979 - Corps, 65536.0));
        LacetCanon = std::isnan(LacetCanon) ? Rel : LacetCanon + 0.2f * static_cast<float>(std::remainder(Rel - LacetCanon, 65536.0));
        TangageCanon = static_cast<float>(std::asin((std::max)(-1.0, (std::min)(1.0, Ax[2]))) * 32768.0 / 3.14159265358979);
    }
    // L'arme vise où regarde le partenaire : la main est celle de la pose « en garde » des soldats (arme haute), mais
    // la rotation est celle de son regard (tangage du contrôleur, lacet du pion), déjà locale à la section. Les poses
    // de visée du jeu (AimPoses) ne s'emploient pas seules (bras au-dessus de la tête).
    static bool Regle = false;
    if (!Regle)
    {
        Regle = true;
        if (const char* V = std::getenv("COOP_VISEE"))  // essai : « tangage,lacet,roulis » en unités du moteur
            sscanf_s(V, "%d,%d,%d", &DecalageVisee[0], &DecalageVisee[1], &DecalageVisee[2]);
    }
    if (Regard)
    {
        R[0] = Apres.P.Rotation[0] + DecalageVisee[0];
        R[1] = Apres.P.Rotation[1] + DecalageVisee[1];
        R[2] = DecalageVisee[2];
    }
    // recul de l'arme au tir : 8 unités en arrière dans l'axe de visée et canon relevé d'environ 4°, 90 ms
    if (Acteur == ActeurArme && Heure() - DernierRecul < 0.09)
    {
        const double T = R[0] * 3.14159265358979323846 / 32768.0, L_ = R[1] * 3.14159265358979323846 / 32768.0;
        Pos[0] -= 8 * std::cos(T) * std::cos(L_);
        Pos[1] -= 8 * std::cos(T) * std::sin(L_);
        Pos[2] -= 8 * std::sin(T);
        R[0] += 700;
    }
    if (A<int32_t>(Acteur + OfsSection) != Section)
    {
        struct { int Index; } Parms{Section};
        ProcessEvent(Acteur, MoveToSection, &Parms);
    }
    float* La = reinterpret_cast<float*>(Acteur + OfsLoc);
    int* Ra = reinterpret_cast<int*>(Acteur + OfsRot);
    for (int K = 0; K < 3; ++K)
    {
        La[K] = static_cast<float>(Pos[K]);
        Ra[K] = R[K] & 0xffff;
    }
    ProcessEvent(Acteur, ForceUpdate, ParmsForceUpdate.data());
    return true;
}

// L'arme suit l'os de la main, comme l'arme d'un PNJ : les poses des PNJ la tiennent à la hanche, plus bas que le
// regard ; tournée comme le regard du partenaire, elle sortait des mains (fusil à pompe, mitrailleuse).
bool PlacerArme()
{
    return PlacerSurOs(ActeurArme, "R_Grip", false);
}

void MontrerArme(uintptr_t PC, double Maintenant)
{
    const uint32_t Voulue = Apres.P.Arme;
    if (Voulue == ArmeAffichee)
        return;
    const uintptr_t Modele = Voulue ? TrouverModeleArme(Voulue, Maintenant) : 0;
    if (Voulue && !Modele)
    {
        // Noté une fois par arme : sinon la marionnette garde l'ancienne et l'on ne sait pas pourquoi (voir coop.log).
        static uint32_t DerniereArmeManquante = 0;
        if (Voulue != DerniereArmeManquante)
        {
            DerniereArmeManquante = Voulue;
            Noter("coop: partner weapon model 0x%08x not found here (keeping previous weapon)\n", Voulue);
        }
        return;  // modèle pas chargé ici (pour l'instant) : l'ancienne arme reste
    }
    // Destroy rend False sur ces modèles (l'ancien pistolet flottait en l'air au passage à la mitrailleuse) : chaque
    // modèle créé est gardé, caché quand une autre arme est en main, et resservi
    auto Montrer = [](uintptr_t Acteur, bool Visible) {
        if (!ObjetToujoursLa(Acteur) || LireBooleen(Acteur, "bDeleteMe"))
            return;
        Appeler(Acteur, "SetHidden", {Visible ? "0" : "1"});
        if (const uintptr_t Maillage = LireObjet(Acteur, "SkeletalMeshComponent"))
            Appeler(Maillage, "SetHidden", {Visible ? "0" : "1"});
    };
    if (ActeurArme)
        Montrer(ActeurArme, false);
    ActeurArme = 0;
    ModeleArme = Modele;
    ArmeAffichee = Voulue;
    const std::string CheminModele = Modele ? Chemin(Modele) : std::string();
    TenueVoulue = !Modele ? Tenue::SansArme
                          : (CheminModele.find("Pistol") != std::string::npos ||
                                     CheminModele.find("HandCannon") != std::string::npos
                                 ? Tenue::Pistolet
                             : CheminModele.find("Shotgun") != std::string::npos ? Tenue::FusilAPompe
                                                                                 : Tenue::DeuxMains);
    if (!Modele)
        return;
    if (const auto Deja = ActeursArmes.find(Voulue); Deja != ActeursArmes.end())
    {
        if (ObjetToujoursLa(Deja->second) && !LireBooleen(Deja->second, "bDeleteMe"))
        {
            ActeurArme = Deja->second;
            Montrer(ActeurArme, !Cachee);
            PlacerArme();
            Noter("coop: partner weapon %s, reused\n", Chemin(Modele).c_str());
            return;
        }
        ActeursArmes.erase(Deja);
    }
    // Pas un XWeaponModelThirdPerson : sa destruction (fin du monde : quitter, recharger, changer de chapitre) lit son
    // arme (WeaponObject, vide ici) et plantait les deux copies (lecture à 0x8C en 00AC0339, depuis la boucle qui
    // détruit tous les acteurs du niveau). Un acteur à maillage, comme la marionnette, avec le maillage du gabarit ;
    // les effets de tir sont lus sur le gabarit.
    const uintptr_t MaillageGabarit = LireObjet(Modele, "Mesh");
    const uintptr_t MaillageArme = MaillageGabarit ? LireObjet(MaillageGabarit, "SkeletalMesh") : 0;
    if (!MaillageArme)
    {
        Noter("coop: weapon %s: no mesh in archetype\n", Chemin(Modele).c_str());
        return;
    }
    const float* L = reinterpret_cast<const float*>(Marionnette + OfsLoc);
    char Position[96], Section[16];
    sprintf_s(Position, "%.3f,%.3f,%.3f", L[0], L[1], L[2]);
    sprintf_s(Section, "%d", A<int32_t>(Marionnette + OfsSection));
    const std::string R = Appeler(PC, "Spawn", {"XCore.XReactiveSkeletalMeshActor", "None", "None", Position, "0,0,0", "None", "1", Section});
    const size_t I = R.find("\"ReturnValue\":\"");
    ActeurArme = I == std::string::npos ? 0 : Resoudre(R.substr(I + 15, R.find('"', I + 15) - I - 15));
    if (!ActeurArme)
    {
        Noter("coop: weapon %s: Spawn failed: %s\n", Chemin(Modele).c_str(), R.c_str());
        return;
    }
    ActeursArmes[Voulue] = ActeurArme;
    Appeler(ActeurArme, "SetCollision", {"0", "0", "0"});
    MettreBooleen(ActeurArme, "bCollideWorld", false);
    if (const uintptr_t Maillage = LireObjet(ActeurArme, "SkeletalMeshComponent"))
    {
        Appeler(Maillage, "SetSkeletalMesh", {Chemin(MaillageArme)});
        Appeler(Maillage, "SetHidden", {"0"});
    }
    const bool Placee = PlacerArme();
    if (Cachee)
        Appeler(ActeurArme, "SetHidden", {"1"});
    Noter("coop: partner weapon %s%s\n", Chemin(Modele).c_str(), Placee ? " (in hand)" : " (R_Grip bone not found)");
}

bool ProcessEventProtege(uintptr_t Objet, uintptr_t Fonction, void* Parms)
{
    __try
    {
        ProcessEvent(Objet, Fonction, Parms);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// joue sur Acteur l'effet visuel Modele.ChampVisuel.VisualEffect et le son Modele.ChampSon.AudioEffect (structures
// d'effets des modèles d'armes), par l'action Kismet prêtée (voir plus haut) ; rend false si le jeu a refusé
// Décalages de VisualEffect et AudioEffect dans la structure d'effets (celle du champ Effect de XSeqAct_PlayEffect,
// la même que les MuzzleFlashPrimary, FlyingEffect, HitEffect... des gabarits).
bool SupportEffetValide(uintptr_t O)
{
    return O && ObjetToujoursLa(O) && EstA(O, "XSeqAct_PlayEffect") && !EstGabarit(O) &&
           !(A<unsigned>(O + OfsDrapeaux) & RF_ArchetypeObject);
}

bool DecalagesEffet(int& OV, int& OS)
{
    if (SupportEffet && !SupportEffetValide(SupportEffet))
        SupportEffet = 0;
    if (!SupportEffet)
    {
        uintptr_t Secours = 0;
        for (int K = 0, T = NombreObjets(); K < T; ++K)
        {
            const uintptr_t O = ObjetNumero(K);
            if (O && !ClasseSaine(O))
                continue;
            if (O && EstA(O, "XSeqAct_PlayEffect") && !EstGabarit(O) && !(A<unsigned>(O + OfsDrapeaux) & RF_ArchetypeObject))
            {
                uintptr_t Haut = O;
                for (uintptr_t P = O; P; P = A<uintptr_t>(P + OfsOuter))
                    Haut = P;
                if (Nom(Haut) == "Master_P")
                {
                    SupportEffet = O;
                    break;
                }
                if (!Secours)
                    Secours = O;
            }
        }
        if (!SupportEffet)
            SupportEffet = Secours;
    }
    const uintptr_t ChampEffet = SupportEffet ? Champ(Classe(SupportEffet), "Effect") : 0;
    const uintptr_t Struct_ = ChampEffet ? A<uintptr_t>(ChampEffet + OfsInner) : 0;
    const uintptr_t V = Struct_ ? Champ(Struct_, "VisualEffect") : 0, S = Struct_ ? Champ(Struct_, "AudioEffect") : 0;
    if (!V || !S)
        return false;
    OV = A<int>(V + OfsOffset);
    OS = A<int>(S + OfsOffset);
    return true;
}

// joue sur Acteur l'effet visuel VisuelObj et le son SonObj (0 : rien), par l'action Kismet prêtée. Etat : effet
// d'état (bIsStateEffect), qui boucle jusqu'à StopperEtat avec le même Id ; sinon le jeu le joue une fois (les
// boucles des pièges s'arrêtaient ou ne se montraient pas).
bool JouerEffetObjets(uintptr_t PC, uintptr_t Acteur, uintptr_t VisuelObj, uintptr_t SonObj, bool Etat = false, uint8_t Id = 0)
{
    static uintptr_t MondeEffets = 0;
    static unsigned EchecsEffets = 0;
    static bool EffetsCoupes = false;
    if (Monde() != MondeEffets)
    {
        MondeEffets = Monde();
        EchecsEffets = 0;
        EffetsCoupes = false;
    }
    if (EffetsCoupes)
        return false;
    if (!ObjetToujoursLa(PC) || !ObjetToujoursLa(Acteur) || (VisuelObj && !ObjetToujoursLa(VisuelObj)) ||
        (SonObj && !ObjetToujoursLa(SonObj)))
        return false;
    int OV = 0, OS = 0;
    const uintptr_t Vers = DecalagesEffet(OV, OS) ? Decalage(SupportEffet, "Effect") : 0;
    if (!Vers)
    {
        static bool Dit = false;
        if (!Dit)
            Noter("coop: partner fx: no XSeqAct_PlayEffect helper found\n");
        Dit = true;
        return false;
    }
    uintptr_t& Visuel = A<uintptr_t>(SupportEffet + Vers + OV);
    uintptr_t& Son = A<uintptr_t>(SupportEffet + Vers + OS);
    const uintptr_t AncienVisuel = Visuel, AncienSon = Son;
    Visuel = VisuelObj;
    Son = SonObj;
    // Une fois sur quelques essais, le jeu a levé une exception dans cet appel avec l'acteur à maillage (saut à une
    // adresse invalide, module éteint) : appel protégé ; on réinitialise SupportEffet et on coupe après plusieurs erreurs.
    bool Joue = false;
    const uintptr_t F = Champ(Classe(PC), "ClientScriptedPlayEffect");
    const uintptr_t PA = F ? Champ(F, "InActor") : 0, PI = F ? Champ(F, "PlayEffectInterface") : 0;
    if (PA && PI)
    {
        std::vector<unsigned char> Parms(A<unsigned short>(F + OfsParmsSize) + 16, 0);
        memcpy(Parms.data() + A<int>(PA + OfsOffset), &Acteur, sizeof(Acteur));
        memcpy(Parms.data() + A<int>(PI + OfsOffset), &SupportEffet, sizeof(SupportEffet));
        const uintptr_t PE = Champ(F, "bIsStateEffect"), PR = Champ(F, "PlayRequestID");
        if (Etat && PE && PR)
        {
            A<unsigned>(reinterpret_cast<uintptr_t>(Parms.data()) + A<int>(PE + OfsOffset)) |= A<unsigned>(PE + OfsInner);
            Parms[A<int>(PR + OfsOffset)] = Id;
        }
        Joue = ProcessEventProtege(PC, F, Parms.data());
    }
    if (ObjetToujoursLa(SupportEffet))
    {
        A<uintptr_t>(SupportEffet + Vers + OV) = AncienVisuel;
        A<uintptr_t>(SupportEffet + Vers + OS) = AncienSon;
    }
    if (!Joue)
    {
        SupportEffet = 0;
        if (++EchecsEffets >= 5)
        {
            if (!EffetsCoupes)
                Noter("coop: partner fx exception: disabling partner fx\n");
            EffetsCoupes = true;
        }
        return false;
    }
    EchecsEffets = 0;
    static unsigned Joues = 0;
    ++EffetsJoues;
    if (++Joues <= 3)
        Noter("coop: partner fx played (visual %s, sound %s, via %s)\n", VisuelObj ? Chemin(VisuelObj).c_str() : "none",
              SonObj ? Chemin(SonObj).c_str() : "none", Chemin(SupportEffet).c_str());
    return true;
}

// joue l'effet Modele.ChampVisuel.VisualEffect et le son Modele.ChampSon.AudioEffect (sans ChampVisuel : son seul)
bool JouerEffet(uintptr_t PC, uintptr_t Acteur, uintptr_t Modele, const char* ChampVisuel, const char* ChampSon,
                bool Etat = false, uint8_t Id = 0)
{
    int OV = 0, OS = 0;
    if (!Acteur || !Modele || !DecalagesEffet(OV, OS))
        return false;
    const uintptr_t DeV = ChampVisuel ? Decalage(Modele, ChampVisuel) : 0, DeS = Decalage(Modele, ChampSon);
    if ((ChampVisuel && !DeV) || !DeS)
        return false;
    return JouerEffetObjets(PC, Acteur, DeV ? A<uintptr_t>(Modele + DeV + OV) : 0, A<uintptr_t>(Modele + DeS + OS), Etat, Id);
}

// arrête l'effet d'état Id joué sur Acteur
void StopperEtat(uintptr_t PC, uintptr_t Acteur, uint8_t Id)
{
    if (!ObjetToujoursLa(PC) || !ObjetToujoursLa(Acteur) || !SupportEffetValide(SupportEffet))
        return;
    const uintptr_t F = Champ(Classe(PC), "ClientScriptedStopStateEffect");
    const uintptr_t PA = F ? Champ(F, "InActor") : 0, PI = F ? Champ(F, "PlayEffectInterface") : 0,
                    PR = F ? Champ(F, "StopRequestID") : 0;
    if (!PA || !PI || !PR)
        return;
    std::vector<unsigned char> Parms(A<unsigned short>(F + OfsParmsSize) + 16, 0);
    memcpy(Parms.data() + A<int>(PA + OfsOffset), &Acteur, sizeof(Acteur));
    memcpy(Parms.data() + A<int>(PI + OfsOffset), &SupportEffet, sizeof(SupportEffet));
    Parms[A<int>(PR + OfsOffset)] = Id;
    ProcessEventProtege(PC, F, Parms.data());
}

// Effets dont le choix dépend du tireur : XEffectSelectorFirstOrThirdPerson (vu par le tireur ou de l'extérieur) ne
// reconnaît pas l'acteur de l'arme de la marionnette, et ne jouait rien : l'éclair du fusil à pompe
// (ShotgunMuzzle_TP_FX) n'apparaissait pas, celui de la mitrailleuse (particules sans aiguillage) si. On prend
// l'effet vu de l'extérieur, à travers les XEffectMultiple à un seul effet.
uintptr_t VuDeLoin(uintptr_t Effet)
{
    for (int Tour = 0; Effet && Tour < 8; ++Tour)
    {
        if (EstA(Effet, "XEffectSelectorFirstOrThirdPerson"))
            Effet = LireObjet(Effet, "ThirdPersonEffect");
        else if (EstA(Effet, "XEffectMultiple"))
        {
            const uintptr_t D = Decalage(Effet, "Effects");
            const TableauObjets* T = D ? &A<TableauObjets>(Effet + D) : nullptr;
            if (!T || T->Num != 1 || !T->Data[0] || !EstA(T->Data[0], "XEffectSelectorFirstOrThirdPerson"))
                break;
            Effet = T->Data[0];
        }
        else
            break;
    }
    return Effet;
}

void JouerTir(uintptr_t PC)
{
    int OV = 0, OS = 0;
    const uintptr_t D = ModeleArme ? Decalage(ModeleArme, "MuzzleFlashPrimary") : 0;
    if (!D || !DecalagesEffet(OV, OS))
        return;
    const uintptr_t Visuel = A<uintptr_t>(ModeleArme + D + OV), Loin = VuDeLoin(Visuel);
    static uintptr_t Dit = 0;
    if (Loin != Visuel && Dit != Visuel)
    {
        Dit = Visuel;
        Noter("coop: muzzle flash %s: 3rd-person effect %s\n", Chemin(Visuel).c_str(), Loin ? Chemin(Loin).c_str() : "none");
    }
    JouerEffetObjets(PC, ActeurArme, Loin, A<uintptr_t>(ModeleArme + D + OS));
}

// --- toniques du partenaire -------------------------------------------------------------------------------------
// Un lancer : l'éclat du modèle à la première personne (MuzzleFlashPrimary, par ex. Mesmerize_HandCharge_muzzleFlash) et
// le son du relâchement (FireStopEffect), joués sur un acteur sans maillage posé sur l'os L_Grip de la marionnette,
// tourné vers son regard. Les effets « CamFX » (FireStartEffect...) agiraient sur notre caméra : pas ceux-là.
uintptr_t TrouverModeleVigueur(uint32_t E, double Maintenant)
{
    const uintptr_t O = ChercherRessource(ModelesVigueurs, E, Maintenant,
                                          [](uintptr_t M) { return EstA(M, "XWeaponModelFirstPerson"); });
    if (!O)
        Noter("coop: vigors: partner vigor model not loaded (%u known)\n",
              static_cast<unsigned>(ModelesVigueurs.size()));
    return O;
}

// Les visuels des toniques sont faits pour la première personne : un « éclat » qui est un effet d'écran (particules
// sur l'objectif) et des matériaux posés sur les mains, rien de visible de l'extérieur. On reprend seulement leurs
// systèmes de particules (XEffectParticle, en descendant dans XEffectMultiple et le sélecteur première/troisième
// personne), par ex. FX_Mesmerize.Mes_Charge_Lvl1_par pour Possession, sans les effets d'écran ni de caméra.
void CollecterParticules(uintptr_t Effet, std::vector<uintptr_t>& Sortie, int Profondeur = 0)
{
    if (!Effet || Profondeur > 4 || EstA(Effet, "XEffectCameraLensParticle"))
        return;
    if (EstA(Effet, "XEffectParticle"))
    {
        if (const uintptr_t PS = LireObjet(Effet, "ParticleSystem"))
            if (std::find(Sortie.begin(), Sortie.end(), PS) == Sortie.end())
                Sortie.push_back(PS);
        return;
    }
    if (EstA(Effet, "XEffectMultiple"))
    {
        if (const uintptr_t D = Decalage(Effet, "Effects"))
        {
            const TableauObjets& T = A<TableauObjets>(Effet + D);
            for (int I = 0; I < T.Num && I < 32; ++I)
                CollecterParticules(T.Data[I], Sortie, Profondeur + 1);
        }
        return;
    }
    if (EstA(Effet, "XEffectSelectorFirstOrThirdPerson"))
    {
        CollecterParticules(LireObjet(Effet, "ThirdPersonEffect"), Sortie, Profondeur + 1);
        CollecterParticules(LireObjet(Effet, "FirstPersonEffect"), Sortie, Profondeur + 1);
    }
    if (EstA(Effet, "XEffectSelectorMaterial"))  // par ex. l'effet de vol de Possession
        CollecterParticules(LireObjet(Effet, "DefaultEffect"), Sortie, Profondeur + 1);
}

// VisualEffect de la structure d'effets Modele.NomChamp (FireLoopEffect...)
uintptr_t EffetVisuel(uintptr_t Modele, const char* NomChamp)
{
    const uintptr_t P = Champ(Classe(Modele), NomChamp);
    const uintptr_t Struct_ = P ? A<uintptr_t>(P + OfsInner) : 0;
    const uintptr_t V = Struct_ ? Champ(Struct_, "VisualEffect") : 0;
    return V ? A<uintptr_t>(Modele + A<int>(P + OfsOffset) + A<int>(V + OfsOffset)) : 0;
}

const std::vector<uintptr_t>& ParticulesDe(uintptr_t Modele)
{
    auto I = ParticulesVigueurs.find(Modele);
    if (I != ParticulesVigueurs.end())
    {
        bool Valides = true;
        for (const uintptr_t S : I->second)
            if (!ObjetToujoursLa(S))
            {
                Valides = false;
                break;
            }
        if (Valides)
            return I->second;
        ParticulesVigueurs.erase(I);
    }
    // Systèmes vus de l'extérieur, par tonique (nom du modèle à la première personne) : ceux des modèles sont faits pour
    // la main à l'écran et ne se voient pas de loin. Vérifiés à l'image : Possession, Devil's Kiss ; les autres sont
    // pris dans les effets d'ennemis ou d'impact du même tonique, s'ils sont chargés ici.
    static const struct
    {
        const char* Tonique;
        const char* Systemes[2];
    } Choix[] = {{"Enrage", {"FX_Mesmerize.MesmerizeBurst_par"}},
                 {"Incinerate", {"FX_Incinerate.Flame_par"}},
                 {"RollingThunder", {"FX_Incinerate.broncoStorm_wave_par"}},
                 {"MurderOfCrows", {"FX_MoCman.crow_poof_par"}},
                 {"VoltSwarm", {"FX_VoltSwarm.ElectroBolt_MuzzleFlash_par", "FX_VoltSwarm.StEMuzzleFlash_par"}},
                 {"Undertow", {"FX_Undertow.UT_Push_Impact_Par"}},
                 {"ReturnToSender", {"FX_RtS.magnet.RtS_magnet_Explode_par"}}};
    std::vector<uintptr_t> PS;
    const std::string NomModele = Nom(Modele);
    for (const auto& C : Choix)
        if (NomModele.find(C.Tonique) != std::string::npos)
            for (const char* S : C.Systemes)
                if (S && PS.empty())
                    if (const uintptr_t O = ResoudreVite(S))
                        PS.push_back(O);
    if (PS.empty())  // tonique inconnu ou systèmes pas chargés : ceux du modèle, peut-être peu visibles
        for (const char* C : {"FireLoopEffect", "FireStartLoopEffect", "MuzzleFlashPrimary"})
            CollecterParticules(EffetVisuel(Modele, C), PS);
    std::string Noms;
    for (const uintptr_t S : PS)
        Noms += " " + Chemin(S);
    Noter("coop: vigors: %s -> particles%s\n", Chemin(Modele).c_str(), Noms.empty() ? " aucune" : Noms.c_str());
    return ParticulesVigueurs[Modele] = PS;
}

// un composant de particules de l'EmitterPool du monde, rattaché à Acteur (sans propriétaire, il ne s'affiche pas) et
// allumé à Position (monde). Il garde sa position absolue : rattaché en relatif, il restait à l'endroit du rattachement
// au lieu de suivre l'acteur. Toniques le recolle à la main à chaque image.
void PlacerParticules(uintptr_t C, const float* Position);

uintptr_t AllumerParticules(uintptr_t Acteur, uintptr_t PS, const float* Position)
{
    if (!ObjetToujoursLa(Acteur) || !ObjetToujoursLa(PS))
        return 0;
    const uintptr_t WI = WorldInfo();
    const uintptr_t Pool = WI ? LireObjet(WI, "MyEmitterPool") : 0;
    const uintptr_t FPris = Pool ? Champ(Classe(Pool), "GetPooledComponent") : 0;
    const uintptr_t FAttache = Champ(Classe(Acteur), "AttachComponent");
    if (!FPris || !FAttache)
        return 0;
    const uintptr_t PT = Champ(FPris, "EmitterTemplate"), PR = Champ(FPris, "ReturnValue");
    const uintptr_t PN = Champ(FAttache, "NewComponent");
    if (!PT || !PR || !PN)
        return 0;
    std::vector<unsigned char> Parms(A<unsigned short>(FPris + OfsParmsSize) + 16, 0);
    memcpy(Parms.data() + A<int>(PT + OfsOffset), &PS, sizeof(PS));
    if (!ProcessEventProtege(Pool, FPris, Parms.data()))
        return 0;
    uintptr_t C = 0;
    memcpy(&C, Parms.data() + A<int>(PR + OfsOffset), sizeof(C));
    if (!C)
        return 0;
    MettreBooleen(C, "AbsoluteTranslation", true);
    std::vector<unsigned char> PA(A<unsigned short>(FAttache + OfsParmsSize) + 16, 0);
    memcpy(PA.data() + A<int>(PN + OfsOffset), &C, sizeof(C));
    if (!ProcessEventProtege(Acteur, FAttache, PA.data()))
        return 0;
    PlacerParticules(C, Position);
    Appeler(C, "ActivateSystem", {"1"});
    return C;
}

void PlacerParticules(uintptr_t C, const float* Position)
{
    char Texte[96];
    sprintf_s(Texte, "%.2f,%.2f,%.2f", Position[0], Position[1], Position[2]);
    Appeler(C, "SetTranslation", {Texte});
}

// Arrêt en deux temps : à Fin, plus de nouvelles particules (DeactivateSystem) ; une seconde après, les restantes
// sont effacées (KillParticlesForced : les systèmes en boucle, comme les flammes, ne s'éteignaient pas sinon) et le
// composant est détaché (le réservoir le reprend).
void EteindreParticules(double Maintenant, bool Tout, const float* Position)
{
    for (size_t I = 0; I < ParticulesAllumees.size();)
    {
        Allume& A_ = ParticulesAllumees[I];
        const bool ANous = ObjetToujoursLa(A_.Composant) && A_.Proprietaire && ObjetToujoursLa(A_.Proprietaire) &&
                           LireObjet(A_.Composant, "Owner") == A_.Proprietaire;
        if (ANous && Position && !A_.Fixe && !Tout && Maintenant < A_.Fin + 1.0)
            PlacerParticules(A_.Composant, Position);
        if (ANous && !A_.Arret && (Tout || Maintenant >= A_.Fin))
        {
            Appeler(A_.Composant, "DeactivateSystem", {});
            A_.Arret = true;
        }
        if (!Tout && Maintenant < A_.Fin + 1.0)
        {
            ++I;
            continue;
        }
        if (ANous)
        {
            Appeler(A_.Composant, "KillParticlesForced", {});
            if (const uintptr_t FDetache = Champ(Classe(A_.Proprietaire), "DetachComponent"))
                if (const uintptr_t PD = Champ(FDetache, "ExComponent"))
                {
                    std::vector<unsigned char> P(A<unsigned short>(FDetache + OfsParmsSize) + 16, 0);
                    memcpy(P.data() + A<int>(PD + OfsOffset), &A_.Composant, sizeof(uintptr_t));
                    ProcessEventProtege(A_.Proprietaire, FDetache, P.data());
                }
        }
        ParticulesAllumees.erase(ParticulesAllumees.begin() + I);
    }
}

// Diagnostic (copies de test) : fichier scan.essai contenant une valeur N ; les champs int32 / float qui valent N dans
// le pion local, son tonique, son inventaire et le contrôleur sont notés dans coop.log, avec le pointeur natif de
// XWeapon.GetRawAmmoCount (recherche de l'emplacement des sels).
bool LireMot(uintptr_t Ad, uintptr_t& Sortie)
{
    __try
    {
        Sortie = *reinterpret_cast<uintptr_t*>(Ad);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

void ScanEssai(uintptr_t PC)
{
    static double Dernier = 0;
    const double Maintenant = Heure();
    if (MonRole != Role::Essai || Maintenant - Dernier < 0.5)
        return;
    Dernier = Maintenant;
    const std::wstring F = DossierDll() + L"scan.essai";
    FILE* Fi = _wfopen(F.c_str(), L"r");
    if (!Fi)
        return;
    int N = 0;
    fscanf_s(Fi, "%d", &N);
    fclose(Fi);
    DeleteFileW(F.c_str());
    const uintptr_t Pion = LireObjet(PC, "Pawn");
    const uintptr_t Ton = Pion ? LireObjet(Pion, "CurrentLHWeapon") : 0;
    const uintptr_t Inv = Pion ? LireObjet(Pion, "InvManager") : 0;
    if (const uintptr_t Fn = Ton ? Champ(Classe(Ton), "GetRawAmmoCount") : 0)
        for (uintptr_t I = 0x40; I < 0xC0; I += 4)
        {
            uintptr_t V = 0;
            if (LireMot(Fn + I, V) && V > 0x401000 && V < 0x1000000)
                Noter("coop: scan: GetRawAmmoCount +0x%x -> %p\n", static_cast<unsigned>(I), reinterpret_cast<void*>(V));
        }
    const struct { const char* Nom; uintptr_t O; uintptr_t Taille; } Objets[] = {
        {"pion", Pion, 0x3000}, {"tonique", Ton, 0x1000}, {"inventaire", Inv, 0x800}, {"controleur", PC, 0x3000}};
    for (const auto& O : Objets)
    {
        if (!O.O)
            continue;
        std::string Trouve;
        for (uintptr_t I = 0; I < O.Taille; I += 4)
        {
            uintptr_t V = 0;
            if (!LireMot(O.O + I, V))
                break;
            float Fl;
            memcpy(&Fl, &V, 4);
            char T[32];
            if (static_cast<int>(V) == N)
                sprintf_s(T, " i+0x%x", static_cast<unsigned>(I)), Trouve += T;
            else if (Fl == static_cast<float>(N) && N != 0)
                sprintf_s(T, " f+0x%x", static_cast<unsigned>(I)), Trouve += T;
        }
        Noter("coop: scan %d: %s (%s):%s\n", N, O.Nom, Chemin(O.O).c_str(), Trouve.empty() ? " rien" : Trouve.c_str());
    }
}

void Toniques(uintptr_t PC, double Maintenant)
{
    float Main[3] = {0, 0, 0};
    const bool MainPlacee = ActeurMainGauche && PlacerSurOs(ActeurMainGauche, "L_Grip", true, Main);
    EteindreParticules(Maintenant, false, MainPlacee ? Main : nullptr);
    if (!LancersConnus)
    {
        LancersVus = Apres.P.Lancers;  // lancers d'avant notre arrivée : on ne les rejoue pas
        LancersConnus = true;
        return;
    }
    // copies de test : fichier lancer.essai à côté de la DLL, comme un lancer du partenaire (sans dépenser ses sels)
    static double DernierEssai = 0;
    if (MonRole == Role::Essai && Maintenant - DernierEssai > 0.5)
    {
        DernierEssai = Maintenant;
        const std::wstring F = DossierDll() + L"lancer.essai";
        if (GetFileAttributesW(F.c_str()) != INVALID_FILE_ATTRIBUTES && DeleteFileW(F.c_str()))
            LancersVus = static_cast<uint16_t>(Apres.P.Lancers - 1);
    }
    if (LancersVus == Apres.P.Lancers)
        return;
    const uintptr_t Modele = Apres.P.Vigueur ? TrouverModeleVigueur(Apres.P.Vigueur, Maintenant) : 0;
    if (!Modele)
    {
        LancersVus = Apres.P.Lancers;
        return;
    }
    if (!ActeurMainGauche)
    {
        const float* L = reinterpret_cast<const float*>(Marionnette + OfsLoc);
        char Position[96], Section[16];
        sprintf_s(Position, "%.3f,%.3f,%.3f", L[0], L[1], L[2]);
        sprintf_s(Section, "%d", A<int32_t>(Marionnette + OfsSection));
        const std::string R = Appeler(PC, "Spawn", {"XCore.XReactiveSkeletalMeshActor", "None", "None", Position, "0,0,0", "None", "1", Section});
        const size_t I = R.find("\"ReturnValue\":\"");
        ActeurMainGauche = I == std::string::npos ? 0 : Resoudre(R.substr(I + 15, R.find('"', I + 15) - I - 15));
        if (!ActeurMainGauche)
        {
            Noter("coop: vigors: Spawn failed: %s\n", R.c_str());
            LancersVus = Apres.P.Lancers;
            return;
        }
        Appeler(ActeurMainGauche, "SetCollision", {"0", "0", "0"});
        MettreBooleen(ActeurMainGauche, "bCollideWorld", false);
        Noter("coop: vigors: left-hand actor %s\n", Chemin(ActeurMainGauche).c_str());
    }
    if (!PlacerSurOs(ActeurMainGauche, "L_Grip", true, Main))
    {
        LancersVus = Apres.P.Lancers;
        return;
    }
    int N = 0;
    for (; LancersVus != Apres.P.Lancers; ++LancersVus)
        if (N++ < 2)
            JouerEffet(PC, ActeurMainGauche, Modele, nullptr, "FireStopEffect");  // son du lancer seul
    // Les particules à la main faisaient doublon (et grossier) avec l'effet de vol du vrai projectile, désormais montré
    // (projectiles partagés) : seulement sur les copies de test, avec particules.essai.
    std::vector<uintptr_t> Systemes;
    if (MonRole == Role::Essai)  // copies de test : particules.essai (un chemin de ParticleSystem) remplace celles du tonique
        if (FILE* F = _wfopen((DossierDll() + L"particules.essai").c_str(), L"r"))
        {
            char Ligne[256] = {};
            fgets(Ligne, sizeof(Ligne), F);
            fclose(F);
            std::string Ch(Ligne);
            while (!Ch.empty() && (Ch.back() == '\n' || Ch.back() == '\r' || Ch.back() == ' '))
                Ch.pop_back();
            if (const uintptr_t PS = ResoudreVite(Ch))
                Systemes = {PS};
        }
    for (const uintptr_t PS : Systemes)
    {
        const uintptr_t C = AllumerParticules(ActeurMainGauche, PS, Main);
        if (C)
            ParticulesAllumees.push_back({C, Maintenant + 1.5, false, ActeurMainGauche, false});
        static int Notes = 0;
        if (Notes++ < 4)
            Noter("coop: vigors: particles %s %s (%s, owner %s)\n", Chemin(PS).c_str(), C ? "started" : "refused",
                  C ? Chemin(C).c_str() : "-", C ? Chemin(LireObjet(C, "Owner")).c_str() : "-");
    }
}

// --- aérotram du joueur ---------------------------------------------------------------------------------------------
// Pas de champ du jeu pour « sur un rail » que les scripts exposent (l'état vit dans les actions natives TBar) : on le
// déduit de la géométrie. Les rails chargés sont des SplineComponent posés sur des acteurs XTBarSpline* ; leurs points
// (SplineInfo, courbes d'Hermite, coordonnées du monde) sont échantillonnés et gardés, relus toutes les 15 s (les
// niveaux se chargent au fil du jeu). Le joueur est sur un rail quand il ne marche pas et que son centre est juste
// sous un tronçon (à 70 unités à l'horizontale, entre 0 et 300 sous lui). Les changements d'état sont notés avec la
// physique et l'écart mesurés, pour régler ces seuils sur une vraie course.
struct TronconRail
{
    float A[3], B[3];
};
std::vector<TronconRail> TronconsRail;
double DerniereLectureRails = -1e9;
uintptr_t MondeRails = 0;

void LireRails(double Maintenant)
{
    if (Monde() == MondeRails && Maintenant - DerniereLectureRails < 15.0)
        return;
    MondeRails = Monde();
    DerniereLectureRails = Maintenant;
    TronconsRail.clear();
    static uintptr_t ClasseSpline = 0;
    static int OfsPoints = -1, Taille = 0, OfsIn = 0, OfsOut = 0, OfsArrivee = 0, OfsDepart = 0;
    static std::unordered_map<uintptr_t, bool> ClassesPorteuses;  // classe de l'acteur -> XTBarSpline*
    for (int K = 0, N = NombreObjets(); K < N; ++K)
    {
        const uintptr_t O = ObjetNumero(K);
        if (O && !ClasseSaine(O))
            continue;
        if (!O || (A<unsigned>(O + OfsDrapeaux) & RF_ArchetypeObject))
            continue;
        if (!ClasseSpline)
        {
            if (Nom(Classe(O)) != "SplineComponent")
                continue;
            ClasseSpline = Classe(O);
            const uintptr_t PI = Champ(ClasseSpline, "SplineInfo");
            const uintptr_t SI = PI ? A<uintptr_t>(PI + OfsInner) : 0;
            const uintptr_t PP = SI ? Champ(SI, "Points") : 0;
            const uintptr_t Inner = PP ? A<uintptr_t>(PP + OfsInner) : 0;
            const uintptr_t SP = Inner ? A<uintptr_t>(Inner + OfsInner) : 0;
            if (!SP)
                return;
            OfsPoints = A<int>(PI + OfsOffset) + A<int>(PP + OfsOffset);
            Taille = A<int>(Inner + OfsElementSize);
            OfsIn = A<int>(Champ(SP, "InVal") + OfsOffset);
            OfsOut = A<int>(Champ(SP, "OutVal") + OfsOffset);
            OfsArrivee = A<int>(Champ(SP, "ArriveTangent") + OfsOffset);
            OfsDepart = A<int>(Champ(SP, "LeaveTangent") + OfsOffset);
        }
        if (Classe(O) != ClasseSpline)
            continue;
        const uintptr_t Porteur = A<uintptr_t>(O + OfsOuter);
        if (!Porteur)
            continue;
        auto I = ClassesPorteuses.find(Classe(Porteur));
        if (I == ClassesPorteuses.end())
            I = ClassesPorteuses.emplace(Classe(Porteur), Nom(Classe(Porteur)).rfind("XTBarSpline", 0) == 0).first;
        if (!I->second)
            continue;
        const TableauObjets& T = A<TableauObjets>(O + OfsPoints);
        for (int J = 0; J + 1 < T.Num && T.Data && Taille > 0; ++J)
        {
            const uintptr_t E0 = reinterpret_cast<uintptr_t>(T.Data) + J * Taille, E1 = E0 + Taille;
            const float* P0 = reinterpret_cast<const float*>(E0 + OfsOut);
            const float* P1 = reinterpret_cast<const float*>(E1 + OfsOut);
            const float* M0 = reinterpret_cast<const float*>(E0 + OfsDepart);
            const float* M1 = reinterpret_cast<const float*>(E1 + OfsArrivee);
            float Avant_[3] = {P0[0], P0[1], P0[2]};
            for (int K2 = 1; K2 <= 16; ++K2)
            {
                const float t = K2 / 16.0f, t2 = t * t, t3 = t2 * t;
                const float H0 = 2 * t3 - 3 * t2 + 1, H1 = t3 - 2 * t2 + t, H2 = -2 * t3 + 3 * t2, H3 = t3 - t2;
                TronconRail R{};
                for (int D = 0; D < 3; ++D)
                {
                    R.A[D] = Avant_[D];
                    R.B[D] = H0 * P0[D] + H1 * M0[D] + H2 * P1[D] + H3 * M1[D];
                    Avant_[D] = R.B[D];
                }
                TronconsRail.push_back(R);
            }
        }
    }
    static size_t Notes = 0;
    if (Notes++ < 3)
        Noter("coop: sky-line: %u rail segments loaded\n", static_cast<unsigned>(TronconsRail.size()));
}

bool SurUnRail(uintptr_t Pion, double Maintenant)
{
    const uintptr_t DP = Decalage(Pion, "Physics"), DL = Decalage(Pion, "XPrivateLocalLocation"),
                    DS = Decalage(Pion, "XFloatingSectionIndex");
    if (!DP || !DL)
        return false;
    const uint8_t Physique = A<uint8_t>(Pion + DP);
    static bool Avant_ = false;
    if (Physique == 1)  // PHYS_Walking : au sol
    {
        if (Avant_)
            Noter("coop: sky-line: detached (physics 1)\n");
        return Avant_ = false;
    }
    LireRails(Maintenant);
    double Pos[3] = {A<float>(Pion + DL), A<float>(Pion + DL + 4), A<float>(Pion + DL + 8)};
    const int Section = DS ? A<int32_t>(Pion + DS) : 0;
    if (Section)
        if (const float* M = MatriceSection(Section))
        {
            double Monde_[3];
            ParSection(M, Pos, Monde_, true);
            memcpy(Pos, Monde_, sizeof(Pos));
        }
    double Meilleur = 1e9, Hauteur = 0;
    for (const TronconRail& R : TronconsRail)
    {
        const double AX = R.B[0] - R.A[0], AY = R.B[1] - R.A[1];
        const double L2 = AX * AX + AY * AY;
        const double U = L2 > 1 ? std::clamp(((Pos[0] - R.A[0]) * AX + (Pos[1] - R.A[1]) * AY) / L2, 0.0, 1.0) : 0.0;
        const double X = R.A[0] + U * AX, Y = R.A[1] + U * AY, Z = R.A[2] + U * (R.B[2] - R.A[2]);
        const double D = std::hypot(Pos[0] - X, Pos[1] - Y);
        if (D < Meilleur && Z - Pos[2] > -60 && Z - Pos[2] < 300)
        {
            Meilleur = D;
            Hauteur = Z - Pos[2];
        }
    }
    const bool Sur = Meilleur < 70;
    if (Sur != Avant_)
        Noter("coop: sky-line: %s (physics %u, rail %.0f units horiz, %.0f above)\n",
              Sur ? "on sky-line" : "off sky-line", Physique, Meilleur, Hauteur);
    return Avant_ = Sur;
}

// --- balles du partenaire : recul ---------------------------------------------------------------------------
// Les impacts ne sont pas rejoués ici : le point « d'arrivée » de la balle que garde l'arme
// (XWeapon.LastTraceShotEndLocation, envoyé dans le paquet de pose) est le bout de sa portée (3 000 unités pour le fusil
// à pompe), pas le point touché ; le jeu, en réseau, refaisait le tracé chez chaque joueur, et les scripts n'ont pas de
// tracé de rayon. L'effet d'impact joué là partait dans le vide, loin derrière le sol ou le mur visé. Ce sont les
// particules d'impact que le jeu du tireur allume au vrai point touché qui sont relayées (voir les effets de zone).
void Balle(double Maintenant)
{
    DernierRecul = Maintenant;
    // Pas de traçante : celles du jeu vues de l'extérieur (TracerThirdPerson_par) sont des faisceaux dont le point
    // d'arrivée se règle par SetBeamTargetPoint, une fonction native que les scripts n'exposent pas ; sans elle, le
    // faisceau vise un point fixe du monde (9000, 9000, 9000).
}

void ArmeEtTirs(uintptr_t PC, double Maintenant)
{
    MontrerArme(PC, Maintenant);
    PlacerArme();
    // sur l'aérotram, la marionnette a la pose sans arme des PNJ : l'arme est cachée (l'acteur reste en place)
    static bool ArmeRangee = false;
    const bool Ranger_ = (Apres.P.Etats & SurRail) != 0;
    if (ActeurArme && Ranger_ != ArmeRangee)
    {
        ArmeRangee = Ranger_;
        // l'acteur et son maillage : le maillage, montré à part (MontrerArme), restait visible sinon
        Appeler(ActeurArme, "SetHidden", {Ranger_ || Cachee ? "1" : "0"});
        if (const uintptr_t Maillage = LireObjet(ActeurArme, "SkeletalMeshComponent"))
            Appeler(Maillage, "SetHidden", {Ranger_ || Cachee ? "1" : "0"});
    }
    // et le crochet du jeu (celui que le pion porte à l'os L_Grip, vu de l'extérieur) dans la main levée, sur un acteur à
    // maillage comme l'arme, créé au premier rail et gardé
    if (Ranger_ && !ActeurCrochet && Marionnette)
        if (const uintptr_t Maillage = ResoudreVite("Transit_Hook.TransitHook_RIG"))
        {
            const float* L = reinterpret_cast<const float*>(Marionnette + OfsLoc);
            char Position[96], Section[16];
            sprintf_s(Position, "%.3f,%.3f,%.3f", L[0], L[1], L[2]);
            sprintf_s(Section, "%d", A<int32_t>(Marionnette + OfsSection));
            const std::string R = Appeler(PC, "Spawn", {"XCore.XReactiveSkeletalMeshActor", "None", "None", Position, "0,0,0", "None", "1", Section});
            const size_t I = R.find("\"ReturnValue\":\"");
            ActeurCrochet = I == std::string::npos ? 0 : Resoudre(R.substr(I + 15, R.find('"', I + 15) - I - 15));
            if (ActeurCrochet)
            {
                Appeler(ActeurCrochet, "SetCollision", {"0", "0", "0"});
                MettreBooleen(ActeurCrochet, "bCollideWorld", false);
                if (const uintptr_t C = LireObjet(ActeurCrochet, "SkeletalMeshComponent"))
                    Appeler(C, "SetSkeletalMesh", {Chemin(Maillage)});
            }
            Noter("coop: sky-line: puppet skyhook %s\n", ActeurCrochet ? "spawned" : "failed");
        }
    static bool CrochetVisible = false;
    const bool Voir = Ranger_ && !Cachee;
    if (ActeurCrochet && Voir != CrochetVisible)
    {
        CrochetVisible = Voir;
        Appeler(ActeurCrochet, "SetHidden", {Voir ? "0" : "1"});
        if (const uintptr_t Maillage = LireObjet(ActeurCrochet, "SkeletalMeshComponent"))
            Appeler(Maillage, "SetHidden", {Voir ? "0" : "1"});
    }
    if (ActeurCrochet && Voir)
        PlacerSurOs(ActeurCrochet, "L_Grip", false);
    if (!TirsConnus)
    {
        TirsVus = Apres.P.Tirs;  // tirs d'avant notre arrivée : on ne les rejoue pas
        TirsConnus = true;
        return;
    }
    for (int N = 0; TirsVus != Apres.P.Tirs; ++TirsVus)
        if (N++ < 3)  // rafale en retard (paquets groupés) : trois effets suffisent
        {
            JouerTir(PC);
            Balle(Maintenant);
            static bool Dit = false;  // repère des essais (outils/essai_arme.py)
            if (!Dit)
                Noter("coop: first partner shot replayed (%s)\n", ModeleArme ? Chemin(ModeleArme).c_str() : "unknown weapon");
            Dit = true;
        }
    Toniques(PC, Maintenant);
}

// --- F8 : rejoindre le partenaire ----------------------------------------------------------------------------
// Pour se regrouper (l'un est en retard, bloqué, ou tombé) : le joueur local est placé 90 unités derrière le partenaire,
// dans sa section flottante. Seulement si le jeu est au premier plan ; copies de test : fichier rejoindre.demande.
double DerniereDemande = 0;

bool DemandeRejoindre(double Maintenant)
{
    if (Maintenant - DerniereDemande < 1.0)
        return false;
    bool Demande = false;
    DWORD Processus = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &Processus);
    if (Processus == GetCurrentProcessId() && (GetAsyncKeyState(VK_F8) & 0x8000))
        Demande = true;
    if (!Demande && MonRole == Role::Essai)
    {
        const std::wstring F = DossierDll() + L"rejoindre.demande";
        if (GetFileAttributesW(F.c_str()) != INVALID_FILE_ATTRIBUTES)
        {
            DeleteFileW(F.c_str());
            Demande = true;
        }
    }
    if (Demande)
        DerniereDemande = Maintenant;
    return Demande;
}

void Rejoindre(uintptr_t Pion)
{
    const Paquet& P = Apres.P;
    const uintptr_t L = Decalage(Pion, "XPrivateLocalLocation"), S = Decalage(Pion, "XFloatingSectionIndex");
    const uintptr_t Deplacer = Champ(Classe(Pion), "MoveToFloatingSection");
    const uintptr_t MettreAJour = Champ(Classe(Pion), "ForceUpdateComponents");
    if (!L || !S || !Deplacer || !MettreAJour || ParmsForceUpdate.empty())
        return;
    if (A<int32_t>(Pion + S) != P.Section)
    {
        struct { int Index; } Parms{P.Section};
        ProcessEvent(Pion, Deplacer, &Parms);
    }
    const double Cap = P.Rotation[1] * 3.14159265358979323846 / 32768.0;
    float* Loc = reinterpret_cast<float*>(Pion + L);
    Loc[0] = static_cast<float>(P.Position[0] - 90.0 * std::cos(Cap));
    Loc[1] = static_cast<float>(P.Position[1] - 90.0 * std::sin(Cap));
    Loc[2] = P.Position[2] - DecalagePieds + 10.0f;  // la pose reçue est aux pieds : centre du pion local au-dessus
    ProcessEvent(Pion, MettreAJour, ParmsForceUpdate.data());
    Noter("coop: warped to partner (section %d, %.0f %.0f %.0f)\n", P.Section, Loc[0], Loc[1], Loc[2]);
}

// --- ennemis partagés (« mondes jumeaux ») --------------------------------------------------------------------
// Chaque copie fait tourner sa propre IA ; on n'échange que les dégâts et les morts, par générateur :
// SpawnInfo.ContainingLevelName + NameOfSpawner (par ex. S_TWN_Station_Game.XAIScriptedSpawner_3). Sans
// générateur : archétype et point d'apparition arrondi.
// On compte les morts par générateur, sans numéroter les pions : le jeu remplace parfois des ennemis vivants
// d'une seule copie (retour du joueur après sa mort...), et un rang « #2 » d'un côté ne retrouvait plus le « #1 » de
// l'autre. Si le partenaire a plus de morts pour un générateur, l'ennemi de ce générateur est tué ici par XKilledBy
// (lui-même comme tueur : None lève une exception), dès qu'il existe : si le partenaire est en avance, l'ennemi
// meurt à son apparition. Les dégâts portent sur l'ennemi en vie (même nombre de morts des deux côtés) : chaque copie
// envoie le cumul qu'elle lui a fait, un paquet perdu ne perd rien. À la réception, la part pas encore appliquée est
// retirée de XShield puis de XHealth.
struct Ennemi  // un générateur
{
    std::string Cle;
    int MortsLocales = 0, MortsDistantes = 0;
    float DegatsLocaux = 0;   // cumul des dégâts faits ici à l'ennemi en vie (envoyé avec MortsLocales)
    float DegatsDistants = 0; // cumul reçu du partenaire pour son ennemi en vie (numéro MortsDistantes)
    float Appliques = 0;      // part de DegatsDistants déjà retirée ici
    bool Present = false;
    double Change = -1e9;     // heure du dernier changement à envoyer (dégâts faits ici, mort)
};
struct PionConnu
{
    uint32_t Id;
    int NomIndice, NomNumero;  // le même pointeur peut resservir à un autre objet après le ramasse-miettes
    bool Ignorer;              // pion d'un joueur
    float Vu = -1;             // derniers points (bouclier + vie) vus ici, après nos propres écritures
    float VuBouclier = 0;      // dont le bouclier
    float MaxPv = 0.0f, MaxBouclier = 0.0f;
    double DernierDegatHeure = -1e9;
    bool Mort = false;
};
std::unordered_map<uint32_t, Ennemi> Ennemis;
std::unordered_map<uintptr_t, PionConnu> PionsConnus;
uintptr_t MondeEnnemis = 0;
uintptr_t OfsSante = 0, OfsBouclier = 0, OfsPionSuivant = 0, OfsSpawnInfo = 0, OfsNiveau = 0, OfsGenerateur = 0, OfsApparition = 0,
          OfsControleur = 0, OfsListePions = 0;
uint32_t SequenceEnnemis = 0;
size_t RotationEnvoi = 0;
double DernierEnvoiEnnemis = 0;
unsigned TuesIci = 0, TuesParPartenaire = 0, DegatsRecus = 0;
std::vector<uintptr_t> TourellesSansDegats;  // tourelles possédées chez le partenaire, recopiées ici (voir tourelles)
unsigned TouchesTourelleAnnulees = 0;
uintptr_t OfsDernierBlesseur = 0;

// dernier coup reçu d'une tourelle recopiée : ses balles touchent ici sans blesser (seule celle du partenaire blesse,
// et ses dégâts arrivent par le partage)
bool BlesseParTourelleRecopiee(uintptr_t P)
{
    if (TourellesSansDegats.empty())
        return false;
    if (!OfsDernierBlesseur)
        OfsDernierBlesseur = Decalage(P, "LastDamager");
    return OfsDernierBlesseur && std::find(TourellesSansDegats.begin(), TourellesSansDegats.end(),
                                           A<uintptr_t>(P + OfsDernierBlesseur)) != TourellesSansDegats.end();
}

bool PreparerOffsetsEnnemis(uintptr_t Pion, uintptr_t WI)
{
    if (OfsSante)
        return true;
    const uintptr_t C = Classe(Pion);
    const uintptr_t SI = Champ(C, "SpawnInfo"), SL = Champ(C, "SpawnLocation");
    const uintptr_t Niveau = SI ? Champ(A<uintptr_t>(SI + OfsInner), "ContainingLevelName") : 0;
    const uintptr_t Generateur = SI ? Champ(A<uintptr_t>(SI + OfsInner), "NameOfSpawner") : 0;
    OfsPionSuivant = Decalage(Pion, "NextPawn");
    OfsControleur = Decalage(Pion, "Controller");
    OfsListePions = Decalage(WI, "PawnList");
    if (!SI || !SL || !Niveau || !Generateur || !OfsPionSuivant || !OfsControleur || !OfsListePions ||
        !Decalage(Pion, "XHealth"))
        return false;
    OfsSpawnInfo = A<int>(SI + OfsOffset);
    OfsNiveau = A<int>(Niveau + OfsOffset);
    OfsGenerateur = A<int>(Generateur + OfsOffset);
    OfsApparition = A<int>(SL + OfsOffset);  // FFloatingLocation : LocalVector en tête
    OfsBouclier = Decalage(Pion, "XShield");  // facultatif : sans lui, seule la vie est partagée
    OfsSante = Decalage(Pion, "XHealth");
    return true;
}

uint32_t Identifier(uintptr_t Pion, std::string& Cle)
{
    const std::string Niveau = TexteFName(Pion + OfsSpawnInfo + OfsNiveau);
    const std::string Generateur = TexteFName(Pion + OfsSpawnInfo + OfsGenerateur);
    if (Generateur != "None")
        Cle = Niveau + "." + Generateur;
    else
    {
        const float* L = reinterpret_cast<const float*>(Pion + OfsApparition);
        char T[64];
        sprintf_s(T, "@%d,%d,%d", static_cast<int>(std::lround(L[0] / 64)), static_cast<int>(std::lround(L[1] / 64)),
                  static_cast<int>(std::lround(L[2] / 64)));
        Cle = Chemin(LireObjet(Pion, "ObjectArchetype")) + T;
    }
    return Empreinte(Cle);
}

void Tuer(uintptr_t Pion)
{
    char Moi_[16];
    sprintf_s(Moi_, "0x%08x", static_cast<unsigned>(Pion));
    Appeler(Pion, "XKilledBy", {Moi_});
}

void TraiterEnnemis(const PaquetEnnemis& P)
{
    if (P.Monde != Empreinte(NomDuMonde()))
        return;  // partenaire dans un autre monde (menu, chargement)
    ++Recus;
    for (int I = 0; I < P.Nombre; ++I)
    {
        if (!std::isfinite(P.E[I].Degats) || P.E[I].Degats < 0 || P.E[I].Degats > 1e7f)
            continue;
        Ennemi& E = Ennemis[P.E[I].Id];
        const int Morts = P.E[I].Morts;
        if (Morts > E.MortsDistantes)
        {
            E.MortsDistantes = Morts;  // le partenaire est passé à l'ennemi suivant de ce générateur
            E.DegatsDistants = P.E[I].Degats;
        }
        else if (Morts == E.MortsDistantes && P.E[I].Degats > E.DegatsDistants)
            E.DegatsDistants = P.E[I].Degats;
    }
}

// partenaire relancé : ses compteurs repartent de zéro, les nôtres aussi (ses ennemis sont réapparus ; un mort d'avant
// ne doit plus rien tuer, ni chez lui ni ici)
void RepartirEnnemis(double Maintenant)
{
    for (auto& [Id, E] : Ennemis)
    {
        E.MortsLocales = E.MortsDistantes = 0;
        E.DegatsLocaux = E.DegatsDistants = E.Appliques = 0;
        E.Change = Maintenant;
    }
}

// un ennemi de ce générateur vient de mourir ici : on passe au suivant
void CompterMort(Ennemi& E, PionConnu& K, double Maintenant)
{
    K.Mort = true;
    ++E.MortsLocales;
    E.DegatsLocaux = 0;
    E.Appliques = 0;
    if (E.MortsDistantes < E.MortsLocales)
        E.DegatsDistants = 0;  // les dégâts reçus portaient sur l'ennemi mort
    E.Change = Maintenant;
}

// à chaque image : dégâts faits ici, dégâts et morts venus du partenaire
// --- positions des ennemis (synchronisation souple) -----------------------------------------------------------------
// Chaque copie fait tourner son IA ; sans correction, un même ennemi finit à deux endroits différents (chaque IA
// poursuit son propre joueur). L'hôte (copie 0, ou rôle hôte) fait foi : il envoie 15 fois par seconde la position, la
// vitesse et le cap de ses ennemis vivants (paquet « BICX », les 30 plus proches de lui). Chez l'autre, l'ennemi est
// piloté à chaque image : sa position glisse vers celle de l'hôte (prolongée par la vitesse depuis la réception) et son
// cap suit celui de l'hôte ; au-delà de 4 m d'écart il est replacé d'un coup. Son IA garde la main sur le reste (tirs
// sur le joueur d'ici, visée, animations) : les ennemis avancent par leurs animations (écrire Velocity ne fait pas
// courir), donc un ennemi qui veut aller ailleurs qu'à l'hôte court sur place. Pas de pilotage hors de la marche
// (soulevé, projeté, poupée de chiffon par un tonique d'ici) : il reprend à son retour au sol.
// Mesuré (TWN3, outils/ecart_ennemis.py) : avec l'ancien replacement (toutes les 1,5 s au-delà de 2,5 m), écart médian
// 2,4 m, 90 % sous 8,5 m, jusqu'à 18 m ; piloté, médian 3 cm, 90 % sous 25 cm, au plus 70 cm.
// Depuis la v18 (étape 2), un ennemi en combat chez l'hôte n'a plus de cerveau chez le client : voir PiloterEnnemi.
constexpr uint32_t MagiquePositions = 0x58434942;  // « BICX »
constexpr int MaxPositions = 18;                    // 1008 octets
constexpr double PeriodePositions = 1.0 / 15.0;
constexpr double EcartReplacement = 400;
constexpr uint8_t EnCombat = 1,   // perception en attaque chez l'hôte
                  Scripte = 2,    // séquence de scénario en cours (PlayingScriptedSequence)
                  Doublon = 4,    // plusieurs ennemis vivants du même générateur : même Id, on ne les distingue pas
                  Pilotable = 8,  // l'hôte propose de couper le cerveau de cet ennemi chez le client
                  EnnemiAccroupi = 16,  // accroupi chez l'hôte (à couvert) : recopié sur l'ennemi sans cerveau (v20)
                  EnnemiPossede = 32;   // possessed (Plasmid_Enrage) on host
// Genre du dernier tir (v19) : sa cible chez l'hôte, et s'il s'agit d'un coup de mêlée
constexpr uint8_t VersPartenaire = 1,  // la marionnette du client (le joueur du client)
                  VersHote = 2,        // le joueur de l'hôte (sa marionnette chez le client)
                  Melee = 4;
#pragma pack(push, 1)
struct EntreePosition
{
    uint32_t Id;
    float Position[3];
    float Vitesse[3];
    int16_t Section;
    uint16_t Lacet;
    uint8_t Drapeaux;
    uint8_t Rang;            // morts de ce générateur chez l'hôte : même ennemi des deux côtés si le client en a autant
    uint16_t Tirs;           // tirs de cet ennemi chez l'hôte (rejoués en effets chez le client)
    float DegatsPartenaire;  // cumul des dégâts que cet ennemi a faits à la marionnette du client, chez l'hôte
    int16_t Vise[3];         // dernier tir : point visé moins le centre de la cible (pieds + 90), en unités
    uint8_t Genre;           // dernier tir : VersPartenaire, VersHote (0 : autre cible), Melee
    uint8_t ActionNumero;    // compté à chaque nouvelle action chez l'hôte (v23, voir actions des ennemis)
    uint16_t DegatsMelee;    // part mêlée du cumul DegatsPartenaire, arrondie, modulo 65536 (la matraque tirée ici
                             // par StartFire ne blesse pas : ces dégâts restent décidés par l'hôte)
    uint32_t Action;         // action en cours chez l'hôte : empreinte du nom de sa séquence (0 : aucune)
    uint8_t Allure;          // modèle de mouvement chez l'hôte (v24) : pédalage (2 : à reculons), type de mouvement,
                             // arrivé, intention (voir allure des ennemis)
    uint8_t Signes;          // SigneFreine (v25) : l'ennemi de l'hôte n'accélère plus (il s'arrête, ou une animation le
                             // porte : pas de marche) ; SignePivote (v26) : il pivote sur place (séquence TurnInPlace)
    uint8_t Faction;         // host FactionID when possessed (for Possession faction sync on client)
};
constexpr uint8_t SigneFreine = 1, SignePivote = 2;
struct PaquetPositions
{
    uint32_t Magique;
    uint32_t Version;
    uint32_t Copie;
    uint32_t Monde;
    uint32_t Numero;  // compté à chaque envoi (v27) : un paquet plus ancien que le dernier reçu est écarté (voir
                      // TraiterPositions)
    uint16_t Nombre;
    EntreePosition E[MaxPositions];
};
#pragma pack(pop)
static_assert(sizeof(PaquetPositions) <= TailleMaxPaquet, "paquet de positions trop grand pour le tampon");

// --- actions des ennemis (v23) ---------------------------------------------------------------------------------------
// Chez le client, l'ennemi sans cerveau marche, s'accroupit et tire comme chez l'hôte, mais ses autres animations
// (rechargement, manœuvres vers une position de tir, pas de côté, provocation, coups de mêlée, réactions aux coups)
// ne jouaient que chez l'hôte (relevé par anims.essai, 30 s de combat à la gare). Les ennemis sont animés par un
// réseau Morpheme (XMorphemeNetwork, en Animations du maillage). L'hôte relève à chaque image les séquences en cours
// de chaque ennemi (CurrentlyActiveSequences) ; une séquence d'action (ni locomotion, ni accroupi, ni visée, ni tir,
// que la vraie arme joue déjà ici, ni mort) qui apparaît est envoyée avec la position : empreinte de son nom et numéro.
// Le client la joue sur le nœud Matinee du réseau (SlotNode, AnimNodeSlot.PlayCustomAnim par le nom de séquence,
// cherché dans les AnimSets du maillage : « Reload_untitled » donne le rechargement de l'arme de cet ennemi) ; vérifié,
// copie 1 : pendant le rechargement, la main gauche passe de 86 à 33 unités du bassin. Fin de l'action chez l'hôte :
// StopCustomAnim ici.
struct DecalagesReseau
{
    bool Lus = false;
    uintptr_t Maillage = 0, Animations = 0, Sequences = 0, Slot = 0, NomSequence = 0, ClasseReseau = 0, ClasseSequence = 0;
} RE;
struct SequenceCache
{
    uint32_t E = 0;
    int NomIdx = 0, NomNum = 0;
};
std::unordered_map<uintptr_t, SequenceCache> EmpreintesSequences;  // par séquence : empreinte de son nom, 0 si pas une action
struct SequenceAction
{
    std::string Nom;
    uintptr_t Jeu;  // son AnimSet
    std::string CheminJeu;
};
std::unordered_map<uint32_t, SequenceAction> NomsActions;     // empreinte -> séquence
struct ActionHote
{
    uintptr_t Seq = 0;
    uint8_t Numero = 0;
    uintptr_t Avant[8] = {};  // actions en cours à l'image d'avant
    int NAvant = 0;
};
std::unordered_map<uintptr_t, ActionHote> ActionsHote;  // par pion (hôte)
unsigned ActionsEnvoyees = 0, ActionsJouees = 0, ActionsInconnues = 0, ActionsRefusees = 0, JeuxGreffes = 0;

// réseau Morpheme d'un ennemi (0 : autre animation)
uintptr_t ReseauMorpheme(uintptr_t P)
{
    if (!RE.Lus)
    {
        RE.Lus = true;
        RE.Maillage = Decalage(P, "Mesh");
    }
    const uintptr_t M = RE.Maillage ? A<uintptr_t>(P + RE.Maillage) : 0;
    if (M && !RE.Animations)
        RE.Animations = Decalage(M, "Animations");
    const uintptr_t N = M && RE.Animations ? A<uintptr_t>(M + RE.Animations) : 0;
    if (!N)
        return 0;
    if (Classe(N) != RE.ClasseReseau)
    {
        if (RE.ClasseReseau || !EstA(N, "XMorphemeNetwork"))
            return 0;
        RE.ClasseReseau = Classe(N);
        RE.Sequences = Decalage(N, "CurrentlyActiveSequences");
        RE.Slot = Decalage(N, "SlotNode");
    }
    return RE.Sequences && RE.Slot ? N : 0;
}

// empreinte de « jeu:séquence » d'une séquence d'action ; 0 : locomotion, accroupi, visée, tir ou mort
uint32_t EmpreinteAction(uintptr_t Q)
{
    if (!ObjetToujoursLa(Q))
        return 0;
    const int NI = A<int>(Q + OfsName), NN = A<int>(Q + OfsName + 4);
    const auto I = EmpreintesSequences.find(Q);
    if (I != EmpreintesSequences.end() && I->second.NomIdx == NI && I->second.NomNum == NN)
        return I->second.E;
    if (!RE.NomSequence)
    {
        RE.NomSequence = Decalage(Q, "SequenceName");
        RE.ClasseSequence = Classe(Q);
    }
    const uintptr_t Jeu = A<uintptr_t>(Q + OfsOuter);  // l'AnimSet
    const bool JeuValide = Jeu && ObjetToujoursLa(Jeu) && EstA(Jeu, "AnimSet");
    const std::string J = JeuValide ? Nom(Jeu) : std::string(),
                      Nom_ = RE.NomSequence ? TexteFName(Q + RE.NomSequence) : std::string();
    uint32_t E = 0;
    // additives (sursauts, ZeroAdditive) : faites pour s'ajouter à la pose, jouées seules elles la remplaceraient
    if (JeuValide && !Nom_.empty() && Nom_ != "None" && J.find("Locomotion") == std::string::npos &&
        J.find("Crouch") == std::string::npos && J.find("Death") == std::string::npos && J.find("Flinch") == std::string::npos &&
        J.find("Additive") == std::string::npos && Nom_.find("Additive") == std::string::npos &&
        Nom_.rfind("AimPoses", 0) != 0 && Nom_.rfind("Fire", 0) != 0 && Nom_.rfind("Death", 0) != 0)
    {
        E = Empreinte(J + ":" + Nom_);
        E += !E;
        NomsActions[E] = {Nom_, Jeu, Chemin(Jeu)};
    }
    EmpreintesSequences[Q] = {E, NI, NN};
    return E;
}

// hôte : action en cours de l'ennemi, numérotée à chaque nouvelle
void ActionDe(uintptr_t P, EntreePosition& E)
{
    ActionHote& H = ActionsHote[P];
    const uintptr_t N = ReseauMorpheme(P);
    uintptr_t Maintenant_[8] = {};
    int NM = 0;
    uintptr_t Nouvelle = 0;
    bool Encore = false;
    if (N)
    {
        const TableauObjets& T = A<TableauObjets>(N + RE.Sequences);
        for (int J = 0; J < T.Num && J < 16 && T.Data && NM < 8; ++J)
        {
            const uintptr_t Q = T.Data[J];
            if (!Q || !EmpreinteAction(Q))
                continue;
            Maintenant_[NM++] = Q;
            Encore |= Q == H.Seq;
            if (!Nouvelle && std::find(H.Avant, H.Avant + H.NAvant, Q) == H.Avant + H.NAvant)
                Nouvelle = Q;
        }
    }
    if (Nouvelle)
    {
        H.Seq = Nouvelle;
        ++H.Numero;
        ++ActionsEnvoyees;
    }
    else if (!Encore)
        H.Seq = NM ? Maintenant_[0] : 0;  // l'action finie, une autre se termine encore : celle-là (sans la rejouer)
    std::copy(Maintenant_, Maintenant_ + NM, H.Avant);
    H.NAvant = NM;
    E.Action = H.Seq ? EmpreinteAction(H.Seq) : 0;
    E.ActionNumero = H.Numero;
}

// hôte : l'ennemi pivote-t-il sur place (une séquence TurnInPlace en cours) ? (v26, voir demi-tours bloqués)
struct PivotCache
{
    bool Oui = false;
    int NomIdx = 0, NomNum = 0;
};
std::unordered_map<uintptr_t, PivotCache> SequencesPivot;  // par séquence : son nom contient TurnInPlace
unsigned PivotsEnvoyes = 0;                                // relevés d'ennemis qui pivotent (une image), bilan
bool Pivote(uintptr_t P)
{
    const uintptr_t N = ReseauMorpheme(P);
    if (!N)
        return false;
    const TableauObjets& T = A<TableauObjets>(N + RE.Sequences);
    for (int J = 0; J < T.Num && J < 16 && T.Data; ++J)
    {
        const uintptr_t Q = T.Data[J];
        if (!Q || !ObjetToujoursLa(Q))
            continue;
        const int NI = A<int>(Q + OfsName), NN = A<int>(Q + OfsName + 4);
        auto I = SequencesPivot.find(Q);
        if (I == SequencesPivot.end() || I->second.NomIdx != NI || I->second.NomNum != NN)
        {
            if (!RE.NomSequence)
                RE.NomSequence = Decalage(Q, "SequenceName");
            const bool Oui = RE.NomSequence && TexteFName(Q + RE.NomSequence).find("TurnInPlace") != std::string::npos;
            I = SequencesPivot.insert_or_assign(Q, PivotCache{Oui, NI, NN}).first;
        }
        if (I->second.Oui)
        {
            ++PivotsEnvoyes;
            return true;
        }
    }
    return false;
}

// client : séquence d'une empreinte reçue ; inconnue, les séquences chargées sont relevées (ressources en un seul balayage)
SequenceAction* NomAction(uint32_t E)
{
    auto I = NomsActions.find(E);
    if (I == NomsActions.end())
    {
        ScannerRessources(Heure());
        I = NomsActions.find(E);
    }
    return I == NomsActions.end() ? nullptr : &I->second;
}

uintptr_t SlotEnnemi(uintptr_t P)
{
    const uintptr_t N = ReseauMorpheme(P);
    return N ? A<uintptr_t>(N + RE.Slot) : 0;
}

// Gestes joués sur place (2026-11-05). Les séquences jouées sur le nœud Matinee gardent le déplacement de leur os racine
// dans la pose : pendant un pas de côté ou une manœuvre, le corps s'éloignait du pion (qui suit déjà la position de
// l'hôte), puis y revenait d'un coup. Relevé en combat à la gare (45 s, bassin - pion à l'horizontale) : chez l'hôte
// 95 % des relevés sous 37 unités (au plus 134) ; chez le client pendant les gestes 233 (au plus 589). Le maillage
// ignore déjà le mouvement de racine (RootMotionMode 2) et le réseau Morpheme ne l'extrait pas (OutputRootMotion...
// faux). AnimNodeSlot.SetRootBoneAxisOption(1, 1, 0) (X et Y écartés, Z gardé) le retire de la pose (course jouée sur
// le nœud : 2 unités au lieu de 4 m ; pas de côté : 128 au lieu de 591), jambes toujours animées. Posé avant chaque
// geste, remis à 0 quand l'ennemi est rendu à son IA. Essayé et écarté : rejouer aussi la locomotion de l'hôte sur ce nœud (corps sur
// place, mais il remplace tout le corps : l'ennemi accroupi qui visait se redresse et court les bras ballants).
// Copies de test : sans_surplace.essai à côté de la DLL le coupe (comparaison avec et sans ; essai_actions.py : 95 %
// des relevés sous 74 avec, 281 sans).
bool SurPlaceCoupe()
{
    static double Dernier = -10;
    static bool Coupe = false;
    const double T = GetTickCount64() / 1000.0;
    if (MonRole == Role::Essai && T - Dernier > 0.5)
    {
        Dernier = T;
        Coupe = GetFileAttributesW((DossierDll() + L"sans_surplace.essai").c_str()) != INVALID_FILE_ATTRIBUTES;
    }
    return Coupe;
}

// SetRootBoneAxisOption ne règle que l'emplacement en cours du nœud (CustomChildIndex) ; il en a deux (enfants 1 et 2,
// l'enfant 0 est le réseau), qu'il alterne quand deux gestes se suivent de près : vu en combat, le second geste
// dérivait encore (95 % sous 365). Chaque emplacement est donc pris tour à tour, puis l'emplacement en cours remis.
void GarderSurPlace(uintptr_t Slot, bool Oui)
{
    if (!Slot || (Oui && SurPlaceCoupe()))
        return;
    static uintptr_t DE = 0, DC = 0;
    if (!DE)
        DE = Decalage(Slot, "Children"), DC = Decalage(Slot, "CustomChildIndex");
    const char* V = Oui ? "1" : "0";
    if (!DE || !DC)
    {
        Appeler(Slot, "SetRootBoneAxisOption", {V, V, "0"});
        return;
    }
    int& Courant = A<int>(Slot + DC);
    const int Avant = Courant, N = A<TableauObjets>(Slot + DE).Num;
    for (int K = 1; K < N && K < 8; ++K)
    {
        Courant = K;
        Appeler(Slot, "SetRootBoneAxisOption", {V, V, "0"});
    }
    Courant = Avant;
}

// client : action de l'hôte jouée sur l'ennemi sans cerveau. Les manœuvres, pas de côté et provocations sont dans des
// AnimSets que le maillage n'a pas tant que son IA ne s'en est pas servie ici (MG_PathManeuver, MG_Evasive, ME_Taunt :
// vu, refusées) : le jeu de la séquence est alors greffé au maillage (comme pour la marionnette), puis rejoué.
void RejouerAction(uintptr_t P, const EntreePosition& E, uint8_t& Numero, bool& Jouee)
{
    if (!ObjetToujoursLa(P))
        return;
    const uintptr_t Slot = SlotEnnemi(P);
    if (!Slot || !ObjetToujoursLa(Slot))
        return;
    if (E.ActionNumero != Numero)
    {
        Numero = E.ActionNumero;
        if (!E.Action)
            return;
        SequenceAction* Seq = NomAction(E.Action);
        if (!Seq)
        {
            ++ActionsInconnues;
            return;
        }
        GarderSurPlace(Slot, true);
        auto Jouer = [&]() {
            const std::string R = Appeler(Slot, "PlayCustomAnim", {Seq->Nom, "1", "0.2", "0.2", "0", "1"});
            const size_t K = R.find("\"ReturnValue\":");
            return K != std::string::npos && atof(R.c_str() + K + 14) > 0;
        };
        bool Ok = Jouer();
        if (!Ok)
        {
            if (!ObjetToujoursLa(Seq->Jeu) || !EstA(Seq->Jeu, "AnimSet") ||
                (!Seq->CheminJeu.empty() && Chemin(Seq->Jeu) != Seq->CheminJeu))
                Seq->Jeu = Seq->CheminJeu.empty() ? 0 : ResoudreVite(Seq->CheminJeu);
            const uintptr_t Maillage = RE.Maillage ? A<uintptr_t>(P + RE.Maillage) : 0;
            if (Seq->Jeu && Maillage && GrefferJeuAnimations(Maillage, Seq->Jeu))
            {
                ++JeuxGreffes;
                Ok = Jouer();
            }
        }
        if (!Ok)
        {
            ++ActionsRefusees;
            static unsigned NotesRefus = 0;
            if (NotesRefus++ < 20)
                Noter("coop: AI: %s: %s not found even after AnimSet graft\n", Chemin(P).c_str(), Seq->Nom.c_str());
            return;
        }
        Jouee = true;
        ++ActionsJouees;
        static unsigned Notes = 0;
        if (Notes++ < 20)
            Noter("coop: AI: %s playing %s from host (%s)\n", Chemin(P).c_str(), Seq->Nom.c_str(),
                  Seq->Jeu && ObjetToujoursLa(Seq->Jeu) ? Nom(Seq->Jeu).c_str() : "?");
    }
    else if (!E.Action && Jouee)
    {
        Appeler(Slot, "StopCustomAnim", {"0.2"});
        Jouee = false;
    }
}

bool FaitFoi()
{
    return MonRole == Role::Hote || (MonRole == Role::Essai && Moi == 0) || (MonRole == Role::Steam && Moi == 0);
}

struct PositionDistante
{
    EntreePosition E;
    double Heure;
};
std::unordered_map<uint32_t, PositionDistante> PositionsDistantes;
std::unordered_map<uint32_t, double> DernierPilotage;
std::vector<std::pair<float, EntreePosition>> PositionsLocales;  // relevées par SuivreEnnemis (hôte), avec la distance aux joueurs
double DernierEnvoiPositions = 0;
unsigned Corrections = 0, Pilotes = 0;
// ennemis vivants par Id à l'image précédente (VivantsParId) et en cours (VivantsImage) : deux ennemis vivants du même
// générateur ont le même Id, on ne sait pas lequel est lequel
std::unordered_map<uint32_t, int> VivantsParId, VivantsImage;

// Décalages des ennemis, lus une fois sur le premier ennemi possédé par un XAIController (ceux de l'arme : sur la
// première arme vue ; un ennemi au repos n'a pas d'arme en main)
struct DecalagesIA
{
    uintptr_t Loc = 0, Sec = 0, Rot = 0, Vit = 0, Phys = 0, Scripte = 0, Hypnose = 0, Faction = 0, Arme = 0, Perception = 0,
              Cible = 0, Etat = 0, Suspendu = 0, Tir = 0, Munitions = 0, Fin = 0, Modele = 0, Accroupi = 0, HautAccroupi = 0,
              Cylindre = 0, HautCylindre = 0, Acc = 0, TauxAcc = 0;
    unsigned MasqueSuspendu = 0, MasqueAccroupi = 0;
    bool Prets = false, Essaye = false, ArmePrete = false, ArmeEssayee = false;
} IA;

// EstA parcourt les classes en recopiant leurs noms : à chaque image et pour chaque pion, c'était un tiers des images
// par seconde à TWN2 (passants nombreux). Réponse gardée par classe.
bool EstDeClasse(uintptr_t O, const char* NomClasse, std::unordered_map<uintptr_t, bool>& Connues)
{
    const uintptr_t C = O ? Classe(O) : 0;
    if (!C)
        return false;
    const auto I = Connues.find(C);
    return I != Connues.end() ? I->second : (Connues[C] = EstA(O, NomClasse));
}
std::unordered_map<uintptr_t, bool> ClassesIA, ClassesAttaque;
bool EstIA(uintptr_t C) { return EstDeClasse(C, "XAIController", ClassesIA); }

// --- allure des ennemis (v24) ---------------------------------------------------------------------------------------
// Les jambes d'un ennemi ne suivent pas sa vitesse : son modèle d'action (XPawn.ActionModel) choisit départs, marche,
// course, marche à reculons et arrêts d'après son modèle de mouvement (ActionModel.MovementModel, XAIMovementModel),
// que son cerveau tient à jour. Sans cerveau chez le client, ce modèle restait celui d'avant la coupure : trajet
// recalculé vers l'ancien but, jamais « arrivé », pédalage en avant. Relevé à la gare (outils/essai_marche.py, 90 s de
// combat, transitions vues pendant le pilotage) : 148 à 228 départs et autant d'arrêts chez le client contre 16 à 30
// chez l'hôte (un ennemi immobile repartait et s'arrêtait sur place en boucle : IdleToSprint, WalkFwdToIdle), aucune
// marche à reculons quand l'hôte reculait. Écrits à chaque image sur l'ennemi sans cerveau :
// - immobile chez l'hôte (moins de 20 unités/s) : « arrivé » (HasArrived) et mouvement gelé (bMovementIsFrozen ; sans
//   le gel, l'ancien trajet le faisait repartir malgré « arrivé ») ;
// - en mouvement : pilotage manuel (bManualSteeringMode) vers un but une seconde devant dans le sens de sa vitesse (aussi
//   TargetLocation), pédalage (DesiredPedalType, ActualPedalType : 2 à reculons), type de mouvement (marche, course...),
//   intention (DesiredMovementIntention, 2 en combat) et pédalage de combat (bManageSmartCombatTrackPedalMoveType),
//   envoyés par l'hôte (Allure) ; l'accélération du pion dans le sens de la vitesse (nulle sans cerveau).
// Mesuré ensuite : départs et arrêts à peu près autant que chez l'hôte (18/17, 17/26), marche à reculons le plus souvent
// recopiée. Essayés sans effet ou pires : écrire DesiredRotation (demi-tours sur place en plus), rejouer la locomotion de
// l'hôte sur le nœud Matinee (ses séquences déplacent le corps jusqu'à 3,5 m du pion, puis il revient d'un coup).
// Copies de test : sans_allure.essai à côté de la DLL coupe tout (comparaison avec et sans).
struct DecalagesAllure
{
    bool Prets = false, Essaye = false;
    uintptr_t Action = 0, Mouvement = 0, PedaleVoulue = 0, Pedale = 0, Type = 0, Arrive = 0, Cible = 0, Reste = 0,
              Gel = 0, Degel = 0, Manuel = 0, Destination = 0, Intention = 0, Combat = 0;
    unsigned MasqueArrive = 0, MasqueGel = 0, MasqueManuel = 0, MasqueCombat = 0;
} DAl;
// Allure : pédalage (bits 0-1), type de mouvement (bits 2-3), arrivé (bit 4), intention (bits 5-7)
constexpr uint8_t AllurePedale = 3, AllureType = 3 << 2, AllureArrive = 1 << 4, AllureIntention = 7 << 5;
unsigned ReculsEnvoyes = 0, ReculsEcrits = 0;  // relevés à reculons (une image d'un ennemi), bilan

// décalage et masque d'une propriété booléenne
uintptr_t DecalageBooleen(uintptr_t O, const char* NomChamp, unsigned& Masque)
{
    const uintptr_t P = Champ(Classe(O), NomChamp);
    Masque = P ? A<unsigned>(P + OfsInner) : 0;
    return P && Masque ? Decalage(O, NomChamp) : 0;
}

void MettreBit(uintptr_t Ad, unsigned Masque, bool Oui)
{
    unsigned& B = A<unsigned>(Ad);
    B = Oui ? (B | Masque) : (B & ~Masque);
}

// modèle de mouvement de l'ennemi P (0 : pas encore créé, ou propriétés introuvables)
uintptr_t ModeleMouvement(uintptr_t P)
{
    if (DAl.Essaye && !DAl.Prets)
        return 0;
    if (!DAl.Action && !(DAl.Action = Decalage(P, "ActionModel")))
    {
        DAl.Essaye = true;
        Noter("coop: AI gait: ActionModel not found\n");
        return 0;
    }
    const uintptr_t AM = A<uintptr_t>(P + DAl.Action);
    if (!AM)
        return 0;
    if (!DAl.Mouvement && !(DAl.Mouvement = Decalage(AM, "MovementModel")))
    {
        DAl.Essaye = true;
        Noter("coop: AI gait: MovementModel not found\n");
        return 0;
    }
    const uintptr_t MM = A<uintptr_t>(AM + DAl.Mouvement);
    if (!MM)
        return 0;
    if (!DAl.Prets)
    {
        DAl.Essaye = true;
        DAl.PedaleVoulue = Decalage(MM, "DesiredPedalType");
        DAl.Pedale = Decalage(MM, "ActualPedalType");
        DAl.Type = Decalage(MM, "DesiredMovementType");
        DAl.Intention = Decalage(MM, "DesiredMovementIntention");
        DAl.Cible = Decalage(MM, "TargetLocation");
        DAl.Reste = Decalage(MM, "PreActionModelUpdatePathingDistanceRemaining");
        DAl.Degel = Decalage(MM, "TimeToUnfreezeMovement");
        DAl.Destination = Decalage(MM, "ManualSteeringModeDestination");
        DAl.Arrive = DecalageBooleen(MM, "HasArrived", DAl.MasqueArrive);
        DAl.Gel = DecalageBooleen(MM, "bMovementIsFrozen", DAl.MasqueGel);
        DAl.Manuel = DecalageBooleen(MM, "bManualSteeringMode", DAl.MasqueManuel);
        DAl.Combat = DecalageBooleen(MM, "bManageSmartCombatTrackPedalMoveType", DAl.MasqueCombat);
        DAl.Prets = DAl.PedaleVoulue && DAl.Pedale && DAl.Type && DAl.Intention && DAl.Cible && DAl.Reste && DAl.Degel &&
                    DAl.Destination && DAl.Arrive && DAl.Gel && DAl.Manuel && DAl.Combat;
        Noter("coop: AI gait: %s\n", DAl.Prets ? "tracked" : "movement model properties not found");
        if (!DAl.Prets)
            return 0;
    }
    return MM;
}

// chez l'hôte : pédalage, type de mouvement, arrivé, intention
uint8_t AllureDe(uintptr_t P)
{
    const uintptr_t MM = ModeleMouvement(P);
    if (!MM)
        return 0;
    const uint8_t Pedale = (std::min)(A<uint8_t>(MM + DAl.Pedale), uint8_t{3}),
                  Type = (std::min)(A<uint8_t>(MM + DAl.Type), uint8_t{3}),
                  Intention = (std::min)(A<uint8_t>(MM + DAl.Intention), uint8_t{7});
    ReculsEnvoyes += Pedale == 2;
    return static_cast<uint8_t>(Pedale | Type << 2 | ((A<unsigned>(MM + DAl.Arrive) & DAl.MasqueArrive) ? AllureArrive : 0) |
                                Intention << 5);
}

bool AllureCoupee()
{
    static double Dernier = -10;
    static bool Coupee = false;
    const double T = GetTickCount64() / 1000.0;
    if (MonRole == Role::Essai && T - Dernier > 0.5)
    {
        Dernier = T;
        Coupee = GetFileAttributesW((DossierDll() + L"sans_allure.essai").c_str()) != INVALID_FILE_ATTRIBUTES;
    }
    return Coupee;
}

// copies de test : réglage coupé si le fichier Nom est à côté de la DLL (comparaisons avec et sans), relu toutes les 0,5 s
bool EssaiCoupe(const wchar_t* Nom)
{
    struct Etat { double Dernier = -10; bool Coupe = false; };
    static std::unordered_map<std::wstring, Etat> Etats;
    if (MonRole != Role::Essai)
        return false;
    Etat& E = Etats[Nom];
    const double T = GetTickCount64() / 1000.0;
    if (T - E.Dernier > 0.5)
    {
        E.Dernier = T;
        E.Coupe = GetFileAttributesW((DossierDll() + Nom).c_str()) != INVALID_FILE_ATTRIBUTES;
    }
    return E.Coupe;
}

// copies de test : toniques.essai à côté de la DLL : chaque projectile, piège, arc et effet de tonique lancé ou rejoué est
// écrit au journal (sinon seulement les premiers de chaque sorte), pour outils/essai_toniques.py
bool ReleveToniques() { return EssaiCoupe(L"toniques.essai"); }

// arrêt : chez l'hôte, l'accélération de l'ennemi tombe à zéro quand commence sa séquence d'arrêt, vitesse encore pleine
// (« arrivé », HasArrived, vient 0,15 à 0,3 s plus tard, ou pas du tout) ; la vitesse passe sous 20 unités/s 0,55 s plus
// tard. Ici, attendre l'arrêt complet jouait les arrêts 0,5 à 0,6 s en retard (relevé à la gare : le pilotage manuel
// gardait le contexte d'action en accélération), et l'ennemi qui repartait aussitôt chez l'hôte faisait d'abord un
// demi-tour sur place ici. Dès que l'hôte freine (SigneFreine, v25) ou est arrivé, l'ennemi est traité comme immobile.
// Sans accélération, l'hôte ne marche pas, même en mouvement : il s'arrête, ou une animation le porte (glissement lent,
// 59 à 121 unités/s, sur la pose de repos). Relevé à la gare, 90 s, ennemis en mouvement : sans accélération, vitesse
// stable 474 fois, jamais de séquence de marche ; avec, 301 fois, toujours. Il reste donc immobile ici tant que l'hôte
// n'accélère pas (en v25, au plus ArretMax secondes : il repartait ensuite, départ et arrêt de trop). « Arrivé » seul,
// encore en mouvement plus de ArretMax secondes après, est ignoré (il marche). Copies de test : freine_limite.essai à
// côté de la DLL du client rend la limite de la v25.
constexpr double ArretMax = 1.0;
std::unordered_map<uintptr_t, double> ArriveDepuis;  // par pion : heure où l'ennemi en mouvement a commencé son arrêt

// chez le client, sur l'ennemi sans cerveau : modèle de mouvement et accélération comme chez l'hôte
void ImposerAllure(uintptr_t P, const EntreePosition& E)
{
    if (AllureCoupee())
        return;
    const float V = std::sqrt(E.Vitesse[0] * E.Vitesse[0] + E.Vitesse[1] * E.Vitesse[1]);
    bool Arrete = false;
    const bool Freine = (E.Signes & SigneFreine) != 0;
    if ((Freine || (E.Allure & AllureArrive)) && V >= 20 && !EssaiCoupe(L"sans_arret.essai"))
    {
        const double T = GetTickCount64() / 1000.0;
        const auto I = ArriveDepuis.try_emplace(P, T).first;
        Arrete = (Freine && !EssaiCoupe(L"freine_limite.essai")) || T - I->second < ArretMax;
    }
    else
        ArriveDepuis.erase(P);
    if (IA.Acc && IA.TauxAcc)
    {
        float* Acc = reinterpret_cast<float*>(P + IA.Acc);
        const float Taux = A<float>(P + IA.TauxAcc);
        for (int K = 0; K < 3; ++K)
            Acc[K] = V > 30 && !Arrete && K < 2 ? E.Vitesse[K] / V * Taux : 0.0f;
    }
    const uintptr_t MM = ModeleMouvement(P);
    if (!MM)
        return;
    const bool Immobile = V < 20 || Arrete;
    MettreBit(MM + DAl.Arrive, DAl.MasqueArrive, (E.Allure & AllureArrive) || Immobile);
    MettreBit(MM + DAl.Gel, DAl.MasqueGel, Immobile);
    A<float>(MM + DAl.Degel) = Immobile ? 1e5f : 0.0f;
    MettreBit(MM + DAl.Manuel, DAl.MasqueManuel, !Immobile);
    MettreBit(MM + DAl.Combat, DAl.MasqueCombat, true);
    A<uint8_t>(MM + DAl.PedaleVoulue) = A<uint8_t>(MM + DAl.Pedale) = E.Allure & AllurePedale;
    A<uint8_t>(MM + DAl.Type) = (E.Allure & AllureType) >> 2;
    A<uint8_t>(MM + DAl.Intention) = (E.Allure & AllureIntention) >> 5;
    // but : une seconde devant. Essayé et écarté : 6 ou 10 m devant comme le but de l'hôte (plus de transitions sans
    // pareille chez l'hôte : 56 contre 31 sur deux combats)
    float* C = reinterpret_cast<float*>(MM + DAl.Cible);
    float* D = reinterpret_cast<float*>(MM + DAl.Destination);
    const float* L = reinterpret_cast<const float*>(P + IA.Loc);
    for (int K = 0; K < 3; ++K)
        D[K] = C[K] = L[K] + (K < 2 ? E.Vitesse[K] : 0.0f);
    A<float>(MM + DAl.Reste) = V;
    ReculsEcrits += (E.Allure & AllurePedale) == 2;
}

// rendu à son IA : mouvement dégelé, pilotage manuel rendu
void LibererAllure(uintptr_t P)
{
    ArriveDepuis.erase(P);
    if (const uintptr_t MM = ModeleMouvement(P))
    {
        MettreBit(MM + DAl.Gel, DAl.MasqueGel, false);
        MettreBit(MM + DAl.Manuel, DAl.MasqueManuel, false);
        A<float>(MM + DAl.Degel) = 0;
    }
}

bool PreparerIA(uintptr_t P, uintptr_t C)
{
    if (IA.Prets || IA.Essaye)
        return IA.Prets;
    if (!C || !EstIA(C))
        return false;
    static const uintptr_t DPerception = Decalage(C, "InstancedPerception");
    const uintptr_t Perc = DPerception ? A<uintptr_t>(C + DPerception) : 0;
    if (!Perc && DPerception)
        return false;  // pas encore de perception : on réessaiera avec un autre
    if (!Perc)
    {
        IA.Essaye = true;
        Noter("coop: AI: InstancedPerception not found\n");
        return false;
    }
    IA.Essaye = true;
    IA.Loc = Decalage(P, "XPrivateLocalLocation");
    IA.Sec = Decalage(P, "XFloatingSectionIndex");
    IA.Rot = Decalage(P, "XPrivateLocalRotation");
    IA.Vit = Decalage(P, "Velocity");
    IA.Acc = Decalage(P, "Acceleration");  // facultatifs (allure)
    IA.TauxAcc = Decalage(P, "AccelRate");
    IA.Phys = Decalage(P, "Physics");
    IA.Scripte = Decalage(P, "PlayingScriptedSequence");
    IA.Hypnose = Decalage(P, "MesmerizedFactionID");
    IA.Faction = Decalage(P, "FactionID");
    IA.Arme = Decalage(P, "CurrentRHWeapon");
    IA.Perception = Decalage(C, "InstancedPerception");
    IA.Cible = Decalage(Perc, "PrimaryTarget");
    IA.Etat = Decalage(Perc, "CurrentPerceptionState");
    IA.Suspendu = Decalage(C, "bIsSuspended");
    const uintptr_t PS = Champ(Classe(C), "bIsSuspended");
    IA.MasqueSuspendu = PS ? A<unsigned>(PS + OfsInner) : 0;
    // accroupi (facultatif) : bIsCrouched, et l'écart des cylindres debout / accroupi (Pawn.CrouchHeight)
    IA.Accroupi = Decalage(P, "bIsCrouched");
    const uintptr_t PA = Champ(Classe(P), "bIsCrouched");
    IA.MasqueAccroupi = PA ? A<unsigned>(PA + OfsInner) : 0;
    IA.HautAccroupi = Decalage(P, "CrouchHeight");
    IA.Cylindre = Decalage(P, "CylinderComponent");
    const uintptr_t Cy = IA.Cylindre ? A<uintptr_t>(P + IA.Cylindre) : 0;
    IA.HautCylindre = Cy ? Decalage(Cy, "CollisionHeight") : 0;
    IA.Prets = IA.Loc && IA.Sec && IA.Rot && IA.Vit && IA.Phys && IA.Scripte && IA.Hypnose && IA.Arme && IA.Perception &&
               IA.Cible && IA.Etat && IA.Suspendu && IA.MasqueSuspendu;
    Noter("coop: AI: perception properties %s\n",
          IA.Prets ? "found" : "not found (AI positions, firing and client takeover disabled)");
    return IA.Prets;
}

bool PreparerArmeIA(uintptr_t W)
{
    if (IA.ArmePrete || IA.ArmeEssayee || !W)
        return IA.ArmePrete;
    IA.ArmeEssayee = true;
    IA.Tir = Decalage(W, "LastFiredTime");
    IA.Munitions = Decalage(W, "AmmoCount");
    IA.Fin = Decalage(W, "LastTraceShotEndLocation");
    IA.Modele = Decalage(W, "ThirdPersonModelDefinitionArchetype");
    IA.ArmePrete = IA.Tir && IA.Munitions && IA.Fin;
    Noter("coop: AI shots: %s\n", IA.ArmePrete ? "tracked" : "weapon properties not found");
    return IA.ArmePrete;
}

// contrôleur d'IA d'un ennemi (0 : autre contrôleur, ou pas de contrôleur)
uintptr_t ControleurIA(uintptr_t P)
{
    const uintptr_t C = A<uintptr_t>(P + OfsControleur);
    return C && IA.Prets && EstIA(C) ? C : 0;
}

bool AttaqueIA(uintptr_t C)
{
    const uintptr_t Perc = C ? A<uintptr_t>(C + IA.Perception) : 0, Etat = Perc ? A<uintptr_t>(Perc + IA.Etat) : 0;
    return Etat && EstDeClasse(Etat, "XAIAttackingPerceptionState", ClassesAttaque);
}

void TirsDe(uintptr_t P, EntreePosition& E);  // plus bas, avec le tir allié
const float* PositionMarionnette();

void NoterPositionEnnemi(uint32_t Id, uintptr_t P, uintptr_t PionJoueur, const Ennemi& En)
{
    if (!FaitFoi() || !IA.Prets)
        return;
    const uintptr_t C = ControleurIA(P);
    EntreePosition E{Id, {}, {}, static_cast<int16_t>(A<int32_t>(P + IA.Sec)), static_cast<uint16_t>(A<int32_t>(P + IA.Rot + 4))};
    memcpy(E.Position, reinterpret_cast<void*>(P + IA.Loc), sizeof(E.Position));
    memcpy(E.Vitesse, reinterpret_cast<void*>(P + IA.Vit), sizeof(E.Vitesse));
    if (!PositionSaine(E.Vitesse))
        memset(E.Vitesse, 0, sizeof(E.Vitesse));
    E.Drapeaux = (C && AttaqueIA(C) ? EnCombat : 0) | (A<uintptr_t>(P + IA.Scripte) ? Scripte : 0) |
                 (VivantsParId[Id] > 1 ? Doublon : 0);
    const bool Possede = A<uint8_t>(P + IA.Hypnose) != 255;
    if (Possede)
        E.Drapeaux |= EnnemiPossede;
    E.Faction = IA.Faction ? A<uint8_t>(P + IA.Faction) : 0;
    // pilotable : in combat (even if possessed by host, so client mirrors host combat & faction), non-scripted, unique
    if (PiloteIA && (E.Drapeaux & (EnCombat | Scripte | Doublon)) == EnCombat && MarionnetteCiblable && CiblablePose == 1)
        E.Drapeaux |= Pilotable;
    if (IA.Accroupi && IA.MasqueAccroupi && (A<unsigned>(P + IA.Accroupi) & IA.MasqueAccroupi))
        E.Drapeaux |= EnnemiAccroupi;
    E.Rang = static_cast<uint8_t>(En.MortsLocales);
    TirsDe(P, E);
    ActionDe(P, E);
    E.Allure = AllureDe(P);
    if (Pivote(P))
        E.Signes |= SignePivote;
    if (IA.Acc)
    {
        // freine : plus d'accélération, donc pas de marche chez l'hôte (son arrêt, ou une animation qui le porte : voir
        // ImposerAllure)
        const float* Ac = reinterpret_cast<const float*>(P + IA.Acc);
        if (Ac[0] * Ac[0] + Ac[1] * Ac[1] < 1.0f)
            E.Signes |= SigneFreine;
    }
    // les plus proches de l'un des deux joueurs d'abord (le partenaire : sa marionnette, si elle est montrée)
    auto Distance2 = [&E](const float* J) {
        return (J[0] - E.Position[0]) * (J[0] - E.Position[0]) + (J[1] - E.Position[1]) * (J[1] - E.Position[1]) +
               (J[2] - E.Position[2]) * (J[2] - E.Position[2]);
    };
    float D = PionJoueur ? Distance2(reinterpret_cast<const float*>(PionJoueur + IA.Loc)) : 1e30f;  // champ d'Actor
    if (const float* M = PositionMarionnette(); M && !Cachee)
        D = (std::min)(D, Distance2(M));
    PositionsLocales.emplace_back(D, E);
}

void EnvoyerPositions(double Maintenant)
{
    // copies de test : fichier muet.essai à côté de la DLL de l'hôte, plus de positions envoyées (essai du repli)
    static double DernierEssaiMuet = 0;
    static bool Muet = false;
    if (MonRole == Role::Essai && Maintenant - DernierEssaiMuet > 0.5)
    {
        DernierEssaiMuet = Maintenant;
        Muet = GetFileAttributesW((DossierDll() + L"muet.essai").c_str()) != INVALID_FILE_ATTRIBUTES;
    }
    if (!FaitFoi() || Muet || Maintenant - DernierEnvoiPositions < PeriodePositions)
    {
        PositionsLocales.clear();
        return;
    }
    DernierEnvoiPositions = Maintenant;
    static uint32_t NumeroPositions = 0;
    std::sort(PositionsLocales.begin(), PositionsLocales.end(), [](const auto& A_, const auto& B_) {
        const bool AC = (A_.second.Drapeaux & (EnCombat | EnnemiPossede)) != 0;
        const bool BC = (B_.second.Drapeaux & (EnCombat | EnnemiPossede)) != 0;
        if (AC != BC)
            return AC;
        return A_.first < B_.first;
    });  // active combat/possessed enemies first, then closest to either player
    size_t Idx = 0;
    for (int Lot = 0; Lot < 3 && Idx < PositionsLocales.size(); ++Lot)
    {
        PaquetPositions P{MagiquePositions, VersionPaquet, static_cast<uint32_t>(Moi), Empreinte(NomDuMonde()),
                          ++NumeroPositions, 0, {}};
        while (Idx < PositionsLocales.size() && P.Nombre < MaxPositions)
            P.E[P.Nombre++] = PositionsLocales[Idx++].second;
        if (P.Nombre)
            EnvoyerOctets(&P, static_cast<int>(offsetof(PaquetPositions, E) + P.Nombre * sizeof(EntreePosition)));
    }
    PositionsLocales.clear();
}

void TraiterPositions(const void* Donnees, int N, double Maintenant)
{
    const auto& P = *static_cast<const PaquetPositions*>(Donnees);
    if (FaitFoi() || N < static_cast<int>(offsetof(PaquetPositions, E)) || P.Version != VersionPaquet || P.Nombre > MaxPositions ||
        N < static_cast<int>(offsetof(PaquetPositions, E) + P.Nombre * sizeof(EntreePosition)) ||
        P.Monde != Empreinte(NomDuMonde()))
        return;
    // Ordre (v27) : sur internet, la gigue fait arriver un paquet après le suivant. Il remplaçait alors les positions,
    // le compteur de tirs et le point visé plus récents (réseau simulé, 150 ms de retard et 60 ms de gigue : balles
    // rejouées 0,56 fois celles de l'hôte, point visé à 147 unités). Un paquet dont le numéro est un peu plus petit que
    // le dernier reçu, ou le même, est écarté ; un numéro très inférieur est un hôte relancé (repris).
    static uint32_t DernierNumero = 0;
    static unsigned Ecartes = 0;
    if (DernierNumero && DernierNumero - P.Numero < 64)
    {
        if (Ecartes++ < 3)
            Noter("coop: out-of-order enemy position packet (%u <= %u): dropped\n",
                  P.Numero, DernierNumero);
        return;
    }
    DernierNumero = P.Numero;
    for (int K = 0; K < P.Nombre; ++K)
        if (PositionSaine(P.E[K].Position) && PositionSaine(P.E[K].Vitesse) && std::isfinite(P.E[K].DegatsPartenaire))
            PositionsDistantes[P.E[K].Id] = {P.E[K], Maintenant};
}

// --- tourelles (v21, v22) --------------------------------------------------------------------------------------------
// Une tourelle (XTurret, placée dans le niveau : même chemin des deux côtés) détruite dans une copie l'est aussi dans
// l'autre. Avant, détruite chez l'un, elle continuait de tirer chez l'autre (vu, gare : état 6 et épave chez l'hôte,
// intacte chez le client). Chaque copie envoie 2 fois par seconde les tourelles mortes chez elle (CurrentHealth <= 0) ;
// l'autre éteint les siennes : CurrentHealth 0, ReplicatedTurretState 6 (celui d'une tourelle détruite), puis
// XReplicatedEvent ReplicatedTurretState, la mise à jour prévue pour le réseau du jeu. Vérifié (copie 1) : dôme éteint,
// plus de cible ni de rafale, aucun dégât au joueur, joueur visible et vulnérable ; pas d'explosion ni d'épave (elle
// ne se voit que là où elle a été détruite).
// Possédée (v22) : Possession passe la tourelle dans le camp des joueurs (relevé, gare : FactionID 3 -> 1,
// MesmerizedByPawn le lanceur, HackingData.bHacked) pendant ~21 s, puis le jeu remet tout. Avant, possédée chez l'un,
// elle continuait de tirer sur l'autre joueur. Le même paquet porte aussi les tourelles possédées par le jeu chez
// l'envoyeur (MesmerizedByPawn non nul) et leur faction ; l'autre copie écrit cette faction sur la sienne (elle vise
// alors les ennemis, plus le joueur ni la marionnette : vérifié, copie 1), et lui remet sa faction quand le partenaire
// ne l'annonce plus possédée (fin de la possession, ou plus de paquet depuis 3 s). Pour ne pas compter deux fois les
// dégâts (les dégâts aux ennemis sont additionnés entre les copies), les balles de la tourelle recopiée touchent sans
// blesser : un ennemi dont le dernier coup vient d'elle (XPawn.LastDamager) retrouve ses points de l'image d'avant
// (TurretDamageModificationInfo.StandardDamageModifier à 0 n'y changeait rien : vérifié, copie 1).
// Aspect : seule la lumière du dôme passe au vert chez l'autre, pas le voile vert de la possession. Recopier les
// drapeaux d'état (StateFlags 0x280000, par ReplicatedStateFlags et XReplicatedEvent) faisait planter la copie à la
// première balle reçue par la tourelle (lecture près de l'adresse nulle : le lanceur, MesmerizedByPawn, absent ici).
// Les tirs des tourelles vivantes restent locaux : chacune tire sur le joueur de sa copie (et sur la marionnette, sans
// dégât), le jeu décidant des touches.
constexpr uint32_t MagiqueTourelles = 0x54434942;  // « BICT »
constexpr int MaxTourelles = 64;
#pragma pack(push, 1)
struct EntreeTourelle
{
    uint32_t Id;       // empreinte du chemin
    uint8_t Etat;      // TourelleMorte ou TourellePossedee
    uint8_t Faction;   // FactionID chez l'envoyeur (possédée)
};
struct PaquetTourelles
{
    uint32_t Magique;
    uint32_t Version;
    uint32_t Copie;
    uint32_t Monde;
    uint16_t Nombre;
    EntreeTourelle E[MaxTourelles];
};
#pragma pack(pop)
static_assert(sizeof(PaquetTourelles) <= TailleMaxPaquet, "paquet de tourelles trop grand pour le tampon");
constexpr uint8_t TourelleMorte = 1, TourellePossedee = 2;

struct Tourelle
{
    uintptr_t Objet;
    uint32_t Id;
    int NomIndice, NomNumero;
};
struct EtatTourelle  // par empreinte, gardé d'un inventaire à l'autre
{
    bool Recopiee = false;       // possédée chez le partenaire : faction écrite ici
    uint8_t FactionAvant = 0;    // faction d'avant, rendue à la fin
    unsigned TouchesAvant = 0;   // TouchesTourelleAnnulees au début de la recopie
    bool PossedeeIci = false;    // possédée ici par le jeu (dernier état vu, pour le journal)
};
std::vector<Tourelle> Tourelles;
std::vector<uint32_t> TourellesMortesAilleurs;
std::unordered_map<uint32_t, uint8_t> TourellesPossedeesAilleurs;  // empreinte -> faction, d'après le dernier paquet
std::unordered_map<uint32_t, EtatTourelle> EtatsTourelles;
double DernierPaquetTourelles = -100;
uintptr_t MondeTourelles = 0;
double DernierInventaireTourelles = -100, DernierEnvoiTourelles = 0;
std::unordered_map<uintptr_t, bool> ClassesTourelles;
unsigned TourellesEteintes = 0, TourellesRecopiees = 0;

struct DecalagesTourelle
{
    bool Lus = false, Prets = false;
    uintptr_t Sante = 0, Etat = 0, Faction = 0, Possesseur = 0, Drapeaux = 0;
} DT;

void LireDecalagesTourelle(uintptr_t T)
{
    if (DT.Lus)
        return;
    DT.Lus = true;
    DT.Sante = Decalage(T, "CurrentHealth");
    DT.Etat = Decalage(T, "ReplicatedTurretState");
    DT.Faction = Decalage(T, "FactionID");
    DT.Possesseur = Decalage(T, "MesmerizedByPawn");
    DT.Drapeaux = Decalage(T, "StateFlags");
    DT.Prets = DT.Sante && DT.Etat;
    if (!DT.Faction || !DT.Possesseur)
        Noter("coop: turrets: FactionID/MesmerizedByPawn not found, possession sync disabled\n");
}

bool TourelleValide(const Tourelle& T)
{
    return ObjetToujoursLa(T.Objet) && A<int>(T.Objet + OfsName) == T.NomIndice &&
           A<int>(T.Objet + OfsName + 4) == T.NomNumero && EstDeClasse(T.Objet, "XTurret", ClassesTourelles) &&
           !EstGabarit(T.Objet) && !(A<unsigned>(T.Objet + OfsDrapeaux) & RF_ArchetypeObject);
}

// tourelles du monde : relevé à son arrivée, puis toutes les 10 s (une tourelle peut apparaître par le scénario)
void InventorierTourelles(double Maintenant)
{
    if (Monde() != MondeTourelles)
    {
        MondeTourelles = Monde();
        Tourelles.clear();
        TourellesMortesAilleurs.clear();
        TourellesPossedeesAilleurs.clear();
        EtatsTourelles.clear();
        DernierInventaireTourelles = -100;
    }
    if (Maintenant - DernierInventaireTourelles < 10)
        return;
    DernierInventaireTourelles = Maintenant;
    Tourelles.clear();
    for (int K = 0, T = NombreObjets(); K < T; ++K)
    {
        const uintptr_t O = ObjetNumero(K);
        if (O && !ClasseSaine(O))
            continue;
        if (O && EstDeClasse(O, "XTurret", ClassesTourelles) && !EstGabarit(O) && !(A<unsigned>(O + OfsDrapeaux) & RF_ArchetypeObject) &&
            Tourelles.size() < MaxTourelles)
            Tourelles.push_back({O, Empreinte(Chemin(O)), A<int>(O + OfsName), A<int>(O + OfsName + 4)});
    }
    if (!Tourelles.empty())
        LireDecalagesTourelle(Tourelles.front().Objet);
}

float SanteTourelle(uintptr_t O)
{
    return DT.Sante ? A<float>(O + DT.Sante) : 1.0f;
}

bool PossedeeParLeJeu(uintptr_t O)
{
    return DT.Possesseur && A<uintptr_t>(O + DT.Possesseur) != 0;
}

uint64_t DrapeauxTourelle(uintptr_t O)
{
    return DT.Drapeaux ? A<uint64_t>(O + DT.Drapeaux) : 0;
}

// faction de la tourelle recopiée rendue
void RendreTourelle(const Tourelle& T, EtatTourelle& S, const char* Pourquoi)
{
    if (!S.Recopiee)
        return;
    S.Recopiee = false;
    if (!TourelleValide(T))
        return;
    if (SanteTourelle(T.Objet) > 0)
        A<uint8_t>(T.Objet + DT.Faction) = S.FactionAvant;
    Noter("coop: turret %s: restored faction %u (%s; %u blocked hits)\n", Chemin(T.Objet).c_str(), S.FactionAvant,
          Pourquoi, TouchesTourelleAnnulees - S.TouchesAvant);
}

void SuivreTourelles(double Maintenant)
{
    TourellesSansDegats.clear();
    InventorierTourelles(Maintenant);
    if (Tourelles.empty() || !DT.Prets)
        return;
    const bool Frais = Maintenant - DernierPaquetTourelles < 3;
    for (size_t I = 0; I < Tourelles.size();)
    {
        const Tourelle T = Tourelles[I];
        if (!TourelleValide(T))
        {
            Tourelles.erase(Tourelles.begin() + static_cast<ptrdiff_t>(I));
            continue;
        }
        ++I;
        EtatTourelle& S = EtatsTourelles[T.Id];
        // éteindre ici celles qui sont mortes chez l'autre
        if (SanteTourelle(T.Objet) > 0 &&
            std::find(TourellesMortesAilleurs.begin(), TourellesMortesAilleurs.end(), T.Id) != TourellesMortesAilleurs.end())
        {
            RendreTourelle(T, S, "destroyed");
            A<float>(T.Objet + DT.Sante) = 0;
            A<uint8_t>(T.Objet + DT.Etat) = 6;
            Appeler(T.Objet, "XReplicatedEvent", {"ReplicatedTurretState"});
            ++TourellesEteintes;
            Noter("coop: turret %s destroyed by partner: disabled locally\n", Chemin(T.Objet).c_str());
        }
        if (!DT.Faction || SanteTourelle(T.Objet) <= 0)
            continue;
        // possédée ici par le jeu : journal (avec les drapeaux d'état, pour l'aspect)
        const bool Ici = PossedeeParLeJeu(T.Objet);
        if (Ici != S.PossedeeIci)
        {
            S.PossedeeIci = Ici;
            Noter("coop: turret %s %s locally (faction %u, state %llx)\n", Chemin(T.Objet).c_str(),
                  Ici ? "possessed" : "unpossessed", A<uint8_t>(T.Objet + DT.Faction), DrapeauxTourelle(T.Objet));
        }
        // possédée chez le partenaire : sa faction recopiée ici
        const auto Ailleurs = TourellesPossedeesAilleurs.find(T.Id);
        const bool Recopier = Frais && Ailleurs != TourellesPossedeesAilleurs.end() && !Ici;
        if (Recopier)
        {
            if (!S.Recopiee)
            {
                S.Recopiee = true;
                S.FactionAvant = A<uint8_t>(T.Objet + DT.Faction);
                S.TouchesAvant = TouchesTourelleAnnulees;
                ++TourellesRecopiees;
                Noter("coop: turret %s possessed by partner: faction %u -> %u locally\n",
                      Chemin(T.Objet).c_str(), S.FactionAvant, Ailleurs->second);
            }
            A<uint8_t>(T.Objet + DT.Faction) = Ailleurs->second;
            TourellesSansDegats.push_back(T.Objet);
        }
        else if (S.Recopiee)
            RendreTourelle(T, S, Ici ? "possessed locally" : Frais ? "unpossessed on partner" : "partner timed out");
    }
    // envoyer les nôtres, mortes ou possédées (paquet envoyé même vide : il annonce la fin des possessions)
    if (Maintenant - DernierEnvoiTourelles < 0.5)
        return;
    DernierEnvoiTourelles = Maintenant;
    PaquetTourelles P{MagiqueTourelles, VersionPaquet, static_cast<uint32_t>(Moi), Empreinte(NomDuMonde()), 0, {}};
    for (const Tourelle& T : Tourelles)
        if (!TourelleValide(T))
            continue;
        else if (SanteTourelle(T.Objet) <= 0)
            P.E[P.Nombre++] = {T.Id, TourelleMorte, 0};
        else if (DT.Faction && PossedeeParLeJeu(T.Objet))
            P.E[P.Nombre++] = {T.Id, TourellePossedee, A<uint8_t>(T.Objet + DT.Faction)};
    EnvoyerOctets(&P, static_cast<int>(offsetof(PaquetTourelles, E) + P.Nombre * sizeof(EntreeTourelle)));
}

void TraiterTourelles(const void* Donnees, int N, double Maintenant)
{
    const auto& P = *static_cast<const PaquetTourelles*>(Donnees);
    if (N < static_cast<int>(offsetof(PaquetTourelles, E)) || P.Version != VersionPaquet || P.Nombre > MaxTourelles ||
        static_cast<int>(P.Copie) == Moi || N < static_cast<int>(offsetof(PaquetTourelles, E) + P.Nombre * sizeof(EntreeTourelle)) ||
        P.Monde != Empreinte(NomDuMonde()))
        return;
    DernierPaquetTourelles = Maintenant;
    TourellesPossedeesAilleurs.clear();
    for (int K = 0; K < P.Nombre; ++K)
        if (P.E[K].Etat == TourelleMorte &&
            std::find(TourellesMortesAilleurs.begin(), TourellesMortesAilleurs.end(), P.E[K].Id) == TourellesMortesAilleurs.end())
            TourellesMortesAilleurs.push_back(P.E[K].Id);
        else if (P.E[K].Etat == TourellePossedee)
            TourellesPossedeesAilleurs[P.E[K].Id] = P.E[K].Faction;
}

// --- ennemis sans cerveau chez le client (étape 2, v18) -------------------------------------------------------------
// Un ennemi que l'hôte dit Pilotable (en combat chez lui, hors scénario, seul de son générateur, partenaire ciblable),
// que le client a vu lui-même en combat (sa Kismet a donc vu la perception passer en attaque) avec son arme en main, et
// qui est le même des deux côtés (autant de morts de son générateur) passe, après 0,5 s, sous l'autorité de l'hôte :
// - cerveau suspendu (XAIController.bIsSuspended) et corps figé (Physics 0) : il ne tire plus, ne frappe plus ;
// - position, cap et vitesse de l'hôte écrits à chaque image (la vitesse fait jouer la course) ;
// - ses tirs chez l'hôte rejoués par sa vraie arme, vers le même point par rapport à la même cible (étape 3, v19 :
//   voir TirerVraiment) : le jeu d'ici décide de la touche, murs compris, et blesse le joueur d'ici lui-même ;
// - sans tir possible par l'arme (ennemis=pilote dans coop.ini, ou arme en panne), étape 2 : tirs rejoués en effets
//   (éclair, son), et les dégâts qu'il fait chez l'hôte à la marionnette du client retirés au joueur du client (bouclier
//   puis vie) ; s'ils le tuent, le jeu le tue (XKilledBy, avec l'ennemi pour tueur : l'écran de mort habituel).
// Une seule source de dégâts par ennemi : rendu à son IA, il blesse le joueur d'ici lui-même, et le cumul de l'hôte est
// ignoré ; à chaque prise d'autorité, ce qui a été cumulé avant ne compte pas.
// Retour à l'IA d'ici tout de suite s'il est soulevé, projeté ou possédé ici, ou si ce n'est plus le même des deux
// côtés ; après 1 s si l'hôte ne le propose plus ou se tait. Vérifié (copie 1) : suspendu, un tireur ne tire plus ;
// réveillé, son IA repart en moins de 2 s ; le joueur d'ici le tue normalement.
struct Autorite
{
    bool Hote = false;
    bool CombatVu = false;   // perception d'ici passée en attaque au moins une fois
    double Eligible = -1;    // début de la période où il est pilotable sans interruption
    double Refus = -1;       // sous l'autorité de l'hôte : début de la période où il ne l'est plus
    float Appliques = 0;     // part du cumul DegatsPartenaire déjà retirée au joueur d'ici
    uint16_t TirsJoues = 0;
    uint8_t Dus = 0;         // tirs de l'hôte pas encore rejoués (un par image)
    uint8_t Attente = 0;     // images où l'arme a refusé le tir en attente (cadence de l'arme)
    uint16_t MeleeAppliques = 0;  // part de DegatsMelee déjà retirée au joueur d'ici (tirs par la vraie arme)
    uint8_t ActionNumero = 0;     // dernière action de l'hôte vue (v23)
    bool ActionJouee = false;     // une action de l'hôte joue ici (nœud Matinee)
    // dernier tir par la vraie arme, en attente de sa trace (elle part parfois à l'image suivante) : la direction
    // obtenue corrige les suivantes (CorrTangage, CorrLacet, en radians : biais propre à l'animation de chaque tireur)
    bool TirAttendu = false, TirDecale = false, TirVersMoi = false;
    float TirDepart[3] = {}, TirVise[3] = {}, FinAvant[3] = {}, CorrTangage = 0, CorrLacet = 0;
    // cible du suiveur de face effacée (voir EffacerCibleFace), remise quand il est rendu à son IA
    uintptr_t FaceActeur = 0;
    int32_t FacePoignee = 0;
    uint8_t FaceType = 0;
    bool PossessionRecopiee = false;
    uint8_t FactionAvant = 0;
};
std::unordered_map<uintptr_t, Autorite> Autorites;  // par pion (client)

// Chez le client : dernier coup reçu d'un ennemi piloté par l'hôte. Ses tirs sont ceux de l'hôte rejoués par sa vraie
// arme ; une balle perdue sur un autre ennemi le blessait ici, et ces dégâts, partagés, arrivaient chez l'hôte en plus
// des siens (essai de la possession, 2026-11-11 : l'ennemi posé perdait 15 points chez l'hôte, « dernier blesseur
// XHuman_5 » ici). C'est l'hôte qui décide de ces dégâts-là : annulés ici, comme ceux d'une tourelle recopiée.
unsigned BlessuresRejeuAnnulees = 0;
bool BlesseParEnnemiPilote(uintptr_t P)
{
    if (FaitFoi())
        return false;
    if (!OfsDernierBlesseur)
        OfsDernierBlesseur = Decalage(P, "LastDamager");
    const uintptr_t Qui = OfsDernierBlesseur ? A<uintptr_t>(P + OfsDernierBlesseur) : 0;
    if (!Qui || Qui == P)
        return false;
    const auto I = Autorites.find(Qui);
    return I != Autorites.end() && I->second.Hote;
}
unsigned PrisesHote = 0, RendusLocale = 0, TirsRejoues = 0, SousHote = 0, ImagesEnnemis = 0, TirsNatifs = 0, NatifsRefuses = 0, NatifsSurMoi = 0, NatifsArrivesSurMoi = 0;
double TempsEnnemis = 0;  // temps passé dans SuivreEnnemis (bilan)
float DegatsDeLHote = 0, DegatsHoteVus = 0;
bool NatifEnPanne = false;  // la vraie arme ne tire jamais : retour à l'étape 2 (effets, dégâts décidés par l'hôte)

void Suspendre(uintptr_t P, bool Oui)
{
    const uintptr_t C = A<uintptr_t>(P + OfsControleur);
    uint8_t& Ph = A<uint8_t>(P + IA.Phys);
    if (Oui)
    {
        if (C)
            A<unsigned>(C + IA.Suspendu) |= IA.MasqueSuspendu;
        Ph = 0;  // PHYS_None : plus de gravité ni de marche (FreezePawn et SetPhysics ne réveillent pas le pion)
    }
    else
    {
        if (Ph == 0)
            Ph = 1;  // PHYS_Walking ; un autre état (tonique d'ici) est laissé tel quel
        if (C)
            A<unsigned>(C + IA.Suspendu) &= ~IA.MasqueSuspendu;
    }
}

// accroupi (bIsCrouched) d'un ennemi sans cerveau : l'animation suit, les pieds restent où on pose le pion (vu, copie 1)
void Accroupir(uintptr_t P, bool Oui)
{
    if (!IA.Accroupi || !IA.MasqueAccroupi)
        return;
    unsigned& B = A<unsigned>(P + IA.Accroupi);
    B = Oui ? (B | IA.MasqueAccroupi) : (B & ~IA.MasqueAccroupi);
}

// --- cible du suiveur de face (demi-tours sur place) ---------------------------------------------------------------
// Le suiveur de face du modèle d'action (ActionModel.FaceTracker) tient la cible que le corps de l'ennemi doit regarder
// (TrackTargetEntries). Relevé en combat à la gare : chez l'hôte, les ennemis n'en ont pas ; chez le client, celle que
// leur IA d'ici avait choisie avant d'être suspendue (le joueur d'ici, XHuman_0), gardée tant qu'ils sont pilotés : à
// l'arrêt, le graphe d'action les faisait pivoter sur place vers elle (TurnInPlace ; le demi-tour allait du côté du
// joueur d'ici 18 fois sur 21) alors que leur cap est celui de l'hôte. On l'efface comme chez l'hôte (acteur nul, type
// 0) ; rendue à l'IA si c'est toujours le joueur d'ici. Désactiver l'entrée (bIsEnabled) faisait pire.
// Disposition de XAnimationTrackerTargetEntry (build 10404041) : TrackTarget.TrackTargetType +0, TrackTargetActor +4,
// Handle +0x5C, taille 0x64.
uintptr_t PionJoueurCourant = 0;  // joueur d'ici (SuivreEnnemis)
unsigned CiblesFaceEffacees = 0, CiblesFaceRendues = 0;
constexpr uintptr_t EntreeFaceTaille = 0x64, EntreeFaceActeur = 4, EntreeFacePoignee = 0x5c;

// entrées de cible du suiveur de face de P (nombre dans N), ou 0
uintptr_t EntreesFace(uintptr_t P, int32_t& N)
{
    static uintptr_t DFace = 0, DEntrees = 0;
    static bool Essaye = false;
    N = 0;
    const uintptr_t AM = DAl.Action ? A<uintptr_t>(P + DAl.Action) : 0;
    if (!AM)
        return 0;
    if (!Essaye)
    {
        const uintptr_t Tr0 = (DFace = Decalage(AM, "FaceTracker")) ? A<uintptr_t>(AM + DFace) : 0;
        if (DFace && !Tr0)
            return 0;  // pas encore de suiveur : on réessaiera
        Essaye = true;
        DEntrees = Tr0 ? Decalage(Tr0, "TrackTargetEntries") : 0;
        Noter("coop: AI face-target override: %s\n", DEntrees ? "cleared on client" : "not found");
    }
    const uintptr_t Tr = DFace && DEntrees ? A<uintptr_t>(AM + DFace) : 0;
    if (!Tr)
        return 0;
    N = (std::min)(A<int32_t>(Tr + DEntrees + 4), 16);
    return N > 0 ? A<uintptr_t>(Tr + DEntrees) : 0;
}

// chez le client, sur l'ennemi sans cerveau : plus de cible pour le suiveur de face, comme chez l'hôte
void EffacerCibleFace(uintptr_t P, Autorite& Au)
{
    if (EssaiCoupe(L"sans_face.essai"))
        return;
    int32_t N;
    const uintptr_t T = EntreesFace(P, N);
    for (int32_t K = 0; T && K < N; ++K)
    {
        const uintptr_t E = T + K * EntreeFaceTaille;
        uintptr_t& Acteur = A<uintptr_t>(E + EntreeFaceActeur);
        if (!Acteur)
            continue;
        if (!Au.FaceActeur)
        {
            Au.FaceActeur = Acteur;
            Au.FaceType = A<uint8_t>(E);
            Au.FacePoignee = A<int32_t>(E + EntreeFacePoignee);
        }
        Acteur = 0;
        A<uint8_t>(E) = 0;
        ++CiblesFaceEffacees;
    }
}

// rendu à son IA : sa cible remise si c'est toujours le joueur d'ici (un autre acteur a pu disparaître depuis)
void RendreCibleFace(uintptr_t P, Autorite& Au)
{
    const uintptr_t Acteur = Au.FaceActeur;
    Au.FaceActeur = 0;
    if (!Acteur || Acteur != PionJoueurCourant)
        return;
    int32_t N;
    const uintptr_t T = EntreesFace(P, N);
    for (int32_t K = 0; T && K < N; ++K)
    {
        const uintptr_t E = T + K * EntreeFaceTaille;
        if (A<int32_t>(E + EntreeFacePoignee) == Au.FacePoignee && !A<uintptr_t>(E + EntreeFaceActeur))
        {
            A<uintptr_t>(E + EntreeFaceActeur) = Acteur;
            A<uint8_t>(E) = Au.FaceType;
            ++CiblesFaceRendues;
            return;
        }
    }
}

// --- demi-tours sur place bloqués (v26) ----------------------------------------------------------------------------
// Le graphe d'action fait pivoter un ennemi sur place (XAction_TurnTo, séquences TurnInPlace) quand son cap s'écarte
// trop de ce qu'il doit regarder (exe désassemblé, FUN_00bfb790) :
// - avec une direction de pilotage (ActionContext.DesiredSteeringParams non nulle : il part ou marche), de plus de
//   MoveDirectionTurnTresholdDeg (30°, de l'action, partagée par tous les ennemis de la copie, lue telle quelle) ;
// - sans, de sa cible de face, sinon de visée, sinon de regard : de plus du seuil de la cible
//   (XAnimationTrackerTargetEntry.TurnToThresholdOverride, +0x58, s'il est positif ; -1 relevé partout), sinon de celui
//   de l'action (visée 50°, regard 65°).
// Chez le client, le cap de l'ennemi piloté suit celui de l'hôte, mais son graphe a du retard (il part ou s'arrête une
// image ou deux après, finit un départ quand l'hôte court déjà) : il voyait le cap tourner sous lui et pivotait pour
// revenir (relevé à la gare : 7 à 27 demi-tours en 90 s sans pareil chez l'hôte, au départ, en marche, à l'arrêt).
// Maintenant, chez le client, tant qu'un ennemi est piloté : seuil de l'action en mouvement à 180° (comparé sur deux
// combats : 18 demi-tours sans pareil au lieu de 37), et sur chaque ennemi piloté, seuil de ses cibles de visée et de
// regard à 180°, sauf quand celui de l'hôte pivote (SignePivote) : seuil du jeu, il pivote alors comme lui s'il est
// assez écarté. Essayé et écarté : 1° pendant que l'hôte pivote (trois combats : 11 demi-tours contre 5 chez l'hôte ;
// avec le seuil du jeu, 4 contre 7, le cap suivant quand même). Rendu à son IA : -1.
// Copies de test : sans_pivot.essai à côté de la DLL du client coupe ce réglage.
constexpr uintptr_t EntreeSeuilPivot = 0x58;  // TurnToThresholdOverride (float) d'une XAnimationTrackerTargetEntry
constexpr float PivotBloque = 180.0f, PivotLibre = -1.0f;
unsigned PivotsLibres = 0, PivotsBloques = 0;  // images d'ennemis pilotés laissés pivoter / bloqués, bilan

// chez le client : seuil de demi-tour de toutes les cibles des suiveurs de visée et de regard de P
void SeuilsPivot(uintptr_t P, float Seuil)
{
    static uintptr_t DVisee = 0, DRegard = 0, DEntrees = 0;
    static bool Essaye = false;
    const uintptr_t AM = DAl.Action ? A<uintptr_t>(P + DAl.Action) : 0;
    if (!AM)
        return;
    if (!Essaye)
    {
        DVisee = Decalage(AM, "AimTracker");
        DRegard = Decalage(AM, "LookTracker");
        const uintptr_t Tr0 = DVisee ? A<uintptr_t>(AM + DVisee) : 0;
        if (DVisee && !Tr0)
            return;  // pas encore de suiveur : on réessaiera
        Essaye = true;
        DEntrees = Tr0 ? Decalage(Tr0, "TrackTargetEntries") : 0;
        Noter("coop: AI idle-turn filter: %s\n", DEntrees && DRegard ? "active" : "trackers not found");
    }
    if (!DEntrees)
        return;
    for (const uintptr_t D : {DVisee, DRegard})
    {
        const uintptr_t Tr = D ? A<uintptr_t>(AM + D) : 0;
        const int32_t N = Tr ? (std::min)(A<int32_t>(Tr + DEntrees + 4), 16) : 0;
        const uintptr_t T = N > 0 ? A<uintptr_t>(Tr + DEntrees) : 0;
        for (int32_t K = 0; T && K < N; ++K)
            A<float>(T + K * EntreeFaceTaille + EntreeSeuilPivot) = Seuil;
    }
}

// chez le client : seuil de demi-tour en mouvement des XAction_TurnTo de la copie, 180° (Bloquer) ou celui du jeu
struct
{
    std::vector<std::pair<uintptr_t, float>> Actions;  // instance, seuil d'origine
    uintptr_t Monde = 0;
    double Cherche = -100;
    bool Bloque = false;
} PivotMarche;
void SeuilPivotMarche(bool Bloquer, double Maintenant)
{
    auto& S = PivotMarche;
    if (S.Monde != MondeEnnemis)
    {
        S = {};
        S.Monde = MondeEnnemis;
    }
    if (Bloquer && S.Actions.empty() && Maintenant - S.Cherche > 10)
    {
        S.Cherche = Maintenant;
        for (int K = 0, T = NombreObjets(); K < T; ++K)
        {
            const uintptr_t O = ObjetNumero(K);
            if (O && !ClasseSaine(O))
                continue;
            if (O && EstA(O, "XAction_TurnTo") && Nom(O).rfind("Default__", 0) != 0)
                if (const uintptr_t D = Decalage(O, "MoveDirectionTurnTresholdDeg"))
                    S.Actions.emplace_back(O + D, A<float>(O + D));
        }
        Noter("coop: AI turn-in-place actions: %zu found\n", S.Actions.size());
    }
    if (S.Actions.empty() || Bloquer == S.Bloque)
        return;
    S.Bloque = Bloquer;
    for (const auto& [Ad, Avant] : S.Actions)
        A<float>(Ad) = Bloquer ? PivotBloque : Avant;
}

void Rendre(uintptr_t P, Autorite& Au, const char* Pourquoi)
{
    if (!Au.Hote)
        return;
    Accroupir(P, false);
    if (const uintptr_t Slot = SlotEnnemi(P))
    {
        if (Au.ActionJouee)
            Appeler(Slot, "StopCustomAnim", {"0.2"});
        GarderSurPlace(Slot, false);
    }
    Au.ActionJouee = false;
    LibererAllure(P);
    RendreCibleFace(P, Au);
    SeuilsPivot(P, PivotLibre);
    if (Au.PossessionRecopiee && IA.Faction)
        A<uint8_t>(P + IA.Faction) = Au.FactionAvant;
    Au.PossessionRecopiee = false;
    Suspendre(P, false);
    Au.Hote = false;
    Au.Eligible = Au.Refus = -1;
    ++RendusLocale;
    static unsigned Notes = 0;
    if (Notes++ < 20)
        Noter("coop: AI: %s returned to local AI (%s)\n", Chemin(P).c_str(), Pourquoi);
}

// Le jeu note un coup reçu par le joueur (FUN_0094a5e0, __fastcall, pion dans ECX ; trouvé par Ghidra le 2026-11-11) :
// heure du dernier coup (XPawn.TimeLastHarmed, +0x2614) et heure de reprise de la recharge du bouclier (+0x2618, au
// moins 4 s plus tard, SecondsWithoutHarmRequiredForShieldRecharge). Sans lui, un bouclier entamé par écriture directe
// de XShield se remplissait en moins d'une demi-seconde : le tir allié et les dégâts décidés chez l'hôte n'y prenaient
// presque rien. Premiers octets vérifiés avant tout appel (autre version de l'exe : pas d'appel).
constexpr uintptr_t AdrNoterCoup = 0x0094a5e0;
void NoterCoupRecu(uintptr_t Pion)
{
    static const unsigned char Prologue[] = {0x51, 0xA1, 0xEC, 0xC3, 0x3A, 0x01, 0xD9, 0x40, 0x58};
    static const bool Bon = memcmp(reinterpret_cast<const void*>(AdrNoterCoup), Prologue, sizeof(Prologue)) == 0;
    static bool Dit = false;
    if (!Bon)
    {
        if (!Dit && (Dit = true))
            Noter("coop: shield: hit-notify function not found, delay skipped\n");
        return;
    }
    if (Pion)
        reinterpret_cast<void(__fastcall*)(uintptr_t)>(AdrNoterCoup)(Pion);
}

// dégâts décidés chez l'hôte retirés au joueur d'ici (bouclier puis vie) ; s'ils le tuent, le jeu le tue
void AppliquerDegatsHote(uintptr_t PionJoueur, uintptr_t P, float Reste)
{
    const uintptr_t DS = Decalage(PionJoueur, "XShield"), DV = Decalage(PionJoueur, "XHealth");
    if (!DV || A<float>(PionJoueur + DV) <= 0)
        return;  // déjà mort
    DegatsDeLHote += Reste;
    NoterCoupRecu(PionJoueur);
    float R = Reste;
    if (DS)
    {
        float& Bouclier = A<float>(PionJoueur + DS);
        const float Pris = std::clamp(R, 0.0f, (std::max)(0.0f, Bouclier));
        Bouclier -= Pris;
        R -= Pris;
    }
    float& Vie = A<float>(PionJoueur + DV);
    static unsigned Notes = 0;
    if (Notes++ < 10)
        Noter("coop: AI: %s hit me on host (%.0f dmg)\n", Chemin(P).c_str(), Reste);
    if (R <= 0)
        return;
    if (Vie - R > 0)
    {
        Vie -= R;
        return;
    }
    Vie = 1;
    char Tueur[16];
    sprintf_s(Tueur, "0x%08x", static_cast<unsigned>(P));
    Noter("coop: AI: killed by %s (on host)\n", Chemin(P).c_str());
    Appeler(PionJoueur, "XKilledBy", {Tueur});
}

// dégâts que l'ennemi P a faits chez l'hôte au partenaire (nous) : la part pas encore appliquée. Avec les tirs par la
// vraie arme (Natif), seulement la part mêlée (DegatsMelee) : pour les balles, le jeu d'ici décide, murs compris.
void SubirDegatsEnnemi(uintptr_t PionJoueur, uintptr_t P, Autorite& Au, const EntreePosition& E, bool Natif)
{
    const float Cumul = E.DegatsPartenaire;
    if (Cumul < Au.Appliques)
        Au.Appliques = Cumul;  // un autre pion chez l'hôte (cumul reparti de zéro)
    const float Reste = (std::min)(Cumul - Au.Appliques, 400.0f);  // au plus 400 par image : le reste suit
    const uint16_t Melee = static_cast<uint16_t>(E.DegatsMelee - Au.MeleeAppliques);
    if (Reste <= 0 || !PionJoueur)
        return;
    Au.Appliques += Reste;
    DegatsHoteVus += Reste;
    if (!Natif)
        AppliquerDegatsHote(PionJoueur, P, Reste);
    else if (Melee && Melee <= Reste + 1)  // la part mêlée de ce qui vient d'arriver
    {
        Au.MeleeAppliques = E.DegatsMelee;
        AppliquerDegatsHote(PionJoueur, P, Melee);
    }
    else
        Au.MeleeAppliques = E.DegatsMelee;
}

void JouerTirEnnemi(uintptr_t P);  // plus bas, avec les effets de l'arme
int TirerVraiment(uintptr_t P, const EntreePosition& E, uintptr_t PionJoueur, Autorite& Au);
void ViserCommeLHote(uintptr_t P, const EntreePosition& E, uintptr_t PionJoueur, Autorite& Au);

// chez l'autre : appelé par SuivreEnnemis à chaque image pour chaque ennemi vivant
void PiloterEnnemi(uint32_t Id, uintptr_t P, const Ennemi& En, uintptr_t PionJoueur, double Maintenant)
{
    if (FaitFoi() || !IA.Prets || !ForceUpdate || ParmsForceUpdate.empty())
        return;
    Autorite& Au = Autorites[P];
    const uintptr_t C = ControleurIA(P);
    if (C && !Au.Hote && AttaqueIA(C))
        Au.CombatVu = true;
    const auto I = PositionsDistantes.find(Id);
    if (I == PositionsDistantes.end() || Maintenant - I->second.Heure > 1.0)
    {
        Rendre(P, Au, "dropped by host");
        return;
    }
    const EntreePosition& E = I->second.E;
    const uint8_t Ph = A<uint8_t>(P + IA.Phys);
    const bool MemeSection = A<int32_t>(P + IA.Sec) == E.Section;
    const bool PossedeHote = (E.Drapeaux & EnnemiPossede) != 0;
    if (PossedeHote && IA.Faction)
    {
        if (!Au.PossessionRecopiee)
        {
            Au.FactionAvant = A<uint8_t>(P + IA.Faction);
            Au.PossessionRecopiee = true;
            Noter("coop: AI: %s possessed on host -> mirroring faction %u\n", Chemin(P).c_str(), E.Faction);
        }
        A<uint8_t>(P + IA.Faction) = E.Faction;
    }
    else if (Au.PossessionRecopiee)
    {
        if (IA.Faction)
            A<uint8_t>(P + IA.Faction) = Au.FactionAvant;
        Au.PossessionRecopiee = false;
    }
    const bool PossedeLocalSeulement = (A<uint8_t>(P + IA.Hypnose) != 255) && !PossedeHote;
    // autorité : retour immédiat à l'IA d'ici si quelque chose d'ici agit sur lui ou si ce n'est plus le même
    const bool Dur = !C || (Ph != 0 && Ph != 1) || PossedeLocalSeulement || E.Rang != static_cast<uint8_t>(En.MortsLocales) ||
                     VivantsParId[Id] > 1 || !MemeSection;
    // Take host authority as soon as enemy is in combat on host (no local CombatVu gate); brief 0.15s settle with
    // weapon drawn, or 0.6s max wait for unarmed/melee/staggered enemies so they don't stay unsynced.
    const bool PretBase = PiloteIA && (E.Drapeaux & Pilotable) && Maintenant - I->second.Heure < 0.5 &&
                          !A<uintptr_t>(P + IA.Scripte);
    const bool Propose = PretBase && (A<uintptr_t>(P + IA.Arme) || (Au.Eligible >= 0 && Maintenant - Au.Eligible >= 0.45));
    if (Au.Hote)
    {
        if (Dur)
            Rendre(P, Au, Ph != 0 && Ph != 1 ? "knocked back locally" : PossedeLocalSeulement ? "possessed locally" : "changed");
        else if (PretBase)
            Au.Refus = -1;
        else if (Au.Refus < 0)
            Au.Refus = Maintenant;
        else if (Maintenant - Au.Refus > 1.0)
            Rendre(P, Au, (E.Drapeaux & EnCombat) ? "scripted or duplicate" : "left combat on host");
    }
    else if (!Dur && PretBase)
    {
        if (Au.Eligible < 0)
            Au.Eligible = Maintenant;
        else if ((A<uintptr_t>(P + IA.Arme) && Maintenant - Au.Eligible >= 0.15) ||
                 (Propose && Maintenant - Au.Eligible >= 0.6))
        {
            Suspendre(P, true);
            Au.Hote = true;
            Au.Refus = -1;
            Au.Appliques = E.DegatsPartenaire;  // ce qu'il a fait avant ne compte pas : son IA d'ici frappait encore
            Au.MeleeAppliques = E.DegatsMelee;
            Au.TirsJoues = E.Tirs;
            Au.ActionNumero = E.ActionNumero;  // une action déjà commencée n'est pas reprise au milieu
            ++PrisesHote;
            static unsigned Notes = 0;
            if (Notes++ < 20)
                Noter("coop: AI: %s driven by host\n", Chemin(P).c_str());
        }
    }
    else
        Au.Eligible = -1;
    if (!MemeSection || (Au.Hote ? A<uint8_t>(P + IA.Phys) != 0 : Ph != 1))  // 1 : PHYS_Walking
        return;
    double& Derniere = DernierPilotage[Id];
    const double Dt = std::clamp(Maintenant - Derniere, 0.0, 0.1);
    Derniere = Maintenant;
    // position chez l'hôte maintenant : la dernière reçue, prolongée par sa vitesse (au plus 0,25 s)
    const double Avance = (std::min)(Maintenant - I->second.Heure, 0.25);
    float Cible[3];
    for (int K = 0; K < 3; ++K)
        Cible[K] = E.Position[K] + static_cast<float>(E.Vitesse[K] * Avance);
    // accroupi chez l'hôte (v20) : son cylindre y est réduit (135 -> 75) et son centre 60 plus bas ; ici le cylindre
    // reste debout : centre remonté d'autant, pieds au sol, et bIsCrouched pour l'animation
    if (Au.Hote)
    {
        const bool Accroupi = (E.Drapeaux & EnnemiAccroupi) != 0;
        Accroupir(P, Accroupi);
        const uintptr_t Cy = IA.Cylindre ? A<uintptr_t>(P + IA.Cylindre) : 0;
        if (Accroupi && Cy && IA.HautCylindre && IA.HautAccroupi)
            Cible[2] += std::clamp(A<float>(Cy + IA.HautCylindre) - A<float>(P + IA.HautAccroupi), 0.0f, 120.0f);
    }
    float* L = reinterpret_cast<float*>(P + IA.Loc);
    const double D = std::sqrt((L[0] - Cible[0]) * (L[0] - Cible[0]) + (L[1] - Cible[1]) * (L[1] - Cible[1]) +
                               (L[2] - Cible[2]) * (L[2] - Cible[2]));
    // glissement : la moitié de l'écart rattrapée en 1/36 s environ ; au-delà de EcartReplacement, d'un coup
    const float F = D > EcartReplacement ? 1.0f : static_cast<float>(1 - std::exp(-25.0 * Dt));
    for (int K = 0; K < 3; ++K)
        L[K] += (Cible[K] - L[K]) * F;
    // cap : celui de l'hôte, d'un coup (l'IA d'ici tourne à 540° par seconde vers son joueur : un glissement serait
    // repris à chaque image). Sans cerveau, glissé comme la position : reçu 15 fois par seconde, d'un coup il tournait
    // par à-coups, que le réseau d'animation prenait pour des virages (demi-tours sur place, TurnInPlace : mesuré à la
    // gare, 60 à 98 en 90 s chez le client contre 7 avec le glissement ; écrire aussi DesiredRotation en ajoutait)
    int32_t& Cap = A<int32_t>(P + IA.Rot + 4);
    Cap = Au.Hote && !AllureCoupee() && F < 1 ? AngleProche(Cap, E.Lacet, 1 - std::exp(-15.0 * Dt)) & 0xffff : E.Lacet;
    if (Au.Hote)
    {
        memcpy(reinterpret_cast<void*>(P + IA.Vit), E.Vitesse, sizeof(E.Vitesse));  // animation de course
        // tirs : un par image (l'arme refuse deux balles dans la même image), au plus 5 en attente ; un grand écart
        // (paquets perdus, autre pion) est sauté. Par la vraie arme vers la même cible (le jeu d'ici décide de la
        // touche), sinon en effets (étape 2)
        const uint16_t Nouveaux = static_cast<uint16_t>(E.Tirs - Au.TirsJoues);
        Au.TirsJoues = E.Tirs;
        if (Nouveaux < 30)
            Au.Dus = static_cast<uint8_t>((std::min)(Au.Dus + Nouveaux, 5));
        ImposerAllure(P, E);
        EffacerCibleFace(P, Au);
        if (!EssaiCoupe(L"sans_pivot.essai"))
        {
            const bool Libre = (E.Signes & SignePivote) != 0;
            SeuilsPivot(P, Libre ? PivotLibre : PivotBloque);
            ++(Libre ? PivotsLibres : PivotsBloques);
        }
        ViserCommeLHote(P, E, PionJoueur, Au);
        RejouerAction(P, E, Au.ActionNumero, Au.ActionJouee);
        // un tir refusé par l'arme (trop tôt après le précédent : un tir sur quatre, vu) est retenté aux images
        // suivantes, puis rejoué en effets
        if (Au.Dus)
        {
            const int R = TirerVraiment(P, E, PionJoueur, Au);
            if (R > 0 || R < 0 || ++Au.Attente > 8)
            {
                --Au.Dus;
                if (R <= 0)
                {
                    JouerTirEnnemi(P);
                    NatifsRefuses += R == 0;
                }
                Au.Attente = 0;
            }
        }
        if (!SanteIndependante)
            SubirDegatsEnnemi(PionJoueur, P, Au, E, TirNatif && !NatifEnPanne);
    }
    ProcessEvent(P, ForceUpdate, ParmsForceUpdate.data());
    ++Pilotes;
    if (D > EcartReplacement && Corrections++ < 10)
        Noter("coop: AI: %s snapped to host pos (delta %.0f)\n", Chemin(P).c_str(), D);
}

unsigned VisentPartenaire = 0, TirsSurPartenaire = 0, TouchesPartenaire = 0;
float DegatsPartenaireEstimes = 0, PointsPerdusIci = 0;
void SuivreTirsEnnemi(uintptr_t P, uintptr_t PionJoueur);  // plus bas, avec le tir allié
void SuivrePointsPerdus(uintptr_t Pion);
void OublierTirEnnemi(uintptr_t P);

// --- relevé des animations des ennemis (copies de test : anims.essai à côté de la DLL) --------------------------------
// Les ennemis sont animés par un réseau Morpheme (XMorphemeNetwork, en Animations du maillage), pas par un arbre
// d'animation : ses séquences en cours (CurrentlyActiveSequences) sont écrites au journal à chaque changement.
bool AnimsEssai = false;
std::unordered_map<uintptr_t, std::string> DernieresAnims;

void JournalAnims(uintptr_t P, const std::string& Cle)
{
    static double DernierEssai = -10;
    const double T = GetTickCount64() / 1000.0;
    if (MonRole == Role::Essai && T - DernierEssai > 0.5)
    {
        DernierEssai = T;
        AnimsEssai = GetFileAttributesW((DossierDll() + L"anims.essai").c_str()) != INVALID_FILE_ATTRIBUTES;
    }
    if (!AnimsEssai)
        return;
    static uintptr_t DM = 0, DA = 0;
    static int D = -1;
    if (!DM)
        DM = Decalage(P, "Mesh");
    const uintptr_t M = DM ? A<uintptr_t>(P + DM) : 0;
    if (M && !DA)
        DA = Decalage(M, "Animations");
    const uintptr_t N = M && DA ? A<uintptr_t>(M + DA) : 0;
    if (!N || !EstA(N, "XMorphemeNetwork"))
        return;
    if (D < 0)  // tableau d'AnimSequence
    {
        const uintptr_t PS = Champ(Classe(N), "CurrentlyActiveSequences");
        D = PS ? A<int>(PS + OfsOffset) : 0;
    }
    if (!D)
        return;
    const TableauObjets& Tab = A<TableauObjets>(N + D);
    std::string S;
    static uintptr_t DN = 0;
    for (int J = 0; J < Tab.Num && J < 16 && Tab.Data; ++J)
    {
        const uintptr_t Q = Tab.Data[J];
        if (Q && !DN)
            DN = Decalage(Q, "SequenceName");
        const uintptr_t Jeu = Q ? A<uintptr_t>(Q + OfsOuter) : 0;  // l'AnimSet
        S += (J ? ", " : "") + (Jeu ? Nom(Jeu) + ":" : std::string()) + (Q && DN ? TexteFName(Q + DN) : std::string("None"));
    }
    // heure (commune aux copies d'une même machine) et ennemi piloté par l'hôte : comparer les mêmes moments
    const auto Au = Autorites.find(P);
    const bool Pilote = Au != Autorites.end() && Au->second.Hote;
    // geste de l'hôte joué par-dessus (nœud Matinee) : la locomotion en dessous ne se voit pas
    static uintptr_t DJ = 0;
    static unsigned MJ = 0;
    const uintptr_t Slot = Pilote ? SlotEnnemi(P) : 0;
    if (Slot && !DJ)
        if (const uintptr_t PJ = Champ(Classe(Slot), "bIsPlayingCustomAnim"))
            DJ = A<int>(PJ + OfsOffset), MJ = A<unsigned>(PJ + OfsInner);
    if (Slot && DJ && (A<unsigned>(Slot + DJ) & MJ))
        S += " [geste]";
    if (Pilote)
        S += " [driven]";
    std::string& Avant = DernieresAnims[P];
    if (S != Avant)
    {
        Avant = S;
        Noter("coop: anims %s (peer %d, %.2fs): %s\n", Cle.c_str(), Moi, T, S.c_str());
    }
}

void SuivreEnnemis(uintptr_t PionJoueur, double Maintenant)
{
    PionJoueurCourant = PionJoueur;
    const uintptr_t W = Monde(), WI = WorldInfo();
    if (!W || !WI)
        return;
    if (W != MondeEnnemis)
    {
        MondeEnnemis = W;
        Ennemis.clear();
        PionsConnus.clear();
        Autorites.clear();
        ArriveDepuis.clear();
        SequencesPivot.clear();
        ActionsHote.clear();
        VivantsParId.clear();
    }
    for (auto& [Id, E] : Ennemis)
        E.Present = false;
    static bool Essaye = false;  // réflexion inattendue : on n'insiste pas à chaque image
    if (!OfsSante && PionJoueur && !Essaye)
    {
        Essaye = true;
        if (!PreparerOffsetsEnnemis(PionJoueur, WI))
            Noter("coop: AI: missing properties (SpawnInfo/XHealth/PawnList), enemy sync disabled\n");
    }
    if (!OfsSante)
        return;
    EnnemisHUDCapture.clear();
    while (!DegatsHUDCapture.empty() && Maintenant - DegatsHUDCapture.front().SpawnTime > 0.90)
        DegatsHUDCapture.pop_front();

    // Camera position & forward direction (in persistent world coordinates) for enemy HP bar aiming/distance filtering
    bool CamPourEnnemi = false;
    double CamPosEnn[3] = {}, CamFwdEnn[3] = {};
    const uintptr_t PCLoc = ControleurLocal();
    const uintptr_t CamLoc = PCLoc ? LireObjet(PCLoc, "PlayerCamera") : 0;
    if (CamLoc && (AfficherEnnemiHP || AfficherDegatsFlottants))
    {
        const uintptr_t PCache = Champ(Classe(CamLoc), "CameraCache");
        const uintptr_t StCache = PCache ? A<uintptr_t>(CamLoc + OfsInner) : 0;
        const uintptr_t PPov = StCache ? Champ(StCache, "POV") : 0;
        const uintptr_t StPov = PPov ? A<uintptr_t>(PPov + OfsInner) : 0;
        const uintptr_t PLoc = StPov ? Champ(StPov, "Location") : 0;
        const uintptr_t PRot = StPov ? Champ(StPov, "Rotation") : 0;
        if (PCache && PPov && PLoc && PRot)
        {
            const uintptr_t BasePov = CamLoc + A<int>(PCache + OfsOffset) + A<int>(PPov + OfsOffset);
            const float* CL = reinterpret_cast<const float*>(BasePov + A<int>(PLoc + OfsOffset));
            const int32_t* CR = reinterpret_cast<const int32_t*>(BasePov + A<int>(PRot + OfsOffset));
            CamPosEnn[0] = CL[0];
            CamPosEnn[1] = CL[1];
            CamPosEnn[2] = CL[2];
            const uintptr_t DSecCam = Decalage(CamLoc, "XFloatingSectionIndex");
            const int32_t SecCam = DSecCam ? A<int32_t>(CamLoc + DSecCam) : 0;
            if (const float* M = SecCam ? MatriceSection(SecCam) : nullptr)
            {
                double Tmp[3];
                ParSection(M, CamPosEnn, Tmp, true);
                memcpy(CamPosEnn, Tmp, sizeof(CamPosEnn));
            }
            constexpr double UnrToRad = 3.14159265358979323846 / 32768.0;
            const double P_ = CR[0] * UnrToRad, Y_ = CR[1] * UnrToRad;
            CamFwdEnn[0] = std::cos(P_) * std::cos(Y_);
            CamFwdEnn[1] = std::cos(P_) * std::sin(Y_);
            CamFwdEnn[2] = std::sin(P_);
            CamPourEnnemi = true;
        }
    }
    const uintptr_t OfsLocFallback = PionJoueur ? Decalage(PionJoueur, "XPrivateLocalLocation") : 0;
    const uintptr_t OfsSecFallback = PionJoueur ? Decalage(PionJoueur, "XFloatingSectionIndex") : 0;

    int Garde = 0;
    VisentPartenaire = 0;
    SuivrePointsPerdus(PionJoueur);
    for (uintptr_t P = A<uintptr_t>(WI + OfsListePions); P && Garde < 1000; P = A<uintptr_t>(P + OfsPionSuivant), ++Garde)
    {
        if (P == PionJoueur)
            continue;
        auto K = PionsConnus.find(P);
        if (K == PionsConnus.end() || K->second.NomIndice != A<int>(P + OfsName) ||
            K->second.NomNumero != A<int>(P + OfsName + 4))
        {
            const uintptr_t C = A<uintptr_t>(P + OfsControleur);
            if (!C)
                continue;  // pas encore possédé (ou déjà mort) : on l'identifiera plus tard
            // Elizabeth : chacun la sienne, qui suit son joueur (ni pilotée par l'hôte, ni comptée comme ennemie)
            PionConnu N{0, A<int>(P + OfsName), A<int>(P + OfsName + 4),
                        EstA(C, "PlayerController") || EstA(C, "XAIElizabethController") || !EstA(P, "XPawn")};
            std::string Cle;
            if (!N.Ignorer)
            {
                N.Id = Identifier(P, Cle);
                Ennemis[N.Id].Cle = Cle;
            }
            K = PionsConnus.insert_or_assign(P, N).first;
            Autorites.erase(P);  // autre pion à la même adresse
            ActionsHote.erase(P);
            OublierTirEnnemi(P);
            DernieresAnims.erase(P);
        }
        PionConnu& Kp = K->second;
        if (Kp.Ignorer || Kp.Mort)
            continue;
        Ennemi& E = Ennemis[Kp.Id];
        E.Present = true;
        PreparerIA(P, A<uintptr_t>(P + OfsControleur));
        JournalAnims(P, E.Cle);
        ++VivantsImage[Kp.Id];
        NoterPositionEnnemi(Kp.Id, P, PionJoueur, E);
        SuivreTirsEnnemi(P, PionJoueur);
        // points d'un ennemi = bouclier + vie : un tir use le bouclier d'abord, les dégâts reçus aussi
        float& Sante = A<float>(P + OfsSante);
        float* Bouclier = OfsBouclier ? &A<float>(P + OfsBouclier) : nullptr;
        float Pv = Sante, B = Bouclier && *Bouclier > 0 ? *Bouclier : 0;
        if (Kp.MaxPv <= 0.0f)
        {
            const float HM = LireFloat(P, "HealthMax");
            Kp.MaxPv = (HM > 0.0f && HM < 1e6f) ? HM : (std::max)(1.0f, Pv);
        }
        else if (Pv > Kp.MaxPv)
            Kp.MaxPv = Pv;
        if (B > Kp.MaxBouclier)
            Kp.MaxBouclier = B;

        float H = Pv + B;  // une recharge du bouclier fait monter H : ce n'est pas un dégât
        const bool ParTourelle = Kp.Vu >= 0 && H < Kp.Vu && Pv > 0 && BlesseParTourelleRecopiee(P);
        const bool ParRejeu = !ParTourelle && Kp.Vu >= 0 && H < Kp.Vu && Pv > 0 && BlesseParEnnemiPilote(P);
        if (ParRejeu)
        {
            static unsigned Notes = 0;
            if (Notes++ < 10)
                Noter("coop: AI %s hit by replayed shot of %s: HP restored (host authoritative)\n", Chemin(P).c_str(),
                      Chemin(A<uintptr_t>(P + OfsDernierBlesseur)).c_str());
            ++BlessuresRejeuAnnulees;
        }
        if (ParTourelle || ParRejeu)
        {
            // balle d'une tourelle recopiée, ou d'un ennemi qui rejoue un tir de l'hôte : points remis
            if (Bouclier)
                *Bouclier = Kp.VuBouclier;
            Sante = Kp.Vu - Kp.VuBouclier;
            Pv = Sante;
            B = Bouclier && *Bouclier > 0 ? *Bouclier : 0;
            H = Pv + B;
            if (ParTourelle)
                ++TouchesTourelleAnnulees;
        }
        const uintptr_t DLocE = IA.Loc ? IA.Loc : OfsLocFallback;
        const uintptr_t DSecE = IA.Sec ? IA.Sec : OfsSecFallback;
        const int32_t SecE = DSecE ? A<int32_t>(P + DSecE) : 0;
        const float* LocE = DLocE ? reinterpret_cast<const float*>(P + DLocE) : nullptr;
        auto EnregistrerDegatHUD = [&](float Dmg, bool HitSh, bool FromPart) {
            if (!AfficherDegatsFlottants || !LocE || !PositionSaine(LocE) || Dmg < 0.5f)
                return;
            while (DegatsHUDCapture.size() >= 32)
                DegatsHUDCapture.pop_front();
            DmgPopupHUD Pop{};
            Pop.Pos[0] = LocE[0];
            Pop.Pos[1] = LocE[1];
            Pop.Pos[2] = LocE[2] + 68.0f;
            Pop.Section = SecE;
            Pop.Amount = Dmg;
            Pop.HitShield = HitSh;
            Pop.FromPartner = FromPart;
            Pop.SpawnTime = Maintenant;
            DegatsHUDCapture.push_back(Pop);
        };
        if (Kp.Vu >= 0 && H < Kp.Vu)
        {
            const float DmgLocal = Kp.Vu - H;
            const bool ToucheBouclier = (Kp.VuBouclier > 0.5f && B < Kp.VuBouclier - 0.1f);
            E.DegatsLocaux += DmgLocal;
            E.Change = Maintenant;
            Kp.DernierDegatHeure = Maintenant;
            EnregistrerDegatHUD(DmgLocal, ToucheBouclier, false);
            // qui l'a blessé ici (partagé ensuite avec le partenaire) : relevé pendant une tourelle recopiée (essai de la
            // possession : l'ennemi posé perdait parfois des points chez l'hôte, venus d'ici)
            static unsigned NotesBlesse = 0;
            if (!TourellesSansDegats.empty() && NotesBlesse++ < 20)
            {
                if (!OfsDernierBlesseur)
                    OfsDernierBlesseur = Decalage(P, "LastDamager");
                const uintptr_t Qui = OfsDernierBlesseur ? A<uintptr_t>(P + OfsDernierBlesseur) : 0;
                Noter("coop: AI %s damaged locally (%.0f dmg, damager %s)\n", Chemin(P).c_str(), Kp.Vu - H,
                      Qui && ObjetToujoursLa(Qui) ? Chemin(Qui).c_str() : "none");
            }
        }
        Kp.Vu = H;
        Kp.VuBouclier = B;
        if (Pv <= 0)
        {
            ++TuesIci;
            Noter("coop: AI %s killed locally (kill #%d from spawner; local dmg %.0f, partner "
                  "%.0f)\n", E.Cle.c_str(), E.MortsLocales + 1, E.DegatsLocaux, E.Appliques);
            CompterMort(E, Kp, Maintenant);
            Autorites.erase(P);
            continue;
        }
        const bool MemeEnnemi = E.MortsDistantes == E.MortsLocales;
        if (E.MortsDistantes > E.MortsLocales || (MemeEnnemi && E.DegatsDistants - E.Appliques >= H))
        {
            ++TuesParPartenaire;
            Noter("coop: AI %s killed by partner (kill #%d from spawner)\n", E.Cle.c_str(),
                  E.MortsLocales + 1);
            CompterMort(E, Kp, Maintenant);
            if (const auto Au = Autorites.find(P); Au != Autorites.end())
            {
                Rendre(P, Au->second, "killed on host");  // réveillé avant de mourir (mort vérifiée dans cet ordre)
                Autorites.erase(Au);
            }
            Tuer(P);
        }
        else if (MemeEnnemi && E.DegatsDistants > E.Appliques)
        {
            const float Reste = E.DegatsDistants - E.Appliques;
            const float SurBouclier = Reste < B ? Reste : B;
            if (Bouclier)
                *Bouclier = B - SurBouclier;
            Sante = Pv - (Reste - SurBouclier);
            E.Appliques = E.DegatsDistants;
            Kp.Vu = H - Reste;
            Kp.VuBouclier = B - SurBouclier;
            Pv = Sante;
            B = Bouclier && *Bouclier > 0 ? *Bouclier : 0;
            Kp.DernierDegatHeure = Maintenant;
            if (AfficherDegatsPartenaire)
                EnregistrerDegatHUD(Reste, SurBouclier > 0.1f, true);
            ++DegatsRecus;
        }
        if (AfficherEnnemiHP && Pv > 0.0f && LocE && PositionSaine(LocE))
        {
            double WPos[3] = {LocE[0], LocE[1], LocE[2] + 95.0};
            if (const float* M = SecE ? MatriceSection(SecE) : nullptr)
            {
                double Tmp[3];
                ParSection(M, WPos, Tmp, true);
                memcpy(WPos, Tmp, sizeof(WPos));
            }
            float DistE = 0.0f;
            bool Aimed = false;
            if (CamPourEnnemi)
            {
                const double DX = WPos[0] - CamPosEnn[0], DY = WPos[1] - CamPosEnn[1], DZ = WPos[2] - CamPosEnn[2];
                const double D2 = DX * DX + DY * DY + DZ * DZ;
                DistE = static_cast<float>(std::sqrt(D2));
                if (DistE > 50.0f && DistE < 4200.0f)
                {
                    const double Dot = (DX * CamFwdEnn[0] + DY * CamFwdEnn[1] + DZ * CamFwdEnn[2]) / DistE;
                    Aimed = (Dot > 0.996);  // within ~5.1 deg of crosshair
                }
            }
            const bool Injured = (Pv < Kp.MaxPv - 0.5f) || (Kp.MaxBouclier > 0.5f && B < Kp.MaxBouclier - 0.5f) ||
                                 (Maintenant - Kp.DernierDegatHeure < 5.5);
            if ((!CamPourEnnemi || DistE < 4200.0f) && (Injured || Aimed))
                EnnemisHUDCapture.push_back(
                    EnnemiHUD{LocE[0], LocE[1], LocE[2] + 95.0f, SecE, Pv, Kp.MaxPv, B, Kp.MaxBouclier, Kp.DernierDegatHeure, DistE});
        }
        if (!Kp.Mort)
            PiloterEnnemi(Kp.Id, P, E, PionJoueur, Maintenant);
    }
    if (EnnemisHUDCapture.size() > 20)
    {
        std::sort(EnnemisHUDCapture.begin(), EnnemisHUDCapture.end(),
                  [](const EnnemiHUD& A_, const EnnemiHUD& B_) { return A_.Dist < B_.Dist; });
        EnnemisHUDCapture.resize(20);
    }
    VivantsParId.swap(VivantsImage);
    VivantsImage.clear();
    SousHote = 0;
    for (const auto& [P, Au] : Autorites)
        SousHote += Au.Hote;
    SeuilPivotMarche(SousHote > 0 && !EssaiCoupe(L"sans_pivot.essai"), Maintenant);  // chez le client seulement
    if (Autorites.size() > 300)  // pions disparus sans mort vue (fin de niveau...) : on oublie ceux qui ont leur IA
        for (auto I = Autorites.begin(); I != Autorites.end();)
            I = I->second.Hote ? std::next(I) : Autorites.erase(I);
}

void EnvoyerEnnemis(double Maintenant)
{
    if (Maintenant - DernierEnvoiEnnemis < PeriodeEnnemis)
        return;
    DernierEnvoiEnnemis = Maintenant;
    // Master_P porte toute la campagne : la liste grandit. Les ennemis changés depuis 3 s partent dans chaque paquet ;
    // les autres (déjà envoyés) tournent dans la place qui reste.
    std::vector<uint32_t> Recents, Anciens;
    for (const auto& [Id, E] : Ennemis)
        if (E.DegatsLocaux > 0 || E.MortsLocales > 0)
            (Maintenant - E.Change < 3.0 ? Recents : Anciens).push_back(Id);
    if (Recents.empty() && Anciens.empty())
        return;
    std::sort(Anciens.begin(), Anciens.end());
    if (!SessionPartenaire)
        return;  // le partenaire ne nous a pas encore parlé : nos compteurs ne vaudraient pour aucune de ses sessions
    PaquetEnnemis P{MagiqueEnnemis, VersionPaquet, static_cast<uint32_t>(Moi), ++SequenceEnnemis,
                    Empreinte(NomDuMonde()), SessionPartenaire, 0, {}};
    auto Ajouter = [&P](uint32_t Id) {
        const Ennemi& E = Ennemis[Id];
        P.E[P.Nombre++] = EntreeEnnemi{Id, static_cast<uint16_t>(E.MortsLocales), E.DegatsLocaux};
    };
    for (size_t I = 0; I < Recents.size() && P.Nombre < MaxEntrees; ++I)
        Ajouter(Recents[I]);
    const size_t N = Anciens.size() < static_cast<size_t>(MaxEntrees - P.Nombre) ? Anciens.size() : MaxEntrees - P.Nombre;
    for (size_t I = 0; I < N; ++I)
        Ajouter(Anciens[(RotationEnvoi + I) % Anciens.size()]);
    RotationEnvoi += N;
    EnvoyerOctets(&P, static_cast<int>(offsetof(PaquetEnnemis, E) + P.Nombre * sizeof(EntreeEnnemi)));
}

// --- Shared Host-Authoritative Elizabeth (#1) ----------------------------------------------------------------------
#pragma pack(push, 1)
struct PaquetElizabeth
{
    uint32_t Magique;
    uint32_t Version;
    uint32_t Copie;
    uint32_t Monde;
    uint32_t SessionPartenaire;
    uint32_t Sequence;
    int32_t Section;
    float Position[3];
    float Vitesse[3];
    int32_t Lacet;
    uint8_t Etats;  // 1=Active, 2=Crouched, 4=Hidden, 8=Scripted, 16=SigneFreine, 32=SignePivote
    uint8_t Allure;
    uint8_t ActionNumero;
    uint8_t Reserve;
    uint32_t Action;
};
#pragma pack(pop)
static_assert(sizeof(PaquetElizabeth) <= TailleMaxPaquet, "PaquetElizabeth trop grand");

PaquetElizabeth DernierLizRecu{};
double HeureLizRecue = -100.0;
uintptr_t LizPilotee = 0;
uint8_t LizActionNum = 0;
bool LizActionJouee = false;
double DernierEnvoiLiz = 0.0;
double DernierPilotageLiz = 0.0;
uint32_t SeqLiz = 0;

void LibererElizabeth()
{
    if (LizPilotee && ObjetToujoursLa(LizPilotee))
    {
        if (IA.Prets)
            Suspendre(LizPilotee, false);
        LibererAllure(LizPilotee);
    }
    LizPilotee = 0;
    LizActionNum = 0;
    LizActionJouee = false;
}

void TraiterElizabeth(const void* Donnees, int N, double Maintenant)
{
    if (FaitFoi() || N != static_cast<int>(sizeof(PaquetElizabeth)))
        return;
    const auto& P = *static_cast<const PaquetElizabeth*>(Donnees);
    if (P.Magique != MagiqueElizabethTete || P.Version != VersionPaquet || static_cast<int>(P.Copie) == Moi ||
        P.SessionPartenaire != MaSession || P.Monde != Empreinte(NomDuMonde()) || !PositionSaine(P.Position))
        return;
    DernierLizRecu = P;
    HeureLizRecue = Maintenant;
    ++Recus;
}

void SuivreElizabeth(double Maintenant)
{
    const uintptr_t WI = WorldInfo();
    if (!WI || NomDuMonde() == "XEntry_P")
    {
        LizPilotee = 0;
        return;
    }
    const uintptr_t Liz = LireObjet(WI, "ActiveElizabethPawn");
    if (!Liz || !ObjetToujoursLa(Liz))
    {
        LizPilotee = 0;
        return;
    }

    if (FaitFoi())
    {
        if (!SharedElizabethActif || !SessionPartenaire || Maintenant - DernierEnvoiLiz < 0.05)
            return;
        if (!IA.Prets)
        {
            const uintptr_t C = LireObjet(WI, "ActiveElizabethController");
            if (C)
                PreparerIA(Liz, C);
        }
        const uintptr_t DLoc = IA.Loc ? IA.Loc : Decalage(Liz, "XPrivateLocalLocation");
        const uintptr_t DSec = IA.Sec ? IA.Sec : Decalage(Liz, "XFloatingSectionIndex");
        const uintptr_t DRot = IA.Rot ? IA.Rot : Decalage(Liz, "XPrivateLocalRotation");
        const uintptr_t DVit = IA.Vit ? IA.Vit : Decalage(Liz, "Velocity");
        if (!DLoc || !DRot)
            return;

        DernierEnvoiLiz = Maintenant;
        PaquetElizabeth P{MagiqueElizabethTete, VersionPaquet, static_cast<uint32_t>(Moi), Empreinte(NomDuMonde()),
                          SessionPartenaire, ++SeqLiz, DSec ? A<int32_t>(Liz + DSec) : 0, {}, {},
                          A<int32_t>(Liz + DRot + 4), 1, 0, 0, 0, 0};
        memcpy(P.Position, reinterpret_cast<void*>(Liz + DLoc), sizeof(P.Position));
        if (DVit)
            memcpy(P.Vitesse, reinterpret_cast<void*>(Liz + DVit), sizeof(P.Vitesse));
        if (!PositionSaine(P.Vitesse))
            memset(P.Vitesse, 0, sizeof(P.Vitesse));
        if (LireBooleen(Liz, "bIsCrouched"))
            P.Etats |= 2;
        if (LireBooleen(Liz, "bHidden"))
            P.Etats |= 4;
        if (IA.Scripte && A<uintptr_t>(Liz + IA.Scripte))
            P.Etats |= 8;
        if (IA.Acc)
        {
            const float* Ac = reinterpret_cast<const float*>(Liz + IA.Acc);
            if (Ac[0] * Ac[0] + Ac[1] * Ac[1] < 1.0f)
                P.Etats |= 16;
        }
        if (Pivote(Liz))
            P.Etats |= 32;
        P.Allure = AllureDe(Liz);
        EntreePosition Dummy{};
        ActionDe(Liz, Dummy);
        P.Action = Dummy.Action;
        P.ActionNumero = Dummy.ActionNumero;
        EnvoyerOctets(&P, sizeof(P));
        return;
    }

    // Client mirrors Host Elizabeth
    const bool Frais = SharedElizabethActif && EnLigneActif(Maintenant) && (Maintenant - HeureLizRecue < 1.2) &&
                       (DernierLizRecu.Etats & 1) != 0;
    const bool CutsceneHost = (DernierLizRecu.Etats & 8) != 0;
    const bool CutsceneLocal = (IA.Scripte && A<uintptr_t>(Liz + IA.Scripte) != 0);
    if (!Frais || CutsceneHost || CutsceneLocal || !IA.Prets || !ForceUpdate || ParmsForceUpdate.empty())
    {
        if (LizPilotee)
            LibererElizabeth();
        return;
    }
    if (LizPilotee != Liz)
    {
        if (LizPilotee)
            LibererElizabeth();
        Suspendre(Liz, true);
        LizPilotee = Liz;
        LizActionNum = DernierLizRecu.ActionNumero;
        LizActionJouee = false;
        Noter("coop: Elizabeth: Host-authoritative mirror active (%s)\n", Chemin(Liz).c_str());
    }

    const int32_t SecLocal = A<int32_t>(Liz + IA.Sec);
    double Cible[3] = {
        DernierLizRecu.Position[0] + DernierLizRecu.Vitesse[0] * (std::min)(Maintenant - HeureLizRecue, 0.2),
        DernierLizRecu.Position[1] + DernierLizRecu.Vitesse[1] * (std::min)(Maintenant - HeureLizRecue, 0.2),
        DernierLizRecu.Position[2] + DernierLizRecu.Vitesse[2] * (std::min)(Maintenant - HeureLizRecue, 0.2)
    };
    if (SecLocal != DernierLizRecu.Section)
    {
        const float* MH = DernierLizRecu.Section ? MatriceSection(DernierLizRecu.Section) : nullptr;
        const float* ML = SecLocal ? MatriceInverseSection(SecLocal) : nullptr;
        if ((DernierLizRecu.Section != 0 && !MH) || (SecLocal != 0 && !ML))
            return;
        if (MH)
        {
            double Tmp[3];
            ParSection(MH, Cible, Tmp, true);
            memcpy(Cible, Tmp, sizeof(Cible));
        }
        if (ML)
        {
            double Tmp[3];
            ParSection(ML, Cible, Tmp, true);
            memcpy(Cible, Tmp, sizeof(Cible));
        }
    }

    const double Dt = std::clamp(Maintenant - DernierPilotageLiz, 0.0, 0.1);
    DernierPilotageLiz = Maintenant;
    float* L = reinterpret_cast<float*>(Liz + IA.Loc);
    const double D = std::sqrt((L[0] - Cible[0]) * (L[0] - Cible[0]) + (L[1] - Cible[1]) * (L[1] - Cible[1]) +
                               (L[2] - Cible[2]) * (L[2] - Cible[2]));
    const float Alpha = D > 350.0 ? 1.0f : static_cast<float>(1.0 - std::exp(-24.0 * Dt));
    for (int K = 0; K < 3; ++K)
        L[K] += static_cast<float>(Cible[K] - L[K]) * Alpha;

    int32_t& Cap = A<int32_t>(Liz + IA.Rot + 4);
    Cap = Alpha < 1.0f ? (AngleProche(Cap, DernierLizRecu.Lacet, 1.0 - std::exp(-16.0 * Dt)) & 0xFFFF)
                       : DernierLizRecu.Lacet;
    Accroupir(Liz, (DernierLizRecu.Etats & 2) != 0);
    memcpy(reinterpret_cast<void*>(Liz + IA.Vit), DernierLizRecu.Vitesse, sizeof(DernierLizRecu.Vitesse));

    EntreePosition Ep{};
    Ep.Vitesse[0] = DernierLizRecu.Vitesse[0];
    Ep.Vitesse[1] = DernierLizRecu.Vitesse[1];
    Ep.Vitesse[2] = DernierLizRecu.Vitesse[2];
    Ep.Allure = DernierLizRecu.Allure;
    Ep.Signes = ((DernierLizRecu.Etats & 16) ? SigneFreine : 0) | ((DernierLizRecu.Etats & 32) ? SignePivote : 0);
    Ep.Action = DernierLizRecu.Action;
    Ep.ActionNumero = DernierLizRecu.ActionNumero;
    ImposerAllure(Liz, Ep);
    RejouerAction(Liz, Ep, LizActionNum, LizActionJouee);
    ProcessEvent(Liz, ForceUpdate, ParmsForceUpdate.data());
}

// --- rubrique MULTIJOUEUR du menu pause ------------------------------------------------------------------------
// Le menu pause (XSinglePlayerPauseScreen, film Scaleform) remplit sa liste en C++ : la méthode à 0x00b43480 appelle
// FUN_00b68160(section, L"MenuSelection", 5, liste), qui lit chaque libellé par FUN_00b29050 (« MenuSelection[i] »
// de UserInterface.<langue>), puis grise au besoin les entrées 1, 3 et 4 ; FUN_00b403c0(indice, actif) le refait
// sur la liste affichée. Le choix arrive à FUN_00b44550(indice), qui ignore les indices au-delà de 4.
// On passe le nombre à 6 (octet de « PUSH 5 ») et on insère MULTIJOUEUR en 3ᵉ position (après REPRENDRE POINT DE
// CONTRÔLE) : libellés, entrées grisées et choix sont décalés d'un cran au-delà. Son choix bascule la liste sur les
// réglages multijoueur (mêmes fonctions, nos libellés) ; le menu est fermé puis rouvert pour se redessiner.
constexpr uintptr_t AdrLibelle = 0x00b29050, AdrRemplirListe = 0x00b68160, AdrRemplirPause = 0x00b43480,
                    AdrChoixPause = 0x00b44550, AdrGriserPause = 0x00b403c0, AdrNombrePause = 0x00b4348c,
                    AdrSectionPause = 0x01403b54, AdrCleMenu = 0x011fb934;  // L"MenuSelection"
constexpr int PlaceMulti = 2;  // indice de MULTIJOUEUR dans la liste affichée
using FnLibelle = uintptr_t(__cdecl*)(uintptr_t Sortie, uintptr_t Section, const wchar_t* Cle, int Indice);
using FnRemplirListe = void(__cdecl*)(uintptr_t Section, const wchar_t* Cle, int Nombre, uintptr_t Liste);
using FnRemplirPause = void(__fastcall*)(uintptr_t Ecran, void*, uintptr_t Liste);           // __thiscall, RET 4
using FnChoixPause = void(__fastcall*)(uintptr_t Ecran, void*, uint8_t Indice);              // __thiscall, RET 4
using FnGriserPause = void(__fastcall*)(uintptr_t Ecran, void*, int Indice, int Actif);      // __thiscall, RET 8
FnLibelle VraiLibelle = nullptr;
FnRemplirPause VraiRemplirPause = nullptr;
FnChoixPause VraiChoixPause = nullptr;
FnGriserPause VraiGriserPause = nullptr;

// La liste du menu pause n'affiche que 6 entrées : la ligne d'état du partenaire (« PARTENAIRE : AVEC TOI ») a laissé
// la place au tir allié.
enum EntreeMulti { EntreePauseCoop, EntreeCollisions, EntreeTirAllie, EntreePauseFocus, EntreeRejoindre, EntreeRetour,
                   NombreEntreesMulti };
extern bool TirAllieActif;  // voir tir allié
bool PauseFocus = false;  // réglage : le jeu se met en pause quand sa fenêtre perd le focus (voir ProcedureCoop)
bool TricheToniques = false;  // unlimited vigors test toggle (accessible in F9 overlay)
bool MenuMulti = false;              // la liste du menu pause montre les réglages multijoueur
bool EnRemplissage = false;          // libellés demandés pour la liste (les fenêtres de confirmation lisent aussi)
bool ListeMulti = false;             // la dernière liste remplie est la page multijoueur
bool CollisionsPartenaire = false;   // réglage : le joueur local bute contre la marionnette
bool RejoindreParMenu = false;
int RouvrirPause = 0;                // 2 : fermer le menu à ce tick, 1 : le rouvrir au suivant ; 3 : fermer seulement

void BasculerPausePartagee(bool NouveauEtat, const char* Qui, bool Diffuser)
{
    SharedPauseActif = NouveauEtat;
    if (NouveauEtat && Qui && Qui[0])
        strncpy_s(PauserNom, Qui, sizeof(PauserNom) - 1);
    else if (!NouveauEtat)
        PauserNom[0] = '\0';
    if (!NouveauEtat)
        if (const uintptr_t WI = WorldInfo())
            EcrireObjet(WI, "Pauser", 0);
    Noter("coop: shared pause %s by %s\n", NouveauEtat ? "ON" : "OFF", Qui && Qui[0] ? Qui : "local");
    if (Diffuser && SessionPartenaire)
        Histoire::EnvoyerPausePartagee(NouveauEtat, MonNomJoueur[0] ? MonNomJoueur : (Moi == 0 ? "Host" : "Client"));
}

std::wstring TexteEntree(int I)
{
    switch (I)
    {
    case EntreePauseCoop: return std::wstring(L"PAUSE GAME (ALL): ") + (SharedPauseActif ? L"ON" : L"OFF");
    case EntreeCollisions: return std::wstring(L"PARTNER COLLISIONS: ") + (CollisionsPartenaire ? L"ON" : L"OFF");
    case EntreePauseFocus: return std::wstring(L"PAUSE ON ALT-TAB: ") + (PauseFocus ? L"ON" : L"OFF");
    case EntreeTirAllie: return std::wstring(L"FRIENDLY FIRE: ") + (TirAllieActif ? L"ON" : L"OFF");
    case EntreeRejoindre:
        if (!Actif)
            return L"COOP STOPPED (SEE COOP.LOG)";
        if (Heure() - HeureVersionAutre < 10.0)
            return L"PARTNER: MOD VERSION MISMATCH";
        if (!NombreRecus)
            return L"PARTNER: NOT CONNECTED";
        if (!PartenaireIci)
            return L"PARTNER: DIFFERENT LEVEL / LOADING";
        return L"WARP TO PARTNER";
    default: return L"BACK";
    }
}

uintptr_t __cdecl Libelle(uintptr_t Sortie, uintptr_t Section, const wchar_t* Cle, int Indice)
{
    if (!EnRemplissage || Section != A<uintptr_t>(AdrSectionPause) || reinterpret_cast<uintptr_t>(Cle) != AdrCleMenu ||
        (!MenuMulti && Indice < PlaceMulti))
        return VraiLibelle(Sortie, Section, Cle, Indice);
    if (!MenuMulti && Indice > PlaceMulti)
        return VraiLibelle(Sortie, Section, Cle, Indice - 1);
    const std::wstring T = MenuMulti ? TexteEntree(Indice) : L"MULTIPLAYER";
    const unsigned N = static_cast<unsigned>(T.size() + 1);
    auto* Data = static_cast<wchar_t*>(ReallocMoteur(nullptr, N * sizeof(wchar_t), 8));
    memcpy(Data, T.c_str(), N * sizeof(wchar_t));
    auto* F = reinterpret_cast<uintptr_t*>(Sortie);
    F[0] = reinterpret_cast<uintptr_t>(Data);
    F[1] = F[2] = N;
    return Sortie;
}

void __fastcall RemplirPause(uintptr_t Ecran, void* Edx, uintptr_t Liste)
{
    Noter("coop: pause menu populated (%s), caller %p\n", MenuMulti ? "multiplayer" : "normal", _ReturnAddress());
    EnRemplissage = true;
    ListeMulti = MenuMulti;
    if (MenuMulti)
        reinterpret_cast<FnRemplirListe>(AdrRemplirListe)(A<uintptr_t>(AdrSectionPause), reinterpret_cast<const wchar_t*>(AdrCleMenu),
                                                          NombreEntreesMulti, Liste);
    else
    {
        VraiRemplirPause(Ecran, Edx, Liste);
        // entrées de 0x20 octets, bit 0 de +0x10 : grisée ; le jeu l'a posé aux indices d'origine (3 et 4 décalés d'un cran)
        const uintptr_t Data = A<uintptr_t>(Liste);
        if (Data && A<int>(Liste + 4) >= 6)
        {
            auto Bit = [&](int I) -> uint32_t& { return *reinterpret_cast<uint32_t*>(Data + I * 0x20 + 0x10); };
            for (int I = 5; I > PlaceMulti; --I)
                Bit(I) = (Bit(I) & ~1u) | (I - 1 > PlaceMulti ? Bit(I - 1) & 1u : 0u);
            Bit(PlaceMulti) &= ~1u;
        }
    }
    EnRemplissage = false;
}

// Le jeu regrise ses entrées sur la liste affichée, parfois avant qu'elle soit remplie à nouveau (après RETOUR, la
// page multijoueur et ses 4 entrées sont encore là) : on suit la liste réellement remplie, et l'indice est vérifié
// contre les tableaux du widget (FUN_00b27e10(écran, &nom) ; +0xd8 indice -> rendu, +0xb4 rendus), sinon le jeu lit
// hors du tableau et plante.
using FnWidget = uintptr_t(__fastcall*)(uintptr_t Ecran, void*, uintptr_t Nom);  // __thiscall, RET 4
constexpr uintptr_t AdrWidget = 0x00b27e10, AdrNomListePause = 0x01403aa4;

void __fastcall GriserPause(uintptr_t Ecran, void* Edx, int Indice, int Actif)
{
    if (ListeMulti)
        return;  // nos entrées restent actives
    const int Vrai = Indice >= PlaceMulti ? Indice + 1 : Indice;
    const uintptr_t W = reinterpret_cast<FnWidget>(AdrWidget)(Ecran, nullptr, AdrNomListePause);
    if (!W)
        return;
    const int NombreIndices = A<int>(W + 0xd8 + 4), NombreRendus = A<int>(W + 0xb4 + 4);
    if (Vrai < 0 || Vrai >= NombreIndices)
        return;
    const int Rendu = A<int>(A<uintptr_t>(W + 0xd8) + Vrai * 4);
    if (Rendu < 0 || Rendu >= NombreRendus)
        return;
    VraiGriserPause(Ecran, Edx, Vrai, Actif);
}

void __fastcall ChoixPause(uintptr_t Ecran, void* Edx, uint8_t Indice)
{
    Noter("coop: pause menu choice %u (%s), caller %p\n", Indice, MenuMulti ? "multiplayer" : "normal", _ReturnAddress());
    if (!MenuMulti)
    {
        if (Indice != PlaceMulti)
            return VraiChoixPause(Ecran, Edx, static_cast<uint8_t>(Indice > PlaceMulti ? Indice - 1 : Indice));
        MenuMulti = true;
    }
    else
        switch (Indice)
        {
        case EntreePauseCoop:
            InitialiserNomLocal();
            BasculerPausePartagee(!SharedPauseActif, MonNomJoueur, true);
            break;
        case EntreeCollisions:
            CollisionsPartenaire = !CollisionsPartenaire;
            Noter("coop: partner collisions: %s\n", CollisionsPartenaire ? "on" : "off");
            break;
        case EntreePauseFocus:
            PauseFocus = !PauseFocus;
            Noter("coop: pause on alt-tab: %s\n", PauseFocus ? "on" : "off");
            break;
        case EntreeTirAllie:
            TirAllieActif = !TirAllieActif;
            Noter("coop: friendly fire: %s\n", TirAllieActif ? "on" : "off");
            break;
        case EntreeRejoindre:
            RejoindreParMenu = true;
            MenuMulti = false;
            RouvrirPause = 3;
            return;
        case EntreeRetour:
            MenuMulti = false;
            break;
        default:
            break;
        }
    RouvrirPause = 2;
}

void PoserMenu()
{
    static bool MenuPose = false;
    if (MenuPose)
        return;
    MenuPose = true;
    static const unsigned char PrologueLibelle[] = {0x6A, 0xFF, 0x68, 0x91, 0xF1, 0x04, 0x01};
    static const unsigned char PrologueRemplir[] = {0xA1, 0x54, 0x3B, 0x40, 0x01};
    static const unsigned char PrologueChoix[] = {0x8A, 0x44, 0x24, 0x04, 0x56};
    static const unsigned char PrologueGriser[] = {0x68, 0xA4, 0x3A, 0x40, 0x01};
    auto* Nombre = reinterpret_cast<unsigned char*>(AdrNombrePause);
    auto Pareil = [](uintptr_t Ad, const unsigned char* P, size_t N) { return memcmp(reinterpret_cast<void*>(Ad), P, N) == 0; };
    if (Nombre[0] != 0x6A || Nombre[1] != 5 || !Pareil(AdrLibelle, PrologueLibelle, 7) || !Pareil(AdrRemplirPause, PrologueRemplir, 5) ||
        !Pareil(AdrChoixPause, PrologueChoix, 5) || !Pareil(AdrGriserPause, PrologueGriser, 5))
    {
        Noter("coop: unexpected pause menu layout (different game build?), multiplayer entry skipped\n");
        return;
    }
    VraiLibelle = reinterpret_cast<FnLibelle>(Detourner(AdrLibelle, PrologueLibelle, 7, reinterpret_cast<void*>(&Libelle)));
    VraiRemplirPause = reinterpret_cast<FnRemplirPause>(Detourner(AdrRemplirPause, PrologueRemplir, 5, reinterpret_cast<void*>(&RemplirPause)));
    VraiChoixPause = reinterpret_cast<FnChoixPause>(Detourner(AdrChoixPause, PrologueChoix, 5, reinterpret_cast<void*>(&ChoixPause)));
    VraiGriserPause = reinterpret_cast<FnGriserPause>(Detourner(AdrGriserPause, PrologueGriser, 5, reinterpret_cast<void*>(&GriserPause)));
    DWORD Protection;
    VirtualProtect(Nombre, 2, PAGE_EXECUTE_READWRITE, &Protection);
    Nombre[1] = 6;
    VirtualProtect(Nombre, 2, Protection, &Protection);
    FlushInstructionCache(GetCurrentProcess(), Nombre, 2);
    Noter("coop: MULTIPLAYER entry added to pause menu\n");
}

// au tick : redessin du menu (fermé puis rouvert), retour à la liste normale quand le menu est fermé
// Collisions avec le partenaire : la marionnette (acteur et cylindre CollisionComponent, 55 × 135) bloque le joueur
// local. SetCollision n'y change rien (le jeu le refuse pour cet acteur) : on écrit les drapeaux eux-mêmes,
// bBlockActors de l'acteur et BlockActors du cylindre, lus à chaque test de déplacement. Cachée : jamais bloquante.
uintptr_t MarionnetteCollisions = 0;
int CollisionsPosees = -1;

// Pause à la perte du focus : le jeu ouvre son menu pause dès que sa fenêtre est désactivée. À deux, ça fige ton
// monde pendant que ton partenaire continue ; par défaut (NON), on cache au jeu les messages de désactivation.
// La sonde a un mode proche (focus garder), mais il referme aussi tout menu pause ouvert : inutilisable pour jouer.
WNDPROC ProcedureAvantCoop = nullptr;
HWND FenetreCoop = nullptr;
namespace Overlay
{
bool GererMessageFenetre(HWND H, UINT Msg, WPARAM W, LPARAM L, LRESULT& OutRes);
}

LRESULT CALLBACK ProcedureCoop(HWND H, UINT Msg, WPARAM W, LPARAM L)
{
    LRESULT Res = 0;
    if (Overlay::GererMessageFenetre(H, Msg, W, L, Res))
        return Res;
    if (Actif && !PauseFocus && ((Msg == WM_ACTIVATEAPP && !W) || (Msg == WM_ACTIVATE && LOWORD(W) == WA_INACTIVE) || Msg == WM_KILLFOCUS))
        return 0;
    return CallWindowProcW(ProcedureAvantCoop, H, Msg, W, L);
}

BOOL CALLBACK ChercherFenetre(HWND H, LPARAM L)
{
    DWORD Processus = 0;
    GetWindowThreadProcessId(H, &Processus);
    wchar_t ClasseFenetre[64] = {};
    GetClassNameW(H, ClasseFenetre, 64);
    if (Processus == GetCurrentProcessId() && wcscmp(ClasseFenetre, L"LaunchUnrealUWindowsClient") == 0)
    {
        *reinterpret_cast<HWND*>(L) = H;
        return FALSE;
    }
    return TRUE;
}

void PoserFiltreFocus(double Maintenant)
{
    static double Dernier = 0;
    if (Maintenant - Dernier < 1.0)
        return;
    if (FenetreCoop)
    {
        // Le jeu (ou un autre) peut reposer sa propre procédure : on se remet devant, sauf si on est déjà dans la
        // chaîne (procédure de la sonde posée après nous, qui nous appelle)
        Dernier = Maintenant;
        const auto Actuelle = reinterpret_cast<WNDPROC>(GetWindowLongPtrW(FenetreCoop, GWLP_WNDPROC));
        if (Actuelle != &ProcedureCoop && !(Actuelle == &ProcedureFiltree && ProcedureJeu == &ProcedureCoop))
        {
            Noter("coop: WndProc subclassed (%p, handler %p -> %p), focus filter installed\n",
                  reinterpret_cast<void*>(Actuelle), reinterpret_cast<void*>(&ProcedureFiltree), reinterpret_cast<void*>(ProcedureJeu));
            ProcedureAvantCoop = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(FenetreCoop, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&ProcedureCoop)));
        }
        return;
    }
    Dernier = Maintenant;
    HWND H = nullptr;
    EnumWindows(&ChercherFenetre, reinterpret_cast<LPARAM>(&H));
    if (!H)
        return;
    FenetreCoop = H;
    ProcedureAvantCoop = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(H, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&ProcedureCoop)));
    Noter("coop: window focus filter installed (pause on alt-tab: %s)\n", PauseFocus ? "on" : "off");
}

// --- triche de test : sels illimités, tous les toniques chargés -------------------------------------------------
// Les sels (« VigorEnergy ») ne sont pas une propriété de script : un entier natif du contrôleur, à +0x510 (relevé :
// 60 avant un lancer de Possession, 10 après, comme XWeapon.GetRawAmmoCount). Vérifié contre GetRawAmmoCount avant la
// première écriture ; le maximum est XPawn.VigorEnergySizeAttrib.CurrentValue.
// Toniques : chaque gabarit chargé PreCoalescedItemAssets.Plasmid_* que le joueur n'a pas est créé (Spawn avec le
// gabarit), ajouté à l'inventaire (AddInventory) et donné (StartGivenTo). Le jeu ne charge les toniques qu'avec certains
// niveaux (DynamicLoadObject rend None) : à Columbia au début, Possession et Devil's Kiss. Les deux emplacements de
// toniques sont des indices dans la chaîne d'inventaire ; un emplacement de secours vide reçoit le premier donné.
constexpr uintptr_t OfsSelsControleur = 0x510;
int SelsVerifies = 0;  // 0 : pas vérifié ; 1 : bon ; -1 : ne correspond pas (pas d'écriture)

int AppelEntier(uintptr_t O, const char* NomFonction)
{
    const uintptr_t F = O ? Champ(Classe(O), NomFonction) : 0;
    const uintptr_t R = F ? Champ(F, "ReturnValue") : 0;
    if (!R)
        return -1;
    std::vector<unsigned char> P(A<unsigned short>(F + OfsParmsSize) + 16, 0);
    if (!ProcessEventProtege(O, F, P.data()))
        return -1;
    int V = 0;
    memcpy(&V, P.data() + A<int>(R + OfsOffset), sizeof(V));
    return V;
}

int LireMaxSels(uintptr_t Pion)
{
    int Max = 100;
    const uintptr_t P = Champ(Classe(Pion), "VigorEnergySizeAttrib");
    const uintptr_t S = P ? A<uintptr_t>(P + OfsInner) : 0;
    const uintptr_t V = S ? Champ(S, "CurrentValue") : 0;
    if (V)
    {
        const int Lu = static_cast<int>(A<float>(Pion + A<int>(P + OfsOffset) + A<int>(V + OfsOffset)) + 0.5f);
        if (Lu > 0 && Lu < 10000)
            Max = Lu;
    }
    return Max;
}

void VerifierSelsControleur(uintptr_t PC, uintptr_t Ton)
{
    if (SelsVerifies != 0 || !PC || !Ton)
        return;
    const int Sels = A<int>(PC + OfsSelsControleur);
    const int Jeu = AppelEntier(Ton, "GetRawAmmoCount");
    SelsVerifies = Jeu == Sels ? 1 : -1;
    Noter("coop: vigor salts %s (controller %d, game %d)\n", SelsVerifies > 0 ? "found" : "not found", Sels, Jeu);
}

void CollecterToniquesPossedes(uintptr_t Pion, std::vector<uintptr_t>& Possedes)
{
    Possedes.clear();
    for (int K = 0, N = NombreObjets(); K < N; ++K)
    {
        const uintptr_t O = ObjetNumero(K);
        if (O && !ClasseSaine(O))
            continue;
        if (O && !(A<unsigned>(O + OfsDrapeaux) & RF_ArchetypeObject) && EstA(O, "XWeapon") && LireObjet(O, "Owner") == Pion)
            if (const uintptr_t Arch = LireObjet(O, "ObjectArchetype"))
                Possedes.push_back(Arch);
    }
}

uintptr_t DonnerTonique(uintptr_t PC, uintptr_t Pion, uintptr_t Inv, uintptr_t Arch, const char* PrefixLog)
{
    const uintptr_t DL = Decalage(Pion, "XPrivateLocalLocation"), DSec = Decalage(Pion, "XFloatingSectionIndex");
    if (!DL || !DSec || !Inv || !Arch)
        return 0;
    const float* L = reinterpret_cast<const float*>(Pion + DL);
    char Position[96], Section[16];
    sprintf_s(Position, "%.1f,%.1f,%.1f", L[0], L[1], L[2]);
    sprintf_s(Section, "%d", A<int32_t>(Pion + DSec));
    const std::string C = Chemin(Arch);
    const std::string R = Appeler(PC, "Spawn", {Chemin(Classe(Arch)), Chemin(Pion), "None", Position, "0,0,0", C, "1", Section});
    const size_t P = R.find("\"ReturnValue\":\"");
    const uintptr_t Arme = P == std::string::npos ? 0 : Resoudre(R.substr(P + 15, R.find('"', P + 15) - P - 15));
    if (!Arme)
        return 0;
    Appeler(Inv, "AddInventory", {Chemin(Arme), "1"});
    Appeler(Arme, "StartGivenTo", {Chemin(Pion), "1"});
    Noter(PrefixLog, C.c_str());
    return Arme;
}

void MettreEmplacementsToniques(uintptr_t PC, uintptr_t Inv)
{
    const uintptr_t DE = Decalage(Inv, "EquippedPlasmidIndex"), DS = Decalage(Inv, "BackupPlasmidIndex");
    if (DE && A<int>(Inv + DE) < 0)
        Appeler(PC, "EquipVigorInSlot", {"0"});
    if (DE && DS && A<int>(Inv + DS) < 0 && A<int>(Inv + DE) >= 0)
    {
        char T[16];
        sprintf_s(T, "%d", A<int>(Inv + DE) + 1);
        Appeler(Inv, "ClientSetBackupPlasmidIndex", {T});
    }
}

// --- automatic unlocked Vigor sync between Host & Client --------------------------------------------------------------
constexpr int MaxVigueursSync = 16;
#pragma pack(push, 1)
struct PaquetVigueurs
{
    uint32_t Magique;
    uint32_t Version;
    uint32_t Copie;
    uint32_t Monde;
    uint32_t Session;
    uint16_t Nombre;
    uint32_t Archetypes[MaxVigueursSync];
};
#pragma pack(pop)
static_assert(sizeof(PaquetVigueurs) <= TailleMaxPaquet, "vigor sync packet too big");

std::vector<uint32_t> VigueursDistantes;
bool SaltsSyncInitialises = false;

void TraiterVigueurs(const void* Donnees, int N)
{
    const auto& P = *static_cast<const PaquetVigueurs*>(Donnees);
    if (N < static_cast<int>(offsetof(PaquetVigueurs, Archetypes)) || P.Version != VersionPaquet ||
        static_cast<int>(P.Copie) == Moi || P.Nombre > MaxVigueursSync ||
        N != static_cast<int>(offsetof(PaquetVigueurs, Archetypes) + P.Nombre * sizeof(uint32_t)) ||
        P.Monde != Empreinte(NomDuMonde()) || !P.Session)
        return;
    VigueursDistantes.assign(P.Archetypes, P.Archetypes + P.Nombre);
}

void SynchroniserVigueurs(uintptr_t PC, uintptr_t Pion, double Maintenant)
{
    static uintptr_t MondeVu = 0, PionVu = 0;
    static double DebutJeu = -1, DernierEnvoiV = -10, DerniereVerif = -10;
    static std::vector<uint32_t> DerniersEnvoyes;

    const uintptr_t W = Monde();
    if (!PC || !Pion || !W || NomDuMonde() == "XEntry_P")
    {
        MondeVu = W;
        PionVu = 0;
        DebutJeu = -1;
        DerniersEnvoyes.clear();
        return;
    }
    if (W != MondeVu || Pion != PionVu)
    {
        MondeVu = W;
        PionVu = Pion;
        DebutJeu = Maintenant;
        SaltsSyncInitialises = false;
        DerniersEnvoyes.clear();
        return;
    }
    if (Maintenant - DebutJeu < 3.5)
        return;

    const bool VerifDue = (Maintenant - DerniereVerif >= 1.0);
    if (!VerifDue)
        return;
    DerniereVerif = Maintenant;

    std::vector<uintptr_t> Possedes;
    CollecterToniquesPossedes(Pion, Possedes);

    std::vector<uint32_t> Locaux;
    for (uintptr_t Arch : Possedes)
    {
        const std::string C = Chemin(Arch);
        if (C.rfind("PreCoalescedItemAssets.Plasmid_", 0) == 0 && Locaux.size() < MaxVigueursSync)
        {
            const uint32_t H = Empreinte(C);
            if (std::find(Locaux.begin(), Locaux.end(), H) == Locaux.end())
                Locaux.push_back(H);
        }
    }

    // 1) Broadcast unlocked Vigors when changed or periodically (1s) while connected
    const bool Frais = Actif && NombreRecus > 0 && Maintenant - Apres.Heure < Silence && Apres.P.Monde == Empreinte(NomDuMonde());
    if (Actif && (!Locaux.empty() || Frais) && (Locaux != DerniersEnvoyes || Maintenant - DernierEnvoiV >= 1.5))
    {
        DernierEnvoiV = Maintenant;
        DerniersEnvoyes = Locaux;
        PaquetVigueurs PV{MagiqueVigueursTete, VersionPaquet, static_cast<uint32_t>(Moi), Empreinte(NomDuMonde()),
                          MaSession, 0, {}};
        for (uint32_t H : Locaux)
            PV.Archetypes[PV.Nombre++] = H;
        EnvoyerOctets(&PV, static_cast<int>(offsetof(PaquetVigueurs, Archetypes) + PV.Nombre * sizeof(uint32_t)));
    }

    // 2) Grant any partner Vigor missing locally (fixes Vigor sample pickup locking out partner)
    if (!Frais || VigueursDistantes.empty())
        return;
    const uintptr_t Inv = LireObjet(Pion, "InvManager");
    if (!Inv)
        return;

    std::vector<uint32_t> Manquants;
    for (uint32_t H : VigueursDistantes)
        if (std::find(Locaux.begin(), Locaux.end(), H) == Locaux.end())
            Manquants.push_back(H);
    if (Manquants.empty())
        return;

    int Donnes = 0;
    uintptr_t PremierDonne = 0;
    for (int K = 0, N = NombreObjets(); K < N; ++K)
    {
        const uintptr_t O = ObjetNumero(K);
        if (O && !ClasseSaine(O))
            continue;
        if (!O || !(A<unsigned>(O + OfsDrapeaux) & RF_ArchetypeObject) || !EstA(O, "XWeapon"))
            continue;
        const std::string C = Chemin(O);
        if (C.rfind("PreCoalescedItemAssets.Plasmid_", 0) != 0)
            continue;
        const uint32_t H = Empreinte(C);
        if (std::find(Manquants.begin(), Manquants.end(), H) == Manquants.end() ||
            std::find(Possedes.begin(), Possedes.end(), O) != Possedes.end())
            continue;
        if (const uintptr_t Arme = DonnerTonique(PC, Pion, Inv, O, "coop: vigor sync: granted %s\n"))
        {
            Possedes.push_back(O);
            if (!PremierDonne)
                PremierDonne = Arme;
            ++Donnes;
        }
    }
    if (Donnes)
    {
        MettreEmplacementsToniques(PC, Inv);
        const uintptr_t Ton = LireObjet(Pion, "CurrentLHWeapon") ? LireObjet(Pion, "CurrentLHWeapon") : PremierDonne;
        VerifierSelsControleur(PC, Ton);
        if (!SaltsSyncInitialises && SelsVerifies > 0 && A<int>(PC + OfsSelsControleur) <= 0)
        {
            const int Max = LireMaxSels(Pion);
            A<int>(PC + OfsSelsControleur) = Max;
            SaltsSyncInitialises = true;
            Noter("coop: vigor sync: initialized starter salts to %d\n", Max);
        }
        else if (A<int>(PC + OfsSelsControleur) > 0)
            SaltsSyncInitialises = true;
    }
}

void Triche(uintptr_t PC, uintptr_t Pion, double Maintenant)
{
    if (!TricheToniques || !PC || !Pion)
        return;
    // sels
    if (SelsVerifies >= 0)
    {
        const uintptr_t Ton = LireObjet(Pion, "CurrentLHWeapon");
        int& Sels = A<int>(PC + OfsSelsControleur);
        VerifierSelsControleur(PC, Ton);
        if (SelsVerifies > 0)
        {
            const int Max = LireMaxSels(Pion);
            if (Max > 0 && Max < 10000 && Sels < Max)
                Sels = Max;
        }
    }
    // Toniques, toutes les 2 s, et seulement en jeu depuis 5 s avec un tonique en main : donnés pendant le chargement
    // d'une sauvegarde (avant que la partie recrée les siens), ils faisaient des doublons et le jeu plantait
    // (lecture invalide en 006BC1A1).
    static double Dernier = 0, EnMainDepuis = -1;
    static uintptr_t PionVu = 0;
    if (NomDuMonde() == "XEntry_P" || !LireObjet(Pion, "CurrentLHWeapon") || Pion != PionVu)
    {
        PionVu = Pion;
        EnMainDepuis = -1;
        return;
    }
    if (EnMainDepuis < 0)
        EnMainDepuis = Maintenant;
    if (Maintenant - EnMainDepuis < 5.0 || Maintenant - Dernier < 2.0)
        return;
    Dernier = Maintenant;
    const uintptr_t Inv = LireObjet(Pion, "InvManager");
    if (!Inv)
        return;
    std::vector<uintptr_t> Possedes;
    CollecterToniquesPossedes(Pion, Possedes);
    int Donnes = 0;
    for (int K = 0, N = NombreObjets(); K < N; ++K)
    {
        const uintptr_t O = ObjetNumero(K);
        if (O && !ClasseSaine(O))
            continue;
        if (!O || !(A<unsigned>(O + OfsDrapeaux) & RF_ArchetypeObject) || !EstA(O, "XWeapon"))
            continue;
        const std::string C = Chemin(O);
        if (C.rfind("PreCoalescedItemAssets.Plasmid_", 0) != 0 || std::find(Possedes.begin(), Possedes.end(), O) != Possedes.end())
            continue;
        if (DonnerTonique(PC, Pion, Inv, O, "coop: unlimited vigors: granted %s\n"))
        {
            Possedes.push_back(O);
            ++Donnes;
        }
    }
    if (Donnes)
        MettreEmplacementsToniques(PC, Inv);
}

// --- tir allié ------------------------------------------------------------------------------------------------------
// Chez le tireur : à chaque tir, la ligne de visée (XGetPlayerFloatingViewPoint) est comparée au corps de la marionnette
// (cylindre de 32 unités de rayon, des pieds à 175 au-dessus). Touché : les dégâts de l'arme (moyenne du premier
// DamageStimuli de son XDamageType, par ex. 85 à 115 pour le pistolet ; la moitié des plombs pour les armes à
// plusieurs traces) s'ajoutent au cumul DegatsAmi du paquet de pose. Les explosions de projectiles à moins de 300
// unités comptent 150. Pas de test des murs : la ligne de visée traverse le décor (limite connue).
// Chez la victime, si TIR ALLIÉ est sur OUI : ce qui manque du cumul est retiré du bouclier puis de la vie (XShield,
// XHealth), sans descendre sous 1 (on ne meurt pas de la main de son partenaire).
bool TirAllieActif = false;
float DegatsAmiAppliques = -1;
unsigned TouchesAmi = 0;

const float* PositionMarionnette()
{
    return Marionnette && OfsLoc ? reinterpret_cast<const float*>(Marionnette + OfsLoc) : nullptr;
}

float DegatsArme(uintptr_t Arme)
{
    const uintptr_t PF = Champ(Classe(Arme), "FireMode");
    const uintptr_t SF = PF ? A<uintptr_t>(PF + OfsInner) : 0;
    const uintptr_t PT = SF ? Champ(SF, "DamageType") : 0, PN = SF ? Champ(SF, "NumTracesPerShot") : 0;
    if (!PT)
        return 100.0f;
    const uintptr_t Base = Arme + A<int>(PF + OfsOffset);
    const uintptr_t DT = A<uintptr_t>(Base + A<int>(PT + OfsOffset));
    const int Traces = PN ? A<int>(Base + A<int>(PN + OfsOffset)) : 1;
    float D = 100.0f;
    const uintptr_t PS = DT ? Champ(Classe(DT), "DamageStimuli") : 0;
    const uintptr_t Inner = PS ? A<uintptr_t>(PS + OfsInner) : 0;  // ArrayProperty.Inner : StructProperty
    const uintptr_t SS = Inner ? A<uintptr_t>(Inner + OfsInner) : 0;
    const uintptr_t PMin = SS ? Champ(SS, "MinDamage") : 0, PMax = SS ? Champ(SS, "MaxDamage") : 0;
    if (PMin && PMax)
    {
        const TableauObjets& T = A<TableauObjets>(DT + A<int>(PS + OfsOffset));
        if (T.Num > 0 && T.Data)
        {
            const uintptr_t E = reinterpret_cast<uintptr_t>(T.Data);
            D = (A<float>(E + A<int>(PMin + OfsOffset)) + A<float>(E + A<int>(PMax + OfsOffset))) / 2.0f;
        }
    }
    return Traces > 1 ? D * Traces * 0.5f : D;
}

// Dégâts d'une arme du joueur sur le partenaire : moyenne de ses DamageStimuli (faite pour les ennemis) ramenée à ce que le
// jeu retire vraiment à un joueur, mesuré sur les tirs des ennemis (essai_pilote : points perdus par le joueur 0,33 à 0,38
// fois cette même estimation). Avant le 2026-11-11 : estimation entière, un tir de fusil à pompe comptait 4 500 points
// et laissait le partenaire à 1 point de vie (relevé par l'essai du tir allié).
constexpr float EchelleTirAllie = 0.35f;

void TirAllie(uintptr_t Pion, uintptr_t Arme)
{
    const float* M = PositionMarionnette();
    const uintptr_t PC = LireObjet(Pion, "Controller");
    const uintptr_t Fn = PC ? Champ(Classe(PC), "XGetPlayerFloatingViewPoint") : 0;
    if (!M || !Fn || Heure() - Apres.Heure > 1.0)
        return;
    unsigned char Parms[0x40] = {};
    ProcessEvent(PC, Fn, Parms);
    const float* P = reinterpret_cast<const float*>(Parms);
    const int Section = A<int>(reinterpret_cast<uintptr_t>(Parms) + 12);
    const int* R = reinterpret_cast<const int*>(Parms + 16);
    if (Section != A<int32_t>(Marionnette + OfsSection))
        return;
    const double Tangage = R[0] * 3.14159265358979323846 / 32768.0, Lacet = R[1] * 3.14159265358979323846 / 32768.0;
    const double D[3] = {std::cos(Tangage) * std::cos(Lacet), std::cos(Tangage) * std::sin(Lacet), std::sin(Tangage)};
    const double Dh2 = D[0] * D[0] + D[1] * D[1];
    if (Dh2 < 1e-6)
        return;
    const double T = ((M[0] - P[0]) * D[0] + (M[1] - P[1]) * D[1]) / Dh2;  // point de la ligne le plus près de l'axe
    if (T <= 0 || T > 8000)
        return;
    const double X = P[0] + T * D[0] - M[0], Y = P[1] + T * D[1] - M[1], Z = P[2] + T * D[2];
    if (std::hypot(X, Y) > 32 || Z < M[2] - 10 || Z > M[2] + 185)
        return;
    const float Degats = DegatsArme(Arme) * EchelleTirAllie;
    DegatsAmiLocaux += Degats;
    if (TouchesAmi++ < 10)
        Noter("coop: friendly fire: hit partner at %.0f units (%.0f dmg, %s)\n", T, Degats, Chemin(Arme).c_str());
}

void ExplosionPresDuPartenaire(const float* Position, int Section)
{
    const float* M = PositionMarionnette();
    if (!M || Section != A<int32_t>(Marionnette + OfsSection))
        return;
    if (std::hypot(Position[0] - M[0], Position[1] - M[1]) < 300 && std::fabs(Position[2] - (M[2] + 90)) < 300)
    {
        DegatsAmiLocaux += 150.0f;
        if (TouchesAmi++ < 10)
            Noter("coop: friendly fire: explosion near partner (150 dmg)\n");
    }
}

// chez la victime
void SubirTirAllie(uintptr_t Pion)
{
    if (!NombreRecus)
        return;
    const float Cumul = Apres.P.DegatsAmi;
    if (DegatsAmiAppliques < 0 || Cumul < DegatsAmiAppliques)  // premier paquet, ou partenaire relancé
    {
        DegatsAmiAppliques = Cumul;
        return;
    }
    float Reste = Cumul - DegatsAmiAppliques;
    DegatsAmiAppliques = Cumul;  // même avec l'option sur NON : rien ne s'accumule en attendant
    if (Reste <= 0 || !TirAllieActif || !Pion)
        return;
    const float Total = Reste;
    NoterCoupRecu(Pion);
    const uintptr_t DS = Decalage(Pion, "XShield"), DV = Decalage(Pion, "XHealth");
    if (DS)
    {
        float& Bouclier = A<float>(Pion + DS);
        const float Pris = (std::min)(Bouclier, Reste);
        Bouclier -= Pris;
        Reste -= Pris;
    }
    if (DV && Reste > 0)
    {
        float& Vie = A<float>(Pion + DV);
        Vie = (std::max)(1.0f, Vie - Reste);
    }
    Noter("coop: friendly fire: hit by partner (%.0f dmg)\n", Total);
}

// --- IA qui vise le partenaire (étape 1 : mesuré, pas encore appliqué) ----------------------------------------------
// La marionnette ciblable (voir Creer) l'est tant qu'elle est montrée et que le partenaire n'est pas mort : cachée
// (silence, autre monde, collée à la caméra) ou partenaire sur l'écran de mort, bTargetableForAI à faux, et l'IA la
// lâche en moins d'une seconde (reprise en 0,3 s). SetHidden suffit aux tourelles, qui ignorent bTargetableForAI.
void MettreCiblable()
{
    if (!Marionnette || !MarionnetteCiblable)
        return;
    const int Voulu = !Cachee && !(Apres.P.Etats & JoueurMort) && Heure() - Apres.Heure < Silence ? 1 : 0;
    if (Voulu == CiblablePose)
        return;
    MettreBooleen(Marionnette, "bTargetableForAI", Voulu != 0);
    CiblablePose = Voulu;
    Noter("coop: puppet %s\n", Voulu ? "AI targetable" : "not AI targetable");
}

// Tirs des ennemis d'ici : un tir = LastFiredTime de l'arme qui change (à chaque balle ; la matraque aussi), compté
// pour chaque ennemi (rejoué en effets chez le client, étape 2). Sur la marionnette : balles = baisse de AmmoCount (au
// moins 1) ; point d'arrivée réel = LastTraceShotEndLocation (l'IA rate souvent ; ModifiedAimLocation n'est que le
// point visé). Les balles traversent la marionnette sans s'arrêter : touche = segment pion -> point d'arrivée qui passe
// dans son cylindre. Coup de mêlée : tir sans nouveau point d'arrivée, à moins de 170 unités. Seulement les ennemis
// dont la cible (InstancedPerception.PrimaryTarget) est la marionnette. Dégâts estimés comme le tir allié
// (DegatsArme), cumulés par ennemi et envoyés au client dans BICX : il les subit pour les ennemis sans cerveau chez lui.
struct TirEnnemi
{
    uintptr_t Arme;
    float Dernier;
    int Munitions;
    float Fin[3];
    uint16_t Tirs;   // tirs de ce pion (toutes ses armes)
    float Degats;    // dégâts de ce pion à la marionnette
    int16_t Vise[3]; // dernier tir : voir EntreePosition
    uint8_t Genre;
    float DegatsMelee; // part des coups de mêlée dans Degats
};
std::unordered_map<uintptr_t, TirEnnemi> TirsEnnemis;  // par pion (vidé avec le monde : voir SuivrePointsPerdus)
void OublierTirEnnemi(uintptr_t P) { TirsEnnemis.erase(P); }

void TirsDe(uintptr_t P, EntreePosition& E)
{
    const auto I = TirsEnnemis.find(P);
    if (I == TirsEnnemis.end())
        return;
    E.Tirs = I->second.Tirs;
    E.DegatsPartenaire = I->second.Degats;
    memcpy(E.Vise, I->second.Vise, sizeof(E.Vise));
    E.Genre = I->second.Genre;
    E.DegatsMelee = static_cast<uint16_t>(static_cast<uint32_t>(std::lround(I->second.DegatsMelee)) & 0xffff);
}

// départ des traces de l'arme W du pion P (XPawn.GetWeaponStartTraceLocation : à hauteur des yeux, 105 au-dessus du
// centre debout, 45 accroupi, vu) ; à défaut, centre + 40
void DepartTir(uintptr_t P, uintptr_t W, float* D)
{
    static const uintptr_t F = Champ(Classe(P), "GetWeaponStartTraceLocation");
    static const uintptr_t PA = F ? Champ(F, "CurrentWeapon") : 0, PR = F ? Champ(F, "ReturnValue") : 0;
    const float* L = reinterpret_cast<const float*>(P + IA.Loc);
    if (PA && PR && W)
    {
        std::vector<unsigned char> Parms(A<unsigned short>(F + OfsParmsSize) + 16, 0);
        memcpy(Parms.data() + A<int>(PA + OfsOffset), &W, sizeof(W));
        if (ProcessEventProtege(P, F, Parms.data()))
        {
            const float* R = reinterpret_cast<const float*>(Parms.data() + A<int>(PR + OfsOffset));
            if (std::isfinite(R[2]) && std::fabs(R[0] - L[0]) < 300 && std::fabs(R[1] - L[1]) < 300 && std::fabs(R[2] - L[2]) < 300)
            {
                memcpy(D, R, 3 * sizeof(float));
                return;
            }
        }
    }
    D[0] = L[0];
    D[1] = L[1];
    D[2] = L[2] + 40;
}

// centre visé d'un joueur (pieds + 90), même repère des deux côtés : la marionnette a son origine aux pieds (la pose
// reçue) ; un pion est au centre de son cylindre, ses pieds à Mesh.Translation.Z du moment plus bas (comme la pose
// envoyée : accroupi, le centre descend et le corps remonte d'autant)
void CentreVise(const float* Origine, bool AuxPieds, float* C, uintptr_t Pion = 0)
{
    float Pieds = 0;
    if (!AuxPieds)
    {
        static uintptr_t DM = 0, DT = 0;
        if (!DM && Pion)
            DM = Decalage(Pion, "Mesh");
        const uintptr_t M = DM && Pion ? A<uintptr_t>(Pion + DM) : 0;
        if (!DT && M)
            DT = Decalage(M, "Translation");
        Pieds = M && DT ? A<float>(M + DT + 8) : DecalagePieds;
    }
    C[0] = Origine[0];
    C[1] = Origine[1];
    C[2] = Origine[2] + Pieds + 90.0f;
}

bool SegmentDansCylindre(const float* A0, const float* B, const float* M)
{
    const double Dx = B[0] - A0[0], Dy = B[1] - A0[1], Dz = B[2] - A0[2], L2 = Dx * Dx + Dy * Dy;
    double T = L2 < 1e-6 ? 0 : ((M[0] - A0[0]) * Dx + (M[1] - A0[1]) * Dy) / L2;
    T = std::clamp(T, 0.0, 1.0);
    const double X = A0[0] + T * Dx - M[0], Y = A0[1] + T * Dy - M[1], Z = A0[2] + T * Dz;
    return std::hypot(X, Y) <= 40 && Z >= M[2] - 10 && Z <= M[2] + 185;
}

void SuivreTirsEnnemi(uintptr_t P, uintptr_t PionJoueur)
{
    const uintptr_t C = ControleurIA(P);
    if (!C)
        return;
    const uintptr_t Perc = A<uintptr_t>(C + IA.Perception);
    const bool VisePartenaire = Marionnette && Perc && A<uintptr_t>(Perc + IA.Cible) == Marionnette;
    VisentPartenaire += VisePartenaire;
    const uintptr_t W = A<uintptr_t>(P + IA.Arme);
    if (!W || !PreparerArmeIA(W))
        return;
    TirEnnemi& T = TirsEnnemis[P];
    const float Tir = A<float>(W + IA.Tir);
    const int Munitions = A<int>(W + IA.Munitions);
    const float* Fin = reinterpret_cast<const float*>(W + IA.Fin);
    if (T.Arme != W)
    {
        T = TirEnnemi{W, Tir, Munitions, {Fin[0], Fin[1], Fin[2]}, T.Tirs, T.Degats, {}, 0, T.DegatsMelee};
        return;
    }
    const bool NouveauTir = Tir != T.Dernier && Tir > 0;
    const int Balles = std::clamp(T.Munitions - Munitions, 1, 5);
    const bool NouvelleFin = memcmp(Fin, T.Fin, sizeof(T.Fin)) != 0;
    T.Dernier = Tir;
    T.Munitions = Munitions;
    memcpy(T.Fin, Fin, sizeof(T.Fin));
    if (!NouveauTir)
        return;
    ++T.Tirs;
    const float* M = PositionMarionnette();
    // genre et point visé, pour le tir par la vraie arme chez le client (v19) : le point de la trace à la distance de
    // la cible (une trace arrêtée par un mur est prolongée : chez le client, le même mur l'arrêtera), moins son centre
    const uintptr_t Cible = Perc ? A<uintptr_t>(Perc + IA.Cible) : 0;
    const float* L = reinterpret_cast<const float*>(P + IA.Loc);
    float Centre[3];
    T.Genre = NouvelleFin ? 0 : Melee;
    memset(T.Vise, 0, sizeof(T.Vise));
    if (VisePartenaire && M && OfsSection && A<int32_t>(Marionnette + OfsSection) == A<int32_t>(P + IA.Sec))
    {
        T.Genre |= VersPartenaire;
        CentreVise(M, true, Centre);
    }
    else if (PionJoueur && Cible == PionJoueur && A<int32_t>(PionJoueur + IA.Sec) == A<int32_t>(P + IA.Sec))
    {
        T.Genre |= VersHote;
        CentreVise(reinterpret_cast<const float*>(PionJoueur + IA.Loc), false, Centre, PionJoueur);
    }
    if ((T.Genre & (VersPartenaire | VersHote)) && NouvelleFin && A<int32_t>(W + IA.Fin + 12) == A<int32_t>(P + IA.Sec))
    {
        float Depart[3];
        DepartTir(P, W, Depart);
        const double Lt = std::sqrt((Fin[0] - Depart[0]) * (Fin[0] - Depart[0]) + (Fin[1] - Depart[1]) * (Fin[1] - Depart[1]) +
                                    (Fin[2] - Depart[2]) * (Fin[2] - Depart[2])),
                     Lc = std::sqrt((Centre[0] - Depart[0]) * (Centre[0] - Depart[0]) + (Centre[1] - Depart[1]) * (Centre[1] - Depart[1]) +
                                    (Centre[2] - Depart[2]) * (Centre[2] - Depart[2]));
        for (int K = 0; Lt > 1 && K < 3; ++K)
            T.Vise[K] = static_cast<int16_t>(std::clamp(Depart[K] + (Fin[K] - Depart[K]) * Lc / Lt - Centre[K], -2000.0, 2000.0));
    }
    if (!VisePartenaire || !M || !MarionnetteCiblable || CiblablePose != 1)
        return;
    ++TirsSurPartenaire;
    const int Section = A<int32_t>(Marionnette + OfsSection);
    if (A<int32_t>(P + IA.Sec) != Section)
        return;
    bool Touche;
    if (NouvelleFin && A<int32_t>(W + IA.Fin + 12) == Section)
    {
        float Depart[3];
        DepartTir(P, W, Depart);
        Touche = SegmentDansCylindre(Depart, Fin, M);
    }
    else
        Touche = std::hypot(L[0] - M[0], L[1] - M[1]) < 170 && std::fabs(L[2] - (M[2] + 90)) < 150;  // mêlée
    if (!Touche)
        return;
    ++TouchesPartenaire;
    const float D = DegatsArme(W) * (NouvelleFin ? Balles : 1);
    DegatsPartenaireEstimes += D;
    T.Degats += D;
    if (!NouvelleFin)
        T.DegatsMelee += D;
    static unsigned Notees = 0;
    if (Notees++ < 10)
        Noter("coop: %s hit partner (%s, ~%.0f dmg)\n", Chemin(P).c_str(), NouvelleFin ? "bullet" : "melee", D);
}

// Tir d'un ennemi sans cerveau (chez le client) : l'éclair de bouche et le son de son modèle d'arme vu de l'extérieur
// (MuzzleFlashPrimary), comme les tirs de la marionnette (JouerTir). Joués sur l'acteur de son arme, qui reste où
// l'arme est apparue (35 m plus loin, vu en essai ; seul son maillage suit la main) : il est d'abord posé devant le
// pion, à hauteur d'arme, tourné comme lui.
void JouerTirEnnemi(uintptr_t P)
{
    int OV = 0, OS = 0;
    const uintptr_t PC = ControleurLocal();
    const uintptr_t W = A<uintptr_t>(P + IA.Arme);
    if (!PC || !W || !PreparerArmeIA(W) || !IA.Modele || !DecalagesEffet(OV, OS))
        return;
    const uintptr_t Modele = A<uintptr_t>(W + IA.Modele);
    const uintptr_t D = Modele ? Decalage(Modele, "MuzzleFlashPrimary") : 0;
    static const uintptr_t WL = Decalage(W, "XPrivateLocalLocation"), WS = Decalage(W, "XFloatingSectionIndex"),
                           WR = Decalage(W, "XPrivateLocalRotation");
    if (!D || !WL || !WS || !WR)
        return;
    const float* L = reinterpret_cast<const float*>(P + IA.Loc);
    const int32_t* R = reinterpret_cast<const int32_t*>(P + IA.Rot);
    const double Cap = R[1] * 3.14159265358979323846 / 32768.0;
    float* Lw = reinterpret_cast<float*>(W + WL);
    Lw[0] = static_cast<float>(L[0] + 60 * std::cos(Cap));
    Lw[1] = static_cast<float>(L[1] + 60 * std::sin(Cap));
    Lw[2] = L[2] + 45;
    A<int32_t>(W + WS) = A<int32_t>(P + IA.Sec);
    memcpy(reinterpret_cast<void*>(W + WR), R, 3 * sizeof(int32_t));
    ProcessEvent(W, ForceUpdate, ParmsForceUpdate.data());
    JouerEffetObjets(PC, W, VuDeLoin(A<uintptr_t>(Modele + D + OV)), A<uintptr_t>(Modele + D + OS));
    ++TirsRejoues;
}

// décalages du vecteur et de la section dans une structure XFloatingVector (LocalVector + SectionIndex), ou du vecteur
// seul dans un Vector (section -1)
bool DecalagesVecteur(uintptr_t Prop, int& OV, int& OS)
{
    const uintptr_t S = Prop ? A<uintptr_t>(Prop + OfsInner) : 0;
    if (!S)
        return false;
    if (const uintptr_t PV = Champ(S, "LocalVector"), PS = Champ(S, "SectionIndex"); PV && PS)
    {
        OV = A<int>(PV + OfsOffset);
        OS = A<int>(PS + OfsOffset);
        return true;
    }
    const uintptr_t PX = Champ(S, "X");
    OV = PX ? A<int>(PX + OfsOffset) : 0;
    OS = -1;
    return PX && Champ(S, "Z");
}

// décalages du rotateur et de la section dans un XFloatingRotator (LocalRotator + SectionIndex)
bool DecalagesRotateur(uintptr_t Prop, int& OR_, int& OS)
{
    const uintptr_t S = Prop ? A<uintptr_t>(Prop + OfsInner) : 0;
    const uintptr_t PR = S ? Champ(S, "LocalRotator") : 0, PS = S ? Champ(S, "SectionIndex") : 0;
    if (!PR || !PS)
        return false;
    OR_ = A<int>(PR + OfsOffset);
    OS = A<int>(PS + OfsOffset);
    return true;
}

void EcrireVecteur(uintptr_t Ad, int OV, int OS, const float* V, int32_t Section)
{
    memcpy(reinterpret_cast<void*>(Ad + OV), V, 3 * sizeof(float));
    if (OS >= 0)
        A<int32_t>(Ad + OS) = Section;
}

// Tir d'un ennemi sans cerveau (chez le client, étape 3) par sa vraie arme : XWeapon.StartFireTowardLoc puis StopFire
// dans la même image, une balle (mitrailleuse et pistolet, vérifié, copie 1). Le jeu d'ici fait le reste : trace, murs,
// dégâts au joueur d'ici (LastDamager = l'ennemi), éclair, son, impacts.
// La direction : une arme d'IA tire dans l'axe que lui donne le suiveur de visée de l'animation
// (ActionModel.AimTracker.CurrentRotationWorld, et sa variante WithSaccade). Le point passé à StartFireTowardLoc,
// AimLocation, ModifiedAimLocation et ModifiedAimDirection du modèle de précision, la rotation du contrôleur : ignorés
// (vérifié, copie 1). Figé avec le cerveau, le suiveur garde la dernière visée de l'IA ; on l'oriente à chaque image
// (OrienterVisee : certaines traces partent à l'image suivante, et l'arme pointe ainsi vers sa vraie cible) vers le
// même point que chez l'hôte par rapport à la même cible (le joueur d'ici, ou la marionnette de l'hôte), depuis la
// départ de ses traces (comme chez l'hôte), modèle de précision coupé le temps du tir (pas de dispersion en plus).
struct DecalagesTir
{
    uintptr_t FTir = 0, FStop = 0, DPrec = 0, DSansModele = 0, DActions = 0, DSuiveur = 0, DRot = 0, DRotSaccade = 0,
              DDispersion = 0,  // SpreadModifierAttrib.CurrentValue de l'arme
              DEnfant = 0;      // ChildTracker du suiveur (même classe : même rotation écrite)
    int OMode = -1, OCible = -1, OCV = 0, OCS = -1, OStopMode = -1, ORS = 0, OSS = -1, ORS2 = 0, OSS2 = -1;
    unsigned MasqueSansModele = 0;
    bool Lu = false;
} Tir;

bool PreparerTirNatif(uintptr_t P, uintptr_t W, uintptr_t Perc)
{
    if (Tir.Lu)
        return Tir.OCible >= 0;
    if (!W || !Perc)
        return false;
    Tir.Lu = true;
    Tir.FTir = Champ(Classe(W), "StartFireTowardLoc");
    Tir.FStop = Champ(Classe(W), "StopFire");
    const uintptr_t PM = Tir.FTir ? Champ(Tir.FTir, "FireModeNum") : 0, PC = Tir.FTir ? Champ(Tir.FTir, "TargetLocation") : 0;
    const uintptr_t PSM = Tir.FStop ? Champ(Tir.FStop, "FireModeNum") : 0;
    Tir.DActions = Decalage(P, "ActionModel");
    const uintptr_t Am = Tir.DActions ? A<uintptr_t>(P + Tir.DActions) : 0;
    Tir.DSuiveur = Am ? Decalage(Am, "AimTracker") : 0;
    const uintptr_t Su = Tir.DSuiveur ? A<uintptr_t>(Am + Tir.DSuiveur) : 0;
    if (Su && DecalagesRotateur(Champ(Classe(Su), "CurrentRotationWorld"), Tir.ORS, Tir.OSS))
        Tir.DRot = Decalage(Su, "CurrentRotationWorld");
    if (Su && DecalagesRotateur(Champ(Classe(Su), "CurrentRotationWorldWithSaccade"), Tir.ORS2, Tir.OSS2))
        Tir.DRotSaccade = Decalage(Su, "CurrentRotationWorldWithSaccade");
    Tir.DEnfant = Su ? Decalage(Su, "ChildTracker") : 0;
    if (PM && PC && Tir.FStop && Tir.DRot && DecalagesVecteur(PC, Tir.OCV, Tir.OCS))
    {
        Tir.OMode = A<int>(PM + OfsOffset);
        Tir.OCible = A<int>(PC + OfsOffset);
        Tir.OStopMode = PSM ? A<int>(PSM + OfsOffset) : -1;  // StopFire sans paramètre (vu)
    }
    if (const uintptr_t PD = Champ(Classe(W), "SpreadModifierAttrib"))
        if (const uintptr_t PV = A<uintptr_t>(PD + OfsInner) ? Champ(A<uintptr_t>(PD + OfsInner), "CurrentValue") : 0)
            Tir.DDispersion = A<int>(PD + OfsOffset) + A<int>(PV + OfsOffset);
    Tir.DPrec = Decalage(Perc, "AccuracyModel");
    const uintptr_t Prec = Tir.DPrec ? A<uintptr_t>(Perc + Tir.DPrec) : 0;
    if (const uintptr_t PB = Prec ? Champ(Classe(Prec), "bDisableAccuracyModel") : 0)
    {
        Tir.DSansModele = Decalage(Prec, "bDisableAccuracyModel");
        Tir.MasqueSansModele = A<unsigned>(PB + OfsInner);
    }
    Noter("coop: native AI weapon fire: %s\n",
          Tir.OCible >= 0 ? "ready" : "StartFireTowardLoc or ActionModel.AimTracker not found (fx only)");
    return Tir.OCible >= 0;
}

bool DispersionEssai = false;  // copies de test : dispersion.essai, l'arme garde sa dispersion (comparaison)

// point visé chez l'hôte, rapporté à la même cible ici (copies de test : decale.essai à côté de la DLL le décale de
// « dx,dy,dz », 300 en X si vide : l'arme le suit-elle ? sous le sol, la balle s'arrête-t-elle au sol ?)
bool PointVise(uintptr_t P, const EntreePosition& E, uintptr_t PionJoueur, float* Vers, int32_t& Section, bool& Decale)
{
    float Centre[3];
    if (E.Genre & VersPartenaire)
    {
        if (!PionJoueur)
            return false;
        CentreVise(reinterpret_cast<const float*>(PionJoueur + IA.Loc), false, Centre, PionJoueur);
        Section = A<int32_t>(PionJoueur + IA.Sec);
    }
    else if (E.Genre & VersHote)
    {
        const float* M = PositionMarionnette();
        if (!M || Cachee)
            return false;
        CentreVise(M, true, Centre);
        Section = A<int32_t>(Marionnette + OfsSection);
    }
    else
        return false;
    if (Section != A<int32_t>(P + IA.Sec))
        return false;
    static double DernierEssai = -1;
    static bool Decale_ = false;
    static float D[3] = {300, 0, 0};
    if (MonRole == Role::Essai && GetTickCount64() / 1000.0 - DernierEssai > 0.5)
    {
        DernierEssai = GetTickCount64() / 1000.0;
        DispersionEssai = GetFileAttributesW((DossierDll() + L"dispersion.essai").c_str()) != INVALID_FILE_ATTRIBUTES;
        FILE* F = _wfopen((DossierDll() + L"decale.essai").c_str(), L"r");
        Decale_ = F != nullptr;
        if (F)
        {
            if (fscanf_s(F, "%f,%f,%f", &D[0], &D[1], &D[2]) != 3)
                D[0] = 300, D[1] = D[2] = 0;
            fclose(F);
        }
    }
    Decale = Decale_;
    for (int K = 0; K < 3; ++K)
        Vers[K] = Centre[K] + E.Vise[K] + (Decale ? D[K] : 0.0f);
    return true;
}

// suiveur de visée de l'ennemi P tourné vers Vers, depuis le départ de ses traces (Depart), corrigé du biais mesuré
bool OrienterVisee(uintptr_t P, const float* Vers, int32_t Section, const Autorite& Au, float* Depart = nullptr)
{
    const uintptr_t Am = Tir.DActions ? A<uintptr_t>(P + Tir.DActions) : 0, Su = Am ? A<uintptr_t>(Am + Tir.DSuiveur) : 0;
    float L[3];
    DepartTir(P, A<uintptr_t>(P + IA.Arme), L);
    if (Depart)
        memcpy(Depart, L, sizeof(L));
    const double Dx = Vers[0] - L[0], Dy = Vers[1] - L[1], Dz = Vers[2] - L[2];
    if (!Su || std::hypot(Dx, Dy) < 1)
        return false;
    constexpr double VersUnites = 32768.0 / 3.14159265358979323846;
    const int32_t Tangage = static_cast<int32_t>((std::atan2(Dz, std::hypot(Dx, Dy)) + Au.CorrTangage) * VersUnites),
                  Lacet = static_cast<int32_t>((std::atan2(Dy, Dx) + Au.CorrLacet) * VersUnites);
    auto Ecrire = [&](uintptr_t T, uintptr_t D, int OR_, int OS) {
        if (!D || !T)
            return;
        int32_t* R = &A<int32_t>(T + D + OR_);
        R[0] = Tangage;
        R[1] = Lacet;
        R[2] = 0;
        if (OS >= 0)
            A<int32_t>(T + D + OS) = Section;
    };
    // le suiveur et ses enfants (une trace sur trois partait encore vers l'ancienne cible avec le seul suiveur)
    uintptr_t T = Su;
    for (int N = 0; T && N < 3; ++N, T = Tir.DEnfant ? A<uintptr_t>(T + Tir.DEnfant) : 0)
    {
        Ecrire(T, Tir.DRot, Tir.ORS, Tir.OSS);
        Ecrire(T, Tir.DRotSaccade, Tir.ORS2, Tir.OSS2);
    }
    return true;
}

// trace du dernier tir arrivée (LastTraceShotEndLocation changée) : direction obtenue comparée à la direction voulue,
// la moitié de l'écart retirée aux tirs suivants (au plus 20° ; trace de moins de 2 m : direction trop incertaine)
void EvaluerTir(uintptr_t P, uintptr_t W, Autorite& Au, uintptr_t PionJoueur)
{
    const float* F = reinterpret_cast<const float*>(W + IA.Fin);
    if (!Au.TirAttendu || !memcmp(F, Au.FinAvant, sizeof(Au.FinAvant)))
        return;
    Au.TirAttendu = false;
    const float* D = Au.TirDepart;
    const double Fx = F[0] - D[0], Fy = F[1] - D[1], Fz = F[2] - D[2], Vx = Au.TirVise[0] - D[0], Vy = Au.TirVise[1] - D[1],
                 Vz = Au.TirVise[2] - D[2];
    if (std::sqrt(Fx * Fx + Fy * Fy + Fz * Fz) > 200 && std::hypot(Vx, Vy) > 1)
    {
        constexpr double Pi = 3.14159265358979323846;
        double EL = std::atan2(Fy, Fx) - std::atan2(Vy, Vx);
        EL -= 2 * Pi * std::floor((EL + Pi) / (2 * Pi));
        const double ET = std::atan2(Fz, std::hypot(Fx, Fy)) - std::atan2(Vz, std::hypot(Vx, Vy));
        if (std::fabs(EL) < 0.35 && std::fabs(ET) < 0.35)
        {
            Au.CorrLacet = static_cast<float>(std::clamp(Au.CorrLacet - 0.5 * EL, -0.35, 0.35));
            Au.CorrTangage = static_cast<float>(std::clamp(Au.CorrTangage - 0.5 * ET, -0.35, 0.35));
        }
    }
    // balles vers le joueur d'ici : celles dont la trace finit sur lui (à 60 unités de son axe, des pieds à la tête)
    if (Au.TirVersMoi && PionJoueur)
    {
        float Centre[3];
        CentreVise(reinterpret_cast<const float*>(PionJoueur + IA.Loc), false, Centre, PionJoueur);
        ++NatifsSurMoi;
        NatifsArrivesSurMoi += std::hypot(F[0] - Centre[0], F[1] - Centre[1]) < 60 && F[2] > Centre[2] - 110 && F[2] < Centre[2] + 110;
    }
    static unsigned Notes = 0, NotesDecale = 0;
    if (Au.TirDecale ? NotesDecale++ < 300 : Notes++ < 8)
        Noter("coop: AI: %s (%.0f,%.0f,%.0f) firing at %.0f,%.0f,%.0f (target %s%s), trace %.0f,%.0f,%.0f\n",
              Chemin(P).c_str(), D[0], D[1], D[2], Au.TirVise[0], Au.TirVise[1], Au.TirVise[2], Au.TirVersMoi ? "me" : "host",
              Au.TirDecale ? ", offset" : "", F[0], F[1], F[2]);
}

// chaque image, pour un ennemi sous l'autorité de l'hôte : visée vers le point de son dernier tir chez l'hôte
void ViserCommeLHote(uintptr_t P, const EntreePosition& E, uintptr_t PionJoueur, Autorite& Au)
{
    const uintptr_t W = A<uintptr_t>(P + IA.Arme);
    const uintptr_t C = A<uintptr_t>(P + OfsControleur), Perc = C && IA.Perception ? A<uintptr_t>(C + IA.Perception) : 0;
    float Vers[3];
    int32_t Section;
    bool Decale;
    if (!TirNatif || NatifEnPanne || !W || !PreparerArmeIA(W) || !PreparerTirNatif(P, W, Perc))
        return;
    EvaluerTir(P, W, Au, PionJoueur);
    if (PointVise(P, E, PionJoueur, Vers, Section, Decale))
        OrienterVisee(P, Vers, Section, Au);
}

// Rend 1 si l'arme a tiré (LastFiredTime changé), 0 si elle a refusé (cadence : à retenter), -1 si le tir est
// impossible (effets de l'étape 2). Jamais un tir en 40 essais : plus d'essais (NatifEnPanne).
int TirerVraiment(uintptr_t P, const EntreePosition& E, uintptr_t PionJoueur, Autorite& Au)
{
    if (!TirNatif || NatifEnPanne || !(E.Genre & (VersPartenaire | VersHote)) || (E.Genre & Melee))
        return -1;  // mêlée : StartFire fait bouger la matraque sans blesser (vu) ; dégâts de l'hôte (DegatsMelee)
    const uintptr_t W = A<uintptr_t>(P + IA.Arme);
    const uintptr_t C = A<uintptr_t>(P + OfsControleur), Perc = C && IA.Perception ? A<uintptr_t>(C + IA.Perception) : 0;
    if (!W || !Perc || !PreparerArmeIA(W) || !PreparerTirNatif(P, W, Perc))
        return -1;
    float Vers[3];
    int32_t Section;
    bool Decale;
    float Depart[3];
    if (!PointVise(P, E, PionJoueur, Vers, Section, Decale) || !OrienterVisee(P, Vers, Section, Au, Depart))
        return -1;
    float FinAvant[3];
    memcpy(FinAvant, reinterpret_cast<const void*>(W + IA.Fin), sizeof(FinAvant));
    std::vector<unsigned char> Parms(A<unsigned short>(Tir.FTir + OfsParmsSize) + 16, 0),
        ParmsStop(A<unsigned short>(Tir.FStop + OfsParmsSize) + 16, 0);
    Parms[Tir.OMode] = 0;
    EcrireVecteur(reinterpret_cast<uintptr_t>(Parms.data()) + Tir.OCible, Tir.OCV, Tir.OCS, Vers, Section);
    if (Tir.OStopMode >= 0)
        ParmsStop[Tir.OStopMode] = 0;
    const uintptr_t Prec = Tir.DPrec ? A<uintptr_t>(Perc + Tir.DPrec) : 0;
    unsigned* SansModele = Prec && Tir.DSansModele ? &A<unsigned>(Prec + Tir.DSansModele) : nullptr;
    const unsigned AvantModele = SansModele ? *SansModele : 0;
    if (SansModele)
        *SansModele |= Tir.MasqueSansModele;
    // dispersion de l'arme coupée le temps du tir : celle de l'hôte est déjà dans le point visé
    float* Dispersion = Tir.DDispersion ? &A<float>(W + Tir.DDispersion) : nullptr;
    const float AvantDispersion = Dispersion ? *Dispersion : 0;
    if (Dispersion && !DispersionEssai)
        *Dispersion = 0;
    const float Avant = A<float>(W + IA.Tir);
    const bool Appele = ProcessEventProtege(W, Tir.FTir, Parms.data()) && ProcessEventProtege(W, Tir.FStop, ParmsStop.data());
    if (SansModele)
        *SansModele = AvantModele;
    if (Dispersion)
        *Dispersion = AvantDispersion;
    const bool Tire = Appele && A<float>(W + IA.Tir) != Avant;
    static unsigned Essais = 0, Reussis = 0;
    ++Essais;
    Reussis += Tire;
    if (Tire)
    {
        ++TirsNatifs;
        Au.TirAttendu = true;
        Au.TirDecale = Decale;
        Au.TirVersMoi = (E.Genre & VersPartenaire) != 0;
        memcpy(Au.TirDepart, Depart, sizeof(Depart));
        memcpy(Au.TirVise, Vers, sizeof(Vers));
        memcpy(Au.FinAvant, FinAvant, sizeof(FinAvant));
        EvaluerTir(P, W, Au, PionJoueur);  // trace déjà faite (sinon : aux images suivantes)
    }
    if (!Appele || (Essais >= 40 && !Reussis))
    {
        NatifEnPanne = true;
        Noter("coop: native AI weapon fire disabled: %s\n",
              Appele ? "jamais un tir en 40 essais" : "exception dans le jeu");
    }
    return Tire ? 1 : Appele ? 0 : -1;
}
// Points (bouclier + vie) perdus par le joueur d'ici, pour comparer avec ce que l'IA fait au partenaire
void SuivrePointsPerdus(uintptr_t Pion)
{
    static uintptr_t Dernier = 0, MondeTirs = 0;
    static float Vu = -1;
    if (Monde() != MondeTirs)
    {
        MondeTirs = Monde();
        TirsEnnemis.clear();
    }
    if (TirsEnnemis.size() > 400)
        TirsEnnemis.clear();
    const uintptr_t DV = Pion ? Decalage(Pion, "XHealth") : 0, DS = Pion ? Decalage(Pion, "XShield") : 0;
    if (!DV)
        return;
    const float H = A<float>(Pion + DV) + (DS ? (std::max)(0.0f, A<float>(Pion + DS)) : 0.0f);
    if (Pion == Dernier && Vu >= 0 && H < Vu)
        PointsPerdusIci += Vu - H;
    Dernier = Pion;
    Vu = H;
}

void AppliquerCollisions()
{
    if (!Marionnette)
        return;
    const int Voulu = CollisionsPartenaire && !Cachee ? 1 : 0;
    if (Marionnette == MarionnetteCollisions && Voulu == CollisionsPosees)
        return;
    MettreBooleen(Marionnette, "bBlockActors", Voulu != 0);
    if (const uintptr_t C = LireObjet(Marionnette, "CollisionComponent"))
        MettreBooleen(C, "BlockActors", Voulu != 0);
    MarionnetteCollisions = Marionnette;
    CollisionsPosees = Voulu;
    Noter("coop: puppet %s\n", Voulu ? "solid (partner collision on)" : "pass-through (collision off)");
}

void SuivreMenu(uintptr_t PC, double Maintenant)
{
    if (RouvrirPause && PC)
    {
        if (RouvrirPause >= 2)
        {
            Appeler(PC, "ClosePauseMenu", {});
            RouvrirPause = RouvrirPause == 3 ? 0 : 1;
        }
        else
        {
            Appeler(PC, "ShowPauseMenu", {});
            RouvrirPause = 0;
        }
        return;
    }
    const uintptr_t WI = WorldInfo();
    const bool EnLigne = EnLigneActif(Maintenant);
    if (EnLigne && WI)
    {
        if (SharedPauseActif)
        {
            if (!LireObjet(WI, "Pauser") && PC)
                if (const uintptr_t PRI = LireObjet(PC, "PlayerReplicationInfo"))
                    EcrireObjet(WI, "Pauser", PRI);
        }
        else if (OnlineNoPause && LireObjet(WI, "Pauser"))
        {
            // Keep world ticking while ESC pause menu or Vending Machine UI is open online
            EcrireObjet(WI, "Pauser", 0);
        }
        if (OnlineNoPause && !SharedPauseActif && PC && LireObjet(PC, "CurrentVendingMachine") &&
            LireFloat(WI, "TimeDilation") < 0.9f)
        {
            if (const uintptr_t DT = Decalage(WI, "TimeDilation"))
                A<float>(WI + DT) = 1.0f;
        }
    }
    if (MenuMulti && WI)
    {
        const bool InFlow = PC && LireObjet(PC, "PauseScreenFlow") != 0;
        if (EnLigne && OnlineNoPause && !SharedPauseActif)
        {
            if (!InFlow)
                MenuMulti = false;
        }
        else if (!LireObjet(WI, "Pauser") && !InFlow)
            MenuMulti = false;
    }
}

// --- projectiles partagés (toniques, et armes à projectiles) -------------------------------------------------------
// Chaque copie suit les projectiles de son joueur (XProjectile et dérivés : boule de feu de Devil's Kiss, piège
// XProximityGrenadeProjectile en lancer maintenu, Possession XHomingProjectile...) et envoie 30 fois par seconde, pour
// chacun : gabarit, position, état (en vol / posé / fini). Chez le partenaire, un acteur porteur (DynamicSMActor, sans
// maillage) suit cette position et joue les effets du gabarit, faits pour être vus dans le monde : FlyingEffect en vol,
// StuckEffect + StuckStateEffect une fois posé (piège), ExplodedEffect à la fin (sur un second porteur, gardé quelques
// secondes). Visuel seulement : les dégâts aux ennemis passent déjà par les paquets d'ennemis.
constexpr uint32_t MagiqueProjectiles = 0x4A434942;  // « BICJ »
constexpr int MaxProjectiles = 24;
enum : uint8_t { ProjVol = 0, ProjPose = 1, ProjFini = 2 };
enum : uint8_t { GenreProjectile = 0, GenreActeur = 1 };

#pragma pack(push, 1)
struct EntreeProjectile
{
    uint16_t Id;
    uint32_t Gabarit;  // empreinte du chemin de l'ObjectArchetype
    float Position[3]; // locale à la section
    int32_t Section;
    uint8_t Etat;
    uint8_t Rebonds;   // BounceNum : chaque nouveau rebond joue le BouncedEffect (flammes et brûlure de Devil's Kiss)
    int8_t Normale[3]; // LastHitNormal × 127 : la brûlure est tournée vers la surface touchée
    uint16_t Liens[2]; // pièges de Shock Jockey reliés à celui-ci par un arc qui en part (Id, 0 : aucun)
    uint8_t Genre;     // GenreProjectile, ou GenreActeur : acteur d'effet recréé tel quel chez le partenaire
    int16_t Rotation[3];
};
struct PaquetProjectiles
{
    uint32_t Magique;
    uint32_t Version;
    uint32_t Copie;
    uint32_t Monde;
    uint32_t TempsMs;  // heure d'envoi, horloge des paquets de pose : trajectoire rejouée comme la marionnette
    uint16_t Nombre;
    EntreeProjectile E[MaxProjectiles];
};
#pragma pack(pop)
static_assert(sizeof(PaquetProjectiles) <= TailleMaxPaquet, "paquet de projectiles trop grand pour le tampon");

// côté lanceur
struct ProjLocal
{
    uintptr_t O;
    int Indice;        // indice dans GObjects (l'adresse peut resservir)
    uint16_t Id;
    uint32_t Gabarit;
    double FinDepuis;  // > 0 : fini, encore envoyé (état ProjFini) jusqu'à FinDepuis + 0,5 s
    EntreeProjectile Dernier;
};
std::vector<ProjLocal> ProjLocaux;
uint16_t ProchainIdProj = 1;
std::unordered_map<uintptr_t, bool> ClassesProjectiles;  // classe -> dérive de XProjectile
double DerniereRechercheProj = 0, DernierEnvoiProj = 0;

bool EstProjectile(uintptr_t O)
{
    const uintptr_t C = Classe(O);
    const auto I = ClassesProjectiles.find(C);
    if (I != ClassesProjectiles.end())
        return I->second;
    return ClassesProjectiles[C] = EstA(O, "XProjectile");
}

// Acteurs d'effet suivis : la volée du lancer bref de Murder of Crows (six XReactiveSkeletalMeshActor faits d'après
// MOC_CrowFlockActor, Instigator = le joueur, qui s'envolent ~7 s). Pas de projectile ni d'effet à jouer : le
// partenaire crée le même acteur d'après le même gabarit et le déplace.
std::unordered_map<uintptr_t, bool> ClassesActeursEffet;
bool EstActeurEffet(uintptr_t O)
{
    const uintptr_t C = Classe(O);
    const auto I = ClassesActeursEffet.find(C);
    if (I != ClassesActeursEffet.end())
        return I->second;
    return ClassesActeursEffet[C] = EstA(O, "XReactiveSkeletalMeshActor");
}

bool ProjVivant(const ProjLocal& P)
{
    return ObjetToujoursLa(P.O) && A<int>(P.O + 4) == P.Indice && !LireBooleen(P.O, "bDeleteMe");
}

// lecture protégée des deux pièges d'une connexion (structure du moteur, hors objets)
bool LireConnexion(uintptr_t Connexion, int OfsDe, int OfsVers, uintptr_t& De, uintptr_t& Vers)
{
    __try
    {
        De = A<uintptr_t>(Connexion + OfsDe);
        Vers = A<uintptr_t>(Connexion + OfsVers);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// Arcs entre pièges de Shock Jockey : le gestionnaire du monde (XTrapBoltNetworkManager) tient la liste des
// connexions (StartBolt -> EndBolt, deux au plus par piège). Chaque piège envoie les Id de ceux vers lesquels part un
// arc.
void LiensPieges(double Maintenant)
{
    static uintptr_t Gestionnaire = 0;
    static int IndiceGestionnaire = -1;
    static double DerniereRecherche = -10;
    bool Pieges = false;
    for (ProjLocal& P : ProjLocaux)
    {
        P.Dernier.Liens[0] = P.Dernier.Liens[1] = 0;
        Pieges = Pieges || (P.FinDepuis < 0 && P.Dernier.Etat == ProjPose && Decalage(P.O, "TrapBoltConnectedBeamEffect"));
    }
    if (!Pieges)
        return;
    if (!Gestionnaire || !ObjetToujoursLa(Gestionnaire) || A<int>(Gestionnaire + 4) != IndiceGestionnaire)
    {
        Gestionnaire = 0;
        if (Maintenant - DerniereRecherche < 2.0)
            return;
        DerniereRecherche = Maintenant;
        for (int K = 0, N = NombreObjets(); K < N && !Gestionnaire; ++K)
        {
            const uintptr_t O = ObjetNumero(K);
            if (O && !ClasseSaine(O))
                continue;
            if (O && !(A<unsigned>(O + OfsDrapeaux) & RF_ArchetypeObject) && !EstGabarit(O) &&
                Nom(Classe(O)) == "XTrapBoltNetworkManager")
            {
                Gestionnaire = O;
                IndiceGestionnaire = K;
            }
        }
        if (!Gestionnaire)
            return;
    }
    // Connections : array<pointer>, chaque élément pointe sur une structure TrapBoltConnection allouée par le moteur
    const uintptr_t PCo = Champ(Classe(Gestionnaire), "Connections");
    const uintptr_t S = Champ(Classe(Gestionnaire), "TrapBoltConnection");
    const uintptr_t PD = S ? Champ(S, "StartBolt") : 0, PF = S ? Champ(S, "EndBolt") : 0;
    if (!PCo || !PD || !PF)
        return;
    const TableauObjets& T = A<TableauObjets>(Gestionnaire + A<int>(PCo + OfsOffset));
    for (int I = 0; I < T.Num && T.Data; ++I)
    {
        uintptr_t De = 0, Vers = 0;
        if (!T.Data[I] || !LireConnexion(T.Data[I], A<int>(PD + OfsOffset), A<int>(PF + OfsOffset), De, Vers))
            continue;
        ProjLocal* PDe = nullptr;
        uint16_t IdVers = 0;
        for (ProjLocal& P : ProjLocaux)
        {
            if (P.FinDepuis >= 0)
                continue;
            if (P.O == De)
                PDe = &P;
            if (P.O == Vers)
                IdVers = P.Id;
        }
        if (PDe && IdVers)
            PDe->Dernier.Liens[PDe->Dernier.Liens[0] ? 1 : 0] = IdVers;
    }
}

void SuivreProjectilesLocaux(uintptr_t Pion, double Maintenant)
{
    // nouveaux projectiles : recherche rapide (classe en cache) dix fois par seconde dans la seconde qui suit un tir ou
    // un lancer, et une fois par seconde sinon
    static uint16_t TirsVus_ = 0, LancersVus_ = 0;
    static double DernierTirOuLancer = -10;
    if (TirsLocaux != TirsVus_ || LancersLocaux != LancersVus_)
        DernierTirOuLancer = Maintenant;
    TirsVus_ = TirsLocaux;
    LancersVus_ = LancersLocaux;
    const double Periode = Maintenant - DernierTirOuLancer < 1.5 ? 0.1 : 1.0;
    if (Maintenant - DerniereRechercheProj >= Periode)
    {
        DerniereRechercheProj = Maintenant;
        for (int K = 0, N = NombreObjets(); K < N; ++K)
        {
            const uintptr_t O = ObjetNumero(K);
            if (O && !ClasseSaine(O))
                continue;
            // classe d'abord (en cache) : lire le nom de chaque objet (EstGabarit) plantait pendant le ménage du
            // ramasse-miettes, sur des objets déjà à moitié détruits
            if (!O || (A<unsigned>(O + OfsDrapeaux) & RF_ArchetypeObject))
                continue;
            const bool Acteur = !EstProjectile(O);
            if ((Acteur && !EstActeurEffet(O)) || EstGabarit(O))
                continue;
            if (LireObjet(O, "Instigator") != Pion || LireBooleen(O, "bDeleteMe"))
                continue;
            // acteur d'effet : seulement s'il est fait d'après un gabarit (pas les acteurs posés dans le niveau)
            const uintptr_t GabA = Acteur ? LireObjet(O, "ObjectArchetype") : 0;
            if (Acteur && (!GabA || !(A<unsigned>(GabA + OfsDrapeaux) & RF_ArchetypeObject)))
                continue;
            bool Connu = false;
            for (const ProjLocal& P : ProjLocaux)
                Connu = Connu || (P.O == O && P.Indice == K && P.FinDepuis < 0);
            if (Connu || ProjLocaux.size() >= static_cast<size_t>(MaxProjectiles))
                continue;
            const uintptr_t Gab = LireObjet(O, "ObjectArchetype");
            ProjLocal P{O, K, ProchainIdProj++, Gab ? Empreinte(Chemin(Gab)) : 0, -1, {}};
            P.Dernier.Genre = Acteur ? GenreActeur : GenreProjectile;
            if (!ProchainIdProj)
                ProchainIdProj = 1;
            ProjLocaux.push_back(P);
            ++ProjectilesLances;
            static int Notes = 0;
            if (Notes++ < 6 || ReleveToniques())
                Noter("coop: local projectile spawned: %s (%s)\n", Chemin(O).c_str(), Gab ? Chemin(Gab).c_str() : "?");
        }
    }
    // état de chacun
    for (ProjLocal& P : ProjLocaux)
    {
        if (P.FinDepuis >= 0)
            continue;
        if (!ProjVivant(P))
        {
            P.FinDepuis = Maintenant;
            P.Dernier.Etat = ProjFini;
            if (P.Dernier.Id)
                ExplosionPresDuPartenaire(P.Dernier.Position, P.Dernier.Section);
            continue;
        }
        const uintptr_t DL = Decalage(P.O, "XPrivateLocalLocation"), DS = Decalage(P.O, "XFloatingSectionIndex"),
                        DP = Decalage(P.O, "Physics");
        if (!DL || !DS)
            continue;
        P.Dernier.Id = P.Id;
        P.Dernier.Gabarit = P.Gabarit;
        memcpy(P.Dernier.Position, reinterpret_cast<void*>(P.O + DL), sizeof(P.Dernier.Position));
        P.Dernier.Section = A<int32_t>(P.O + DS);
        const uint8_t Physique = DP ? A<uint8_t>(P.O + DP) : 6;
        P.Dernier.Etat = (Physique == 6 || Physique == 2) ? ProjVol : ProjPose;  // PHYS_Projectile, PHYS_Falling : en vol
        if (P.Dernier.Genre == GenreActeur)
            P.Dernier.Etat = ProjVol;  // déplacé par le jeu sans physique : toujours rejoué comme un vol
        if (const uintptr_t DR = Decalage(P.O, "XPrivateLocalRotation"))
            for (int K = 0; K < 3; ++K)
                P.Dernier.Rotation[K] = static_cast<int16_t>(A<int32_t>(P.O + DR + 4 * K));
        const uintptr_t DB = Decalage(P.O, "BounceNum"), DN = Decalage(P.O, "LastHitNormal");
        P.Dernier.Rebonds = DB ? static_cast<uint8_t>(A<int32_t>(P.O + DB)) : 0;
        for (int K = 0; K < 3; ++K)
            P.Dernier.Normale[K] = DN ? static_cast<int8_t>((std::max)(-1.0f, (std::min)(1.0f, A<float>(P.O + DN + 4 * K))) * 127) : 0;
    }
    ProjLocaux.erase(std::remove_if(ProjLocaux.begin(), ProjLocaux.end(),
                                    [&](const ProjLocal& P) { return P.FinDepuis >= 0 && Maintenant - P.FinDepuis > 0.5; }),
                     ProjLocaux.end());
    LiensPieges(Maintenant);
}

void EnvoyerProjectiles(double Maintenant)
{
    if (ProjLocaux.empty() || Maintenant - DernierEnvoiProj < PeriodeEnvoi)
        return;
    DernierEnvoiProj = Maintenant;
    PaquetProjectiles P{MagiqueProjectiles, VersionPaquet, static_cast<uint32_t>(Moi), Empreinte(NomDuMonde()),
                        TempsEnvoiMs(Maintenant), 0, {}};
    for (const ProjLocal& L : ProjLocaux)
        if (P.Nombre < MaxProjectiles && L.Dernier.Id)
            P.E[P.Nombre++] = L.Dernier;
    if (P.Nombre)
        EnvoyerOctets(&P, static_cast<int>(offsetof(PaquetProjectiles, E) + P.Nombre * sizeof(EntreeProjectile)));
}

// côté partenaire
struct ProjDistant
{
    uint16_t Id;
    uint8_t Genre;
    uint32_t Gabarit;
    uintptr_t ObjGabarit;
    uintptr_t Porteur;
    uint8_t EtatJoue;
    EntreeProjectile Avant, Apres;
    double HeureAvant, HeureApres;
    bool Fini;
    std::vector<uintptr_t> Particules;  // systèmes de l'effet de vol, recollés au porteur à chaque image
    std::vector<uintptr_t> Acteurs;     // acteurs que l'effet du jeu a posés sur le porteur (maillage de Possession)
    bool Perdu = false;                 // fini faute de nouvelles (et non par le lanceur) : revient s'il en arrive
    double ChercherActeursJusque = -1, ProchaineRecherche = 0;  // ils n'apparaissent qu'aux images suivantes
    uint8_t RebondsVus = 0;
    bool EtatLance = false;  // StuckStateEffect joué en effet d'état sur le porteur (à arrêter)
    // Trajectoire datée (heure d'envoi, horloge de l'envoyeur), rejouée avec le retard de la marionnette. Avant : le
    // dernier paquet reçu, prolongé ; les paquets arrivant par à-coups, le fantôme de Possession restait sur place
    // 0,15 s puis rattrapait à 10 000 unités/s (3 800 chez le lanceur).
    std::deque<std::pair<double, EntreeProjectile>> Trajet;
    EntreeProjectile Affiche{};  // état à l'instant affiché (position interpolée)
    bool AfficheValide = false;
    // Le jeu crée l'acteur de l'effet de vol (fantôme de Possession) deux ou trois images après l'effet : le projectile
    // attend au départ jusque-là (Retard s'ajoute au retard de la marionnette), sinon le fantôme apparaissait au point
    // de lancer puis sautait de ~270 unités pour rattraper le projectile.
    double Retard = 0, DerniereImage = 0;
};
constexpr uint8_t IdEtatPose = 1, IdEtatArme = 2;
void StopperEtats(uintptr_t PC, uintptr_t Porteur)
{
    StopperEtat(PC, Porteur, IdEtatPose);
    StopperEtat(PC, Porteur, IdEtatArme);
}
std::vector<ProjDistant> ProjDistants;
struct PorteurAJeter
{
    uintptr_t Porteur;
    double Quand;
    bool Reutiliser;  // nos porteurs ; pas les acteurs créés par les effets du jeu
};
std::vector<PorteurAJeter> PorteursAJeter;
// Destroy est refusé (rend False) pour les acteurs créés en jeu : ils s'accumulaient, et l'acteur de l'effet de vol de
// Possession restait visible. Ils sont cachés ; nos porteurs cachés resservent, rangés selon leur maillage : un porteur
// garde le sien. Le lui retirer (SetStaticMesh None) plantait la copie quand il resservait : son obstacle Kynapse (IA),
// inscrit avec le maillage, le relisait (lecture en 0xA0, après des pièges de Shock Jockey).
std::unordered_map<uintptr_t, std::vector<uintptr_t>> PorteursLibres;
std::unordered_map<uint32_t, uintptr_t> GabaritsProjectiles;

uintptr_t TrouverGabaritProjectile(uint32_t E, double Maintenant)
{
    return ChercherRessource(GabaritsProjectiles, E, Maintenant,
                             [](uintptr_t O) { return EstProjectile(O) || EstActeurEffet(O); });
}

uintptr_t CreerPorteurA(uintptr_t PC, const float* Pos, int Section_, uintptr_t Gabarit = 0);  // plus bas

uintptr_t CreerPorteur(uintptr_t PC, const EntreeProjectile& E, uintptr_t Gabarit = 0)
{
    return CreerPorteurA(PC, E.Position, E.Section, Gabarit);
}

void PlacerPorteur(uintptr_t Porteur, const float* Pos, int Section);
void ActeursSurPorteur(uintptr_t Porteur, std::vector<uintptr_t>& Sortie);

// tourne l'axe X du porteur selon la normale N (×127) de la surface touchée, vers l'extérieur comme le fait le jeu
// (vérifié sur le fantôme du piège Possession collé à un mur : tourné vers l'intérieur, il était retourné) ; sans N,
// rotation nulle. Dedans : vers l'intérieur, comme le piège de Shock Jockey du jeu (XTrapBoltProjectile, relevé :
// tangage -16384 au sol) ; tourné vers l'extérieur, son cristal était à l'envers et la tache de l'effet « armé » (un
// décalque projeté selon X) partait vers le haut.
void OrienterPorteur(uintptr_t Porteur, const int8_t* N, bool Dedans = false)
{
    if (!Porteur || !OfsRot || ParmsForceUpdate.empty())
        return;
    int* R = reinterpret_cast<int*>(Porteur + OfsRot);
    R[0] = R[1] = R[2] = 0;
    if (N && (N[0] || N[1] || N[2]))
    {
        const double Signe = Dedans ? -1 : 1, X = Signe * N[0], Y = Signe * N[1], Z = Signe * N[2], Pi = 3.14159265358979;
        R[0] = static_cast<int>(atan2(Z, hypot(X, Y)) * 32768 / Pi);
        R[1] = static_cast<int>(atan2(Y, X) * 32768 / Pi);
    }
    ProcessEvent(Porteur, ForceUpdate, ParmsForceUpdate.data());
}

// maillage du projectile (cristal du piège de Shock Jockey ; la plupart des projectiles de toniques n'en ont pas)
uintptr_t MaillageDe(uintptr_t Gabarit)
{
    const uintptr_t CG = Gabarit ? LireObjet(Gabarit, "StaticMeshComponent") : 0;
    return CG ? LireObjet(CG, "StaticMesh") : 0;
}

// Un porteur neuf prend le maillage du projectile et ses matériaux. Jamais de changement ensuite (voir PorteursLibres).
void HabillerPorteur(uintptr_t Porteur, uintptr_t Gabarit)
{
    const uintptr_t C = Porteur ? LireObjet(Porteur, "StaticMeshComponent") : 0;
    const uintptr_t Maillage = MaillageDe(Gabarit);
    if (!C || !Maillage)
        return;
    Appeler(C, "SetStaticMesh", {Chemin(Maillage), "1"});
    const uintptr_t CG = LireObjet(Gabarit, "StaticMeshComponent");
    const uintptr_t DM = Decalage(CG, "Materials");
    if (!DM)
        return;
    const TableauObjets& T = A<TableauObjets>(CG + DM);
    for (int I = 0; I < T.Num && I < 8; ++I)
        if (T.Data[I])
            Appeler(C, "SetMaterial", {std::to_string(I), Chemin(T.Data[I])});
}

uintptr_t CreerPorteurA(uintptr_t PC, const float* Pos, int Section_, uintptr_t Gabarit)
{
    const uintptr_t Maillage = MaillageDe(Gabarit);
    std::vector<uintptr_t>& Libres = PorteursLibres[Maillage];
    while (!Libres.empty())
    {
        const uintptr_t P = Libres.back();
        Libres.pop_back();
        if (!ObjetToujoursLa(P) || LireBooleen(P, "bDeleteMe"))
            continue;
        OrienterPorteur(P, nullptr);
        PlacerPorteur(P, Pos, Section_);
        Appeler(P, "SetHidden", {"0"});
        return P;
    }
    char Position[96], Section[16];
    sprintf_s(Position, "%.2f,%.2f,%.2f", Pos[0], Pos[1], Pos[2]);
    sprintf_s(Section, "%d", Section_);
    const std::string R = Appeler(PC, "Spawn", {"Engine.DynamicSMActor", "None", "None", Position, "0,0,0", "None", "1", Section});
    const size_t I = R.find("\"ReturnValue\":\"");
    const uintptr_t Porteur = I == std::string::npos ? 0 : Resoudre(R.substr(I + 15, R.find('"', I + 15) - I - 15));
    if (Porteur)
    {
        Appeler(Porteur, "SetCollision", {"0", "0", "0"});
        MettreBooleen(Porteur, "bCollideWorld", false);
        HabillerPorteur(Porteur, Gabarit);
    }
    else
    {
        static bool Dit = false;
        if (!Dit)
            Noter("coop: projectiles: carrier Spawn failed: %s\n", R.c_str());
        Dit = true;
    }
    return Porteur;
}

void JeterPorteur(uintptr_t Porteur, double Quand, bool Reutiliser)
{
    if (Porteur)
        PorteursAJeter.push_back({Porteur, Quand, Reutiliser});
}

void JeterPorteur(uintptr_t Porteur, double Quand)
{
    JeterPorteur(Porteur, Quand, true);
}

// détruit Ac si le jeu veut bien, sinon le cache (et le rend aux porteurs libres si c'est un des nôtres)
void Ranger(uintptr_t Ac, bool Reutiliser)
{
    if (!ObjetToujoursLa(Ac))
        return;
    if (Appeler(Ac, "Destroy", {}).find("\"ReturnValue\":true") != std::string::npos)
        return;
    Appeler(Ac, "SetHidden", {"1"});
    if (!Reutiliser)
        return;
    // ce que les effets du jeu ont posé dessus (maillages) ne doit pas revenir avec lui
    std::vector<uintptr_t> Dessus;
    ActeursSurPorteur(Ac, Dessus);
    for (const uintptr_t X : Dessus)
        Appeler(X, "SetHidden", {"1"});
    const uintptr_t C = LireObjet(Ac, "StaticMeshComponent");
    std::vector<uintptr_t>& Libres = PorteursLibres[C ? LireObjet(C, "StaticMesh") : 0];
    if (std::find(Libres.begin(), Libres.end(), Ac) == Libres.end())
        Libres.push_back(Ac);
}

void PlacerPorteur(uintptr_t Porteur, const float* Pos, int Section)
{
    if (!Porteur || !OfsLoc || ParmsForceUpdate.empty())
        return;
    if (A<int32_t>(Porteur + OfsSection) != Section && MoveToSection)
    {
        struct { int Index; } Parms{Section};
        ProcessEvent(Porteur, MoveToSection, &Parms);
    }
    memcpy(reinterpret_cast<void*>(Porteur + OfsLoc), Pos, 3 * sizeof(float));
    ProcessEvent(Porteur, ForceUpdate, ParmsForceUpdate.data());
}

// L'effet de vol joué par le jeu sur le porteur restait là où il avait été allumé (rattaché en relatif, comme aux
// mains) : Possession restait au point de lancer, la boule de Devil's Kiss dans la main de la marionnette. Ses
// systèmes de particules sont donc allumés à part (absolus) et recollés au porteur à chaque image ; le jeu ne joue
// que le son. Sans système trouvé, l'effet du jeu tel quel.
// Effets sans particules : Possession vole sous la forme d'un maillage (XEffectSkeletalMesh), que le jeu montre par
// un acteur à part (XSkeletalMeshEffectActor) posé sur le porteur (Base). Il ne suivait pas le porteur et n'était
// jamais détruit : les fantômes verts restaient au point de lancer. Il est déplacé avec le porteur et détruit avec lui.
std::unordered_map<uintptr_t, bool> ClassesActeurs;  // classe -> dérive de Actor
void ActeursSurPorteur(uintptr_t Porteur, std::vector<uintptr_t>& Sortie)
{
    for (int K = 0, N = NombreObjets(); K < N; ++K)
    {
        const uintptr_t O = ObjetNumero(K);
        if (O && !ClasseSaine(O))
            continue;
        if (!O || (A<unsigned>(O + OfsDrapeaux) & RF_ArchetypeObject))
            continue;
        const uintptr_t C = Classe(O);
        auto I = ClassesActeurs.find(C);
        if (I == ClassesActeurs.end())
            I = ClassesActeurs.emplace(C, EstA(O, "Actor")).first;
        // les cachés sont d'anciens effets, restés posés sur un porteur qui ressert
        if (I->second && LireObjet(O, "Base") == Porteur && !LireBooleen(O, "bDeleteMe") && !LireBooleen(O, "bHidden"))
            Sortie.push_back(O);
    }
}

void AllumerVol(uintptr_t PC, ProjDistant& D, const float* Pos, double Maintenant)
{
    std::vector<uintptr_t> PS;
    const uintptr_t Effet = EffetVisuel(D.ObjGabarit, "FlyingEffect");
    CollecterParticules(Effet, PS);
    for (const uintptr_t S : PS)
        if (const uintptr_t C = AllumerParticules(D.Porteur, S, Pos))
            D.Particules.push_back(C);
    const bool EffetDuJeu = D.Particules.empty();
    JouerEffet(PC, D.Porteur, D.ObjGabarit, EffetDuJeu ? "FlyingEffect" : nullptr, "FlyingEffect");
    if (EffetDuJeu)
        D.ChercherActeursJusque = Maintenant + 0.6;
    static int Notes = 0;
    if (Notes++ < 6 || ReleveToniques())
        Noter("coop: projectiles: flight %s: effect %s, %u systems, %u active\n", Chemin(D.ObjGabarit).c_str(),
              Effet ? Chemin(Effet).c_str() : "none", static_cast<unsigned>(PS.size()), static_cast<unsigned>(D.Particules.size()));
}

// tant que l'acteur de l'effet du jeu n'est pas trouvé : une recherche à chaque image (il apparaît une image après
// l'effet ; cherché tous les dixièmes de seconde, il restait à son point d'apparition puis sautait au projectile)
void ChercherActeursVol(ProjDistant& D, double Maintenant)
{
    if (Maintenant > D.ChercherActeursJusque || !D.Porteur)
        return;
    ActeursSurPorteur(D.Porteur, D.Acteurs);
    if (D.Acteurs.empty())
        return;
    D.ChercherActeursJusque = -1;
    static int Notes = 0;
    if (Notes++ < 4)
        Noter("coop: projectiles: tracking game flight effect (%s)\n", Chemin(D.Acteurs[0]).c_str());
}

// Projectile fini avant que l'acteur de l'effet du jeu soit apparu (Possession lancée contre un mur) : le porteur est
// gardé un peu, et ce qui apparaît dessus est détruit aussitôt.
struct Veille
{
    uintptr_t Porteur;
    double Jusque, Prochaine;
};
std::vector<Veille> Veilles;

void Veiller(double Maintenant)
{
    for (size_t I = 0; I < Veilles.size();)
    {
        Veille& V = Veilles[I];
        if (Maintenant >= V.Prochaine && ObjetToujoursLa(V.Porteur))
        {
            V.Prochaine = Maintenant + 0.1;
            std::vector<uintptr_t> Trouves;
            ActeursSurPorteur(V.Porteur, Trouves);
            static int Notes = 0;
            if (Notes++ < 8)
                Noter("coop: projectiles: watching %s: %u actors\n", Chemin(V.Porteur).c_str(),
                      static_cast<unsigned>(Trouves.size()));
            for (const uintptr_t Ac : Trouves)
                Ranger(Ac, false);
        }
        if (Maintenant >= V.Jusque)
            Veilles.erase(Veilles.begin() + I);
        else
            ++I;
    }
}

// les particules de vol cessent d'émettre là où est le projectile, puis Toniques les efface et les détache (une
// seconde après) ; le porteur reste jusque-là
double EteindreVol(ProjDistant& D, double Maintenant)
{
    if (D.ChercherActeursJusque >= 0 && D.Acteurs.empty() && D.Porteur)
    {
        Veilles.push_back({D.Porteur, Maintenant + 0.6, Maintenant});
        D.ChercherActeursJusque = -1;
        return Maintenant + 0.7;
    }
    const bool Avait = !D.Particules.empty();
    for (const uintptr_t C : D.Particules)
        ParticulesAllumees.push_back({C, Maintenant, false, D.Porteur, true});
    D.Particules.clear();
    for (const uintptr_t Ac : D.Acteurs)
        JeterPorteur(Ac, Maintenant, false);
    D.Acteurs.clear();
    return Avait ? Maintenant + 1.5 : Maintenant;
}

// acteur d'effet : créé d'après le gabarit du lanceur (même classe), puis placé et tourné comme chez lui
void MontrerActeurEffet(uintptr_t PC, ProjDistant& D, const EntreeProjectile& E)
{
    char Rotation[48];
    sprintf_s(Rotation, "%d,%d,%d", E.Rotation[0], E.Rotation[1], E.Rotation[2]);
    if (!D.Porteur)
    {
        char Position[96], Section[16];
        sprintf_s(Position, "%.2f,%.2f,%.2f", E.Position[0], E.Position[1], E.Position[2]);
        sprintf_s(Section, "%d", E.Section);
        const std::string R = Appeler(PC, "Spawn", {Chemin(Classe(D.ObjGabarit)), "None", "None", Position, Rotation,
                                                    Chemin(D.ObjGabarit), "1", Section});
        const size_t I = R.find("\"ReturnValue\":\"");
        D.Porteur = I == std::string::npos ? 0 : Resoudre(R.substr(I + 15, R.find('"', I + 15) - I - 15));
        static int Notes = 0;
        if (Notes++ < 4)
            Noter("coop: projectiles: effect actor %s: %s\n", Chemin(D.ObjGabarit).c_str(),
                  D.Porteur ? Chemin(D.Porteur).c_str() : R.c_str());
        if (!D.Porteur)
        {
            D.Fini = true;  // pas de nouvel essai à chaque image
            return;
        }
        Appeler(D.Porteur, "SetCollision", {"0", "0", "0"});
        // pas de fin propre ici (LifeSpan du gabarit) : il disparaît quand le lanceur le dit
        if (const uintptr_t DV = Decalage(D.Porteur, "LifeSpan"))
            A<float>(D.Porteur + DV) = 0.0f;
        ++EffetsJoues;
    }
    if (!ObjetToujoursLa(D.Porteur) || LireBooleen(D.Porteur, "bDeleteMe"))
    {
        D.Porteur = 0;
        D.Fini = true;
        return;
    }
    if (OfsRot)
    {
        int* R = reinterpret_cast<int*>(D.Porteur + OfsRot);
        for (int K = 0; K < 3; ++K)
            R[K] = E.Rotation[K];
    }
    PlacerPorteur(D.Porteur, E.Position, E.Section);
}

void FinirProjectile(uintptr_t PC, ProjDistant& D, bool Explosion, double Maintenant)
{
    if (D.Fini)
        return;
    D.Fini = true;
    const EntreeProjectile& Ici = D.AfficheValide ? D.Affiche : D.Apres;
    if (D.Genre == GenreActeur)
    {
        JeterPorteur(D.Porteur, Maintenant, false);  // l'acteur du jeu : caché, jamais repris comme porteur
        D.Porteur = 0;
        return;
    }
    if (Explosion && D.ObjGabarit)
        if (const uintptr_t Eclat = CreerPorteur(PC, Ici))
        {
            OrienterPorteur(Eclat, Ici.Normale, Decalage(D.ObjGabarit, "TrapBoltArmedEffect") != 0);
            JouerEffet(PC, Eclat, D.ObjGabarit, "ExplodedEffect", "ExplodedEffect");
            JeterPorteur(Eclat, Maintenant + 6.0);
            if (ReleveToniques())
                Noter("coop: projectiles: %u detonated: %s\n", D.Id, Chemin(D.ObjGabarit).c_str());
        }
    if (D.EtatLance)
        StopperEtats(PC, D.Porteur);
    D.EtatLance = false;
    JeterPorteur(D.Porteur, EteindreVol(D, Maintenant));
    D.Porteur = 0;
}

// Arcs entre pièges de Shock Jockey : le système de particules de TrapBoltConnectedBeamEffect (un faisceau), allumé
// au point d'accroche du premier piège. Son extrémité est un point « fixé par le code » (TargetMethod UserSet) que le
// jeu donne par SetBeamTargetPoint, fonction native absente des scripts : elle est écrite directement dans chaque
// instance d'émetteur (UserSetTargetArray, relevé dans la mémoire du jeu : les 39 émetteurs d'arcs posés par le jeu
// l'avaient au même endroit, et l'arc suit le point qu'on y écrit).
constexpr uintptr_t OfsCiblesFaisceau = 0x210;
struct ArcDistant
{
    uint16_t De, Vers;
    uintptr_t Composant, Porteur;
    bool Vu;
};
std::vector<ArcDistant> ArcsDistants;

// point d'accroche des arcs : TrapConnectionOffset est dans le repère du piège, dont l'axe X entre dans la surface
// (-30 en X : 30 unités au-dessus du sol pour un piège posé par terre, mesuré sur les arcs du jeu)
void AccrocheArc(const ProjDistant& D, float* Sortie)
{
    const uintptr_t DO = Decalage(D.ObjGabarit, "TrapConnectionOffset");
    const float Ecart = DO ? -A<float>(D.ObjGabarit + DO) : 30.0f;
    float N[3] = {0, 0, 1};
    const double L = std::sqrt(double(D.Affiche.Normale[0]) * D.Affiche.Normale[0] + double(D.Affiche.Normale[1]) * D.Affiche.Normale[1] +
                               double(D.Affiche.Normale[2]) * D.Affiche.Normale[2]);
    if (L > 1)
        for (int I = 0; I < 3; ++I)
            N[I] = static_cast<float>(D.Affiche.Normale[I] / L);
    for (int I = 0; I < 3; ++I)
        Sortie[I] = D.Affiche.Position[I] + Ecart * N[I];
}

// le faisceau part selon l'axe X du composant : le jeu le tourne comme le piège, X vers l'intérieur de la surface (vers
// le bas pour un piège au sol) ; tourné vers l'extérieur comme le porteur, l'arc montait vers le ciel avant de revenir
void TournerArc(uintptr_t C, const ProjDistant& D)
{
    const double X = -D.Affiche.Normale[0], Y = -D.Affiche.Normale[1], Z = -D.Affiche.Normale[2], Pi = 3.14159265358979;
    const bool SansNormale = !X && !Y && !Z;
    char Texte[64];
    sprintf_s(Texte, "%d,%d,0", SansNormale ? -16384 : static_cast<int>(atan2(Z, hypot(X, Y)) * 32768 / Pi),
              SansNormale ? 0 : static_cast<int>(atan2(Y, X) * 32768 / Pi));
    MettreBooleen(C, "AbsoluteRotation", true);
    Appeler(C, "SetRotation", {Texte});
}

// écrit l'extrémité de l'arc dans chaque instance d'émetteur ; faux tant que le système n'a pas d'instances
bool ViserArc(uintptr_t C, const float* Cible)
{
    const uintptr_t DI = Decalage(C, "EmitterInstances");
    if (!DI)
        return false;
    const TableauObjets& T = A<TableauObjets>(C + DI);
    const uintptr_t Modele = LireObjet(C, "Template");
    int Visees = 0;
    for (int I = 0; I < T.Num && T.Data; ++I)
    {
        // l'émetteur de l'instance (SpriteTemplate, juste après la table virtuelle) doit être un de ceux du faisceau :
        // un composant du réservoir peut garder des instances d'un autre système, plus petites
        const uintptr_t Instance = T.Data[I];
        const uintptr_t Emetteur = Instance ? A<uintptr_t>(Instance + 4) : 0;
        if (!Emetteur || !Modele || !ObjetToujoursLa(Emetteur) || A<uintptr_t>(Emetteur + OfsOuter) != Modele)
            continue;
        TableauFlottants& Cibles = A<TableauFlottants>(Instance + OfsCiblesFaisceau);
        if (Cibles.Num < 0 || Cibles.Max < Cibles.Num || Cibles.Max > 64)
            continue;  // pas la disposition attendue : on n'écrit rien
        if (Cibles.Max < 1)
        {
            void* Neuf = ReallocMoteur(Cibles.Data, 4 * 3 * sizeof(float), 8);
            if (!Neuf)
                continue;
            Cibles.Data = static_cast<float*>(Neuf);
            Cibles.Max = 4;
        }
        Cibles.Num = (std::max)(Cibles.Num, 1);
        // toutes les cases, même au-delà de Num : avec une seule remplie, des arcs partaient au hasard (cases neuves)
        for (int K = 0; K < Cibles.Max; ++K)
            memcpy(Cibles.Data + 3 * K, Cible, 3 * sizeof(float));
        ++Visees;
    }
    return Visees > 0;
}

void EteindreArc(ArcDistant& A_, double Maintenant)
{
    if (A_.Composant)
        ParticulesAllumees.push_back({A_.Composant, Maintenant, false, A_.Porteur, true});
    A_.Composant = 0;
}

void MontrerArcs(double Maintenant)
{
    for (ArcDistant& A_ : ArcsDistants)
        A_.Vu = false;
    auto Pose = [](const ProjDistant& D) {
        return !D.Fini && D.Porteur && D.ObjGabarit && D.AfficheValide && D.Affiche.Etat == ProjPose && D.EtatJoue == ProjPose;
    };
    for (const ProjDistant& D : ProjDistants)
    {
        if (!Pose(D))
            continue;
        for (const uint16_t L : D.Affiche.Liens)
        {
            const ProjDistant* F = nullptr;
            for (const ProjDistant& X : ProjDistants)
                if (L && X.Id == L && Pose(X))
                    F = &X;
            if (!F)
                continue;
            ArcDistant* Arc = nullptr;
            for (ArcDistant& A_ : ArcsDistants)
                if (A_.De == D.Id && A_.Vers == L)
                    Arc = &A_;
            if (!Arc)
            {
                std::vector<uintptr_t> PS;
                CollecterParticules(EffetVisuel(D.ObjGabarit, "TrapBoltConnectedBeamEffect"), PS);
                float Depart[3];
                AccrocheArc(D, Depart);
                const uintptr_t C = PS.empty() ? 0 : AllumerParticules(D.Porteur, PS[0], Depart);
                if (C)
                    TournerArc(C, D);
                ArcsDistants.push_back({D.Id, L, C, D.Porteur, false});
                Arc = &ArcsDistants.back();
                static int Notes = 0;
                if (Notes++ < 4 || ReleveToniques())
                    Noter("coop: projectiles: trap arc %u -> %u: %s, from %.0f %.0f %.0f\n", D.Id, L, C ? Chemin(C).c_str() : "pas de faisceau",
                          Depart[0], Depart[1], Depart[2]);
            }
            Arc->Vu = true;
            if (Arc->Composant && ObjetToujoursLa(Arc->Composant))
            {
                float Cible[3];
                AccrocheArc(*F, Cible);
                const bool Vise = ViserArc(Arc->Composant, Cible);
                static int Notes = 0;
                if (Notes < 4 && Vise && (Notes++, true))
                    Noter("coop: projectiles: trap arc %u -> %u to %.0f %.0f %.0f\n", D.Id, L, Cible[0], Cible[1], Cible[2]);
            }
        }
    }
    for (size_t I = 0; I < ArcsDistants.size();)
        if (!ArcsDistants[I].Vu)
        {
            EteindreArc(ArcsDistants[I], Maintenant);
            ArcsDistants.erase(ArcsDistants.begin() + I);
        }
        else
            ++I;
}

void TraiterProjectiles(const void* Donnees, int N, double Maintenant)
{
    const auto& P = *static_cast<const PaquetProjectiles*>(Donnees);
    if (N < static_cast<int>(offsetof(PaquetProjectiles, E)) || P.Version != VersionPaquet || P.Nombre > MaxProjectiles ||
        N < static_cast<int>(offsetof(PaquetProjectiles, E) + P.Nombre * sizeof(EntreeProjectile)))
        return;
    if (Partenaire >= 0 && static_cast<int>(P.Copie) != Partenaire)
        return;
    if (P.Monde != Empreinte(NomDuMonde()))
        return;
    for (int K = 0; K < P.Nombre; ++K)
    {
        const EntreeProjectile& E = P.E[K];
        if (!PositionSaine(E.Position) || (E.Section != 0 && !MatriceSection(E.Section)))
            continue;  // section inconnue ici : MoveToFloatingSection planterait
        ProjDistant* D = nullptr;
        for (ProjDistant& X : ProjDistants)
            if (X.Id == E.Id)
                D = &X;
        // perdu (paquets manquants plus d'une seconde) puis de nouveau là : on le recrée (un piège posé disparaissait)
        if (D && D->Perdu && E.Etat != ProjFini)
        {
            ProjDistants.erase(ProjDistants.begin() + (D - ProjDistants.data()));
            D = nullptr;
        }
        if (!D)
        {
            // déjà fini à son premier paquet (Possession guidée qui touche aussitôt, projectile parti et arrivé entre deux
            // envois) : gardé quand même, pour que son explosion soit jouée ici (avant le 2026-11-11 : rien du tout)
            if (E.Etat == ProjFini && E.Genre == GenreActeur)
                continue;
            ProjDistants.push_back({E.Id, E.Genre, E.Gabarit, 0, 0, 255, E, E, Maintenant, Maintenant, false});
            ProjDistants.back().RebondsVus = E.Rebonds;
            ProjDistants.back().Trajet.push_back({P.TempsMs / 1000.0, E});
            ++ProjectilesVus;
            continue;
        }
        if (D->Trajet.empty() || P.TempsMs / 1000.0 > D->Trajet.back().first)
        {
            D->Trajet.push_back({P.TempsMs / 1000.0, E});
            while (D->Trajet.size() > 90)
                D->Trajet.pop_front();
        }
        D->Avant = D->Apres;
        D->HeureAvant = D->HeureApres;
        if (E.Etat != ProjFini)
        {
            D->Apres = E;
            D->HeureApres = Maintenant;
        }
        else
            D->Apres.Etat = ProjFini;
    }
}

// à chaque image : porteurs créés, déplacés (extrapolés d'un dixième de seconde au plus), effets selon l'état
// D.Affiche = état du projectile à l'instant affiché (celui de la marionnette : horloge de l'envoyeur, moins la marge
// du tampon de gigue), position interpolée entre les deux points datés qui l'encadrent ; au-delà du dernier point, le
// vol est prolongé au plus 0,1 s. Faux tant que le premier point n'est pas atteint.
bool InstantAffiche(ProjDistant& D, double Maintenant)
{
    if (D.Trajet.empty())
        return false;
    // en attente de l'acteur de l'effet de vol : l'instant affiché ne bouge pas
    if (D.AfficheValide && D.ChercherActeursJusque >= 0 && D.Acteurs.empty() && D.Retard < 0.2)
        D.Retard += (std::min)(Maintenant - D.DerniereImage, 0.05);
    D.DerniereImage = Maintenant;
    const double Cible = Maintenant - EcartHorloge - MargeAffichage - D.Retard;
    if (Cible < D.Trajet.front().first && !D.AfficheValide)
        return false;
    size_t K = 0;
    while (K + 1 < D.Trajet.size() && D.Trajet[K + 1].first <= Cible)
        ++K;
    const auto& [T0, E0] = D.Trajet[K];
    D.Affiche = E0;
    if (E0.Etat != ProjVol)
    {
        D.AfficheValide = true;
        return true;
    }
    const std::pair<double, EntreeProjectile>* A = nullptr;  // second point : suivant, ou précédent pour prolonger
    double T = 0;
    if (K + 1 < D.Trajet.size())
    {
        A = &D.Trajet[K + 1];
        T = std::clamp((Cible - T0) / (A->first - T0), 0.0, 1.0);
    }
    else if (K > 0)
    {
        A = &D.Trajet[K - 1];
        T = -(std::min)(Cible - T0, 0.1) / (T0 - A->first);
    }
    if (A && A->second.Section == E0.Section && A->first != T0)
    {
        T = std::clamp(T, -3.0, 1.0);
        for (int I = 0; I < 3; ++I)
            D.Affiche.Position[I] = static_cast<float>(E0.Position[I] + (A->second.Position[I] - E0.Position[I]) * T);
    }
    D.AfficheValide = true;
    return true;
}

// porteurs à ranger, acteurs d'effet à guetter : aussi quand le partenaire n'est pas affiché (voir PurgerPartenaire)
void Entretenir(double Maintenant)
{
    Veiller(Maintenant);
    for (size_t I = 0; I < PorteursAJeter.size();)
        if (Maintenant >= PorteursAJeter[I].Quand)
        {
            Ranger(PorteursAJeter[I].Porteur, PorteursAJeter[I].Reutiliser);
            PorteursAJeter.erase(PorteursAJeter.begin() + I);
        }
        else
            ++I;
}

void MontrerProjectiles(uintptr_t PC, double Maintenant)
{
    Entretenir(Maintenant);
    for (ProjDistant& D : ProjDistants)
    {
        if (D.Fini)
            continue;
        if (Maintenant - D.HeureApres > 1.0)  // plus de nouvelles : partenaire parti, paquets perdus
        {
            FinirProjectile(PC, D, false, Maintenant);
            D.Perdu = true;
            continue;
        }
        if (!InstantAffiche(D, Maintenant))
            continue;  // pas encore à l'écran (retard de la marionnette)
        const EntreeProjectile& E = D.Affiche;
        const float* Pos = E.Position;
        if (!D.ObjGabarit)
        {
            D.ObjGabarit = TrouverGabaritProjectile(D.Gabarit, Maintenant);
            if (!D.ObjGabarit && E.Etat != ProjFini)
                continue;
            if (D.ObjGabarit && ReleveToniques())
                Noter("coop: projectiles: received %u: %s (%s)\n", D.Id, Chemin(D.ObjGabarit).c_str(),
                      D.Genre == GenreActeur ? "acteur" : "projectile");
        }
        if (E.Etat == ProjFini)  // gabarit cherché d'abord : l'explosion en a besoin (FinirProjectile)
        {
            FinirProjectile(PC, D, true, Maintenant);
            continue;
        }
        if (D.Genre == GenreActeur)
        {
            MontrerActeurEffet(PC, D, E);
            continue;
        }
        if (!D.Porteur)
        {
            D.Porteur = CreerPorteur(PC, E, D.ObjGabarit);
            if (!D.Porteur)
                continue;
        }
        PlacerPorteur(D.Porteur, Pos, E.Section);
        for (const uintptr_t C : D.Particules)
            if (ObjetToujoursLa(C))
                PlacerParticules(C, Pos);
        ChercherActeursVol(D, Maintenant);
        for (const uintptr_t Ac : D.Acteurs)
            if (ObjetToujoursLa(Ac))
                PlacerPorteur(Ac, Pos, E.Section);
        // rebond : flammes et brûlure (Devil's Kiss), sur un porteur à part tourné vers la surface
        if (E.Rebonds != D.RebondsVus)
        {
            D.RebondsVus = E.Rebonds;
            if (const uintptr_t Eclat = CreerPorteur(PC, E))
            {
                OrienterPorteur(Eclat, E.Normale);
                JouerEffet(PC, Eclat, D.ObjGabarit, "BouncedEffect", "BouncedEffect");
                JeterPorteur(Eclat, Maintenant + 4.0);
            }
        }
        if (D.EtatJoue != E.Etat)
        {
            if (E.Etat == ProjVol)
            {
                if (D.EtatLance)
                    StopperEtats(PC, D.Porteur);
                D.EtatLance = false;
                AllumerVol(PC, D, Pos, Maintenant);
            }
            else
            {
                if (D.EtatJoue == ProjVol)
                {
                    // l'effet de vol est attaché au porteur : un porteur neuf pour l'état posé
                    JeterPorteur(D.Porteur, EteindreVol(D, Maintenant));
                    D.Porteur = CreerPorteur(PC, E, D.ObjGabarit);
                    if (!D.Porteur)
                        continue;
                    PlacerPorteur(D.Porteur, Pos, E.Section);
                }
                OrienterPorteur(D.Porteur, E.Normale, Decalage(D.ObjGabarit, "TrapBoltArmedEffect") != 0);
                JouerEffet(PC, D.Porteur, D.ObjGabarit, "StuckEffect", "StuckEffect");
                D.EtatLance = JouerEffet(PC, D.Porteur, D.ObjGabarit, "StuckStateEffect", "StuckStateEffect", true, IdEtatPose);
                // piège de Shock Jockey : effet « armé » en boucle (pas de StuckStateEffect)
                if (Decalage(D.ObjGabarit, "TrapBoltArmedEffect"))
                    D.EtatLance = JouerEffet(PC, D.Porteur, D.ObjGabarit, "TrapBoltArmedEffect", "TrapBoltArmedEffect", true,
                                             IdEtatArme) || D.EtatLance;
                static int Notes = 0;
                if (Notes++ < 6 || ReleveToniques())
                    Noter("coop: projectiles: placed %s, state fx %s\n", Chemin(D.ObjGabarit).c_str(), D.EtatLance ? "applied" : "refused");
            }
            D.EtatJoue = E.Etat;
        }
    }
    MontrerArcs(Maintenant);
    ProjDistants.erase(std::remove_if(ProjDistants.begin(), ProjDistants.end(),
                                      [&](const ProjDistant& D) { return D.Fini && Maintenant - D.HeureApres > 3.0; }),
                       ProjDistants.end());
}

// --- effets de zone des toniques -----------------------------------------------------------------------------
// Les toniques sans projectile se voient surtout par des systèmes de particules que le jeu allume dans le monde
// (réservoir XEmitterPool) : onde de Bucking Bronco (éclats de bois le long du sol, RollingHit_*), jet d'Undertow
// (UT_Push_par), tourbillon de Return to Sender. Dans les 2 s qui suivent un lancer, le lanceur relève les composants
// du réservoir nouvellement actifs et envoie, pour chacun, modèle, position, rotation, échelle et fin ; le partenaire
// allume le même système au même endroit et l'éteint quand le lanceur l'a fini. Écartés : ceux de la vue à la première
// personne (main, écran), ceux près d'un projectile (déjà rejoués par les paquets de projectiles) et ceux près de ce
// qu'on montre du partenaire (marionnette, projectiles, effets de zone rejoués ici : pas d'écho).
// Même chose dans la demi-seconde qui suit un tir : les impacts de balles (étincelles, échardes, fumée, selon la
// matière touchée, un par plomb du fusil à pompe : SG_Hitspang_WoodA sur un plancher, tourné selon sa normale). Hors
// d'un lancer, ce qui naît à moins de 250 unités des yeux (éclair et douilles de l'arme vue à la première personne) et
// les traçantes sont écartés.
constexpr double FenetreTir = 0.5;
enum GenreEclat : uint8_t
{
    EclatMonde = 0,
    EclatMain = 1,   // né près des yeux du lanceur (effet de la main, vu à la première personne) : à la main de la marionnette
    EclatBalle = 2,  // impact de balle : avec le son d'impact de l'arme du partenaire
    EclatTrou = 3,   // trou de balle (décalque) : Modele est l'empreinte de son matériau
};
constexpr uint32_t MagiqueEclats = 0x5A434942;  // « BICZ »
constexpr int MaxEclats = 30;  // sous les 1 022 octets des paquets non fiables de Steam
#pragma pack(push, 1)
struct EntreeEclat
{
    uint16_t Id;
    uint32_t Modele;  // empreinte du chemin du ParticleSystem
    float Position[3];
    int16_t Rotation[3];
    float Echelle;    // trou de balle : largeur (et hauteur)
    uint8_t Fini;
    uint8_t Genre;    // GenreEclat
    int16_t Tour;     // trou de balle : rotation du décalque autour de son axe (65536 pour un tour)
};
struct PaquetEclats
{
    uint32_t Magique;
    uint32_t Version;
    uint32_t Copie;
    uint32_t Monde;
    uint16_t Nombre;
    EntreeEclat E[MaxEclats];
};
#pragma pack(pop)
static_assert(sizeof(PaquetEclats) <= TailleMaxPaquet, "paquet d'effets de zone trop grand pour le tampon");

struct EclatLocal
{
    uintptr_t C, Modele;  // C : composant du réservoir, 0 pour un trou de balle
    EntreeEclat E;
    double FinDepuis;
    double Debut;
};
std::vector<EclatLocal> EclatsLocaux;
std::vector<uintptr_t> ComposantsEcartes;  // vus et écartés, tant qu'ils restent actifs
uint16_t ProchainIdEclat = 1;
double DernierEnvoiEclats = 0;

struct EclatDistant
{
    uint16_t Id;
    EntreeEclat E;
    uintptr_t Composant, Porteur;
    double DernierVu;
    bool Allume, Fini;
    uintptr_t Eclair;  // impact d'éclair de Shock Jockey : faisceau de la main de la marionnette jusqu'ici
    double FinEclair;
};
std::vector<EclatDistant> EclatsDistants;
std::unordered_map<uint32_t, uintptr_t> ModelesParticules;
uintptr_t MondeScan = 0;
double DernierScanRessources = -1e9;
std::unordered_map<uintptr_t, uint8_t> ClassesScan;

bool Proches(const float* A_, const float* B, float D)
{
    const float X = A_[0] - B[0], Y = A_[1] - B[1], Z = A_[2] - B[2];
    return X * X + Y * Y + Z * Z < D * D;
}

// près de ce que ce jeu montre déjà : projectiles (les nôtres et ceux du partenaire), marionnette, effets rejoués
bool DejaMontre(const float* P)
{
    for (const ProjLocal& L : ProjLocaux)
        if (L.Dernier.Id && Proches(P, L.Dernier.Position, 150))
            return true;
    for (const ProjDistant& D : ProjDistants)
        if (D.AfficheValide && Proches(P, D.Affiche.Position, 150))
            return true;
    for (const EclatDistant& D : EclatsDistants)
        if (Proches(P, D.E.Position, 60))
            return true;
    const float* M = PositionMarionnette();
    return M && Proches(P, M, 90);  // effets des mains de la marionnette ; pas plus : le jet d'Undertow du lanceur, lancé vers elle, était écarté
}

// Trous de balle : décalques que le gestionnaire du jeu vient de poser (DecalManager.ActiveDecals : composant et durée
// restante). Le matériau posé est une instance temporaire (MaterialInstanceTimeVarying, pour l'effacement) : on envoie
// le matériau fixe d'où elle descend, par ex. FX_Wood.FX_Wood_Bullet_Decal_B_matIn. Relevés à chaque image pour connaître ceux d'avant ;
// envoyés seulement dans la fenêtre d'un tir (pas ceux des ennemis).
void ReleverTrous(const float* Lanceur, double Maintenant, bool Envoyer)
{
    const uintptr_t WI = WorldInfo();
    const uintptr_t G = WI ? LireObjet(WI, "MyDecalManager") : 0;
    const uintptr_t P = G ? Champ(Classe(G), "ActiveDecals") : 0;
    const uintptr_t Inner = P ? A<uintptr_t>(P + OfsInner) : 0;
    const uintptr_t S = Inner ? A<uintptr_t>(Inner + OfsInner) : 0;
    const uintptr_t PD = S ? Champ(S, "Decal") : 0;
    if (!PD)
        return;
    const TableauObjets& T = A<TableauObjets>(G + A<int>(P + OfsOffset));
    const int Taille = A<int>(Inner + OfsElementSize);
    static std::unordered_map<uintptr_t, uint64_t> Vus;  // composant -> sa position (un composant du réservoir ressert)
    for (int I = 0; I < T.Num && T.Data && Taille > 0; ++I)
    {
        const uintptr_t C = A<uintptr_t>(reinterpret_cast<uintptr_t>(T.Data) + I * Taille + A<int>(PD + OfsOffset));
        const uintptr_t DL = C ? Decalage(C, "HitLocation") : 0;
        if (!DL)
            continue;
        const float* Ici = reinterpret_cast<const float*>(C + DL);
        const uint64_t Cle = (static_cast<uint64_t>(A<uint32_t>(C + DL)) << 32) ^ A<uint32_t>(C + DL + 4) ^
                             (static_cast<uint64_t>(A<uint32_t>(C + DL + 8)) << 16);
        uint64_t& Vu = Vus[C];
        if (Vu == Cle)
            continue;
        Vu = Cle;
        if (!Envoyer || EclatsLocaux.size() >= static_cast<size_t>(MaxEclats) || !Proches(Ici, Lanceur, 3500))
            continue;
        // instance temporaire, puis son modèle (FX_Wood_Bullet_Decal_B_matIn_FADE, à fondu lui aussi : posé tel quel
        // ailleurs, il reste invisible), jusqu'au matériau fixe (FX_Wood_Bullet_Decal_B_matIn)
        uintptr_t Materiau = LireObjet(C, "DecalMaterial");
        for (int Tour = 0; Tour < 3 && Materiau && EstA(Materiau, "MaterialInstanceTimeVarying"); ++Tour)
            Materiau = LireObjet(Materiau, "Parent");
        const uintptr_t DO = Decalage(C, "Orientation"), DW = Decalage(C, "Width"), DR = Decalage(C, "DecalRotation");
        if (!Materiau || !DO || !DW)
            continue;
        EclatLocal L{0, Materiau, {}, -1, Maintenant};
        L.E.Id = ProchainIdEclat++;
        if (!ProchainIdEclat)
            ProchainIdEclat = 1;
        L.E.Modele = Empreinte(Chemin(Materiau));
        memcpy(L.E.Position, Ici, sizeof(L.E.Position));
        for (int K = 0; K < 3; ++K)
            L.E.Rotation[K] = static_cast<int16_t>(A<int32_t>(C + DO + 4 * K));
        L.E.Echelle = A<float>(C + DW);
        L.E.Tour = DR ? static_cast<int16_t>(std::lround(A<float>(C + DR) * 65536.0 / 360.0)) : 0;
        L.E.Genre = EclatTrou;
        EclatsLocaux.push_back(L);
        static int Notes = 0;
        if (Notes++ < 4)
            Noter("coop: bullet decal %s sent (%.0f %.0f %.0f)\n", Chemin(Materiau).c_str(), Ici[0], Ici[1], Ici[2]);
    }
}

void SuivreEclatsLocaux(uintptr_t Pion, double Maintenant)
{
    static uint16_t LancersVus = 0;
    static double DernierLancer = -10;
    if (LancersLocaux != LancersVus)
    {
        LancersVus = LancersLocaux;
        DernierLancer = Maintenant;
    }
    static uint16_t TirsVusIci = 0;
    static double DernierTir = -10;
    if (TirsLocaux != TirsVusIci)
    {
        TirsVusIci = TirsLocaux;
        DernierTir = Maintenant;
    }
    const uintptr_t WI = WorldInfo();
    const uintptr_t Reservoir = WI ? LireObjet(WI, "MyEmitterPool") : 0;
    const uintptr_t DA = Reservoir ? Decalage(Reservoir, "ActiveComponents") : 0;
    if (!DA)
        return;
    const TableauObjets& T = A<TableauObjets>(Reservoir + DA);
    auto Actif = [&](uintptr_t C) {
        for (int I = 0; I < T.Num && T.Data; ++I)
            if (T.Data[I] == C)
                return true;
        return false;
    };
    // fin : sorti du réservoir actif, éteint, ou repris pour un autre système
    for (EclatLocal& L : EclatsLocaux)
        if (L.FinDepuis < 0 && (L.C ? !Actif(L.C) || !LireBooleen(L.C, "bIsActive") || LireObjet(L.C, "Template") != L.Modele
                                    : Maintenant - L.Debut > 0.3))  // trou de balle : envoyé quelques fois, rien à suivre
        {
            L.FinDepuis = Maintenant;
            L.E.Fini = 1;
        }
    EclatsLocaux.erase(std::remove_if(EclatsLocaux.begin(), EclatsLocaux.end(),
                                      [&](const EclatLocal& L) { return L.FinDepuis >= 0 && Maintenant - L.FinDepuis > 0.5; }),
                       EclatsLocaux.end());
    ComposantsEcartes.erase(std::remove_if(ComposantsEcartes.begin(), ComposantsEcartes.end(),
                                           [&](uintptr_t C) { return !Actif(C); }),
                            ComposantsEcartes.end());
    const bool ApresLancer = Maintenant - DernierLancer <= 2.0;
    const uintptr_t DL = Decalage(Pion, "XPrivateLocalLocation");
    if (DL)
        ReleverTrous(reinterpret_cast<const float*>(Pion + DL), Maintenant, Maintenant - DernierTir <= FenetreTir);
    if ((!ApresLancer && Maintenant - DernierTir > FenetreTir) || !DL)
        return;
    float Yeux[3];
    memcpy(Yeux, reinterpret_cast<const void*>(Pion + DL), sizeof(Yeux));
    Yeux[2] += 60;
    for (int I = 0; I < T.Num && T.Data; ++I)
    {
        const uintptr_t C = T.Data[I];
        if (!C || std::find(ComposantsEcartes.begin(), ComposantsEcartes.end(), C) != ComposantsEcartes.end())
            continue;
        bool Suivi = false;
        for (const EclatLocal& L : EclatsLocaux)
            Suivi = Suivi || (L.C == C && L.FinDepuis < 0);
        if (Suivi)
            continue;
        if (EclatsLocaux.size() >= static_cast<size_t>(MaxEclats))
            break;
        const uintptr_t Modele = LireObjet(C, "Template");
        const uintptr_t DP = Decalage(C, "Translation"), DR = Decalage(C, "Rotation"), DE = Decalage(C, "Scale");
        bool Garder = Modele && DP && DR && LireObjet(C, "Owner") == Reservoir && LireBooleen(C, "bIsActive") &&
                      LireBooleen(C, "AbsoluteTranslation");
        const std::string Nom_ = Modele ? Chemin(Modele) : "";
        for (const char* Mot : {"_FP", "Hand", "fidget", "Screen", "EQUIP"})
            Garder = Garder && Nom_.find(Mot) == std::string::npos;
        const float* Ici = Garder ? reinterpret_cast<const float*>(C + DP) : nullptr;
        Garder = Garder && !DejaMontre(Ici);
        // autour du lanceur seulement (l'effet d'une fiole ramassée plus loin partait aussi) ; un tir porte plus loin
        Garder = Garder && Proches(Ici, reinterpret_cast<const float*>(Pion + DL), ApresLancer ? 2000.0f : 3500.0f);
        if (Garder && !ApresLancer)
        {
            Garder = !Proches(Ici, Yeux, 250);
            for (const char* Mot : {"Muzzle", "Tracer", "Shell"})
                Garder = Garder && Nom_.find(Mot) == std::string::npos;
        }
        if (!Garder)
        {
            ComposantsEcartes.push_back(C);
            continue;
        }
        EclatLocal L{C, Modele, {}, -1, Maintenant};
        L.E.Id = ProchainIdEclat++;
        if (!ProchainIdEclat)
            ProchainIdEclat = 1;
        L.E.Modele = Empreinte(Nom_);
        memcpy(L.E.Position, reinterpret_cast<const void*>(C + DP), sizeof(L.E.Position));
        for (int K = 0; K < 3; ++K)
            L.E.Rotation[K] = static_cast<int16_t>(A<int32_t>(C + DR + 4 * K));
        L.E.Echelle = DE ? A<float>(C + DE) : 1.0f;
        L.E.Genre = !ApresLancer ? EclatBalle : (Proches(L.E.Position, Yeux, 100) ? EclatMain : EclatMonde);
        EclatsLocaux.push_back(L);
        static int Notes = 0;
        if (Notes++ < 12 || ReleveToniques())
            Noter("coop: area fx: %s sent (%.0f %.0f %.0f)\n", Nom_.c_str(), L.E.Position[0], L.E.Position[1],
                  L.E.Position[2]);
    }
}

void EnvoyerEclats(double Maintenant)
{
    if (EclatsLocaux.empty() || Maintenant - DernierEnvoiEclats < 1.0 / 15.0)
        return;
    DernierEnvoiEclats = Maintenant;
    PaquetEclats P{MagiqueEclats, VersionPaquet, static_cast<uint32_t>(Moi), Empreinte(NomDuMonde()), 0, {}};
    for (const EclatLocal& L : EclatsLocaux)
        if (P.Nombre < MaxEclats)
            P.E[P.Nombre++] = L.E;
    EnvoyerOctets(&P, static_cast<int>(offsetof(PaquetEclats, E) + P.Nombre * sizeof(EntreeEclat)));
}

void TraiterEclats(const void* Donnees, int N, double Maintenant)
{
    const auto& P = *static_cast<const PaquetEclats*>(Donnees);
    if (N < static_cast<int>(offsetof(PaquetEclats, E)) || P.Version != VersionPaquet || P.Nombre > MaxEclats ||
        N < static_cast<int>(offsetof(PaquetEclats, E) + P.Nombre * sizeof(EntreeEclat)))
        return;
    if ((Partenaire >= 0 && static_cast<int>(P.Copie) != Partenaire) || P.Monde != Empreinte(NomDuMonde()))
        return;
    for (int K = 0; K < P.Nombre; ++K)
    {
        const EntreeEclat& E = P.E[K];
        if (!PositionSaine(E.Position) || !std::isfinite(E.Echelle) || E.Echelle < 0 || E.Echelle > 1000)
            continue;
        EclatDistant* D = nullptr;
        for (EclatDistant& X : EclatsDistants)
            if (X.Id == E.Id)
                D = &X;
        if (!D)
        {
            if (!E.Fini)
                EclatsDistants.push_back({E.Id, E, 0, 0, Maintenant, false, false, 0, 0});
            continue;
        }
        D->DernierVu = Maintenant;
        D->Fini = D->Fini || E.Fini;
    }
}

uintptr_t TrouverModeleParticules(uint32_t E, double Maintenant)
{
    return ChercherRessource(ModelesParticules, E, Maintenant,
                             [](uintptr_t O) { return Nom(Classe(O)) == "ParticleSystem"; });
}

// Lancer bref de Shock Jockey : chez le lanceur, l'éclair est fait de traînées (StEMuzzleFlash) nées dans sa main
// en vue à la première personne et étirées jusqu'au mur ; rejouées à la main de la marionnette, elles restaient
// courtes, à hauteur de hanche. Le partenaire trace donc le faisceau du tonique (StEBeamNoLoop, extrémité fixée par le
// code comme les arcs entre pièges) de la main de la marionnette au point d'impact reçu.
constexpr double DureeEclair = 0.35;

bool EstImpactEclair(uintptr_t Modele)
{
    const std::string N = Chemin(Modele);
    return N.find("ElectroBolt") != std::string::npos && N.find("Hit") != std::string::npos;
}

// axe X du composant de la main vers l'impact
void TournerEclair(uintptr_t C, const float* De, const float* Vers)
{
    const double X = Vers[0] - De[0], Y = Vers[1] - De[1], Z = Vers[2] - De[2], Pi = 3.14159265358979;
    char Texte[64];
    sprintf_s(Texte, "%d,%d,0", static_cast<int>(atan2(Z, hypot(X, Y)) * 32768 / Pi), static_cast<int>(atan2(Y, X) * 32768 / Pi));
    MettreBooleen(C, "AbsoluteRotation", true);
    Appeler(C, "SetRotation", {Texte});
}

void AllumerEclair(EclatDistant& D, double Maintenant)
{
    if (!ActeurMainGauche || !OfsLoc || !D.Porteur)
        return;
    static const uint32_t Faisceau = Empreinte("FX_VoltSwarm.StEBeamNoLoop_par");
    const uintptr_t Modele = TrouverModeleParticules(Faisceau, Maintenant);
    const float* Main = reinterpret_cast<const float*>(ActeurMainGauche + OfsLoc);
    D.Eclair = Modele ? AllumerParticules(D.Porteur, Modele, Main) : 0;
    D.FinEclair = Maintenant + DureeEclair;
    if (D.Eclair)
        TournerEclair(D.Eclair, Main, D.E.Position);
    static int Notes = 0;
    if (Notes++ < 4 || ReleveToniques())
        Noter("coop: area fx: arc to %.0f %.0f %.0f (%s)\n", D.E.Position[0], D.E.Position[1], D.E.Position[2],
              D.Eclair ? "ok" : "failed");
}

// recollé à la main et visé à chaque image : les instances d'émetteur n'existent qu'après la première mise à jour
void SuivreEclair(EclatDistant& D, double Maintenant, bool Arreter)
{
    if (!D.Eclair)
        return;
    if (Arreter || Maintenant >= D.FinEclair || !ObjetToujoursLa(D.Eclair) || !ActeurMainGauche || !OfsLoc)
    {
        if (ObjetToujoursLa(D.Eclair))
            ParticulesAllumees.push_back({D.Eclair, Maintenant, false, D.Porteur, true});
        D.Eclair = 0;
        return;
    }
    const float* Main = reinterpret_cast<const float*>(ActeurMainGauche + OfsLoc);
    PlacerParticules(D.Eclair, Main);
    TournerEclair(D.Eclair, Main, D.E.Position);
    ViserArc(D.Eclair, D.E.Position);
}

// --- trous et son des balles du partenaire ----------------------------------------------------------------------
// Son d'impact : celui du type de dégâts de l'arme du partenaire (premier Effects[].HitEffect de son XDamageType, par
// ex. Arc_Weapon_Common_SFX.BulletHitEffect), joué sur le porteur de chaque impact de balle relayé (au plus un toutes
// les 60 ms : la mitrailleuse allume plusieurs systèmes par impact).
// Trous de balle : le gestionnaire de décalques du jeu (WorldInfo.MyDecalManager) prête un composant
// (GetPooledComponent) ; SpawnDecal et SpawnPooledComponent ne le règlent pas (le code natif des effets le fait), d'où
// SetDecalParameters puis AttachComponent, avec les réglages relevés sur ceux du jeu (épaisseur 25, distance
// d'affichage 3 000, fondu sur la pente 89,5 à 180°). Rendus au gestionnaire (DecalFinished) après DureeTrou, ou
// quand il y en a plus de MaxTrous.
std::unordered_map<uint32_t, uintptr_t> GabaritsArmes;

uintptr_t TrouverGabaritArme(uint32_t E, double Maintenant)
{
    return ChercherRessource(GabaritsArmes, E, Maintenant, [](uintptr_t O) { return EstA(O, "XWeapon"); });
}

// son d'impact du type de dégâts du premier mode de tir de l'arme
uintptr_t SonImpact(uintptr_t Arme)
{
    int OV = 0, OS = 0;
    const uintptr_t PF = Champ(Classe(Arme), "FireMode");
    const uintptr_t SF = PF ? A<uintptr_t>(PF + OfsInner) : 0;
    const uintptr_t PT = SF ? Champ(SF, "DamageType") : 0;
    if (!PT || !DecalagesEffet(OV, OS))
        return 0;
    const uintptr_t DT = A<uintptr_t>(Arme + A<int>(PF + OfsOffset) + A<int>(PT + OfsOffset));
    const uintptr_t PE = DT ? Champ(Classe(DT), "Effects") : 0;
    const uintptr_t Inner = PE ? A<uintptr_t>(PE + OfsInner) : 0;
    const uintptr_t SE = Inner ? A<uintptr_t>(Inner + OfsInner) : 0;
    const uintptr_t PH = SE ? Champ(SE, "HitEffect") : 0;
    if (!PH)
        return 0;
    const TableauObjets& T = A<TableauObjets>(DT + A<int>(PE + OfsOffset));
    if (T.Num <= 0 || !T.Data)
        return 0;
    return A<uintptr_t>(reinterpret_cast<uintptr_t>(T.Data) + A<int>(PH + OfsOffset) + OS);
}

void JouerSonImpact(uintptr_t PC, uintptr_t Porteur, double Maintenant)
{
    static double Dernier = -1;
    if (!Porteur || Maintenant - Dernier < 0.06 || !Apres.P.ArmeGabarit)
        return;
    const uintptr_t Gab = TrouverGabaritArme(Apres.P.ArmeGabarit, Maintenant);
    const uintptr_t Son = Gab ? SonImpact(Gab) : 0;
    if (!Son)
        return;
    Dernier = Maintenant;
    JouerEffetObjets(PC, Porteur, 0, Son);
}

// appel de script avec des paramètres posés par nom (composants compris, que Appeler ne sait pas écrire) ; rend le
// tampon des paramètres (valeur de retour comprise), vide si la fonction manque ou si le jeu a levé une exception
struct Parametres
{
    uintptr_t Fn;
    std::vector<unsigned char> Octets;
    void Mettre(const char* Nom_, const void* V, size_t N)
    {
        if (const uintptr_t P = Champ(Fn, Nom_))
            memcpy(Octets.data() + A<int>(P + OfsOffset), V, N);
    }
    void Booleen(const char* Nom_, bool V)
    {
        if (const uintptr_t P = Champ(Fn, Nom_))
        {
            unsigned& Mot = *reinterpret_cast<unsigned*>(Octets.data() + A<int>(P + OfsOffset));
            Mot = V ? (Mot | A<unsigned>(P + OfsInner)) : (Mot & ~A<unsigned>(P + OfsInner));
        }
    }
    uintptr_t Objet(const char* Nom_) const
    {
        const uintptr_t P = Champ(Fn, Nom_);
        return P ? *reinterpret_cast<const uintptr_t*>(Octets.data() + A<int>(P + OfsOffset)) : 0;
    }
};

template <class F>
bool AppelerAvec(uintptr_t Objet, const char* NomFonction, F Remplir, Parametres* Sortie = nullptr)
{
    const uintptr_t Fn = Objet ? Champ(Classe(Objet), NomFonction) : 0;
    if (!Fn)
        return false;
    Parametres P{Fn, std::vector<unsigned char>(A<unsigned short>(Fn + OfsParmsSize) + 16, 0)};
    Remplir(P);
    if (!ProcessEventProtege(Objet, Fn, P.Octets.data()))
        return false;
    if (Sortie)
        *Sortie = std::move(P);
    return true;
}

constexpr double DureeTrou = 30.0;
constexpr size_t MaxTrous = 40;
struct TrouPose
{
    uintptr_t Gestionnaire, Composant;
    double Fin;
};
std::vector<TrouPose> TrousPoses;
std::unordered_map<uint32_t, uintptr_t> MateriauxTrous;

// matériau d'un trou de balle par l'empreinte de son chemin (instances et matériaux dont le nom parle de décalque)
uintptr_t TrouverMateriauTrou(uint32_t E, double Maintenant)
{
    return ChercherRessource(MateriauxTrous, E, Maintenant,
                             [](uintptr_t O) { return EstA(O, "MaterialInterface"); });
}

void ScannerRessources(double Maintenant)
{
    const uintptr_t W = Monde();
    if (W != MondeScan)
    {
        MondeScan = W;
        DernierScanRessources = -1e9;
        ClassesScan.clear();
    }
    if (Maintenant - DernierScanRessources < 2.5)
        return;
    DernierScanRessources = Maintenant;
    constexpr uint8_t MasqueArmeTP = 1, MasqueArmeFP = 2, MasqueArme = 4, MasqueParticule = 8, MasqueMateriau = 16,
                      MasqueAnimSeq = 32, MasqueProj = 64;
    for (int K = 0, N = NombreObjets(); K < N; ++K)
    {
        const uintptr_t O = ObjetNumero(K);
        if (!O || !ClasseSaine(O))
            continue;
        const uintptr_t C = Classe(O);
        uint8_t Cat = 0;
        const auto It = ClassesScan.find(C);
        if (It != ClassesScan.end())
            Cat = It->second;
        else
        {
            if (EstA(O, "XWeaponModelThirdPerson"))
                Cat |= MasqueArmeTP;
            if (EstA(O, "XWeaponModelFirstPerson"))
                Cat |= MasqueArmeFP;
            if (EstA(O, "XWeapon"))
                Cat |= MasqueArme;
            if (Nom(C) == "ParticleSystem")
                Cat |= MasqueParticule;
            if (EstA(O, "MaterialInterface"))
                Cat |= MasqueMateriau;
            if (EstA(O, "MorphemeAnimSequence"))
                Cat |= MasqueAnimSeq;
            if (EstProjectile(O) || EstActeurEffet(O))
                Cat |= MasqueProj;
            ClassesScan[C] = Cat;
        }
        if (!Cat)
            continue;
        const unsigned Drapeaux = A<unsigned>(O + OfsDrapeaux);
        const bool Arch = (Drapeaux & RF_ArchetypeObject) != 0;
        if (Cat & MasqueAnimSeq)
        {
            if (!EstGabarit(O))
            {
                if (!RE.ClasseSequence)
                    RE.ClasseSequence = C, RE.NomSequence = Decalage(O, "SequenceName");
                EmpreinteAction(O);
            }
        }
        if ((Cat & MasqueArmeTP) || (Cat & MasqueArmeFP) || ((Cat & MasqueArme) && Arch) ||
            (Cat & MasqueParticule) || ((Cat & MasqueProj) && Arch))
        {
            const uint32_t H = Empreinte(Chemin(O));
            if (Cat & MasqueArmeTP)
            {
                // Indexé par le nom court de l'archétype, comme l'envoyeur (voir SuivreArmeLocale) ; un archétype
                // l'emporte sur une instance de même nom, et on indexe aussi les modèles sans drapeau d'archétype.
                const uint32_t HNom = Empreinte(Nom(O));
                const auto It = ModelesArmes.find(HNom);
                if (It == ModelesArmes.end())
                    ModelesArmes[HNom] = O;
                else if (Arch && !(A<unsigned>(It->second + OfsDrapeaux) & RF_ArchetypeObject))
                    It->second = O;
            }
            if (Cat & MasqueArmeFP)
                ModelesVigueurs[H] = O;
            if ((Cat & MasqueArme) && Arch)
                GabaritsArmes[H] = O;
            if (Cat & MasqueParticule)
                ModelesParticules[H] = O;
            if ((Cat & MasqueProj) && Arch)
                GabaritsProjectiles[H] = O;
        }
        if ((Cat & MasqueMateriau) && !Arch)
        {
            const std::string C_ = Chemin(O);
            if (C_.find("Decal") != std::string::npos || C_.find("decal") != std::string::npos)
                MateriauxTrous[Empreinte(C_)] = O;
        }
    }
}

void FinirTrou(const TrouPose& T)
{
    if (ObjetToujoursLa(T.Gestionnaire) && ObjetToujoursLa(T.Composant))
        AppelerAvec(T.Gestionnaire, "DecalFinished", [&](Parametres& P) { P.Mettre("Decal", &T.Composant, sizeof(T.Composant)); });
}

void FinirTrous(double Maintenant, bool Tout)
{
    while (!TrousPoses.empty() && (Tout || TrousPoses.size() > MaxTrous || TrousPoses.front().Fin <= Maintenant))
    {
        FinirTrou(TrousPoses.front());
        TrousPoses.erase(TrousPoses.begin());
    }
}

bool PoserTrou(const EntreeEclat& E, uintptr_t Materiau, double Maintenant)
{
    const uintptr_t WI = WorldInfo();
    const uintptr_t G = WI ? LireObjet(WI, "MyDecalManager") : 0;
    Parametres R{};
    if (!G || !AppelerAvec(G, "GetPooledComponent", [](Parametres&) {}, &R))
        return false;
    const uintptr_t C = R.Objet("ReturnValue");
    if (!C)
        return false;
    const int Orientation[3] = {E.Rotation[0], E.Rotation[1], E.Rotation[2]};
    const float Largeur = E.Echelle > 1 ? E.Echelle : 32.0f, Epaisseur = 25, Distance = 3000, Biais = -0.00012f,
                Tour = static_cast<uint16_t>(E.Tour) * 360.0f / 65536.0f;
    const float Fondu[2] = {89.5f, 180.0f};
    const int Aucun = -1;
    const bool Regle = AppelerAvec(G, "SetDecalParameters", [&](Parametres& P) {
        P.Mettre("TheDecal", &C, sizeof(C));
        P.Mettre("DecalMaterial", &Materiau, sizeof(Materiau));
        P.Mettre("DecalLocation", E.Position, sizeof(E.Position));
        P.Mettre("DecalOrientation", Orientation, sizeof(Orientation));
        P.Mettre("Width", &Largeur, sizeof(Largeur));
        P.Mettre("Height", &Largeur, sizeof(Largeur));
        P.Mettre("Thickness", &Epaisseur, sizeof(Epaisseur));
        P.Mettre("DecalRotation", &Tour, sizeof(Tour));
        P.Mettre("MaxDrawDistance", &Distance, sizeof(Distance));
        P.Booleen("bProjectOnSkeletalMeshes", false);
        P.Mettre("HitNodeIndex", &Aucun, sizeof(Aucun));
        P.Mettre("HitLevelIndex", &Aucun, sizeof(Aucun));
        P.Mettre("DepthBias", &Biais, sizeof(Biais));
        P.Mettre("BlendRange", Fondu, sizeof(Fondu));
    });
    if (!Regle || !AppelerAvec(G, "AttachComponent", [&](Parametres& P) { P.Mettre("NewComponent", &C, sizeof(C)); }))
        return false;
    TrousPoses.push_back({G, C, Maintenant + DureeTrou});
    FinirTrous(Maintenant, false);
    return true;
}

void MontrerEclats(uintptr_t PC, double Maintenant)
{
    FinirTrous(Maintenant, false);
    for (EclatDistant& D : EclatsDistants)
    {
        // trou de balle : posé une fois ; « fini » arrive du tireur 0,3 s après, sans rapport avec le décalque posé ici
        // (Allume : déjà traité)
        if (D.E.Genre == EclatTrou)
        {
            if (D.Allume)
                continue;
            const uintptr_t Materiau = TrouverMateriauTrou(D.E.Modele, Maintenant);
            if (!Materiau && Maintenant - D.DernierVu <= 4.0)
                continue;  // pas encore trouvé ici (recherche toutes les 3 s)
            const bool Pose = Materiau && PoserTrou(D.E, Materiau, Maintenant);
            D.Allume = D.Fini = true;
            static int Notes = 0;
            if (Notes++ < 6)
                Noter("coop: bullet decal %s %s\n", Materiau ? Chemin(Materiau).c_str() : "(material not loaded)",
                      Pose ? "placed" : "refused");
            continue;
        }
        if (!D.Allume && !D.Fini)
        {
            const uintptr_t Modele = TrouverModeleParticules(D.E.Modele, Maintenant);
            if (!Modele)
            {
                if (Maintenant - D.DernierVu > 1.0)
                    D.Fini = true;  // pas chargé ici : abandonné
                continue;
            }
            D.Allume = true;
            if (D.E.Genre == EclatMain && ActeurMainGauche && OfsLoc)
                memcpy(D.E.Position, reinterpret_cast<const void*>(ActeurMainGauche + OfsLoc), sizeof(D.E.Position));
            D.Porteur = CreerPorteurA(PC, D.E.Position, 0);
            D.Composant = D.Porteur ? AllumerParticules(D.Porteur, Modele, D.E.Position) : 0;
            if (D.Composant)
            {
                char Texte[64];
                sprintf_s(Texte, "%d,%d,%d", D.E.Rotation[0], D.E.Rotation[1], D.E.Rotation[2]);
                MettreBooleen(D.Composant, "AbsoluteRotation", true);
                Appeler(D.Composant, "SetRotation", {Texte});
                if (D.E.Echelle > 0 && std::fabs(D.E.Echelle - 1.0f) > 0.01f)
                {
                    sprintf_s(Texte, "%.3f", D.E.Echelle);
                    Appeler(D.Composant, "SetScale", {Texte});
                }
                ++EffetsJoues;
                if (D.E.Genre == EclatBalle)
                    JouerSonImpact(PC, D.Porteur, Maintenant);
                if (D.E.Genre != EclatMain && EstImpactEclair(Modele))
                    AllumerEclair(D, Maintenant);
            }
            static int Notes = 0;
            if (Notes++ < 12 || ReleveToniques())
                Noter("coop: area fx: %s replayed (%s)\n", Chemin(Modele).c_str(), D.Composant ? "ok" : "failed");
        }
        // effet de la main : suit la main gauche de la marionnette (jet d'Undertow, tourbillon de Return to Sender)
        if (D.Allume && D.E.Genre == EclatMain && D.Composant && ActeurMainGauche && OfsLoc && ObjetToujoursLa(D.Composant))
            PlacerParticules(D.Composant, reinterpret_cast<const float*>(ActeurMainGauche + OfsLoc));
        SuivreEclair(D, Maintenant, D.Allume && (D.Fini || Maintenant - D.DernierVu > 1.0));
        if (D.Allume && (D.Fini || Maintenant - D.DernierVu > 1.0))
        {
            if (D.Composant)
                ParticulesAllumees.push_back({D.Composant, Maintenant, false, D.Porteur, true});
            JeterPorteur(D.Porteur, Maintenant + 2.5);
            D.Composant = D.Porteur = 0;
            D.Allume = false;
            D.Fini = true;
        }
    }
    EclatsDistants.erase(std::remove_if(EclatsDistants.begin(), EclatsDistants.end(),
                                        [&](const EclatDistant& D) {
                                            return D.Fini && (!D.Allume || D.E.Genre == EclatTrou) && Maintenant - D.DernierVu > 3.0;
                                        }),
                         EclatsDistants.end());
}

// Partenaire silencieux, ailleurs ou relancé : ses projectiles, arcs et effets de zone sont arrêtés et rangés. Avant,
// tout n'était mis à jour que tant qu'il était affiché : pièges en boucle, arcs et particules restaient figés.
// Les trous de balle restent (ils s'effacent seuls).
void PurgerPartenaire(uintptr_t PC, double Maintenant)
{
    const size_t N = ProjDistants.size() + EclatsDistants.size();
    for (ProjDistant& D : ProjDistants)
        if (!D.Fini)
            FinirProjectile(PC, D, false, Maintenant);
    ProjDistants.clear();
    for (ArcDistant& A_ : ArcsDistants)
        EteindreArc(A_, Maintenant);
    ArcsDistants.clear();
    for (EclatDistant& D : EclatsDistants)
    {
        SuivreEclair(D, Maintenant, true);
        if (D.Composant)
            ParticulesAllumees.push_back({D.Composant, Maintenant, false, D.Porteur, true});
        if (D.Porteur)
            JeterPorteur(D.Porteur, Maintenant + 2.5);
    }
    EclatsDistants.clear();
    if (N)
        Noter("coop: stopped partner effects (%u)\n", static_cast<unsigned>(N));
}

void OublierProjectiles()
{
    ProjDistants.clear();
    ArcsDistants.clear();
    EclatsLocaux.clear();
    EclatsDistants.clear();
    TrousPoses.clear();  // composants du monde quitté
    ComposantsEcartes.clear();
    PorteursAJeter.clear();
    PorteursLibres.clear();
    Veilles.clear();
    GabaritsProjectiles.clear();
    ProjLocaux.clear();
}

// marionnette, arme et effets oubliés (monde quitté, ou reprise après une exception) : tout est recréé au besoin
void OublierMonde()
{
    Marionnette = 0;
    ModeleMarionnette = 0;  // objets du monde précédent : on recherche le modèle
    PremiereEnvie = 0;
    OublierArme();
    OublierProjectiles();
    ModelesParticules.clear();
    GabaritsArmes.clear();
    MateriauxTrous.clear();
    DureesSequences.clear();
    EmpreintesSequences.clear();
    NomsActions.clear();
    SequencesPivot.clear();
    ActionsHote.clear();
    TirsEnnemis.clear();
    PionsConnus.clear();
    EnnemisHUDCapture.clear();
    DegatsHUDCapture.clear();
    LizPilotee = 0;
    Autorites.clear();
    DernieresAnims.clear();
    ClassesScan.clear();
    DernierScanRessources = -1e9;
    PivotMarche = {};
    MaillageBooker = 0;
    PrechargementLance = BookerAbandonne = false;
    LocomotionPrechargeLance = LocomotionAbandonnee = false;
    ArriveeEnJeu = 0;
}

// Une exception dans le tick (objet libéré entre deux images...) éteignait tout le module, sans rien ranger : la
// marionnette restait figée, les effets du partenaire allumés, le joueur n'en savait rien. Maintenant : marionnette et
// arme cachées, effets du partenaire arrêtés (chacun protégé), tout est oublié pour être recréé, et le module reprend
// 5 s plus tard ; à la troisième, il s'arrête pour de bon (menu : « COOP ARRÊTÉ »).
unsigned PannesModule = 0;
double RepriseModule = 0;

void Cacher(uintptr_t Acteur)  // à part : __try n'admet pas d'objets à détruire dans sa fonction
{
    if (Acteur && ObjetToujoursLa(Acteur))
        Appeler(Acteur, "SetHidden", {"1"});
}

void Ranger_Protege(uintptr_t Acteur)
{
    __try
    {
        Cacher(Acteur);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

void Purger_Protege()
{
    __try
    {
        if (const uintptr_t PC = ControleurLocal())
            PurgerPartenaire(PC, Heure());
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

void ApresException()
{
    ++PannesModule;
    Ranger_Protege(Marionnette);
    Ranger_Protege(ActeurArme);
    Ranger_Protege(ActeurMainGauche);
    Purger_Protege();
    OublierMonde();
    ProjDistants.clear();
    EclatsDistants.clear();
    ArcsDistants.clear();
    Actif = false;
    if (PannesModule < 3)
    {
        RepriseModule = Heure() + 5.0;
        Noter("coop: exception in tick (%u of 3): resetting puppet & fx, retrying in 5s\n", PannesModule);
    }
    else
        Noter("coop: exception in tick (3 of 3): module stopped\n");
}

void ReprendreModule()
{
    if (!Actif && RepriseModule > 0 && Heure() >= RepriseModule)
    {
        RepriseModule = 0;
        Actif = true;
        Noter("coop: module resumed\n");
    }
}

#include "histoire.cpp"
#include "subtitles.cpp"
#include "overlay.cpp"

void ArreterReseau()
{
    Actif = false;
    Pret = false;
    if (Prise != INVALID_SOCKET)
    {
        closesocket(Prise);
        Prise = INVALID_SOCKET;
    }
    Pairs.clear();
    Historique.clear();
    NombreRecus = 0;
    Partenaire = -1;
    PartenaireIci = false;
    SessionPartenaire = 0;
    Sequence = 0;
    RelanceAPurger = false;
    SharedPauseActif = false;
    PauserNom[0] = '\0';
    BarriereHudActive = false;
    VoteHudActive = false;
    LibererElizabeth();
    strncpy_s(NomPartenaire, "Partner", sizeof(NomPartenaire) - 1);
    ViePartenaire = VieMaxPartenaire = BouclierPartenaire = BouclierMaxPartenaire = 0.0f;
    VigueursDistantes.clear();
    SaltsSyncInitialises = false;
    Ennemis.clear();
    Autorites.clear();
    Histoire::ReinitialiserSession(false);  // notre flux repart ; celui du partenaire continue s'il n'a pas relancé
    Ranger_Protege(Marionnette);
    Ranger_Protege(ActeurArme);
    Ranger_Protege(ActeurMainGauche);
    Purger_Protege();
    OublierMonde();
    Noter("coop: network stopped from UI\n");
}

bool ReconfigurerReseau(Role NouveauRole, const std::string& HoteTexte, int Port, uint64_t AmiId, bool SauverIni)
{
    ArreterReseau();
    if (!Journal)
        Journal = _wfsopen((DossierDll() + L"coop.log").c_str(), L"w", _SH_DENYWR);
    InitialiserNomLocal();
    MonRole = NouveauRole;
    const int PortValide = (Port > 0 && Port <= 65535) ? Port : 7777;
    if (NouveauRole == Role::Hote)
    {
        Moi = 0;
        PortLocal = PortValide;
        AdresseHote.clear();
        Noter("coop: UI -> host UDP %d\n", PortLocal);
    }
    else if (NouveauRole == Role::Client)
    {
        Moi = 1;
        PortLocal = 0;
        std::string H = HoteTexte;
        if (H.empty())
            return false;
        if (H.find(':') == std::string::npos)
            H += ":" + std::to_string(PortValide);
        AdresseHote = H;
        Noter("coop: UI -> client %s\n", AdresseHote.c_str());
    }
    else if (NouveauRole == Role::Steam)
    {
        if (!AmiId)
            return false;
        Moi = -1;
        if (const wchar_t* I = wcsstr(GetCommandLineW(), L"-coopinstance="))
            Moi = _wtoi(I + wcslen(L"-coopinstance="));
        Ami = AmiId;
        Noter("coop: UI -> Steam friend %llu\n", Ami);
    }
    if (SauverIni)
    {
        const std::wstring Ini = DossierDll() + L"coop.ini";
        std::string Contenu;
        if (NouveauRole == Role::Hote)
            Contenu = "[coop]\r\nrole=host\r\nport=" + std::to_string(PortValide) + "\r\n";
        else if (NouveauRole == Role::Client)
            Contenu = "[coop]\r\nrole=client\r\nhost=" + AdresseHote + "\r\n";
        else
            Contenu = "[coop]\r\nrole=steam\r\nfriend=" + std::to_string(AmiId) + "\r\n";
        if (MonNomJoueur[0])
            Contenu += std::string("name=") + MonNomJoueur + "\r\n";
        FILE* F = _wfopen(Ini.c_str(), L"wb");
        if (F)
        {
            fwrite(Contenu.data(), 1, Contenu.size(), F);
            fclose(F);
        }
    }
    Actif = true;
    Pret = false;
    return true;
}

void Tick()
{
    if (!Actif || !ReflexionValide)
        return;
    if (!Pret)
    {
        Pret = true;
        if (!Demarrer())
        {
            Actif = false;
            return;
        }
        PoserMenu();
        TricheToniques = MonRole == Role::Essai;  // copies de test : triche allumée d'office (réglable dans le menu)
    }
    const double Maintenant = Heure();
    Recevoir(Maintenant);

    const uintptr_t W = Monde();
    if (Marionnette && (W != MondeMarionnette || !ObjetToujoursLa(Marionnette) || LireBooleen(Marionnette, "bDeleteMe")))
    {
        Noter("coop: world changed or puppet invalidated, resetting puppet\n");
        OublierMonde();
    }
    const uintptr_t PC = ControleurLocal();
    const uintptr_t Pion = PC ? LireObjet(PC, "Pawn") : 0;
    if (Pion)
    {
        SuivreArmeLocale(Pion);
        SuivreVigueurLocale(Pion);
        Envoyer(Pion, Maintenant);
        LireDecalagePieds(Pion);
    }
    if (Pion && NomDuMonde() != "XEntry_P")
    {
        const double T0 = Heure();
        SuivreEnnemis(Pion, Maintenant);
        TempsEnnemis += Heure() - T0;
        ++ImagesEnnemis;
        EnvoyerEnnemis(Maintenant);
        EnvoyerPositions(Maintenant);
        SuivreElizabeth(Maintenant);
        SuivreTourelles(Maintenant);
        SuivreProjectilesLocaux(Pion, Maintenant);
        EnvoyerProjectiles(Maintenant);
        SuivreEclatsLocaux(Pion, Maintenant);
        EnvoyerEclats(Maintenant);
        Histoire::SuivreHistoire(PC, Pion, Maintenant);
    }

    if (RelanceAPurger && PC)
    {
        RelanceAPurger = false;
        SharedPauseActif = false;
        PauserNom[0] = '\0';
        PurgerPartenaire(PC, Maintenant);
        RepartirEnnemis(Maintenant);
        Histoire::ReinitialiserSession(true);  // le partenaire a relancé son jeu : sa numérotation repart de 1
        VigueursDistantes.clear();
        SaltsSyncInitialises = false;
        ViePartenaire = VieMaxPartenaire = BouclierPartenaire = BouclierMaxPartenaire = 0.0f;
        TirsConnus = LancersConnus = false;  // ses compteurs de tirs et de lancers repartent de zéro
        DegatsAmiAppliques = -1;
    }
    const bool Frais = NombreRecus && Maintenant - Apres.Heure < Silence;
    // Master_P porte toute la campagne (niveaux chargés au fil du jeu) : même monde ne veut pas dire même endroit.
    // Une section flottante qui n'existe pas ici (partenaire dans un autre chapitre) : marionnette cachée.
    const bool SectionConnue = Apres.P.Section == 0 || MatriceSection(Apres.P.Section) != nullptr;
    const bool MemeMonde = Frais && Apres.P.Monde == Empreinte(NomDuMonde()) && SectionConnue;
    if (Pion && MemeMonde && NomDuMonde() != "XEntry_P")
        ChargerBooker(PC, Maintenant);
    if (Marionnette && MaillageBooker && !MarionnetteHabillee)
        if (const uintptr_t Maillage = LireObjet(Marionnette, "SkeletalMeshComponent"))
        {
            PoserBooker(Maillage);
            MarionnetteHabillee = true;
            Noter("coop: Booker mesh applied to puppet\n");
        }
    static double ProchaineCreation = 0;
    static int CreationsRatees = 0;
    if (Pion && MemeMonde && !Marionnette && NombreRecus >= 2 && NomDuMonde() != "XEntry_P" && CreationsRatees < 3 &&
        Maintenant >= ProchaineCreation && PretACreer(Maintenant))
    {
        if (!Creer(PC))
        {
            ++CreationsRatees;
            ProchaineCreation = Maintenant + 10.0;
            Noter("coop: puppet creation failed (attempt %d of 3)\n", CreationsRatees);
        }
    }
    if (Marionnette && MemeMonde && Maintenant - DernierePlace >= PeriodePlace)
    {
        DernierePlace = Maintenant;
        Placer(Maintenant);
    }
    PartenaireIci = MemeMonde;
    if (Marionnette && MemeMonde && PC)
    {
        ArmeEtTirs(PC, Maintenant);
        MontrerProjectiles(PC, Maintenant);
        MontrerEclats(PC, Maintenant);
    }
    else if (PC)
    {
        if (!ProjDistants.empty() || !EclatsDistants.empty() || !ArcsDistants.empty())
            PurgerPartenaire(PC, Maintenant);
        Entretenir(Maintenant);
        EteindreParticules(Maintenant, false, nullptr);
        FinirTrous(Maintenant, false);
    }
    if (Pion && MemeMonde && Marionnette && (DemandeRejoindre(Maintenant) || RejoindreParMenu))
    {
        Histoire::UnstickCutscene(PC, Pion);
        Rejoindre(Pion);
    }
    RejoindreParMenu = false;
    SuivreMenu(PC, Maintenant);
    if (PC)
        ScanEssai(PC);
    AppliquerCollisions();
    SynchroniserVigueurs(PC, Pion, Maintenant);
    Triche(PC, Pion, Maintenant);
    SubirTirAllie(Pion);
    PoserFiltreFocus(Maintenant);
    // Partenaire collé à nous (même endroit) : la caméra se retrouvait dans sa tête (« on voit l'intérieur »). Comme
    // dans les jeux à plusieurs, il est caché tant qu'il est à moins de 40 unités à l'horizontale (réaffiché au-delà de
    // 55, pour ne pas clignoter à la limite) ; caché, il ne bloque pas non plus (AppliquerCollisions).
    static bool TropPres = false;
    if (Marionnette && Pion && MemeMonde)
    {
        const uintptr_t DL = Decalage(Pion, "XPrivateLocalLocation"), DS = Decalage(Pion, "XFloatingSectionIndex");
        if (DL && DS && A<int32_t>(Pion + DS) == A<int32_t>(Marionnette + OfsSection))
        {
            const float* P = reinterpret_cast<const float*>(Pion + DL);
            const float* M = reinterpret_cast<const float*>(Marionnette + OfsLoc);
            const double D = std::hypot(P[0] - M[0], P[1] - M[1]);
            TropPres = std::fabs(P[2] - M[2]) < 200 && D < (TropPres ? 55.0 : 40.0);
        }
        else
            TropPres = false;
    }
    // partenaire silencieux ou dans un autre niveau : marionnette cachée (réapparaît au premier paquet du même monde)
    const bool Montree = MemeMonde && !TropPres;
    if (Marionnette && Montree == Cachee)
    {
        Cachee = !Montree;
        Appeler(Marionnette, "SetHidden", {Cachee ? "1" : "0"});
        if (ActeurArme)
            Appeler(ActeurArme, "SetHidden", {Cachee ? "1" : "0"});
        Noter("coop: puppet %s\n", !Cachee ? "visible" : MemeMonde ? "hidden (too close to camera)" : "hidden (partner silent or elsewhere)");
    }
    MettreCiblable();
    if (Maintenant - DernierBilan >= 5.0)
    {
        if (DernierBilan > 0)
            Noter("coop: %.0fs: tx %u, rx %u, dropped %u, applied %u (per s: %.1f / %.1f / %.1f), "
                  "world %s, puppet %s, enemies tracked %u (driven %.0f/s, killed here %u, by partner %u, dmg rx %u), anims %u, "
                  "proj local %u / partner %u, fx %u; AI->partner: %u aiming, %u shots, %u hits (~%.0f dmg); "
                  "client AI: %u puppets (%u taken, %u released), replayed shots %u, host dmg %.0f, native shots %u (refused %u; at me %u, hit me %u), host-side hits %.0f; "
                  "my dmg %.0f; actions tx %u rx %u (unk %u, ref %u, sets %u); story ev=%u/%u states=%u\n",
                  Maintenant - DernierBilan, Envoyes, Recus, Rejetes, Appliques, Envoyes / (Maintenant - DernierBilan),
                  Recus / (Maintenant - DernierBilan), Appliques / (Maintenant - DernierBilan), NomDuMonde().c_str(),
                  Marionnette ? Chemin(Marionnette).c_str() : "none", static_cast<unsigned>(Ennemis.size()),
                  Pilotes / (Maintenant - DernierBilan), TuesIci,
                  TuesParPartenaire, DegatsRecus, ChangementsAnim, ProjectilesLances, ProjectilesVus, EffetsJoues,
                  VisentPartenaire, TirsSurPartenaire, TouchesPartenaire, DegatsPartenaireEstimes, SousHote, PrisesHote,
                  RendusLocale, TirsRejoues, DegatsDeLHote, TirsNatifs, NatifsRefuses, NatifsSurMoi, NatifsArrivesSurMoi, DegatsHoteVus,
                  PointsPerdusIci, ActionsEnvoyees, ActionsJouees, ActionsInconnues, ActionsRefusees, JeuxGreffes,
                  Histoire::CompteurEventsEnvoyes, Histoire::CompteurEventsAppliques, Histoire::CompteurEtatsAppliques);
        TempsEnnemis = 0;
        ImagesEnnemis = 0;
        ChangementsAnim = ProjectilesLances = ProjectilesVus = EffetsJoues = Pilotes = 0;
        TirsSurPartenaire = TouchesPartenaire = PrisesHote = RendusLocale = TirsRejoues = TirsNatifs = NatifsRefuses = NatifsSurMoi = NatifsArrivesSurMoi = 0;
        DegatsPartenaireEstimes = PointsPerdusIci = DegatsDeLHote = DegatsHoteVus = 0;
        DernierBilan = Maintenant;
        Envoyes = Recus = Rejetes = Appliques = 0;
    }
}

// une exception dans le tick coop (objet détruit entre deux images...) éteint le module sans tuer le jeu
bool TickProtege()
{
    __try
    {
        Tick();
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// --- chemins d'objets du tube, résolus vite --------------------------------------------------------------------
// Resoudre (pilote.cpp) compare le chemin de chaque objet du jeu au texte cherché : 20 à 64 ms par commande qui nomme
// un objet par son chemin (« lire Master_P...XHuman_5 XHealth »), sur le fil du jeu. Un bot qui en envoie des dizaines
// par seconde faisait tomber les copies à quelques images par seconde. Avant chaque lot, les chemins des lignes en
// attente sont remplacés par l'adresse (« 0x... », que Resoudre lit tout de suite), gardée en cache après la première
// recherche et revérifiée à chaque usage (même objet à cet indice de GObjects, même chemin).
std::unordered_map<std::string, uintptr_t> CheminsConnus;

bool ObjetToujoursLa(uintptr_t O)
{
    if (!AdressePlausible(O))
        return false;
    __try
    {
        const int I = A<int>(O + 4);
        return I >= 0 && I < NombreObjets() && ObjetNumero(I) == O;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

uintptr_t ResoudreVite(const std::string& Texte)
{
    if (Texte.find('.') == std::string::npos || Texte.rfind("0x", 0) == 0)
        return Resoudre(Texte);
    std::string Cle = Texte;
    for (char& C : Cle)
        C = static_cast<char>(tolower(static_cast<unsigned char>(C)));
    const auto I = CheminsConnus.find(Cle);
    if (I != CheminsConnus.end() && ObjetToujoursLa(I->second) && _stricmp(Chemin(I->second).c_str(), Texte.c_str()) == 0)
        return I->second;
    const uintptr_t O = Resoudre(Texte);
    if (O)
    {
        if (CheminsConnus.size() > 20000)
            CheminsConnus.clear();
        CheminsConnus[Cle] = O;
    }
    else
        CheminsConnus.erase(Cle);
    return O;
}

// un mot hors guillemets qui ressemble à un chemin d'objet (lettre en tête, un point, ni virgule ni nombre)
bool RessembleAUnChemin(const std::string& M)
{
    return M.size() > 2 && isalpha(static_cast<unsigned char>(M[0])) && M.find('.') != std::string::npos &&
           M.find(',') == std::string::npos;
}

void ReecrireRequetes()
{
    std::lock_guard<std::mutex> G(Verrou);
    for (const auto& R : File)
    {
        std::string Nouvelle;
        bool Change = false;
        size_t I = 0;
        const std::string& L = R->Ligne;
        while (I < L.size())
        {
            if (L[I] == '"')  // texte entre guillemets (commande console...) : tel quel
            {
                const size_t F = L.find('"', I + 1);
                const size_t Fin = F == std::string::npos ? L.size() : F + 1;
                Nouvelle += L.substr(I, Fin - I);
                I = Fin;
                continue;
            }
            if (L[I] == ' ' || L[I] == '\t')
            {
                Nouvelle += L[I++];
                continue;
            }
            size_t J = I;
            while (J < L.size() && L[J] != ' ' && L[J] != '\t' && L[J] != '"')
                ++J;
            const std::string Mot = L.substr(I, J - I);
            if (RessembleAUnChemin(Mot))
                if (const uintptr_t O = ResoudreVite(Mot))
                {
                    char Adresse[16];
                    sprintf_s(Adresse, "0x%08x", static_cast<unsigned>(O));
                    Nouvelle += Adresse;
                    Change = true;
                    I = J;
                    continue;
                }
            Nouvelle += Mot;
            I = J;
        }
        if (Change)
            R->Ligne = Nouvelle;
    }
}

struct Configuration
{
    Configuration() { Configurer(); }
} Configuration_;
}  // namespace Coop
}  // namespace

namespace Pilote
{
void TickJeu()
{
    // pas de __try ici : il sauterait la libération du verrou de la file (les lectures d'objets du cache sont protégées)
    if (ReflexionValide)
        Coop::ReecrireRequetes();
    TickJeu_Pilote();
    if (ReflexionValide)
    {
        Coop::Subtitles::CapturerSousTitresProtege(Coop::Heure());
        Coop::Overlay::TickJeu();
    }
    Coop::ReprendreModule();
    if (Coop::Actif && !Coop::TickProtege())
        Coop::ApresException();
}
}  // namespace Pilote
