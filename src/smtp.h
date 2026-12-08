/* smtp.h - envío de correo por SMTP (síncrono: usar en un hilo)
 *
 * TLS directo (465) o STARTTLS (587), con la misma verificación de
 * certificados que IMAP. Autenticación PLAIN o LOGIN.
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#ifndef PELICANMAIL_SMTP_H
#define PELICANMAIL_SMTP_H

#include <gio/gio.h>
#include "account.h"

#define SMTP_ERROR (smtp_error_quark())
GQuark smtp_error_quark(void);

typedef enum {
    SMTP_ERROR_PROTOCOL,     /* respuesta inesperada o conexión cortada */
    SMTP_ERROR_AUTH,         /* usuario o contraseña rechazados */
    SMTP_ERROR_REJECTED,     /* el servidor rechazó remitente, destinatario o mensaje */
    SMTP_ERROR_NO_TLS        /* no ofrece cifrado */
} SmtpError;

typedef struct {
    const char      *host;
    int              port;
    AccountSecurity  sec;
    const char      *trusted_fpr;   /* certificado aceptado a mano, o NULL */
    const char      *user;          /* NULL: sin autenticación */
    const char      *pass;
} SmtpServer;

/* Envía 'msg' (con fines de línea CRLF) de 'from' a 'rcpts' (char*).
 * Un certificado no confiable da IMAP_ERROR_CERT y deja la huella y la
 * descripción en cert_fpr y cert_info.
 * *used_sec: la seguridad que funcionó (puede corregir puerto/seguridad). */
gboolean smtp_send(const SmtpServer *srv, const char *from, GPtrArray *rcpts,
                   GBytes *msg, GCancellable *cancel, char **cert_fpr, char **cert_info,
                   AccountSecurity *used_sec, GError **err);

#endif
