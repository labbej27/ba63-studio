/*
 * moteur.c - Port série, protocole BA63, fichier de messages et effets.
 * Commun à la version fenêtrée (studio.c) et à la version console (ba63.c).
 *
 * Principe : composer() calcule l'image d'un message à l'instant t. La boucle de
 * lecture n'envoie que les lignes qui ont changé : pas de scintillement.
 */
#include "moteur.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ETENDU_MAX      (2 * TEXTE_MAX)  /* après remplacement de {HEURE}/{DATE} */
#define FICHIER_MAX     (1024 * 1024)
#define DELAI_IDENT_MS  5000             /* attente maximale de la réponse à ESC[0c */

HANDLE g_port = INVALID_HANDLE_VALUE;
HANDLE g_stop;
HANDLE g_relance;
int    g_apercu_seul;
void (*g_sur_texte)(int est_erreur, const char *utf8);
void (*g_sur_image)(char image[2][COLONNES + 1]);

/* ======================================================================== */
/* Textes pour l'utilisateur                                                */
/* ======================================================================== */

static void info(const char *fmt, ...)
{
    char t[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(t, sizeof t, fmt, ap);
    va_end(ap);
    t[sizeof t - 1] = 0;
    g_sur_texte(0, t);
}

static void erreur(const char *fmt, ...)
{
    char t[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(t, sizeof t, fmt, ap);
    va_end(ap);
    t[sizeof t - 1] = 0;
    g_sur_texte(1, t);
}

void en_utf8(char *dst, int taille, const WCHAR *src)
{
    if (!WideCharToMultiByte(CP_UTF8, 0, src, -1, dst, taille, NULL, NULL))
        lstrcpynA(dst, "(nom trop long)", taille);
}

/* Attend ms millisecondes. Renvoie 1 s'il faut s'arrêter. */
static int attendre(DWORD ms) { return WaitForSingleObject(g_stop, ms) == WAIT_OBJECT_0; }
int arret_demande(void) { return attendre(0); }

/* ======================================================================== */
/* Port série                                                               */
/* ======================================================================== */

int port_ouvrir(const WCHAR *nom, DWORD bauds)
{
    WCHAR chemin[64];
    char nom8[64];
    DCB dcb;
    COMMTIMEOUTS delais;

    /* \\.\COMn est la seule forme valable au-delà de COM9 */
    en_utf8(nom8, sizeof nom8, nom);
    lstrcpyW(chemin, L"\\\\.\\");
    lstrcpynW(chemin + 4, nom, 60);
    g_port = CreateFileW(chemin, GENERIC_READ | GENERIC_WRITE, 0, NULL,
                         OPEN_EXISTING, 0, NULL);
    if (g_port == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        erreur("ERREUR : impossible d'ouvrir le port %s.\n", nom8);
        if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND)
            erreur("Ce port n'existe pas sur cette machine. Vérifiez son numéro\n"
                   "dans le Gestionnaire de périphériques.\n");
        else if (e == ERROR_ACCESS_DENIED || e == ERROR_SHARING_VIOLATION)
            erreur("Le port est déjà utilisé par un autre programme (logiciel de caisse,\n"
                   "HyperTerminal, autre fenêtre ba63...). Fermez-le puis réessayez.\n");
        else
            erreur("Code d'erreur Windows : %lu.\n", e);
        return 0;
    }

    ZeroMemory(&dcb, sizeof dcb);
    dcb.DCBlength = sizeof dcb;
    if (!GetCommState(g_port, &dcb)) {
        erreur("ERREUR : %s n'est pas un port série (code %lu).\n",
               nom8, GetLastError());
        port_fermer();
        return 0;
    }
    dcb.BaudRate = bauds;
    dcb.ByteSize = 8;
    dcb.Parity   = ODDPARITY;
    dcb.fParity  = TRUE;
    dcb.StopBits = ONESTOPBIT;
    dcb.fBinary  = TRUE;
    /* Aucun contrôle de flux ; RTS et DTR restent actifs. */
    dcb.fOutxCtsFlow = dcb.fOutxDsrFlow = dcb.fDsrSensitivity = FALSE;
    dcb.fOutX = dcb.fInX = FALSE;
    dcb.fNull = dcb.fErrorChar = dcb.fAbortOnError = FALSE;
    dcb.fRtsControl = RTS_CONTROL_ENABLE;
    dcb.fDtrControl = DTR_CONTROL_ENABLE;
    if (!SetCommState(g_port, &dcb)) {
        erreur("ERREUR : réglages refusés par %s (%lu bauds, 8 bits, parité impaire,\n"
               "1 stop). Code d'erreur Windows : %lu.\n",
               nom8, bauds, GetLastError());
        port_fermer();
        return 0;
    }

    ZeroMemory(&delais, sizeof delais);
    delais.ReadIntervalTimeout        = 50;
    delais.ReadTotalTimeoutConstant   = 100;
    delais.WriteTotalTimeoutMultiplier = 10;    /* par octet : large même à 1200 bauds */
    delais.WriteTotalTimeoutConstant  = 2000;
    if (!SetCommTimeouts(g_port, &delais)) {
        erreur("ERREUR : réglage des délais refusé par %s (code %lu).\n",
               nom8, GetLastError());
        port_fermer();
        return 0;
    }
    return 1;
}

void port_fermer(void)
{
    if (g_port == INVALID_HANDLE_VALUE) return;
    FlushFileBuffers(g_port);           /* attend l'envoi des derniers octets */
    CloseHandle(g_port);
    g_port = INVALID_HANDLE_VALUE;
}

int port_envoyer(const void *donnees, DWORD taille)
{
    DWORD ecrits = 0;

    if (g_apercu_seul) return 1;

    if (WriteFile(g_port, donnees, taille, &ecrits, NULL) && ecrits == taille)
        return 1;
    erreur("ERREUR : l'envoi vers l'afficheur a échoué (%lu octets sur %lu).\n",
           ecrits, taille);
    return 0;
}

/* ======================================================================== */
/* Afficheur BA63                                                           */
/* ======================================================================== */

/* Contenu supposé de l'écran ; un premier octet à 0 veut dire « inconnu ». */
static char g_ecran[2][COLONNES + 1];

int ba63_effacer(void)
{
    char vide[2][COLONNES + 1];

    memset(vide, ' ', sizeof vide);
    vide[0][COLONNES] = vide[1][COLONNES] = 0;
    g_ecran[0][0] = g_ecran[1][0] = 0;
    if (g_sur_image) g_sur_image(vide);
    return port_envoyer("\x1b[2J\x1b[1;1H", 10);
}

/* Page de code CP850. Envoyée au début de chaque message : si l'afficheur a
   été débranché puis rebranché, il se rétablit tout seul. */
static int ba63_initialiser(void)
{
    g_ecran[0][0] = g_ecran[1][0] = 0;
    return port_envoyer("\x1bR\x31", 3);
}

/* Affiche deux lignes de 20 caractères exactement, déjà en CP850. */
static int ba63_afficher(char lignes[2][COLONNES + 1])
{
    char tampon[2 * (6 + COLONNES)];
    int i, n = 0;

    for (i = 0; i < 2; i++) {
        if (!memcmp(g_ecran[i], lignes[i], COLONNES)) continue;
        memcpy(tampon + n, i ? "\x1b[2;1H" : "\x1b[1;1H", 6);
        memcpy(tampon + n + 6, lignes[i], COLONNES);
        memcpy(g_ecran[i], lignes[i], COLONNES);
        n += 6 + COLONNES;
    }
    if (n && g_sur_image) g_sur_image(lignes);
    return n == 0 || port_envoyer(tampon, n);
}

/* ======================================================================== */
/* Texte : Unicode -> CP850                                                 */
/* ======================================================================== */

/* Caractères Unicode des octets 0x80 à 0xFF de la page de code 850. La table
   est intégrée pour ne pas dépendre des pages installées dans Windows. */
static const WCHAR CP850[128] = {
    0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7,
    0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
    0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9,
    0x00FF, 0x00D6, 0x00DC, 0x00F8, 0x00A3, 0x00D8, 0x00D7, 0x0192,
    0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA,
    0x00BF, 0x00AE, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
    0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x00C1, 0x00C2, 0x00C0,
    0x00A9, 0x2563, 0x2551, 0x2557, 0x255D, 0x00A2, 0x00A5, 0x2510,
    0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x00E3, 0x00C3,
    0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x00A4,
    0x00F0, 0x00D0, 0x00CA, 0x00CB, 0x00C8, 0x0131, 0x00CD, 0x00CE,
    0x00CF, 0x2518, 0x250C, 0x2588, 0x2584, 0x00A6, 0x00CC, 0x2580,
    0x00D3, 0x00DF, 0x00D4, 0x00D2, 0x00F5, 0x00D5, 0x00B5, 0x00FE,
    0x00DE, 0x00DA, 0x00DB, 0x00D9, 0x00FD, 0x00DD, 0x00AF, 0x00B4,
    0x00AD, 0x00B1, 0x2017, 0x00BE, 0x00B6, 0x00A7, 0x00F7, 0x00B8,
    0x00B0, 0x00A8, 0x00B7, 0x00B9, 0x00B3, 0x00B2, 0x25A0, 0x00A0
};

/* Convertit un caractère ; renvoie NULL s'il n'a pas d'équivalent. */
const char *vers_cp850(WCHAR c)
{
    static char un[2];
    int i;

    switch (c) {
    case 0x20AC: return "EUR";
    case 0x0153: return "oe";
    case 0x0152: return "OE";
    case 0x2026: return "...";
    case 0x0178: return "Y";
    case 0x2018: case 0x2019: return "'";
    case 0x201C: case 0x201D: return "\"";
    case 0x2010: case 0x2011: case 0x2013: case 0x2014: return "-";
    case 0x2022: return "*";
    case 0x00A0: case 0x202F: case 0x2009: case '\t': return " ";
    }
    un[0] = 0;
    if (c >= 0x20 && c < 0x7F) {
        un[0] = (char)c;
    } else {
        for (i = 0; i < 128; i++)
            if (CP850[i] == c) un[0] = (char)(0x80 + i);
    }
    return un[0] ? un : NULL;
}

/* Remplace {HEURE} et {DATE}. dst doit faire ETENDU_MAX + 1 octets.
   Renvoie la longueur obtenue. */
int etendre(char *dst, const char *src)
{
    SYSTEMTIME st;
    int n = 0;

    GetLocalTime(&st);
    while (*src && n < ETENDU_MAX - 10) {
        if (!_strnicmp(src, "{HEURE}", 7)) {
            n += sprintf(dst + n, "%02d:%02d:%02d", st.wHour, st.wMinute, st.wSecond);
            src += 7;
        } else if (!_strnicmp(src, "{DATE}", 6)) {
            n += sprintf(dst + n, "%02d/%02d/%04d", st.wDay, st.wMonth, st.wYear);
            src += 6;
        } else {
            dst[n++] = *src++;
        }
    }
    dst[n] = 0;
    return n;
}

/* Retire les espaces de fin, et ceux de début si debut vaut 1. */
static void rogner(char *s, int debut)
{
    int n = (int)strlen(s), d = 0;

    while (n && s[n - 1] == ' ') s[--n] = 0;
    if (debut) {
        while (s[d] == ' ') d++;
        memmove(s, s + d, n - d + 1);
    }
}

/* ======================================================================== */
/* Effets : noms et écriture dans le fichier                                */
/* ======================================================================== */

static const char *const NOMS_POSITIONS[3] = { "gauche", "centre", "droite" };
static const char *const NOMS_VITESSES[3]  = { "lente", "normale", "rapide" };

static const struct {
    const char *nom;
    Position    position;       /* position par défaut */
    DWORD       pas;            /* millisecondes entre deux images */
} ANIMS[NB_ANIMS] = {
    [FIXE]     = { "fixe",     GAUCHE, 100 },
    [CLIGNOTE] = { "clignote", CENTRE, 500 },
    [FLASH]    = { "flash",    CENTRE, 200 },
    [DEFILE]   = { "defile",   CENTRE, 180 },
    [REBOND]   = { "rebond",   CENTRE, 180 },
    [MACHINE]  = { "machine",  GAUCHE, 90  },
    [GLISSE]   = { "glisse",   CENTRE, 110 },
    [DECRYPTE] = { "decrypte", CENTRE, 120 },
    [PRIX]     = { "caisse",   DROITE, 500 },
};

/* Lit l'effet d'une ligne : des noms joints par +, ex. « droite+clignote ». */
static int lire_effet_ligne(char *s, Effet *e)
{
    int position = -1, i;
    char *mot;

    e->anim = FIXE;
    for (mot = strtok(s, "+"); mot; mot = strtok(NULL, "+")) {
        for (i = 0; i < 3 && strcmp(mot, NOMS_POSITIONS[i]); i++) ;
        if (i < 3) { position = i; continue; }
        for (i = 0; i < NB_ANIMS && strcmp(mot, ANIMS[i].nom); i++) ;
        if (i == NB_ANIMS) return 0;
        e->anim = (Anim)i;
    }
    e->position = position >= 0 ? (Position)position : ANIMS[e->anim].position;
    return 1;
}

/* « effet » pour les deux lignes, ou « effet1/effet2 ». */
static int lire_effets(char *s, Message *m)
{
    char *barre = strchr(s, '/'), copie[64], t[ETENDU_MAX + 1];
    int l0, l1;

    if (barre) {
        *barre = 0;
        return lire_effet_ligne(s, &m->effet[0]) && lire_effet_ligne(barre + 1, &m->effet[1]);
    }
    if (strlen(s) >= sizeof copie) return 0;
    strcpy(copie, s);
    if (!lire_effet_ligne(s, &m->effet[0]) || !lire_effet_ligne(copie, &m->effet[1])) return 0;
    if (m->effet[0].anim == PRIX) {             /* libellé en haut, prix en bas */
        m->effet[0].anim = FIXE;
        m->effet[0].position = GAUCHE;
    } else if (m->effet[0].anim == DEFILE) {
        /* « defile » seul : défilent les lignes de plus de 20 caractères ou, à
           défaut, la ligne 2 (la ligne 1 si la ligne 2 est vide). */
        int d0, d1;
        l0 = etendre(t, m->texte[0]);
        l1 = etendre(t, m->texte[1]);
        d0 = l0 > COLONNES;
        d1 = l1 > COLONNES;
        if (!d0 && !d1) { d1 = l1 > 0; d0 = !d1; }
        if (!d0) m->effet[0].anim = FIXE;
        if (!d1) m->effet[1].anim = FIXE;
    }
    return 1;
}

static void nommer_effet_ligne(char *dst, const Effet *e)
{
    if (e->anim == FIXE)
        strcpy(dst, e->position == GAUCHE ? "fixe" : NOMS_POSITIONS[e->position]);
    else if (e->position == ANIMS[e->anim].position || e->anim == DEFILE || e->anim == REBOND)
        strcpy(dst, ANIMS[e->anim].nom);
    else
        sprintf(dst, "%s+%s", NOMS_POSITIONS[e->position], ANIMS[e->anim].nom);
}

void nommer_effets(char *dst, const Message *m)
{
    char a[32], b[32];

    nommer_effet_ligne(a, &m->effet[0]);
    nommer_effet_ligne(b, &m->effet[1]);
    if (!strcmp(a, b) && m->effet[0].anim != DEFILE && m->effet[0].anim != PRIX)
        strcpy(dst, a);
    else if (!strcmp(a, "fixe") && !strcmp(b, "caisse"))
        strcpy(dst, b);
    else
        sprintf(dst, "%s/%s", a, b);
}

/* Le texte peut-il dépasser 20 caractères avec cet effet ? */
int effet_long(Anim a) { return a == DEFILE || a == REBOND; }

/* ======================================================================== */
/* Liste de messages                                                        */
/* ======================================================================== */

/* Recalcule le texte CP850 depuis la source. Renvoie PB_INCONNU | PB_TROP_LONG. */
int message_preparer(Message *m)
{
    char t[ETENDU_MAX + 1];
    int i, pb = 0;

    for (i = 0; i < 2; i++) {
        const WCHAR *p;
        int n = 0;
        for (p = m->source[i]; *p; p++) {
            const char *c = vers_cp850(*p);
            if (!c) { c = "?"; pb |= PB_INCONNU; }
            for (; *c; c++) {
                if (n < TEXTE_MAX) m->texte[i][n++] = *c;
                else pb |= PB_TROP_LONG;
            }
        }
        m->texte[i][n] = 0;
        /* À gauche, les espaces de début servent à la mise en page. */
        rogner(m->texte[i], m->effet[i].position != GAUCHE || effet_long(m->effet[i].anim));
        if (!effet_long(m->effet[i].anim) && etendre(t, m->texte[i]) > COLONNES)
            pb |= PB_TROP_LONG;
    }
    return pb;
}

int liste_inserer(Liste *l, int ou, const Message *m)
{
    if (l->nb == l->place) {
        Message *plus = realloc(l->m, (l->place + 64) * sizeof *plus);
        if (!plus) return 0;
        l->m = plus;
        l->place += 64;
    }
    memmove(l->m + ou + 1, l->m + ou, (l->nb - ou) * sizeof *l->m);
    l->m[ou] = *m;
    l->nb++;
    return 1;
}

/* Ajoute b à la fin de *a (textes alloués). */
static int coller(WCHAR **a, const WCHAR *b)
{
    int na = *a ? lstrlenW(*a) : 0;
    WCHAR *plus = realloc(*a, (na + lstrlenW(b) + 1) * sizeof *plus);

    if (!plus) return 0;
    lstrcpyW(plus + na, b);
    *a = plus;
    return 1;
}

/* Les commentaires placés avant le message supprimé passent au suivant. */
void liste_supprimer(Liste *l, int i)
{
    WCHAR *avant = l->m[i].avant, **suite;

    memmove(l->m + i, l->m + i + 1, (l->nb - i - 1) * sizeof *l->m);
    l->nb--;
    if (!avant) return;
    suite = i < l->nb ? &l->m[i].avant : &l->fin;
    if (*suite) { coller(&avant, *suite); free(*suite); }
    *suite = avant;
}

/* Échange deux messages ; les commentaires gardent leur place dans le fichier. */
void liste_echanger(Liste *l, int i, int j)
{
    Message t = l->m[i];
    WCHAR *ai = l->m[i].avant, *aj = l->m[j].avant;

    l->m[i] = l->m[j];
    l->m[j] = t;
    l->m[i].avant = ai;
    l->m[j].avant = aj;
}

void liste_vider(Liste *l)
{
    int i;

    for (i = 0; i < l->nb; i++) free(l->m[i].avant);
    free(l->m);
    free(l->fin);
    ZeroMemory(l, sizeof *l);
}

/* ======================================================================== */
/* Lecture et écriture du fichier                                           */
/* ======================================================================== */

/* Vrai si les n octets forment de l'UTF-8 valide. Contrôle fait ici plutôt que
   par MB_ERR_INVALID_CHARS, dont la rigueur varie selon la version de Windows. */
static int utf8_valide(const unsigned char *o, DWORD n)
{
    DWORD i = 0;

    while (i < n) {
        DWORD c = o[i++], mini;
        int suite;

        if (c < 0x80) continue;
        if      (c >= 0xC2 && c <= 0xDF) { suite = 1; c &= 0x1F; mini = 0x80; }
        else if (c >= 0xE0 && c <= 0xEF) { suite = 2; c &= 0x0F; mini = 0x800; }
        else if (c >= 0xF0 && c <= 0xF4) { suite = 3; c &= 0x07; mini = 0x10000; }
        else return 0;
        for (; suite; suite--) {
            if (i == n || (o[i] & 0xC0) != 0x80) return 0;
            c = (c << 6) | (o[i++] & 0x3F);
        }
        if (c < mini || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF)) return 0;
    }
    return 1;
}

