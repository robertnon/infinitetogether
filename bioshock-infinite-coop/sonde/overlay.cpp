// Dear ImGui (DirectX 11) interface for BioShock Infinite Co-op: Radmin/UDP/Steam setup,
// overhead partner nameplate, live sync stats, cutscene unstick tool, and gameplay toggles.
// Included directly by sonde/coop.cpp inside namespace Coop.
#pragma once

void ArreterReseau();
bool ReconfigurerReseau(Role NouveauRole, const std::string& HoteTexte, int Port, uint64_t AmiId, bool SauverIni);

namespace Overlay
{
std::recursive_mutex VerrouImGui;
std::mutex VerrouCmd;

bool HookDX11Pose = false;
bool HookDX11Tente = false;
bool ImGuiPrete = false;
bool OverlayOuvert = false;
bool AutoOuvertFait = false;
bool AfficherNomTete = true;
bool AfficherBarrePartenaire = true;
double HeureAutoOuverture = 0.0;

IDXGISwapChain* SwapChainCourante = nullptr;
ID3D11Device* DeviceDX11 = nullptr;
ID3D11DeviceContext* ContexteDX11 = nullptr;
ID3D11RenderTargetView* RtvDX11 = nullptr;
HWND FenetreImGui = nullptr;

using FnPresent = HRESULT(__stdcall*)(IDXGISwapChain*, UINT, UINT);
using FnResizeBuffers = HRESULT(__stdcall*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
FnPresent VraiPresent = nullptr;
FnResizeBuffers VraiResizeBuffers = nullptr;

// Buffered UI state (filled on game thread, read on render thread under VerrouCmd)
struct SnapshotUI
{
    bool Actif = false;
    bool Connecte = false;
    bool PartenaireIci = false;
    Role MonRole = Role::Hote;
    int Moi = -1;
    int Port = 7777;
    char AdresseHote[128] = {};
    uint64_t MonSteam = 0;
    uint64_t AmiSteam = 0;
    char IpLocale[64] = {};
    char Monde[64] = {};
    char MonNom[24] = {};
    char NomPartenaire[24] = "Partner";
    float ViePartenaire = 0.0f, VieMaxPartenaire = 0.0f;
    float BouclierPartenaire = 0.0f, BouclierMaxPartenaire = 0.0f;
    bool JoueurPartenaireMort = false;
    bool TagValide = false;
    double HeadPos[3] = {};
    double CamPos[3] = {};
    int CamRot[3] = {};
    float CamFov = 75.0f;
    unsigned Envoyes = 0, Recus = 0, Rejetes = 0;
    unsigned HistEnv = 0, HistApp = 0, HistEtat = 0;
    int LizIci = -1, LizHote = -1;
    bool Collisions = false, TirAllie = false, PauseFocus = false, Triche = false;
    bool SanteIndep = true;
    int ModeCutscene = 1;
    bool PausePartagee = false;
    bool OnlineNoPause = true;
    char PauserNom[24] = {};
    bool CamValide = false;
    double TempsMaintenant = 0.0;
    std::vector<EnnemiHUD> EnnemisHUD;
    std::vector<DmgPopupHUD> DegatsHUD;
    bool BarriereActive = false;
    bool BarriereMoiPret = false;
    bool BarrierePartenairePret = false;
    double BarriereDistM = 0.0;
    double BarrierePosW[3] = {};
    char BarriereLabel[64] = {};
    bool VoteActive = false;
    char VotePrompt[64] = {};
    char VoteOpt1[32] = {};
    char VoteOpt2[32] = {};
    uint8_t VoteMoi = 0;
    uint8_t VotePartenaire = 0;
    float VoteResteS = 0.0f;
    uint32_t StoryEpoch = 1;
    char HostSection[48] = {};
};

// UI form state (render thread only, protected by VerrouImGui)
int ModeChoisi = 0;  // 0 = Host (Radmin/LAN), 1 = Client (Join IP), 2 = Steam P2P
char ChampIp[128] = "26.0.0.1";
int ChampPort = 7777;
char ChampSteam[32] = "";
char ChampNom[24] = "";
bool SauverIni = true;
bool FormulaireInit = false;

enum class TypeCmd { Aucune, Connecter, Deconnecter, Rejoindre, Unstick, TogglePause, ForcerBarriere, Vote1, Vote2 };
struct CmdUI
{
    TypeCmd Type = TypeCmd::Aucune;
    Role R = Role::Hote;
    std::string Hote;
    std::string Nom;
    int Port = 7777;
    uint64_t AmiId = 0;
    bool Sauver = true;
} CmdEnAttente;
SnapshotUI Snap;

std::string DetecterIpLocale()
{
    WSADATA W;
    static bool WsaInit = false;
    if (!WsaInit)
        WsaInit = (WSAStartup(MAKEWORD(2, 2), &W) == 0);

    char Host[256] = {};
    if (gethostname(Host, sizeof(Host)) != 0)
        return "";
    addrinfo Hints{};
    Hints.ai_family = AF_INET;
    addrinfo* Res = nullptr;
    if (getaddrinfo(Host, nullptr, &Hints, &Res) != 0 || !Res)
        return "";

    std::string IpRadmin, IpAutre;
    for (addrinfo* P = Res; P; P = P->ai_next)
    {
        auto* Sin = reinterpret_cast<sockaddr_in*>(P->ai_addr);
        char Buf[64] = {};
        if (inet_ntop(AF_INET, &Sin->sin_addr, Buf, sizeof(Buf)))
        {
            const std::string S(Buf);
            if (S.rfind("26.", 0) == 0 && IpRadmin.empty())
                IpRadmin = S;
            else if (S != "127.0.0.1" && IpAutre.empty())
                IpAutre = S;
        }
    }
    freeaddrinfo(Res);
    return !IpRadmin.empty() ? IpRadmin : IpAutre;
}

uint64_t LireSteamIdLocal()
{
    const HMODULE S = GetModuleHandleW(L"steam_api.dll");
    if (!S)
        return 0;
    using FnIface = void*(__cdecl*)();
    using FnId = uint64_t(__cdecl*)(void*);
    const auto UserFn = reinterpret_cast<FnIface>(GetProcAddress(S, "SteamAPI_SteamUser_v020"));
    const auto IdFn = reinterpret_cast<FnId>(GetProcAddress(S, "SteamAPI_ISteamUser_GetSteamID"));
    void* U = UserFn ? UserFn() : nullptr;
    return (U && IdFn) ? IdFn(U) : 0;
}

void SynchroniserFormulaireDepuisConfig()
{
    if (FormulaireInit)
        return;
    FormulaireInit = true;
    InitialiserNomLocal();
    strncpy_s(ChampNom, MonNomJoueur, sizeof(ChampNom) - 1);
    if (MonRole == Role::Client)
    {
        ModeChoisi = 1;
        if (!AdresseHote.empty())
        {
            const size_t Colon = AdresseHote.rfind(':');
            if (Colon != std::string::npos)
            {
                strncpy_s(ChampIp, AdresseHote.substr(0, Colon).c_str(), sizeof(ChampIp) - 1);
                const int P = atoi(AdresseHote.substr(Colon + 1).c_str());
                if (P > 0 && P <= 65535)
                    ChampPort = P;
            }
            else
                strncpy_s(ChampIp, AdresseHote.c_str(), sizeof(ChampIp) - 1);
        }
    }
    else if (MonRole == Role::Steam)
    {
        ModeChoisi = 2;
        if (Ami)
            sprintf_s(ChampSteam, "%llu", Ami);
    }
    else
    {
        ModeChoisi = 0;
        if (PortLocal > 0 && PortLocal <= 65535)
            ChampPort = PortLocal;
    }
}

void CreerRTV(IDXGISwapChain* SC)
{
    if (!SC || !DeviceDX11 || RtvDX11)
        return;
    ID3D11Texture2D* BackBuffer = nullptr;
    if (SUCCEEDED(SC->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&BackBuffer))) && BackBuffer)
    {
        DeviceDX11->CreateRenderTargetView(BackBuffer, nullptr, &RtvDX11);
        BackBuffer->Release();
    }
}

