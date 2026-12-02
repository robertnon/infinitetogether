// Proxy d3d11.dll + accroche PeekMessageW sur le thread principal du jeu pour Pilote::TickJeu().
// Implémentation propre compatible avec sonde/coop.cpp et sonde/tube_par_copie.h.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

namespace Pilote
{
void TickJeu();
void EnfilerRequete(const char* Ligne, char* Reponse, size_t Cap, HANDLE Pret);
}  // namespace Pilote

namespace
{
HMODULE VraiD3D11 = nullptr;
std::mutex VerrouD3D11;

HMODULE ChargerSystemeD3D11()
{
    std::lock_guard<std::mutex> G(VerrouD3D11);
    if (!VraiD3D11)
    {
        wchar_t Chemin[MAX_PATH];
        GetSystemDirectoryW(Chemin, MAX_PATH);
        wcscat_s(Chemin, L"\\d3d11.dll");
        VraiD3D11 = LoadLibraryW(Chemin);
    }
    return VraiD3D11;
}

FARPROC ProcD3D11(const char* Nom)
{
    HMODULE M = ChargerSystemeD3D11();
    return M ? GetProcAddress(M, Nom) : nullptr;
}

using FnPeekMessageW = BOOL(WINAPI*)(LPMSG, HWND, UINT, UINT, UINT);
FnPeekMessageW VraiPeekMessageW = nullptr;
std::atomic<DWORD> ThreadPrincipal{0};
std::atomic<bool> AccrochePosee{false};
std::atomic<bool> EnTick{false};

BOOL CALLBACK TrouverFenetreJeu(HWND H, LPARAM L)
{
    DWORD Pid = 0;
    const DWORD Tid = GetWindowThreadProcessId(H, &Pid);
    if (Pid == GetCurrentProcessId())
    {
        wchar_t Cls[64] = {};
        if (GetClassNameW(H, Cls, 64) && wcscmp(Cls, L"LaunchUnrealUWindowsClient") == 0)
        {
            *reinterpret_cast<DWORD*>(L) = Tid;
            return FALSE;
        }
    }
    return TRUE;
}

bool EstThreadJeu()
{
    const DWORD Courant = GetCurrentThreadId();
    DWORD Attendu = ThreadPrincipal.load(std::memory_order_acquire);
    if (Attendu == Courant)
        return true;
    if (Attendu != 0)
        return false;
    DWORD Trouve = 0;
    EnumWindows(TrouverFenetreJeu, reinterpret_cast<LPARAM>(&Trouve));
    if (Trouve != 0)
    {
        DWORD Z = 0;
        ThreadPrincipal.compare_exchange_strong(Z, Trouve, std::memory_order_release);
        return ThreadPrincipal.load(std::memory_order_acquire) == Courant;
    }
    return false;
}

BOOL WINAPI HookedPeekMessageW(LPMSG lpMsg, HWND hWnd, UINT wMsgFilterMin, UINT wMsgFilterMax, UINT wRemoveMsg)
{
    const BOOL Ret = VraiPeekMessageW(lpMsg, hWnd, wMsgFilterMin, wMsgFilterMax, wRemoveMsg);
    if (EstThreadJeu() && !EnTick.load(std::memory_order_relaxed))
    {
        static LARGE_INTEGER Freq{};
        static LARGE_INTEGER Dernier{};
        if (!Freq.QuadPart)
            QueryPerformanceFrequency(&Freq);
        LARGE_INTEGER Maintenant;
        QueryPerformanceCounter(&Maintenant);
        const double Ecoule = Dernier.QuadPart ? static_cast<double>(Maintenant.QuadPart - Dernier.QuadPart) / Freq.QuadPart : 1.0;
        // Exécute une fois à la fin du pompage d'image (!Ret), ou toutes les 16 ms si le flux de messages ne s'arrête pas
        if ((!Ret && Ecoule >= 0.002) || Ecoule >= 0.016)
        {
            EnTick.store(true, std::memory_order_relaxed);
            Dernier = Maintenant;
            Pilote::TickJeu();
            EnTick.store(false, std::memory_order_relaxed);
        }
    }
    return Ret;
}

bool AccrocherIAT(HMODULE Module, void* Cible, void* Remplacement)
{
    if (!Module || !Cible)
        return false;
    auto* Base = reinterpret_cast<unsigned char*>(Module);
    auto* Dos = reinterpret_cast<IMAGE_DOS_HEADER*>(Base);
    if (Dos->e_magic != IMAGE_DOS_SIGNATURE)
        return false;
    auto* Nt = reinterpret_cast<IMAGE_NT_HEADERS*>(Base + Dos->e_lfanew);
    if (Nt->Signature != IMAGE_NT_SIGNATURE)
        return false;
    const IMAGE_DATA_DIRECTORY& Rep = Nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!Rep.VirtualAddress)
        return false;
    bool Fait = false;
    for (auto* Imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(Base + Rep.VirtualAddress); Imp->Name; ++Imp)
    {
        for (auto* Thunk = reinterpret_cast<IMAGE_THUNK_DATA*>(Base + Imp->FirstThunk); Thunk->u1.Function; ++Thunk)
        {
            if (reinterpret_cast<void*>(Thunk->u1.Function) == Cible)
            {
                DWORD Anc = 0;
                if (VirtualProtect(&Thunk->u1.Function, sizeof(void*), PAGE_READWRITE, &Anc))
                {
                    Thunk->u1.Function = reinterpret_cast<uintptr_t>(Remplacement);
                    VirtualProtect(&Thunk->u1.Function, sizeof(void*), Anc, &Anc);
                    Fait = true;
                }
            }
        }
    }
    return Fait;
}

