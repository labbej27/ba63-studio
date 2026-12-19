/*
 * ba63.c - Version console : messages défilants sur afficheur Wincor Nixdorf BA63.
 * Windows XP SP3 32 bits, sans rien à installer. Le moteur est dans moteur.c.
 */
#include "moteur.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static HANDLE g_termine;   /* signalé quand l'écran est effacé et le port fermé */

/* ======================================================================== */
/* Console : textes en UTF-8 dans le source, affichés correctement partout  */
/* ======================================================================== */

static void ecrire_console(DWORD sortie, const char *fmt, va_list ap)
{
    char utf8[2048], octets[4096];
    WCHAR large[2048];
    HANDLE h = GetStdHandle(sortie);
    DWORD mode, n;
    int nl;

    vsnprintf(utf8, sizeof utf8, fmt, ap);
    utf8[sizeof utf8 - 1] = 0;
    nl = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, large, 2048) - 1;
    if (nl <= 0) return;
    if (GetConsoleMode(h, &mode)) {
        WriteConsoleW(h, large, nl, &n, NULL);
    } else {                            /* sortie redirigée vers un fichier */
        int no = WideCharToMultiByte(CP_OEMCP, 0, large, nl, octets,
                                     sizeof octets, NULL, NULL);
        WriteFile(h, octets, no, &n, NULL);
    }
}

static void dire(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    ecrire_console(STD_OUTPUT_HANDLE, fmt, ap);
    va_end(ap);
}

static void erreur(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    ecrire_console(STD_ERROR_HANDLE, fmt, ap);
    va_end(ap);
}

static void sur_texte(int est_erreur, const char *utf8)
{
    if (est_erreur) erreur("%s", utf8); else dire("%s", utf8);
}

/* Argument de la ligne de commande (ANSI) -> UTF-8, pour les messages. */
static const char *ansi_utf8(const char *ansi)
{
    static char res[3 * MAX_PATH];
    WCHAR large[MAX_PATH];

    if (!MultiByteToWideChar(CP_ACP, 0, ansi, -1, large, MAX_PATH) ||
        !WideCharToMultiByte(CP_UTF8, 0, large, -1, res, sizeof res, NULL, NULL))
        return "(nom trop long)";
    return res;
}

/* Lancé par double-clic, la fenêtre se fermerait avant qu'on ait lu l'erreur. */
static void pause_si_double_clic(void)
{
    DWORD pids[2], mode, n;
    HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
    char c;

    if (GetConsoleProcessList(pids, 2) == 1 && GetConsoleMode(h, &mode)) {
        dire("\nAppuyez sur Entrée pour fermer.");
        ReadFile(h, &c, 1, &n, NULL);
    }
}

static BOOL WINAPI sur_arret(DWORD type)
{
    SetEvent(g_stop);
    /* Fermeture de la fenêtre ou de la session : Windows tue le programme dès
       le retour de cette fonction, on laisse donc le temps d'effacer l'écran. */
    if (type != CTRL_C_EVENT && type != CTRL_BREAK_EVENT)
        WaitForSingleObject(g_termine, 4000);
    return TRUE;
}

static void aide(void)
{
    dire("ba63 - messages défilants sur afficheur client Wincor Nixdorf BA63\n\n"
         "  ba63 [/port COM2] [/baud 9600] [/fichier messages.txt]\n"
         "  ba63 [/port COM2] [/baud 9600] /test | /clear | /ident\n\n"
         "  /port     port série (COM2 par défaut)\n"
         "  /baud     vitesse (9600 par défaut)\n"
         "  /fichier  fichier de messages (par défaut messages.txt, à côté de l'exe)\n"
         "  /test     affiche une mire et les caractères accentués\n"
         "  /clear    efface l'afficheur\n"
         "  /ident    demande son identification à l'afficheur\n\n"
         "Ctrl+C arrête la lecture et efface l'écran.\n");
}

static int action_lecture(const Liste *l)
{
    int i;

    for (i = 0; !arret_demande(); i = (i + 1) % l->nb)
        if (l->m[i].actif && !jouer(&l->m[i])) return SORTIE_PORT;
    dire("Arrêt demandé : écran effacé.\n");
    return ba63_effacer() ? SORTIE_OK : SORTIE_PORT;
}

/* Chemin d'un fichier placé à côté de l'exe. */
static void a_cote_de_l_exe(char *dst, const char *nom)
{
    char *barre;
    DWORD n = GetModuleFileNameA(NULL, dst, MAX_PATH);

    if (n >= MAX_PATH) n = 0;
    dst[n] = 0;
    barre = strrchr(dst, '\\');
    barre = barre ? barre + 1 : dst;
    snprintf(barre, MAX_PATH - (barre - dst), "%s", nom);
}