void InitialiserImGui(IDXGISwapChain* SC)
{
    if (ImGuiPrete || !SC || !FenetreCoop)
        return;
    DXGI_SWAP_CHAIN_DESC Desc{};
    if (FAILED(SC->GetDesc(&Desc)))
        return;
    if (Desc.OutputWindow != FenetreCoop)
    {
        static bool LogWindowDiff = false;
        if (!LogWindowDiff)
        {
            LogWindowDiff = true;
            Noter("coop : overlay swapchain window=%p != FenetreCoop=%p (utilisation OutputWindow)\n",
                  Desc.OutputWindow, FenetreCoop);
        }
    }
    if (FAILED(SC->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&DeviceDX11))) || !DeviceDX11)
        return;
    DeviceDX11->GetImmediateContext(&ContexteDX11);
    if (!ContexteDX11)
        return;

    FenetreImGui = Desc.OutputWindow ? Desc.OutputWindow : FenetreCoop;
    CreerRTV(SC);
    if (!RtvDX11)
        return;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;  // keep game folder clean
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui::StyleColorsDark();

    ImGuiStyle& St = ImGui::GetStyle();
    St.WindowRounding = 6.0f;
    St.FrameRounding = 4.0f;
    St.FramePadding = ImVec2(8, 5);
    St.ItemSpacing = ImVec2(8, 6);
    St.Colors[ImGuiCol_TitleBgActive] = ImVec4(0.14f, 0.34f, 0.54f, 1.0f);
    St.Colors[ImGuiCol_Button] = ImVec4(0.18f, 0.44f, 0.70f, 0.85f);
    St.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.24f, 0.54f, 0.84f, 1.0f);

    ImGui_ImplWin32_Init(FenetreImGui);
    ImGui_ImplDX11_Init(DeviceDX11, ContexteDX11);
    SwapChainCourante = SC;
    ImGuiPrete = true;
    Noter("coop: ImGui DX11 overlay initialized\n");
}

bool ProjeterEcran(const SnapshotUI& S, const double TargetW[3], const ImVec2& Disp, float& OutX, float& OutY,
                   double* OutDist = nullptr)
{
    if (!S.CamValide || Disp.x < 10.0f || Disp.y < 10.0f || S.CamFov < 5.0f || S.CamFov > 170.0f)
        return false;

    constexpr double TwoPiOver65536 = 6.28318530717958647692 / 65536.0;
    const double P = S.CamRot[0] * TwoPiOver65536;
    const double Y = S.CamRot[1] * TwoPiOver65536;
    const double R = S.CamRot[2] * TwoPiOver65536;
    const double SP = std::sin(P), CP = std::cos(P);
    const double SY = std::sin(Y), CY = std::cos(Y);
    const double SR = std::sin(R), CR = std::cos(R);

    const double Fwd[3] = {CP * CY, CP * SY, SP};
    const double Right[3] = {SR * SP * CY - CR * SY, SR * SP * SY + CR * CY, -SR * CP};
    const double Up[3] = {-(CR * SP * CY + SR * SY), CY * SR - CR * SP * SY, CR * CP};

    const double DX = TargetW[0] - S.CamPos[0];
    const double DY = TargetW[1] - S.CamPos[1];
    const double DZ = TargetW[2] - S.CamPos[2];

    const double Vx = DX * Fwd[0] + DY * Fwd[1] + DZ * Fwd[2];
    if (Vx <= 10.0)
        return false;

    const double Vy = DX * Right[0] + DY * Right[1] + DZ * Right[2];
    const double Vz = DX * Up[0] + DY * Up[1] + DZ * Up[2];
    const double HalfFovRad = S.CamFov * (3.14159265358979323846 / 360.0);
    const double Focal = (Disp.x * 0.5) / std::tan(HalfFovRad);
    OutX = static_cast<float>((Disp.x * 0.5) + (Vy / Vx) * Focal);
    OutY = static_cast<float>((Disp.y * 0.5) - (Vz / Vx) * Focal);
    if (OutX < -120.0f || OutX > Disp.x + 120.0f || OutY < -80.0f || OutY > Disp.y + 80.0f)
        return false;
    if (OutDist)
        *OutDist = std::sqrt(DX * DX + DY * DY + DZ * DZ);
    return true;
}

void DessinerNomPartenaire(const SnapshotUI& S)
{
    if (!AfficherNomTete || !S.TagValide)
        return;
    const ImVec2 Disp = ImGui::GetIO().DisplaySize;
    float ScreenX = 0.0f, ScreenY = 0.0f;
    double DistUU = 0.0;
    if (!ProjeterEcran(S, S.HeadPos, Disp, ScreenX, ScreenY, &DistUU))
        return;

    const double DistM = DistUU / 100.0;
    char Label[48];
    sprintf_s(Label, "%s (%.0fm)", S.NomPartenaire[0] ? S.NomPartenaire : "Partner", DistM);

    ImDrawList* DL = ImGui::GetBackgroundDrawList();
    const ImVec2 TextSz = ImGui::CalcTextSize(Label);
    const float PadX = 8.0f, PadY = 4.0f;
    const ImVec2 BoxMin(ScreenX - TextSz.x * 0.5f - PadX, ScreenY - TextSz.y - PadY * 2.0f);
    const ImVec2 BoxMax(ScreenX + TextSz.x * 0.5f + PadX, ScreenY);
    DL->AddRectFilled(BoxMin, BoxMax, IM_COL32(12, 18, 28, 175), 5.0f);
    DL->AddRect(BoxMin, BoxMax, IM_COL32(80, 190, 255, 200), 5.0f, 0, 1.2f);
    const ImVec2 TextPos(BoxMin.x + PadX, BoxMin.y + PadY);
    DL->AddText(ImVec2(TextPos.x + 1.0f, TextPos.y + 1.0f), IM_COL32(0, 0, 0, 220), Label);
    DL->AddText(TextPos, IM_COL32(235, 248, 255, 255), Label);
}

void DessinerEnnemisHUD(const SnapshotUI& S)
{
    if (!AfficherEnnemiHP || !S.CamValide || S.EnnemisHUD.empty())
        return;
    const ImVec2 Disp = ImGui::GetIO().DisplaySize;
    ImDrawList* DL = ImGui::GetBackgroundDrawList();
    for (const auto& E : S.EnnemisHUD)
    {
        const double Pos[3] = {E.Pos[0], E.Pos[1], E.Pos[2]};
        float SX = 0.0f, SY = 0.0f;
        double DistUU = 0.0;
        if (!ProjeterEcran(S, Pos, Disp, SX, SY, &DistUU))
            continue;
        const float Scale = std::clamp(1400.0f / (std::max)(400.0f, static_cast<float>(DistUU)), 0.72f, 1.25f);
        const float W = 82.0f * Scale;
        const float HH = 7.0f * Scale;
        const float HS = 4.5f * Scale;
        const bool HasShield = E.ShieldMax > 0.5f;
        const float TotalH = HH + (HasShield ? (HS + 2.0f) : 0.0f);
        float X = SX - W * 0.5f;
        float Y = SY - TotalH - 6.0f;

        if (HasShield)
        {
            const float FS = std::clamp(E.Shield / E.ShieldMax, 0.0f, 1.0f);
            DL->AddRectFilled(ImVec2(X - 1.0f, Y - 1.0f), ImVec2(X + W + 1.0f, Y + HS + 1.0f), IM_COL32(14, 14, 16, 200), 1.5f);
            if (FS > 0.0f)
                DL->AddRectFilled(ImVec2(X, Y), ImVec2(X + W * FS, Y + HS), IM_COL32(235, 192, 62, 235), 1.0f);
            Y += HS + 2.0f;
        }
        const float FH = std::clamp(E.Health / (std::max)(1.0f, E.HealthMax), 0.0f, 1.0f);
        DL->AddRectFilled(ImVec2(X - 1.0f, Y - 1.0f), ImVec2(X + W + 1.0f, Y + HH + 1.0f), IM_COL32(18, 10, 10, 215), 1.5f);
        if (FH > 0.0f)
            DL->AddRectFilled(ImVec2(X, Y), ImVec2(X + W * FH, Y + HH), IM_COL32(205, 42, 42, 240), 1.0f);
        DL->AddRect(ImVec2(X - 1.0f, Y - 1.0f), ImVec2(X + W + 1.0f, Y + HH + 1.0f), IM_COL32(170, 142, 82, 200), 1.5f);
    }
}

