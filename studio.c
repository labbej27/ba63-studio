/*
 * studio.c - BA63 Studio : éditeur et lecteur de messages pour l'afficheur
 * client Wincor Nixdorf BA63. Windows XP SP3 32 bits, rien à installer.
 *
 * Deux fils d'exécution :
 *  - le principal gère la fenêtre, et lui seul modifie la liste ;
 *  - le « lecteur » ouvre le port et joue les messages. Il copie chaque message
 *    sous verrou avant de le jouer : on peut donc modifier pendant la lecture.
 * Le lecteur ne parle à la fenêtre que par PostMessage, jamais bloquant.
 */
#include "moteur.h"
#include "studio.h"
#include "police.h"
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TITRE       L"BA63 Studio"
#define CLASSE      L"BA63Studio"
#define CLE_RUN     L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define SANS_PORT   L"Aucun (aperçu seul)"

enum { WM_TEXTE = WM_APP + 1,   /* wParam : erreur ?, lParam : WCHAR* à libérer  */
       WM_JOUE,                 /* wParam : indice du message en cours           */
       WM_FIN,                  /* wParam : numéro de série du lecteur           */
       WM_PLATEAU,              /* icône près de l'horloge                       */
       WM_MONTRER };            /* une seconde instance a été lancée             */

typedef enum { BOUCLE, SEUL, TEST, EFFACER, IDENT } Action;

static HINSTANCE g_inst;
static HWND  g_fen, g_lv;
static DWORD g_fil_fenetre;
static UINT  g_barre_creee;             /* message « TaskbarCreated » */

static CRITICAL_SECTION g_verrou;       /* protège g_liste, g_sel et g_image */
static Liste g_liste;
static int   g_sel = -1;
static char  g_image[2][COLONNES + 1];

static WCHAR g_dossier[MAX_PATH];       /* dossier de l'exe, avec \ final */
static WCHAR g_fichier[MAX_PATH], g_ini[MAX_PATH + 16];
static int   g_modifie;
static int   g_maj;                     /* > 0 : commandes remplies par le programme */
static int   g_focus_ligne;             /* dernière zone de texte utilisée */

static HANDLE g_lecteur;
static Action g_action;
static WPARAM g_serie;
static WCHAR  g_port_nom[32];
static DWORD  g_port_bauds;
static int    g_joue = -1;
static int    g_dans_plateau;

static DWORD  g_debut_apercu;
static WCHAR  g_journal[4096];          /* textes à montrer en fin d'action */
static int    g_journal_erreur;

/* ======================================================================== */
/* Petits outils                                                            */
/* ======================================================================== */

static HWND ctl(int id) { return GetDlgItem(g_fen, id); }

static void etat(const WCHAR *t) { SetWindowTextW(ctl(IDC_ETAT), t); }

static void marquer_modifie(int oui)
{
    WCHAR t[MAX_PATH + 64];
    const WCHAR *nom = wcsrchr(g_fichier, '\\');

    g_modifie = oui;
    wsprintfW(t, L"%s%s - %s", oui ? L"* " : L"", nom ? nom + 1 : g_fichier, TITRE);
    SetWindowTextW(g_fen, t);
}

static void journal_ajouter(int est_erreur, const WCHAR *t)
{
    int n = lstrlenW(g_journal);

    lstrcpynW(g_journal + n, t, 4096 - n);
    if (est_erreur) g_journal_erreur = 1;
}

/* Montre le journal s'il contient une erreur, ou toujours si forcer vaut 1. */
static void journal_montrer(int forcer)
{
    static WCHAR t[4096];
    int erreur = g_journal_erreur;

    lstrcpyW(t, g_journal);
    g_journal[0] = 0;
    g_journal_erreur = 0;
    if (t[0] && (erreur || forcer))
        MessageBoxW(g_fen, t, TITRE, MB_OK | (erreur ? MB_ICONWARNING : MB_ICONINFORMATION));
}

/* Textes du moteur, venant de l'un ou l'autre fil. */
static void sur_texte(int est_erreur, const char *utf8)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, NULL, 0);
    WCHAR *t = malloc(n * sizeof *t);

    if (!t) return;
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, t, n);
    if (GetCurrentThreadId() == g_fil_fenetre) {
        journal_ajouter(est_erreur, t);
        free(t);
    } else if (!PostMessageW(g_fen, WM_TEXTE, est_erreur, (LPARAM)t)) {
        free(t);
    }
}

static void sur_image(char image[2][COLONNES + 1])
{
    EnterCriticalSection(&g_verrou);
    memcpy(g_image, image, sizeof g_image);
    LeaveCriticalSection(&g_verrou);
}

/* ======================================================================== */
/* Lecteur                                                                  */
/* ======================================================================== */

static DWORD WINAPI lecteur(void *arg)
{
    WPARAM serie = (WPARAM)arg;
    int ok = g_apercu_seul || port_ouvrir(g_port_nom, g_port_bauds), suivant = 0;

    if (ok) switch (g_action) {
    case TEST:    action_test(); break;
    case IDENT:   action_ident(); break;
    case EFFACER: ba63_effacer(); break;
    default:
        while (ok && !arret_demande()) {
            Message m;
            int i, choisi = -1;

            EnterCriticalSection(&g_verrou);
            if (g_action == SEUL) {
                if (g_sel >= 0) choisi = g_sel;
            } else {
                for (i = 0; i < g_liste.nb && choisi < 0; i++) {
                    int j = (suivant + i) % g_liste.nb;
                    if (g_liste.m[j].actif) choisi = j;
                }
            }
            if (choisi >= 0) m = g_liste.m[choisi];
            LeaveCriticalSection(&g_verrou);

            if (choisi < 0) {                   /* rien à jouer pour l'instant */
                ok = ba63_effacer();
                WaitForSingleObject(g_stop, 300);
                continue;
            }
            PostMessageW(g_fen, WM_JOUE, choisi, 0);
            ok = jouer(&m);
            suivant = choisi + 1;
        }
        if (ok) ba63_effacer();
    }
    port_fermer();
    PostMessageW(g_fen, WM_FIN, serie, 0);
    return 0;
}

