// Sauvegardes Steam Cloud des copies de test, gardées dans la copie (actif seulement avec -coopinstance=<X>).
//
// Le jeu sauvegarde par ISteamRemoteStorage (profile.bin, SaveData/*.sav) : c'est le client Steam qui écrit
// dans Steam\userdata\<compte>\8870\remote, hors de portée du garde des fichiers. On accroche, dans la table
// d'imports de l'exécutable, SteamInternal_FindOrCreateUserInterface et SteamInternal_CreateInterface (steam_api.dll) :
// quand le jeu demande STEAMREMOTESTORAGE_INTERFACE_VERSION014, il reçoit une enveloppe dont les méthodes 0 à 23
// (fichiers, quota, état du cloud) lisent et écrivent dans <copie>\SaveCloud\ et n'appellent jamais Steam.
// Les méthodes suivantes (UGC, Workshop) sont transmises à la vraie interface.
//
// Ordre des méthodes : isteamremotestorage.h du SDK Steamworks pour la version 014. Il est vérifié au premier
// appel par un autotest en lecture seule sur la vraie interface (stockage_steam.log).
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace
{
std::recursive_mutex Verrou;
HANDLE Journal = INVALID_HANDLE_VALUE;
std::wstring Dossier;  // <copie>\SaveCloud\ (avec la barre finale)

void Ecrire(const char* Format, ...)
{
    if (Journal == INVALID_HANDLE_VALUE)
        return;
    char Ligne[2048];
    va_list A;
    va_start(A, Format);
    int N = vsnprintf(Ligne, sizeof(Ligne), Format, A);
    va_end(A);
    if (N < 0)
        return;
    if (N >= (int)sizeof(Ligne))
        N = sizeof(Ligne) - 1;
    DWORD Ecrit;
    WriteFile(Journal, Ligne, static_cast<DWORD>(N), &Ecrit, nullptr);
}

// nom Steam (« SaveData/x.sav ») -> chemin dans SaveCloud ; vide s'il sort du dossier
std::wstring Chemin(const char* Nom)
{
    if (!Nom || !Nom[0] || strstr(Nom, "..") || strchr(Nom, ':') || Nom[0] == '/' || Nom[0] == '\\')
        return {};
    wchar_t Large[MAX_PATH];
    if (!MultiByteToWideChar(CP_UTF8, 0, Nom, -1, Large, MAX_PATH))
        return {};
    std::wstring R = Dossier + Large;
    for (wchar_t& C : R)
        if (C == L'/')
            C = L'\\';
    return R;
}

void CreerDossiers(const std::wstring& Fichier)
{
    for (size_t I = Dossier.size(); I < Fichier.size(); ++I)
        if (Fichier[I] == L'\\')
            CreateDirectoryW(Fichier.substr(0, I).c_str(), nullptr);
}

bool EcrireFichier(const char* Nom, const void* Donnees, int32_t Taille)
{
    const std::wstring C = Chemin(Nom);
    if (C.empty() || Taille < 0)
        return false;
    CreerDossiers(C);
    HANDLE F = CreateFileW(C.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (F == INVALID_HANDLE_VALUE)
        return false;
    DWORD Ecrit = 0;
    const BOOL Ok = WriteFile(F, Donnees, static_cast<DWORD>(Taille), &Ecrit, nullptr);
    CloseHandle(F);
    return Ok && Ecrit == static_cast<DWORD>(Taille);
}

bool Attributs(const char* Nom, WIN32_FILE_ATTRIBUTE_DATA& A)
{
    const std::wstring C = Chemin(Nom);
    return !C.empty() && GetFileAttributesExW(C.c_str(), GetFileExInfoStandard, &A) &&
           !(A.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
}

// liste des fichiers de SaveCloud (noms Steam avec /), refaite à chaque GetFileCount
std::vector<std::pair<std::string, int32_t>> Liste;

void Lister(const std::wstring& Sous, std::vector<std::pair<std::string, int32_t>>& L)
{
    WIN32_FIND_DATAW D;
    HANDLE H = FindFirstFileW((Dossier + Sous + L"*").c_str(), &D);
    if (H == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (!wcscmp(D.cFileName, L".") || !wcscmp(D.cFileName, L".."))
            continue;
        const std::wstring Rel = Sous + D.cFileName;
        if (D.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            Lister(Rel + L"\\", L);
            continue;
        }
        char Nom[MAX_PATH * 2];
        WideCharToMultiByte(CP_UTF8, 0, Rel.c_str(), -1, Nom, sizeof(Nom), nullptr, nullptr);
        for (char* P = Nom; *P; ++P)
            if (*P == '\\')
                *P = '/';
        L.emplace_back(Nom, static_cast<int32_t>(D.nFileSizeLow));
    } while (FindNextFileW(H, &D));
    FindClose(H);
}

// --- flux d'écriture (FileWriteStreamOpen...) --------------------------------------------------------
std::map<uint64_t, std::pair<std::string, std::string>> Flux;  // poignée -> (nom, contenu)
uint64_t ProchainFlux = 1;

// --- l'enveloppe ---------------------------------------------------------------------------------------
// thiscall x86 : this dans ECX, arguments sur la pile, l'appelé dépile. Les méthodes écrites ici sont en
// __fastcall avec un second paramètre factice (EDX) : même convention pour le reste des arguments.
struct Enveloppe
{
    void** Table;
    void* Vrai;  // vraie interface (utilisée par les relais, décalage +4)
};

const int NombreEntrees = 80;
void* Table[NombreEntrees];
std::map<void*, Enveloppe*> Enveloppes;

// relais : remplace this par la vraie interface et saute à la même entrée de sa table
#define RELAIS(I)                                    \
    __declspec(naked) void Relais##I()               \
    {                                                \
        __asm { mov ecx, dword ptr [ecx + 4] }       \
        __asm { mov eax, dword ptr [ecx] }           \
        __asm { jmp dword ptr [eax + I * 4] }        \
    }
#define RELAIS10(D) RELAIS(D##0) RELAIS(D##1) RELAIS(D##2) RELAIS(D##3) RELAIS(D##4) \
                    RELAIS(D##5) RELAIS(D##6) RELAIS(D##7) RELAIS(D##8) RELAIS(D##9)
RELAIS(0) RELAIS(1) RELAIS(2) RELAIS(3) RELAIS(4) RELAIS(5) RELAIS(6) RELAIS(7) RELAIS(8) RELAIS(9)
RELAIS10(1) RELAIS10(2) RELAIS10(3) RELAIS10(4) RELAIS10(5) RELAIS10(6) RELAIS10(7)
#define ADR10(D) Relais##D##0, Relais##D##1, Relais##D##2, Relais##D##3, Relais##D##4, \
                 Relais##D##5, Relais##D##6, Relais##D##7, Relais##D##8, Relais##D##9
void (*const Relais[NombreEntrees])() = {Relais0, Relais1, Relais2, Relais3, Relais4, Relais5, Relais6, Relais7,
                                         Relais8, Relais9, ADR10(1), ADR10(2), ADR10(3), ADR10(4), ADR10(5),
                                         ADR10(6), ADR10(7)};

// 0 FileWrite
bool __fastcall FileWrite(Enveloppe*, void*, const char* Nom, const void* Donnees, int32_t Taille)
{
    std::lock_guard<std::recursive_mutex> G(Verrou);
    const bool Ok = EcrireFichier(Nom, Donnees, Taille);
    Ecrire("FileWrite %s %d octets -> %s\n", Nom ? Nom : "?", Taille, Ok ? "ok" : "ECHEC");
    return Ok;
}

// 1 FileRead
int32_t __fastcall FileRead(Enveloppe*, void*, const char* Nom, void* Donnees, int32_t Taille)
{
    std::lock_guard<std::recursive_mutex> G(Verrou);
    const std::wstring C = Chemin(Nom);
    DWORD Lu = 0;
    HANDLE F = C.empty() ? INVALID_HANDLE_VALUE
                         : CreateFileW(C.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (F != INVALID_HANDLE_VALUE)
    {
        ReadFile(F, Donnees, Taille > 0 ? static_cast<DWORD>(Taille) : 0, &Lu, nullptr);
        CloseHandle(F);
    }
    Ecrire("FileRead %s -> %lu octets\n", Nom ? Nom : "?", Lu);
    return static_cast<int32_t>(Lu);
}

// 2 FileWriteAsync, 3 FileReadAsync : refusés (k_uAPICallInvalid), notés pour savoir si le jeu s'en sert
uint64_t __fastcall FileWriteAsync(Enveloppe*, void*, const char* Nom, const void*, uint32_t Taille)
{
    Ecrire("REFUS FileWriteAsync %s %u octets\n", Nom ? Nom : "?", Taille);
    return 0;
}
uint64_t __fastcall FileReadAsync(Enveloppe*, void*, const char* Nom, uint32_t, uint32_t)
{
    Ecrire("REFUS FileReadAsync %s\n", Nom ? Nom : "?");
    return 0;
}
// 4 FileReadAsyncComplete
bool __fastcall FileReadAsyncComplete(Enveloppe*, void*, uint64_t, void*, uint32_t) { return false; }

// 5 FileForget
bool __fastcall FileForget(Enveloppe*, void*, const char* Nom)
{
    Ecrire("FileForget %s (sans effet)\n", Nom ? Nom : "?");
    return true;
}

// 6 FileDelete
bool __fastcall FileDelete(Enveloppe*, void*, const char* Nom)
{
    std::lock_guard<std::recursive_mutex> G(Verrou);
    const std::wstring C = Chemin(Nom);
    const bool Ok = !C.empty() && DeleteFileW(C.c_str());
    Ecrire("FileDelete %s -> %s\n", Nom ? Nom : "?", Ok ? "ok" : "absent");
    return Ok;
}

// 7 FileShare
uint64_t __fastcall FileShare(Enveloppe*, void*, const char* Nom)
{
    Ecrire("REFUS FileShare %s\n", Nom ? Nom : "?");
    return 0;
}

// 8 SetSyncPlatforms
bool __fastcall SetSyncPlatforms(Enveloppe*, void*, const char*, int) { return true; }

// 9 FileWriteStreamOpen, 10 WriteChunk, 11 Close, 12 Cancel
uint64_t __fastcall FileWriteStreamOpen(Enveloppe*, void*, const char* Nom)
{
    std::lock_guard<std::recursive_mutex> G(Verrou);
    if (Chemin(Nom).empty())
        return 0;
    const uint64_t H = ProchainFlux++;
    Flux[H] = {Nom, {}};
    return H;
}
bool __fastcall FileWriteStreamWriteChunk(Enveloppe*, void*, uint64_t H, const void* Donnees, int32_t Taille)
{
    std::lock_guard<std::recursive_mutex> G(Verrou);
    auto I = Flux.find(H);
    if (I == Flux.end() || Taille < 0)
        return false;
    I->second.second.append(static_cast<const char*>(Donnees), static_cast<size_t>(Taille));
    return true;
}
bool __fastcall FileWriteStreamClose(Enveloppe*, void*, uint64_t H)
{
    std::lock_guard<std::recursive_mutex> G(Verrou);
    auto I = Flux.find(H);
    if (I == Flux.end())
        return false;
    const bool Ok = EcrireFichier(I->second.first.c_str(), I->second.second.data(),
                                  static_cast<int32_t>(I->second.second.size()));
    Ecrire("FileWriteStream %s %u octets -> %s\n", I->second.first.c_str(),
           static_cast<unsigned>(I->second.second.size()), Ok ? "ok" : "ECHEC");
    Flux.erase(I);
    return Ok;
}
bool __fastcall FileWriteStreamCancel(Enveloppe*, void*, uint64_t H)
{
    std::lock_guard<std::recursive_mutex> G(Verrou);
    return Flux.erase(H) != 0;
}

// 13 FileExists, 14 FilePersisted
bool __fastcall FileExists(Enveloppe*, void*, const char* Nom)
{
    WIN32_FILE_ATTRIBUTE_DATA A;
    const bool R = Attributs(Nom, A);
    Ecrire("FileExists %s -> %d\n", Nom ? Nom : "?", R);
    return R;
}
bool __fastcall FilePersisted(Enveloppe*, void*, const char* Nom)
{
    WIN32_FILE_ATTRIBUTE_DATA A;
    return Attributs(Nom, A);
}

// 15 GetFileSize
int32_t __fastcall GetFileSize(Enveloppe*, void*, const char* Nom)
{
    WIN32_FILE_ATTRIBUTE_DATA A;
    const int32_t R = Attributs(Nom, A) ? static_cast<int32_t>(A.nFileSizeLow) : 0;
    Ecrire("GetFileSize %s -> %d\n", Nom ? Nom : "?", R);
    return R;
}

// 16 GetFileTimestamp (secondes Unix)
int64_t __fastcall GetFileTimestamp(Enveloppe*, void*, const char* Nom)
{
    WIN32_FILE_ATTRIBUTE_DATA A;
    if (!Attributs(Nom, A))
        return 0;
    ULARGE_INTEGER U;
    U.LowPart = A.ftLastWriteTime.dwLowDateTime;
    U.HighPart = A.ftLastWriteTime.dwHighDateTime;
    return static_cast<int64_t>(U.QuadPart / 10000000ULL) - 11644473600LL;
}

// 17 GetSyncPlatforms (k_ERemoteStoragePlatformAll)
int __fastcall GetSyncPlatforms(Enveloppe*, void*, const char*) { return -1; }

// 18 GetFileCount, 19 GetFileNameAndSize
int32_t __fastcall GetFileCount(Enveloppe*, void*)
{
    std::lock_guard<std::recursive_mutex> G(Verrou);
    Liste.clear();
    Lister(L"", Liste);
    Ecrire("GetFileCount -> %u\n", static_cast<unsigned>(Liste.size()));
    return static_cast<int32_t>(Liste.size());
}
const char* __fastcall GetFileNameAndSize(Enveloppe*, void*, int I, int32_t* Taille)
{
    std::lock_guard<std::recursive_mutex> G(Verrou);
    if (I < 0 || I >= static_cast<int>(Liste.size()))
    {
        if (Taille)
            *Taille = 0;
        return "";
    }
    if (Taille)
        *Taille = Liste[I].second;
    return Liste[I].first.c_str();
}

// 20 GetQuota : large, sinon le jeu affiche « Périphérique de stockage limité » (il veut 28 Mo de plus
// pour les sauvegardes de chapitres avec un quota de 100 Mo)
bool __fastcall GetQuota(Enveloppe*, void*, uint64_t* Total, uint64_t* Libre)
{
    if (Total)
        *Total = 1ULL << 30;
    if (Libre)
        *Libre = 1ULL << 30;
    return true;
}

// 21 IsCloudEnabledForAccount, 22 IsCloudEnabledForApp, 23 SetCloudEnabledForApp
bool __fastcall IsCloudEnabledForAccount(Enveloppe*, void*) { return true; }
bool __fastcall IsCloudEnabledForApp(Enveloppe*, void*) { return true; }
void __fastcall SetCloudEnabledForApp(Enveloppe*, void*, bool) {}

void PreparerTable()
{
    for (int I = 0; I < NombreEntrees; ++I)
        Table[I] = reinterpret_cast<void*>(Relais[I]);
    void* const Locales[] = {
        reinterpret_cast<void*>(&FileWrite),           reinterpret_cast<void*>(&FileRead),
        reinterpret_cast<void*>(&FileWriteAsync),      reinterpret_cast<void*>(&FileReadAsync),
        reinterpret_cast<void*>(&FileReadAsyncComplete), reinterpret_cast<void*>(&FileForget),
        reinterpret_cast<void*>(&FileDelete),          reinterpret_cast<void*>(&FileShare),
        reinterpret_cast<void*>(&SetSyncPlatforms),    reinterpret_cast<void*>(&FileWriteStreamOpen),
        reinterpret_cast<void*>(&FileWriteStreamWriteChunk), reinterpret_cast<void*>(&FileWriteStreamClose),
        reinterpret_cast<void*>(&FileWriteStreamCancel), reinterpret_cast<void*>(&FileExists),
        reinterpret_cast<void*>(&FilePersisted),       reinterpret_cast<void*>(&GetFileSize),
        reinterpret_cast<void*>(&GetFileTimestamp),    reinterpret_cast<void*>(&GetSyncPlatforms),
        reinterpret_cast<void*>(&GetFileCount),        reinterpret_cast<void*>(&GetFileNameAndSize),
        reinterpret_cast<void*>(&GetQuota),            reinterpret_cast<void*>(&IsCloudEnabledForAccount),
        reinterpret_cast<void*>(&IsCloudEnabledForApp), reinterpret_cast<void*>(&SetCloudEnabledForApp),
    };
    static_assert(sizeof(Locales) / sizeof(Locales[0]) == 24, "méthodes 0 à 23");
    for (int I = 0; I < 24; ++I)
        Table[I] = Locales[I];
}

// Autotest en lecture seule sur la vraie interface : si l'ordre des méthodes est le bon, GetFileCount (18)
// donne le nombre de fichiers du cloud, GetFileNameAndSize (19) des noms lisibles, et GetFileSize (15) et
// FileExists (13) s'accordent avec eux.
void Autotest(void* Vrai)
{
    void** T = *static_cast<void***>(Vrai);
    using FnCount = int32_t(__fastcall*)(void*, void*);
    using FnName = const char*(__fastcall*)(void*, void*, int, int32_t*);
    using FnSize = int32_t(__fastcall*)(void*, void*, const char*);
    using FnExists = bool(__fastcall*)(void*, void*, const char*);
    using FnBool = bool(__fastcall*)(void*, void*);
    const int32_t N = reinterpret_cast<FnCount>(T[18])(Vrai, nullptr);
    Ecrire("autotest (vraie interface, lecture seule) : GetFileCount = %d, IsCloudEnabledForApp = %d\n", N,
           reinterpret_cast<FnBool>(T[22])(Vrai, nullptr));
    for (int I = 0; I < N && I < 4; ++I)
    {
        int32_t Taille = -1;
        const char* Nom = reinterpret_cast<FnName>(T[19])(Vrai, nullptr, I, &Taille);
        if (!Nom)
        {
            Ecrire("  [%d] nom nul\n", I);
            continue;
        }
        Ecrire("  [%d] %s : %d octets ; GetFileSize = %d ; FileExists = %d\n", I, Nom, Taille,
               reinterpret_cast<FnSize>(T[15])(Vrai, nullptr, Nom), reinterpret_cast<FnExists>(T[13])(Vrai, nullptr, Nom));
    }
}

void* Envelopper(void* Vrai, const char* Version)
{
    if (!Vrai || !Version || strcmp(Version, "STEAMREMOTESTORAGE_INTERFACE_VERSION014") != 0)
        return Vrai;
    std::lock_guard<std::recursive_mutex> G(Verrou);
    auto I = Enveloppes.find(Vrai);
    if (I != Enveloppes.end())
        return I->second;
    Autotest(Vrai);
    auto* E = new Enveloppe{Table, Vrai};
    Enveloppes[Vrai] = E;
    Ecrire("t=%lu %s enveloppée (vraie %p, enveloppe %p) ; fichiers dans SaveCloud\n", GetTickCount(), Version, Vrai, E);
    return E;
}

// --- accroches de steam_api.dll -------------------------------------------------------------------------
using FnFindOrCreate = void*(__cdecl*)(int, const char*);
using FnCreate = void*(__cdecl*)(const char*);
FnFindOrCreate VraiFindOrCreate = nullptr;
FnCreate VraiCreate = nullptr;

void* __cdecl FindOrCreate_(int Utilisateur, const char* Version)
{
    return Envelopper(VraiFindOrCreate(Utilisateur, Version), Version);
}
void* __cdecl Create_(const char* Version)
{
    return Envelopper(VraiCreate(Version), Version);
}

template <typename T>
bool AccrocherExe(const char* Fonction, T Nouveau, T& Ancien)
{
    auto* Base = reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
    auto* Nt = reinterpret_cast<IMAGE_NT_HEADERS*>(Base + reinterpret_cast<IMAGE_DOS_HEADER*>(Base)->e_lfanew);
    const IMAGE_DATA_DIRECTORY& Rep = Nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for (auto* I = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(Base + Rep.VirtualAddress); I->Name; ++I)
    {
        if (_stricmp(reinterpret_cast<const char*>(Base + I->Name), "steam_api.dll") != 0 || !I->OriginalFirstThunk)
            continue;
        auto* Noms = reinterpret_cast<IMAGE_THUNK_DATA*>(Base + I->OriginalFirstThunk);
        auto* Adresses = reinterpret_cast<IMAGE_THUNK_DATA*>(Base + I->FirstThunk);
        for (; Noms->u1.AddressOfData; ++Noms, ++Adresses)
        {
            if (IMAGE_SNAP_BY_ORDINAL(Noms->u1.Ordinal) ||
                strcmp(reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(Base + Noms->u1.AddressOfData)->Name, Fonction) != 0)
                continue;
            DWORD Ancienne;
            if (!VirtualProtect(&Adresses->u1.Function, sizeof(void*), PAGE_READWRITE, &Ancienne))
                return false;
            Ancien = reinterpret_cast<T>(Adresses->u1.Function);
            Adresses->u1.Function = reinterpret_cast<uintptr_t>(Nouveau);
            VirtualProtect(&Adresses->u1.Function, sizeof(void*), Ancienne, &Ancienne);
            return true;
        }
    }
    return false;
}

struct Installation
{
    Installation()
    {
        if (!wcsstr(GetCommandLineW(), L"-coopinstance="))
            return;  // installation du joueur : rien n'est accroché
        HMODULE Moi = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&Journal), &Moi);
        wchar_t Ici[MAX_PATH];
        GetModuleFileNameW(Moi, Ici, MAX_PATH);
        if (wchar_t* Fin = wcsrchr(Ici, L'\\'))
            Fin[1] = 0;
        Journal = CreateFileW((std::wstring(Ici) + L"stockage_steam.log").c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                              nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        // Binaries\Win32\ -> racine de la copie
        wchar_t Racine[MAX_PATH];
        GetFullPathNameW((std::wstring(Ici) + L"..\\..\\SaveCloud\\").c_str(), MAX_PATH, Racine, nullptr);
        Dossier = Racine;
        CreateDirectoryW(Dossier.c_str(), nullptr);
        PreparerTable();
        char D[MAX_PATH * 2];
        WideCharToMultiByte(CP_UTF8, 0, Dossier.c_str(), -1, D, sizeof(D), nullptr, nullptr);
        Ecrire("t=%lu stockage_steam : dossier %s\n", GetTickCount(), D);
        Ecrire("accroches : SteamInternal_FindOrCreateUserInterface %d, SteamInternal_CreateInterface %d\n",
               AccrocherExe("SteamInternal_FindOrCreateUserInterface", &FindOrCreate_, VraiFindOrCreate),
               AccrocherExe("SteamInternal_CreateInterface", &Create_, VraiCreate));
    }
} Installation_;
}  // namespace
