// Inclus de force (/FI) avant les sources de bi_sonde : chaque copie du jeu ouvre son propre tube.
//
// Avec -coopinstance=<X> sur la ligne de commande du jeu, le tube \\.\pipe\bi_sonde devient
// \\.\pipe\bi_sonde_<X> ; sans l'option, rien ne change. Les sources de bi_sonde ne sont pas modifiées.
#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <wchar.h>

namespace TubeParCopie
{
// nom de la copie lu sur la ligne de commande (lettres, chiffres, _ et -), vide sans -coopinstance=
inline const wchar_t* NomCopie()
{
    static wchar_t Nom[32] = {};
    static bool Lu = false;
    if (!Lu)
    {
        Lu = true;
        if (const wchar_t* P = wcsstr(GetCommandLineW(), L"-coopinstance="))
        {
            P += wcslen(L"-coopinstance=");
            int N = 0;
            while (N < 31 && (iswalnum(P[N]) || P[N] == L'_' || P[N] == L'-'))
            {
                Nom[N] = P[N];
                ++N;
            }
            Nom[N] = 0;
        }
    }
    return Nom;
}

inline HANDLE CreerTube(LPCWSTR Nom, DWORD Ouverture, DWORD Mode, DWORD MaxInstances, DWORD TailleSortie,
                        DWORD TailleEntree, DWORD Delai, LPSECURITY_ATTRIBUTES Securite)
{
#ifdef COOP_JOUEUR
    // version joueurs : pas de canal de commandes (il exécute tout ce qu'on lui envoie, sans mot de passe) ;
    // le serveur du tube de bi_sonde s'arrête proprement quand la création échoue
    (void)Nom, (void)Ouverture, (void)Mode, (void)MaxInstances, (void)TailleSortie, (void)TailleEntree, (void)Delai,
        (void)Securite;
    SetLastError(ERROR_ACCESS_DENIED);
    return INVALID_HANDLE_VALUE;
#endif
    wchar_t Propre[96];
    if (Nom && wcscmp(Nom, L"\\\\.\\pipe\\bi_sonde") == 0 && NomCopie()[0])
    {
        swprintf_s(Propre, L"%s_%s", Nom, NomCopie());
        Nom = Propre;
    }
    // Un seul processus par tube (2026-11-13). bi_sonde crée ses instances sans limite : deux jeux lancés dans la
    // même copie (un resté ouvert, vu les 11 et 12/11) servaient tous deux le même nom, et chaque connexion d'un essai
    // tombait sur l'un ou l'autre. Une adresse lue dans l'un était écrite dans l'autre : positions (flottants) écrites
    // au hasard dans sa mémoire, d'où, très probablement, les entrées de GObjects abîmées et les plantages du 11/11.
    // La première instance de ce processus est créée avec FILE_FLAG_FIRST_PIPE_INSTANCE : si un autre processus a déjà
    // le nom, on réessaie toutes les 0,5 s pendant 60 s (un jeu tué garde son tube le temps de finir : relancé juste
    // après, le nouveau était refusé pour de bon, essai_relance du 2026-11-13), puis la sonde de ce jeu-ci reste muette
    // (le serveur de bi_sonde s'arrête proprement). Appelé sur le fil du serveur de bi_sonde, pas sur celui du jeu.
    static int Premiere = -1;  // -1 : pas encore essayé ; 1 : ce processus a le nom ; 0 : un autre l'a
    if (Premiere == 0)
    {
        SetLastError(ERROR_ACCESS_DENIED);
        return INVALID_HANDLE_VALUE;
    }
    if (Premiere < 0)
    {
        for (int Essai = 0; Essai < 120; ++Essai)
        {
            const HANDLE H = ::CreateNamedPipeW(Nom, Ouverture | FILE_FLAG_FIRST_PIPE_INSTANCE, Mode, MaxInstances,
                                                TailleSortie, TailleEntree, Delai, Securite);
            if (H != INVALID_HANDLE_VALUE)
            {
                Premiere = 1;
                return H;
            }
            if (GetLastError() != ERROR_ACCESS_DENIED)
                return H;  // autre erreur : bi_sonde la note, comme avant
            Sleep(500);
        }
        Premiere = 0;
        SetLastError(ERROR_ACCESS_DENIED);
        return INVALID_HANDLE_VALUE;
    }
    return ::CreateNamedPipeW(Nom, Ouverture, Mode, MaxInstances, TailleSortie, TailleEntree, Delai, Securite);
}
}  // namespace TubeParCopie

#define CreateNamedPipeW TubeParCopie::CreerTube