/* Lit le fichier et le convertit en Unicode. Renvoie NULL en cas d'erreur. */
static WCHAR *lire_fichier(const WCHAR *chemin)
{
    HANDLE h;
    char nom8[3 * MAX_PATH];
    DWORD taille, lus = 0, i;
    unsigned char *brut;
    WCHAR *large = NULL, *res;
    int n = 0, decalage = 0;

    h = CreateFileW(chemin, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                    OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        en_utf8(nom8, sizeof nom8, chemin);
        erreur("ERREUR : impossible d'ouvrir le fichier de messages :\n  %s\n", nom8);
        return NULL;
    }
    taille = GetFileSize(h, NULL);
    if (taille > FICHIER_MAX) {
        erreur("ERREUR : fichier de messages illisible ou trop gros (1 Mo maximum).\n");
        CloseHandle(h);
        return NULL;
    }
    brut = malloc(taille + 1);
    if (!brut || !ReadFile(h, brut, taille, &lus, NULL) || lus != taille) {
        erreur("ERREUR : lecture du fichier de messages impossible.\n");
        CloseHandle(h);
        free(brut);
        return NULL;
    }
    CloseHandle(h);

    large = calloc(taille + 1, sizeof *large);
    if (!large) { free(brut); return NULL; }

    if (taille >= 2 && brut[0] == 0xFF && brut[1] == 0xFE) {
        /* « Unicode » du Bloc-notes : UTF-16 petit-boutiste */
        n = (taille - 2) / 2;
        memcpy(large, brut + 2, n * 2);
    } else {
        if (taille >= 3 && !memcmp(brut, "\xEF\xBB\xBF", 3)) decalage = 3;
        /* UTF-8 si le contenu est valide de bout en bout, sinon ANSI (1252) */
        if ((int)taille > decalage)
            n = MultiByteToWideChar(utf8_valide(brut + decalage, taille - decalage)
                                        ? CP_UTF8 : 1252,
                                    0, (char *)brut + decalage, taille - decalage,
                                    large, taille);
    }
    free(brut);
    for (i = 0; i < (DWORD)n; i++) if (!large[i]) large[i] = ' ';

    /* Accents décomposés (e + accent séparé, fréquent sur Mac) -> é */
    res = calloc(n + 1, sizeof *res);
    if (res && n && !FoldStringW(MAP_PRECOMPOSED, large, n, res, n))
        memcpy(res, large, n * sizeof *res);
    free(large);
    return res;
}

