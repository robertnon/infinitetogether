// Couche de réflexion UE3 et pont de commandes pour BioShock Infinite (build Steam 10404041).
// Incluse directement par sonde/coop.cpp (#define TickJeu TickJeu_Pilote / #include "pilote.cpp").
#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

// Adresses vérifiées sur BioShockInfinite.exe (Steam build 10404041, base fixe 0x00400000, sans ASLR)
constexpr uintptr_t AdrGWorld = 0x013AC3EC;
constexpr uintptr_t AdrGNames = 0x0139DFEC;
constexpr uintptr_t AdrGObjects = 0x0138C15C;
constexpr uintptr_t AdrProcessEvent = 0x004CFE70;
constexpr uintptr_t AdrFNameCtor = 0x004BD2D0;
constexpr uintptr_t AdrReallocPilote = 0x00482AB0;

// Décalages UE3 vérifiés sur BioShockInfinite.exe
constexpr uintptr_t OfsOuter = 0x14;
constexpr uintptr_t OfsName = 0x18;
constexpr uintptr_t OfsClass = 0x20;
constexpr uintptr_t OfsNext = 0x28;
constexpr uintptr_t OfsSuper = 0x34;
constexpr uintptr_t OfsChildren = 0x38;
constexpr uintptr_t OfsElementSize = 0x30;
constexpr uintptr_t OfsPropertyFlags = 0x34;
constexpr uintptr_t OfsOffset = 0x48;
constexpr uintptr_t OfsInner = 0x58;
constexpr uintptr_t OfsParmsSize = 0x82;

constexpr unsigned RF_ClassDefaultObject = 0x0200;
constexpr unsigned RF_ArchetypeObject = 0x0400;

template <typename T>
inline T& A(uintptr_t Adr)
{
    return *reinterpret_cast<T*>(Adr);
}

inline bool PtrPlausible(uintptr_t P)
{
    return P >= 0x10000 && P < 0xFFFE0000u;
}

inline int NombreObjets()
{
    const uintptr_t Data = A<uintptr_t>(AdrGObjects);
    const int Num = A<int>(AdrGObjects + 4);
    return (PtrPlausible(Data) && Num > 0 && Num < 2000000) ? Num : 0;
}

inline uintptr_t ObjetNumero(int I)
{
    const uintptr_t Data = A<uintptr_t>(AdrGObjects);
    const int Num = A<int>(AdrGObjects + 4);
    if (!PtrPlausible(Data) || I < 0 || I >= Num)
        return 0;
    return A<uintptr_t>(Data + static_cast<uintptr_t>(I) * 4);
}

inline uintptr_t Classe(uintptr_t O)
{
    return PtrPlausible(O) ? A<uintptr_t>(O + OfsClass) : 0;
}

