// Proxy dinput8.dll des copies de test : chargé dès le lancement (import direct de l'exécutable), il pose le
// garde des fichiers (garde_fichiers.cpp) avant que le jeu lise ou écrive sa config. d3d11.dll (bi_sonde) n'est
// chargé qu'environ 1,7 s plus tard. DirectInput8Create est transmis au dinput8.dll du système.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <unknwn.h>

namespace
{
using FnDirectInput8Create = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);

FnDirectInput8Create Systeme()
{
    static FnDirectInput8Create F = nullptr;
    if (!F)
    {
        wchar_t Chemin[MAX_PATH];
        GetSystemDirectoryW(Chemin, MAX_PATH);
        wcscat_s(Chemin, L"\\dinput8.dll");
        if (HMODULE M = LoadLibraryW(Chemin))
            F = reinterpret_cast<FnDirectInput8Create>(GetProcAddress(M, "DirectInput8Create"));
    }
    return F;
}
}  // namespace

extern "C" HRESULT WINAPI Garde_DirectInput8Create(HINSTANCE Instance, DWORD Version, REFIID Iid, LPVOID* Sortie,
                                                    LPUNKNOWN Externe)
{
    const FnDirectInput8Create F = Systeme();
    return F ? F(Instance, Version, Iid, Sortie, Externe) : E_FAIL;
}