/* "2", "2.5" ou "2,5" -> millisecondes. Renvoie 0 si invalide. */
DWORD lire_duree(const char *s)
{
    DWORD entier = 0, frac = 0, poids = 100;
    int chiffres = 0;

    for (; *s >= '0' && *s <= '9'; s++, chiffres++) {
        entier = entier * 10 + (*s - '0');
        if (entier > 86400) return 0;
    }
    if (*s == '.' || *s == ',')
        for (s++; *s >= '0' && *s <= '9'; s++, chiffres++) {
            frac += (*s - '0') * poids;
            poids /= 10;
        }
    return (*s || !chiffres) ? 0 : entier * 1000 + frac;
}

/* Champ technique (effet, durée, vitesse) : minuscules, sans espaces ni accents. */
static void normaliser(char *dst, int taille, const WCHAR *src)
{
    int n = 0;

    for (; *src && n < taille - 1; src++) {
        WCHAR c = *src;
        if (c == ' ' || c == '\t' || c == 0xA0) continue;
        if (c == 0xE9 || c == 0xC9) c = 'e';
        if (c >= 'A' && c <= 'Z') c += 32;
        dst[n++] = c < 0x7F ? (char)c : '?';
    }
    dst[n] = 0;
}

/* Analyse ligne1|ligne2|effet|durée|vitesse. Renvoie 1 si m est rempli. */
static int analyser_ligne(const WCHAR *p, int numero, Message *m)
{
    WCHAR champ[5][TEXTE_MAX + 1];
    char mot[5][64];
    int c = 0, n = 0, i, pb, coupe = 0;

    ZeroMemory(champ, sizeof champ);
    for (; *p; p++) {
        if (*p == '|') {
            if (++c == 5) {
                erreur("Ligne %d ignorée : trop de champs (5 maximum, \\| pour une barre).\n",
                       numero);
                return 0;
            }
            n = 0;
            continue;
        }
        if (*p == '\\' && (p[1] == '|' || p[1] == '#' || p[1] == '\\')) p++;
        if (n < TEXTE_MAX) champ[c][n++] = *p;
        else coupe = 1;
    }
    for (i = 2; i < 5; i++) normaliser(mot[i], sizeof mot[i], champ[i]);

    lstrcpyW(m->source[0], champ[0]);
    lstrcpyW(m->source[1], champ[1]);
    message_preparer(m);                        /* lire_effets a besoin des longueurs */
    if (!lire_effets(mot[2], m)) {
        erreur("Ligne %d ignorée : effet inconnu. Effets possibles : fixe, gauche, centre,\n"
               "droite, clignote, flash, defile, rebond, machine, glisse, decrypte, caisse.\n",
               numero);
        return 0;
    }
    m->duree = DUREE_DEFAUT_MS;
    if (mot[3][0] && !(m->duree = lire_duree(mot[3]))) {
        erreur("Ligne %d ignorée : durée invalide (en secondes, 86400 maximum).\n", numero);
        return 0;
    }
    m->vitesse = NORMALE;
    if (mot[4][0]) {
        for (i = 0; i < 3 && strcmp(mot[4], NOMS_VITESSES[i]); i++) ;
        if (i == 3) {
            erreur("Ligne %d ignorée : vitesse inconnue (lente, normale ou rapide).\n", numero);
            return 0;
        }
        m->vitesse = (Vitesse)i;
    }

    pb = message_preparer(m);
    if (pb & PB_INCONNU)
        erreur("Ligne %d : caractère absent de la page CP850, remplacé par « ? ».\n", numero);
    if (coupe || (pb & PB_TROP_LONG))
        erreur("Ligne %d : texte trop long, il sera coupé (%d caractères maximum,\n"
               "%d avec defile ou rebond).\n", numero, COLONNES, TEXTE_MAX);
    return 1;
}

