/* summary.h - índice de resúmenes por carpeta (como la caché de Sylpheed)
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 *
 * Para mostrar la lista de una carpeta no hace falta abrir cada mensaje:
 * remitente, asunto, fecha, tamaño, adjuntos y cifrado se guardan en un
 * archivo de índice por carpeta. Al abrirla se lee el índice, se compara
 * con los archivos que hay y solo se analizan los mensajes nuevos.
 *
 * Los textos de todas las filas viven en un GStringChunk (sin un malloc
 * por cadena) y los remitentes repetidos se guardan una sola vez.
 */
#ifndef PELICANMAIL_SUMMARY_H
#define PELICANMAIL_SUMMARY_H

#include <glib.h>
#include <gio/gio.h>

typedef struct {
    const char *rel;         /* archivo, relativo a la carpeta («cur/12:2,S») */
    const char *from;        /* para mostrar */
    const char *from_name;   /* puede ser NULL */
    const char *from_email;  /* puede ser NULL */
    const char *subject;
    const char *to;          /* Para y Cc (filtro) */
    const char *acc;         /* Entrada combinada: id de la cuenta, carpeta */
    const char *folder;      /* y nombre que se muestra; NULL si no */
    const char *accname;
    gint64      date;
    gint64      size;
    guint32     uid;         /* IMAP; 0 en carpetas locales */
    guint16     natt;
    guint8      crypto;
    guint8      unread : 1;
    guint8      flagged : 1;
    guint8      answered : 1;
    guint8      fresh : 1;   /* recién analizado (para la libreta) */
} MsgRow;

typedef struct {
    gint          ref;
    char         *dir;       /* carpeta base de las rutas relativas */
    GStringChunk *chunk;
    GArray       *rows;      /* MsgRow */
} Summary;

/* Un archivo por cargar (lo arma quien pide la carga) */
typedef struct {
    char    *rel;
    guint32  uid;
    gboolean unread;
    gboolean flagged;
    gboolean answered;
} SumFile;

void      sum_file_free(SumFile *f);

Summary  *summary_ref(Summary *s);
void      summary_unref(Summary *s);

char     *summary_row_path(const Summary *s, const MsgRow *r);
/* Cambia el archivo de una fila (otras marcas en el nombre) */
void      summary_set_rel(Summary *s, MsgRow *r, const char *fullpath);

/* Dónde va el índice de una carpeta local (en ~/.cache, no en la
 * carpeta del usuario) */
char     *summary_local_index(const char *dir);

typedef void (*SummaryProgress)(guint done, guint total, gpointer data);

/* Carga (en el hilo que llama): lee el índice, analiza solo lo que falta,
 * reescribe el índice si cambió. 'files' es de SumFile*; si es NULL se
 * listan los archivos de 'dir' (Maildir new/ y cur/, MH o .eml). Con
 * check_stat se compara tamaño y fecha de cada archivo (carpetas locales,
 * que alguien pudo modificar). */
/* Junta varios índices en uno (Entrada combinada). Las rutas pasan a ser
 * absolutas y cada fila lleva su cuenta. accs, folders y names van en el
 * mismo orden que parts. */
Summary  *summary_merge(GPtrArray *parts, char **accs, char **folders, char **names);

Summary  *summary_load(const char *dir, GPtrArray *files, const char *index,
                       gboolean check_stat, GCancellable *cancel,
                       SummaryProgress progress, gpointer data);

#endif