void DessinerDegatsFlottants(const SnapshotUI& S)
{
    if (!AfficherDegatsFlottants || !S.CamValide || S.DegatsHUD.empty())
        return;
    const ImVec2 Disp = ImGui::GetIO().DisplaySize;
    ImDrawList* DL = ImGui::GetBackgroundDrawList();
    for (size_t I = 0; I < S.DegatsHUD.size(); ++I)
    {
        const auto& D = S.DegatsHUD[I];
        const double Age = S.TempsMaintenant - D.SpawnTime;
        if (Age < 0.0 || Age > 0.85)
            continue;
        const double Pos[3] = {D.Pos[0], D.Pos[1], D.Pos[2]};
        float SX = 0.0f, SY = 0.0f;
        if (!ProjeterEcran(S, Pos, Disp, SX, SY))
            continue;
        const float TNorm = static_cast<float>(Age / 0.85);
        const float DriftX = ((static_cast<int>(I) % 5) - 2) * 8.0f;
        const float PY = SY - 18.0f - TNorm * 38.0f;
        const float PX = SX + DriftX;
        const int Alpha = static_cast<int>(255.0f * (1.0f - TNorm * TNorm));
        char Txt[24];
        sprintf_s(Txt, "%.0f", D.Amount);
        const ImVec2 TSz = ImGui::CalcTextSize(Txt);
        const ImU32 Col = D.FromPartner
                              ? IM_COL32(150, 220, 255, Alpha)
                              : (D.HitShield ? IM_COL32(255, 212, 84, Alpha) : IM_COL32(255, 248, 240, Alpha));
        DL->AddText(ImVec2(PX - TSz.x * 0.5f + 1.0f, PY + 1.0f), IM_COL32(0, 0, 0, Alpha), Txt);
        DL->AddText(ImVec2(PX - TSz.x * 0.5f, PY), Col, Txt);
    }
}

void DessinerBannierePause(const SnapshotUI& S)
{
    if (!S.PausePartagee)
        return;
    const ImVec2 Disp = ImGui::GetIO().DisplaySize;
    if (Disp.x < 100.0f)
        return;
    char Txt[96];
    sprintf_s(Txt, "GAME PAUSED BY %s  (Resume in MULTIPLAYER menu or F9)",
              S.PauserNom[0] ? S.PauserNom : "Player");
    ImDrawList* DL = ImGui::GetBackgroundDrawList();
    const ImVec2 TSz = ImGui::CalcTextSize(Txt);
    const float PadX = 16.0f, PadY = 8.0f;
    const float CX = Disp.x * 0.5f;
    const float TopY = 24.0f;
    const ImVec2 BMin(CX - TSz.x * 0.5f - PadX, TopY);
    const ImVec2 BMax(CX + TSz.x * 0.5f + PadX, TopY + TSz.y + PadY * 2.0f);
    DL->AddRectFilled(BMin, BMax, IM_COL32(20, 14, 12, 220), 6.0f);
    DL->AddRect(BMin, BMax, IM_COL32(235, 192, 62, 240), 6.0f, 0, 1.6f);
    DL->AddText(ImVec2(BMin.x + PadX + 1.0f, BMin.y + PadY + 1.0f), IM_COL32(0, 0, 0, 240), Txt);
    DL->AddText(ImVec2(BMin.x + PadX, BMin.y + PadY), IM_COL32(255, 232, 145, 255), Txt);
}

void DessinerBarriereHUD(const SnapshotUI& S)
{
    if (!S.BarriereActive)
        return;
    const ImVec2 Disp = ImGui::GetIO().DisplaySize;
    if (Disp.x < 100.0f)
        return;
    ImDrawList* DL = ImGui::GetBackgroundDrawList();

    char Txt[128];
    const char* Lbl = S.BarriereLabel[0] ? S.BarriereLabel : "Transition";
    if (S.BarriereMoiPret && !S.BarrierePartenairePret)
        sprintf_s(Txt, "WAITING FOR PARTNER AT %s (1/2)  -  %.0fm away", Lbl, S.BarriereDistM);
    else if (!S.BarriereMoiPret && S.BarrierePartenairePret)
        sprintf_s(Txt, "%s WAITING AT %s (1/2)  -  Walk within 5m or press E",
                  S.NomPartenaire[0] ? S.NomPartenaire : "Partner", Lbl);
    else
        sprintf_s(Txt, "PARTY BARRIER: %s (Proceeding...)", Lbl);

    const ImVec2 TSz = ImGui::CalcTextSize(Txt);
    const float PadX = 16.0f, PadY = 7.0f;
    const float CX = Disp.x * 0.5f;
    const float TopY = S.PausePartagee ? 68.0f : 24.0f;
    const ImVec2 BMin(CX - TSz.x * 0.5f - PadX, TopY);
    const ImVec2 BMax(CX + TSz.x * 0.5f + PadX, TopY + TSz.y + PadY * 2.0f);
    DL->AddRectFilled(BMin, BMax, IM_COL32(12, 22, 32, 220), 6.0f);
    DL->AddRect(BMin, BMax, IM_COL32(90, 200, 255, 240), 6.0f, 0, 1.5f);
    DL->AddText(ImVec2(BMin.x + PadX + 1.0f, BMin.y + PadY + 1.0f), IM_COL32(0, 0, 0, 240), Txt);
    DL->AddText(ImVec2(BMin.x + PadX, BMin.y + PadY), IM_COL32(215, 245, 255, 255), Txt);

    // 3D waypoint badge on the door for the approaching partner
    if (!S.BarriereMoiPret && S.CamValide)
    {
        float SX = 0.0f, SY = 0.0f;
        double DistUU = 0.0;
        if (ProjeterEcran(S, S.BarrierePosW, Disp, SX, SY, &DistUU))
        {
            char Wp[80];
            sprintf_s(Wp, "[DOOR: %s (%.0fm)]", Lbl, DistUU / 100.0);
            const ImVec2 WSz = ImGui::CalcTextSize(Wp);
            const ImVec2 WMin(SX - WSz.x * 0.5f - 8.0f, SY - WSz.y - 8.0f);
            const ImVec2 WMax(SX + WSz.x * 0.5f + 8.0f, SY);
            DL->AddRectFilled(WMin, WMax, IM_COL32(12, 22, 32, 205), 4.0f);
            DL->AddRect(WMin, WMax, IM_COL32(90, 210, 255, 240), 4.0f, 0, 1.4f);
            DL->AddText(ImVec2(WMin.x + 8.0f, WMin.y + 4.0f), IM_COL32(220, 248, 255, 255), Wp);
        }
    }
}