/* Charge le fichier dans l (vidée avant). Renvoie 0 si le fichier est illisible.
   Commentaires et lignes invalides sont gardés pour la réécriture. */
int liste_charger(Liste *l, const WCHAR *chemin)
{
    WCHAR *texte = lire_fichier(chemin), *p, *fin, *avant = NULL;
    int numero = 0, encore = 1, ok = 1;

    if (!texte) return 0;
    liste_vider(l);
    for (p = texte; encore && ok; p = fin + 1) {
        Message m;
        const WCHAR *q;
        int garde = 0;

        for (fin = p; *fin && *fin != '\n'; fin++) ;
        encore = *fin != 0;
        *fin = 0;
        if (fin > p && fin[-1] == '\r') fin[-1] = 0;
        numero++;
        ZeroMemory(&m, sizeof m);
        for (q = p; *q == ' ' || *q == '\t'; q++) ;
        if (!wcsncmp(q, L"#off|", 5)) {         /* message désactivé */
            garde = analyser_ligne(q + 5, numero, &m);
        } else if (*q && *q != '#') {
            m.actif = 1;
            garde = analyser_ligne(p, numero, &m);
        }
        if (garde) {
            m.avant = avant;
            ok = liste_inserer(l, l->nb, &m);
            if (ok) avant = NULL;
        } else if (*q || encore) {
            ok = coller(&avant, p) && coller(&avant, L"\r\n");
        }
    }
    l->fin = avant;
    free(texte);
    if (!ok) {
        erreur("ERREUR : mémoire insuffisante.\n");
        liste_vider(l);
    }
    return ok;
}

