/* summary.c - índice de resúmenes por carpeta
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 *
 * Formato del índice (binario, orden de bytes de la máquina):
 *   "PMR1"  u32 cantidad
 *   por mensaje: clave, i64 fecha, i64 tamaño, i64 mtime, u16 adjuntos,
 *                u8 cifrado, remitente, nombre, dirección, asunto, para
 *   cadena = u32 largo (0xFFFFFFFF si es NULL) + bytes sin el 0 final
 * La clave es el nombre relativo sin las marcas de Maildir («:2,...»),
 * que cambian al leer o marcar un mensaje sin que cambie su contenido.
 */
#include "summary.h"
#include "message.h"

#include <glib/gstdio.h>
#include <string.h>

#define MAGIC     "PMR1"
#define NOSTR     0xFFFFFFFFu

void
sum_file_free(SumFile *f)
{
    if (f) {
        g_free(f->rel);
        g_free(f);
    }
}

static Summary *
summary_new(const char *dir)
{
    Summary *s = g_new0(Summary, 1);
    s->ref = 1;
    s->dir = g_strdup(dir);
    s->chunk = g_string_chunk_new(64 * 1024);
    s->rows = g_array_new(FALSE, TRUE, sizeof(MsgRow));
    return s;
}

Summary *
summary_ref(Summary *s)
{
    if (s)
        g_atomic_int_inc(&s->ref);
    return s;
}

void
summary_unref(Summary *s)
{
    if (s && g_atomic_int_dec_and_test(&s->ref)) {
        g_string_chunk_free(s->chunk);
        g_array_free(s->rows, TRUE);
        g_free(s->dir);
        g_free(s);
    }
}

char *
summary_row_path(const Summary *s, const MsgRow *r)
{
    if (g_path_is_absolute(r->rel))
        return g_strdup(r->rel);
    return g_build_filename(s->dir, r->rel, NULL);
}

void
summary_set_rel(Summary *s, MsgRow *r, const char *fullpath)
{
    gsize n = strlen(s->dir);
    if (g_str_has_prefix(fullpath, s->dir) && fullpath[n] == G_DIR_SEPARATOR)
        r->rel = g_string_chunk_insert(s->chunk, fullpath + n + 1);
    else    /* otra carpeta: se guarda la ruta entera */
        r->rel = g_string_chunk_insert(s->chunk, fullpath);
}

char *
summary_local_index(const char *dir)
{
    char *sum = g_compute_checksum_for_string(G_CHECKSUM_SHA1, dir, -1);
    char *p = g_build_filename(g_get_user_cache_dir(), "pelicanmail", "indices", sum, NULL);
    g_free(sum);
    return p;
}

/* «cur/12:2,FS» -> «cur/12» */
static char *
key_of(const char *rel)
{
    const char *c = strstr(rel, ":2,");
    return c ? g_strndup(rel, c - rel) : g_strdup(rel);
}

/* ---------- lectura del índice ---------- */

typedef struct {
    gint64      date, size, mtime;
    guint16     natt;
    guint8      crypto;
    const char *str[5];      /* from, from_name, from_email, subject, to */
    gsize       len[5];
} IdxRec;

typedef struct {
    const guint8 *p, *end;
    gboolean      bad;
} Reader;

static gboolean
rd(Reader *r, void *out, gsize n)
{
    if (r->bad || (gsize) (r->end - r->p) < n) {
        r->bad = TRUE;
        return FALSE;
    }
    memcpy(out, r->p, n);
    r->p += n;
    return TRUE;
}

static const char *
rd_str(Reader *r, gsize *len)
{
    guint32     n = 0;
    const char *s;
    if (!rd(r, &n, 4))
        return NULL;
    if (n == NOSTR) {
        *len = 0;
        return NULL;
    }
    if ((gsize) (r->end - r->p) < n) {
        r->bad = TRUE;
        return NULL;
    }
    s = (const char *) r->p;
    r->p += n;
    *len = n;
    return s;
}

/* clave (char*) -> IdxRec*; las cadenas apuntan a 'buf' */
static GHashTable *
read_index(const char *index, char **buf)
{
    GHashTable *t = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    gsize       len;
    Reader      r;
    guint32     n = 0, i;

    *buf = NULL;
    if (!index || !g_file_get_contents(index, buf, &len, NULL))
        return t;
    if (len < 8 || memcmp(*buf, MAGIC, 4) != 0)
        return t;
    r.p = (const guint8 *) *buf + 4;
    r.end = (const guint8 *) *buf + len;
    r.bad = FALSE;
    rd(&r, &n, 4);
    for (i = 0; i < n && !r.bad; i++) {
        IdxRec     *e = g_new0(IdxRec, 1);
        gsize       kl;
        const char *k = rd_str(&r, &kl);
        int         j;
        rd(&r, &e->date, 8);
        rd(&r, &e->size, 8);
        rd(&r, &e->mtime, 8);
        rd(&r, &e->natt, 2);
        rd(&r, &e->crypto, 1);
        for (j = 0; j < 5; j++)
            e->str[j] = rd_str(&r, &e->len[j]);
        if (r.bad || !k) {
            g_free(e);
            break;
        }
        g_hash_table_replace(t, g_strndup(k, kl), e);
    }
    return t;
}

