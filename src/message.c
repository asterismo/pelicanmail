/* message.c - carga y análisis de mensajes con GMime
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#include <string.h>
#include <glib/gstdio.h>
#include "message.h"
#include "i18n.h"

static char *
make_valid(const char *s)
{
    if (!s)
        return g_strdup("");
    return g_utf8_make_valid(s, -1);
}

GMimeMessage *
msg_load(const char *path, GError **err)
{
    GMimeStream  *stream;
    GMimeParser  *parser;
    GMimeMessage *msg;

    stream = g_mime_stream_file_open(path, "r", err);
    if (!stream)
        return NULL;

    parser = g_mime_parser_new_with_stream(stream);
    msg = g_mime_parser_construct_message(parser, NULL);
    g_object_unref(parser);
    g_object_unref(stream);

    if (!msg)
        g_set_error(err, G_FILE_ERROR, G_FILE_ERROR_INVAL,
                    _("“%s” does not look like a valid email message"), path);
    return msg;
}

/* ---------- cabeceras ---------- */

char *
msg_addr_list(InternetAddressList *list)
{
    char *s, *r;

    if (!list || internet_address_list_length(list) == 0)
        return g_strdup("");
    s = internet_address_list_to_string(list, NULL, FALSE);
    r = make_valid(s);
    g_free(s);
    return r;
}

char *
msg_from_display(GMimeMessage *msg)
{
    InternetAddressList *list = g_mime_message_get_from(msg);
    InternetAddress     *ia;
    const char          *name;

    if (!list || internet_address_list_length(list) == 0)
        return g_strdup(_("(no sender)"));

    ia = internet_address_list_get_address(list, 0);
    name = internet_address_get_name(ia);
    if (name && *name)
        return make_valid(name);
    if (INTERNET_ADDRESS_IS_MAILBOX(ia))
        return make_valid(internet_address_mailbox_get_addr(INTERNET_ADDRESS_MAILBOX(ia)));
    return msg_addr_list(list);
}

char *
msg_date_string(GMimeMessage *msg)
{
    GDateTime *dt = g_mime_message_get_date(msg);
    GDateTime *local;
    char      *s;

    if (!dt)
        return g_strdup("");
    local = g_date_time_to_local(dt);
    s = g_date_time_format(local, "%Y-%m-%d %H:%M");
    g_date_time_unref(local);
    return s;
}

/* ---------- recorrido de partes ---------- */

typedef struct {
    GMimeObject *plain;
    GMimeObject *html;
} BodySearch;

static gboolean
is_crypto_machinery(GMimeObject *parent, GMimeObject *part)
{
    GMimeContentType *ct = g_mime_object_get_content_type(part);

    if (g_mime_content_type_is_type(ct, "application", "pgp-signature") ||
        g_mime_content_type_is_type(ct, "application", "pkcs7-signature") ||
        g_mime_content_type_is_type(ct, "application", "x-pkcs7-signature") ||
        g_mime_content_type_is_type(ct, "application", "pgp-encrypted"))
        return TRUE;
    /* el bloque cifrado dentro de multipart/encrypted */
    if (parent && GMIME_IS_MULTIPART_ENCRYPTED(parent))
        return TRUE;
    return FALSE;
}

static gboolean
part_is_attachment_disp(GMimeObject *part)
{
    return GMIME_IS_PART(part) && g_mime_part_is_attachment(GMIME_PART(part));
}

static void
find_body_cb(GMimeObject *parent, GMimeObject *part, gpointer data)
{
    BodySearch       *bs = data;
    GMimeContentType *ct;

    if (!GMIME_IS_TEXT_PART(part) || part_is_attachment_disp(part))
        return;
    if (is_crypto_machinery(parent, part))
        return;
    ct = g_mime_object_get_content_type(part);
    if (!bs->plain && g_mime_content_type_is_type(ct, "text", "plain"))
        bs->plain = part;
    else if (!bs->html && g_mime_content_type_is_type(ct, "text", "html"))
        bs->html = part;
}