/* Écrit du texte Unicode en UTF-8. */
static int ecrire(HANDLE h, const WCHAR *t)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, t, -1, NULL, 0, NULL, NULL), ok;
    char *o = malloc(n + 1);
    DWORD ecrits;

    if (!o) return 0;
    WideCharToMultiByte(CP_UTF8, 0, t, -1, o, n, NULL, NULL);
    ok = n < 2 || (WriteFile(h, o, n - 1, &ecrits, NULL) && ecrits == (DWORD)n - 1);
    free(o);
    return ok;
}

/* Protège les caractères spéciaux d'un champ. Renvoie la fin du texte écrit. */
static WCHAR *proteger(WCHAR *d, const WCHAR *s, int debut_de_ligne)
{
    const WCHAR *q = s;

    while (*q == ' ' || *q == '\t') q++;
    for (; *s; s++) {
        if (*s == '|' || *s == '\\' || (*s == '#' && s == q && debut_de_ligne)) *d++ = '\\';
        *d++ = *s;
    }
    return d;
}

/* Enregistre en UTF-8, d'abord dans un fichier temporaire : une coupure de
   courant pendant l'écriture ne fait pas perdre l'ancien fichier. */
int liste_enregistrer(const Liste *l, const WCHAR *chemin)
{
    WCHAR tmp[MAX_PATH + 8], ligne[4 * TEXTE_MAX + 160], *d;
    char effets[80], reste[128];
    HANDLE h;
    int i, j, ok;

    if (lstrlenW(chemin) >= MAX_PATH) return 0;
    lstrcpyW(tmp, chemin);
    lstrcatW(tmp, L".tmp");
    h = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok = h != INVALID_HANDLE_VALUE;
    if (ok) {
        ok = ecrire(h, L"\xFEFF");
        for (i = 0; i < l->nb && ok; i++) {
            const Message *m = &l->m[i];
            if (m->avant) ok = ecrire(h, m->avant);
            d = ligne;
            if (!m->actif) { lstrcpyW(d, L"#off|"); d += 5; }
            d = proteger(d, m->source[0], m->actif);
            *d++ = '|';
            d = proteger(d, m->source[1], 0);
            nommer_effets(effets, m);
            sprintf(reste, "|%s|%lu", effets, m->duree / 1000);
            if (m->duree % 1000) {
                sprintf(reste + strlen(reste), ".%03lu", m->duree % 1000);
                while (reste[strlen(reste) - 1] == '0') reste[strlen(reste) - 1] = 0;
            }
            if (m->vitesse != NORMALE)
                sprintf(reste + strlen(reste), "|%s", NOMS_VITESSES[m->vitesse]);
            for (j = 0; reste[j]; j++) *d++ = reste[j];
            lstrcpyW(d, L"\r\n");
            ok = ok && ecrire(h, ligne);
        }
        if (ok && l->fin) ok = ecrire(h, l->fin);
        ok = ok && FlushFileBuffers(h);
        CloseHandle(h);
        ok = ok && MoveFileExW(tmp, chemin, MOVEFILE_REPLACE_EXISTING);
        if (!ok) DeleteFileW(tmp);
    }
    if (!ok)
        erreur("ERREUR : enregistrement impossible. Le dossier est peut-être protégé en\n"
               "écriture, ou le disque plein.\n");
    return ok;
}