void DessinerVoteHUD(const SnapshotUI& S)
{
    if (!S.VoteActive)
        return;
    const ImVec2 Disp = ImGui::GetIO().DisplaySize;
    if (Disp.x < 100.0f)
        return;
    ImDrawList* DL = ImGui::GetBackgroundDrawList();

    char Head[96], L1[80], L2[80];
    sprintf_s(Head, "CO-OP CHOICE VOTE (%.0fs)  %s", S.VoteResteS, S.VotePrompt[0] ? S.VotePrompt : "Press [F1] or [F2]");
    sprintf_s(L1, "[F1] %s%s%s", S.VoteOpt1[0] ? S.VoteOpt1 : "Choice 1",
              S.VoteMoi == 1 ? " [YOU]" : "", S.VotePartenaire == 1 ? " [PARTNER]" : "");
    sprintf_s(L2, "[F2] %s%s%s", S.VoteOpt2[0] ? S.VoteOpt2 : "Choice 2",
              S.VoteMoi == 2 ? " [YOU]" : "", S.VotePartenaire == 2 ? " [PARTNER]" : "");

    const ImVec2 HSz = ImGui::CalcTextSize(Head);
    const ImVec2 S1 = ImGui::CalcTextSize(L1);
    const ImVec2 S2 = ImGui::CalcTextSize(L2);
    const float W = (std::max)({HSz.x, S1.x, S2.x}) + 36.0f;
    const float LineH = HSz.y + 8.0f;
    const float H = LineH * 3.0f + 16.0f;
    const float CX = Disp.x * 0.5f;
    const float TopY = Disp.y - H - 72.0f;

    const ImVec2 BMin(CX - W * 0.5f, TopY);
    const ImVec2 BMax(CX + W * 0.5f, TopY + H);
    DL->AddRectFilled(BMin, BMax, IM_COL32(16, 14, 18, 225), 7.0f);
    DL->AddRect(BMin, BMax, IM_COL32(235, 192, 62, 240), 7.0f, 0, 1.8f);
    DL->AddText(ImVec2(BMin.x + 14.0f, TopY + 8.0f), IM_COL32(255, 228, 130, 255), Head);
    DL->AddText(ImVec2(BMin.x + 18.0f, TopY + 8.0f + LineH),
                S.VoteMoi == 1 ? IM_COL32(120, 255, 160, 255) : IM_COL32(240, 240, 245, 255), L1);
    DL->AddText(ImVec2(BMin.x + 18.0f, TopY + 8.0f + LineH * 2.0f),
                S.VoteMoi == 2 ? IM_COL32(120, 255, 160, 255) : IM_COL32(240, 240, 245, 255), L2);
}

void DessinerBarrePartenaire(const SnapshotUI& S)
{
    if (!AfficherBarrePartenaire || !S.Connecte || _stricmp(S.Monde, "XEntry_P") == 0 || S.VieMaxPartenaire <= 0.0f)
        return;
    const ImVec2 Disp = ImGui::GetIO().DisplaySize;
    if (Disp.x < 100.0f || Disp.y < 100.0f)
        return;

    const float X = (std::max)(24.0f, Disp.x * 0.022f);
    float Y = (std::max)(96.0f, Disp.y * 0.145f);
    const float W = std::clamp(Disp.x * 0.165f, 180.0f, 290.0f);
    ImDrawList* DL = ImGui::GetBackgroundDrawList();

    const char* Nom = S.NomPartenaire[0] ? S.NomPartenaire : "Partner";
    const bool Mort = S.JoueurPartenaireMort || S.ViePartenaire <= 0.0f;
    char Header[48];
    if (Mort)
        sprintf_s(Header, "%s  [DEAD]", Nom);
    else
        sprintf_s(Header, "%s", Nom);

    const ImVec2 HeaderSz = ImGui::CalcTextSize(Header);
    DL->AddRectFilled(ImVec2(X - 4.0f, Y - 2.0f), ImVec2(X + (std::max)(W, HeaderSz.x + 10.0f) + 4.0f,
                      Y + HeaderSz.y + 4.0f), IM_COL32(14, 12, 10, 175), 3.0f);
    DL->AddText(ImVec2(X + 2.0f, Y + 1.0f), IM_COL32(0, 0, 0, 230), Header);
    DL->AddText(ImVec2(X + 1.0f, Y), Mort ? IM_COL32(255, 110, 110, 255) : IM_COL32(242, 224, 178, 255), Header);
    Y += HeaderSz.y + 4.0f;

    // Partner Shield bar (gold/amber, BioShock Infinite style, shown if shield is unlocked)
    if (S.BouclierMaxPartenaire > 0.0f)
    {
        constexpr float HShield = 8.0f;
        const float Frac = std::clamp(S.BouclierPartenaire / S.BouclierMaxPartenaire, 0.0f, 1.0f);
        DL->AddRectFilled(ImVec2(X, Y), ImVec2(X + W, Y + HShield), IM_COL32(18, 16, 14, 215), 2.0f);
        if (Frac > 0.0f)
        {
            DL->AddRectFilled(ImVec2(X + 1.0f, Y + 1.0f), ImVec2(X + 1.0f + (W - 2.0f) * Frac, Y + HShield - 1.0f),
                              IM_COL32(235, 192, 62, 235), 1.5f);
            DL->AddRectFilled(ImVec2(X + 1.0f, Y + 1.0f), ImVec2(X + 1.0f + (W - 2.0f) * Frac, Y + 3.0f),
                              IM_COL32(255, 232, 145, 130), 1.0f);
        }
        DL->AddRect(ImVec2(X, Y), ImVec2(X + W, Y + HShield), IM_COL32(170, 142, 82, 225), 2.0f, 0, 1.0f);
        Y += HShield + 3.0f;
    }

    // Partner Health bar (crimson BioShock red with brass trim & numeric HP)
    constexpr float HHealth = 15.0f;
    const float FracH = Mort ? 0.0f : std::clamp(S.ViePartenaire / S.VieMaxPartenaire, 0.0f, 1.0f);
    DL->AddRectFilled(ImVec2(X, Y), ImVec2(X + W, Y + HHealth), IM_COL32(22, 12, 12, 220), 2.0f);
    if (FracH > 0.0f)
    {
        DL->AddRectFilled(ImVec2(X + 1.0f, Y + 1.0f), ImVec2(X + 1.0f + (W - 2.0f) * FracH, Y + HHealth - 1.0f),
                          IM_COL32(185, 36, 36, 240), 1.5f);
        DL->AddRectFilled(ImVec2(X + 1.0f, Y + 1.0f), ImVec2(X + 1.0f + (W - 2.0f) * FracH, Y + 4.5f),
                          IM_COL32(235, 92, 92, 120), 1.0f);
    }
    DL->AddRect(ImVec2(X, Y), ImVec2(X + W, Y + HHealth), IM_COL32(170, 142, 82, 230), 2.0f, 0, 1.2f);

    char HpTxt[32];
    sprintf_s(HpTxt, "%.0f / %.0f", Mort ? 0.0f : S.ViePartenaire, S.VieMaxPartenaire);
    const ImVec2 HpSz = ImGui::CalcTextSize(HpTxt);
    const ImVec2 HpPos(X + (W - HpSz.x) * 0.5f, Y + (HHealth - HpSz.y) * 0.5f - 0.5f);
    DL->AddText(ImVec2(HpPos.x + 1.0f, HpPos.y + 1.0f), IM_COL32(0, 0, 0, 230), HpTxt);
    DL->AddText(HpPos, IM_COL32(255, 244, 240, 250), HpTxt);
}

