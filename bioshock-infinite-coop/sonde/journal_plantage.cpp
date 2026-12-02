// Journal des plantages des copies de test (actif seulement avec -coopinstance=<X>) : plantage.log à côté de la DLL.
//
// Le gestionnaire d'erreurs du jeu affiche une pile fausse (« AK::MemoryMgr::SetMonitoring », le symbole exporté le
// plus proche). On note donc nous-mêmes, à la première chance, chaque violation d'accès ou exception grave :
// adresse fautive, adresse lue ou écrite, registres, et les valeurs de la pile qui pointent dans le code de l'exécutable
// (adresses de retour probables, à décompiler dans Ghidra).
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdio>

namespace
{
HANDLE Journal = INVALID_HANDLE_VALUE;
uintptr_t CodeDebut = 0, CodeFin = 0;
volatile LONG Notes = 0;
thread_local bool EnLecture = false;

// module (DLL ou exe) qui contient une adresse : base et taille de son image, nom court ; faux si aucun
bool ModuleDe(const void* A, uintptr_t& Base, uintptr_t& Taille, wchar_t (&Nom)[MAX_PATH])
{
    HMODULE H = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(A), &H) || !H)
        return false;
    Base = reinterpret_cast<uintptr_t>(H);
    const auto* Dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(Base);
    const auto* Nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(Base + Dos->e_lfanew);
    Taille = Nt->OptionalHeader.SizeOfImage;
    wchar_t Chemin[MAX_PATH] = {};
    GetModuleFileNameW(H, Chemin, MAX_PATH);
    const wchar_t* Court = wcsrchr(Chemin, L'\\');
    wcsncpy_s(Nom, Court ? Court + 1 : Chemin, _TRUNCATE);
    return true;
}

void Ecrire(const char* Format, ...)
{
    char Ligne[1024];
    va_list A;
    va_start(A, Format);
    const int N = vsnprintf(Ligne, sizeof(Ligne), Format, A);
    va_end(A);
    DWORD E;
    if (N > 0)
        WriteFile(Journal, Ligne, static_cast<DWORD>(N < (int)sizeof(Ligne) ? N : sizeof(Ligne) - 1), &E, nullptr);
}

// Objets du moteur repérés près du plantage (mêmes adresses que bi_sonde/pilote.cpp : GObjects, GNames ; UObject :
// indice +04, Outer +14, Name +18, Class +20). Un pointeur est un objet si GObjects[son indice] le désigne.
constexpr uintptr_t AdrGObjects = 0x0138c15c, AdrGNames = 0x0139dfec;

