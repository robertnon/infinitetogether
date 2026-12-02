// Garde des fichiers du joueur pour les copies de test (actif seulement avec -coopinstance=<X>).
//
// Accroche, dans les tables d'imports de tous les modules chargés (exe, MSVCR90...), les fonctions de fichiers
// de KERNEL32 : CreateFileW/A, DeleteFileW, MoveFileW, MoveFileExW, CopyFileW, SetFileAttributesW, CreateDirectoryW.
// - toute écriture vers Documents\My Games\BioShock Infinite est refusée (ERROR_ACCESS_DENIED) ;
// - chaque ouverture en écriture, refusée ou non, est notée dans garde_fichiers.log (à côté de la DLL),
//   avec les adresses de retour situées dans l'exécutable, pour retrouver l'appelant dans Ghidra.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <psapi.h>

#include <cstdio>
#include <cwchar>
#include <mutex>

namespace
{
std::mutex Verrou;
HANDLE Journal = INVALID_HANDLE_VALUE;
uintptr_t ExeDebut = 0, ExeFin = 0;
wchar_t Protege[64] = {};  // morceau de chemin protégé, en minuscules

using FnCreateFileW = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
using FnCreateFileA = HANDLE(WINAPI*)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
using FnDeleteFileW = BOOL(WINAPI*)(LPCWSTR);
using FnMoveFileExW = BOOL(WINAPI*)(LPCWSTR, LPCWSTR, DWORD);
using FnMoveFileW = BOOL(WINAPI*)(LPCWSTR, LPCWSTR);
using FnCopyFileW = BOOL(WINAPI*)(LPCWSTR, LPCWSTR, BOOL);
using FnSetFileAttributesW = BOOL(WINAPI*)(LPCWSTR, DWORD);
using FnCreateDirectoryW = BOOL(WINAPI*)(LPCWSTR, LPSECURITY_ATTRIBUTES);

FnCreateFileW VraiCreateFileW = nullptr;
FnCreateFileA VraiCreateFileA = nullptr;
FnDeleteFileW VraiDeleteFileW = nullptr;
FnMoveFileExW VraiMoveFileExW = nullptr;
FnMoveFileW VraiMoveFileW = nullptr;
FnCopyFileW VraiCopyFileW = nullptr;
FnSetFileAttributesW VraiSetFileAttributesW = nullptr;
FnCreateDirectoryW VraiCreateDirectoryW = nullptr;

void Ecrire(const char* Format, ...)
{
    if (Journal == INVALID_HANDLE_VALUE)
        return;
    char Ligne[2048];
    va_list A;
    va_start(A, Format);
    const int N = vsnprintf(Ligne, sizeof(Ligne), Format, A);
    va_end(A);
    DWORD Ecrit;
    if (N > 0)
        WriteFile(Journal, Ligne, static_cast<DWORD>(N < (int)sizeof(Ligne) ? N : sizeof(Ligne) - 1), &Ecrit, nullptr);
}

void Utf8(const wchar_t* W, char* Sortie, int Taille)
{
    if (!W || !WideCharToMultiByte(CP_UTF8, 0, W, -1, Sortie, Taille, nullptr, nullptr))
        strcpy_s(Sortie, Taille, "?");
}

// chemin sous Documents\My Games\BioShock Infinite (comparaison sans casse, chemin complet ou relatif résolu)
bool EstProtege(const wchar_t* Chemin)
{
    if (!Chemin || !Protege[0])
        return false;
    wchar_t Complet[MAX_PATH * 2];
    if (!GetFullPathNameW(Chemin, MAX_PATH * 2, Complet, nullptr))
        return false;
    _wcslwr_s(Complet);
    return wcsstr(Complet, Protege) != nullptr;
}

// adresses de retour dans l'exécutable (au plus 8), du plus proche au plus lointain
void Pile(char* Sortie, int Taille)
{
    void* Cadres[32];
    const USHORT N = RtlCaptureStackBackTrace(2, 32, Cadres, nullptr);
    int Pos = 0, Vus = 0;
    Sortie[0] = 0;
    for (USHORT I = 0; I < N && Vus < 8 && Pos < Taille - 12; ++I)
    {
        const uintptr_t A = reinterpret_cast<uintptr_t>(Cadres[I]);
        if (A >= ExeDebut && A < ExeFin)
        {
            Pos += sprintf_s(Sortie + Pos, Taille - Pos, " %08x", static_cast<unsigned>(A));
            ++Vus;
        }
    }
}

void Noter(const char* Quoi, const wchar_t* Chemin, const wchar_t* Autre, bool Refuse, const char* Detail = "")
{
    char C[1024], D[1024], P[128];
    Utf8(Chemin, C, sizeof(C));
    Utf8(Autre, D, sizeof(D));
    Pile(P, sizeof(P));
    std::lock_guard<std::mutex> G(Verrou);
    Ecrire("t=%lu %s%s %s%s%s%s | pile%s\n", GetTickCount(), Refuse ? "REFUS " : "", Quoi, C, Autre ? " -> " : "",
           Autre ? D : "", Detail, P);
}

bool PourEcrire(DWORD Acces, DWORD Disposition)
{
    return (Acces & (GENERIC_WRITE | GENERIC_ALL | FILE_WRITE_DATA | FILE_APPEND_DATA | DELETE)) ||
           Disposition == CREATE_ALWAYS || Disposition == CREATE_NEW || Disposition == TRUNCATE_EXISTING;
}

HANDLE WINAPI CreateFileW_(LPCWSTR Nom, DWORD Acces, DWORD Partage, LPSECURITY_ATTRIBUTES S, DWORD Disposition,
                           DWORD Drapeaux, HANDLE Modele)
{
    if (PourEcrire(Acces, Disposition))
    {
        const bool Refuse = EstProtege(Nom);
        char Detail[64];
        sprintf_s(Detail, " (acces %08lx, disposition %lu)", Acces, Disposition);
        Noter("CreateFileW", Nom, nullptr, Refuse, Detail);
        if (Refuse)
        {
            SetLastError(ERROR_ACCESS_DENIED);
            return INVALID_HANDLE_VALUE;
        }
    }
    return VraiCreateFileW(Nom, Acces, Partage, S, Disposition, Drapeaux, Modele);
}

HANDLE WINAPI CreateFileA_(LPCSTR Nom, DWORD Acces, DWORD Partage, LPSECURITY_ATTRIBUTES S, DWORD Disposition,
                           DWORD Drapeaux, HANDLE Modele)
{
    if (PourEcrire(Acces, Disposition))
    {
        wchar_t Large[MAX_PATH * 2] = L"?";
        if (Nom)
            MultiByteToWideChar(CP_ACP, 0, Nom, -1, Large, MAX_PATH * 2);
        const bool Refuse = EstProtege(Large);
        char Detail[64];
        sprintf_s(Detail, " (acces %08lx, disposition %lu)", Acces, Disposition);
        Noter("CreateFileA", Large, nullptr, Refuse, Detail);
        if (Refuse)
        {
            SetLastError(ERROR_ACCESS_DENIED);
            return INVALID_HANDLE_VALUE;
        }
    }
    return VraiCreateFileA(Nom, Acces, Partage, S, Disposition, Drapeaux, Modele);
}

BOOL WINAPI MoveFileExW_(LPCWSTR De, LPCWSTR Vers, DWORD Drapeaux)
{
    const bool Refuse = EstProtege(De) || EstProtege(Vers);
    Noter("MoveFileExW", De, Vers, Refuse);
    if (Refuse)
    {
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    return VraiMoveFileExW(De, Vers, Drapeaux);
}

BOOL WINAPI DeleteFileW_(LPCWSTR Nom)
{
    const bool Refuse = EstProtege(Nom);
    Noter("DeleteFileW", Nom, nullptr, Refuse);
    if (Refuse)
    {
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    return VraiDeleteFileW(Nom);
}

BOOL WINAPI MoveFileW_(LPCWSTR De, LPCWSTR Vers)
{
    const bool Refuse = EstProtege(De) || EstProtege(Vers);
    Noter("MoveFileW", De, Vers, Refuse);
    if (Refuse)
    {
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    return VraiMoveFileW(De, Vers);
}

BOOL WINAPI CopyFileW_(LPCWSTR De, LPCWSTR Vers, BOOL SiExiste)
{
    const bool Refuse = EstProtege(Vers);
    Noter("CopyFileW", De, Vers, Refuse);
    if (Refuse)
    {
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    return VraiCopyFileW(De, Vers, SiExiste);
}

BOOL WINAPI SetFileAttributesW_(LPCWSTR Nom, DWORD Attributs)
{
    const bool Refuse = EstProtege(Nom);
    char Detail[32];
    sprintf_s(Detail, " (attributs %08lx)", Attributs);
    Noter("SetFileAttributesW", Nom, nullptr, Refuse, Detail);
    if (Refuse)
    {
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    return VraiSetFileAttributesW(Nom, Attributs);
}

BOOL WINAPI CreateDirectoryW_(LPCWSTR Nom, LPSECURITY_ATTRIBUTES S)
{
    const bool Refuse = EstProtege(Nom);
    Noter("CreateDirectoryW", Nom, nullptr, Refuse);
    if (Refuse)
    {
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    return VraiCreateDirectoryW(Nom, S);
}

// remplace, dans la table d'imports du module Base, chaque entrée qui pointe sur Vraie par Nouveau ;
// renvoie le nombre d'entrées remplacées (comparaison par adresse : couvre KERNEL32 et ses redirections api-ms-*)
int AccrocherDans(unsigned char* Base, void* Vraie, void* Nouveau)
{
    auto* Nt = reinterpret_cast<IMAGE_NT_HEADERS*>(Base + reinterpret_cast<IMAGE_DOS_HEADER*>(Base)->e_lfanew);
    const IMAGE_DATA_DIRECTORY& Rep = Nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!Rep.VirtualAddress)
        return 0;
    int N = 0;
    for (auto* I = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(Base + Rep.VirtualAddress); I->Name; ++I)
    {
        for (auto* A = reinterpret_cast<IMAGE_THUNK_DATA*>(Base + I->FirstThunk); A->u1.Function; ++A)
        {
            if (reinterpret_cast<void*>(A->u1.Function) != Vraie)
                continue;
            DWORD Ancienne;
            if (!VirtualProtect(&A->u1.Function, sizeof(void*), PAGE_READWRITE, &Ancienne))
                continue;
            A->u1.Function = reinterpret_cast<uintptr_t>(Nouveau);
            VirtualProtect(&A->u1.Function, sizeof(void*), Ancienne, &Ancienne);
            ++N;
        }
    }
    return N;
}

// accroche Fonction (de KERNEL32) dans tous les modules chargés sauf cette DLL ; Vrai reçoit l'original
template <typename T>
int Accrocher(const char* Fonction, T Nouveau, T& Vrai, HMODULE Moi)
{
    Vrai = reinterpret_cast<T>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), Fonction));
    if (!Vrai)
        return 0;
    HMODULE Modules[512];
    DWORD Taille = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), Modules, sizeof(Modules), &Taille))
        return 0;
    int N = 0;
    for (DWORD I = 0; I < Taille / sizeof(HMODULE) && I < 512; ++I)
    {
        if (Modules[I] != Moi)
            N += AccrocherDans(reinterpret_cast<unsigned char*>(Modules[I]), reinterpret_cast<void*>(Vrai),
                               reinterpret_cast<void*>(Nouveau));
    }
    return N;
}

