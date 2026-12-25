/* imap.c - cliente IMAP4rev1 mínimo sobre GIO
 *
 * Solo lo que PelicanMail necesita: TLS/STARTTLS, AUTHENTICATE PLAIN o
 * LOGIN, LIST, SELECT/EXAMINE, UID FETCH, UID STORE y LOGOUT. Las
 * respuestas se leen enteras (con sus literales {n}) y se analizan en
 * un árbol de átomos, cadenas y listas.
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "imap.h"
#include "i18n.h"
#include "netlog.h"

#define IO_TIMEOUT 30   /* segundos */

GQuark
imap_error_quark(void)
{
    return g_quark_from_static_string("pelicanmail-imap");
}

struct _ImapConn {
    GSocketConnection *sock;
    GIOStream         *io;      /* sock o la conexión TLS encima */
    GDataInputStream  *in;
    GOutputStream     *out;
    GCancellable      *cancel;
    char              *host;
    guint              tag;
    char             **caps;
    gboolean           hide;    /* autenticando: no registrar lo enviado */
    gboolean           literal; /* mensaje o texto buscado: solo el tamaño */
    ImapProgressFunc   prog;    /* avisa cada tanto las líneas «* n FETCH» */
    gpointer           prog_data;
    char              *prog_label;
    guint              prog_total, prog_count;
};

/* ====================================================================
 * Análisis de respuestas
 * ==================================================================== */

typedef enum { IT_ATOM, IT_STRING, IT_NIL, IT_LIST } ItemType;

typedef struct {
    ItemType   type;
    char      *str;     /* ATOM y STRING (terminado en \0) */
    gsize      len;
    GPtrArray *list;    /* LIST: Item* */
} Item;

static void
item_free(Item *it)
{
    if (!it)
        return;
    g_free(it->str);
    if (it->list)
        g_ptr_array_free(it->list, TRUE);
    g_free(it);
}

typedef struct {
    const char *p, *end;
} Cursor;

static Item *parse_item(Cursor *c);

static void
skip_sp(Cursor *c)
{
    while (c->p < c->end && *c->p == ' ')
        c->p++;
}

static Item *
new_item(ItemType t)
{
    Item *it = g_new0(Item, 1);
    it->type = t;
    if (t == IT_LIST)
        it->list = g_ptr_array_new_with_free_func((GDestroyNotify) item_free);
    return it;
}

static Item *
parse_item(Cursor *c)
{
    Item *it;

    skip_sp(c);
    if (c->p >= c->end)
        return NULL;

    if (*c->p == '(') {
        c->p++;
        it = new_item(IT_LIST);
        for (;;) {
            Item *child;
            skip_sp(c);
            if (c->p >= c->end)
                break;
            if (*c->p == ')') {
                c->p++;
                break;
            }
            child = parse_item(c);
            if (!child)
                break;
            g_ptr_array_add(it->list, child);
        }
        return it;
    }
    if (*c->p == '"') {
        GString *s = g_string_new(NULL);
        c->p++;
        while (c->p < c->end && *c->p != '"') {
            if (*c->p == '\\' && c->p + 1 < c->end)
                c->p++;
            g_string_append_c(s, *c->p++);
        }
        if (c->p < c->end)
            c->p++;
        it = new_item(IT_STRING);
        it->len = s->len;
        it->str = g_string_free(s, FALSE);
        return it;
    }
    if (*c->p == '{') {
        /* literal: {n}\r\n y luego n bytes */
        char  *e;
        gsize  n = g_ascii_strtoull(c->p + 1, &e, 10);
        if (*e == '+')
            e++;
        if (*e == '}')
            e++;
        if (e + 2 <= c->end && e[0] == '\r' && e[1] == '\n')
            e += 2;
        if ((gsize) (c->end - e) < n)
            n = c->end - e;
        it = new_item(IT_STRING);
        it->str = g_malloc(n + 1);
        memcpy(it->str, e, n);
        it->str[n] = '\0';
        it->len = n;
        c->p = e + n;
        return it;
    }
    {
        /* átomo; lo que va entre [] (p. ej. BODY[HEADER] o [UIDNEXT 5])
         * se toma entero aunque tenga espacios */
        const char *start = c->p;
        int depth = 0;
        while (c->p < c->end) {
            char ch = *c->p;
            if (ch == '[')
                depth++;
            else if (ch == ']')
                depth--;
            else if (depth <= 0 && (ch == ' ' || ch == '(' || ch == ')'))
                break;
            c->p++;
        }
        if (c->p == start) {   /* carácter suelto que no entendemos */
            c->p++;
            return parse_item(c);
        }
        it = new_item(IT_ATOM);
        it->len = c->p - start;
        it->str = g_strndup(start, it->len);
        if (g_ascii_strcasecmp(it->str, "NIL") == 0)
            it->type = IT_NIL;
        return it;
    }
}

typedef struct {
    GPtrArray *items;   /* Item* del nivel superior */
    char      *text;    /* la respuesta en crudo (sin literales grandes) */
} Response;

static void
response_free(Response *r)
{
    if (!r)
        return;
    g_ptr_array_free(r->items, TRUE);
    g_free(r->text);
    g_free(r);
}

static const char *
item_str(GPtrArray *items, guint i)
{
    Item *it = i < items->len ? items->pdata[i] : NULL;
    return it && (it->type == IT_ATOM || it->type == IT_STRING) ? it->str : NULL;
}

/* ====================================================================
 * Entrada/salida
 * ==================================================================== */

static gboolean
send_raw(ImapConn *c, const char *data, gsize len, GError **err)
{
    if (c->hide) {
        /* «p2 LOGIN …», «p2 AUTHENTICATE PLAIN …» o la respuesta base64
         * suelta: solo el comando, nunca los datos */
        char  *first = g_strndup(data, strcspn(data, "\r\n") < len ? strcspn(data, "\r\n") : len);
        char **w = g_strsplit(first, " ", 4);
        guint  n = g_strv_length(w);
        if (n >= 2 && !g_ascii_strcasecmp(w[1], "LOGIN"))
            netlog(NETLOG_SEND, "IMAP", "%s LOGIN ********", w[0]);
        else if (n >= 3 && !g_ascii_strcasecmp(w[1], "AUTHENTICATE"))
            netlog(NETLOG_SEND, "IMAP", "%s AUTHENTICATE %s%s", w[0], w[2],
                   n > 3 ? " ********" : "");
        else
            netlog(NETLOG_SEND, "IMAP", "********");
        g_strfreev(w);
        memset(first, 0, strlen(first));
        g_free(first);
    } else if (c->literal) {
        netlog(NETLOG_SEND, "IMAP", _("[%lu bytes of data]"), (gulong) len);
    } else if (!(len == 2 && data[0] == '\r')) {
        netlog_data(NETLOG_SEND, "IMAP", data, len);
    }
    return g_output_stream_write_all(c->out, data, len, NULL, c->cancel, err) &&
           g_output_stream_flush(c->out, c->cancel, err);
}