static void maj_boutons(void)
{
    int actif = g_lecteur != NULL, sel = g_sel >= 0, i;
    static const int avec_sel[] = { IDC_DUPLIQUER, IDC_SUPPRIMER, IDC_TEXTE1, IDC_TEXTE2,
        IDC_ANIM1, IDC_ANIM2, IDC_HEURE, IDC_DATE, IDC_DUREE, IDC_VITESSE, IDC_SEUL };

    for (i = 0; i < (int)(sizeof avec_sel / sizeof *avec_sel); i++)
        EnableWindow(ctl(avec_sel[i]), sel);
    for (i = 0; i < 2; i++)
        EnableWindow(ctl(IDC_POSITION1 + i), sel && !effet_long(g_liste.m[g_sel].effet[i].anim));
    EnableWindow(ctl(IDC_MONTER), g_sel > 0);
    EnableWindow(ctl(IDC_DESCENDRE), sel && g_sel < g_liste.nb - 1);
    EnableWindow(ctl(IDC_ARRETER), actif);
    EnableWindow(ctl(IDC_BOUCLE), !(actif && g_action == BOUCLE));
    EnableWindow(ctl(IDC_PORT), !actif);
    EnableWindow(ctl(IDC_BAUDS), !actif);
}

static void redessiner_joue(int i)
{
    int avant = g_joue;

    g_joue = i;
    if (avant >= 0) ListView_RedrawItems(g_lv, avant, avant);
    if (i >= 0) ListView_RedrawItems(g_lv, i, i);
}

/* Après l'arrêt du lecteur, naturel ou demandé. */
static void lecteur_fini(void)
{
    MSG msg;

    WaitForSingleObject(g_lecteur, INFINITE);
    CloseHandle(g_lecteur);
    g_lecteur = NULL;
    while (PeekMessageW(&msg, g_fen, WM_TEXTE, WM_TEXTE, PM_REMOVE)) {
        journal_ajouter((int)msg.wParam, (WCHAR *)msg.lParam);
        free((WCHAR *)msg.lParam);
    }
    redessiner_joue(-1);
    g_debut_apercu = GetTickCount();
    maj_boutons();
    etat(g_apercu_seul ? L"Arrêté. Aucun port choisi : aperçu à l'écran seulement." : L"Arrêté.");
}

static void arreter(void)
{
    if (!g_lecteur) return;
    SetEvent(g_stop);           /* chaque attente du lecteur est brève ou l'écoute */
    lecteur_fini();
    g_journal[0] = 0;
    g_journal_erreur = 0;
}

static void lancer(Action a)
{
    WCHAR b[16], t[96];
    DWORD id;

    arreter();
    GetWindowTextW(ctl(IDC_PORT), g_port_nom, 32);
    g_apercu_seul = SendMessageW(ctl(IDC_PORT), CB_GETCURSEL, 0, 0) <= 0;
    if (g_apercu_seul && (a == IDENT || a == EFFACER)) {
        MessageBoxW(g_fen, L"Choisissez d'abord le port de l'afficheur.", TITRE,
                    MB_OK | MB_ICONINFORMATION);
        return;
    }
    GetWindowTextW(ctl(IDC_BAUDS), b, 16);
    g_port_bauds = wcstoul(b, NULL, 10);
    g_action = a;
    ResetEvent(g_stop);
    ResetEvent(g_relance);
    g_lecteur = CreateThread(NULL, 0, lecteur, (void *)++g_serie, 0, &id);
    if (!g_lecteur) {
        MessageBoxW(g_fen, L"Impossible de démarrer la lecture.", TITRE, MB_OK | MB_ICONERROR);
        return;
    }
    wsprintfW(t, a == IDENT ? L"Identification sur %s..." : L"En cours sur %s",
              g_apercu_seul ? L"l'aperçu" : g_port_nom);
    etat(t);
    maj_boutons();
}

/* En mode « ce message seul », rejoue tout de suite après un changement. */
static void relancer_seul(void)
{
    if (g_lecteur && g_action == SEUL) SetEvent(g_relance);
}

/* ======================================================================== */
/* Aperçu : matrice de points 5x7 comme sur le vrai afficheur               */
/* ======================================================================== */