/* ---------- escritura ---------- */

static void
wr_str(GString *b, const char *s)
{
    guint32 n = s ? (guint32) strlen(s) : NOSTR;
    g_string_append_len(b, (const char *) &n, 4);
    if (s)
        g_string_append_len(b, s, n);
}

static void
write_index(const char *index, Summary *s, GArray *mtimes)
{
    GString *b = g_string_sized_new(s->rows->len * 160 + 8);
    guint32  n = s->rows->len;
    guint    i;
    char    *dir = g_path_get_dirname(index);

    g_string_append_len(b, MAGIC, 4);
    g_string_append_len(b, (const char *) &n, 4);
    for (i = 0; i < s->rows->len; i++) {
        MsgRow *r = &g_array_index(s->rows, MsgRow, i);
        char   *k = key_of(r->rel);
        gint64  mt = g_array_index(mtimes, gint64, i);
        wr_str(b, k);
        g_free(k);
        g_string_append_len(b, (const char *) &r->date, 8);
        g_string_append_len(b, (const char *) &r->size, 8);
        g_string_append_len(b, (const char *) &mt, 8);
        g_string_append_len(b, (const char *) &r->natt, 2);
        g_string_append_len(b, (const char *) &r->crypto, 1);
        wr_str(b, r->from);
        wr_str(b, r->from_name);
        wr_str(b, r->from_email);
        wr_str(b, r->subject);
        wr_str(b, r->to);
    }
    g_mkdir_with_parents(dir, 0700);
    g_file_set_contents(index, b->str, b->len, NULL);
    g_string_free(b, TRUE);
    g_free(dir);
}

/* ---------- listado de archivos (carpetas locales) ---------- */

static void
list_sub(GPtrArray *out, const char *dir, const char *sub)
{
    char       *d = sub ? g_build_filename(dir, sub, NULL) : g_strdup(dir);
    GDir       *gd = g_dir_open(d, 0, NULL);
    const char *e;

    while (gd && (e = g_dir_read_name(gd))) {
        SumFile *f;
        char    *full;
        if (e[0] == '.')
            continue;
        full = g_build_filename(d, e, NULL);
        if (!g_file_test(full, G_FILE_TEST_IS_REGULAR)) {
            g_free(full);
            continue;
        }
        g_free(full);
        f = g_new0(SumFile, 1);
        f->rel = sub ? g_build_filename(sub, e, NULL) : g_strdup(e);
        if (sub) {   /* Maildir: marcas en el nombre */
            const char *m = strstr(e, ":2,");
            f->flagged = m && strchr(m + 3, 'F');
            f->answered = m && strchr(m + 3, 'R');
        }
        g_ptr_array_add(out, f);
    }
    if (gd)
        g_dir_close(gd);
    g_free(d);
}

static GPtrArray *
list_files(const char *dir)
{
    GPtrArray *out = g_ptr_array_new_with_free_func((GDestroyNotify) sum_file_free);
    char      *cur = g_build_filename(dir, "cur", NULL);
    char      *nw = g_build_filename(dir, "new", NULL);

    if (g_file_test(cur, G_FILE_TEST_IS_DIR) && g_file_test(nw, G_FILE_TEST_IS_DIR)) {
        list_sub(out, dir, "new");
        list_sub(out, dir, "cur");
    } else {
        list_sub(out, dir, NULL);
    }
    g_free(cur);
    g_free(nw);
    return out;
}

/* ---------- carga ---------- */

static const char *
put(Summary *s, const char *str, gsize len, gboolean dedupe)
{
    char       *tmp;
    const char *r;
    if (!str)
        return NULL;
    if (!dedupe)
        return g_string_chunk_insert_len(s->chunk, str, len);
    tmp = g_strndup(str, len);   /* insert_const necesita el 0 final */
    r = g_string_chunk_insert_const(s->chunk, tmp);
    g_free(tmp);
    return r;
}