/* Lee una respuesta completa, incluidos los literales {n} */
static Response *
read_response(ImapConn *c, GError **err)
{
    GByteArray *buf = g_byte_array_new();
    Response   *r;
    Cursor      cur;

    for (;;) {
        gsize  len = 0;
        char  *line = g_data_input_stream_read_line(c->in, &len, c->cancel, err);
        char  *brace;

        if (!line) {
            if (err && !*err)
                g_set_error(err, IMAP_ERROR, IMAP_ERROR_PROTOCOL,
                            _("The server closed the connection"));
            g_byte_array_free(buf, TRUE);
            return NULL;
        }
        /* el modo CR_LF deja el \r si la línea termina solo en \n */
        if (len && line[len - 1] == '\r')
            line[--len] = '\0';
        netlog_data(NETLOG_RECV, "IMAP", line, len);
        if (c->prog && len > 2 && line[0] == '*' && ++c->prog_count % 500 == 0)
            c->prog(c->prog_data, c->prog_label, c->prog_count, c->prog_total);
        g_byte_array_append(buf, (guint8 *) line, len);
        brace = (len && line[len - 1] == '}') ? strrchr(line, '{') : NULL;
        if (brace) {
            gsize  n = g_ascii_strtoull(brace + 1, NULL, 10);
            guint8 *data = g_malloc(n ? n : 1);
            gsize   got = 0;
            g_byte_array_append(buf, (guint8 *) "\r\n", 2);
            if (!g_input_stream_read_all(G_INPUT_STREAM(c->in), data, n, &got,
                                         c->cancel, err) || got != n) {
                if (err && !*err)
                    g_set_error(err, IMAP_ERROR, IMAP_ERROR_PROTOCOL,
                                _("The connection was lost in the middle of a message"));
                g_free(data);
                g_free(line);
                g_byte_array_free(buf, TRUE);
                return NULL;
            }
            g_byte_array_append(buf, data, n);
            g_free(data);
            g_free(line);
            continue;   /* la respuesta sigue en la línea siguiente */
        }
        g_free(line);
        break;
    }

    r = g_new0(Response, 1);
    r->items = g_ptr_array_new_with_free_func((GDestroyNotify) item_free);
    cur.p = (const char *) buf->data;
    cur.end = cur.p + buf->len;
    while (cur.p < cur.end) {
        Item *it = parse_item(&cur);
        if (!it)
            break;
        g_ptr_array_add(r->items, it);
    }
    r->text = g_strndup((const char *) buf->data, MIN(buf->len, 300));
    g_byte_array_free(buf, TRUE);
    return r;
}

/* Texto humano de una respuesta de estado (lo que sigue a OK/NO/BAD) */
static char *
status_text(Response *r)
{
    const char *t = r->text, *p;
    int         skip = 2;   /* etiqueta y estado */

    for (p = t; *p && skip; p++)
        if (*p == ' ')
            skip--;
    return g_strdup(*p ? p : t);
}

/* Envía un comando y junta las respuestas sin etiqueta hasta el final */
static gboolean
command(ImapConn *c, GPtrArray **untagged, GError **err, const char *fmt, ...)
{
    va_list    ap;
    char      *cmd, *tag, *line;
    gboolean   ok = FALSE;
    GPtrArray *u = g_ptr_array_new_with_free_func((GDestroyNotify) response_free);

    va_start(ap, fmt);
    cmd = g_strdup_vprintf(fmt, ap);
    va_end(ap);
    tag = g_strdup_printf("p%u", ++c->tag);
    line = g_strdup_printf("%s %s\r\n", tag, cmd);
    g_free(cmd);

    if (!send_raw(c, line, strlen(line), err))
        goto out;

    for (;;) {
        Response   *r = read_response(c, err);
        const char *first, *status;
        if (!r)
            goto out;
        first = item_str(r->items, 0);
        if (first && strcmp(first, tag) == 0) {
            status = item_str(r->items, 1);
            if (status && g_ascii_strcasecmp(status, "OK") == 0) {
                ok = TRUE;
            } else {
                char *t = status_text(r);
                g_set_error(err, IMAP_ERROR,
                            (status && !g_ascii_strcasecmp(status, "NO"))
                                ? IMAP_ERROR_NO : IMAP_ERROR_BAD,
                            "%s", t);
                g_free(t);
            }
            response_free(r);
            break;
        }
        g_ptr_array_add(u, r);
    }
out:
    g_free(line);
    g_free(tag);
    if (ok && untagged)
        *untagged = u;
    else
        g_ptr_array_free(u, TRUE);
    return ok;
}

/* ====================================================================
 * Capacidades
 * ==================================================================== */

static void
set_caps_from_items(ImapConn *c, GPtrArray *items, guint start)
{
    GPtrArray *v = g_ptr_array_new();
    guint      i;

    for (i = start; i < items->len; i++) {
        const char *s = item_str(items, i);
        if (s)
            g_ptr_array_add(v, g_ascii_strup(s, -1));
    }
    g_ptr_array_add(v, NULL);
    g_strfreev(c->caps);
    c->caps = (char **) g_ptr_array_free(v, FALSE);
}

static gboolean
has_cap(ImapConn *c, const char *cap)
{
    return c->caps && g_strv_contains((const char * const *) c->caps, cap);
}

static gboolean
refresh_caps(ImapConn *c, GError **err)
{
    GPtrArray *u = NULL;
    guint      i;

    if (!command(c, &u, err, "CAPABILITY"))
        return FALSE;
    for (i = 0; i < u->len; i++) {
        Response   *r = u->pdata[i];
        const char *w = item_str(r->items, 1);
        if (w && !g_ascii_strcasecmp(w, "CAPABILITY"))
            set_caps_from_items(c, r->items, 2);
    }
    g_ptr_array_free(u, TRUE);
    return TRUE;
}

/* ====================================================================
 * Conexión y TLS
 * ==================================================================== */

typedef struct {
    const char *trusted;
    char       *fpr;
    char       *info;
} CertCheck;

static char *
cert_fingerprint(GTlsCertificate *cert)
{
    GByteArray *der = NULL;
    char       *f;

    g_object_get(cert, "certificate", &der, NULL);
    if (!der)
        return NULL;
    f = g_compute_checksum_for_data(G_CHECKSUM_SHA256, der->data, der->len);
    g_byte_array_unref(der);
    return f;
}

static char *
cert_describe(GTlsCertificate *cert, GTlsCertificateFlags errors)
{
    GString *s = g_string_new(NULL);
    char    *subject = NULL, *issuer = NULL;

    /* subject-name/issuer-name existen desde GLib 2.70 */
    if (g_object_class_find_property(G_OBJECT_GET_CLASS(cert), "subject-name"))
        g_object_get(cert, "subject-name", &subject, "issuer-name", &issuer, NULL);
    if (subject)
        g_string_append_printf(s, _("Issued to: %s\n"), subject);
    if (issuer)
        g_string_append_printf(s, _("Issued by: %s\n"), issuer);
    if (errors & G_TLS_CERTIFICATE_UNKNOWN_CA)
        g_string_append(s, _("• It is not signed by any authority the "
                             "system trusts (self-signed?).\n"));
    if (errors & G_TLS_CERTIFICATE_BAD_IDENTITY)
        g_string_append(s, _("• It does not match the server name.\n"));
    if (errors & G_TLS_CERTIFICATE_NOT_ACTIVATED)
        g_string_append(s, _("• It is not valid yet (wrong system time?).\n"));
    if (errors & G_TLS_CERTIFICATE_EXPIRED)
        g_string_append(s, _("• It has expired.\n"));
    if (errors & G_TLS_CERTIFICATE_REVOKED)
        g_string_append(s, _("• It was revoked.\n"));
    if (errors & G_TLS_CERTIFICATE_INSECURE)
        g_string_append(s, _("• It uses an insecure algorithm.\n"));
    g_free(subject);
    g_free(issuer);
    return g_string_free(s, FALSE);
}

static gboolean
on_accept_cert(GTlsConnection *conn, GTlsCertificate *peer, GTlsCertificateFlags errors,
               CertCheck *cc)
{
    char *fpr = cert_fingerprint(peer);

    /* solo se llega acá si la verificación normal falló */
    if (fpr && cc->trusted && g_ascii_strcasecmp(fpr, cc->trusted) == 0) {
        g_free(fpr);
        return TRUE;     /* el usuario ya aceptó este certificado exacto */
    }
    g_free(cc->fpr);
    g_free(cc->info);
    cc->fpr = fpr;
    cc->info = cert_describe(peer, errors);
    return FALSE;
}