void DessinerInterface()
{
    SynchroniserFormulaireDepuisConfig();

    SnapshotUI S;
    {
        std::lock_guard<std::mutex> G(VerrouCmd);
        S = Snap;
    }

    ImGui::GetIO().MouseDrawCursor = OverlayOuvert;
    DessinerNomPartenaire(S);
    DessinerEnnemisHUD(S);
    DessinerDegatsFlottants(S);
    DessinerBarrePartenaire(S);
    DessinerBannierePause(S);
    DessinerBarriereHUD(S);
    DessinerVoteHUD(S);
    Subtitles::DessinerSousTitres(DeviceDX11);

    // Compact badge when overlay is closed and disconnected/waiting
    if (!OverlayOuvert)
    {
        if (!S.Actif || !S.Connecte)
        {
            ImGui::SetNextWindowPos(ImVec2(14, 14), ImGuiCond_Always);
            ImGui::SetNextWindowBgAlpha(0.72f);
            constexpr ImGuiWindowFlags FlagsBadge = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                                    ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                                    ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs;
            if (ImGui::Begin("##CoopBadge", nullptr, FlagsBadge))
            {
                if (!S.Actif)
                    ImGui::TextColored(ImVec4(1.0f, 0.82f, 0.30f, 1.0f), "[F9 / INSERT] BioShock Infinite Co-op (Not Connected)");
                else
                    ImGui::TextColored(ImVec4(0.55f, 0.85f, 1.0f, 1.0f), "[F9 / INSERT] Co-op: Waiting for partner...");
            }
            ImGui::End();
        }
        return;
    }

    ImGui::SetNextWindowSize(ImVec2(430, 0), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(32, 32), ImGuiCond_FirstUseEver);
    bool Ouvert = OverlayOuvert;
    if (ImGui::Begin("BioShock Infinite Co-op (v0.15)  [F9 / INSERT]", &Ouvert, ImGuiWindowFlags_AlwaysAutoResize))
    {
        // Statut rapide
        if (!S.Actif)
            ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.25f, 1.0f), "Status: Disconnected (Choose Host or Join below)");
        else if (S.Connecte && S.PartenaireIci)
            ImGui::TextColored(ImVec4(0.35f, 1.0f, 0.45f, 1.0f), "Status: Connected & In Same Level (%s)", S.Monde);
        else if (S.Connecte)
            ImGui::TextColored(ImVec4(0.45f, 0.85f, 1.0f, 1.0f), "Status: Partner Connected (Different Area / Loading)");
        else
            ImGui::TextColored(ImVec4(1.0f, 0.9f, 0.35f, 1.0f), "Status: Listening / Waiting for partner...");

        if (S.IpLocale[0])
        {
            ImGui::Text("Your Radmin / LAN IP: %s", S.IpLocale);
            ImGui::SameLine();
            if (ImGui::SmallButton("Copy IP"))
                ImGui::SetClipboardText(S.IpLocale);
        }
        if (S.MonSteam)
        {
            char BufId[32];
            sprintf_s(BufId, "%llu", S.MonSteam);
            ImGui::Text("Your SteamID64: %s", BufId);
            ImGui::SameLine();
            if (ImGui::SmallButton("Copy ID"))
                ImGui::SetClipboardText(BufId);
        }

        ImGui::Separator();
        ImGui::InputText("Your Name", ChampNom, sizeof(ChampNom));
        ImGui::TextUnformatted("Connection Mode:");
        ImGui::RadioButton("Host (Radmin / LAN)", &ModeChoisi, 0);
        ImGui::SameLine();
        ImGui::RadioButton("Join (Client)", &ModeChoisi, 1);
        ImGui::SameLine();
        ImGui::RadioButton("Steam P2P", &ModeChoisi, 2);

        if (ModeChoisi == 0)
        {
            ImGui::InputInt("UDP Port", &ChampPort);
            if (ChampPort < 1) ChampPort = 1;
            if (ChampPort > 65535) ChampPort = 65535;
            ImGui::TextDisabled("Tell your friend to Join with your Radmin IP above.");
        }
        else if (ModeChoisi == 1)
        {
            ImGui::InputText("Host Radmin IP", ChampIp, sizeof(ChampIp));
            ImGui::InputInt("Host Port", &ChampPort);
            if (ChampPort < 1) ChampPort = 1;
            if (ChampPort > 65535) ChampPort = 65535;
        }
        else
        {
            ImGui::InputText("Friend SteamID64", ChampSteam, sizeof(ChampSteam));
        }

        ImGui::Checkbox("Save settings to coop.ini", &SauverIni);

        const char* BtnLabel = (ModeChoisi == 0) ? "Start Hosting" : "Connect";
        if (ImGui::Button(BtnLabel, ImVec2(170, 0)))
        {
            std::lock_guard<std::mutex> G(VerrouCmd);
            CmdEnAttente.Type = TypeCmd::Connecter;
            CmdEnAttente.R = (ModeChoisi == 0) ? Role::Hote : (ModeChoisi == 1) ? Role::Client : Role::Steam;
            CmdEnAttente.Hote = ChampIp;
            CmdEnAttente.Nom = ChampNom;
            CmdEnAttente.Port = ChampPort;
            CmdEnAttente.AmiId = _strtoui64(ChampSteam, nullptr, 10);
            CmdEnAttente.Sauver = SauverIni;
        }
        ImGui::SameLine();
        if (ImGui::Button("Disconnect", ImVec2(120, 0)))
        {
            std::lock_guard<std::mutex> G(VerrouCmd);
            CmdEnAttente.Type = TypeCmd::Deconnecter;
        }

        if (ImGui::Button("Unstick Cutscene / Camera", ImVec2(210, 0)))
        {
            std::lock_guard<std::mutex> G(VerrouCmd);
            CmdEnAttente.Type = TypeCmd::Unstick;
        }

        ImGui::Separator();
        ImGui::SetNextItemWidth(240.0f);
        if (ImGui::Combo("Cutscene Sync", &Histoire::ModeCutscene,
                         "Off (Independent)\0Both Follow (Client <-> Host)\0Host Leads Only\0"))
            Noter("coop: cutscene sync mode = %d\n", Histoire::ModeCutscene);

        ImGui::SetNextItemWidth(160.0f);
        if (ImGui::Combo("Thai Subtitles", &Subtitles::ModeSousTitres,
                         "Off\0Thai Only\0Thai + English\0"))
            Noter("coop: Thai subtitles mode = %d\n", Subtitles::ModeSousTitres);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(90.0f);
        ImGui::Combo("Size", &Subtitles::TaillePoliceSous, "Small\0Medium\0Large\0");

        if (ImGui::Checkbox("Independent Player HP", &SanteIndependante))
            Noter("coop: independent player HP: %s\n", SanteIndependante ? "on" : "off");
        ImGui::SameLine();
        ImGui::Checkbox("Partner HP Bar", &AfficherBarrePartenaire);

        if (S.Actif)
        {
            ImGui::Separator();
            if (ImGui::Button("Warp to Partner (F8)"))
            {
                std::lock_guard<std::mutex> G(VerrouCmd);
                CmdEnAttente.Type = TypeCmd::Rejoindre;
            }
            if (S.Connecte)
            {
                ImGui::SameLine();
                if (ImGui::Button(S.PausePartagee ? "Resume Game (All)" : "Pause Game (All)"))
                {
                    std::lock_guard<std::mutex> G(VerrouCmd);
                    CmdEnAttente.Type = TypeCmd::TogglePause;
                }
            }
            ImGui::Text("Packets Tx:%u Rx:%u", S.Envoyes, S.Recus);

            ImGui::Text("Story Sync: Events %u sent / %u applied | World States %u (Epoch %u)", S.HistEnv, S.HistApp,
                        S.HistEtat, S.StoryEpoch);
            if (S.HostSection[0])
                ImGui::Text("Host Gameplay Section: %s", S.HostSection);
            if (S.LizIci >= 0 || S.LizHote >= 0)
                ImGui::Text("Elizabeth: Local=%s | Host=%s", S.LizIci > 0 ? "Active" : "No",
                            S.LizHote > 0 ? "Active" : "No");

            ImGui::Separator();
            ImGui::Checkbox("Partner Nameplate", &AfficherNomTete);
            ImGui::SameLine();
            if (ImGui::Checkbox("Partner Collisions", &CollisionsPartenaire))
                Noter("coop: partner collisions: %s\n", CollisionsPartenaire ? "on" : "off");

            if (ImGui::Checkbox("Friendly Fire", &TirAllieActif))
                Noter("coop: friendly fire: %s\n", TirAllieActif ? "on" : "off");
            ImGui::SameLine();
            if (ImGui::Checkbox("Pause on Alt-Tab", &PauseFocus))
                Noter("coop: pause on alt-tab: %s\n", PauseFocus ? "on" : "off");

            if (ImGui::Checkbox("Online No-Pause (ESC/Shops)", &OnlineNoPause))
                Noter("coop: online no-pause: %s\n", OnlineNoPause ? "on" : "off");
            ImGui::SameLine();
            if (ImGui::Checkbox("Unlimited Vigors", &TricheToniques))
                Noter("coop: unlimited vigors: %s\n", TricheToniques ? "on" : "off");

            ImGui::Checkbox("Enemy HP Bars", &AfficherEnnemiHP);
            ImGui::SameLine();
            ImGui::Checkbox("Damage Numbers", &AfficherDegatsFlottants);
            ImGui::SameLine();
            ImGui::Checkbox("Partner Dmg", &AfficherDegatsPartenaire);

            ImGui::Checkbox("Transition Door Barrier", &BarrierePorteActive);
            ImGui::SameLine();
            ImGui::Checkbox("Share Items (No Health)", &PartageObjetsSaufSante);
            ImGui::Checkbox("Shared Elizabeth", &SharedElizabethActif);
            ImGui::SameLine();
            ImGui::Checkbox("Choice Voting", &VoteChoixActif);
            ImGui::Checkbox("Host-Authoritative World", &MondeAutoriteHote);
            if (S.BarriereActive)
            {
                if (ImGui::Button("Force Proceed Barrier"))
                {
                    std::lock_guard<std::mutex> G(VerrouCmd);
                    CmdEnAttente.Type = TypeCmd::ForcerBarriere;
                }
            }
            if (S.VoteActive)
            {
                if (ImGui::Button("Vote Choice 1 [F1]"))
                {
                    std::lock_guard<std::mutex> G(VerrouCmd);
                    CmdEnAttente.Type = TypeCmd::Vote1;
                }
                ImGui::SameLine();
                if (ImGui::Button("Vote Choice 2 [F2]"))
                {
                    std::lock_guard<std::mutex> G(VerrouCmd);
                    CmdEnAttente.Type = TypeCmd::Vote2;
                }
            }
        }
    }
    ImGui::End();
    OverlayOuvert = Ouvert;
}