static int programme(int argc, char **argv)
{
    enum { LECTURE, TEST, CLEAR, IDENT } action = LECTURE;
    const char *port = "COM2", *fichier = NULL;
    char nom_port[32], chemin[MAX_PATH];
    WCHAR large[MAX_PATH];
    Liste liste;
    DWORD bauds = 9600;
    int i, nb = 0, res;

    ZeroMemory(&liste, sizeof liste);
    for (i = 1; i < argc; i++) {
        const char *o = argv[i] + 1;
        int valeur;

        if (argv[i][0] != '/' && argv[i][0] != '-') o = "";
        if (!_stricmp(o, "?") || !_stricmp(o, "aide")) { aide(); return SORTIE_OK; }

        valeur = !_stricmp(o, "port") || !_stricmp(o, "baud") || !_stricmp(o, "fichier");
        if (valeur && i + 1 == argc) {
            erreur("ERREUR : il manque une valeur après %s.\n", ansi_utf8(argv[i]));
            return SORTIE_USAGE;
        }
        if (!_stricmp(o, "port")) port = argv[++i];
        else if (!_stricmp(o, "fichier")) fichier = argv[++i];
        else if (!_stricmp(o, "baud")) {
            char *fin;
            bauds = strtoul(argv[++i], &fin, 10);
            if (*fin || argv[i][0] < '0' || argv[i][0] > '9' || bauds < 110 || bauds > 115200) {
                erreur("ERREUR : vitesse invalide : %s.\n", ansi_utf8(argv[i]));
                return SORTIE_USAGE;
            }
        }
        else if (!_stricmp(o, "test"))  action = TEST;
        else if (!_stricmp(o, "clear")) action = CLEAR;
        else if (!_stricmp(o, "ident")) action = IDENT;
        else {
            erreur("ERREUR : option inconnue : %s\n\n", ansi_utf8(argv[i]));
            aide();
            return SORTIE_USAGE;
        }
    }

    /* Accepte COM2, COM2: et \\.\COM2 */
    if (!strncmp(port, "\\\\.\\", 4)) port += 4;
    snprintf(nom_port, sizeof nom_port, "%s", port);
    nom_port[sizeof nom_port - 1] = 0;
    i = (int)strlen(nom_port);
    if (i && nom_port[i - 1] == ':') nom_port[i - 1] = 0;

    if (action == LECTURE) {
        if (!fichier) {
            a_cote_de_l_exe(chemin, "messages.txt");
            fichier = chemin;
        } else if (!strpbrk(fichier, "\\/:") &&
                   GetFileAttributesA(fichier) == INVALID_FILE_ATTRIBUTES) {
            a_cote_de_l_exe(chemin, fichier);   /* nom seul : essai à côté de l'exe */
            fichier = chemin;
        }
        if (!MultiByteToWideChar(CP_ACP, 0, fichier, -1, large, MAX_PATH)) large[0] = 0;
        if (!liste_charger(&liste, large)) return SORTIE_USAGE;
        for (i = 0; i < liste.nb; i++) nb += liste.m[i].actif;
        if (!nb) {
            erreur("ERREUR : aucun message utilisable dans\n  %s\n", ansi_utf8(fichier));
            return SORTIE_USAGE;
        }
    }

    MultiByteToWideChar(CP_ACP, 0, nom_port, -1, large, MAX_PATH);
    if (!port_ouvrir(large, bauds)) return SORTIE_PORT;

    switch (action) {
    case TEST:  res = action_test(); break;
    case IDENT: res = action_ident(); break;
    case CLEAR: res = ba63_effacer() ? SORTIE_OK : SORTIE_PORT; break;
    default:
        dire("%d message%s en boucle sur %s. Ctrl+C pour arrêter.\n", nb, nb > 1 ? "s" : "", ansi_utf8(nom_port));
        res = action_lecture(&liste);
    }
    liste_vider(&liste);
    return res;
}

int main(int argc, char **argv)
{
    int res;

    g_sur_texte = sur_texte;
    g_stop    = CreateEventA(NULL, TRUE, FALSE, NULL);
    g_termine = CreateEventA(NULL, TRUE, FALSE, NULL);
    SetConsoleCtrlHandler(NULL, FALSE);     /* Ctrl+C actif même si hérité ignoré */
    SetConsoleCtrlHandler(sur_arret, TRUE);

    res = programme(argc, argv);

    port_fermer();
    SetEvent(g_termine);
    if (res != SORTIE_OK && !arret_demande()) pause_si_double_clic();
    return res;
}