static void
set_streams(ImapConn *c, GIOStream *io)
{
    if (c->in)
        g_object_unref(c->in);
    c->io = io;
    c->in = g_data_input_stream_new(g_io_stream_get_input_stream(io));
    /* al cambiar a TLS se descarta este lector: no debe cerrar el socket */
    g_filter_input_stream_set_close_base_stream(G_FILTER_INPUT_STREAM(c->in), FALSE);
    g_data_input_stream_set_newline_type(c->in, G_DATA_STREAM_NEWLINE_TYPE_LF);
    c->out = g_io_stream_get_output_stream(io);
}

GIOStream *
tls_wrap(GIOStream *base, const char *host, int port, const char *trusted,
         GCancellable *cancel, char **cert_fpr, char **cert_info, GError **err)
{
    GSocketConnectable *id = g_network_address_new(host, port);
    GIOStream          *tls;
    CertCheck           cc = { trusted, NULL, NULL };
    GError             *e = NULL;
    gboolean            ok;

    tls = g_tls_client_connection_new(base, id, &e);
    g_object_unref(id);
    if (!tls) {
        g_set_error(err, IMAP_ERROR, IMAP_ERROR_PROTOCOL,
                    _("TLS not available (is glib-networking missing?): %s"), e->message);
        g_error_free(e);
        return NULL;
    }
    g_signal_connect(tls, "accept-certificate", G_CALLBACK(on_accept_cert), &cc);
    ok = g_tls_connection_handshake(G_TLS_CONNECTION(tls), cancel, &e);
    g_signal_handlers_disconnect_by_data(tls, &cc);
    if (ok) {
#if GLIB_CHECK_VERSION(2, 70, 0)
        static const char *ver[] = { "?", "SSL 3.0", "TLS 1.0", "TLS 1.1", "TLS 1.2",
                                     "TLS 1.3", "DTLS 1.0", "DTLS 1.2" };
        GTlsProtocolVersion v = g_tls_connection_get_protocol_version(G_TLS_CONNECTION(tls));
        char *cs = g_tls_connection_get_ciphersuite_name(G_TLS_CONNECTION(tls));
        netlog(NETLOG_INFO, "TLS", _("Encrypted connection with %s: %s, %s"), host,
               (guint) v < G_N_ELEMENTS(ver) ? ver[v] : "?", cs ? cs : "?");
        g_free(cs);
#else
        netlog(NETLOG_INFO, "TLS", _("Encrypted connection with %s"), host);
#endif
    } else {
        netlog(NETLOG_ERROR, "TLS", "%s", cc.fpr ? _("Certificate not trusted") :
               (e ? e->message : "?"));
    }
    if (!ok) {
        if (cc.fpr) {
            g_set_error(err, IMAP_ERROR, IMAP_ERROR_CERT,
                        _("The certificate of %s is not trusted"), host);
            if (cert_fpr) *cert_fpr = g_strdup(cc.fpr);
            if (cert_info) *cert_info = g_strdup(cc.info);
        } else {
            g_propagate_prefixed_error(err, e, _("TLS error: "));
            e = NULL;
        }
        g_clear_error(&e);
        g_object_unref(tls);
        tls = NULL;
    }
    g_free(cc.fpr);
    g_free(cc.info);
    return tls;
}

static gboolean
start_tls(ImapConn *c, int port, const char *trusted, char **cert_fpr,
          char **cert_info, GError **err)
{
    GIOStream *tls = tls_wrap(G_IO_STREAM(c->sock), c->host, port, trusted, c->cancel,
                              cert_fpr, cert_info, err);
    if (!tls)
        return FALSE;
    set_streams(c, tls);   /* c->io pasa a ser la conexión TLS (ref propia) */
    return TRUE;
}

static void
conn_free(ImapConn *c)
{
    if (!c)
        return;
    if (c->in)
        g_object_unref(c->in);
    if (c->io && c->io != G_IO_STREAM(c->sock)) {
        g_io_stream_close(c->io, NULL, NULL);
        g_object_unref(c->io);
    }
    if (c->sock) {
        g_io_stream_close(G_IO_STREAM(c->sock), NULL, NULL);
        g_object_unref(c->sock);
    }
    if (c->cancel)
        g_object_unref(c->cancel);
    g_strfreev(c->caps);
    g_free(c->host);
    g_free(c->prog_label);
    g_free(c);
}

static ImapConn *
open_socket(const char *host, int port, GCancellable *cancel, GError **err)
{
    ImapConn      *c = g_new0(ImapConn, 1);
    GSocketClient *client = g_socket_client_new();

    c->host = g_strdup(host);
    c->cancel = cancel ? g_object_ref(cancel) : NULL;
    g_socket_client_set_timeout(client, IO_TIMEOUT);
    netlog(NETLOG_INFO, "IMAP", _("Connecting to %s, port %d…"), host, port);
    c->sock = g_socket_client_connect_to_host(client, host, port, cancel, err);
    g_object_unref(client);
    if (!c->sock) {
        netlog(NETLOG_ERROR, "IMAP", _("Could not connect: %s"),
               err && *err ? (*err)->message : "?");
        conn_free(c);
        return NULL;
    }
    set_streams(c, G_IO_STREAM(c->sock));
    return c;
}

static gboolean
is_greeting(Response *r)
{
    const char *star = r ? item_str(r->items, 0) : NULL;
    const char *st = r ? item_str(r->items, 1) : NULL;
    return star && !strcmp(star, "*") && st &&
           (!g_ascii_strcasecmp(st, "OK") || !g_ascii_strcasecmp(st, "PREAUTH"));
}

ImapConn *
imap_connect(const char *host, int port, AccountSecurity sec, const char *trusted_fpr,
             GCancellable *cancel, char **cert_fpr, char **cert_info,
             AccountSecurity *used_sec, GError **err)
{
    ImapConn *c = open_socket(host, port, cancel, err);
    Response *greet = NULL;

    if (!c)
        return NULL;

    if (sec == SEC_SSL) {
        GError *tls_err = NULL;
        if (!start_tls(c, port, trusted_fpr, cert_fpr, cert_info, &tls_err)) {
            if (tls_err->domain == IMAP_ERROR && tls_err->code == IMAP_ERROR_CERT) {
                g_propagate_error(err, tls_err);
                goto fail;
            }
            /* ¿El puerto habla IMAP sin cifrar (típico: 143 con SSL/TLS
             * elegido por error)? Si es así se sigue con STARTTLS, que
             * también cifra: nunca se cae a una conexión sin cifrar. */
            conn_free(c);
            c = open_socket(host, port, cancel, NULL);
            if (c) {
                g_socket_set_timeout(g_socket_connection_get_socket(c->sock), 10);
                greet = read_response(c, NULL);
                g_socket_set_timeout(g_socket_connection_get_socket(c->sock), IO_TIMEOUT);
            }
            if (!c || !is_greeting(greet)) {
                g_set_error(err, IMAP_ERROR, IMAP_ERROR_PROTOCOL,
                            _("TLS error on port %d: %s. Check that the "
                              "port and the security match (993 = SSL/TLS, "
                              "143 = STARTTLS)."),
                            port, tls_err->message);
                g_error_free(tls_err);
                goto fail;
            }
            g_error_free(tls_err);
            sec = SEC_STARTTLS;
        }
    }

    /* saludo: * OK [CAPABILITY ...] ... */
    if (!greet && sec == SEC_STARTTLS) {
        /* Un puerto de TLS directo (993) no saluda: espera el handshake.
         * Si no llega saludo en 10 s se reintenta con SSL/TLS. */
        GError *e = NULL;
        g_socket_set_timeout(g_socket_connection_get_socket(c->sock), 10);
        greet = read_response(c, &e);
        if (!greet && g_error_matches(e, G_IO_ERROR, G_IO_ERROR_TIMED_OUT)) {
            g_clear_error(&e);
            conn_free(c);
            return imap_connect(host, port, SEC_SSL, trusted_fpr, cancel, cert_fpr,
                                cert_info, used_sec, err);
        }
        if (!greet) {
            g_propagate_error(err, e);
            goto fail;
        }
        g_socket_set_timeout(g_socket_connection_get_socket(c->sock), IO_TIMEOUT);
    }
    if (!greet && !(greet = read_response(c, err)))
        goto fail;
    if (!is_greeting(greet)) {
        char *t = status_text(greet);
        g_set_error(err, IMAP_ERROR, IMAP_ERROR_PROTOCOL,
                    _("The server rejected the connection: %s"), t);
        g_free(t);
        goto fail;
    }
    response_free(greet);
    greet = NULL;
    if (!refresh_caps(c, err))
        goto fail;

    if (sec == SEC_STARTTLS) {
        if (!has_cap(c, "STARTTLS")) {
            g_set_error(err, IMAP_ERROR, IMAP_ERROR_NO_TLS,
                        _("The server offers no encryption on port %d "
                          "(neither direct TLS nor STARTTLS); try SSL/TLS "
                          "on port 993"), port);
            goto fail;
        }
        if (!command(c, NULL, err, "STARTTLS") ||
            !start_tls(c, port, trusted_fpr, cert_fpr, cert_info, err) ||
            !refresh_caps(c, err))   /* hay que volver a preguntar tras TLS */
            goto fail;
    }
    if (used_sec)
        *used_sec = sec;
    return c;

fail:
    response_free(greet);
    conn_free(c);
    return NULL;
}