HRESULT __stdcall HookedPresent(IDXGISwapChain* SC, UINT SyncInterval, UINT Flags)
{
    {
        std::lock_guard<std::recursive_mutex> G(VerrouImGui);
        if (!ImGuiPrete && FenetreCoop)
            InitialiserImGui(SC);
        if (ImGuiPrete && SC == SwapChainCourante)
        {
            if (!RtvDX11)
                CreerRTV(SC);
            if (RtvDX11)
            {
                ID3D11RenderTargetView* PrevRtv = nullptr;
                ID3D11DepthStencilView* PrevDsv = nullptr;
                ContexteDX11->OMGetRenderTargets(1, &PrevRtv, &PrevDsv);

                ImGui_ImplDX11_NewFrame();
                ImGui_ImplWin32_NewFrame();
                ImGui::NewFrame();
                DessinerInterface();
                ImGui::Render();
                ContexteDX11->OMSetRenderTargets(1, &RtvDX11, nullptr);
                ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

                ContexteDX11->OMSetRenderTargets(1, &PrevRtv, PrevDsv);
                if (PrevRtv) PrevRtv->Release();
                if (PrevDsv) PrevDsv->Release();
            }
        }
    }
    return VraiPresent(SC, SyncInterval, Flags);
}

HRESULT __stdcall HookedResizeBuffers(IDXGISwapChain* SC, UINT BufferCount, UINT Width, UINT Height,
                                      DXGI_FORMAT NewFormat, UINT SwapChainFlags)
{
    {
        std::lock_guard<std::recursive_mutex> G(VerrouImGui);
        if (SC == SwapChainCourante)
        {
            Subtitles::LibererTextureSousTitres();
            if (RtvDX11)
            {
                RtvDX11->Release();
                RtvDX11 = nullptr;
            }
        }
    }
    return VraiResizeBuffers(SC, BufferCount, Width, Height, NewFormat, SwapChainFlags);
}

void* DetournerDXGI(uintptr_t Adr, void** VtableSlot, void* Nouveau)
{
    if (!Adr || !Nouveau)
        return nullptr;
    const unsigned char* B = reinterpret_cast<const unsigned char*>(Adr);
    Noter("coop: DXGI overlay slot=%p addr=%p bytes=%02x %02x %02x %02x %02x %02x %02x %02x\n",
          VtableSlot, reinterpret_cast<void*>(Adr), B[0], B[1], B[2], B[3], B[4], B[5], B[6], B[7]);

    size_t Len = 0;
    if (B[0] == 0x8B && B[1] == 0xFF && B[2] == 0x55 && B[3] == 0x8B && B[4] == 0xEC)
        Len = 5;  // mov edi, edi; push ebp; mov ebp, esp
    else if (B[0] == 0x55 && B[1] == 0x8B && B[2] == 0xEC && B[3] == 0x6A && B[4] == 0xFF)
        Len = 5;  // push ebp; mov ebp, esp; push -1
    else if (B[0] == 0x55 && B[1] == 0x8B && B[2] == 0xEC && B[3] == 0x83 && B[4] == 0xEC)
        Len = 6;  // push ebp; mov ebp, esp; sub esp, imm8
    else if (B[0] == 0x55 && B[1] == 0x8B && B[2] == 0xEC && B[3] == 0x81 && B[4] == 0xEC)
        Len = 9;  // push ebp; mov ebp, esp; sub esp, imm32
    if (Len)
        return Detourner(Adr, nullptr, Len, Nouveau);

    // Déjà accroché (Steam Overlay, etc.) : remplace l'entrée de vtable directement pour chaîner proprement
    if (VtableSlot)
    {
        DWORD Anc = 0;
        if (VirtualProtect(VtableSlot, sizeof(void*), PAGE_READWRITE, &Anc))
        {
            void* Orig = *VtableSlot;
            *VtableSlot = Nouveau;
            VirtualProtect(VtableSlot, sizeof(void*), Anc, &Anc);
            return Orig;
        }
    }
    return nullptr;
}

void InstallerHookDX11()
{
    if (HookDX11Tente)
        return;
    HookDX11Tente = true;

    const HMODULE ModD3D11 = GetModuleHandleW(L"C:\\Windows\\SysWOW64\\d3d11.dll")
                                 ? GetModuleHandleW(L"C:\\Windows\\SysWOW64\\d3d11.dll")
                                 : GetModuleHandleW(L"C:\\Windows\\System32\\d3d11.dll");
    HMODULE RealMod = ModD3D11;
    if (!RealMod)
    {
        wchar_t Sys[MAX_PATH];
        GetSystemDirectoryW(Sys, MAX_PATH);
        wcscat_s(Sys, L"\\d3d11.dll");
        RealMod = LoadLibraryW(Sys);
    }
    if (!RealMod)
        return;

    using FnCreate = HRESULT(WINAPI*)(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT,
                                      const DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**, ID3D11Device**, D3D_FEATURE_LEVEL*,
                                      ID3D11DeviceContext**);
    const auto CreateFn = reinterpret_cast<FnCreate>(GetProcAddress(RealMod, "D3D11CreateDeviceAndSwapChain"));
    if (!CreateFn)
        return;

    HWND Dummy = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 16, 16, nullptr, nullptr, nullptr, nullptr);
    if (!Dummy)
        return;

    DXGI_SWAP_CHAIN_DESC Sd{};
    Sd.BufferCount = 1;
    Sd.BufferDesc.Width = 16;
    Sd.BufferDesc.Height = 16;
    Sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    Sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    Sd.OutputWindow = Dummy;
    Sd.SampleDesc.Count = 1;
    Sd.Windowed = TRUE;
    Sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    IDXGISwapChain* SC = nullptr;
    ID3D11Device* Dev = nullptr;
    ID3D11DeviceContext* Ctx = nullptr;
    if (SUCCEEDED(CreateFn(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &Sd, &SC, &Dev,
                           nullptr, &Ctx)) &&
        SC)
    {
        void** Vt = *reinterpret_cast<void***>(SC);
        VraiPresent = reinterpret_cast<FnPresent>(DetournerDXGI(reinterpret_cast<uintptr_t>(Vt[8]), &Vt[8],
                                                                reinterpret_cast<void*>(&HookedPresent)));
        VraiResizeBuffers = reinterpret_cast<FnResizeBuffers>(
            DetournerDXGI(reinterpret_cast<uintptr_t>(Vt[13]), &Vt[13], reinterpret_cast<void*>(&HookedResizeBuffers)));
        HookDX11Pose = (VraiPresent != nullptr && VraiResizeBuffers != nullptr);
        Noter("coop: DX11 overlay %s (Present=%p Resize=%p)\n", HookDX11Pose ? "hooked" : "prologue failed",
              reinterpret_cast<void*>(VraiPresent), reinterpret_cast<void*>(VraiResizeBuffers));
    }
    if (SC) SC->Release();
    if (Ctx) Ctx->Release();
    if (Dev) Dev->Release();
    DestroyWindow(Dummy);
}