static void dessiner_apercu(const DRAWITEMSTRUCT *d)
{
    static DWORD *pixels;
    static int taille;
    const DWORD fond = 0x04181A, eteint = 0x0B2A2C, allume = 0x40FFD6;
    int l = d->rcItem.right, h = d->rcItem.bottom;
    int pas = (l - 8) / (COLONNES * 6 - 1), x0, y0, i, j, c, r, x, y;
    char image[2][COLONNES + 1];
    BITMAPINFO bi;

    if ((h - 6) / 18 < pas) pas = (h - 6) / 18;
    if (pas < 2) return;
    if (taille != l * h) {
        free(pixels);
        pixels = malloc(l * h * sizeof *pixels);
        taille = pixels ? l * h : 0;
        if (!pixels) return;
    }
    EnterCriticalSection(&g_verrou);
    memcpy(image, g_image, sizeof image);
    LeaveCriticalSection(&g_verrou);

    for (i = 0; i < l * h; i++) pixels[i] = fond;
    x0 = (l - pas * (COLONNES * 6 - 1)) / 2;
    y0 = (h - pas * 18) / 2;
    for (i = 0; i < 2; i++)
        for (j = 0; j < COLONNES; j++)
            for (c = 0; c < 5; c++) {
                int bits = POLICE[(unsigned char)image[i][j]][c];
                for (r = 0; r < 8; r++) {
                    DWORD coul = bits >> r & 1 ? allume : eteint;
                    int px = x0 + (j * 6 + c) * pas, py = y0 + (i * 10 + r) * pas;
                    for (y = 0; y < pas - 1; y++)
                        for (x = 0; x < pas - 1; x++)
                            pixels[(py + y) * l + px + x] = coul;
                }
            }
    ZeroMemory(&bi, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = l;
    bi.bmiHeader.biHeight = -h;                 /* première ligne en haut */
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    SetDIBitsToDevice(d->hDC, 0, 0, l, h, 0, 0, 0, h, pixels, &bi, DIB_RGB_COLORS);
}

/* Sans lecture en cours, l'aperçu joue en continu le message sélectionné. */
static void tic_apercu(void)
{
    static char vu[2][COLONNES + 1];
    char image[2][COLONNES + 1];

    if (!g_lecteur) {
        if (g_sel >= 0) {
            const Message *m = &g_liste.m[g_sel];
            composer(m, (GetTickCount() - g_debut_apercu) % duree_totale(m), image);
        } else {
            memset(image, ' ', sizeof image);
        }
        sur_image(image);
    }
    EnterCriticalSection(&g_verrou);
    memcpy(image, g_image, sizeof image);
    LeaveCriticalSection(&g_verrou);
    if (memcmp(vu, image, sizeof vu)) {
        memcpy(vu, image, sizeof vu);
        InvalidateRect(ctl(IDC_APERCU), NULL, FALSE);
    }
}

/* ======================================================================== */
/* Liste et éditeur                                                         */
/* ======================================================================== */

static void duree_en_texte(WCHAR *t, DWORD ms)
{
    int n = wsprintfW(t, L"%lu", ms / 1000);

    if (ms % 1000) {
        n += wsprintfW(t + n, L",%03lu", ms % 1000);
        while (t[n - 1] == '0') t[--n] = 0;
    }
}

static void ecrire_rangee(int i)
{
    const Message *m = &g_liste.m[i];
    WCHAR t[96];
    char effets[80];

    wsprintfW(t, L"%d", i + 1);
    ListView_SetItemText(g_lv, i, 0, t);
    ListView_SetItemText(g_lv, i, 1, (WCHAR *)m->source[0]);
    ListView_SetItemText(g_lv, i, 2, (WCHAR *)m->source[1]);
    nommer_effets(effets, m);
    MultiByteToWideChar(CP_UTF8, 0, effets, -1, t, 96);
    ListView_SetItemText(g_lv, i, 3, t);
    duree_en_texte(t, m->duree);
    ListView_SetItemText(g_lv, i, 4, t);
    ListView_SetCheckState(g_lv, i, m->actif);
}

static void maj_compteurs(void)
{
    int i;

    for (i = 0; i < 2; i++) {
        WCHAR t[96];
        char large[2 * TEXTE_MAX + 1];
        t[0] = 0;
        if (g_sel >= 0) {
            const Message *m = &g_liste.m[g_sel];
            int n = etendre(large, m->texte[i]);
            wsprintfW(t, n > COLONNES && !effet_long(m->effet[i].anim)
                         ? L"%d/%d : coupé, essayez Défilement" : L"%d/%d", n, COLONNES);
        }
        SetWindowTextW(ctl(IDC_COMPTE1 + i), t);
    }
}

/* Remplit l'éditeur avec le message sélectionné. */
static void remplir_editeur(void)
{
    Message vide, *m = &vide;
    WCHAR t[32];
    int i;

    ZeroMemory(&vide, sizeof vide);
    vide.vitesse = NORMALE;
    if (g_sel >= 0) m = &g_liste.m[g_sel];
    g_maj++;
    for (i = 0; i < 2; i++) {
        SetWindowTextW(ctl(IDC_TEXTE1 + i), m->source[i]);
        SendMessageW(ctl(IDC_POSITION1 + i), CB_SETCURSEL, m->effet[i].position, 0);
        SendMessageW(ctl(IDC_ANIM1 + i), CB_SETCURSEL, m->effet[i].anim, 0);
    }
    duree_en_texte(t, m->duree);
    SetWindowTextW(ctl(IDC_DUREE), g_sel >= 0 ? t : L"");
    SendMessageW(ctl(IDC_VITESSE), CB_SETCURSEL, m->vitesse, 0);
    g_maj--;
    maj_compteurs();
    maj_boutons();
}

static void choisir(int i)
{
    EnterCriticalSection(&g_verrou);
    g_sel = i;
    LeaveCriticalSection(&g_verrou);
    g_debut_apercu = GetTickCount();
    remplir_editeur();
    relancer_seul();
}

/* Reconstruit la liste à l'écran et sélectionne le message sel. */
static void remplir_liste(int sel)
{
    LVITEMW it;
    int i;

    g_maj++;
    SendMessageW(g_lv, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(g_lv);
    for (i = 0; i < g_liste.nb; i++) {
        ZeroMemory(&it, sizeof it);
        it.mask = LVIF_TEXT;
        it.iItem = i;
        it.pszText = L"";
        ListView_InsertItem(g_lv, &it);
        ecrire_rangee(i);
    }
    if (sel >= g_liste.nb) sel = g_liste.nb - 1;
    if (sel >= 0) {
        ListView_SetItemState(g_lv, sel, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(g_lv, sel, FALSE);
    }
    SendMessageW(g_lv, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_lv, NULL, TRUE);
    g_maj--;
    choisir(sel);
}

/* L'utilisateur a changé quelque chose dans l'éditeur. */
static void lire_editeur(int id)
{
    Message m;
    WCHAR t[32];
    char d[32];
    DWORD duree;
    int i;

    if (g_maj || g_sel < 0) return;
    m = g_liste.m[g_sel];
    for (i = 0; i < 2; i++) {
        GetWindowTextW(ctl(IDC_TEXTE1 + i), m.source[i], TEXTE_MAX + 1);
        m.effet[i].position = (Position)SendMessageW(ctl(IDC_POSITION1 + i), CB_GETCURSEL, 0, 0);
        m.effet[i].anim = (Anim)SendMessageW(ctl(IDC_ANIM1 + i), CB_GETCURSEL, 0, 0);
    }
    m.vitesse = (Vitesse)SendMessageW(ctl(IDC_VITESSE), CB_GETCURSEL, 0, 0);
    GetWindowTextW(ctl(IDC_DUREE), t, 32);
    WideCharToMultiByte(CP_ACP, 0, t, -1, d, sizeof d, NULL, NULL);
    duree = lire_duree(d);
    if (duree) m.duree = duree;
    if (id == IDC_DUREE)
        etat(duree ? L"" : L"Durée invalide : indiquez des secondes, par exemple 5 ou 2,5.");
    message_preparer(&m);

    EnterCriticalSection(&g_verrou);
    g_liste.m[g_sel] = m;
    LeaveCriticalSection(&g_verrou);

    g_maj++;
    ecrire_rangee(g_sel);
    g_maj--;
    if (id != IDC_TEXTE1 && id != IDC_TEXTE2) g_debut_apercu = GetTickCount();
    maj_compteurs();
    maj_boutons();
    marquer_modifie(1);
    relancer_seul();
}

static void inserer(const Message *m)
{
    int ou = g_sel + 1, ok;

    EnterCriticalSection(&g_verrou);
    ok = liste_inserer(&g_liste, ou, m);
    LeaveCriticalSection(&g_verrou);
    if (!ok) return;
    marquer_modifie(1);
    remplir_liste(ou);
    SetFocus(ctl(IDC_TEXTE1));
    SendMessageW(ctl(IDC_TEXTE1), EM_SETSEL, 0, -1);
}

static void nouveau(void)
{
    Message m;

    ZeroMemory(&m, sizeof m);
    m.effet[0].position = m.effet[1].position = CENTRE;
    m.vitesse = NORMALE;
    m.duree = DUREE_DEFAUT_MS;
    m.actif = 1;
    inserer(&m);
}

static void dupliquer(void)
{
    Message m;

    if (g_sel < 0) return;
    m = g_liste.m[g_sel];
    m.avant = NULL;
    inserer(&m);
}

static void supprimer(void)
{
    int i = g_sel;

    if (i < 0) return;
    EnterCriticalSection(&g_verrou);
    liste_supprimer(&g_liste, i);
    if (g_sel >= g_liste.nb) g_sel = g_liste.nb - 1;
    LeaveCriticalSection(&g_verrou);
    marquer_modifie(1);
    remplir_liste(i);
    if (!IsWindowEnabled(GetFocus())) SetFocus(g_lv);
}

static void deplacer(int sens)
{
    int i = g_sel, j = i + sens;

    if (i < 0 || j < 0 || j >= g_liste.nb) return;
    EnterCriticalSection(&g_verrou);
    liste_echanger(&g_liste, i, j);
    g_sel = j;
    LeaveCriticalSection(&g_verrou);
    g_maj++;
    ecrire_rangee(i);
    ecrire_rangee(j);
    ListView_SetItemState(g_lv, j, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_EnsureVisible(g_lv, j, FALSE);
    g_maj--;
    marquer_modifie(1);
    maj_boutons();
    if (!IsWindowEnabled(GetFocus())) SetFocus(g_lv);
}

/* ======================================================================== */
/* Fichiers et réglages                                                     */
/* ======================================================================== */

static int ouvrir(const WCHAR *chemin)
{
    Liste neuve, ancienne;
    WCHAR t[64];

    ZeroMemory(&neuve, sizeof neuve);
    if (!liste_charger(&neuve, chemin)) { journal_montrer(0); return 0; }
    EnterCriticalSection(&g_verrou);
    ancienne = g_liste;
    g_liste = neuve;
    g_sel = -1;
    LeaveCriticalSection(&g_verrou);
    liste_vider(&ancienne);
    lstrcpynW(g_fichier, chemin, MAX_PATH);
    marquer_modifie(0);
    remplir_liste(0);
    wsprintfW(t, L"%d message(s) chargé(s).", g_liste.nb);
    etat(t);
    journal_montrer(0);
    return 1;
}

static int demander_chemin(WCHAR *chemin, int enregistrer)
{
    OPENFILENAMEW o;

    lstrcpyW(chemin, enregistrer ? g_fichier : L"");
    ZeroMemory(&o, sizeof o);
    o.lStructSize = sizeof o;
    o.hwndOwner = g_fen;
    o.lpstrFilter = L"Messages (*.txt)\0*.txt\0Tous les fichiers\0*.*\0";
    o.lpstrFile = chemin;
    o.nMaxFile = MAX_PATH;
    o.lpstrDefExt = L"txt";
    o.Flags = OFN_HIDEREADONLY | OFN_NOCHANGEDIR
            | (enregistrer ? OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST : OFN_FILEMUSTEXIST);
    return enregistrer ? GetSaveFileNameW(&o) : GetOpenFileNameW(&o);
}

static int enregistrer(int sous)
{
    WCHAR chemin[MAX_PATH];

    lstrcpyW(chemin, g_fichier);
    if (sous && !demander_chemin(chemin, 1)) return 0;
    if (!liste_enregistrer(&g_liste, chemin)) { journal_montrer(0); return 0; }
    lstrcpyW(g_fichier, chemin);
    marquer_modifie(0);
    etat(L"Messages enregistrés.");
    return 1;
}

/* Renvoie 0 si l'utilisateur annule. */
static int proposer_enregistrement(void)
{
    if (!g_modifie) return 1;
    switch (MessageBoxW(g_fen, L"Enregistrer les modifications des messages ?", TITRE,
                        MB_YESNOCANCEL | MB_ICONQUESTION)) {
    case IDYES: return enregistrer(0);
    case IDNO:  return 1;
    default:    return 0;
    }
}

/* Liste les ports présents. Garde voulu dans la liste même s'il est absent. */
static void remplir_ports(const WCHAR *voulu)
{
    static WCHAR noms[65536];
    HWND h = ctl(IDC_PORT);
    int numeros[256], nb = 0, i, j, sel = 0;
    const WCHAR *p;
    WCHAR t[32];

    if (QueryDosDeviceW(NULL, noms, 65536))
        for (p = noms; *p && nb < 256; p += lstrlenW(p) + 1) {
            WCHAR *fin;
            int n;
            if (wcsncmp(p, L"COM", 3) || p[3] < '1' || p[3] > '9') continue;
            n = (int)wcstoul(p + 3, &fin, 10);
            if (*fin) continue;
            for (j = nb++; j > 0 && numeros[j - 1] > n; j--) numeros[j] = numeros[j - 1];
            numeros[j] = n;
        }
    SendMessageW(h, CB_RESETCONTENT, 0, 0);
    SendMessageW(h, CB_ADDSTRING, 0, (LPARAM)SANS_PORT);
    for (i = 0; i < nb; i++) {
        wsprintfW(t, L"COM%d", numeros[i]);
        SendMessageW(h, CB_ADDSTRING, 0, (LPARAM)t);
        if (!lstrcmpiW(t, voulu)) sel = i + 1;
    }
    if (!sel && !wcsncmp(voulu, L"COM", 3))
        sel = (int)SendMessageW(h, CB_ADDSTRING, 0, (LPARAM)voulu);
    SendMessageW(h, CB_SETCURSEL, sel, 0);
}

static void reglages_ecrire(void)
{
    WCHAR t[32];

    /* Texte vide : la commande est déjà détruite, ne pas écraser le réglage */
    if (GetWindowTextW(ctl(IDC_PORT), t, 32))
        WritePrivateProfileStringW(L"ba63", L"port", wcsncmp(t, L"COM", 3) ? L"aucun" : t, g_ini);
    if (GetWindowTextW(ctl(IDC_BAUDS), t, 32))
        WritePrivateProfileStringW(L"ba63", L"bauds", t, g_ini);
    WritePrivateProfileStringW(L"ba63", L"boucle_auto",
                               IsDlgButtonChecked(g_fen, IDC_AUTO) ? L"1" : L"0", g_ini);
    WritePrivateProfileStringW(L"ba63", L"fichier", g_fichier, g_ini);
}

/* « Démarrer avec Windows » : clé Run de l'utilisateur. */
static int demarrage_lire(void)
{
    HKEY k;
    int oui = 0;

    if (RegOpenKeyExW(HKEY_CURRENT_USER, CLE_RUN, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        oui = RegQueryValueExW(k, TITRE, NULL, NULL, NULL, NULL) == ERROR_SUCCESS;
        RegCloseKey(k);
    }
    return oui;
}

static void demarrage_ecrire(int oui)
{
    WCHAR exe[MAX_PATH], cmd[MAX_PATH + 16];
    HKEY k;
    LONG r;

    r = RegOpenKeyExW(HKEY_CURRENT_USER, CLE_RUN, 0, KEY_SET_VALUE, &k);
    if (r == ERROR_SUCCESS) {
        if (oui) {
            GetModuleFileNameW(NULL, exe, MAX_PATH);
            wsprintfW(cmd, L"\"%s\" /reduit", exe);
            r = RegSetValueExW(k, TITRE, 0, REG_SZ, (BYTE *)cmd,
                               (lstrlenW(cmd) + 1) * sizeof *cmd);
        } else {
            r = RegDeleteValueW(k, TITRE);
        }
        RegCloseKey(k);
    }
    if (r != ERROR_SUCCESS) {
        MessageBoxW(g_fen, L"Windows a refusé de modifier le démarrage automatique.", TITRE,
                    MB_OK | MB_ICONWARNING);
        CheckDlgButton(g_fen, IDC_DEMARRAGE, demarrage_lire() ? BST_CHECKED : BST_UNCHECKED);
    }
}

/* ======================================================================== */
/* Icône près de l'horloge                                                  */
/* ======================================================================== */

static int plateau(DWORD operation)
{
    NOTIFYICONDATAW n;

    ZeroMemory(&n, sizeof n);
    n.cbSize = NOTIFYICONDATAW_V2_SIZE;         /* taille comprise par XP */
    n.hWnd = g_fen;
    n.uID = 1;
    n.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    n.uCallbackMessage = WM_PLATEAU;
    n.hIcon = LoadImageW(g_inst, MAKEINTRESOURCEW(IDI_STUDIO), IMAGE_ICON, 16, 16, LR_SHARED);
    lstrcpyW(n.szTip, TITRE);
    return Shell_NotifyIconW(operation, &n);
}

static void montrer(void)
{
    if (g_dans_plateau) { plateau(NIM_DELETE); g_dans_plateau = 0; }
    ShowWindow(g_fen, SW_SHOW);
    ShowWindow(g_fen, SW_RESTORE);
    SetForegroundWindow(g_fen);
}

static void menu_plateau(void)
{
    HMENU m = CreatePopupMenu();
    POINT p;

    AppendMenuW(m, MF_STRING, IDM_AFFICHER, L"Ouvrir BA63 Studio");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, IDC_BOUCLE, L"Lancer la boucle");
    AppendMenuW(m, MF_STRING | (g_lecteur ? 0 : MF_GRAYED), IDC_ARRETER, L"Arrêter");
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, IDM_QUITTER, L"Quitter");
    SetMenuDefaultItem(m, IDM_AFFICHER, FALSE);
    GetCursorPos(&p);
    SetForegroundWindow(g_fen);                 /* sinon le menu ne se referme pas */
    TrackPopupMenu(m, TPM_RIGHTBUTTON, p.x, p.y, 0, g_fen, NULL);
    PostMessageW(g_fen, WM_NULL, 0, 0);
    DestroyMenu(m);
}

/* ======================================================================== */
/* Fenêtre                                                                  */
/* ======================================================================== */

static void ajouter_choix(int id, const WCHAR *const *noms, int nb)
{
    int i;
    for (i = 0; i < nb; i++) SendMessageW(ctl(id), CB_ADDSTRING, 0, (LPARAM)noms[i]);
}

static void initialiser(HWND fen)
{
    static const WCHAR *const POSITIONS[] = { L"À gauche", L"Centré", L"À droite" };
    static const WCHAR *const EFFETS[NB_ANIMS] = {      /* même ordre que Anim */
        L"Aucun effet", L"Clignotement", L"Clignotement rapide", L"Défilement",
        L"Va-et-vient", L"Machine à écrire", L"Arrivée par la droite",
        L"Décryptage", L"Prix (arrive après)" };
    static const WCHAR *const VITESSES[] = { L"Lente", L"Normale", L"Rapide" };
    static const WCHAR *const BAUDS[] = { L"1200", L"2400", L"4800", L"9600", L"19200" };
    static const struct { const WCHAR *nom; int largeur; } COL[] = {
        { L"N°", 46 }, { L"Ligne 1", 112 }, { L"Ligne 2", 116 },
        { L"Effet", 84 }, { L"Durée", 44 } };
    WCHAR t[MAX_PATH];
    LVCOLUMNW c;
    RECT r;
    int i, total = 0;

    g_fen = fen;
    g_lv = ctl(IDC_LISTE);
    SendMessageW(fen, WM_SETICON, ICON_BIG, (LPARAM)LoadIconW(g_inst, MAKEINTRESOURCEW(IDI_STUDIO)));
    SendMessageW(fen, WM_SETICON, ICON_SMALL, (LPARAM)LoadImageW(g_inst,
                 MAKEINTRESOURCEW(IDI_STUDIO), IMAGE_ICON, 16, 16, LR_SHARED));

    ListView_SetExtendedListViewStyle(g_lv, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT);
    GetClientRect(g_lv, &r);
    for (i = 0; i < 5; i++) total += COL[i].largeur;
    for (i = 0; i < 5; i++) {
        c.mask = LVCF_TEXT | LVCF_WIDTH;
        c.pszText = (WCHAR *)COL[i].nom;
        c.cx = COL[i].largeur * (r.right - GetSystemMetrics(SM_CXVSCROLL)) / total;
        ListView_InsertColumn(g_lv, i, &c);
    }

    g_maj++;
    for (i = 0; i < 2; i++) {
        ajouter_choix(IDC_POSITION1 + i, POSITIONS, 3);
        ajouter_choix(IDC_ANIM1 + i, EFFETS, NB_ANIMS);
        SendMessageW(ctl(IDC_TEXTE1 + i), EM_LIMITTEXT, TEXTE_MAX, 0);
    }
    ajouter_choix(IDC_VITESSE, VITESSES, 3);
    ajouter_choix(IDC_BAUDS, BAUDS, 5);
    GetPrivateProfileStringW(L"ba63", L"bauds", L"9600", t, 32, g_ini);
    if ((int)SendMessageW(ctl(IDC_BAUDS), CB_SELECTSTRING, (WPARAM)-1, (LPARAM)t) < 0)
        SendMessageW(ctl(IDC_BAUDS), CB_SETCURSEL, 3, 0);
    GetPrivateProfileStringW(L"ba63", L"port", L"COM2", t, 32, g_ini);
    remplir_ports(t);
    CheckDlgButton(fen, IDC_AUTO, GetPrivateProfileIntW(L"ba63", L"boucle_auto", 0, g_ini)
                                  ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(fen, IDC_DEMARRAGE, demarrage_lire() ? BST_CHECKED : BST_UNCHECKED);
    g_maj--;

    /* Dernier fichier utilisé, sinon messages.txt à côté de l'exe */
    GetPrivateProfileStringW(L"ba63", L"fichier", L"", g_fichier, MAX_PATH, g_ini);
    if (!g_fichier[0] || GetFileAttributesW(g_fichier) == INVALID_FILE_ATTRIBUTES) {
        lstrcpynW(g_fichier, g_dossier, MAX_PATH - 14);
        lstrcatW(g_fichier, L"messages.txt");
    }
    marquer_modifie(0);
    if (GetFileAttributesW(g_fichier) == INVALID_FILE_ATTRIBUTES) {
        remplir_liste(-1);
        etat(L"Aucun message : cliquez sur Nouveau pour commencer.");
    } else if (!ouvrir(g_fichier)) {
        remplir_liste(-1);
    }
    SetTimer(fen, 1, 30, NULL);
}

static void quitter(void)
{
    if (!proposer_enregistrement()) return;
    arreter();                                  /* efface l'afficheur */
    reglages_ecrire();
    DestroyWindow(g_fen);
}

static void commande(int id, int notification)
{
    static const WCHAR *const JOKERS[] = { L"{HEURE}", L"{DATE}" };
    WCHAR chemin[MAX_PATH];

    switch (id) {
    case IDC_TEXTE1: case IDC_TEXTE2:
        if (notification == EN_SETFOCUS) g_focus_ligne = id - IDC_TEXTE1;
        /* fallthrough */
    case IDC_DUREE:
        if (notification == EN_CHANGE) lire_editeur(id);
        break;
    case IDC_POSITION1: case IDC_POSITION2: case IDC_ANIM1: case IDC_ANIM2: case IDC_VITESSE:
        if (notification == CBN_SELCHANGE) lire_editeur(id);
        break;
    case IDC_PORT:
        if (notification == CBN_DROPDOWN) {     /* liste toujours à jour */
            GetWindowTextW(ctl(IDC_PORT), chemin, 32);
            remplir_ports(chemin);
        }
        if (notification == CBN_SELCHANGE) reglages_ecrire();
        break;
    case IDC_BAUDS:
        if (notification == CBN_SELCHANGE) reglages_ecrire();
        break;
    case IDC_HEURE: case IDC_DATE:
        SendMessageW(ctl(IDC_TEXTE1 + g_focus_ligne), EM_REPLACESEL, TRUE,
                     (LPARAM)JOKERS[id - IDC_HEURE]);
        SetFocus(ctl(IDC_TEXTE1 + g_focus_ligne));
        break;
    case IDC_NOUVEAU:     nouveau(); break;
    case IDC_DUPLIQUER:   dupliquer(); break;
    case IDC_SUPPRIMER:   supprimer(); break;
    case IDC_MONTER:      deplacer(-1); break;
    case IDC_DESCENDRE:   deplacer(1); break;
    case IDC_BOUCLE:      lancer(BOUCLE); break;
    case IDC_SEUL:        lancer(SEUL); break;
    case IDC_TEST:        lancer(TEST); break;
    case IDC_IDENT:       lancer(IDENT); break;
    case IDC_EFFACER:     lancer(EFFACER); break;
    case IDC_ARRETER:     arreter(); break;
    case IDC_AUTO:        reglages_ecrire(); break;
    case IDC_DEMARRAGE:
        demarrage_ecrire(IsDlgButtonChecked(g_fen, IDC_DEMARRAGE) == BST_CHECKED);
        break;
    case IDC_OUVRIR:
        if (proposer_enregistrement() && demander_chemin(chemin, 0) && ouvrir(chemin))
            reglages_ecrire();
        break;
    case IDC_ENREGISTRER: enregistrer(0); break;
    case IDC_ENR_SOUS:    if (enregistrer(1)) reglages_ecrire(); break;
    case IDM_AFFICHER:    montrer(); break;
    case IDM_QUITTER:     if (g_modifie) montrer(); quitter(); break;
    }
}

static LRESULT notification_liste(NMHDR *n)
{
    if (n->code == LVN_ITEMCHANGED && !g_maj) {
        NMLISTVIEW *v = (NMLISTVIEW *)n;
        if (v->iItem < 0 || v->iItem >= g_liste.nb) return 0;
        if ((v->uNewState & LVIS_SELECTED) && !(v->uOldState & LVIS_SELECTED))
            choisir(v->iItem);
        /* L'image d'état porte la case à cocher (0 pendant la création) */
        if ((v->uNewState ^ v->uOldState) & LVIS_STATEIMAGEMASK
            && (v->uOldState & LVIS_STATEIMAGEMASK)) {
            int coche = ListView_GetCheckState(g_lv, v->iItem) != 0;
            if (coche != g_liste.m[v->iItem].actif) {
                EnterCriticalSection(&g_verrou);
                g_liste.m[v->iItem].actif = coche;
                LeaveCriticalSection(&g_verrou);
                marquer_modifie(1);
            }
        }
    } else if (n->code == LVN_KEYDOWN && ((NMLVKEYDOWN *)n)->wVKey == VK_DELETE) {
        supprimer();
    } else if (n->code == NM_DBLCLK) {
        SetFocus(ctl(IDC_TEXTE1));
    } else if (n->code == NM_CUSTOMDRAW) {      /* message en cours surligné */
        NMLVCUSTOMDRAW *d = (NMLVCUSTOMDRAW *)n;
        if (d->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
        if (d->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
            int i = (int)d->nmcd.dwItemSpec;
            if (i == g_joue) d->clrTextBk = RGB(176, 240, 224);
            else if (i < g_liste.nb && !g_liste.m[i].actif) d->clrText = RGB(140, 140, 140);
        }
    }
    return 0;
}

static INT_PTR CALLBACK proc(HWND fen, UINT msg, WPARAM w, LPARAM l)
{
    WCHAR t[96], *fin;

    if (msg == g_barre_creee && g_barre_creee) {        /* l'Explorateur a (re)démarré */
        if (g_dans_plateau) plateau(NIM_ADD);
        return TRUE;
    }
    switch (msg) {
    case WM_INITDIALOG:
        initialiser(fen);
        return TRUE;
    case WM_COMMAND:
        commande(LOWORD(w), HIWORD(w));
        return TRUE;
    case WM_NOTIFY:
        if (((NMHDR *)l)->idFrom == IDC_LISTE && g_lv) {
            SetWindowLongPtrW(fen, DWLP_MSGRESULT, notification_liste((NMHDR *)l));
            return TRUE;
        }
        break;
    case WM_DRAWITEM:
        if (w == IDC_APERCU) { dessiner_apercu((DRAWITEMSTRUCT *)l); return TRUE; }
        break;
    case WM_CTLCOLORSTATIC: {
        int i = GetDlgCtrlID((HWND)l) - IDC_COMPTE1;
        if ((i == 0 || i == 1) && GetWindowTextLengthW((HWND)l) > 8) {  /* « coupé » */
            SetTextColor((HDC)w, RGB(190, 60, 0));
            SetBkMode((HDC)w, TRANSPARENT);
            return (INT_PTR)GetSysColorBrush(COLOR_BTNFACE);
        }
        break;
    }
    case WM_TIMER:
        if (!g_dans_plateau) tic_apercu();
        return TRUE;
    case WM_TEXTE:
        journal_ajouter((int)w, (WCHAR *)l);
        if (!w && g_action == TEST) {           /* étapes du test */
            fin = wcschr((WCHAR *)l, '\n');
            if (fin) *fin = 0;
            etat((WCHAR *)l);
        }
        free((WCHAR *)l);
        return TRUE;
    case WM_JOUE:
        if (g_lecteur) {
            redessiner_joue((int)w);
            wsprintfW(t, L"%s : message %d sur %d",
                      g_apercu_seul ? L"Aperçu seul (aucun port choisi)" : g_port_nom,
                      (int)w + 1, g_liste.nb);
            etat(t);
        }
        return TRUE;
    case WM_FIN:
        if (g_lecteur && w == g_serie) {
            lecteur_fini();
            journal_montrer(g_action == IDENT);
        }
        return TRUE;
    case WM_SIZE:
        if (w == SIZE_MINIMIZED && !g_dans_plateau && plateau(NIM_ADD)) {
            g_dans_plateau = 1;
            ShowWindow(fen, SW_HIDE);
        }
        return TRUE;
    case WM_PLATEAU:
        if (l == WM_LBUTTONUP || l == WM_LBUTTONDBLCLK) montrer();
        if (l == WM_RBUTTONUP) menu_plateau();
        return TRUE;
    case WM_MONTRER:
        montrer();
        return TRUE;
    case WM_CLOSE:
        quitter();
        return TRUE;
    case WM_QUERYENDSESSION:
        if (g_modifie) montrer();
        SetWindowLongPtrW(fen, DWLP_MSGRESULT, proposer_enregistrement());
        return TRUE;
    case WM_ENDSESSION:
        if (w) { arreter(); reglages_ecrire(); }
        return TRUE;
    case WM_DESTROY:
        KillTimer(fen, 1);
        if (g_dans_plateau) plateau(NIM_DELETE);
        PostQuitMessage(0);
        return TRUE;
    }
    return FALSE;
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE precedente, LPSTR cmd, int affichage)
{
    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES
                                             | ICC_STANDARD_CLASSES };
    WNDCLASSW classe;
    WCHAR *barre;
    HWND autre;
    MSG msg;
    int reduit = strstr(cmd, "/reduit") != NULL;

    (void)precedente;
    g_inst = inst;
    g_fil_fenetre = GetCurrentThreadId();

    /* Une seule instance : le port ne peut pas être partagé */
    CreateMutexW(NULL, FALSE, L"BA63StudioInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        autre = FindWindowW(CLASSE, NULL);
        if (autre) {
            SetForegroundWindow(autre);
            PostMessageW(autre, WM_MONTRER, 0, 0);
        }
        return 0;
    }

    GetModuleFileNameW(NULL, g_dossier, MAX_PATH);
    g_dossier[MAX_PATH - 1] = 0;
    barre = wcsrchr(g_dossier, '\\');
    if (barre) barre[1] = 0;
    lstrcpyW(g_ini, g_dossier);
    lstrcatW(g_ini, L"ba63.ini");

    InitializeCriticalSection(&g_verrou);
    memset(g_image, ' ', sizeof g_image);
    g_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_relance = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_sur_texte = sur_texte;
    g_sur_image = sur_image;
    g_barre_creee = RegisterWindowMessageW(L"TaskbarCreated");
    InitCommonControlsEx(&icc);

    /* Classe propre au programme, pour l'icône et pour retrouver la fenêtre */
    GetClassInfoW(NULL, L"#32770", &classe);
    classe.hInstance = inst;
    classe.lpszClassName = CLASSE;
    classe.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(IDI_STUDIO));
    RegisterClassW(&classe);

    if (!CreateDialogParamW(inst, MAKEINTRESOURCEW(IDD_STUDIO), NULL, proc, 0)) {
        MessageBoxW(NULL, L"Impossible de créer la fenêtre.", TITRE, MB_OK | MB_ICONERROR);
        return 1;
    }
    if (reduit) {
        g_dans_plateau = 1;     /* si la barre n'est pas prête, TaskbarCreated suivra */
        plateau(NIM_ADD);
    } else {
        ShowWindow(g_fen, affichage);
    }
    if (IsDlgButtonChecked(g_fen, IDC_AUTO)) lancer(BOUCLE);

    while (GetMessageW(&msg, NULL, 0, 0) > 0)
        if (!IsDialogMessageW(g_fen, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    return (int)msg.wParam;
}