/* Prueba completa sin iniciar sesión: conecta, negocia TLS y sale */
gboolean
imap_test(const char *host, int port, AccountSecurity sec, const char *trusted_fpr,
          GCancellable *cancel, char **cert_fpr, char **cert_info,
          AccountSecurity *used_sec, GError **err)
{
    ImapConn *c = imap_connect(host, port, sec, trusted_fpr, cancel, cert_fpr, cert_info,
                               used_sec, err);
    if (!c)
        return FALSE;
    imap_logout(c);
    return TRUE;
}

/* ====================================================================
 * Autenticación
 * ==================================================================== */

static gboolean
needs_literal(const char *s)
{
    for (; *s; s++)
        if ((guchar) *s >= 0x80 || *s == '\r' || *s == '\n')
            return TRUE;
    return FALSE;
}

static char *
quote(const char *s)
{
    GString *q = g_string_new("\"");
    for (; *s; s++) {
        if (*s == '"' || *s == '\\')
            g_string_append_c(q, '\\');
        g_string_append_c(q, *s);
    }
    g_string_append_c(q, '"');
    return g_string_free(q, FALSE);
}

gboolean
imap_login(ImapConn *c, const char *user, const char *pass, GError **err)
{
    GError  *e = NULL;
    gboolean ok;

    c->hide = TRUE;
    if (has_cap(c, "AUTH=PLAIN")) {
        /* SASL PLAIN: \0usuario\0contraseña en base64; no hay que escapar nada */
        gsize  ul = strlen(user), pl = strlen(pass);
        guchar *raw = g_malloc(ul + pl + 2);
        char   *b64;

        raw[0] = '\0';
        memcpy(raw + 1, user, ul);
        raw[ul + 1] = '\0';
        memcpy(raw + ul + 2, pass, pl);
        b64 = g_base64_encode(raw, ul + pl + 2);
        memset(raw, 0, ul + pl + 2);
        g_free(raw);

        if (has_cap(c, "SASL-IR")) {
            ok = command(c, NULL, &e, "AUTHENTICATE PLAIN %s", b64);
        } else {
            char     *tag = g_strdup_printf("p%u", ++c->tag);
            char     *line = g_strdup_printf("%s AUTHENTICATE PLAIN\r\n", tag);
            Response *r;
            ok = send_raw(c, line, strlen(line), &e);
            if (ok && (r = read_response(c, &e))) {   /* "+ " */
                char *data = g_strconcat(b64, "\r\n", NULL);
                response_free(r);
                ok = send_raw(c, data, strlen(data), &e);
                g_free(data);
                while (ok && (r = read_response(c, &e))) {
                    const char *first = item_str(r->items, 0);
                    if (first && !strcmp(first, tag)) {
                        const char *st = item_str(r->items, 1);
                        ok = st && !g_ascii_strcasecmp(st, "OK");
                        if (!ok) {
                            char *t = status_text(r);
                            g_set_error(&e, IMAP_ERROR, IMAP_ERROR_NO, "%s", t);
                            g_free(t);
                        }
                        response_free(r);
                        break;
                    }
                    response_free(r);
                }
            } else {
                ok = FALSE;
            }
            g_free(line);
            g_free(tag);
        }
        memset(b64, 0, strlen(b64));
        g_free(b64);
    } else if (has_cap(c, "LOGINDISABLED")) {
        c->hide = FALSE;
        g_set_error(err, IMAP_ERROR, IMAP_ERROR_AUTH,
                    _("The server does not allow logging in without encryption"));
        return FALSE;
    } else if (needs_literal(user) || needs_literal(pass)) {
        c->hide = FALSE;
        g_set_error(err, IMAP_ERROR, IMAP_ERROR_AUTH,
                    _("The server does not offer AUTH=PLAIN and the user "
                      "name or password has characters LOGIN does not allow"));
        return FALSE;
    } else {
        char *qu = quote(user), *qp = quote(pass);
        ok = command(c, NULL, &e, "LOGIN %s %s", qu, qp);
        memset(qp, 0, strlen(qp));
        g_free(qu);
        g_free(qp);
    }
    c->hide = FALSE;

    if (!ok) {
        if (e && e->domain == IMAP_ERROR &&
            (e->code == IMAP_ERROR_NO || e->code == IMAP_ERROR_BAD)) {
            g_set_error(err, IMAP_ERROR, IMAP_ERROR_AUTH,
                        _("Wrong user name or password (%s)"), e->message);
            g_error_free(e);
        } else {
            g_propagate_error(err, e);
        }
        return FALSE;
    }
    refresh_caps(c, NULL);
    return TRUE;
}

void
imap_logout(ImapConn *c)
{
    if (!c)
        return;
    command(c, NULL, NULL, "LOGOUT");
    conn_free(c);
}

/* ====================================================================
 * UTF-7 modificado (nombres de carpetas)
 * ==================================================================== */

char *
imap_mutf7_to_utf8(const char *s)
{
    GString *out = g_string_new(NULL);

    while (*s) {
        if (*s != '&') {
            g_string_append_c(out, *s++);
            continue;
        }
        s++;
        if (*s == '-') {          /* "&-" es un & literal */
            g_string_append_c(out, '&');
            s++;
            continue;
        }
        {
            const char *end = strchr(s, '-');
            gsize       n = end ? (gsize) (end - s) : strlen(s);
            char       *b64 = g_malloc(n + 4);
            guchar     *raw;
            gsize       rawlen, i;
            gunichar2  *u16;
            char       *u8;

            for (i = 0; i < n; i++)
                b64[i] = s[i] == ',' ? '/' : s[i];
            while (i % 4)
                b64[i++] = '=';
            b64[i] = '\0';
            raw = g_base64_decode(b64, &rawlen);
            u16 = g_new(gunichar2, rawlen / 2 + 1);
            for (i = 0; i + 1 < rawlen; i += 2)
                u16[i / 2] = (gunichar2) ((raw[i] << 8) | raw[i + 1]);   /* UTF-16BE */
            u8 = g_utf16_to_utf8(u16, rawlen / 2, NULL, NULL, NULL);
            if (u8)
                g_string_append(out, u8);
            g_free(u8);
            g_free(u16);
            g_free(raw);
            g_free(b64);
            s += n;
            if (*s == '-')
                s++;
        }
    }
    return g_string_free(out, FALSE);
}

/* ====================================================================
 * Carpetas y mensajes
 * ==================================================================== */