/* Recorre un árbol MIME a partir de cualquier raíz (mensaje o contenido
 * descifrado), llamando cb(padre, parte) en cada nodo */
static void
walk(GMimeObject *root, GMimeObjectForeachFunc cb, gpointer data)
{
    if (!root)
        return;
    if (GMIME_IS_MULTIPART(root))
        g_mime_multipart_foreach(GMIME_MULTIPART(root), cb, data);
    else
        cb(NULL, root, data);
}

GMimeObject *
msg_find_body(GMimeObject *top, gboolean *is_html)
{
    BodySearch   bs = { NULL, NULL };

    if (!top)
        return NULL;
    walk(top, find_body_cb, &bs);

    if (is_html)
        *is_html = (bs.plain == NULL && bs.html != NULL);
    return bs.plain ? bs.plain : bs.html;
}

/* ---------- HTML a texto (simple, sin motor web) ---------- */

void
msg_append_entity(GString *out, const char *ent, gsize len)
{
    static const struct { const char *name; const char *val; } tab[] = {
        { "amp", "&" }, { "lt", "<" }, { "gt", ">" }, { "quot", "\"" },
        { "apos", "'" }, { "nbsp", " " }, { "laquo", "«" }, { "raquo", "»" },
        { "iexcl", "¡" }, { "iquest", "¿" }, { "ndash", "–" }, { "mdash", "—" },
        { "hellip", "…" }, { "copy", "©" }, { "reg", "®" }, { "euro", "€" },
    };
    guint i;

    if (len > 1 && ent[0] == '#') {
        gunichar c = (ent[1] == 'x' || ent[1] == 'X')
            ? (gunichar) g_ascii_strtoull(ent + 2, NULL, 16)
            : (gunichar) g_ascii_strtoull(ent + 1, NULL, 10);
        if (g_unichar_validate(c) && c != 0) {
            g_string_append_unichar(out, c);
            return;
        }
    }
    for (i = 0; i < G_N_ELEMENTS(tab); i++) {
        if (strlen(tab[i].name) == len && strncmp(tab[i].name, ent, len) == 0) {
            g_string_append(out, tab[i].val);
            return;
        }
    }
    g_string_append_c(out, '&');
    g_string_append_len(out, ent, len);
    g_string_append_c(out, ';');
}

static gboolean
tag_is(const char *tag, gsize len, const char *name)
{
    gsize n = strlen(name);
    return len >= n && g_ascii_strncasecmp(tag, name, n) == 0 &&
           (len == n || g_ascii_isspace(tag[n]) || tag[n] == '/' || tag[n] == '>');
}

static const char *
ci_strstr(const char *hay, const char *needle)
{
    gsize n = strlen(needle);
    for (; *hay; hay++)
        if (g_ascii_strncasecmp(hay, needle, n) == 0)
            return hay;
    return NULL;
}

