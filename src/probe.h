/* probe.h - detección de servidores de correo de un dominio
 *
 * Busca registros SRV (RFC 6186: _imaps, _imap, _pop3s, _submission...)
 * y prueba los nombres típicos (imap., mail., pop., smtp., el dominio)
 * en los puertos habituales. Todo es asíncrono: la interfaz no se traba.
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#ifndef PELICANMAIL_PROBE_H
#define PELICANMAIL_PROBE_H

#include <gio/gio.h>
#include "account.h"

typedef struct {
    char            *host;
    int              port;
    AccountSecurity  sec;
    gboolean         smtp;
    AccountProto     proto;     /* solo entrada */
    int              prio;      /* menor = preferido */
    gboolean         from_srv;  /* lo anunció el dominio por DNS */
    gboolean         ok;        /* respondió */
} ProbeCand;

/* found_in / found_smtp: ProbeCand* que respondieron, del preferido al
 * menos preferido. Se liberan al volver del callback. */
typedef void (*ProbeDoneFunc)(GPtrArray *found_in, GPtrArray *found_smtp,
                              gpointer data);

/* Detecta servidores de 'domain'. Cancelable con 'cancel'. */
void probe_domain(const char *domain, GCancellable *cancel,
                  ProbeDoneFunc done, gpointer data);

/* Prueba un servidor puntual. ok = respondió en el puerto. */
typedef void (*ProbeOneFunc)(gboolean ok, const char *error, gpointer data);
void probe_one(const char *host, int port, GCancellable *cancel,
               ProbeOneFunc done, gpointer data);

const char *probe_sec_name(AccountSecurity s);

#endif
