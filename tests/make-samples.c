/* make-samples.c - genera correos de prueba para PelicanMail
 *
 * Crea en DESTINO (por defecto tests/samples) una carpeta Maildir
 * "Entrada" y una carpeta "Archivo" con archivos .eml que cubren:
 * asuntos con emojis (RFC 2047), adjuntos, HTML, PGP inline y PGP/MIME,
 * ISO-8859-1 y multipart/alternative.
 *
 * Uso: tests/make-samples [DESTINO]
 *
 * PelicanMail - GPLv3 o posterior */
#include <string.h>
#include <glib.h>
#include <glib/gstdio.h>

#define T0 1796000000   /* fecha base (epoch UTC) */

static const char *dest;

/* PNG de 8x8 píxeles naranja, válido */
static const char tiny_png_b64[] =
    "iVBORw0KGgoAAAANSUhEUgAAAAgAAAAICAIAAABLbSncAAAAEUlEQVR42mP4P18GK2IYWhIAZg1ugcjLOkwAAAAASUVORK5CYII=";

static const char tiny_pdf[] =
    "%PDF-1.4\n1 0 obj<</Type/Catalog/Pages 2 0 R>>endobj\n"
    "2 0 obj<</Type/Pages/Kids[3 0 R]/Count 1>>endobj\n"
    "3 0 obj<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 200]>>endobj\n"
    "trailer<</Root 1 0 R>>\n%%EOF\n";

/* ---------- utilidades ---------- */

