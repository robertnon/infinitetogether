// Copies de test lancées avec -coopsansfocus : le jeu ne prend pas le premier plan tout seul ; la fenêtre où
// travaillait le joueur passait derrière. Deux gardes :
// - un crochet WH_CBT sur le thread principal (celui de la fenêtre du jeu) refuse, pendant les DureeGarde premières
//   secondes (démarrage et menus), toute activation qui ne vient ni d'un clic dans la copie ni d'Alt+Tab, quelle que
//   soit son origine (Windows active de lui-même la première fenêtre d'un processus lancé depuis l'application au
//   premier plan) ;
// - ShowWindow, SetActiveWindow, SetFocus et SetWindowPos, appelés par le jeu tant qu'aucune de ses fenêtres n'est au
//   premier plan, sont rendus non activants (accrochés dans la table d'imports de tous les modules sauf cette DLL,
//   comme garde_fichiers.cpp).
// Une fois la copie au premier plan (le joueur a cliqué dedans), tout passe tel quel.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>

namespace
{
using FnShowWindow = BOOL(WINAPI*)(HWND, int);
using FnSetActiveWindow = HWND(WINAPI*)(HWND);
using FnSetFocus = HWND(WINAPI*)(HWND);
using FnSetWindowPos = BOOL(WINAPI*)(HWND, HWND, int, int, int, int, UINT);
FnShowWindow VraiShowWindow = nullptr;
FnSetActiveWindow VraiSetActiveWindow = nullptr;
FnSetFocus VraiSetFocus = nullptr;
FnSetWindowPos VraiSetWindowPos = nullptr;

constexpr ULONGLONG DureeGarde = 120000;  // ms
ULONGLONG Debut = 0;
HHOOK Crochet = nullptr;

bool AuPremierPlan()
{
    DWORD Processus = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &Processus);
    return Processus == GetCurrentProcessId();
}

LRESULT CALLBACK Cbt(int Code, WPARAM W, LPARAM L)
{
    if (Code == HCBT_ACTIVATE && GetTickCount64() - Debut < DureeGarde)
    {
        const auto* Activation = reinterpret_cast<const CBTACTIVATESTRUCT*>(L);
        const bool Joueur = (Activation && Activation->fMouse) || (GetAsyncKeyState(VK_MENU) & 0x8000);
        if (!Joueur && !AuPremierPlan())
            return 1;  // activation refusée
    }
    return CallNextHookEx(Crochet, Code, W, L);
}

BOOL WINAPI ShowWindow_(HWND Fenetre, int Commande)
{
    if (!AuPremierPlan())
        switch (Commande)
        {
        case SW_SHOWNORMAL:
        case SW_SHOW:
        case SW_SHOWDEFAULT:
            Commande = SW_SHOWNA;
            break;
        case SW_RESTORE:
        case SW_SHOWMAXIMIZED:
            Commande = SW_SHOWNOACTIVATE;
            break;
        case SW_MINIMIZE:
        case SW_SHOWMINIMIZED:
            Commande = SW_SHOWMINNOACTIVE;
            break;
        default:
            break;
        }
    return VraiShowWindow(Fenetre, Commande);
}

HWND WINAPI SetActiveWindow_(HWND Fenetre)
{
    return AuPremierPlan() ? VraiSetActiveWindow(Fenetre) : GetActiveWindow();
}

HWND WINAPI SetFocus_(HWND Fenetre)
{
    return AuPremierPlan() ? VraiSetFocus(Fenetre) : GetFocus();
}

BOOL WINAPI SetWindowPos_(HWND Fenetre, HWND Apres, int X, int Y, int L, int H, UINT Drapeaux)
{
    if (!AuPremierPlan())
    {
        Drapeaux |= SWP_NOACTIVATE;
        if (Apres == HWND_TOP || Apres == HWND_TOPMOST)
            Drapeaux |= SWP_NOZORDER;
    }
    return VraiSetWindowPos(Fenetre, Apres, X, Y, L, H, Drapeaux);
}

// remplace, dans la table d'imports du module Base, chaque entrée qui pointe sur Vraie par Nouveau
int AccrocherDans(unsigned char* Base, void* Vraie, void* Nouveau)
{
    auto* Nt = reinterpret_cast<IMAGE_NT_HEADERS*>(Base + reinterpret_cast<IMAGE_DOS_HEADER*>(Base)->e_lfanew);
    const IMAGE_DATA_DIRECTORY& Rep = Nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!Rep.VirtualAddress)
        return 0;
    int N = 0;
    for (auto* I = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(Base + Rep.VirtualAddress); I->Name; ++I)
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
    return N;
}

int Accrocher(void* Vraie, void* Nouveau, HMODULE Moi)
{
    HMODULE Modules[512];
    DWORD Taille = 0;
    if (!Vraie || !K32EnumProcessModules(GetCurrentProcess(), Modules, sizeof(Modules), &Taille))
        return 0;
    int N = 0;
    for (DWORD I = 0; I < Taille / sizeof(HMODULE) && I < 512; ++I)
        if (Modules[I] != Moi)
            N += AccrocherDans(reinterpret_cast<unsigned char*>(Modules[I]), Vraie, Nouveau);
    return N;
}

void ToutAccrocher(HMODULE Moi)
{
    Accrocher(reinterpret_cast<void*>(VraiShowWindow), reinterpret_cast<void*>(&ShowWindow_), Moi);
    Accrocher(reinterpret_cast<void*>(VraiSetActiveWindow), reinterpret_cast<void*>(&SetActiveWindow_), Moi);
    Accrocher(reinterpret_cast<void*>(VraiSetFocus), reinterpret_cast<void*>(&SetFocus_), Moi);
    Accrocher(reinterpret_cast<void*>(VraiSetWindowPos), reinterpret_cast<void*>(&SetWindowPos_), Moi);
}

DWORD WINAPI DeuxiemePassage(LPVOID Moi)
{
    ToutAccrocher(static_cast<HMODULE>(Moi));
    return 0;
}

struct Installation
{
    Installation()
    {
        if (!wcsstr(GetCommandLineW(), L"-coopsansfocus"))
            return;  // installation du joueur, ou copie lancée sans l'option : rien n'est accroché
        const HMODULE User32 = GetModuleHandleW(L"user32.dll");  // importé par l'exécutable : déjà chargé
        if (!User32)
            return;
        VraiShowWindow = reinterpret_cast<FnShowWindow>(GetProcAddress(User32, "ShowWindow"));
        VraiSetActiveWindow = reinterpret_cast<FnSetActiveWindow>(GetProcAddress(User32, "SetActiveWindow"));
        VraiSetFocus = reinterpret_cast<FnSetFocus>(GetProcAddress(User32, "SetFocus"));
        VraiSetWindowPos = reinterpret_cast<FnSetWindowPos>(GetProcAddress(User32, "SetWindowPos"));
        if (!VraiShowWindow || !VraiSetActiveWindow || !VraiSetFocus || !VraiSetWindowPos)
            return;
        HMODULE Moi = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&AuPremierPlan), &Moi);
        Debut = GetTickCount64();
        Crochet = SetWindowsHookExW(WH_CBT, Cbt, nullptr, GetCurrentThreadId());
        ToutAccrocher(Moi);
        // modules chargés après cette DLL : deuxième passage dès que le chargeur a fini
        if (HANDLE Fil = CreateThread(nullptr, 0, DeuxiemePassage, Moi, 0, nullptr))
            CloseHandle(Fil);
    }
} Installation_;
}  // namespace