void ToutAccrocher(HMODULE Moi, const char* Quand)
{
    const int A = Accrocher("CreateFileW", &CreateFileW_, VraiCreateFileW, Moi);
    const int B = Accrocher("CreateFileA", &CreateFileA_, VraiCreateFileA, Moi);
    const int C = Accrocher("DeleteFileW", &DeleteFileW_, VraiDeleteFileW, Moi);
    const int D = Accrocher("MoveFileW", &MoveFileW_, VraiMoveFileW, Moi);
    const int E = Accrocher("MoveFileExW", &MoveFileExW_, VraiMoveFileExW, Moi);
    const int F = Accrocher("CopyFileW", &CopyFileW_, VraiCopyFileW, Moi);
    const int G = Accrocher("SetFileAttributesW", &SetFileAttributesW_, VraiSetFileAttributesW, Moi);
    const int H = Accrocher("CreateDirectoryW", &CreateDirectoryW_, VraiCreateDirectoryW, Moi);
    std::lock_guard<std::mutex> V(Verrou);
    Ecrire("t=%lu entrées accrochées %s : CreateFileW %d, CreateFileA %d, DeleteFileW %d, MoveFileW %d, "
           "MoveFileExW %d, CopyFileW %d, SetFileAttributesW %d, CreateDirectoryW %d\n",
           GetTickCount(), Quand, A, B, C, D, E, F, G, H);
}