inline bool ObjetVivant(uintptr_t O)
{
    if (!PtrPlausible(O))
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

inline std::string TexteFName(uintptr_t AdrFName)
{
    if (!PtrPlausible(AdrFName))
        return "";
    const int32_t Indice = A<int32_t>(AdrFName);
    const int32_t Numero = A<int32_t>(AdrFName + 4);
    const uintptr_t GData = A<uintptr_t>(AdrGNames);
    const int32_t GNum = A<int32_t>(AdrGNames + 4);
    if (!PtrPlausible(GData) || Indice < 0 || Indice >= GNum)
        return "";
    const uintptr_t Entree = A<uintptr_t>(GData + static_cast<uintptr_t>(Indice) * 4);
    if (!PtrPlausible(Entree))
        return "";
    std::string S;
    if (A<uint32_t>(Entree + 8) & 1u)
    {
        const wchar_t* W = reinterpret_cast<const wchar_t*>(Entree + 0x10);
        const int N = WideCharToMultiByte(CP_UTF8, 0, W, -1, nullptr, 0, nullptr, nullptr);
        if (N > 1)
        {
            S.resize(static_cast<size_t>(N - 1));
            WideCharToMultiByte(CP_UTF8, 0, W, -1, S.data(), N, nullptr, nullptr);
        }
    }
    else
    {
        S = reinterpret_cast<const char*>(Entree + 0x10);
    }
    if (Numero > 0)
        S += "_" + std::to_string(Numero - 1);
    return S;
}

inline std::string Nom(uintptr_t O)
{
    return PtrPlausible(O) ? TexteFName(O + OfsName) : "";
}

inline std::string Chemin(uintptr_t O)
{
    if (!PtrPlausible(O))
        return "";
    uintptr_t Chaine[32];
    int N = 0;
    for (uintptr_t P = O; PtrPlausible(P) && N < 32; P = A<uintptr_t>(P + OfsOuter))
        Chaine[N++] = P;
    if (N == 0)
        return "";
    std::string R;
    bool ApresNonPaquet = false;
    for (int I = N - 1; I >= 0; --I)
    {
        if (I < N - 1)
        {
            const uintptr_t Parent = Chaine[I + 1];
            const uintptr_t ClsParent = Classe(Parent);
            const bool ParentEstPaquet = ClsParent && Nom(ClsParent) == "Package";
            if (ParentEstPaquet || ApresNonPaquet)
                R += '.';
            else
            {
                R += ':';
                ApresNonPaquet = true;
            }
        }
        R += Nom(Chaine[I]);
    }
    return R;
}

inline bool EstGabarit(uintptr_t O)
{
    if (!PtrPlausible(O))
        return false;
    if (A<unsigned>(O + 0x08) & RF_ClassDefaultObject)
        return true;
    const std::string N = Nom(O);
    return N.rfind("Default__", 0) == 0;
}

inline int ChercherNom(const std::string& Cible)
{
    const uintptr_t GData = A<uintptr_t>(AdrGNames);
    const int32_t GNum = A<int32_t>(AdrGNames + 4);
    if (!PtrPlausible(GData) || GNum <= 0)
        return -1;
    for (int32_t I = 0; I < GNum; ++I)
    {
        const uintptr_t Entree = A<uintptr_t>(GData + static_cast<uintptr_t>(I) * 4);
        if (!PtrPlausible(Entree))
            continue;
        if (A<uint32_t>(Entree + 8) & 1u)
        {
            const wchar_t* W = reinterpret_cast<const wchar_t*>(Entree + 0x10);
            char Buf[512];
            const int Len = WideCharToMultiByte(CP_UTF8, 0, W, -1, Buf, sizeof(Buf), nullptr, nullptr);
            if (Len > 0 && _stricmp(Buf, Cible.c_str()) == 0)
                return I;
        }
        else
        {
            const char* S = reinterpret_cast<const char*>(Entree + 0x10);
            if (_stricmp(S, Cible.c_str()) == 0)
                return I;
        }
    }
    return -1;
}

inline void CreerFName(const std::string& Texte, int32_t* OutFName)
{
    OutFName[0] = 0;
    OutFName[1] = 0;
    if (Texte.empty() || _stricmp(Texte.c_str(), "None") == 0)
        return;
    wchar_t W[512];
    const int N = MultiByteToWideChar(CP_UTF8, 0, Texte.c_str(), -1, W, 512);
    if (N <= 0)
        return;
    using FnFNameCtor = void(__thiscall*)(int32_t*, const wchar_t*, int, int, int);
    reinterpret_cast<FnFNameCtor>(AdrFNameCtor)(OutFName, W, 0, 1, 1);
}

inline bool EstA(uintptr_t O, const char* NomClasse)
{
    if (!PtrPlausible(O) || !NomClasse)
        return false;
    for (uintptr_t C = Classe(O); PtrPlausible(C); C = A<uintptr_t>(C + OfsSuper))
    {
        if (_stricmp(Nom(C).c_str(), NomClasse) == 0)
            return true;
    }
    return false;
}

inline uintptr_t Champ(uintptr_t Struct, const char* NomChamp)
{
    if (!PtrPlausible(Struct) || !NomChamp)
        return 0;
    struct CacheStruct
    {
        int Indice = -1;
        std::unordered_map<std::string, uintptr_t> Champs;
    };
    static std::unordered_map<uintptr_t, CacheStruct> Cache;
    const int Indice = A<int>(Struct + 4);
    auto It = Cache.find(Struct);
    if (It == Cache.end() || It->second.Indice != Indice)
    {
        if (Cache.size() > 8192)
            Cache.clear();
        CacheStruct& Entry = Cache[Struct];
        Entry.Indice = Indice;
        Entry.Champs.clear();
        for (uintptr_t S = Struct; PtrPlausible(S); S = A<uintptr_t>(S + OfsSuper))
        {
            for (uintptr_t F = A<uintptr_t>(S + OfsChildren); PtrPlausible(F); F = A<uintptr_t>(F + OfsNext))
            {
                std::string Cle = Nom(F);
                for (char& C : Cle)
                    C = static_cast<char>(tolower(static_cast<unsigned char>(C)));
                if (!Cle.empty())
                    Entry.Champs.try_emplace(std::move(Cle), F);
            }
        }
        It = Cache.find(Struct);
    }
    std::string Cle = NomChamp;
    for (char& C : Cle)
        C = static_cast<char>(tolower(static_cast<unsigned char>(C)));
    const auto F = It->second.Champs.find(Cle);
    return F != It->second.Champs.end() ? F->second : 0;
}

inline uintptr_t Decalage(uintptr_t O, const char* NomChamp)
{
    if (!PtrPlausible(O))
        return 0;
    const uintptr_t P = Champ(Classe(O), NomChamp);
    return P ? static_cast<uintptr_t>(A<int32_t>(P + OfsOffset)) : 0;
}

inline uintptr_t LireObjet(uintptr_t O, const char* NomChamp)
{
    const uintptr_t D = Decalage(O, NomChamp);
    return D ? A<uintptr_t>(O + D) : 0;
}

inline float LireFloat(uintptr_t O, const char* NomChamp)
{
    const uintptr_t D = Decalage(O, NomChamp);
    return D ? A<float>(O + D) : 0.0f;
}

inline std::string NormaliserChemin(const std::string& S)
{
    std::string R = S;
    for (char& C : R)
        C = (C == ':') ? '.' : static_cast<char>(tolower(static_cast<unsigned char>(C)));
    return R;
}

inline uintptr_t Resoudre(const std::string& Texte)
{
    if (Texte.empty() || _stricmp(Texte.c_str(), "None") == 0)
        return 0;
    if (Texte.rfind("0x", 0) == 0 || Texte.rfind("0X", 0) == 0)
    {
        const uintptr_t Adr = static_cast<uintptr_t>(strtoul(Texte.c_str(), nullptr, 16));
        return ObjetVivant(Adr) ? Adr : 0;
    }
    static std::unordered_map<std::string, std::pair<uintptr_t, int>> Cache;
    const std::string Cle = NormaliserChemin(Texte);
    const auto It = Cache.find(Cle);
    if (It != Cache.end() && ObjetVivant(It->second.first) && A<int>(It->second.first + 4) == It->second.second &&
        NormaliserChemin(Chemin(It->second.first)) == Cle)
        return It->second.first;

    const bool ContientPoint = Cle.find('.') != std::string::npos;
    for (int I = 0, N = NombreObjets(); I < N; ++I)
    {
        const uintptr_t O = ObjetNumero(I);
        if (!PtrPlausible(O))
            continue;
        if (ContientPoint)
        {
            if (NormaliserChemin(Chemin(O)) == Cle)
            {
                if (Cache.size() > 8192)
                    Cache.clear();
                Cache[Cle] = {O, A<int>(O + 4)};
                return O;
            }
        }
        else if (_stricmp(Nom(O).c_str(), Texte.c_str()) == 0)
        {
            if (Cache.size() > 8192)
                Cache.clear();
            Cache[Cle] = {O, A<int>(O + 4)};
            return O;
        }
    }
    Cache.erase(Cle);
    return 0;
}

inline void ProcessEvent(uintptr_t Objet, uintptr_t Fonction, void* Parms)
{
    if (!PtrPlausible(Objet) || !PtrPlausible(Fonction))
        return;
    using FnProcessEvent = void(__thiscall*)(uintptr_t, uintptr_t, void*, void*);
    reinterpret_cast<FnProcessEvent>(AdrProcessEvent)(Objet, Fonction, Parms, nullptr);
}

inline bool ProcessEventSafe(uintptr_t Objet, uintptr_t Fonction, void* Parms)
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

inline std::string EchapperJson(const std::string& S)
{
    std::string R;
    R.reserve(S.size() + 4);
    for (unsigned char C : S)
    {
        if (C == '"' || C == '\\')
        {
            R.push_back('\\');
            R.push_back(static_cast<char>(C));
        }
        else if (C >= 0x20)
        {
            R.push_back(static_cast<char>(C));
        }
    }
    return R;
}

inline std::string FormaterValeurProp(uintptr_t Prop, const unsigned char* Src, int Profondeur = 0)
{
    if (!PtrPlausible(Prop) || !Src || Profondeur > 4)
        return "null";
    const std::string Type = Nom(Classe(Prop));
    if (Type == "BoolProperty")
    {
        const bool V = (*reinterpret_cast<const unsigned*>(Src) & A<unsigned>(Prop + OfsInner)) != 0;
        return V ? "true" : "false";
    }
    if (Type == "IntProperty")
        return std::to_string(*reinterpret_cast<const int32_t*>(Src));
    if (Type == "ByteProperty")
        return std::to_string(*Src);
    if (Type == "FloatProperty")
    {
        char Buf[64];
        sprintf_s(Buf, "%.6g", *reinterpret_cast<const float*>(Src));
        return Buf;
    }
    if (Type == "NameProperty")
        return "\"" + EchapperJson(TexteFName(reinterpret_cast<uintptr_t>(Src))) + "\"";
    if (Type == "ObjectProperty" || Type == "ClassProperty" || Type == "InterfaceProperty" ||
        Type == "ComponentProperty")
    {
        const uintptr_t Obj = *reinterpret_cast<const uintptr_t*>(Src);
        return "\"" + EchapperJson(PtrPlausible(Obj) ? Chemin(Obj) : "None") + "\"";
    }
    if (Type == "StrProperty")
    {
        const uintptr_t Data = *reinterpret_cast<const uintptr_t*>(Src);
        const int Num = *reinterpret_cast<const int*>(Src + 4);
        std::string Out;
        if (PtrPlausible(Data) && Num > 1)
        {
            const wchar_t* W = reinterpret_cast<const wchar_t*>(Data);
            const int N = WideCharToMultiByte(CP_UTF8, 0, W, -1, nullptr, 0, nullptr, nullptr);
            if (N > 1)
            {
                Out.resize(static_cast<size_t>(N - 1));
                WideCharToMultiByte(CP_UTF8, 0, W, -1, Out.data(), N, nullptr, nullptr);
            }
        }
        return "\"" + EchapperJson(Out) + "\"";
    }
    if (Type == "StructProperty")
    {
        const uintptr_t St = A<uintptr_t>(Prop + OfsInner);
        if (!PtrPlausible(St))
            return "{}";
        std::string R = "{";
        bool Premier = true;
        for (uintptr_t S = St; PtrPlausible(S); S = A<uintptr_t>(S + OfsSuper))
        {
            for (uintptr_t F = A<uintptr_t>(S + OfsChildren); PtrPlausible(F); F = A<uintptr_t>(F + OfsNext))
            {
                const int32_t Ofs = A<int32_t>(F + OfsOffset);
                if (Ofs < 0 || Ofs > 4096)
                    continue;
                const std::string FN = Nom(F);
                if (FN.empty())
                    continue;
                if (!Premier)
                    R += ",";
                Premier = false;
                R += "\"" + EchapperJson(FN) + "\":" + FormaterValeurProp(F, Src + Ofs, Profondeur + 1);
            }
        }
        return R + "}";
    }
    return "null";
}

inline std::string Appeler(uintptr_t Objet, const char* NomFonction, const std::vector<std::string>& Args)
{
    if (!PtrPlausible(Objet) || !NomFonction)
        return "{}";
    const uintptr_t Fn = Champ(Classe(Objet), NomFonction);
    if (!Fn)
        return "{}";
    const unsigned short TailleParms = A<unsigned short>(Fn + OfsParmsSize);
    std::vector<unsigned char> Parms(TailleParms + 32, 0);

    uintptr_t RetourProp = 0;
    size_t ArgIdx = 0;
    for (uintptr_t F = A<uintptr_t>(Fn + OfsChildren); PtrPlausible(F); F = A<uintptr_t>(F + OfsNext))
    {
        const uint64_t Flags = A<uint64_t>(F + OfsPropertyFlags);
        if (!(Flags & 0x80ULL))  // CPF_Parm
            continue;
        if (Flags & 0x400ULL)  // CPF_ReturnParm
        {
            RetourProp = F;
            continue;
        }
        if (ArgIdx >= Args.size())
            continue;
        const std::string& Val = Args[ArgIdx++];
        const int32_t Ofs = A<int32_t>(F + OfsOffset);
        const std::string Type = Nom(Classe(F));
        unsigned char* Dst = Parms.data() + Ofs;

        if (Type == "BoolProperty")
        {
            const bool V = (_stricmp(Val.c_str(), "1") == 0 || _stricmp(Val.c_str(), "true") == 0);
            const unsigned Mask = A<unsigned>(F + OfsInner);
            unsigned& Mot = *reinterpret_cast<unsigned*>(Dst);
            Mot = V ? (Mot | Mask) : (Mot & ~Mask);
        }
        else if (Type == "IntProperty")
        {
            *reinterpret_cast<int32_t*>(Dst) = static_cast<int32_t>(strtol(Val.c_str(), nullptr, 10));
        }
        else if (Type == "ByteProperty")
        {
            *Dst = static_cast<uint8_t>(strtoul(Val.c_str(), nullptr, 10));
        }
        else if (Type == "FloatProperty")
        {
            *reinterpret_cast<float*>(Dst) = strtof(Val.c_str(), nullptr);
        }
        else if (Type == "NameProperty")
        {
            CreerFName(Val, reinterpret_cast<int32_t*>(Dst));
        }
        else if (Type == "ObjectProperty" || Type == "ClassProperty" || Type == "InterfaceProperty" ||
                 Type == "ComponentProperty")
        {
            *reinterpret_cast<uintptr_t*>(Dst) = Resoudre(Val);
        }
        else if (Type == "StrProperty")
        {
            const int WLen = MultiByteToWideChar(CP_UTF8, 0, Val.c_str(), -1, nullptr, 0);
            if (WLen > 0)
            {
                using FnRealloc = void*(__cdecl*)(void*, unsigned, unsigned);
                auto* Data = static_cast<wchar_t*>(
                    reinterpret_cast<FnRealloc>(AdrReallocPilote)(nullptr, static_cast<unsigned>(WLen) * 2, 8));
                if (Data)
                {
                    MultiByteToWideChar(CP_UTF8, 0, Val.c_str(), -1, Data, WLen);
                    auto* FS = reinterpret_cast<uintptr_t*>(Dst);
                    FS[0] = reinterpret_cast<uintptr_t>(Data);
                    FS[1] = static_cast<uintptr_t>(WLen);
                    FS[2] = static_cast<uintptr_t>(WLen);
                }
            }
        }
        else if (Type == "StructProperty")
        {
            const uintptr_t St = A<uintptr_t>(F + OfsInner);
            const std::string NomSt = Nom(St);
            if (NomSt == "Vector")
            {
                float V[3] = {0, 0, 0};
                sscanf_s(Val.c_str(), "%f,%f,%f", &V[0], &V[1], &V[2]);
                memcpy(Dst, V, sizeof(V));
            }
            else if (NomSt == "Rotator")
            {
                int32_t R[3] = {0, 0, 0};
                sscanf_s(Val.c_str(), "%d,%d,%d", &R[0], &R[1], &R[2]);
                memcpy(Dst, R, sizeof(R));
            }
        }
    }

    if (!ProcessEventSafe(Objet, Fn, Parms.data()))
        return "{\"erreur\":\"exception\"}";

    if (!RetourProp)
        return "{}";

    const int32_t Ofs = A<int32_t>(RetourProp + OfsOffset);
    return "{\"ReturnValue\":" + FormaterValeurProp(RetourProp, Parms.data() + Ofs) + "}";
}

inline std::string Appeler(uintptr_t Objet, const char* NomFonction, std::initializer_list<std::string> Args)
{
    return Appeler(Objet, NomFonction, std::vector<std::string>(Args));
}

inline uintptr_t WorldInfo()
{
    const uintptr_t W = A<uintptr_t>(AdrGWorld);
    if (!PtrPlausible(W))
        return 0;
    const uintptr_t Lvl = A<uintptr_t>(W + 0x3C);
    if (!PtrPlausible(Lvl))
        return 0;
    const uintptr_t Data = A<uintptr_t>(Lvl + 0x28);
    const int Num = A<int>(Lvl + 0x2C);
    if (!PtrPlausible(Data) || Num <= 0)
        return 0;
    const uintptr_t WI = A<uintptr_t>(Data);
    return PtrPlausible(WI) ? WI : 0;
}

inline uintptr_t ControleurLocal()
{
    const uintptr_t WI = WorldInfo();
    if (!WI)
        return 0;
    static uintptr_t DernierWI = 0, DernierPC = 0;
    if (WI == DernierWI && ObjetVivant(DernierPC) && LireObjet(DernierPC, "Player") != 0)
        return DernierPC;
    const uintptr_t DList = Decalage(WI, "ControllerList");
    const uintptr_t DNext = DList ? Decalage(A<uintptr_t>(WI + DList), "NextController") : 0;
    if (DList)
    {
        int Garde = 0;
        for (uintptr_t C = A<uintptr_t>(WI + DList); PtrPlausible(C) && Garde < 512; ++Garde)
        {
            if (EstA(C, "PlayerController") && LireObjet(C, "Player") != 0)
            {
                DernierWI = WI;
                DernierPC = C;
                return C;
            }
            const uintptr_t D = DNext ? DNext : Decalage(C, "NextController");
            C = D ? A<uintptr_t>(C + D) : 0;
        }
    }
    return 0;
}

inline const float* MatriceSection(int Section)
{
    if (Section <= 0)
        return nullptr;
    const uintptr_t W = A<uintptr_t>(AdrGWorld);
    if (!PtrPlausible(W))
        return nullptr;
    const int Buf = A<int>(W + 0x1FC);
    if (Buf < 0 || Buf > 1)
        return nullptr;
    const uintptr_t Arr = W + 0x200 + static_cast<uintptr_t>(Buf) * 12;
    const uintptr_t Data = A<uintptr_t>(Arr);
    const int Num = A<int>(Arr + 4);
    if (!PtrPlausible(Data) || Section >= Num)
        return nullptr;
    const float* M = reinterpret_cast<const float*>(Data + static_cast<uintptr_t>(Section) * 64);
    if (!std::isfinite(M[0]) || (M[0] * M[0] + M[1] * M[1] + M[2] * M[2]) < 0.1f)
        return nullptr;
    return M;
}

inline const float* MatriceInverseSection(int Section)
{
    if (Section <= 0)
        return nullptr;
    const uintptr_t W = A<uintptr_t>(AdrGWorld);
    if (!PtrPlausible(W))
        return nullptr;
    const uintptr_t Data = A<uintptr_t>(W + 0x218);
    const int Num = A<int>(W + 0x21C);
    if (!PtrPlausible(Data) || Section >= Num)
        return nullptr;
    const float* M = reinterpret_cast<const float*>(Data + static_cast<uintptr_t>(Section) * 64);
    if (!std::isfinite(M[0]) || (M[0] * M[0] + M[1] * M[1] + M[2] * M[2]) < 0.1f)
        return nullptr;
    return M;
}

inline void ParSection(const float* M, const double* V, double* Out, bool Point)
{
    const double X = V[0], Y = V[1], Z = V[2];
    Out[0] = X * M[0] + Y * M[4] + Z * M[8] + (Point ? M[12] : 0.0);
    Out[1] = X * M[1] + Y * M[5] + Z * M[9] + (Point ? M[13] : 0.0);
    Out[2] = X * M[2] + Y * M[6] + Z * M[10] + (Point ? M[14] : 0.0);
}

inline void Rotateur(const double* Ax, const double* Ay, const double* Az, int* R)
{
    constexpr double RadToUnr = 32768.0 / 3.14159265358979323846;
    const double Horiz = std::hypot(Ax[0], Ax[1]);
    const int Pitch = static_cast<int>(std::llround(std::atan2(Ax[2], Horiz) * RadToUnr));
    const double YawRad = std::atan2(Ax[1], Ax[0]);
    const int Yaw = static_cast<int>(std::llround(YawRad * RadToUnr));
    const double Sx = -std::sin(YawRad), Sy = std::cos(YawRad);
    const double ZDot = Az[0] * Sx + Az[1] * Sy;
    const double YDot = Ay[0] * Sx + Ay[1] * Sy;
    const int Roll = static_cast<int>(std::llround(std::atan2(ZDot, YDot) * RadToUnr));
    R[0] = Pitch;
    R[1] = Yaw;
    R[2] = Roll;
}

inline void* Detourner(uintptr_t Adr, const unsigned char* Prologue, size_t N, void* Nouveau)
{
    if (N < 5 || !Adr || !Nouveau)
        return nullptr;
    if (Prologue && memcmp(reinterpret_cast<void*>(Adr), Prologue, N) != 0)
        return nullptr;
    unsigned char* Tramp = static_cast<unsigned char*>(
        VirtualAlloc(nullptr, N + 5, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!Tramp)
        return nullptr;
    memcpy(Tramp, reinterpret_cast<void*>(Adr), N);
    Tramp[N] = 0xE9;
    const intptr_t RelRetour = static_cast<intptr_t>((Adr + N) - (reinterpret_cast<uintptr_t>(Tramp) + N + 5));
    memcpy(Tramp + N + 1, &RelRetour, 4);

    DWORD Anc = 0;
    if (!VirtualProtect(reinterpret_cast<void*>(Adr), N, PAGE_EXECUTE_READWRITE, &Anc))
        return nullptr;
    unsigned char* Dst = reinterpret_cast<unsigned char*>(Adr);
    Dst[0] = 0xE9;
    const intptr_t RelNouveau = static_cast<intptr_t>(reinterpret_cast<uintptr_t>(Nouveau) - (Adr + 5));
    memcpy(Dst + 1, &RelNouveau, 4);
    for (size_t I = 5; I < N; ++I)
        Dst[I] = 0x90;
    VirtualProtect(reinterpret_cast<void*>(Adr), N, Anc, &Anc);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(Adr), N);
    return Tramp;
}

WNDPROC ProcedureJeu = nullptr;
LRESULT CALLBACK ProcedureFiltree(HWND H, UINT Msg, WPARAM W, LPARAM L)
{
    return ProcedureJeu ? CallWindowProcW(ProcedureJeu, H, Msg, W, L) : DefWindowProcW(H, Msg, W, L);
}

bool ReflexionValide = false;

struct Requete
{
    std::string Ligne;
    char* Reponse = nullptr;
    size_t Cap = 0;
    HANDLE Pret = nullptr;
};
std::mutex Verrou;
std::deque<std::unique_ptr<Requete>> File;

namespace Pilote
{
void EnfilerRequete(const char* Ligne, char* Reponse, size_t Cap, HANDLE Pret)
{
    auto R = std::make_unique<Requete>();
    R->Ligne = Ligne ? Ligne : "";
    R->Reponse = Reponse;
    R->Cap = Cap;
    R->Pret = Pret;
    std::lock_guard<std::mutex> G(Verrou);
    File.push_back(std::move(R));
}

static uintptr_t ResoudreCibleTube(const std::string& Tok)
{
    if (_stricmp(Tok.c_str(), "pc") == 0)
        return ControleurLocal();
    if (_stricmp(Tok.c_str(), "wi") == 0 || _stricmp(Tok.c_str(), "worldinfo") == 0)
        return WorldInfo();
    return Resoudre(Tok);
}

static std::vector<std::string> DecouperLigne(const std::string& L)
{
    std::vector<std::string> Toks;
    size_t I = 0;
    while (I < L.size())
    {
        while (I < L.size() && (L[I] == ' ' || L[I] == '\t'))
            ++I;
        if (I >= L.size())
            break;
        if (L[I] == '"')
        {
            ++I;
            const size_t F = L.find('"', I);
            const size_t Fin = (F == std::string::npos) ? L.size() : F;
            Toks.push_back(L.substr(I, Fin - I));
            I = (F == std::string::npos) ? L.size() : F + 1;
        }
        else
        {
            const size_t J = L.find_first_of(" \t", I);
            const size_t Fin = (J == std::string::npos) ? L.size() : J;
            Toks.push_back(L.substr(I, Fin - I));
            I = Fin;
        }
    }
    return Toks;
}

static std::string ExecuterLigne(const std::string& Ligne)
{
    const auto Toks = DecouperLigne(Ligne);
    if (Toks.empty())
        return "{}";
    const std::string& Cmd = Toks[0];
    if (Cmd == "ping")
        return std::string("{\"ok\":true,\"reflexion\":") + (ReflexionValide ? "true}" : "false}");
    if (Cmd == "etat")
    {
        const uintptr_t W = A<uintptr_t>(AdrGWorld);
        const std::string Monde = PtrPlausible(W) ? Nom(A<uintptr_t>(W + OfsOuter)) : "";
        const uintptr_t PC = ReflexionValide ? ControleurLocal() : 0;
        return "{\"monde\":\"" + EchapperJson(Monde) + "\",\"controleur\":\"" +
               EchapperJson(PC ? Chemin(PC) : "None") + "\",\"reflexion\":" +
               (ReflexionValide ? "true}" : "false}");
    }
    if (!ReflexionValide)
        return "{\"erreur\":\"reflexion indisponible\"}";
    if (Cmd == "appeler" && Toks.size() >= 3)
    {
        const uintptr_t Obj = ResoudreCibleTube(Toks[1]);
        if (!Obj)
            return "{\"erreur\":\"objet introuvable\"}";
        std::vector<std::string> Args(Toks.begin() + 3, Toks.end());
        return Appeler(Obj, Toks[2].c_str(), Args);
    }
    if (Cmd == "lire" && Toks.size() >= 3)
    {
        const uintptr_t Obj = ResoudreCibleTube(Toks[1]);
        if (!Obj)
            return "{\"erreur\":\"objet introuvable\"}";
        const uintptr_t P = Champ(Classe(Obj), Toks[2].c_str());
        if (!P)
            return "{\"erreur\":\"champ introuvable\"}";
        const int32_t Ofs = A<int32_t>(P + OfsOffset);
        const unsigned char* Src = reinterpret_cast<const unsigned char*>(Obj + Ofs);
        return "{\"" + EchapperJson(Toks[2]) + "\":" + FormaterValeurProp(P, Src) + "}";
    }
    if (Cmd == "ecrire" && Toks.size() >= 4)
    {
        const uintptr_t Obj = ResoudreCibleTube(Toks[1]);
        if (!Obj)
            return "{\"erreur\":\"objet introuvable\"}";
        const uintptr_t P = Champ(Classe(Obj), Toks[2].c_str());
        if (!P)
            return "{\"erreur\":\"champ introuvable\"}";
        const int32_t Ofs = A<int32_t>(P + OfsOffset);
        const std::string Type = Nom(Classe(P));
        unsigned char* Dst = reinterpret_cast<unsigned char*>(Obj + Ofs);
        if (Type == "BoolProperty")
        {
            const bool V = (_stricmp(Toks[3].c_str(), "1") == 0 || _stricmp(Toks[3].c_str(), "true") == 0);
            const unsigned Mask = A<unsigned>(P + OfsInner);
            unsigned& Mot = *reinterpret_cast<unsigned*>(Dst);
            Mot = V ? (Mot | Mask) : (Mot & ~Mask);
        }
        else if (Type == "IntProperty")
            *reinterpret_cast<int32_t*>(Dst) = static_cast<int32_t>(strtol(Toks[3].c_str(), nullptr, 10));
        else if (Type == "ByteProperty")
            *Dst = static_cast<uint8_t>(strtoul(Toks[3].c_str(), nullptr, 10));
        else if (Type == "FloatProperty")
            *reinterpret_cast<float*>(Dst) = strtof(Toks[3].c_str(), nullptr);
        else if (Type == "ObjectProperty" || Type == "ClassProperty")
            *reinterpret_cast<uintptr_t*>(Dst) = Resoudre(Toks[3]);
        else if (Type == "StructProperty")
        {
            const std::string NomSt = Nom(A<uintptr_t>(P + OfsInner));
            if (NomSt == "Vector")
            {
                float V[3] = {0, 0, 0};
                sscanf_s(Toks[3].c_str(), "%f,%f,%f", &V[0], &V[1], &V[2]);
                memcpy(Dst, V, sizeof(V));
            }
            else if (NomSt == "Rotator")
            {
                int32_t R[3] = {0, 0, 0};
                sscanf_s(Toks[3].c_str(), "%d,%d,%d", &R[0], &R[1], &R[2]);
                memcpy(Dst, R, sizeof(R));
            }
        }
        return "{\"ok\":true}";
    }
    if (Cmd == "objets" && Toks.size() >= 2)
    {
        const int Lim = (Toks.size() >= 3) ? static_cast<int>(strtol(Toks[2].c_str(), nullptr, 10)) : 50;
        std::string R = "[";
        int Trouves = 0;
        for (int I = 0, N = NombreObjets(); I < N && Trouves < Lim; ++I)
        {
            const uintptr_t O = ObjetNumero(I);
            if (PtrPlausible(O) && EstA(O, Toks[1].c_str()))
            {
                if (Trouves++ > 0)
                    R += ",";
                R += "\"" + EchapperJson(Chemin(O)) + "\"";
            }
        }
        return R + "]";
    }
    if (Cmd == "noms" && Toks.size() >= 2)
    {
        const int Lim = (Toks.size() >= 3) ? static_cast<int>(strtol(Toks[2].c_str(), nullptr, 10)) : 60;
        std::string Cible = Toks[1];
        for (char& C : Cible) C = static_cast<char>(tolower(static_cast<unsigned char>(C)));
        std::string R = "[";
        int Trouves = 0;
        for (int I = 0, N = NombreObjets(); I < N && Trouves < Lim; ++I)
        {
            const uintptr_t O = ObjetNumero(I);
            if (!PtrPlausible(O)) continue;
            std::string Ch = Chemin(O);
            std::string Low = Ch;
            for (char& C : Low) C = static_cast<char>(tolower(static_cast<unsigned char>(C)));
            if (Low.find(Cible) != std::string::npos)
            {
                if (Trouves++ > 0) R += ",";
                R += "\"" + EchapperJson(Nom(Classe(O)) + " " + Ch) + "\"";
            }
        }
        return R + "]";
    }
    if (Cmd == "champs" && Toks.size() >= 2)
    {
        const uintptr_t Obj = ResoudreCibleTube(Toks[1]);
        if (!Obj) return "{\"erreur\":\"objet introuvable\"}";
        const std::string ClsObj = Nom(Classe(Obj));
        const uintptr_t Cls = (ClsObj == "Class" || ClsObj == "ScriptStruct" || ClsObj == "Function") ? Obj : Classe(Obj);
        std::string R = "[";
        int Trouves = 0;
        for (uintptr_t S = Cls; PtrPlausible(S) && Trouves < 250; S = A<uintptr_t>(S + OfsSuper))
        {
            const std::string SN = Nom(S);
            if (SN == "Object") break;
            for (uintptr_t F = A<uintptr_t>(S + OfsChildren); PtrPlausible(F) && Trouves < 250; F = A<uintptr_t>(F + OfsNext))
            {
                if (Trouves++ > 0) R += ",";
                R += "\"" + EchapperJson(SN + "." + Nom(F) + ":" + Nom(Classe(F))) + "\"";
            }
        }
        return R + "]";
    }
    return "{\"ok\":true}";
}

inline bool VerifierReflexion()
{
    __try
    {
        const uintptr_t W = A<uintptr_t>(AdrGWorld);
        const uintptr_t GN = A<uintptr_t>(AdrGNames);
        const int GNN = A<int>(AdrGNames + 4);
        const uintptr_t GO = A<uintptr_t>(AdrGObjects);
        const int GON = A<int>(AdrGObjects + 4);
        return PtrPlausible(W) && PtrPlausible(GN) && GNN > 0 && PtrPlausible(GO) && GON > 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

void TickJeu()
{
    ReflexionValide = VerifierReflexion();

    std::deque<std::unique_ptr<Requete>> Lot;
    {
        std::lock_guard<std::mutex> G(Verrou);
        Lot.swap(File);
    }
    for (auto& R : Lot)
    {
        std::string Rep = ExecuterLigne(R->Ligne);
        if (R->Reponse && R->Cap > 0)
        {
            strncpy_s(R->Reponse, R->Cap, Rep.c_str(), R->Cap - 1);
        }
        if (R->Pret)
            SetEvent(R->Pret);
    }
}
}  // namespace Pilote