void
imap_folder_free(ImapFolder *f)
{
    if (!f)
        return;
    g_free(f->name);
    g_free(f->raw);
    g_free(f->special);
    g_free(f);
}

void
imap_msginfo_free(ImapMsgInfo *m)
{
    if (!m)
        return;
    g_free(m->flags);
    g_free(m);
}

static char *
quote_mailbox(const char *raw)
{
    return quote(raw);
}

GPtrArray *
imap_list(ImapConn *c, GError **err)
{
    GPtrArray *u = NULL, *out;
    guint      i;

    if (!command(c, &u, err, "LIST \"\" \"*\""))
        return NULL;
    out = g_ptr_array_new_with_free_func((GDestroyNotify) imap_folder_free);
    for (i = 0; i < u->len; i++) {
        Response   *r = u->pdata[i];
        const char *w = item_str(r->items, 1);
        Item       *flags, *delim, *name;
        ImapFolder *f;
        guint       j;

        /* * LIST (\Flags) "/" nombre */
        if (!w || g_ascii_strcasecmp(w, "LIST") || r->items->len < 5)
            continue;
        flags = r->items->pdata[2];
        delim = r->items->pdata[3];
        name = r->items->pdata[4];
        if (!name->str)
            continue;
        f = g_new0(ImapFolder, 1);
        f->raw = g_strdup(name->str);
        f->name = imap_mutf7_to_utf8(name->str);
        f->delim = (delim->type != IT_NIL && delim->str) ? delim->str[0] : '/';
        if (flags->type == IT_LIST) {
            for (j = 0; j < flags->list->len; j++) {
                Item *fl = flags->list->pdata[j];
                if (!fl->str)
                    continue;
                if (!g_ascii_strcasecmp(fl->str, "\\Noselect") ||
                    !g_ascii_strcasecmp(fl->str, "\\NonExistent"))
                    f->noselect = TRUE;
                else if (!g_ascii_strcasecmp(fl->str, "\\Sent") ||
                         !g_ascii_strcasecmp(fl->str, "\\Trash") ||
                         !g_ascii_strcasecmp(fl->str, "\\Drafts") ||
                         !g_ascii_strcasecmp(fl->str, "\\Junk") ||
                         !g_ascii_strcasecmp(fl->str, "\\Archive"))
                    f->special = g_strdup(fl->str);
            }
        }
        g_ptr_array_add(out, f);
    }
    g_ptr_array_free(u, TRUE);
    return out;
}

gboolean
imap_select(ImapConn *c, const char *raw, gboolean readonly, ImapSelect *out, GError **err)
{
    GPtrArray *u = NULL;
    char      *q = quote_mailbox(raw);
    guint      i;
    gboolean   ok;

    memset(out, 0, sizeof *out);
    ok = command(c, &u, err, "%s %s", readonly ? "EXAMINE" : "SELECT", q);
    g_free(q);
    if (!ok)
        return FALSE;
    for (i = 0; i < u->len; i++) {
        Response   *r = u->pdata[i];
        const char *a = item_str(r->items, 1), *b = item_str(r->items, 2);
        if (b && a && !g_ascii_strcasecmp(b, "EXISTS"))
            out->exists = strtoul(a, NULL, 10);
        else if (a && !g_ascii_strcasecmp(a, "OK") && b) {
            if (!g_ascii_strncasecmp(b, "[UIDVALIDITY ", 13))
                out->uidvalidity = strtoul(b + 13, NULL, 10);
            else if (!g_ascii_strncasecmp(b, "[UIDNEXT ", 9))
                out->uidnext = strtoul(b + 9, NULL, 10);
        }
    }
    g_ptr_array_free(u, TRUE);
    return TRUE;
}

static char *
flags_to_maildir(Item *list)
{
    GString *s = g_string_new(NULL);
    gboolean D = FALSE, F = FALSE, R = FALSE, S = FALSE, T = FALSE;
    guint    i;

    for (i = 0; list && list->type == IT_LIST && i < list->list->len; i++) {
        const char *f = ((Item *) list->list->pdata[i])->str;
        if (!f) continue;
        if (!g_ascii_strcasecmp(f, "\\Seen")) S = TRUE;
        else if (!g_ascii_strcasecmp(f, "\\Answered")) R = TRUE;
        else if (!g_ascii_strcasecmp(f, "\\Flagged")) F = TRUE;
        else if (!g_ascii_strcasecmp(f, "\\Deleted")) T = TRUE;
        else if (!g_ascii_strcasecmp(f, "\\Draft")) D = TRUE;
    }
    /* Maildir exige orden alfabético */
    if (D) g_string_append_c(s, 'D');
    if (F) g_string_append_c(s, 'F');
    if (R) g_string_append_c(s, 'R');
    if (S) g_string_append_c(s, 'S');
    if (T) g_string_append_c(s, 'T');
    return g_string_free(s, FALSE);
}

/* "17-Jul-1996 02:44:25 -0700" */
static gint64
parse_internaldate(const char *s)
{
    static const char *mons = "JanFebMarAprMayJunJulAugSepOctNovDec";
    int   d, y, H, M, S, tz;
    char  mon[4] = { 0 };
    const char *m;
    GTimeZone *zone;
    GDateTime *dt;
    char  tzs[8];
    gint64 t;

    if (!s || sscanf(s, " %d-%3s-%d %d:%d:%d %d", &d, mon, &y, &H, &M, &S, &tz) != 7)
        return 0;
    m = strstr(mons, mon);
    if (!m)
        return 0;
    g_snprintf(tzs, sizeof tzs, "%+05d", tz);
    zone = g_time_zone_new_identifier(tzs);
    if (!zone)
        zone = g_time_zone_new_utc();
    dt = g_date_time_new(zone, y, (m - mons) / 3 + 1, d, H, M, S);
    g_time_zone_unref(zone);
    if (!dt)
        return 0;
    t = g_date_time_to_unix(dt);
    g_date_time_unref(dt);
    return t;
}

/* Busca el valor que sigue a la clave 'key' dentro de la lista de un FETCH */
static Item *
fetch_value(Item *list, const char *key)
{
    guint i;
    for (i = 0; list && list->type == IT_LIST && i + 1 < list->list->len; i += 2) {
        Item *k = list->list->pdata[i];
        if (k->str && !g_ascii_strcasecmp(k->str, key))
            return list->list->pdata[i + 1];
    }
    return NULL;
}

GPtrArray *
imap_fetch_infos(ImapConn *c, GError **err)
{
    GPtrArray *u = NULL, *out;
    guint      i;

    if (!command(c, &u, err, "UID FETCH 1:* (UID FLAGS RFC822.SIZE INTERNALDATE)"))
        return NULL;
    out = g_ptr_array_new_with_free_func((GDestroyNotify) imap_msginfo_free);
    for (i = 0; i < u->len; i++) {
        Response    *r = u->pdata[i];
        const char  *w = item_str(r->items, 2);
        Item        *data, *v;
        ImapMsgInfo *m;

        /* * 12 FETCH (UID 40 FLAGS (\Seen) ...) */
        if (!w || g_ascii_strcasecmp(w, "FETCH") || r->items->len < 4)
            continue;
        data = r->items->pdata[3];
        v = fetch_value(data, "UID");
        if (!v || !v->str)
            continue;
        m = g_new0(ImapMsgInfo, 1);
        m->uid = strtoul(v->str, NULL, 10);
        m->flags = flags_to_maildir(fetch_value(data, "FLAGS"));
        v = fetch_value(data, "RFC822.SIZE");
        m->size = v && v->str ? g_ascii_strtoll(v->str, NULL, 10) : 0;
        v = fetch_value(data, "INTERNALDATE");
        m->internaldate = v ? parse_internaldate(v->str) : 0;
        g_ptr_array_add(out, m);
    }
    g_ptr_array_free(u, TRUE);
    return out;
}