void InstallerAccroche()
{
    if (AccrochePosee.exchange(true))
        return;
    const HMODULE User32 = GetModuleHandleW(L"user32.dll");
    if (!User32)
        return;
    VraiPeekMessageW = reinterpret_cast<FnPeekMessageW>(GetProcAddress(User32, "PeekMessageW"));
    if (!VraiPeekMessageW)
        return;
    AccrocherIAT(GetModuleHandleW(nullptr), reinterpret_cast<void*>(VraiPeekMessageW),
                 reinterpret_cast<void*>(&HookedPeekMessageW));
}

#ifndef COOP_JOUEUR
DWORD WINAPI FilTubeClient(LPVOID Param)
{
    HANDLE Tube = static_cast<HANDLE>(Param);
    char Tampon[8192];
    std::string Reste;
    DWORD Lu = 0;
    while (ReadFile(Tube, Tampon, sizeof(Tampon), &Lu, nullptr) && Lu > 0)
    {
        Reste.append(Tampon, Lu);
        size_t Pos = 0;
        while ((Pos = Reste.find('\n')) != std::string::npos)
        {
            std::string Ligne = Reste.substr(0, Pos);
            Reste.erase(0, Pos + 1);
            if (!Ligne.empty() && Ligne.back() == '\r')
                Ligne.pop_back();
            if (Ligne.empty())
                continue;
            char Reponse[65536] = {};
            HANDLE Ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (Ev)
            {
                Pilote::EnfilerRequete(Ligne.c_str(), Reponse, sizeof(Reponse), Ev);
                WaitForSingleObject(Ev, 15000);
                CloseHandle(Ev);
            }
            if (!Reponse[0])
                strcpy_s(Reponse, "{\"erreur\":\"delai depasse\"}");
            std::string Out = std::string(Reponse) + "\n";
            DWORD Ecrit = 0;
            WriteFile(Tube, Out.data(), static_cast<DWORD>(Out.size()), &Ecrit, nullptr);
        }
    }
    FlushFileBuffers(Tube);
    DisconnectNamedPipe(Tube);
    CloseHandle(Tube);
    return 0;
}