bool GererMessageFenetre(HWND H, UINT Msg, WPARAM W, LPARAM L, LRESULT& OutRes)
{
    if (Msg == WM_KEYDOWN && (W == VK_F1 || W == VK_F2) && !((L >> 30) & 1) && VoteHudActive)
    {
        std::lock_guard<std::mutex> G(VerrouCmd);
        CmdEnAttente.Type = (W == VK_F1) ? TypeCmd::Vote1 : TypeCmd::Vote2;
        OutRes = 0;
        return true;
    }
    if (Msg == WM_KEYDOWN && (W == VK_INSERT || W == VK_F9) && !((L >> 30) & 1))
    {
        OverlayOuvert = !OverlayOuvert;
        if (!OverlayOuvert && ImGuiPrete)
        {
            std::lock_guard<std::recursive_mutex> G(VerrouImGui);
            ImGui::GetIO().ClearInputKeys();
            if (GetCapture() == H)
                ReleaseCapture();
        }
        OutRes = 0;
        return true;
    }
    if (Msg == WM_CAPTURECHANGED && ImGuiPrete)
    {
        std::lock_guard<std::recursive_mutex> G(VerrouImGui);
        ImGui_ImplWin32_WndProcHandler(H, Msg, W, L);
        return false;
    }
    if (!OverlayOuvert)
        return false;

    if (ImGuiPrete)
    {
        std::lock_guard<std::recursive_mutex> G(VerrouImGui);
        ImGui_ImplWin32_WndProcHandler(H, Msg, W, L);
    }
    if ((Msg >= WM_MOUSEFIRST && Msg <= WM_MOUSELAST) || (Msg >= WM_KEYFIRST && Msg <= WM_KEYLAST) || Msg == WM_INPUT)
    {
        OutRes = (Msg == WM_SETCURSOR) ? TRUE : 0;
        return true;
    }
    return false;
}