GBytes *
imap_fetch_uid(ImapConn *c, guint32 uid, gboolean headers_only, GError **err)
{
    GPtrArray  *u = NULL;
    GBytes     *res = NULL;
    const char *key = headers_only ? "BODY[HEADER]" : "BODY[]";
    guint       i;

    if (!command(c, &u, err, "UID FETCH %u (UID BODY.PEEK[%s])", uid,
                 headers_only ? "HEADER" : ""))
        return NULL;
    for (i = 0; i < u->len && !res; i++) {
        Response *r = u->pdata[i];
        const char *w = item_str(r->items, 2);
        Item       *v;
        if (!w || g_ascii_strcasecmp(w, "FETCH") || r->items->len < 4)
            continue;
        v = fetch_value(r->items->pdata[3], key);
        if (v && v->str)
            res = g_bytes_new(v->str, v->len);
    }
    g_ptr_array_free(u, TRUE);
    if (!res)
        g_set_error(err, IMAP_ERROR, IMAP_ERROR_PROTOCOL,
                    _("The server did not return message %u"), uid);
    return res;
}

#define FETCH_BATCH 50

/* ---------- BODYSTRUCTURE: cuántos adjuntos tiene ---------- */

static const char *
istr(Item *it)
{
    return it && (it->type == IT_ATOM || it->type == IT_STRING) ? it->str : NULL;
}

/* ¿la lista de parámetros («("name" "x.pdf" ...)») tiene un nombre? */
static gboolean
params_have_name(Item *params)
{
    guint i;
    if (!params || params->type != IT_LIST)
        return FALSE;
    for (i = 0; i + 1 < params->list->len; i += 2) {
        const char *k = istr(params->list->pdata[i]);
        if (k && (!g_ascii_strcasecmp(k, "name") || !g_ascii_strcasecmp(k, "filename") ||
                  !g_ascii_strncasecmp(k, "name*", 5) || !g_ascii_strncasecmp(k, "filename*", 9)))
            return TRUE;
    }
    return FALSE;
}

/* Mismo criterio que msg_attachments(): partes con disposición
 * «attachment», con nombre de archivo, o que no son texto; no cuenta el
 * primer texto (el cuerpo), la versión HTML de una alternativa ni las
 * firmas/cifrado de PGP/MIME. */
static void
count_parts(Item *b, const char *parent_sub, gboolean *body_seen, guint *n)
{
    const char *type, *sub;
    guint       disp_at;
    Item       *disp;
    gboolean    named;

    if (!b || b->type != IT_LIST || !b->list->len)
        return;
    if (((Item *) b->list->pdata[0])->type == IT_LIST) {
        /* multiparte: partes… subtipo [extensiones] */
        guint i;
        const char *ms = NULL;
        for (i = 0; i < b->list->len && ((Item *) b->list->pdata[i])->type == IT_LIST; i++)
            ;
        ms = i < b->list->len ? istr(b->list->pdata[i]) : NULL;
        if (ms && (!g_ascii_strcasecmp(ms, "signed") || !g_ascii_strcasecmp(ms, "encrypted"))) {
            /* lo de adentro es la firma o el mensaje cifrado */
            count_parts(b->list->pdata[0], ms, body_seen, n);
            return;
        }
        for (i = 0; i < b->list->len && ((Item *) b->list->pdata[i])->type == IT_LIST; i++)
            count_parts(b->list->pdata[i], ms, body_seen, n);
        return;
    }
    if (b->list->len < 7)
        return;
    type = istr(b->list->pdata[0]);
    sub = istr(b->list->pdata[1]);
    if (!type)
        return;
    /* dónde está la disposición según el tipo */
    if (!g_ascii_strcasecmp(type, "text"))
        disp_at = 9;
    else if (!g_ascii_strcasecmp(type, "message") && sub && !g_ascii_strcasecmp(sub, "rfc822"))
        disp_at = 11;
    else
        disp_at = 8;
    disp = disp_at < b->list->len ? b->list->pdata[disp_at] : NULL;
    named = params_have_name(b->list->pdata[2]);
    if (disp && disp->type == IT_LIST && disp->list->len >= 1) {
        const char *d = istr(disp->list->pdata[0]);
        if (d && !g_ascii_strcasecmp(d, "attachment")) {
            (*n)++;
            return;
        }
        if (disp->list->len >= 2 && params_have_name(disp->list->pdata[1]))
            named = TRUE;
    }
    if (!g_ascii_strcasecmp(type, "application") && sub &&
        (!g_ascii_strcasecmp(sub, "pgp-signature") || !g_ascii_strcasecmp(sub, "pgp-encrypted") ||
         !g_ascii_strcasecmp(sub, "pkcs7-signature")))
        return;
    if (!g_ascii_strcasecmp(type, "text") && !named) {
        if (!*body_seen) {
            *body_seen = TRUE;   /* el cuerpo */
            return;
        }
        if (parent_sub && !g_ascii_strcasecmp(parent_sub, "alternative"))
            return;              /* la versión HTML */
    }
    if (named || g_ascii_strcasecmp(type, "text"))
        (*n)++;
}

static guint
bodystructure_attachments(Item *bs)
{
    gboolean body_seen = FALSE;
    guint    n = 0;
    count_parts(bs, NULL, &body_seen, &n);
    return n;
}

/* Encabezados con dos líneas propias al principio, para que la lista
 * muestre el tamaño real y el clip sin tener el mensaje entero */
static GBytes *
header_with_info(Item *hdr, Item *size, Item *bs)
{
    GString *g = g_string_sized_new(hdr->len + 96);
    if (size && size->str)
        g_string_append_printf(g, "X-PelicanMail-Size: %s\r\n", size->str);
    if (bs)
        g_string_append_printf(g, "X-PelicanMail-Adjuntos: %u\r\n", bodystructure_attachments(bs));
    g_string_append_len(g, hdr->str, hdr->len);
    return g_string_free_to_bytes(g);
}

gboolean
imap_fetch_infos_struct(ImapConn *c, const guint32 *uids, guint n, ImapInfoFunc each,
                        gpointer user, GError **err)
{
    guint start;

    for (start = 0; start < n; start += 500) {
        GString   *set = g_string_new(NULL);
        GPtrArray *u = NULL;
        guint      i, end = MIN(n, start + 500);

        for (i = start; i < end; i++)
            g_string_append_printf(set, i > start ? ",%u" : "%u", uids[i]);
        if (!command(c, &u, err, "UID FETCH %s (UID RFC822.SIZE BODYSTRUCTURE)", set->str)) {
            g_string_free(set, TRUE);
            return FALSE;
        }
        g_string_free(set, TRUE);
        for (i = 0; i < u->len; i++) {
            Response   *r = u->pdata[i];
            const char *w = item_str(r->items, 2);
            Item       *uidv, *sz, *bs;
            if (!w || g_ascii_strcasecmp(w, "FETCH") || r->items->len < 4)
                continue;
            uidv = fetch_value(r->items->pdata[3], "UID");
            sz = fetch_value(r->items->pdata[3], "RFC822.SIZE");
            bs = fetch_value(r->items->pdata[3], "BODYSTRUCTURE");
            if (uidv && uidv->str)
                each(strtoul(uidv->str, NULL, 10),
                     sz && sz->str ? g_ascii_strtoll(sz->str, NULL, 10) : -1,
                     bs ? (gint) bodystructure_attachments(bs) : -1, user);
        }
        g_ptr_array_free(u, TRUE);
    }
    return TRUE;
}

