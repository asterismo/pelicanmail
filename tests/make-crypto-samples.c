/* make-crypto-samples.c - correos firmados y cifrados de prueba
 *
 * Usa tu propia clave GnuPG para firmar y cifrar, así podés probar el
 * descifrado y la verificación de PelicanMail con mensajes reales.
 *
 * Uso: tests/make-crypto-samples DESTINO CLAVE
 *      CLAVE = tu dirección o el ID de tu clave (debe tener la privada)
 *
 * Genera en DESTINO (una carpeta Maildir "PGP"):
 *   1. PGP/MIME firmado                       → barra verde (tu clave)
 *   2. PGP/MIME cifrado y firmado, con adjunto → verde + candado
 *   3. PGP/MIME solo cifrado                  → azul
 *   4. PGP inline firmado                     → verde
 *   5. PGP inline cifrado                     → azul
 *   6. PGP/MIME firmado y después ALTERADO    → barra roja
 *
 * PelicanMail - GPLv3 o posterior */
#include <fcntl.h>
#include <string.h>
#include <glib/gstdio.h>
#include <gmime/gmime.h>

static const char *dest, *key;
static int         n_ok;

static GMimeMessage *
new_message(const char *subject, int n)
{
    GMimeMessage *m = g_mime_message_new(TRUE);
    GDateTime    *dt = g_date_time_new_from_unix_utc(1796000000 + n * 3600);
    char         *id = g_strdup_printf("pgp-%d@ejemplo.uy", n);

    g_mime_message_add_mailbox(m, GMIME_ADDRESS_TYPE_FROM, NULL, key);
    g_mime_message_add_mailbox(m, GMIME_ADDRESS_TYPE_TO, NULL, key);
    g_mime_message_set_subject(m, subject, "utf-8");
    g_mime_message_set_date(m, dt);
    g_mime_message_set_message_id(m, id);
    g_date_time_unref(dt);
    g_free(id);
    return m;
}

static GMimeTextPart *
text_part(const char *text)
{
    GMimeTextPart *t = g_mime_text_part_new_with_subtype("plain");
    g_mime_text_part_set_text(t, text);
    return t;
}

static GMimePart *
attachment(const char *type, const char *subtype, const char *name,
           const void *data, gsize len)
{
    GMimePart        *p = g_mime_part_new_with_type(type, subtype);
    GMimeStream      *s = g_mime_stream_mem_new_with_buffer(data, len);
    GMimeDataWrapper *dw = g_mime_data_wrapper_new_with_stream(s, GMIME_CONTENT_ENCODING_DEFAULT);

    g_mime_part_set_content(p, dw);
    g_mime_part_set_filename(p, name);
    g_mime_part_set_content_encoding(p, GMIME_CONTENT_ENCODING_BASE64);
    g_object_unref(dw);
    g_object_unref(s);
    return p;
}

static void
save(GMimeMessage *m, const char *name)
{
    char        *path = g_build_filename(dest, "PGP", "cur", name, NULL);
    GError      *err = NULL;
    GMimeStream *out = g_mime_stream_fs_open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644, &err);

    if (!out) {
        g_printerr("No se pudo escribir %s: %s\n", path, err->message);
        g_clear_error(&err);
    } else {
        g_mime_object_write_to_stream(GMIME_OBJECT(m), NULL, out);
        g_mime_stream_flush(out);
        g_object_unref(out);
        n_ok++;
    }
    g_object_unref(m);
    g_free(path);
}

static gboolean
check(gboolean ok, GError **err, const char *what)
{
    if (!ok) {
        g_printerr("%s: %s\n", what, err && *err ? (*err)->message : "error");
        g_clear_error(err);
    }
    return ok;
}