DWORD WINAPI DeuxiemePassage(LPVOID Moi)
{
    ToutAccrocher(static_cast<HMODULE>(Moi), "après le chargement");
    return 0;
}

struct Installation
{
    Installation()
    {
        if (!wcsstr(GetCommandLineW(), L"-coopinstance="))
            return;  // installation du joueur : rien n'est accroché
        auto* Base = reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
        auto* Nt = reinterpret_cast<IMAGE_NT_HEADERS*>(Base + reinterpret_cast<IMAGE_DOS_HEADER*>(Base)->e_lfanew);
        ExeDebut = reinterpret_cast<uintptr_t>(Base);
        ExeFin = ExeDebut + Nt->OptionalHeader.SizeOfImage;

        // tout chemin qui contient ce morceau (Documents, même déplacé) ; les copies de test n'en ont pas
        wcscpy_s(Protege, L"\\my games\\bioshock infinite");

        HMODULE Moi = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&Journal), &Moi);
        wchar_t Chemin[MAX_PATH];
        GetModuleFileNameW(Moi, Chemin, MAX_PATH);
        if (wchar_t* Fin = wcsrchr(Chemin, L'\\'))
            wcscpy_s(Fin + 1, MAX_PATH - (Fin + 1 - Chemin), L"garde_fichiers.log");
        Journal = ::CreateFileW(Chemin, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);

        char P[MAX_PATH * 2];
        Utf8(Protege, P, sizeof(P));
        Ecrire("t=%lu garde_fichiers : dossier protégé %s\n", GetTickCount(), P);
        ToutAccrocher(Moi, "au chargement");
        // les modules chargés après cette DLL (MSVCR90...) : deuxième passage dès que le chargeur a fini
        if (HANDLE Fil = CreateThread(nullptr, 0, DeuxiemePassage, Moi, 0, nullptr))
            CloseHandle(Fil);
    }
} Installation_;
}  // namespace