gboolean
imap_fetch_many(ImapConn *c, const guint32 *uids, guint n, gboolean headers_only,
                ImapEachFunc each, gpointer user, GError **err)
{
    const char *key = headers_only ? "BODY[HEADER]" : "BODY[]";
    guint       start;

    for (start = 0; start < n; start += FETCH_BATCH) {
        GString   *set = g_string_new(NULL);
        GPtrArray *u = NULL;
        guint      i, end = MIN(n, start + FETCH_BATCH);

        for (i = start; i < end; i++)
            g_string_append_printf(set, i > start ? ",%u" : "%u", uids[i]);
        if (!command(c, &u, err, headers_only
                         ? "UID FETCH %s (UID RFC822.SIZE BODYSTRUCTURE BODY.PEEK[HEADER])"
                         : "UID FETCH %s (UID BODY.PEEK[])", set->str)) {
            g_string_free(set, TRUE);
            return FALSE;
        }
        g_string_free(set, TRUE);
        for (i = 0; i < u->len; i++) {
            Response   *r = u->pdata[i];
            const char *w = item_str(r->items, 2);
            Item       *v, *uidv;
            if (!w || g_ascii_strcasecmp(w, "FETCH") || r->items->len < 4)
                continue;
            uidv = fetch_value(r->items->pdata[3], "UID");
            v = fetch_value(r->items->pdata[3], key);
            if (uidv && uidv->str && v && v->str) {
                GBytes *b = headers_only
                    ? header_with_info(v, fetch_value(r->items->pdata[3], "RFC822.SIZE"),
                                       fetch_value(r->items->pdata[3], "BODYSTRUCTURE"))
                    : g_bytes_new(v->str, v->len);
                each(strtoul(uidv->str, NULL, 10), b, user);
                g_bytes_unref(b);
            }
        }
        g_ptr_array_free(u, TRUE);
    }
    return TRUE;
}

gboolean
imap_status_unseen(ImapConn *c, const char *raw, guint *unseen, GError **err)
{
    GPtrArray *u = NULL;
    char      *q = quote_mailbox(raw);
    guint      i;
    gboolean   ok = command(c, &u, err, "STATUS %s (UNSEEN)", q);

    g_free(q);
    *unseen = 0;
    if (!ok)
        return FALSE;
    for (i = 0; i < u->len; i++) {
        Response   *r = u->pdata[i];
        const char *w = item_str(r->items, 1);
        Item       *v;
        /* * STATUS nombre (UNSEEN 3) */
        if (!w || g_ascii_strcasecmp(w, "STATUS") || r->items->len < 4)
            continue;
        v = fetch_value(r->items->pdata[3], "UNSEEN");
        if (v && v->str)
            *unseen = strtoul(v->str, NULL, 10);
    }
    g_ptr_array_free(u, TRUE);
    return TRUE;
}

gboolean
imap_store_seen(ImapConn *c, guint32 uid, gboolean seen, GError **err)
{
    return command(c, NULL, err, "UID STORE %u %cFLAGS.SILENT (\\Seen)", uid,
                   seen ? '+' : '-');
}

/* ====================================================================
 * Marcas, mover, borrar y agregar mensajes
 * ==================================================================== */

/* uidset: "12" o "3,5,9" (lista de UIDs separados por coma) */
gboolean
imap_store_flags(ImapConn *c, const char *uidset, const char *flags, gboolean on,
                 GError **err)
{
    return command(c, NULL, err, "UID STORE %s %cFLAGS.SILENT (%s)", uidset,
                   on ? '+' : '-', flags);
}

/* Borra de verdad los mensajes ya marcados \Deleted. Con UIDPLUS solo
 * esos; sin él, EXPUNGE borra todos los marcados de la carpeta. */
static gboolean
expunge_uids(ImapConn *c, const char *uidset, GError **err)
{
    if (has_cap(c, "UIDPLUS"))
        return command(c, NULL, err, "UID EXPUNGE %s", uidset);
    return command(c, NULL, err, "EXPUNGE");
}

gboolean
imap_move(ImapConn *c, const char *uidset, const char *dest, GError **err)
{
    char    *q = quote_mailbox(dest);
    gboolean ok;

    if (has_cap(c, "MOVE")) {
        ok = command(c, NULL, err, "UID MOVE %s %s", uidset, q);
    } else {
        ok = command(c, NULL, err, "UID COPY %s %s", uidset, q) &&
             imap_store_flags(c, uidset, "\\Deleted", TRUE, err) &&
             expunge_uids(c, uidset, err);
    }
    g_free(q);
    return ok;
}

void
imap_set_progress(ImapConn *c, ImapProgressFunc f, gpointer data, const char *label, guint total)
{
    c->prog = f;
    c->prog_data = data;
    g_free(c->prog_label);
    c->prog_label = g_strdup(label);
    c->prog_total = total;
    c->prog_count = 0;
}

/* Cuota de la casilla (RFC 2087), en KiB. FALSE si el servidor no la
 * informa. */
gboolean
imap_quota(ImapConn *c, guint64 *used, guint64 *limit)
{
    GPtrArray *u = NULL;
    gboolean   found = FALSE;
    guint      i, j;

    if (!has_cap(c, "QUOTA") || !command(c, &u, NULL, "GETQUOTAROOT INBOX"))
        goto out;
    /* * QUOTA "raíz" (STORAGE usado límite [MESSAGE n m]) */
    for (i = 0; u && i < u->len && !found; i++) {
        Response *r = u->pdata[i];
        Item     *l;
        if (r->items->len < 4 || g_ascii_strcasecmp(item_str(r->items, 1) ? item_str(r->items, 1) : "", "QUOTA"))
            continue;
        l = r->items->pdata[3];
        if (l->type != IT_LIST)
            continue;
        for (j = 0; j + 2 < l->list->len; j += 3) {
            const char *name = item_str(l->list, j);
            if (name && !g_ascii_strcasecmp(name, "STORAGE")) {
                *used = g_ascii_strtoull(item_str(l->list, j + 1) ? item_str(l->list, j + 1) : "0", NULL, 10);
                *limit = g_ascii_strtoull(item_str(l->list, j + 2) ? item_str(l->list, j + 2) : "0", NULL, 10);
                found = *limit > 0;
                break;
            }
        }
    }
out:
    if (u)
        g_ptr_array_free(u, TRUE);
    return found;
}

/* UTF-8 -> UTF-7 modificado de IMAP (RFC 3501 5.1.3): lo imprimible
 * va tal cual («&» como «&-»); lo demás, UTF-16 en base64 con «,» en
 * lugar de «/», entre «&» y «-». */