/* ======================================================================== */
/* Calcul des images                                                        */
/* ======================================================================== */

/* Copie txt dans une ligne vide de 20 caractères, à partir de la colonne col
   (base 0, négative si le début du texte est sorti à gauche). */
static void placer(char *ligne, const char *txt, int len, int col)
{
    int i;

    memset(ligne, ' ', COLONNES);
    ligne[COLONNES] = 0;
    for (i = 0; i < len; i++)
        if (col + i >= 0 && col + i < COLONNES) ligne[col + i] = txt[i];
}

/* Durée d'une étape de l'animation de la ligne i, selon la vitesse choisie. */
static DWORD pas_ligne(const Message *m, int i)
{
    DWORD pas = ANIMS[m->effet[i].anim].pas;

    if (m->effet[i].anim == FIXE || m->effet[i].anim == PRIX) return pas;
    return m->vitesse == LENTE ? pas * 3 / 2 : m->vitesse == RAPIDE ? pas * 5 / 9 : pas;
}

/* Longueurs affichables, et nombre de frappes avant que la ligne 2 commence :
   deux lignes « machine à écrire » sont tapées l'une après l'autre. */
static int mesurer(const Message *m, char txt[2][ETENDU_MAX + 1], int len[2])
{
    int i;

    for (i = 0; i < 2; i++) {
        len[i] = etendre(txt[i], m->texte[i]);
        if (!effet_long(m->effet[i].anim) && len[i] > COLONNES) len[i] = COLONNES;
    }
    return m->effet[0].anim == MACHINE && m->effet[1].anim == MACHINE ? len[0] : 0;
}

