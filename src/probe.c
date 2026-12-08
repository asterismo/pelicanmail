/* probe.c - detección de servidores de correo de un dominio
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#include <string.h>
#include "probe.h"
#include "i18n.h"

#define CONNECT_TIMEOUT 5   /* segundos por intento */
#define TOTAL_TIMEOUT   9   /* segundos para toda la búsqueda */

typedef struct {
    int            pending;
    gboolean       finished;
    GPtrArray     *cands;        /* ProbeCand*, dueño */
    GHashTable    *by_key;       /* "s|host:puerto" -> ProbeCand* */
    GCancellable  *cancel;       /* interno */
    GCancellable  *user_cancel;
    gulong         user_cancel_id;
    guint          timeout_id;
    char          *domain;
    ProbeDoneFunc  done;
    gpointer       data;
} Job;

typedef struct {
    Job       *job;
    ProbeCand *cand;
} ConnCtx;

typedef struct {
    Job            *job;
    gboolean        smtp;
    AccountProto    proto;
    AccountSecurity sec;
    int             prio;
} SrvCtx;

const char *
probe_sec_name(AccountSecurity s)
{
    return s == SEC_SSL ? "SSL/TLS" : s == SEC_STARTTLS ? "STARTTLS" : _("unencrypted");
}

static void
cand_free(ProbeCand *c)
{
    g_free(c->host);
    g_free(c);
}

static void
job_free(Job *job)
{
    if (job->user_cancel) {
        g_cancellable_disconnect(job->user_cancel, job->user_cancel_id);
        g_object_unref(job->user_cancel);
    }
    g_object_unref(job->cancel);
    g_hash_table_destroy(job->by_key);
    g_ptr_array_free(job->cands, TRUE);
    g_free(job->domain);
    g_free(job);
}

static gint
by_prio(gconstpointer a, gconstpointer b)
{
    const ProbeCand *x = *(ProbeCand * const *) a, *y = *(ProbeCand * const *) b;
    return x->prio - y->prio;
}

static void
job_finish(Job *job)
{
    GPtrArray *in, *out;
    guint      i;

    if (job->finished)
        return;
    job->finished = TRUE;
    if (job->timeout_id) {
        g_source_remove(job->timeout_id);
        job->timeout_id = 0;
    }
    g_cancellable_cancel(job->cancel);   /* corta lo que quede pendiente */

    if (!job->user_cancel || !g_cancellable_is_cancelled(job->user_cancel)) {
        in = g_ptr_array_new();
        out = g_ptr_array_new();
        for (i = 0; i < job->cands->len; i++) {
            ProbeCand *c = job->cands->pdata[i];
            if (c->ok)
                g_ptr_array_add(c->smtp ? out : in, c);
        }
        g_ptr_array_sort(in, by_prio);
        g_ptr_array_sort(out, by_prio);
        job->done(in, out, job->data);
        g_ptr_array_free(in, TRUE);
        g_ptr_array_free(out, TRUE);
    }
}

static void
job_dec(Job *job)
{
    if (--job->pending == 0) {
        job_finish(job);
        job_free(job);
    }
}

static gboolean
on_total_timeout(gpointer data)
{
    Job *job = data;
    job->timeout_id = 0;
    job_finish(job);   /* los intentos cancelados irán bajando pending */
    return FALSE;
}

static void
on_user_cancel(GCancellable *c, gpointer data)
{
    g_cancellable_cancel(((Job *) data)->cancel);
}

static void
connect_cb(GObject *src, GAsyncResult *res, gpointer data)
{
    ConnCtx           *ctx = data;
    GSocketConnection *conn;

    conn = g_socket_client_connect_to_host_finish(G_SOCKET_CLIENT(src), res, NULL);
    if (conn) {
        ctx->cand->ok = TRUE;
        g_io_stream_close(G_IO_STREAM(conn), NULL, NULL);
        g_object_unref(conn);
    }
    g_object_unref(src);
    job_dec(ctx->job);
    g_free(ctx);
}

static void
add_cand(Job *job, const char *host, int port, AccountSecurity sec, gboolean smtp,
         AccountProto proto, int prio, gboolean from_srv)
{
    char          *key = g_strdup_printf("%c|%s:%d", smtp ? 's' : 'r', host, port);
    ProbeCand     *c = g_hash_table_lookup(job->by_key, key);
    GSocketClient *client;
    ConnCtx       *ctx;

    if (c) {   /* ya se está probando: quedarse con la prioridad mejor */
        if (prio < c->prio) {
            c->prio = prio;
            c->from_srv = c->from_srv || from_srv;
        }
        g_free(key);
        return;
    }
    if (job->finished) {
        g_free(key);
        return;
    }
    c = g_new0(ProbeCand, 1);
    c->host = g_ascii_strdown(host, -1);
    c->port = port;
    c->sec = sec;
    c->smtp = smtp;
    c->proto = proto;
    c->prio = prio;
    c->from_srv = from_srv;
    g_ptr_array_add(job->cands, c);
    g_hash_table_insert(job->by_key, key, c);

    client = g_socket_client_new();
    g_socket_client_set_timeout(client, CONNECT_TIMEOUT);
    ctx = g_new0(ConnCtx, 1);
    ctx->job = job;
    ctx->cand = c;
    job->pending++;
    g_socket_client_connect_to_host_async(client, c->host, port, job->cancel,
                                          connect_cb, ctx);
}

