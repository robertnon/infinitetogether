// Thai Subtitle Capture (UE3 XSubtitleManager / HUD) & Crisp Windows Uniscribe GDI->DX11 Renderer
// Included inside namespace Coop by coop.cpp.
#pragma once

namespace Subtitles
{
inline int ModeSousTitres = 1;    // 0 = Off, 1 = Thai Only, 2 = Thai + English
inline int TaillePoliceSous = 1;  // 0 = Small, 1 = Medium, 2 = Large

struct SousTitreActif
{
    bool Actif = false;
    std::string Speaker;
    std::string TexteEn;
    uint8_t R = 235, G = 215, B = 175;
};

std::mutex VerrouSub;
SousTitreActif EtatSub;

bool DicoCharge = false;
bool DicoLogge = false;
bool OffsetsLogges = false;
bool ThaiNatifDetecte = false;
unsigned RendusLogges = 0;
std::unordered_map<std::string, std::string> TraductionsSub;
std::unordered_map<std::string, std::string> TraductionsOrateur;

std::string NormaliserCle(const std::string& In)
{
    std::string S;
    S.reserve(In.size());
    bool PrevSpace = true;
    for (size_t I = 0; I < In.size(); ++I)
    {
        unsigned char C = static_cast<unsigned char>(In[I]);
        if (C == '\r' || C == '\n' || C == '\t' || C == ' ')
        {
            if (!PrevSpace)
            {
                S.push_back(' ');
                PrevSpace = true;
            }
            continue;
        }
        if (C == '\\' && I + 1 < In.size())
        {
            char N = In[I + 1];
            if (N == '\'' || N == '"')
            {
                S.push_back(N);
                PrevSpace = false;
                ++I;
                continue;
            }
            if (N == 'n' || N == 'r')
            {
                if (!PrevSpace)
                {
                    S.push_back(' ');
                    PrevSpace = true;
                }
                ++I;
                continue;
            }
        }
        if (C == '&' && In.compare(I, 5, "&bs;\"") == 0)
        {
            S.push_back('"');
            PrevSpace = false;
            I += 4;
            continue;
        }
        if (C == '&' && In.compare(I, 5, "&bs;'") == 0)
        {
            S.push_back('\'');
            PrevSpace = false;
            I += 4;
            continue;
        }
        S.push_back(static_cast<char>(C));
        PrevSpace = false;
    }
    while (!S.empty() && S.back() == ' ')
        S.pop_back();
    return S;
}

std::string Utf16VersUtf8(const wchar_t* W, int Len = -1)
{
    if (!W || !W[0])
        return {};
    const int N = WideCharToMultiByte(CP_UTF8, 0, W, Len, nullptr, 0, nullptr, nullptr);
    if (N <= 0)
        return {};
    std::string Out(static_cast<size_t>(N), '\0');
    WideCharToMultiByte(CP_UTF8, 0, W, Len, Out.data(), N, nullptr, nullptr);
    if (!Out.empty() && Out.back() == '\0')
        Out.pop_back();
    return Out;
}

std::wstring Utf8VersUtf16(const std::string& S)
{
    if (S.empty())
        return {};
    const int N = MultiByteToWideChar(CP_UTF8, 0, S.c_str(), static_cast<int>(S.size()), nullptr, 0);
    if (N <= 0)
        return {};
    std::wstring Out(static_cast<size_t>(N), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, S.c_str(), static_cast<int>(S.size()), Out.data(), N);
    return Out;
}

bool ContientThaiDansInt()
{
    const std::wstring P = DossierDll() + L"..\\..\\XGame\\Localization\\INT\\S_Light_P.INT";
    FILE* F = nullptr;
    if (_wfopen_s(&F, P.c_str(), L"rb") != 0 || !F)
        return false;
    std::vector<uint8_t> Buf(8192);
    const size_t N = fread(Buf.data(), 1, Buf.size(), F);
    fclose(F);
    for (size_t I = 2; I + 1 < N; I += 2)
    {
        const uint16_t W = static_cast<uint16_t>(Buf[I]) | (static_cast<uint16_t>(Buf[I + 1]) << 8);
        if (W >= 0x0E00 && W <= 0x0E7F)
            return true;
    }
    return false;
}

void ChargerTraductions()
{
    if (!DicoCharge)
    {
        std::lock_guard<std::mutex> G(VerrouSub);  // le dictionnaire est lu par le fil de rendu (TraduireLigne)
        DicoCharge = true;
        if (ContientThaiDansInt())
        {
            ThaiNatifDetecte = true;
            ModeSousTitres = 0;  // native in-game Thai INT/font is active; avoid hiding or doubling it
        }
        const std::wstring CheminTsv = DossierDll() + L"thai_subtitles.tsv";
        FILE* F = nullptr;
        if (_wfopen_s(&F, CheminTsv.c_str(), L"rb") != 0 || !F)
        {
            if (Journal)
                Noter("coop: thai_subtitles.tsv not found at %S\n", CheminTsv.c_str());
            return;
        }
        std::vector<char> Buf(16384);
        bool PremLigne = true;
        while (fgets(Buf.data(), static_cast<int>(Buf.size()), F))
        {
            std::string L = Buf.data();
            if (PremLigne)
            {
                PremLigne = false;
                if (L.size() >= 3 && static_cast<unsigned char>(L[0]) == 0xEF &&
                    static_cast<unsigned char>(L[1]) == 0xBB && static_cast<unsigned char>(L[2]) == 0xBF)
                    L.erase(0, 3);
            }
            while (!L.empty() && (L.back() == '\r' || L.back() == '\n'))
                L.pop_back();
            if (L.empty() || L[0] == '#')
                continue;
            if (L.rfind("@SPK\t", 0) == 0)
            {
                const size_t Tab2 = L.find('\t', 5);
                if (Tab2 != std::string::npos)
                {
                    const std::string EnS = NormaliserCle(L.substr(5, Tab2 - 5));
                    const std::string ThS = L.substr(Tab2 + 1);
                    if (!EnS.empty() && !ThS.empty())
                        TraductionsOrateur[EnS] = ThS;
                }
                continue;
            }
            const size_t Tab = L.find('\t');
            if (Tab == std::string::npos)
                continue;
            const std::string En = NormaliserCle(L.substr(0, Tab));
            const std::string Th = L.substr(Tab + 1);
            if (!En.empty() && !Th.empty())
                TraductionsSub[En] = Th;
        }
        fclose(F);
    }
    if (!DicoLogge && Journal)
    {
        DicoLogge = true;
        if (ThaiNatifDetecte)
            Noter("coop: native Thai localization detected -> overlay defaulted to Off (switchable in F9)\n");
        Noter("coop: Thai subtitles loaded (%zu lines, %zu speakers)\n",
              TraductionsSub.size(), TraductionsOrateur.size());
    }
}

bool LireFStringBrut(uintptr_t Base, uintptr_t Offset, const wchar_t*& OutData, int32_t& OutNum)
{
    OutData = nullptr;
    OutNum = 0;
    if (!AdressePlausible(Base) || !Offset)
        return false;
    __try
    {
        const uintptr_t DataPtr = A<uintptr_t>(Base + Offset);
        const int32_t Num = A<int32_t>(Base + Offset + 4);
        const int32_t Max = A<int32_t>(Base + Offset + 8);
        if (!AdressePlausible(DataPtr) || Num <= 1 || Num > 2048 || Max < Num)
            return false;
        const wchar_t* W = reinterpret_cast<const wchar_t*>(DataPtr);
        volatile wchar_t Probe = W[0];
        (void)Probe;
        OutData = W;
        OutNum = Num - 1;
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        OutData = nullptr;
        OutNum = 0;
        return false;
    }
}

bool LireFStringSafe(uintptr_t Base, uintptr_t Offset, std::string& OutUtf8)
{
    OutUtf8.clear();
    const wchar_t* W = nullptr;
    int32_t Len = 0;
    if (!LireFStringBrut(Base, Offset, W, Len))
        return false;
    OutUtf8 = Utf16VersUtf8(W, Len);
    return !OutUtf8.empty();
}

struct OffsetsSub
{
    bool Lus = false, Prets = false;
    uintptr_t DPlaying = 0, DO_SubStruct = 0, DO_Speaker = 0, DO_SpkColor = 0, DO_Subtitle = 0;
    bool HasSpeaker = false, SpeakerEstStr = false;
    uintptr_t DO_DoNotShow = 0, DO_IsDisp = 0;
    unsigned MaskDoNotShow = 0, MaskIsDisp = 0;
    uintptr_t DPlayingBink = 0, DO_BinkSub = 0;
    uintptr_t DExisting = 0;
    uintptr_t DBDiag = 0, DBArt = 0;
    unsigned MaskDiag = 0, MaskArt = 0;
} OS;

uintptr_t CacheSubMgr = 0;
uintptr_t CacheUserOpts = 0;
uintptr_t CacheHudSpeech = 0;
uintptr_t CacheHudArt = 0;
int32_t IdxSubMgr = -1, IdxUserOpts = -1, IdxHudSpeech = -1, IdxHudArt = -1;
double DernierScanSub = -100.0;

inline bool ObjetSubValide(uintptr_t O, int32_t Idx)
{
    return O && Idx >= 0 && Idx < NombreObjets() && ObjetNumero(Idx) == O && ClasseSaine(O);
}

void InitialiserOffsetsSub(uintptr_t SM)
{
    if (OS.Lus)
        return;
    OS.Lus = true;
    const uintptr_t PPlay = Champ(Classe(SM), "PlayingSubtitle");
    if (!PPlay)
        return;
    OS.DPlaying = static_cast<uintptr_t>(A<int32_t>(PPlay + OfsOffset));
    const uintptr_t StInfo = A<uintptr_t>(PPlay + OfsInner);
    if (!StInfo)
        return;
    const uintptr_t PSubSt = Champ(StInfo, "SubtitleStruct");
    const uintptr_t PDisp = Champ(StInfo, "bIsDisplaying");
    if (!PSubSt || !PDisp)
        return;
    OS.DO_SubStruct = static_cast<uintptr_t>(A<int32_t>(PSubSt + OfsOffset));
    OS.DO_IsDisp = static_cast<uintptr_t>(A<int32_t>(PDisp + OfsOffset));
    OS.MaskIsDisp = A<unsigned>(PDisp + OfsInner);

    const uintptr_t StSub = A<uintptr_t>(PSubSt + OfsInner);
    if (!StSub)
        return;
    if (const uintptr_t PSpk = Champ(StSub, "Speaker"))
    {
        OS.DO_Speaker = static_cast<uintptr_t>(A<int32_t>(PSpk + OfsOffset));
        OS.HasSpeaker = true;
        OS.SpeakerEstStr = (Nom(Classe(PSpk)) == "StrProperty");
    }
    if (const uintptr_t PCol = Champ(StSub, "SpeakerColor"))
        OS.DO_SpkColor = static_cast<uintptr_t>(A<int32_t>(PCol + OfsOffset));
    if (const uintptr_t PTxt = Champ(StSub, "Subtitle"))
        OS.DO_Subtitle = static_cast<uintptr_t>(A<int32_t>(PTxt + OfsOffset));
    if (const uintptr_t PDns = Champ(StSub, "bDoNotShow"))
    {
        OS.DO_DoNotShow = static_cast<uintptr_t>(A<int32_t>(PDns + OfsOffset));
        OS.MaskDoNotShow = A<unsigned>(PDns + OfsInner);
    }

    if (const uintptr_t PBink = Champ(Classe(SM), "PlayingBinkSubtitle"))
    {
        OS.DPlayingBink = static_cast<uintptr_t>(A<int32_t>(PBink + OfsOffset));
        if (const uintptr_t StB = A<uintptr_t>(PBink + OfsInner))
            if (const uintptr_t PBT = Champ(StB, "Subtitle"))
                OS.DO_BinkSub = static_cast<uintptr_t>(A<int32_t>(PBT + OfsOffset));
    }

    OS.Prets = (OS.DO_Subtitle != 0);
    if (!OffsetsLogges && Journal)
    {
        OffsetsLogges = true;
        Noter("coop: subtitle reflection %s (SubMgr=%p)\n", OS.Prets ? "ready" : "incomplete", reinterpret_cast<void*>(SM));
    }
}

void ScannerObjetsSub(double Maintenant)
{
    if (Maintenant - DernierScanSub < 1.5)
        return;
    DernierScanSub = Maintenant;

    const bool NeedSM = !ObjetSubValide(CacheSubMgr, IdxSubMgr);
    const bool NeedUO = !ObjetSubValide(CacheUserOpts, IdxUserOpts);
    const bool NeedHS = !ObjetSubValide(CacheHudSpeech, IdxHudSpeech);
    const bool NeedHA = !ObjetSubValide(CacheHudArt, IdxHudArt);
    if (!NeedSM && !NeedUO && !NeedHS && !NeedHA)
        return;

    for (int K = 0, N = NombreObjets(); K < N; ++K)
    {
        const uintptr_t O = ObjetNumero(K);
        if (!O || !ClasseSaine(O) || EstGabarit(O) || (A<unsigned>(O + OfsDrapeaux) & RF_ArchetypeObject))
            continue;
        if (NeedSM && EstA(O, "XSubtitleManager"))
        {
            CacheSubMgr = O;
            IdxSubMgr = K;
            InitialiserOffsetsSub(O);
        }
        else if (NeedUO && EstA(O, "XUserOptionsManager"))
        {
            CacheUserOpts = O;
            IdxUserOpts = K;
            if (!OS.DBDiag)
            {
                if (const uintptr_t P = Champ(Classe(O), "bDialogSubtitles"))
                    OS.DBDiag = static_cast<uintptr_t>(A<int32_t>(P + OfsOffset)), OS.MaskDiag = A<unsigned>(P + OfsInner);
                if (const uintptr_t P = Champ(Classe(O), "bArtSubtitles"))
                    OS.DBArt = static_cast<uintptr_t>(A<int32_t>(P + OfsOffset)), OS.MaskArt = A<unsigned>(P + OfsInner);
            }
        }
        else if (NeedHS && EstA(O, "XClikHUDSpeechSubtitleDisplay"))
        {
            CacheHudSpeech = O;
            IdxHudSpeech = K;
            if (!OS.DExisting)
                OS.DExisting = Decalage(O, "ExistingSubtitle");
        }
        else if (NeedHA && EstA(O, "XClikHUDArtSubtitleDisplay"))
        {
            CacheHudArt = O;
            IdxHudArt = K;
            if (!OS.DExisting)
                OS.DExisting = Decalage(O, "ExistingSubtitle");
        }
    }
}

void CapturerSousTitres(double Maintenant)
{
    ChargerTraductions();
    if (ModeSousTitres == 0)
    {
        std::lock_guard<std::mutex> G(VerrouSub);
        EtatSub = {};
        return;
    }

    ScannerObjetsSub(Maintenant);

    // Ensure UE3 populates SubtitleManager even if profile defaulted Subtitles to OFF
    if (ObjetSubValide(CacheUserOpts, IdxUserOpts) && OS.DBDiag && OS.DBArt)
    {
        A<unsigned>(CacheUserOpts + OS.DBDiag) |= OS.MaskDiag;
        A<unsigned>(CacheUserOpts + OS.DBArt) |= OS.MaskArt;
    }

    SousTitreActif Nouveau{};
    if (ObjetSubValide(CacheSubMgr, IdxSubMgr) && OS.Prets)
    {
        const uintptr_t Info = CacheSubMgr + OS.DPlaying;
        const bool IsDisp = (A<unsigned>(Info + OS.DO_IsDisp) & OS.MaskIsDisp) != 0;
        const uintptr_t St = Info + OS.DO_SubStruct;
        std::string Txt;
        if (IsDisp && LireFStringSafe(St, OS.DO_Subtitle, Txt))
        {
            Nouveau.Actif = true;
            Nouveau.TexteEn = NormaliserCle(Txt);
            if (OS.HasSpeaker)
            {
                std::string Spk;
                if (OS.SpeakerEstStr)
                    LireFStringSafe(St, OS.DO_Speaker, Spk);
                else
                    Spk = TexteFName(St + OS.DO_Speaker);
                Spk = NormaliserCle(Spk);
                if (!Spk.empty() && _stricmp(Spk.c_str(), "None") != 0)
                    Nouveau.Speaker = Spk;
            }
            if (OS.DO_SpkColor)
            {
                const uint8_t* C = reinterpret_cast<const uint8_t*>(St + OS.DO_SpkColor);
                if (C[3] > 20)
                    Nouveau.B = C[0], Nouveau.G = C[1], Nouveau.R = C[2];
            }
            if (ModeSousTitres == 1 && OS.DO_DoNotShow)
                A<unsigned>(St + OS.DO_DoNotShow) |= OS.MaskDoNotShow;
        }
        else if (OS.DPlayingBink && OS.DO_BinkSub)
        {
            std::string BinkTxt;
            if (LireFStringSafe(CacheSubMgr + OS.DPlayingBink, OS.DO_BinkSub, BinkTxt))
            {
                Nouveau.Actif = true;
                Nouveau.TexteEn = NormaliserCle(BinkTxt);
            }
        }
    }

    // Fallback for Art subtitles / plaques / billboards rendered directly on ArtSubtitleDisplay
    if (!Nouveau.Actif && OS.DExisting && ObjetSubValide(CacheHudArt, IdxHudArt))
    {
        std::string ArtTxt;
        if (LireFStringSafe(CacheHudArt, OS.DExisting, ArtTxt))
        {
            Nouveau.Actif = true;
            Nouveau.TexteEn = NormaliserCle(ArtTxt);
        }
    }

    std::lock_guard<std::mutex> G(VerrouSub);
    EtatSub = std::move(Nouveau);
}

void CapturerSousTitresProtege(double Maintenant)
{
    __try
    {
        CapturerSousTitres(Maintenant);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

// --- Render Thread: GDI Uniscribe -> DX11 Texture Cache -> ImGui DrawList ------------------------------------------
ID3D11ShaderResourceView* SrvSub = nullptr;
int TexW = 0, TexH = 0;
std::string CleRendue;
int TailleRendue = -1;
int ModeRendu = -1;

void LibererTextureSousTitres()
{
    if (SrvSub)
    {
        SrvSub->Release();
        SrvSub = nullptr;
    }
    TexW = TexH = 0;
    CleRendue.clear();
}

std::string TraduireLigne(const std::string& TexteEn, const std::string& SpeakerEn,
                          std::string& OutSpeakerTh, std::string& OutTexteTh)
{
    OutSpeakerTh.clear();
    if (!SpeakerEn.empty())
    {
        const auto ItS = TraductionsOrateur.find(SpeakerEn);
        OutSpeakerTh = (ItS != TraductionsOrateur.end()) ? ItS->second : SpeakerEn;
    }

    const auto It = TraductionsSub.find(TexteEn);
    if (It != TraductionsSub.end())
    {
        OutTexteTh = It->second;
        return OutTexteTh;
    }

    // Handle combined "Speaker: Line" strings (e.g. from Bink/Art subtitles)
    const size_t Sep = TexteEn.find(": ");
    if (Sep != std::string::npos && Sep > 0 && Sep < 40)
    {
        const std::string SpkPart = TexteEn.substr(0, Sep);
        const std::string BodyPart = NormaliserCle(TexteEn.substr(Sep + 2));
        const auto ItB = TraductionsSub.find(BodyPart);
        if (ItB != TraductionsSub.end())
        {
            if (OutSpeakerTh.empty())
            {
                const auto ItS = TraductionsOrateur.find(SpkPart);
                OutSpeakerTh = (ItS != TraductionsOrateur.end()) ? ItS->second : SpkPart;
            }
            OutTexteTh = ItB->second;
            return OutTexteTh;
        }
    }

    OutTexteTh = TexteEn;
    return OutTexteTh;
}

void ConstruireTexture(ID3D11Device* Dev, const std::wstring& WSpeaker, const std::wstring& WBody,
                       const std::wstring& WEn, uint8_t SpR, uint8_t SpG, uint8_t SpB, int MaxBoxW, int BasePx)
{
    LibererTextureSousTitres();
    if (!Dev || (WSpeaker.empty() && WBody.empty()))
        return;

    HDC Hdc = CreateCompatibleDC(nullptr);
    if (!Hdc)
        return;

    const int Pad = 14;
    const int InnerW = (std::max)(240, MaxBoxW - Pad * 2);

    HFONT FontSpk = CreateFontW(-BasePx, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Leelawadee UI");
    HFONT FontBody = CreateFontW(-static_cast<int>(BasePx * 1.12f), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Leelawadee UI");
    HFONT FontEn = CreateFontW(-static_cast<int>(BasePx * 0.78f), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Leelawadee UI");

    auto Measure = [&](HFONT F, const std::wstring& T, int& OutW, int& OutH) {
        if (T.empty())
        {
            OutW = OutH = 0;
            return;
        }
        RECT Rc{0, 0, InnerW, 0};
        HGDIOBJ Old = SelectObject(Hdc, F);
        DrawTextW(Hdc, T.c_str(), static_cast<int>(T.size()), &Rc, DT_CALCRECT | DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
        SelectObject(Hdc, Old);
        OutW = Rc.right - Rc.left;
        OutH = Rc.bottom - Rc.top;
    };

    int SpW = 0, SpH = 0, BdW = 0, BdH = 0, EnW = 0, EnH = 0;
    Measure(FontSpk, WSpeaker, SpW, SpH);
    Measure(FontBody, WBody, BdW, BdH);
    Measure(FontEn, WEn, EnW, EnH);

    const int ContentW = (std::max)({SpW, BdW, EnW, 64});
    const int Gap1 = (!WSpeaker.empty() && !WBody.empty()) ? 4 : 0;
    const int Gap2 = (!WEn.empty()) ? 5 : 0;
    const int W = (std::min)(MaxBoxW, ContentW + Pad * 2);
    const int H = Pad + SpH + Gap1 + BdH + Gap2 + EnH + Pad;

    BITMAPINFO Bmi{};
    Bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    Bmi.bmiHeader.biWidth = W;
    Bmi.bmiHeader.biHeight = -H;  // top-down
    Bmi.bmiHeader.biPlanes = 1;
    Bmi.bmiHeader.biBitCount = 32;
    Bmi.bmiHeader.biCompression = BI_RGB;

    void* DibBits = nullptr;
    HBITMAP Hbm = CreateDIBSection(Hdc, &Bmi, DIB_RGB_COLORS, &DibBits, nullptr, 0);
    if (!Hbm || !DibBits)
    {
        if (Hbm) DeleteObject(Hbm);
        DeleteObject(FontSpk); DeleteObject(FontBody); DeleteObject(FontEn);
        DeleteDC(Hdc);
        return;
    }

    HGDIOBJ OldBm = SelectObject(Hdc, Hbm);
    SetBkMode(Hdc, TRANSPARENT);
    SetTextColor(Hdc, RGB(255, 255, 255));

    const size_t Npx = static_cast<size_t>(W) * static_cast<size_t>(H);
    std::vector<uint8_t> Cov(Npx, 0);
    std::vector<uint8_t> ColR(Npx, 255), ColG(Npx, 255), ColB(Npx, 255);

    auto RenderPart = [&](HFONT F, const std::wstring& T, int TopY, int PartH, uint8_t R, uint8_t G, uint8_t B) {
        if (T.empty() || PartH <= 0)
            return;
        memset(DibBits, 0, Npx * 4);
        RECT Rc{Pad, TopY, W - Pad, TopY + PartH + 4};
        HGDIOBJ OldF = SelectObject(Hdc, F);
        DrawTextW(Hdc, T.c_str(), static_cast<int>(T.size()), &Rc, DT_CENTER | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
        SelectObject(Hdc, OldF);
        GdiFlush();
        const uint8_t* Src = static_cast<const uint8_t*>(DibBits);
        for (size_t I = 0; I < Npx; ++I)
        {
            const uint8_t Lum = (std::max)({Src[I * 4 + 0], Src[I * 4 + 1], Src[I * 4 + 2]});
            if (Lum > Cov[I])
            {
                Cov[I] = Lum;
                ColR[I] = R;
                ColG[I] = G;
                ColB[I] = B;
            }
        }
    };

    int Y = Pad;
    if (SpH > 0)
    {
        RenderPart(FontSpk, WSpeaker, Y, SpH, SpR, SpG, SpB);
        Y += SpH + Gap1;
    }
    if (BdH > 0)
    {
        RenderPart(FontBody, WBody, Y, BdH, 250, 248, 242);
        Y += BdH + Gap2;
    }
    if (EnH > 0)
        RenderPart(FontEn, WEn, Y, EnH, 198, 206, 218);

    SelectObject(Hdc, OldBm);
    DeleteObject(Hbm);
    DeleteObject(FontSpk);
    DeleteObject(FontBody);
    DeleteObject(FontEn);
    DeleteDC(Hdc);

    // Composite foreground over 2px black outline halo (RGBA byte order for DXGI_FORMAT_R8G8B8A8_UNORM)
    std::vector<uint32_t> Rgba(Npx, 0);
    for (int Py = 0; Py < H; ++Py)
    {
        for (int Px = 0; Px < W; ++Px)
        {
            uint8_t Halo = 0;
            for (int Dy = -2; Dy <= 2; ++Dy)
            {
                const int Ny = Py + Dy;
                if (Ny < 0 || Ny >= H) continue;
                for (int Dx = -2; Dx <= 2; ++Dx)
                {
                    if (Dx * Dx + Dy * Dy > 5) continue;
                    const int Nx = Px + Dx;
                    if (Nx < 0 || Nx >= W) continue;
                    const uint8_t C = Cov[static_cast<size_t>(Ny) * W + Nx];
                    if (C > Halo) Halo = C;
                }
            }
            const size_t I = static_cast<size_t>(Py) * W + Px;
            const uint8_t Afg = Cov[I];
            if (!Halo && !Afg)
                continue;
            const float F = Afg / 255.0f;
            const uint8_t OutR = static_cast<uint8_t>(ColR[I] * F);
            const uint8_t OutG = static_cast<uint8_t>(ColG[I] * F);
            const uint8_t OutB = static_cast<uint8_t>(ColB[I] * F);
            const uint8_t OutA = (std::max)(Afg, static_cast<uint8_t>(Halo * 0.92f));
            Rgba[I] = static_cast<uint32_t>(OutR) |
                      (static_cast<uint32_t>(OutG) << 8) |
                      (static_cast<uint32_t>(OutB) << 16) |
                      (static_cast<uint32_t>(OutA) << 24);
        }
    }

    D3D11_TEXTURE2D_DESC Desc{};
    Desc.Width = static_cast<UINT>(W);
    Desc.Height = static_cast<UINT>(H);
    Desc.MipLevels = 1;
    Desc.ArraySize = 1;
    Desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    Desc.SampleDesc.Count = 1;
    Desc.Usage = D3D11_USAGE_IMMUTABLE;
    Desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA Init{Rgba.data(), static_cast<UINT>(W * 4), 0};
    ID3D11Texture2D* Tex = nullptr;
    if (SUCCEEDED(Dev->CreateTexture2D(&Desc, &Init, &Tex)) && Tex)
    {
        Dev->CreateShaderResourceView(Tex, nullptr, &SrvSub);
        Tex->Release();
        if (SrvSub)
        {
            TexW = W;
            TexH = H;
        }
    }
}

void DessinerSousTitres(ID3D11Device* Dev)
{
    if (ModeSousTitres == 0)
        return;

    SousTitreActif S;
    {
        std::lock_guard<std::mutex> G(VerrouSub);
        S = EtatSub;
    }
    if (!S.Actif || S.TexteEn.empty())
        return;

    const ImVec2 Disp = ImGui::GetIO().DisplaySize;
    if (Disp.x < 100.0f || Disp.y < 100.0f)
        return;

    const int BasePx = std::clamp(static_cast<int>(Disp.y * (TaillePoliceSous == 0 ? 0.023f : TaillePoliceSous == 2 ? 0.034f : 0.028f)), 16, 46);
    const int MaxBoxW = std::clamp(static_cast<int>(Disp.x * 0.72f), 460, 1280);
    const std::string Cle = S.Speaker + "\x01" + S.TexteEn;
    if (!SrvSub || Cle != CleRendue || BasePx != TailleRendue || ModeSousTitres != ModeRendu)
    {
        std::string SpTh, BodyTh;
        {
            std::lock_guard<std::mutex> G(VerrouSub);  // rempli par le fil du jeu (ChargerTraductions)
            TraduireLigne(S.TexteEn, S.Speaker, SpTh, BodyTh);
        }
        const std::wstring WSp = SpTh.empty() ? L"" : Utf8VersUtf16(SpTh + ":");
        const std::wstring WBd = Utf8VersUtf16(BodyTh);
        const std::wstring WEn = (ModeSousTitres == 2 && BodyTh != S.TexteEn) ? Utf8VersUtf16(S.TexteEn) : L"";
        ConstruireTexture(Dev, WSp, WBd, WEn, S.R, S.G, S.B, MaxBoxW, BasePx);
        CleRendue = Cle;
        TailleRendue = BasePx;
        ModeRendu = ModeSousTitres;
        if (SrvSub && RendusLogges < 5 && Journal)
        {
            ++RendusLogges;
            Noter("coop: Thai subtitle rendered [%s]: '%s' -> '%s' (%dx%d px)\n",
                  SpTh.c_str(), S.TexteEn.c_str(), BodyTh.c_str(), TexW, TexH);
        }
    }

    if (!SrvSub || TexW <= 0 || TexH <= 0)
        return;

    const float X = (Disp.x - TexW) * 0.5f;
    const float Y = Disp.y - TexH - (std::max)(26.0f, Disp.y * 0.055f);
    ImDrawList* DL = ImGui::GetBackgroundDrawList();
    DL->AddRectFilled(ImVec2(X, Y), ImVec2(X + TexW, Y + TexH), IM_COL32(8, 10, 14, 155), 8.0f);
    DL->AddImage(reinterpret_cast<ImTextureID>(SrvSub), ImVec2(X, Y), ImVec2(X + TexW, Y + TexH));
}
}  // namespace Subtitles