int
main(int argc, char **argv)
{
    GMimeCryptoContext *ctx;
    GPtrArray          *rcpts;
    GError             *err = NULL;
    const char         *sub[] = { "cur", "new", "tmp" };
    int                 i;

    if (argc != 3) {
        g_printerr("Uso: %s DESTINO CLAVE\n"
                   "  CLAVE: tu dirección o ID de clave GnuPG (con clave privada)\n",
                   argv[0]);
        return 1;
    }
    dest = argv[1];
    key = argv[2];
    g_mime_init();

    for (i = 0; i < 3; i++) {
        char *d = g_build_filename(dest, "PGP", sub[i], NULL);
        g_mkdir_with_parents(d, 0755);
        g_free(d);
    }

    ctx = g_mime_crypto_context_new("application/pgp-signature");
    if (!ctx) {
        g_printerr("GMime no tiene soporte de OpenPGP (¿compilado sin GPGME?)\n");
        return 1;
    }
    rcpts = g_ptr_array_new();
    g_ptr_array_add(rcpts, (gpointer) key);

    /* 1. PGP/MIME firmado */
    {
        GMimeMessage         *m = new_message("Firmado con PGP/MIME", 1);
        GMimeTextPart        *t = text_part("Este mensaje está firmado con PGP/MIME.\n"
                                            "Si nadie lo tocó, la barra se ve verde.\n");
        GMimeMultipartSigned *s = g_mime_multipart_signed_sign(ctx, GMIME_OBJECT(t), key, &err);
        if (check(s != NULL, &err, "Firmar (1)")) {
            g_mime_message_set_mime_part(m, GMIME_OBJECT(s));
            g_object_unref(s);
            save(m, "1.eml:2,S");
        } else {
            g_object_unref(m);
        }
        g_object_unref(t);
    }

    /* 2. PGP/MIME cifrado y firmado, con un adjunto */
    {
        static const char csv[] = "objeto,magnitud\nKappa Crucis,4.2\nOmega Centauri,3.9\n";
        GMimeMessage            *m = new_message("Cifrado y firmado, con adjunto", 2);
        GMimeMultipart          *mix = g_mime_multipart_new_with_subtype("mixed");
        GMimeTextPart           *t = text_part("Mensaje secreto con un adjunto.\n"
                                               "Solo vos podés leerlo.\n");
        GMimePart               *a = attachment("text", "csv", "objetos.csv", csv, strlen(csv));
        GMimeMultipartEncrypted *e;

        g_mime_multipart_add(mix, GMIME_OBJECT(t));
        g_mime_multipart_add(mix, GMIME_OBJECT(a));
        e = g_mime_multipart_encrypted_encrypt(ctx, GMIME_OBJECT(mix), TRUE, key,
                                               GMIME_ENCRYPT_ALWAYS_TRUST, rcpts, &err);
        if (check(e != NULL, &err, "Cifrar (2)")) {
            g_mime_message_set_mime_part(m, GMIME_OBJECT(e));
            g_object_unref(e);
            save(m, "2.eml:2,S");
        } else {
            g_object_unref(m);
        }
        g_object_unref(t); g_object_unref(a); g_object_unref(mix);
    }

    /* 3. PGP/MIME solo cifrado */
    {
        GMimeMessage            *m = new_message("Solo cifrado", 3);
        GMimeTextPart           *t = text_part("Cifrado pero sin firma.\n");
        GMimeMultipartEncrypted *e = g_mime_multipart_encrypted_encrypt(ctx, GMIME_OBJECT(t),
                                         FALSE, NULL, GMIME_ENCRYPT_ALWAYS_TRUST, rcpts, &err);
        if (check(e != NULL, &err, "Cifrar (3)")) {
            g_mime_message_set_mime_part(m, GMIME_OBJECT(e));
            g_object_unref(e);
            save(m, "3.eml:2,S");
        } else {
            g_object_unref(m);
        }
        g_object_unref(t);
    }

    /* 4. PGP inline firmado */
    {
        GMimeMessage  *m = new_message("Firmado inline", 4);
        GMimeTextPart *t = text_part("Firma inline: el texto queda legible en cualquier "
                                     "cliente.\n");
        if (check(g_mime_part_openpgp_sign(GMIME_PART(t), key, &err), &err, "Firmar (4)")) {
            g_mime_message_set_mime_part(m, GMIME_OBJECT(t));
            save(m, "4.eml:2,S");
        } else {
            g_object_unref(m);
        }
        g_object_unref(t);
    }

    /* 5. PGP inline cifrado */
    {
        GMimeMessage  *m = new_message("Cifrado inline", 5);
        GMimeTextPart *t = text_part("Cifrado inline: como lo mandan algunos clientes "
                                     "viejos.\n");
        if (check(g_mime_part_openpgp_encrypt(GMIME_PART(t), FALSE, NULL,
                                              GMIME_ENCRYPT_ALWAYS_TRUST, rcpts, &err),
                  &err, "Cifrar (5)")) {
            g_mime_message_set_mime_part(m, GMIME_OBJECT(t));
            save(m, "5.eml:2,S");
        } else {
            g_object_unref(m);
        }
        g_object_unref(t);
    }

    /* 6. Firmado y después alterado: la firma tiene que dar inválida */
    {
        GMimeMessage         *m = new_message("Firmado y ALTERADO", 6);
        GMimeTextPart        *t = text_part("Te transfiero 100 pesos.\n");
        GMimeMultipartSigned *s = g_mime_multipart_signed_sign(ctx, GMIME_OBJECT(t), key, &err);
        if (check(s != NULL, &err, "Firmar (6)")) {
            /* alguien cambia el texto en el camino */
            GMimeObject *content = g_mime_multipart_get_part(GMIME_MULTIPART(s),
                                                             GMIME_MULTIPART_SIGNED_CONTENT);
            g_mime_text_part_set_text(GMIME_TEXT_PART(content), "Te transfiero 100000 pesos.\n");
            g_mime_message_set_mime_part(m, GMIME_OBJECT(s));
            g_object_unref(s);
            save(m, "6.eml:2,S");
        } else {
            g_object_unref(m);
        }
        g_object_unref(t);
    }

    g_ptr_array_free(rcpts, TRUE);
    g_object_unref(ctx);
    g_print("%d mensajes de prueba en %s/PGP\n", n_ok, dest);
    g_mime_shutdown();
    return n_ok == 6 ? 0 : 1;
}