DWORD WINAPI FilServeurTube(LPVOID)
{
    for (;;)
    {
        HANDLE Tube = CreateNamedPipeW(L"\\\\.\\pipe\\bi_sonde",
                                       PIPE_ACCESS_DUPLEX,
                                       PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
                                       PIPE_UNLIMITED_INSTANCES,
                                       65536, 65536, 0, nullptr);
        if (Tube == INVALID_HANDLE_VALUE)
            return 0;
        const BOOL Ok = ConnectNamedPipe(Tube, nullptr) ? TRUE : (GetLastError() == ERROR_PIPE_CONNECTED);
        if (!Ok)
        {
            CloseHandle(Tube);
            continue;
        }
        if (HANDLE C = CreateThread(nullptr, 0, FilTubeClient, Tube, 0, nullptr))
            CloseHandle(C);
        else
            CloseHandle(Tube);
    }
}
#endif

DWORD WINAPI FilInitialisation(LPVOID)
{
    InstallerAccroche();
#ifndef COOP_JOUEUR
    if (HANDLE T = CreateThread(nullptr, 0, FilServeurTube, nullptr, 0, nullptr))
        CloseHandle(T);
#endif
    return 0;
}
}  // namespace

extern "C" BOOL WINAPI DllMain(HINSTANCE Instance, DWORD Raison, LPVOID)
{
    if (Raison == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(Instance);
        if (HANDLE T = CreateThread(nullptr, 0, FilInitialisation, nullptr, 0, nullptr))
            CloseHandle(T);
    }
    return TRUE;
}

using FnD3D11CreateDevice = HRESULT(WINAPI*)(void*, int, HMODULE, UINT, const void*, UINT, UINT, void**, void*, void**);
using FnD3D11CreateDeviceAndSwapChain = HRESULT(WINAPI*)(void*, int, HMODULE, UINT, const void*, UINT, UINT, const void*, void**, void**, void*, void**);

extern "C" HRESULT WINAPI Sonde_D3D11CreateDevice(void* Adapter, int DriverType, HMODULE Software, UINT Flags,
                                                  const void* FeatureLevels, UINT NumLevels, UINT SDKVersion,
                                                  void** Device, void* FeatureLevel, void** ImmediateContext)
{
    InstallerAccroche();
    auto F = reinterpret_cast<FnD3D11CreateDevice>(ProcD3D11("D3D11CreateDevice"));
    return F ? F(Adapter, DriverType, Software, Flags, FeatureLevels, NumLevels, SDKVersion, Device, FeatureLevel, ImmediateContext)
             : E_FAIL;
}

extern "C" HRESULT WINAPI Sonde_D3D11CreateDeviceAndSwapChain(void* Adapter, int DriverType, HMODULE Software, UINT Flags,
                                                              const void* FeatureLevels, UINT NumLevels, UINT SDKVersion,
                                                              const void* SwapChainDesc, void** SwapChain, void** Device,
                                                              void* FeatureLevel, void** ImmediateContext)
{
    InstallerAccroche();
    auto F = reinterpret_cast<FnD3D11CreateDeviceAndSwapChain>(ProcD3D11("D3D11CreateDeviceAndSwapChain"));
    return F ? F(Adapter, DriverType, Software, Flags, FeatureLevels, NumLevels, SDKVersion, SwapChainDesc, SwapChain,
                 Device, FeatureLevel, ImmediateContext)
             : E_FAIL;
}

#define SONDE_FORWARD(Nom)                                        \
    static FARPROC WINAPI Get_##Nom()                             \
    {                                                             \
        static FARPROC F = nullptr;                               \
        if (!F) F = ProcD3D11(#Nom);                              \
        return F;                                                 \
    }                                                             \
    extern "C" __declspec(naked) void Sonde_##Nom()               \
    {                                                             \
        __asm { call Get_##Nom }                                  \
        __asm { jmp eax }                                         \
    }

SONDE_FORWARD(D3D11CoreCreateDevice)
SONDE_FORWARD(D3D11CoreCreateLayeredDevice)
SONDE_FORWARD(D3D11CoreGetLayeredDeviceSize)
SONDE_FORWARD(D3D11CoreRegisterLayers)
SONDE_FORWARD(D3D11CreateDeviceForD3D12)
SONDE_FORWARD(D3D11On12CreateDevice)