char *
msg_html_to_text(const char *html)
{
    GString    *out = g_string_new(NULL);
    const char *p = html;
    char       *res, **lines;
    GString    *clean;
    int         blank = 0, i;
    char       *href = NULL;     /* enlace abierto y dónde empezó su texto */
    gsize       href_at = 0;

    while (*p) {
        if (*p == '<') {
            const char *end = strchr(p, '>');
            const char *tag = p + 1;
            gsize       tlen;
            gboolean    closing = FALSE;

            if (!end)
                break;
            if (*tag == '/') { closing = TRUE; tag++; }
            tlen = end - tag;

            if (!closing && (tag_is(tag, tlen, "script") || tag_is(tag, tlen, "style"))) {
                const char *close = ci_strstr(end, tag_is(tag, tlen, "script")
                                              ? "</script" : "</style");
                if (!close) break;
                p = strchr(close, '>');
                if (!p) break;
                p++;
                continue;
            }
            if (tag_is(tag, tlen, "br") || tag_is(tag, tlen, "p") ||
                tag_is(tag, tlen, "div") || tag_is(tag, tlen, "tr") ||
                tag_is(tag, tlen, "h1") || tag_is(tag, tlen, "h2") ||
                tag_is(tag, tlen, "h3") || tag_is(tag, tlen, "table") ||
                tag_is(tag, tlen, "blockquote"))
                g_string_append_c(out, '\n');
            else if (!closing && tag_is(tag, tlen, "li"))
                g_string_append(out, "\n  • ");
            else if (tag_is(tag, tlen, "td") && closing)
                g_string_append_c(out, '\t');
            else if (tag_is(tag, tlen, "a") && !closing) {
                /* «Ver producto <https://…>»: en texto plano el enlace
                 * sigue a mano (y se puede abrir con un clic) */
                const char *h = ci_strstr(tag, "href=");
                g_free(href);
                href = NULL;
                if (h && h < end) {
                    char        q = h[5];
                    const char *v = (q == '"' || q == '\'') ? h + 6 : h + 5;
                    const char *e = v;
                    while (e < end && *e != (q == '"' || q == '\'' ? q : ' '))
                        e++;
                    href = g_strndup(v, e - v);
                    href_at = out->len;
                }
            } else if (tag_is(tag, tlen, "a") && closing && href) {
                char *shown = g_strndup(out->str + href_at, out->len - href_at);
                char *link = !g_ascii_strncasecmp(href, "mailto:", 7) ? href + 7 : href;
                if ((!g_ascii_strncasecmp(href, "http", 4) ||
                     !g_ascii_strncasecmp(href, "mailto:", 7)) && !strstr(shown, link)) {
                    GString *dec = g_string_new(NULL);   /* «&amp;» en la dirección */
                    const char *q;
                    for (q = link; *q; q++) {
                        const char *semi = *q == '&' ? strchr(q, ';') : NULL;
                        if (semi && semi - q < 10) {
                            msg_append_entity(dec, q + 1, semi - q - 1);
                            q = semi;
                        } else {
                            g_string_append_c(dec, *q);
                        }
                    }
                    g_string_append_printf(out, " <%s>", dec->str);
                    g_string_free(dec, TRUE);
                }
                g_free(shown);
                g_clear_pointer(&href, g_free);
            }
            p = end + 1;
        } else if (*p == '&') {
            const char *semi = strchr(p, ';');
            if (semi && semi - p < 10) {
                msg_append_entity(out, p + 1, semi - p - 1);
                p = semi + 1;
            } else {
                g_string_append_c(out, *p++);
            }
        } else if (*p == '\r') {
            p++;
        } else if (*p == '\n' || *p == '\t') {
            g_string_append_c(out, ' ');
            p++;
        } else {
            g_string_append_c(out, *p++);
        }
    }

    /* recortar espacios y colapsar líneas vacías repetidas */
    lines = g_strsplit(out->str, "\n", -1);
    clean = g_string_new(NULL);
    for (i = 0; lines[i]; i++) {
        char *l = g_strstrip(lines[i]);
        if (*l == '\0') {
            if (++blank > 1) continue;
        } else {
            blank = 0;
        }
        g_string_append(clean, l);
        g_string_append_c(clean, '\n');
    }
    g_strfreev(lines);
    g_string_free(out, TRUE);
    g_free(href);
    res = g_string_free(clean, FALSE);
    return g_strstrip(res);
}

static GMimeObject *
find_body_part(GMimeMessage *msg, gboolean *is_html)
{
    return msg_find_body(g_mime_message_get_mime_part(msg), is_html);
}

char *
msg_body_text(GMimeMessage *msg)
{
    return msg_body_text_obj(g_mime_message_get_mime_part(msg));
}

char *
msg_body_text_obj(GMimeObject *root)
{
    gboolean     is_html = FALSE;
    GMimeObject *body = msg_find_body(root, &is_html);
    char        *raw, *valid, *txt;

    if (!body)
        return g_strdup("");

    raw = g_mime_text_part_get_text(GMIME_TEXT_PART(body));
    valid = make_valid(raw);
    g_free(raw);
    if (!is_html)
        return valid;
    txt = msg_html_to_text(valid);
    g_free(valid);
    return txt;
}

