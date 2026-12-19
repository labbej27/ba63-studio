/* moteur.h - Moteur commun aux versions fenêtrée et console. Voir moteur.c. */
#ifndef MOTEUR_H
#define MOTEUR_H

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0501
#endif
#include <windows.h>

#define COLONNES        20
#define TEXTE_MAX       256             /* longueur maxi d'une ligne de message */
#define DUREE_DEFAUT_MS 5000

typedef enum { GAUCHE, CENTRE, DROITE } Position;
typedef enum { FIXE, CLIGNOTE, FLASH, DEFILE, REBOND, MACHINE, GLISSE, DECRYPTE, PRIX,
               NB_ANIMS } Anim;
typedef enum { LENTE, NORMALE, RAPIDE } Vitesse;
typedef struct { Position position; Anim anim; } Effet;

typedef struct {
    WCHAR   source[2][TEXTE_MAX + 1];   /* texte tel que saisi */
    char    texte[2][TEXTE_MAX + 1];    /* en CP850, calculé par message_preparer() */
    Effet   effet[2];                   /* un effet par ligne */
    Vitesse vitesse;
    DWORD   duree;                      /* en millisecondes */
    int     actif;
    WCHAR  *avant;                      /* commentaires qui précèdent dans le fichier */
} Message;

typedef struct {
    Message *m;
    int      nb, place;
    WCHAR   *fin;                       /* commentaires après le dernier message */
} Liste;

enum { SORTIE_OK = 0, SORTIE_USAGE = 1, SORTIE_PORT = 2, SORTIE_MUET = 3 };
enum { PB_INCONNU = 1, PB_TROP_LONG = 2 };

extern HANDLE g_port;
extern HANDLE g_stop;           /* signalé : tout arrêter */
extern HANDLE g_relance;        /* facultatif, signalé : écourter le message en cours */
extern int    g_apercu_seul;    /* 1 : ne rien envoyer, aperçu à l'écran seulement */
extern void (*g_sur_texte)(int est_erreur, const char *utf8);
extern void (*g_sur_image)(char image[2][COLONNES + 1]);        /* facultatif */

void  en_utf8(char *dst, int taille, const WCHAR *src);
int   arret_demande(void);

int   port_ouvrir(const WCHAR *nom, DWORD bauds);
int   port_envoyer(const void *donnees, DWORD taille);
void  port_fermer(void);
int   ba63_effacer(void);

int   etendre(char *dst, const char *src);
int   effet_long(Anim a);
void  nommer_effets(char *dst, const Message *m);
DWORD lire_duree(const char *s);

int   message_preparer(Message *m);
int   liste_charger(Liste *l, const WCHAR *chemin);
int   liste_enregistrer(const Liste *l, const WCHAR *chemin);
int   liste_inserer(Liste *l, int ou, const Message *m);
void  liste_supprimer(Liste *l, int i);
void  liste_echanger(Liste *l, int i, int j);
void  liste_vider(Liste *l);

void  composer(const Message *m, DWORD t, char image[2][COLONNES + 1]);
DWORD duree_totale(const Message *m);
int   jouer(const Message *m);
int   action_test(void);
int   action_ident(void);

#endif
