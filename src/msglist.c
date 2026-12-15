/* msglist.c - modelo de la lista de mensajes
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#include "msglist.h"
#include "message.h"
#include <gmime/gmime.h>

#include <pango/pango.h>
#include <string.h>
#include <time.h>

struct _MsgList {
    GObject      parent;
    gint         stamp;
    Summary     *sum;
    GArray      *idx;            /* guint: fila del índice de cada posición */
    gint         sort_col;
    GtkSortType  order;
    gboolean     show_to;        /* Enviados, Borradores, Cola: el destinatario */
};

typedef struct {
    GObjectClass parent_class;
} MsgListClass;

static void msg_list_tree_init(GtkTreeModelIface *iface);
static void msg_list_sortable_init(GtkTreeSortableIface *iface);

G_DEFINE_TYPE_WITH_CODE(MsgList, msg_list, G_TYPE_OBJECT,
    G_IMPLEMENT_INTERFACE(GTK_TYPE_TREE_MODEL, msg_list_tree_init)
    G_IMPLEMENT_INTERFACE(GTK_TYPE_TREE_SORTABLE, msg_list_sortable_init))

static GType col_types[L_N];

static void
msg_list_finalize(GObject *o)
{
    MsgList *l = MSG_LIST(o);
    if (l->idx)
        g_array_free(l->idx, TRUE);
    summary_unref(l->sum);
    G_OBJECT_CLASS(msg_list_parent_class)->finalize(o);
}

static void
msg_list_class_init(MsgListClass *k)
{
    G_OBJECT_CLASS(k)->finalize = msg_list_finalize;
    col_types[L_ATTACH] = G_TYPE_STRING;
    col_types[L_CRYPTO] = G_TYPE_STRING;
    col_types[L_FROM] = G_TYPE_STRING;
    col_types[L_SUBJECT] = G_TYPE_STRING;
    col_types[L_DATESTR] = G_TYPE_STRING;
    col_types[L_DATE] = G_TYPE_INT64;
    col_types[L_PATH] = G_TYPE_STRING;
    col_types[L_SIZESTR] = G_TYPE_STRING;
    col_types[L_SIZE] = G_TYPE_INT64;
    col_types[L_NATT] = G_TYPE_INT;
    col_types[L_CRYPTOK] = G_TYPE_INT;
    col_types[L_UID] = G_TYPE_UINT;
    col_types[L_UNREAD] = G_TYPE_BOOLEAN;
    col_types[L_WEIGHT] = G_TYPE_INT;
    col_types[L_FLAGGED] = G_TYPE_BOOLEAN;
    col_types[L_BG] = G_TYPE_STRING;
    col_types[L_ANSWERED] = G_TYPE_BOOLEAN;
    col_types[L_ACCOUNT] = G_TYPE_STRING;
}

static void
msg_list_init(MsgList *l)
{
    l->stamp = g_random_int();
    l->idx = g_array_new(FALSE, FALSE, sizeof(guint));
    l->sort_col = L_DATE;
    l->order = GTK_SORT_DESCENDING;
}

MsgList *
msg_list_new(void)
{
    return g_object_new(MSG_TYPE_LIST, NULL);
}

static inline MsgRow *
row_at(MsgList *l, guint pos)
{
    return &g_array_index(l->sum->rows, MsgRow, g_array_index(l->idx, guint, pos));
}

/* ---------- GtkTreeModel ---------- */

static GtkTreeModelFlags
m_flags(GtkTreeModel *m)
{
    return GTK_TREE_MODEL_LIST_ONLY;
}

static gint
m_n_columns(GtkTreeModel *m)
{
    return L_N;
}

static GType
m_column_type(GtkTreeModel *m, gint c)
{
    return col_types[c];
}

static gboolean
m_get_iter(GtkTreeModel *m, GtkTreeIter *it, GtkTreePath *path)
{
    MsgList *l = MSG_LIST(m);
    gint     i = gtk_tree_path_get_indices(path)[0];
    if (gtk_tree_path_get_depth(path) != 1 || i < 0 || (guint) i >= l->idx->len)
        return FALSE;
    it->stamp = l->stamp;
    it->user_data = GUINT_TO_POINTER(i);
    return TRUE;
}

static GtkTreePath *
m_get_path(GtkTreeModel *m, GtkTreeIter *it)
{
    return gtk_tree_path_new_from_indices(GPOINTER_TO_UINT(it->user_data), -1);
}

static char *
date_str(gint64 t)
{
    time_t    tt = (time_t) t;
    struct tm tm;
    char      buf[32];
    if (!t || !localtime_r(&tt, &tm) || !strftime(buf, sizeof buf, "%Y-%m-%d %H:%M", &tm))
        return g_strdup("");
    return g_strdup(buf);
}