/* Texto plano y HTML del cuerpo (cualquiera puede faltar: NULL) */
void
msg_body_parts(GMimeObject *root, char **plain, char **html)
{
    BodySearch bs = { NULL, NULL };

    *plain = *html = NULL;
    walk(root, find_body_cb, &bs);
    if (bs.plain) {
        char *raw = g_mime_text_part_get_text(GMIME_TEXT_PART(bs.plain));
        *plain = make_valid(raw ? raw : "");
        g_free(raw);
    }
    if (bs.html) {
        char *raw = g_mime_text_part_get_text(GMIME_TEXT_PART(bs.html));
        *html = make_valid(raw ? raw : "");
        g_free(raw);
    }
}

/* Contenido decodificado de una parte */
GBytes *
msg_part_bytes(GMimePart *part)
{
    GMimeDataWrapper *dw = g_mime_part_get_content(part);
    GMimeStream      *mem;
    GByteArray       *ba;
    GBytes           *b;

    if (!dw)
        return NULL;
    mem = g_mime_stream_mem_new();
    g_mime_data_wrapper_write_to_stream(dw, mem);
    ba = g_mime_stream_mem_get_byte_array(GMIME_STREAM_MEM(mem));
    b = g_bytes_new(ba->data, ba->len);
    g_object_unref(mem);
    return b;
}

typedef struct {
    const char *cid;
    GMimePart  *found;
} CidSearch;

static void
find_cid_cb(GMimeObject *parent, GMimeObject *part, gpointer data)
{
    CidSearch  *cs = data;
    const char *id;
    if (cs->found || !GMIME_IS_PART(part))
        return;
    id = g_mime_object_get_content_id(part);
    if (id && !g_ascii_strcasecmp(id, cs->cid))
        cs->found = GMIME_PART(part);
}

/* La parte con ese Content-ID («cid:» de una imagen dentro del HTML) */
GMimePart *
msg_find_cid(GMimeObject *root, const char *cid)
{
    CidSearch cs = { cid, NULL };
    char     *clean = NULL;
    if (!cid)
        return NULL;
    if (cid[0] == '<') {   /* sin los <> */
        clean = g_strndup(cid + 1, strlen(cid) > 2 ? strlen(cid) - 2 : 0);
        cs.cid = clean;
    }
    walk(root, find_cid_cb, &cs);
    g_free(clean);
    return cs.found;
}

/* ---------- adjuntos ---------- */

typedef struct {
    GPtrArray   *arr;
    GMimeObject *body;
} AttachSearch;

static void
find_attach_cb(GMimeObject *parent, GMimeObject *part, gpointer data)
{
    AttachSearch     *as = data;
    GMimeContentType *ct;

    if (!GMIME_IS_PART(part) || part == as->body)
        return;
    if (is_crypto_machinery(parent, part))
        return;

    ct = g_mime_object_get_content_type(part);
    /* Alternativa HTML de un texto ya mostrado: no es un adjunto */
    if (parent && GMIME_IS_MULTIPART(parent) &&
        g_mime_content_type_is_type(g_mime_object_get_content_type(parent),
                                    "multipart", "alternative") &&
        g_mime_content_type_is_type(ct, "text", "*") &&
        !g_mime_part_get_filename(GMIME_PART(part)))
        return;

    if (g_mime_part_is_attachment(GMIME_PART(part)) ||
        g_mime_part_get_filename(GMIME_PART(part)) ||
        !g_mime_content_type_is_type(ct, "text", "*"))
        g_ptr_array_add(as->arr, part);
}

GPtrArray *
msg_attachments(GMimeMessage *msg)
{
    return msg_attachments_obj(g_mime_message_get_mime_part(msg));
}

GPtrArray *
msg_attachments_obj(GMimeObject *top)
{
    AttachSearch as;

    as.arr = g_ptr_array_new();
    as.body = msg_find_body(top, NULL);
    walk(top, find_attach_cb, &as);
    return as.arr;
}