void TickJeu()
{
    if (!Journal)
        Journal = _wfsopen((DossierDll() + L"coop.log").c_str(), L"w", _SH_DENYWR);
    PoserFiltreFocus(Heure());
    if (FenetreCoop && !HookDX11Tente)
        InstallerHookDX11();

    if (OverlayOuvert)
        ClipCursor(nullptr);

    // En mode glisser-déposer sans coop.ini (jamais en mode test -coopinstance=), ouvrir le menu une fois sur l'écran titre
    if (!AutoOuvertFait && !Actif && !wcsstr(GetCommandLineW(), L"-coopinstance=") && ImGuiPrete &&
        NomDuMonde() == "XEntry_P")
    {
        AutoOuvertFait = true;
        OverlayOuvert = true;
    }

    // Execute pending UI command on game thread
    CmdUI Cmd;
    {
        std::lock_guard<std::mutex> G(VerrouCmd);
        Cmd = CmdEnAttente;
        CmdEnAttente.Type = TypeCmd::Aucune;
    }
    if (Cmd.Type == TypeCmd::Connecter)
    {
        if (!Cmd.Nom.empty())
            strncpy_s(MonNomJoueur, Cmd.Nom.c_str(), sizeof(MonNomJoueur) - 1);
        ReconfigurerReseau(Cmd.R, Cmd.Hote, Cmd.Port, Cmd.AmiId, Cmd.Sauver);
    }
    else if (Cmd.Type == TypeCmd::Deconnecter)
        ArreterReseau();
    else if (Cmd.Type == TypeCmd::Rejoindre)
        RejoindreParMenu = true;
    else if (Cmd.Type == TypeCmd::Unstick)
    {
        const uintptr_t PC = ControleurLocal();
        const uintptr_t Pion = PC ? LireObjet(PC, "Pawn") : 0;
        Histoire::UnstickCutscene(PC, Pion);
    }
    else if (Cmd.Type == TypeCmd::TogglePause)
    {
        InitialiserNomLocal();
        BasculerPausePartagee(!SharedPauseActif, MonNomJoueur, true);
    }
    else if (Cmd.Type == TypeCmd::ForcerBarriere)
        DemandeForcerBarriere = true;
    else if (Cmd.Type == TypeCmd::Vote1)
        DemandeVoteMoi = 1;
    else if (Cmd.Type == TypeCmd::Vote2)
        DemandeVoteMoi = 2;

    // Update UI snapshot & 3D nameplate projection coordinates for render thread
    static std::string CachedIp;
    static uint64_t CachedSteam = 0;
    static double DerniereDetect = -100.0;
    const double T = Heure();
    if (T - DerniereDetect >= 5.0)
    {
        DerniereDetect = T;
        if (CachedIp.empty())
            CachedIp = DetecterIpLocale();
        if (!CachedSteam)
            CachedSteam = LireSteamIdLocal();
    }

    auto VersMondeAbsolu = [](int32_t Sec, double Pos[3]) {
        if (const float* M = Sec ? MatriceSection(Sec) : nullptr)
        {
            double Tmp[3];
            ParSection(M, Pos, Tmp, true);
            memcpy(Pos, Tmp, sizeof(Tmp));
        }
    };

    bool CamOk = false, TagOk = false;
    double HeadW[3] = {}, CamW[3] = {};
    int CamR[3] = {};
    float CamF = 75.0f;
    const uintptr_t PC = ControleurLocal();
    const uintptr_t Pion = PC ? LireObjet(PC, "Pawn") : 0;
    const uintptr_t Cam = PC ? LireObjet(PC, "PlayerCamera") : 0;
    if (Cam && NomDuMonde() != "XEntry_P")
    {
        const uintptr_t PCache = Champ(Classe(Cam), "CameraCache");
        const uintptr_t StCache = PCache ? A<uintptr_t>(PCache + OfsInner) : 0;
        const uintptr_t BaseCache = PCache ? (Cam + A<int>(PCache + OfsOffset)) : 0;
        const uintptr_t PPov = StCache ? Champ(StCache, "POV") : 0;
        const uintptr_t StPov = PPov ? A<uintptr_t>(PPov + OfsInner) : 0;
        const uintptr_t BasePov = (PPov && BaseCache) ? (BaseCache + A<int>(PPov + OfsOffset)) : 0;
        const uintptr_t PLoc = StPov ? Champ(StPov, "Location") : 0;
        const uintptr_t PRot = StPov ? Champ(StPov, "Rotation") : 0;
        const uintptr_t PFov = StPov ? Champ(StPov, "FOV") : 0;
        if (PLoc && PRot && PFov)
        {
            const float* CL = reinterpret_cast<const float*>(BasePov + A<int>(PLoc + OfsOffset));
            const int32_t* CR = reinterpret_cast<const int32_t*>(BasePov + A<int>(PRot + OfsOffset));
            CamW[0] = CL[0];
            CamW[1] = CL[1];
            CamW[2] = CL[2];
            CamR[0] = CR[0];
            CamR[1] = CR[1];
            CamR[2] = CR[2];
            CamF = *reinterpret_cast<const float*>(BasePov + A<int>(PFov + OfsOffset));
            const uintptr_t DSecCam = Decalage(Cam, "XFloatingSectionIndex");
            const int32_t SecCam = DSecCam ? A<int32_t>(Cam + DSecCam)
                                           : (Pion && Decalage(Pion, "XFloatingSectionIndex")
                                                  ? A<int32_t>(Pion + Decalage(Pion, "XFloatingSectionIndex"))
                                                  : 0);
            VersMondeAbsolu(SecCam, CamW);
            CamOk = (CamF > 10.0f && CamF < 170.0f);
            if (CamOk && Actif && NombreRecus > 0 && (T - Apres.Heure < Silence) && PartenaireIci && Marionnette && !Cachee &&
                OfsLoc && OfsSection && ObjetToujoursLa(Marionnette))
            {
                const float* ML = reinterpret_cast<const float*>(Marionnette + OfsLoc);
                const float HeadOffset = (Apres.P.Etats & Accroupi) ? 142.0f : 202.0f;
                HeadW[0] = ML[0];
                HeadW[1] = ML[1];
                HeadW[2] = ML[2] + HeadOffset;
                VersMondeAbsolu(A<int32_t>(Marionnette + OfsSection), HeadW);
                TagOk = true;
            }
        }
    }

    std::vector<EnnemiHUD> EnnemisAbs;
    std::vector<DmgPopupHUD> DegatsAbs;
    if (CamOk && NomDuMonde() != "XEntry_P")
    {
        if (AfficherEnnemiHP && !EnnemisHUDCapture.empty())
        {
            EnnemisAbs.reserve(EnnemisHUDCapture.size());
            for (const auto& E : EnnemisHUDCapture)
            {
                double P[3] = {E.Pos[0], E.Pos[1], E.Pos[2]};
                VersMondeAbsolu(E.Section, P);
                EnnemiHUD Cpy = E;
                Cpy.Pos[0] = static_cast<float>(P[0]);
                Cpy.Pos[1] = static_cast<float>(P[1]);
                Cpy.Pos[2] = static_cast<float>(P[2]);
                EnnemisAbs.push_back(Cpy);
            }
        }
        if (AfficherDegatsFlottants && !DegatsHUDCapture.empty())
        {
            DegatsAbs.reserve(DegatsHUDCapture.size());
            for (const auto& D : DegatsHUDCapture)
            {
                if (T - D.SpawnTime > 0.85)
                    continue;
                double P[3] = {D.Pos[0], D.Pos[1], D.Pos[2]};
                VersMondeAbsolu(D.Section, P);
                DmgPopupHUD Cpy = D;
                Cpy.Pos[0] = static_cast<float>(P[0]);
                Cpy.Pos[1] = static_cast<float>(P[1]);
                Cpy.Pos[2] = static_cast<float>(P[2]);
                DegatsAbs.push_back(Cpy);
            }
        }
    }

    std::lock_guard<std::mutex> G(VerrouCmd);
    Snap.Actif = Actif;
    Snap.Connecte = Actif && NombreRecus > 0 && (T - Apres.Heure < Silence);
    Snap.PartenaireIci = PartenaireIci;
    Snap.MonRole = MonRole;
    Snap.Moi = Moi;
    Snap.Port = PortLocal;
    strncpy_s(Snap.AdresseHote, AdresseHote.c_str(), sizeof(Snap.AdresseHote) - 1);
    Snap.MonSteam = MonSteamID ? MonSteamID : CachedSteam;
    Snap.AmiSteam = Ami;
    strncpy_s(Snap.IpLocale, CachedIp.c_str(), sizeof(Snap.IpLocale) - 1);
    strncpy_s(Snap.Monde, NomDuMonde().c_str(), sizeof(Snap.Monde) - 1);
    strncpy_s(Snap.MonNom, MonNomJoueur, sizeof(Snap.MonNom) - 1);
    strncpy_s(Snap.NomPartenaire, NomPartenaire, sizeof(Snap.NomPartenaire) - 1);
    Snap.ViePartenaire = ViePartenaire;
    Snap.VieMaxPartenaire = VieMaxPartenaire;
    Snap.BouclierPartenaire = BouclierPartenaire;
    Snap.BouclierMaxPartenaire = BouclierMaxPartenaire;
    Snap.JoueurPartenaireMort = (Apres.P.Etats & JoueurMort) != 0;
    Snap.CamValide = CamOk;
    Snap.TagValide = TagOk;
    Snap.TempsMaintenant = T;
    if (CamOk)
    {
        memcpy(Snap.CamPos, CamW, sizeof(CamW));
        memcpy(Snap.CamRot, CamR, sizeof(CamR));
        Snap.CamFov = CamF;
    }
    if (TagOk)
        memcpy(Snap.HeadPos, HeadW, sizeof(HeadW));
    Snap.PausePartagee = SharedPauseActif;
    Snap.OnlineNoPause = OnlineNoPause;
    strncpy_s(Snap.PauserNom, PauserNom, sizeof(Snap.PauserNom) - 1);
    Snap.EnnemisHUD = std::move(EnnemisAbs);
    Snap.DegatsHUD = std::move(DegatsAbs);
    Snap.BarriereActive = BarriereHudActive;
    Snap.BarriereMoiPret = BarriereMoiPret;
    Snap.BarrierePartenairePret = BarrierePartenairePret;
    Snap.BarriereDistM = BarriereDistPartenaireM;
    strncpy_s(Snap.BarriereLabel, BarriereHudLabel, sizeof(Snap.BarriereLabel) - 1);
    if (BarriereHudActive)
    {
        double BP[3] = {BarriereHudPos[0], BarriereHudPos[1], BarriereHudPos[2] + 90.0};
        VersMondeAbsolu(BarriereHudSec, BP);
        memcpy(Snap.BarrierePosW, BP, sizeof(BP));
    }
    Snap.VoteActive = VoteHudActive;
    Snap.VoteMoi = VoteHudMoi;
    Snap.VotePartenaire = VoteHudPartenaire;
    Snap.VoteResteS = VoteHudResteS;
    strncpy_s(Snap.VotePrompt, VoteHudPrompt, sizeof(Snap.VotePrompt) - 1);
    strncpy_s(Snap.VoteOpt1, VoteHudOpt1, sizeof(Snap.VoteOpt1) - 1);
    strncpy_s(Snap.VoteOpt2, VoteHudOpt2, sizeof(Snap.VoteOpt2) - 1);
    Snap.StoryEpoch = StoryEpochHud;
    strncpy_s(Snap.HostSection, HostSectionHud, sizeof(Snap.HostSection) - 1);
    Snap.Envoyes = Envoyes;
    Snap.Recus = Recus;
    Snap.Rejetes = Rejetes;
    Snap.HistEnv = Histoire::CompteurEventsEnvoyes;
    Snap.HistApp = Histoire::CompteurEventsAppliques;
    Snap.HistEtat = Histoire::CompteurEtatsAppliques;
    Snap.LizIci = Histoire::ElizabethLocaleVue;
    Snap.LizHote = Histoire::ElizabethHoteVue;
    Snap.Collisions = CollisionsPartenaire;
    Snap.TirAllie = TirAllieActif;
    Snap.PauseFocus = PauseFocus;
    Snap.Triche = TricheToniques;
    Snap.SanteIndep = SanteIndependante;
    Snap.ModeCutscene = Histoire::ModeCutscene;
}
}  // namespace Overlay