/* «Ana Pérez <ana@x>, bruno@y» -> «Ana Pérez, bruno@y» */
static char *
short_names(const char *to)
{
    InternetAddressList *l = internet_address_list_parse(NULL, to);
    GString             *g = g_string_new(NULL);
    int                  i, n = l ? internet_address_list_length(l) : 0;

    for (i = 0; i < n; i++) {
        InternetAddress *a = internet_address_list_get_address(l, i);
        const char      *name = internet_address_get_name(a);
        if (g->len)
            g_string_append(g, ", ");
        if (name && *name)
            g_string_append(g, name);
        else if (INTERNET_ADDRESS_IS_MAILBOX(a))
            g_string_append(g, internet_address_mailbox_get_addr(INTERNET_ADDRESS_MAILBOX(a)));
    }
    if (l)
        g_object_unref(l);
    if (!g->len)
        g_string_append(g, to);
    return g_string_free(g, FALSE);
}

static void
m_get_value(GtkTreeModel *m, GtkTreeIter *it, gint c, GValue *v)
{
    MsgList *l = MSG_LIST(m);
    guint    pos = GPOINTER_TO_UINT(it->user_data);
    MsgRow  *r;

    g_value_init(v, col_types[c]);
    if (pos >= l->idx->len)
        return;
    r = row_at(l, pos);
    switch (c) {
    case L_ATTACH:
        g_value_set_static_string(v, r->natt ? "mail-attachment" : NULL);
        break;
    case L_CRYPTO:
        if (r->crypto == CRYPTO_ENCRYPTED || r->crypto == CRYPTO_INLINE_ENCRYPTED)
            g_value_set_static_string(v, GTK_STOCK_DIALOG_AUTHENTICATION);
        else if (r->crypto != CRYPTO_NONE)
            g_value_set_static_string(v, GTK_STOCK_EDIT);
        break;
    case L_FROM:
        if (l->show_to && r->to)
            g_value_take_string(v, short_names(r->to));
        else
            g_value_set_static_string(v, r->from);
        break;
    case L_SUBJECT:
        g_value_set_static_string(v, r->subject);
        break;
    case L_DATESTR:
        g_value_take_string(v, date_str(r->date));
        break;
    case L_DATE:
        g_value_set_int64(v, r->date);
        break;
    case L_PATH:
        g_value_take_string(v, summary_row_path(l->sum, r));
        break;
    case L_SIZESTR:
        g_value_take_string(v, g_format_size(r->size));
        break;
    case L_SIZE:
        g_value_set_int64(v, r->size);
        break;
    case L_NATT:
        g_value_set_int(v, r->natt);
        break;
    case L_CRYPTOK:
        g_value_set_int(v, r->crypto);
        break;
    case L_UID:
        g_value_set_uint(v, r->uid);
        break;
    case L_UNREAD:
        g_value_set_boolean(v, r->unread);
        break;
    case L_WEIGHT:
        g_value_set_int(v, r->unread ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
        break;
    case L_FLAGGED:
        g_value_set_boolean(v, r->flagged);
        break;
    case L_BG:
        g_value_set_static_string(v, r->flagged ? FLAG_BG : NULL);
        break;
    case L_ANSWERED:
        g_value_set_boolean(v, r->answered);
        break;
    case L_ACCOUNT:
        g_value_set_static_string(v, r->accname);
        break;
    }
}

static gboolean
m_iter_next(GtkTreeModel *m, GtkTreeIter *it)
{
    MsgList *l = MSG_LIST(m);
    guint    pos = GPOINTER_TO_UINT(it->user_data) + 1;
    if (pos >= l->idx->len)
        return FALSE;
    it->user_data = GUINT_TO_POINTER(pos);
    return TRUE;
}

static gboolean
m_iter_children(GtkTreeModel *m, GtkTreeIter *it, GtkTreeIter *parent)
{
    MsgList *l = MSG_LIST(m);
    if (parent || !l->idx->len)
        return FALSE;
    it->stamp = l->stamp;
    it->user_data = GUINT_TO_POINTER(0);
    return TRUE;
}

static gboolean
m_iter_has_child(GtkTreeModel *m, GtkTreeIter *it)
{
    return FALSE;
}

static gint
m_iter_n_children(GtkTreeModel *m, GtkTreeIter *it)
{
    return it ? 0 : (gint) MSG_LIST(m)->idx->len;
}

static gboolean
m_iter_nth_child(GtkTreeModel *m, GtkTreeIter *it, GtkTreeIter *parent, gint n)
{
    MsgList *l = MSG_LIST(m);
    if (parent || n < 0 || (guint) n >= l->idx->len)
        return FALSE;
    it->stamp = l->stamp;
    it->user_data = GUINT_TO_POINTER(n);
    return TRUE;
}

static gboolean
m_iter_parent(GtkTreeModel *m, GtkTreeIter *it, GtkTreeIter *child)
{
    return FALSE;
}

static void
msg_list_tree_init(GtkTreeModelIface *i)
{
    i->get_flags = m_flags;
    i->get_n_columns = m_n_columns;
    i->get_column_type = m_column_type;
    i->get_iter = m_get_iter;
    i->get_path = m_get_path;
    i->get_value = m_get_value;
    i->iter_next = m_iter_next;
    i->iter_children = m_iter_children;
    i->iter_has_child = m_iter_has_child;
    i->iter_n_children = m_iter_n_children;
    i->iter_nth_child = m_iter_nth_child;
    i->iter_parent = m_iter_parent;
}

/* ---------- orden ---------- */

typedef struct {
    MsgList *l;
    char   **keys;      /* claves de ordenamiento por fila del índice, o NULL */
} SortCtx;

static gint
cmp_rows(gconstpointer pa, gconstpointer pb, gpointer data)
{
    SortCtx *c = data;
    guint    ia = *(const guint *) pa, ib = *(const guint *) pb;
    MsgRow  *a = &g_array_index(c->l->sum->rows, MsgRow, ia);
    MsgRow  *b = &g_array_index(c->l->sum->rows, MsgRow, ib);
    gint     r = 0;

    switch (c->l->sort_col) {
    case L_FROM:
    case L_SUBJECT:
        r = strcmp(c->keys[ia], c->keys[ib]);
        break;
    case L_SIZE:
        r = (a->size > b->size) - (a->size < b->size);
        break;
    case L_NATT:
        r = (a->natt > b->natt) - (a->natt < b->natt);
        break;
    case L_CRYPTOK:
        r = (a->crypto > b->crypto) - (a->crypto < b->crypto);
        break;
    case L_FLAGGED:
        r = (gint) a->flagged - (gint) b->flagged;
        break;
    case L_UNREAD:
        r = (gint) a->unread - (gint) b->unread;
        break;
    case L_ANSWERED:
        r = (gint) a->answered - (gint) b->answered;
        break;
    case L_ACCOUNT:
        r = g_strcmp0(a->accname, b->accname);
        break;
    }
    if (!r)   /* desempate: por fecha */
        r = (a->date > b->date) - (a->date < b->date);
    if (!r)
        r = (ia > ib) - (ia < ib);
    return c->l->order == GTK_SORT_DESCENDING ? -r : r;
}

static void
sort_idx(MsgList *l, GArray *idx)
{
    SortCtx c = { l, NULL };
    guint   i;

    if (!l->sum || idx->len < 2)
        return;
    if (l->sort_col == L_FROM || l->sort_col == L_SUBJECT) {
        c.keys = g_new0(char *, l->sum->rows->len);
        for (i = 0; i < idx->len; i++) {
            guint       k = g_array_index(idx, guint, i);
            MsgRow     *r = &g_array_index(l->sum->rows, MsgRow, k);
            const char *s = l->sort_col == L_FROM ? (l->show_to && r->to ? r->to : r->from)
                                                  : r->subject;
            char       *f;
            if (!s)
                s = "";
            if (l->sort_col == L_SUBJECT) {   /* «Re:» y «Fwd:» no cuentan */
                for (;;) {
                    while (*s == ' ')
                        s++;
                    if (!g_ascii_strncasecmp(s, "re:", 3) || !g_ascii_strncasecmp(s, "fw:", 3))
                        s += 3;
                    else if (!g_ascii_strncasecmp(s, "fwd:", 4))
                        s += 4;
                    else
                        break;
                }
            }
            f = g_utf8_casefold(s, -1);
            c.keys[k] = g_utf8_collate_key(f, -1);
            g_free(f);
        }
    }
    g_qsort_with_data(idx->data, idx->len, sizeof(guint), cmp_rows, &c);
    if (c.keys) {
        for (i = 0; i < idx->len; i++)
            g_free(c.keys[g_array_index(idx, guint, i)]);
        g_free(c.keys);
    }
}

static gboolean
s_get_sort_column_id(GtkTreeSortable *s, gint *col, GtkSortType *order)
{
    MsgList *l = MSG_LIST(s);
    if (col)
        *col = l->sort_col;
    if (order)
        *order = l->order;
    return TRUE;
}

static void
s_set_sort_column_id(GtkTreeSortable *s, gint col, GtkSortType order)
{
    MsgList *l = MSG_LIST(s);
    GArray  *old;
    gint    *new_order;
    guint    i, n = l->idx->len;

    if (col < 0)          /* sin orden: se deja el que hay */
        return;
    if (l->sort_col == col && l->order == order)
        return;
    l->sort_col = col;
    l->order = order;
    gtk_tree_sortable_sort_column_changed(s);
    if (n < 2)
        return;
    /* new_order[nueva] = vieja */
    old = g_array_sized_new(FALSE, FALSE, sizeof(guint), n);
    g_array_append_vals(old, l->idx->data, n);
    sort_idx(l, l->idx);
    {
        guint *where = g_new(guint, l->sum->rows->len);   /* fila -> posición vieja */
        GtkTreePath *p = gtk_tree_path_new();
        for (i = 0; i < n; i++)
            where[g_array_index(old, guint, i)] = i;
        new_order = g_new(gint, n);
        for (i = 0; i < n; i++)
            new_order[i] = where[g_array_index(l->idx, guint, i)];
        gtk_tree_model_rows_reordered(GTK_TREE_MODEL(l), p, NULL, new_order);
        gtk_tree_path_free(p);
        g_free(where);
        g_free(new_order);
    }
    g_array_free(old, TRUE);
}

static void
s_set_sort_func(GtkTreeSortable *s, gint col, GtkTreeIterCompareFunc f, gpointer d,
                GDestroyNotify destroy)
{
    if (destroy)   /* el orden es propio: no se usan funciones externas */
        destroy(d);
}

static void
s_set_default_sort_func(GtkTreeSortable *s, GtkTreeIterCompareFunc f, gpointer d,
                        GDestroyNotify destroy)
{
    if (destroy)
        destroy(d);
}

static gboolean
s_has_default_sort_func(GtkTreeSortable *s)
{
    return FALSE;
}

static void
msg_list_sortable_init(GtkTreeSortableIface *i)
{
    i->get_sort_column_id = s_get_sort_column_id;
    i->set_sort_column_id = s_set_sort_column_id;
    i->set_sort_func = s_set_sort_func;
    i->set_default_sort_func = s_set_default_sort_func;
    i->has_default_sort_func = s_has_default_sort_func;
}

/* ---------- API ---------- */

void
msg_list_set(MsgList *l, Summary *s, GArray *idx)
{
    /* sin señales fila por fila: quien llama saca el modelo de la vista */
    if (l->idx)
        g_array_free(l->idx, TRUE);
    if (l->sum != s) {
        summary_unref(l->sum);
        l->sum = summary_ref(s);
    }
    l->idx = idx ? idx : g_array_new(FALSE, FALSE, sizeof(guint));
    l->stamp++;
    sort_idx(l, l->idx);
}

void
msg_list_clear(MsgList *l)
{
    msg_list_set(l, NULL, NULL);
}

void
msg_list_set_show_to(MsgList *l, gboolean on)
{
    l->show_to = on;
}

Summary *
msg_list_summary(MsgList *l)
{
    return l->sum;
}

guint
msg_list_length(MsgList *l)
{
    return l->idx->len;
}

MsgRow *
msg_list_row(MsgList *l, GtkTreeIter *it)
{
    guint pos = GPOINTER_TO_UINT(it->user_data);
    return pos < l->idx->len ? row_at(l, pos) : NULL;
}

void
msg_list_changed(MsgList *l, GtkTreeIter *it)
{
    GtkTreePath *p = m_get_path(GTK_TREE_MODEL(l), it);
    gtk_tree_model_row_changed(GTK_TREE_MODEL(l), p, it);
    gtk_tree_path_free(p);
}

void
msg_list_set_path(MsgList *l, GtkTreeIter *it, const char *path)
{
    MsgRow *r = msg_list_row(l, it);
    if (r && path)
        summary_set_rel(l->sum, r, path);
}

void
msg_list_remove(MsgList *l, GtkTreeIter *it)
{
    guint        pos = GPOINTER_TO_UINT(it->user_data);
    GtkTreePath *p;

    if (pos >= l->idx->len)
        return;
    g_array_remove_index(l->idx, pos);
    p = gtk_tree_path_new_from_indices(pos, -1);
    gtk_tree_model_row_deleted(GTK_TREE_MODEL(l), p);
    gtk_tree_path_free(p);
}

gboolean
msg_list_find(MsgList *l, const char *acc, guint32 uid, GtkTreeIter *it)
{
    guint i;
    for (i = 0; uid && i < l->idx->len; i++) {
        MsgRow *r = row_at(l, i);
        if (r->uid == uid && (!acc || !g_strcmp0(r->acc, acc))) {
            it->stamp = l->stamp;
            it->user_data = GUINT_TO_POINTER(i);
            return TRUE;
        }
    }
    return FALSE;
}

gboolean
msg_list_find_uid(MsgList *l, guint32 uid, GtkTreeIter *it)
{
    guint i;
    for (i = 0; uid && i < l->idx->len; i++)
        if (row_at(l, i)->uid == uid) {
            it->stamp = l->stamp;
            it->user_data = GUINT_TO_POINTER(i);
            return TRUE;
        }
    return FALSE;
}