/* ---------- criptografía (solo detección en la etapa 1) ---------- */

CryptoKind
msg_crypto_kind(GMimeMessage *msg)
{
    GMimeObject *top = g_mime_message_get_mime_part(msg);
    GMimeObject *body;
    CryptoKind   kind = CRYPTO_NONE;

    if (!top)
        return CRYPTO_NONE;
    if (GMIME_IS_MULTIPART_ENCRYPTED(top))
        return CRYPTO_ENCRYPTED;
    if (GMIME_IS_MULTIPART_SIGNED(top))
        return CRYPTO_SIGNED;

    body = find_body_part(msg, NULL);
    if (body) {
        char *txt = g_mime_text_part_get_text(GMIME_TEXT_PART(body));
        if (txt) {
            if (strstr(txt, "-----BEGIN PGP MESSAGE-----"))
                kind = CRYPTO_INLINE_ENCRYPTED;
            else if (strstr(txt, "-----BEGIN PGP SIGNED MESSAGE-----"))
                kind = CRYPTO_INLINE_SIGNED;
            g_free(txt);
        }
    }
    return kind;
}

/* ---------- resumen para la lista ---------- */

MsgSummary *
msg_summary_new(const char *path)
{
    GMimeMessage *msg = msg_load(path, NULL);
    MsgSummary   *s;
    GDateTime    *dt;
    GPtrArray    *att;

    if (!msg)
        return NULL;

    s = g_new0(MsgSummary, 1);
    s->path = g_strdup(path);
    s->from = msg_from_display(msg);
    {
        char *t = msg_addr_list(g_mime_message_get_to(msg));
        char *c = msg_addr_list(g_mime_message_get_cc(msg));
        s->to = g_strdup_printf("%s %s", t ? t : "", c ? c : "");
        g_free(t);
        g_free(c);
    }
    {
        InternetAddressList *l = g_mime_message_get_from(msg);
        InternetAddress     *ia = (l && internet_address_list_length(l))
                                  ? internet_address_list_get_address(l, 0) : NULL;
        if (ia && INTERNET_ADDRESS_IS_MAILBOX(ia)) {
            const char *n = internet_address_get_name(ia);
            s->from_email = make_valid(internet_address_mailbox_get_addr(
                                           INTERNET_ADDRESS_MAILBOX(ia)));
            s->from_name = (n && *n) ? make_valid(n) : NULL;
        }
    }
    s->subject = make_valid(g_mime_message_get_subject(msg));
    if (!*s->subject) {
        g_free(s->subject);
        s->subject = g_strdup(_("(no subject)"));
    }
    dt = g_mime_message_get_date(msg);
    s->date = dt ? g_date_time_to_unix(dt) : 0;
    {
        /* copia de solo encabezados (mailsync): el tamaño y los adjuntos
         * del mensaje entero vienen anotados por el servidor */
        const char *xs = g_mime_object_get_header(GMIME_OBJECT(msg), "X-PelicanMail-Size");
        const char *xa = g_mime_object_get_header(GMIME_OBJECT(msg), "X-PelicanMail-Adjuntos");
        GStatBuf    st;
        s->size = xs ? g_ascii_strtoll(xs, NULL, 10)
                     : (g_stat(path, &st) == 0) ? (gint64) st.st_size : 0;
        if (xa) {
            s->n_attach = (guint) g_ascii_strtoull(xa, NULL, 10);
        } else {
            att = msg_attachments(msg);
            s->n_attach = att->len;
            g_ptr_array_free(att, TRUE);
        }
    }
    s->crypto = msg_crypto_kind(msg);

    g_object_unref(msg);
    return s;
}

void
msg_summary_free(MsgSummary *s)
{
    if (!s)
        return;
    g_free(s->path);
    g_free(s->from);
    g_free(s->from_name);
    g_free(s->from_email);
    g_free(s->to);
    g_free(s->subject);
    g_free(s);
}