/* Calcule l'image du message m, t millisecondes après son début. */
void composer(const Message *m, DWORD t, char image[2][COLONNES + 1])
{
    char txt[2][ETENDU_MAX + 1];
    int len[2], i, j, attente = mesurer(m, txt, len);

    for (i = 0; i < 2; i++) {
        int k = (int)(t / pas_ligne(m, i)), n = len[i], col, ecart;
        Position p = m->effet[i].position;

        col = p == GAUCHE ? 0 : p == DROITE ? COLONNES - n : (COLONNES - n) / 2;
        switch (m->effet[i].anim) {
        case CLIGNOTE:
        case FLASH:
            placer(image[i], txt[i], k % 2 ? 0 : n, col);
            break;
        case DEFILE:
            placer(image[i], txt[i], n, COLONNES - 1 - k % (n + COLONNES));
            break;
        case REBOND:                    /* texte court : va d'un bord à l'autre ;
                                           texte long : montre le début puis la fin */
            ecart = n > COLONNES ? n - COLONNES : COLONNES - n;
            j = ecart ? k % (2 * ecart) : 0;
            if (j > ecart) j = 2 * ecart - j;
            placer(image[i], txt[i], n, n > COLONNES ? -j : j);
            break;
        case MACHINE:
            if (i) k -= attente;
            placer(image[i], txt[i], k < 0 ? 0 : k < n ? k : n, col);
            if (k >= 0 && k < n) image[i][col + k] = '_';       /* curseur */
            break;
        case GLISSE:
            placer(image[i], txt[i], n, COLONNES - 1 - k > col ? COLONNES - 1 - k : col);
            break;
        case DECRYPTE:                  /* les lettres se fixent de gauche à droite */
            placer(image[i], txt[i], n, col);
            for (j = 0; j < n; j++)
                if (k < 4 + j && txt[i][j] != ' ')
                    image[i][col + j] = (char)(33 + (unsigned)(j * 7919 + k * 4729 + i * 31) % 58);
            break;
        case PRIX:
            placer(image[i], txt[i], k ? n : 0, col);
            break;
        default:
            placer(image[i], txt[i], n, col);
        }
    }
}

/* Durée réelle : chaque animation va au bout, et le défilement fait un nombre
   entier de passages. */
DWORD duree_totale(const Message *m)
{
    char txt[2][ETENDU_MAX + 1];
    int len[2], i, attente = mesurer(m, txt, len);
    DWORD mini = 0, cycle = 0, n;

    for (i = 0; i < 2; i++) {
        DWORD pas = pas_ligne(m, i), d = 0;
        int l = len[i], col;
        Position p = m->effet[i].position;

        col = p == GAUCHE ? 0 : p == DROITE ? COLONNES - l : (COLONNES - l) / 2;
        switch (m->effet[i].anim) {
        case MACHINE:  d = pas * (l + (i ? attente : 0)) + 1000; break;
        case GLISSE:   d = pas * (COLONNES - col) + 1000; break;
        case DECRYPTE: d = pas * (4 + l) + 1000; break;
        case PRIX:     d = pas * 2; break;
        case REBOND:   d = pas * ((l > COLONNES ? l - COLONNES : COLONNES - l) + 1); break;
        case DEFILE:
            d = pas * (l + COLONNES);
            if (d > cycle) cycle = d;
            break;
        default: break;
        }
        if (d > mini) mini = d;
    }
    if (!cycle) return m->duree > mini ? m->duree : mini;
    n = m->duree / cycle;
    if (n * cycle < mini) n = (mini + cycle - 1) / cycle;
    return n * cycle;
}