bool EstObjet(uintptr_t V)
{
    __try
    {
        if (V < 0x10000 || (V & 3))
            return false;
        const int I = *reinterpret_cast<const int*>(V + 4);
        return I >= 0 && I < *reinterpret_cast<const int*>(AdrGObjects + 4) &&
               (*reinterpret_cast<uintptr_t* const*>(AdrGObjects))[I] == V;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

void EcrireNom(uintptr_t O)
{
    __try
    {
        const int N = *reinterpret_cast<const int*>(O + 0x18);
        const uintptr_t Entree = (*reinterpret_cast<uintptr_t* const*>(AdrGNames))[N];
        if (*reinterpret_cast<const int*>(Entree + 8) & 1)
            Ecrire("%ls", reinterpret_cast<const wchar_t*>(Entree + 0x10));
        else
            Ecrire("%s", reinterpret_cast<const char*>(Entree + 0x10));
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        Ecrire("?");
    }
}

void EcrireObjet(const char* Ou, uintptr_t O)
{
    Ecrire("\n  %s %08x : ", Ou, static_cast<unsigned>(O));
    uintptr_t Chaine[6];
    int N = 0;
    __try
    {
        for (uintptr_t P = O; P && N < 6; P = *reinterpret_cast<const uintptr_t*>(P + 0x14))
            Chaine[N++] = P;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    for (int I = N - 1; I >= 0; --I)
    {
        EcrireNom(Chaine[I]);
        if (I)
            Ecrire(".");
    }
    __try
    {
        Ecrire(" (classe ");
        EcrireNom(*reinterpret_cast<const uintptr_t*>(O + 0x20));
        Ecrire(")");
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

// registres, mots pointés par les registres (un niveau) et pile : objets du moteur, au plus 24, sans doublon
void EcrireObjetsProches(const CONTEXT* C)
{
    uintptr_t Vus[24];
    int N = 0;
    auto Voir = [&](const char* Ou, uintptr_t V) {
        if (N >= 24 || !EstObjet(V))
            return;
        for (int I = 0; I < N; ++I)
            if (Vus[I] == V)
                return;
        Vus[N++] = V;
        EcrireObjet(Ou, V);
    };
    const struct { const char* Nom; uintptr_t V; } Registres[] = {
        {"eax", C->Eax}, {"ebx", C->Ebx}, {"ecx", C->Ecx}, {"edx", C->Edx}, {"esi", C->Esi}, {"edi", C->Edi},
        {"ebp", C->Ebp}};
    for (const auto& R : Registres)
        Voir(R.Nom, R.V);
    for (const auto& R : Registres)
        for (uintptr_t D = 0; D < 0x80; D += 4)
        {
            uintptr_t V = 0;
            __try
            {
                V = *reinterpret_cast<const uintptr_t*>(R.V + D);
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                break;
            }
            Voir(R.Nom, V);
        }
    for (uintptr_t D = 0; D < 0x400; D += 4)
    {
        uintptr_t V = 0;
        __try
        {
            V = *reinterpret_cast<const uintptr_t*>(C->Esp + D);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            break;
        }
        Voir("pile", V);
    }
}

LONG CALLBACK Gestionnaire(EXCEPTION_POINTERS* E)
{
    if (EnLecture)
        return EXCEPTION_CONTINUE_SEARCH;  // nos propres lectures prudentes (EcrireObjetsProches) : leur __except suffit
    const DWORD Code = E->ExceptionRecord->ExceptionCode;
    if (Code != EXCEPTION_ACCESS_VIOLATION && Code != EXCEPTION_ILLEGAL_INSTRUCTION && Code != EXCEPTION_STACK_OVERFLOW &&
        Code != EXCEPTION_INT_DIVIDE_BY_ZERO && Code != EXCEPTION_PRIV_INSTRUCTION)
        return EXCEPTION_CONTINUE_SEARCH;
    if (InterlockedIncrement(&Notes) > 8)
        return EXCEPTION_CONTINUE_SEARCH;
    const CONTEXT* C = E->ContextRecord;
    Ecrire("t=%lu thread %lu exception %08lx à %p", GetTickCount(), GetCurrentThreadId(), Code,
           E->ExceptionRecord->ExceptionAddress);
    if (Code == EXCEPTION_ACCESS_VIOLATION && E->ExceptionRecord->NumberParameters >= 2)
        Ecrire(" (%s %p)", E->ExceptionRecord->ExceptionInformation[0] ? "écriture" : "lecture",
               reinterpret_cast<void*>(E->ExceptionRecord->ExceptionInformation[1]));
    // module fautif et décalage dans son image (une DLL est chargée à une adresse différente à chaque lancement : le
    // décalage se retrouve dans sa carte, sonde\build\d3d11.map pour la nôtre, adresse préférée 0x10000000)
    uintptr_t ModBase = 0, ModTaille = 0;
    wchar_t ModNom[MAX_PATH] = {};
    const bool Module = ModuleDe(E->ExceptionRecord->ExceptionAddress, ModBase, ModTaille, ModNom);
    if (Module)
        Ecrire(" [%ls+%x]", ModNom,
               static_cast<unsigned>(reinterpret_cast<uintptr_t>(E->ExceptionRecord->ExceptionAddress) - ModBase));
    Ecrire("\n  eax=%08lx ebx=%08lx ecx=%08lx edx=%08lx esi=%08lx edi=%08lx ebp=%08lx esp=%08lx\n  pile (exe) :", C->Eax,
           C->Ebx, C->Ecx, C->Edx, C->Esi, C->Edi, C->Ebp, C->Esp);
    // valeurs de la pile qui pointent dans le code de l'exécutable : adresses de retour probables
    MEMORY_BASIC_INFORMATION M;
    const uintptr_t Bas = C->Esp;
    if (VirtualQuery(reinterpret_cast<void*>(Bas), &M, sizeof(M)))
    {
        const uintptr_t Haut = reinterpret_cast<uintptr_t>(M.BaseAddress) + M.RegionSize;
        int Vus = 0;
        for (uintptr_t P = Bas; P + 4 <= Haut && P < Bas + 0x4000 && Vus < 24; P += 4)
        {
            const uintptr_t V = *reinterpret_cast<const uintptr_t*>(P);
            if (V >= CodeDebut && V < CodeFin)
            {
                Ecrire(" %08x", static_cast<unsigned>(V));
                ++Vus;
            }
        }
    }
    // dans une DLL : aussi les valeurs de la pile qui pointent dans son image (décalages, adresses de retour probables)
    if (Module && (ModBase >= CodeFin || ModBase + ModTaille <= CodeDebut) &&
        VirtualQuery(reinterpret_cast<void*>(Bas), &M, sizeof(M)))
    {
        Ecrire("\n  pile (%ls) :", ModNom);
        const uintptr_t Haut = reinterpret_cast<uintptr_t>(M.BaseAddress) + M.RegionSize;
        int Vus = 0;
        for (uintptr_t P = Bas; P + 4 <= Haut && P < Bas + 0x4000 && Vus < 16; P += 4)
        {
            const uintptr_t V = *reinterpret_cast<const uintptr_t*>(P);
            if (V > ModBase + 0x1000 && V < ModBase + ModTaille)
            {
                Ecrire(" +%x", static_cast<unsigned>(V - ModBase));
                ++Vus;
            }
        }
    }
    Ecrire("\n  objets du moteur proches :");
    EnLecture = true;
    EcrireObjetsProches(C);
    EnLecture = false;
    Ecrire("\n");
    return EXCEPTION_CONTINUE_SEARCH;
}

struct Installation
{
    Installation()
    {
        if (!wcsstr(GetCommandLineW(), L"-coopinstance="))
            return;
        auto* Base = reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
        auto* Nt = reinterpret_cast<IMAGE_NT_HEADERS*>(Base + reinterpret_cast<IMAGE_DOS_HEADER*>(Base)->e_lfanew);
        CodeDebut = reinterpret_cast<uintptr_t>(Base) + Nt->OptionalHeader.BaseOfCode;
        CodeFin = CodeDebut + Nt->OptionalHeader.SizeOfCode;
        HMODULE Moi = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&Journal), &Moi);
        wchar_t Chemin[MAX_PATH];
        GetModuleFileNameW(Moi, Chemin, MAX_PATH);
        if (wchar_t* Fin = wcsrchr(Chemin, L'\\'))
            wcscpy_s(Fin + 1, MAX_PATH - (Fin + 1 - Chemin), L"plantage.log");
        Journal = CreateFileW(Chemin, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (Journal != INVALID_HANDLE_VALUE)
            AddVectoredExceptionHandler(1, Gestionnaire);
    }
} Installation_;
}  // namespace