static void
srv_cb(GObject *src, GAsyncResult *res, gpointer data)
{
    SrvCtx *ctx = data;
    GList  *targets, *l;
    int     i = 0;

    targets = g_resolver_lookup_service_finish(G_RESOLVER(src), res, NULL);
    for (l = targets; l; l = l->next, i++) {
        GSrvTarget *t = l->data;
        const char *h = g_srv_target_get_hostname(t);
        /* "." significa «este servicio no existe» (RFC 2782) */
        if (h && *h && strcmp(h, ".") != 0)
            add_cand(ctx->job, h, g_srv_target_get_port(t), ctx->sec, ctx->smtp,
                     ctx->proto, ctx->prio + i, TRUE);
    }
    g_resolver_free_targets(targets);
    job_dec(ctx->job);
    g_free(ctx);
}

static void
add_srv(Job *job, GResolver *r, const char *service, gboolean smtp,
        AccountProto proto, AccountSecurity sec, int prio)
{
    SrvCtx *ctx = g_new0(SrvCtx, 1);
    ctx->job = job;
    ctx->smtp = smtp;
    ctx->proto = proto;
    ctx->sec = sec;
    ctx->prio = prio;
    job->pending++;
    g_resolver_lookup_service_async(r, service, "tcp", job->domain, job->cancel,
                                    srv_cb, ctx);
}

void
probe_domain(const char *domain, GCancellable *cancel, ProbeDoneFunc done, gpointer data)
{
    Job       *job = g_new0(Job, 1);
    GResolver *r = g_resolver_get_default();
    const char *D = domain;
    char       *h;

    job->cands = g_ptr_array_new_with_free_func((GDestroyNotify) cand_free);
    job->by_key = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    job->cancel = g_cancellable_new();
    job->domain = g_ascii_strdown(domain, -1);
    job->done = done;
    job->data = data;
    if (cancel) {
        job->user_cancel = g_object_ref(cancel);
        job->user_cancel_id = g_cancellable_connect(cancel, G_CALLBACK(on_user_cancel),
                                                    job, NULL);
    }
    job->pending = 1;   /* evita terminar mientras se encolan los intentos */

    /* 1. lo que el dominio anuncia por DNS (RFC 6186 y RFC 8314) */
    add_srv(job, r, "imaps", FALSE, PROTO_IMAP, SEC_SSL, 0);
    add_srv(job, r, "imap", FALSE, PROTO_IMAP, SEC_STARTTLS, 10);
    add_srv(job, r, "pop3s", FALSE, PROTO_POP3, SEC_SSL, 20);
    add_srv(job, r, "submission", TRUE, 0, SEC_STARTTLS, 0);
    add_srv(job, r, "submissions", TRUE, 0, SEC_SSL, 5);

    /* 2. nombres típicos en puertos típicos */
#define TRY(fmt, port, sec, smtp, proto, prio) \
    h = g_strdup_printf(fmt, D); add_cand(job, h, port, sec, smtp, proto, prio, FALSE); g_free(h)
    TRY("imap.%s", 993, SEC_SSL, FALSE, PROTO_IMAP, 40);
    TRY("mail.%s", 993, SEC_SSL, FALSE, PROTO_IMAP, 41);
    TRY("%s",      993, SEC_SSL, FALSE, PROTO_IMAP, 42);
    TRY("imap.%s", 143, SEC_STARTTLS, FALSE, PROTO_IMAP, 50);
    TRY("mail.%s", 143, SEC_STARTTLS, FALSE, PROTO_IMAP, 51);
    TRY("pop.%s",  995, SEC_SSL, FALSE, PROTO_POP3, 60);
    TRY("pop3.%s", 995, SEC_SSL, FALSE, PROTO_POP3, 61);
    TRY("mail.%s", 995, SEC_SSL, FALSE, PROTO_POP3, 62);
    TRY("smtp.%s", 587, SEC_STARTTLS, TRUE, 0, 40);
    TRY("mail.%s", 587, SEC_STARTTLS, TRUE, 0, 41);
    TRY("%s",      587, SEC_STARTTLS, TRUE, 0, 42);
    TRY("smtp.%s", 465, SEC_SSL, TRUE, 0, 45);
    TRY("mail.%s", 465, SEC_SSL, TRUE, 0, 46);
#undef TRY

    g_object_unref(r);
    job->timeout_id = g_timeout_add_seconds(TOTAL_TIMEOUT, on_total_timeout, job);
    job_dec(job);       /* suelta la reserva inicial */
}

/* ---------- prueba puntual ---------- */

typedef struct {
    ProbeOneFunc  done;
    gpointer      data;
    GCancellable *cancel;
} OneCtx;

static void
one_cb(GObject *src, GAsyncResult *res, gpointer data)
{
    OneCtx            *ctx = data;
    GError            *err = NULL;
    GSocketConnection *conn;

    conn = g_socket_client_connect_to_host_finish(G_SOCKET_CLIENT(src), res, &err);
    /* si se canceló (p. ej. se cerró el diálogo) no se avisa a nadie */
    gboolean alive = !(ctx->cancel && g_cancellable_is_cancelled(ctx->cancel));
    if (conn) {
        g_io_stream_close(G_IO_STREAM(conn), NULL, NULL);
        g_object_unref(conn);
        if (alive)
            ctx->done(TRUE, NULL, ctx->data);
    } else if (alive) {
        ctx->done(FALSE, err->message, ctx->data);
    }
    g_clear_error(&err);
    if (ctx->cancel)
        g_object_unref(ctx->cancel);
    g_object_unref(src);
    g_free(ctx);
}

void
probe_one(const char *host, int port, GCancellable *cancel, ProbeOneFunc done, gpointer data)
{
    GSocketClient *client = g_socket_client_new();
    OneCtx        *ctx = g_new0(OneCtx, 1);

    ctx->done = done;
    ctx->data = data;
    ctx->cancel = cancel ? g_object_ref(cancel) : NULL;
    g_socket_client_set_timeout(client, CONNECT_TIMEOUT);
    g_socket_client_connect_to_host_async(client, host, port, cancel, one_cb, ctx);
}