/* Fecha RFC 5322, siempre en inglés (no depende del locale) */
static char *
rfc_date(int n)
{
    static const char *days[] = { "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun" };
    static const char *mons[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                  "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    GDateTime *dt = g_date_time_new_from_unix_utc((gint64) T0 + n * 3600);
    char *s = g_strdup_printf("%s, %02d %s %d %02d:%02d:%02d +0000",
                              days[g_date_time_get_day_of_week(dt) - 1],
                              g_date_time_get_day_of_month(dt),
                              mons[g_date_time_get_month(dt) - 1],
                              g_date_time_get_year(dt),
                              g_date_time_get_hour(dt),
                              g_date_time_get_minute(dt),
                              g_date_time_get_second(dt));
    g_date_time_unref(dt);
    return s;
}

/* Codifica un texto UTF-8 como palabra RFC 2047 en base64 */
static char *
encode_word(const char *utf8)
{
    char *b64 = g_base64_encode((const guchar *) utf8, strlen(utf8));
    char *r = g_strdup_printf("=?utf-8?b?%s?=", b64);
    g_free(b64);
    return r;
}

/* Base64 cortado en líneas de 76 caracteres */
static char *
b64_lines(const guchar *data, gsize len)
{
    char    *b64 = g_base64_encode(data, len);
    GString *out = g_string_new(NULL);
    gsize    i, n = strlen(b64);

    for (i = 0; i < n; i += 76) {
        g_string_append_len(out, b64 + i, MIN(76, n - i));
        g_string_append(out, "\r\n");
    }
    g_free(b64);
    return g_string_free(out, FALSE);
}

static void
headers(GString *m, const char *from, const char *subject, int n)
{
    char *date = rfc_date(n);

    g_string_append_printf(m,
        "From: %s\r\n"
        "To: Yo <yo@ejemplo.uy>\r\n"
        "Subject: %s\r\n"
        "Date: %s\r\n"
        "Message-ID: <muestra-%d@ejemplo.uy>\r\n"
        "MIME-Version: 1.0\r\n",
        from, subject, date, n);
    g_free(date);
}

static void
attach(GString *m, const char *boundary, const char *ctype,
       const char *filename, const guchar *data, gsize len)
{
    char *b64 = b64_lines(data, len);

    g_string_append_printf(m,
        "--%s\r\n"
        "Content-Type: %s; name=\"%s\"\r\n"
        "Content-Transfer-Encoding: base64\r\n"
        "Content-Disposition: attachment; filename=\"%s\"\r\n\r\n%s",
        boundary, ctype, filename, filename, b64);
    g_free(b64);
}

static void
save(GString *m, const char *folder, const char *name, gboolean maildir)
{
    char   *dir = maildir ? g_build_filename(dest, folder, "cur", NULL)
                          : g_build_filename(dest, folder, NULL);
    char   *path = g_build_filename(dir, name, NULL);
    GError *err = NULL;

    if (!g_file_set_contents(path, m->str, m->len, &err)) {
        g_printerr("No se pudo escribir %s: %s\n", path, err->message);
        g_clear_error(&err);
    }
    g_string_free(m, TRUE);
    g_free(path);
    g_free(dir);
}

/* ---------- los correos ---------- */

int
main(int argc, char **argv)
{
    const char *sub[] = { "cur", "new", "tmp" };
    guchar     *png;
    gsize       png_len;
    GString    *m;
    char       *s;
    int         i, k;

    dest = argc > 1 ? argv[1] : "tests/samples";
    for (i = 0; i < 3; i++) {
        char *d = g_build_filename(dest, "Entrada", sub[i], NULL);
        g_mkdir_with_parents(d, 0755);
        g_free(d);
    }
    s = g_build_filename(dest, "Archivo", NULL);
    g_mkdir_with_parents(s, 0755);
    g_free(s);

    png = g_base64_decode(tiny_png_b64, &png_len);

    /* 1. Asunto con emojis codificado RFC 2047 */
    m = g_string_new(NULL);
    {
        char *from = encode_word("Ana Pérez");
        char *subj = encode_word("🔭 Observación de Júpiter esta noche 🪐✨");
        char *f = g_strdup_printf("%s <ana@ejemplo.uy>", from);
        headers(m, f, subj, 1);
        g_free(f); g_free(from); g_free(subj);
    }
    g_string_append(m,
        "Content-Type: text/plain; charset=utf-8\r\n"
        "Content-Transfer-Encoding: 8bit\r\n\r\n"
        "Hola!\r\n\r\nEl seeing pinta bueno para las 23 h. ¿Sacamos el refractor?\r\n\r\n"
        "Ana 😀\r\n");
    save(m, "Entrada", "1.eml:2,S", TRUE);

    /* 2. Adjuntos: PDF declarado como octet-stream, PNG y un .sh */
    m = g_string_new(NULL);
    headers(m, "Observatorio <info@observatorio.example>",
            "Informe mensual con adjuntos", 2);
    g_string_append(m,
        "Cc: Lista Astro <astro@lista.example>\r\n"
        "Content-Type: multipart/mixed; boundary=\"b2\"\r\n\r\n"
        "--b2\r\nContent-Type: text/plain; charset=utf-8\r\n\r\n"
        "Adjunto el informe y una imagen.\r\n\r\nSaludos.\r\n");
    attach(m, "b2", "application/octet-stream", "informe-noviembre.pdf",
           (const guchar *) tiny_pdf, strlen(tiny_pdf));
    {
        char *fn = encode_word("júpiter_2026-11-30.png");
        attach(m, "b2", "image/png", fn, png, png_len);
        g_free(fn);
    }
    /* .odt declarado como genérico: se reconoce por la extensión */
    attach(m, "b2", "application/octet-stream", "notas-de-observacion.odt",
           (const guchar *) "PK\x03\x04 (documento de prueba)", 28);
    attach(m, "b2", "application/x-shellscript", "instalar.sh",
           (const guchar *) "#!/bin/sh\necho hola\n", 20);
    g_string_append(m, "--b2--\r\n");
    save(m, "Entrada", "2.eml:2,S", TRUE);

    /* 3. Solo HTML */
    m = g_string_new(NULL);
    {
        char *from = encode_word("Boletín");
        char *f = g_strdup_printf("%s <news@boletin.example>", from);
        headers(m, f, "Novedades y eventos de diciembre", 3);
        g_free(f); g_free(from);
    }
    g_string_append(m,
        "Content-Type: text/html; charset=utf-8\r\n"
        "Content-Transfer-Encoding: 8bit\r\n\r\n"
        "<html><head><style>p{color:red}</style></head><body>"
        "<h1>Lluvia de Gemínidas</h1><p>Máximo el <b>14 de diciembre</b> &mdash; "
        "hasta 120 meteoros/hora.</p><ul><li>Lugar: Rocha</li><li>Hora: 23:00</li></ul>"
        "<p>Precio &euro;0 &amp; entrada libre</p></body></html>\r\n");
    save(m, "Entrada", "3.eml:2,S", TRUE);

    /* 4. PGP inline cifrado */
    m = g_string_new(NULL);
    headers(m, "Bruno <bruno@ejemplo.uy>", "Datos privados", 4);
    g_string_append(m,
        "Content-Type: text/plain; charset=us-ascii\r\n\r\n"
        "-----BEGIN PGP MESSAGE-----\r\n\r\nhQEMA1b2c3d4e5f6ZZZ...\r\n=abcd\r\n"
        "-----END PGP MESSAGE-----\r\n");
    save(m, "Entrada", "4.eml:2,S", TRUE);

    /* 5. PGP/MIME cifrado */
    m = g_string_new(NULL);
    headers(m, "Carla <carla@ejemplo.uy>", "Re: coordenadas", 5);
    g_string_append(m,
        "Content-Type: multipart/encrypted; protocol=\"application/pgp-encrypted\";"
        " boundary=\"b5\"\r\n\r\n"
        "--b5\r\nContent-Type: application/pgp-encrypted\r\n\r\nVersion: 1\r\n"
        "--b5\r\nContent-Type: application/octet-stream; name=\"encrypted.asc\"\r\n"
        "Content-Disposition: inline; filename=\"encrypted.asc\"\r\n\r\n"
        "-----BEGIN PGP MESSAGE-----\r\n\r\nhQEMAxxx\r\n-----END PGP MESSAGE-----\r\n"
        "--b5--\r\n");
    save(m, "Entrada", "5.eml:2,S", TRUE);

    /* 6. PGP/MIME firmado */
    m = g_string_new(NULL);
    headers(m, "Diego <diego@ejemplo.uy>", "Release de Uranographia 1.2", 6);
    g_string_append(m,
        "Content-Type: multipart/signed; protocol=\"application/pgp-signature\";"
        " micalg=pgp-sha256; boundary=\"b6\"\r\n\r\n"
        "--b6\r\nContent-Type: text/plain; charset=utf-8\r\n"
        "Content-Transfer-Encoding: 8bit\r\n\r\n"
        "Ya está publicada la versión 1.2.\r\n"
        "--b6\r\nContent-Type: application/pgp-signature; name=\"signature.asc\"\r\n"
        "Content-Disposition: attachment; filename=\"signature.asc\"\r\n\r\n"
        "-----BEGIN PGP SIGNATURE-----\r\n\r\niQEz...\r\n-----END PGP SIGNATURE-----\r\n"
        "--b6--\r\n");
    save(m, "Entrada", "6.eml:2,S", TRUE);

    /* 7. ISO-8859-1 en cabeceras y cuerpo (quoted-printable) */
    m = g_string_new(NULL);
    headers(m, "=?iso-8859-1?q?Jos=E9_Mart=EDnez?= <jose@ejemplo.uy>",
            "=?iso-8859-1?q?Reuni=F3n_del_mi=E9rcoles?=", 7);
    g_string_append(m,
        "Content-Type: text/plain; charset=iso-8859-1\r\n"
        "Content-Transfer-Encoding: quoted-printable\r\n\r\n"
        "Reuni=F3n el mi=E9rcoles en el sal=F3n.\r\n");
    save(m, "Archivo", "reunion.eml", FALSE);

    /* 8. multipart/alternative (texto + HTML) */
    m = g_string_new(NULL);
    {
        char *subj = encode_word("Fotos de la Luna 🌕");
        headers(m, "Elena <elena@ejemplo.uy>", subj, 8);
        g_free(subj);
    }
    g_string_append(m,
        "Content-Type: multipart/alternative; boundary=\"b8\"\r\n\r\n"
        "--b8\r\nContent-Type: text/plain; charset=utf-8\r\n"
        "Content-Transfer-Encoding: 8bit\r\n\r\n"
        "Versión en texto: mirá las fotos de anoche.\r\n"
        "--b8\r\nContent-Type: text/html; charset=utf-8\r\n"
        "Content-Transfer-Encoding: 8bit\r\n\r\n"
        "<p>Versión <b>HTML</b>: mirá las fotos de anoche.</p>\r\n"
        "--b8--\r\n");
    save(m, "Archivo", "luna.eml", FALSE);

    /* 9. Muchos adjuntos (para probar la barra lateral) */
    m = g_string_new(NULL);
    headers(m, "Fernanda <fer@ejemplo.uy>", "Fotos de la star party en Rocha", 9);
    g_string_append(m,
        "Content-Type: multipart/mixed; boundary=\"b9\"\r\n\r\n"
        "--b9\r\nContent-Type: text/plain; charset=utf-8\r\n"
        "Content-Transfer-Encoding: 8bit\r\n\r\n"
        "Van todas las fotos y el PDF con el listado.\r\n");
    for (k = 1; k <= 5; k++) {
        GByteArray *rep = g_byte_array_new();
        char       *fn = g_strdup_printf("rocha_%02d.png", k);
        for (i = 0; i < k; i++)
            g_byte_array_append(rep, png, png_len);
        attach(m, "b9", "image/png", fn, rep->data, rep->len);
        g_byte_array_free(rep, TRUE);
        g_free(fn);
    }
    attach(m, "b9", "application/pdf", "listado-de-objetos.pdf",
           (const guchar *) tiny_pdf, strlen(tiny_pdf));
    g_string_append(m, "--b9--\r\n");
    save(m, "Entrada", "9.eml:2,S", TRUE);

    g_free(png);
    g_print("Muestras generadas en %s\n", dest);
    return 0;
}