Summary *
summary_load(const char *dir, GPtrArray *files, const char *index, gboolean check_stat,
             GCancellable *cancel, SummaryProgress progress, gpointer data)
{
    Summary    *s = summary_new(dir);
    GPtrArray  *own = NULL;
    char       *buf;
    GHashTable *idx = read_index(index, &buf);
    GArray     *mtimes = g_array_new(FALSE, TRUE, sizeof(gint64));
    GArray     *todo = g_array_new(FALSE, FALSE, sizeof(guint));
    gboolean    changed;
    guint       i, used = 0;

    if (!files)
        files = own = list_files(dir);
    g_array_set_size(s->rows, files->len);
    g_array_set_size(s->rows, 0);

    /* 1) lo que ya está en el índice */
    for (i = 0; i < files->len; i++) {
        SumFile *f = files->pdata[i];
        char    *k = key_of(f->rel);
        IdxRec  *e = g_hash_table_lookup(idx, k);
        gint64   mt = 0;
        MsgRow   r;

        g_free(k);
        if (e && check_stat) {
            char    *p = g_build_filename(dir, f->rel, NULL);
            GStatBuf st;
            if (g_stat(p, &st) != 0 || st.st_size != e->size || (gint64) st.st_mtime != e->mtime)
                e = NULL;
            else
                mt = st.st_mtime;
            g_free(p);
        }
        if (!e) {
            g_array_append_val(todo, i);
            continue;
        }
        memset(&r, 0, sizeof r);
        r.rel = g_string_chunk_insert(s->chunk, f->rel);
        r.from = put(s, e->str[0], e->len[0], TRUE);
        r.from_name = put(s, e->str[1], e->len[1], TRUE);
        r.from_email = put(s, e->str[2], e->len[2], TRUE);
        r.subject = put(s, e->str[3], e->len[3], FALSE);
        r.to = put(s, e->str[4], e->len[4], TRUE);
        r.date = e->date;
        r.size = e->size;
        r.natt = e->natt;
        r.crypto = e->crypto;
        r.uid = f->uid;
        r.unread = f->unread;
        r.flagged = f->flagged;
        r.answered = f->answered;
        g_array_append_val(s->rows, r);
        g_array_append_val(mtimes, mt);
        used++;
    }
    changed = used != g_hash_table_size(idx);
    g_hash_table_destroy(idx);
    g_free(buf);

    /* 2) los nuevos: hay que abrirlos */
    for (i = 0; i < todo->len; i++) {
        SumFile    *f = files->pdata[g_array_index(todo, guint, i)];
        char       *p = g_build_filename(dir, f->rel, NULL);
        MsgSummary *m;
        GStatBuf    st;
        gint64      mt = 0;
        MsgRow      r;

        if (cancel && g_cancellable_is_cancelled(cancel)) {
            g_free(p);
            break;
        }
        if (progress && i % 50 == 0)
            progress(i, todo->len, data);
        m = msg_summary_new(p);
        if (m && g_stat(p, &st) == 0)
            mt = st.st_mtime;
        g_free(p);
        if (!m)
            continue;
        memset(&r, 0, sizeof r);
        r.rel = g_string_chunk_insert(s->chunk, f->rel);
        r.from = m->from ? g_string_chunk_insert_const(s->chunk, m->from) : NULL;
        r.from_name = m->from_name ? g_string_chunk_insert_const(s->chunk, m->from_name) : NULL;
        r.from_email = m->from_email ? g_string_chunk_insert_const(s->chunk, m->from_email)
                                     : NULL;
        r.subject = m->subject ? g_string_chunk_insert(s->chunk, m->subject) : NULL;
        r.to = m->to ? g_string_chunk_insert_const(s->chunk, m->to) : NULL;
        r.date = m->date;
        r.size = m->size;
        r.natt = m->n_attach;
        r.crypto = m->crypto;
        r.uid = f->uid;
        r.unread = f->unread;
        r.flagged = f->flagged;
        r.answered = f->answered;
        r.fresh = TRUE;
        msg_summary_free(m);
        g_array_append_val(s->rows, r);
        g_array_append_val(mtimes, mt);
        changed = TRUE;
    }

    /* 3) guardar el índice (si se canceló, igual sirve lo hecho) */
    if (changed && index)
        write_index(index, s, mtimes);

    g_array_free(mtimes, TRUE);
    g_array_free(todo, TRUE);
    if (own)
        g_ptr_array_free(own, TRUE);
    return s;
}

Summary *
summary_merge(GPtrArray *parts, char **accs, char **folders, char **names)
{
    Summary *s = summary_new(G_DIR_SEPARATOR_S);
    guint    i, j;

    for (i = 0; i < parts->len; i++) {
        Summary    *p = parts->pdata[i];
        const char *acc = g_string_chunk_insert_const(s->chunk, accs[i]);
        const char *fol = g_string_chunk_insert_const(s->chunk, folders[i]);
        const char *nam = g_string_chunk_insert_const(s->chunk, names[i]);
        for (j = 0; j < p->rows->len; j++) {
            MsgRow r = g_array_index(p->rows, MsgRow, j);
            char  *full = summary_row_path(p, &r);
            r.rel = g_string_chunk_insert(s->chunk, full);
            g_free(full);
#define CP(f) r.f = r.f ? g_string_chunk_insert_const(s->chunk, r.f) : NULL
            CP(from); CP(from_name); CP(from_email); CP(to);
#undef CP
            r.subject = r.subject ? g_string_chunk_insert(s->chunk, r.subject) : NULL;
            r.acc = acc;
            r.folder = fol;
            r.accname = nam;
            g_array_append_val(s->rows, r);
        }
    }
    return s;
}