char *
imap_utf8_to_mutf7(const char *s)
{
    static const char b64[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+,";
    GString    *g = g_string_new(NULL);
    const char *p = s;

    while (*p) {
        gunichar ch = g_utf8_get_char_validated(p, -1);
        if (ch == (gunichar) -1 || ch == (gunichar) -2)
            break;
        if (ch >= 0x20 && ch < 0x7f) {
            if (ch == '&')
                g_string_append(g, "&-");
            else
                g_string_append_c(g, (char) ch);
            p = g_utf8_next_char(p);
            continue;
        }
        /* tramo de caracteres no imprimibles en ASCII */
        {
            guint32 acc = 0;
            int     bits = 0;
            g_string_append_c(g, '&');
            while (*p) {
                gunichar  u = g_utf8_get_char_validated(p, -1);
                gunichar2 units[2];
                int       n, k;
                if (u == (gunichar) -1 || u == (gunichar) -2 || (u >= 0x20 && u < 0x7f))
                    break;
                if (u >= 0x10000) {
                    units[0] = 0xD800 + ((u - 0x10000) >> 10);
                    units[1] = 0xDC00 + ((u - 0x10000) & 0x3FF);
                    n = 2;
                } else {
                    units[0] = (gunichar2) u;
                    n = 1;
                }
                for (k = 0; k < n; k++) {
                    acc = (acc << 16) | units[k];
                    bits += 16;
                    while (bits >= 6) {
                        bits -= 6;
                        g_string_append_c(g, b64[(acc >> bits) & 0x3F]);
                    }
                }
                p = g_utf8_next_char(p);
            }
            if (bits > 0)
                g_string_append_c(g, b64[(acc << (6 - bits)) & 0x3F]);
            g_string_append_c(g, '-');
        }
    }
    return g_string_free(g, FALSE);
}

gboolean
imap_create(ImapConn *c, const char *raw, GError **err)
{
    char    *q = quote_mailbox(raw);
    gboolean ok = command(c, NULL, err, "CREATE %s", q);
    if (ok)   /* sin suscribirla, algunos clientes no la ven; no es grave si falla */
        command(c, NULL, NULL, "SUBSCRIBE %s", q);
    g_free(q);
    return ok;
}

gboolean
imap_delete_mailbox(ImapConn *c, const char *raw, GError **err)
{
    char    *q = quote_mailbox(raw);
    gboolean ok;
    command(c, NULL, NULL, "UNSUBSCRIBE %s", q);
    ok = command(c, NULL, err, "DELETE %s", q);
    g_free(q);
    return ok;
}

gboolean
imap_rename(ImapConn *c, const char *from, const char *to, GError **err)
{
    char    *a = quote_mailbox(from), *b = quote_mailbox(to);
    gboolean ok = command(c, NULL, err, "RENAME %s %s", a, b);
    if (ok) {
        command(c, NULL, NULL, "UNSUBSCRIBE %s", a);
        command(c, NULL, NULL, "SUBSCRIBE %s", b);
    }
    g_free(a);
    g_free(b);
    return ok;
}

gboolean
imap_copy(ImapConn *c, const char *uidset, const char *dest, GError **err)
{
    char    *q = quote_mailbox(dest);
    gboolean ok = command(c, NULL, err, "UID COPY %s %s", uidset, q);
    g_free(q);
    return ok;
}

gboolean
imap_delete(ImapConn *c, const char *uidset, GError **err)
{
    return imap_store_flags(c, uidset, "\\Deleted", TRUE, err) &&
           expunge_uids(c, uidset, err);
}

gboolean
imap_append(ImapConn *c, const char *mailbox, const char *flags, GBytes *data,
            GError **err)
{
    gsize       len;
    const char *buf = g_bytes_get_data(data, &len);
    char       *q = quote_mailbox(mailbox);
    char       *tag = g_strdup_printf("p%u", ++c->tag);
    char       *line = g_strdup_printf("%s APPEND %s (%s) {%" G_GSIZE_FORMAT "}\r\n",
                                       tag, q, flags ? flags : "", len);
    gboolean    ok = FALSE;
    Response   *r;

    g_free(q);
    if (!send_raw(c, line, strlen(line), err))
        goto out;
    /* el servidor contesta «+ listo» antes de recibir el mensaje */
    r = read_response(c, err);
    if (!r)
        goto out;
    if (g_strcmp0(item_str(r->items, 0), "+") != 0) {
        char *t = status_text(r);
        g_set_error(err, IMAP_ERROR, IMAP_ERROR_NO, "%s", t);
        g_free(t);
        response_free(r);
        goto out;
    }
    response_free(r);
    c->literal = TRUE;
    ok = send_raw(c, buf, len, err);
    c->literal = FALSE;
    if (!ok || !send_raw(c, "\r\n", 2, err)) {
        ok = FALSE;
        goto out;
    }
    ok = FALSE;   /* lo decide la respuesta etiquetada */
    for (;;) {
        const char *st;
        if (!(r = read_response(c, err)))
            goto out;
        if (g_strcmp0(item_str(r->items, 0), tag) == 0) {
            st = item_str(r->items, 1);
            ok = st && !g_ascii_strcasecmp(st, "OK");
            if (!ok) {
                char *t = status_text(r);
                g_set_error(err, IMAP_ERROR, IMAP_ERROR_NO, "%s", t);
                g_free(t);
            }
            response_free(r);
            break;
        }
        response_free(r);
    }
out:
    g_free(line);
    g_free(tag);
    return ok;
}

/* UIDs de los mensajes con ese encabezado y valor: "3,5" (vacío si no hay) */
char *
imap_search_header(ImapConn *c, const char *header, const char *value, GError **err)
{
    GPtrArray *u = NULL;
    GString   *out;
    char      *qv = quote(value);
    guint      i, k;

    if (!command(c, &u, err, "UID SEARCH HEADER %s %s", header, qv)) {
        g_free(qv);
        return NULL;
    }
    g_free(qv);
    out = g_string_new(NULL);
    for (i = 0; i < u->len; i++) {
        Response *r = u->pdata[i];
        if (g_ascii_strcasecmp(item_str(r->items, 1) ? item_str(r->items, 1) : "", "SEARCH"))
            continue;
        for (k = 2; k < r->items->len; k++)
            g_string_append_printf(out, "%s%s", out->len ? "," : "", item_str(r->items, k));
    }
    g_ptr_array_free(u, TRUE);
    return g_string_free(out, FALSE);
}

/* Busca 'text' en el cuerpo de los mensajes de la carpeta seleccionada
 * (lo hace el servidor). Devuelve los UIDs "3,5,9" ("" si ninguno). */
char *
imap_search_body(ImapConn *c, const char *text, GError **err)
{
    gboolean    ascii = TRUE;
    const char *p;
    GPtrArray  *u = NULL;
    GString    *out;
    guint       i, k;

    for (p = text; *p; p++)
        if ((guchar) *p >= 0x80 || *p == '"' || *p == '\\' || *p == '\r' || *p == '\n')
            ascii = FALSE;
    if (ascii) {
        if (!command(c, &u, err, "UID SEARCH BODY \"%s\"", text))
            return NULL;
    } else {
        /* texto con acentos: CHARSET UTF-8 y el texto como literal */
        char     *tag = g_strdup_printf("p%u", ++c->tag);
        char     *line = g_strdup_printf("%s UID SEARCH CHARSET UTF-8 BODY {%" G_GSIZE_FORMAT
                                         "}\r\n", tag, strlen(text));
        Response *r;
        gboolean  ok = FALSE;

        u = g_ptr_array_new_with_free_func((GDestroyNotify) response_free);
        if (send_raw(c, line, strlen(line), err) && (r = read_response(c, err))) {
            gboolean cont = g_strcmp0(item_str(r->items, 0), "+") == 0;
            if (!cont) {
                char *t = status_text(r);
                g_set_error(err, IMAP_ERROR, IMAP_ERROR_NO, "%s", t);
                g_free(t);
            }
            response_free(r);
            gboolean sent;
            c->literal = TRUE;
            sent = cont && send_raw(c, text, strlen(text), err);
            c->literal = FALSE;
            if (sent && send_raw(c, "\r\n", 2, err)) {
                while ((r = read_response(c, err))) {
                    if (g_strcmp0(item_str(r->items, 0), tag) == 0) {
                        const char *st = item_str(r->items, 1);
                        ok = st && !g_ascii_strcasecmp(st, "OK");
                        if (!ok) {
                            char *t = status_text(r);
                            g_set_error(err, IMAP_ERROR, IMAP_ERROR_NO, "%s", t);
                            g_free(t);
                        }
                        response_free(r);
                        break;
                    }
                    g_ptr_array_add(u, r);
                }
            }
        }
        g_free(line);
        g_free(tag);
        if (!ok) {
            g_ptr_array_free(u, TRUE);
            return NULL;
        }
    }
    out = g_string_new(NULL);
    for (i = 0; i < u->len; i++) {
        Response *r = u->pdata[i];
        if (g_ascii_strcasecmp(item_str(r->items, 1) ? item_str(r->items, 1) : "", "SEARCH"))
            continue;
        for (k = 2; k < r->items->len; k++)
            g_string_append_printf(out, "%s%s", out->len ? "," : "", item_str(r->items, k));
    }
    g_ptr_array_free(u, TRUE);
    return g_string_free(out, FALSE);
}