/* Délai avant la prochaine image différente (l'heure est revue à chaque 1/10 s). */
static DWORD prochaine_image(const Message *m, DWORD t)
{
    DWORD mieux = 100 - t % 100;
    int i;

    for (i = 0; i < 2; i++) {
        DWORD pas = pas_ligne(m, i), d = pas - t % pas;
        if (d < mieux) mieux = d;
    }
    return mieux;
}

/* Joue un message. Renvoie 0 si le port ne répond plus. */
int jouer(const Message *m)
{
    char image[2][COLONNES + 1];
    DWORD debut, t, total = duree_totale(m);
    HANDLE h[2];

    h[0] = g_stop;
    h[1] = g_relance;
    if (!ba63_initialiser()) return 0;
    debut = GetTickCount();
    while ((t = GetTickCount() - debut) < total) {
        DWORD reste = total - t, suivant = prochaine_image(m, t);
        composer(m, t, image);
        if (!ba63_afficher(image)) return 0;
        if (WaitForMultipleObjects(g_relance ? 2 : 1, h, FALSE,
                                   suivant < reste ? suivant : reste) != WAIT_TIMEOUT) break;
    }
    return 1;
}

/* ======================================================================== */
/* Test et identification                                                   */
/* ======================================================================== */

int action_test(void)
{
    static const struct { const char *quoi, *l1, *l2; } MIRES[] = {
        { "les 2 lignes de 20 caractères, complètes",
          "12345678901234567890", "ABCDEFGHIJKLMNOPQRST" },
        { "tous les points allumés",
          "████████████████████", "████████████████████" },
        { "minuscules accentuées : é è ê ë à â ä ç ù û / ü î ï ô ö ÿ ñ á í ó",
          "é è ê ë à â ä ç ù û", "ü î ï ô ö ÿ ñ á í ó" },
        { "majuscules et symboles : É È Ê À Â Ç Ù Î Ô Ü / « 12,50 F » n° ½ ± £",
          "É È Ê À Â Ç Ù Î Ô Ü", "« 12,50 F » n° ½ ± £" },
    };
    const int nb = sizeof MIRES / sizeof MIRES[0];
    int i, j;

    if (!ba63_initialiser() || !ba63_effacer()) return SORTIE_PORT;
    for (i = 0; i < nb; i++) {
        char image[2][COLONNES + 1];
        info("%d/%d  %s\n", i + 1, nb + 1, MIRES[i].quoi);
        for (j = 0; j < 2; j++) {
            WCHAR large[COLONNES + 1];
            char cp[COLONNES + 1];
            int k, n = MultiByteToWideChar(CP_UTF8, 0, j ? MIRES[i].l2 : MIRES[i].l1,
                                           -1, large, COLONNES + 1) - 1;
            for (k = 0; k < n; k++) {
                const char *c = vers_cp850(large[k]);
                cp[k] = c ? *c : '?';
            }
            placer(image[j], cp, n, 0);
        }
        if (!ba63_afficher(image)) return SORTIE_PORT;
        if (attendre(5000)) break;
    }
    if (!arret_demande()) {
        info("%d/%d  retour à la ligne : 25 lettres (A à Y) envoyées d'un trait.\n"
             "     U V W X Y au début de la ligne 2 = retour automatique ;\n"
             "     sinon l'afficheur reste bloqué en colonne 20.\n", nb + 1, nb + 1);
        if (!ba63_effacer() || !port_envoyer("ABCDEFGHIJKLMNOPQRSTUVWXY", 25))
            return SORTIE_PORT;
        attendre(6000);
    }
    info("Fin du test.\n");
    return ba63_effacer() ? SORTIE_OK : SORTIE_PORT;
}

int action_ident(void)
{
    char rep[64];
    DWORD debut, lus;
    int n = 0, i;

    PurgeComm(g_port, PURGE_RXCLEAR);
    if (!port_envoyer("\x1b[0c", 4)) return SORTIE_PORT;
    info("Demande d'identification envoyée, attente de la réponse (%d s maximum)...\n",
         DELAI_IDENT_MS / 1000);

    debut = GetTickCount();
    while (GetTickCount() - debut < DELAI_IDENT_MS && n < (int)sizeof rep
           && !arret_demande()) {
        if (!ReadFile(g_port, rep + n, 1, &lus, NULL)) {
            erreur("ERREUR : lecture du port impossible (code %lu).\n", GetLastError());
            return SORTIE_PORT;
        }
        if (lus && rep[n++] == 'c') break;      /* « c » termine la réponse */
    }
    if (!n) {
        erreur("Aucune réponse. Vérifiez le fil de retour (DIN6 5 -> DB9 2).\n"
               "L'affichage peut fonctionner même sans ce fil.\n");
        return SORTIE_MUET;
    }
    info("Réponse : ");
    for (i = 0; i < n; i++) {
        unsigned char o = rep[i];
        if (o == 0x1B) info("ESC");
        else if (o >= 0x20 && o < 0x7F) info("%c", o);
        else info("<%02X>", o);
    }
    info("\n");
    if (rep[n - 1] != 'c') {
        erreur("Réponse incomplète : vérifiez la vitesse et la parité.\n");
        return SORTIE_MUET;
    }
    return SORTIE_OK;
}
