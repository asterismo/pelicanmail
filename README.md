<p align="center"><img src="data/icons/hicolor/128x128/apps/pelicanmail.png" alt="PelicanMail" width="128"></p>

# PelicanMail

*El pelícano lleva tu correo en el buche.*

Cliente de correo liviano, escrito en C con GTK+ 2, en la línea
de Sylpheed y de Evolution 2.x: tres paneles, rápido y sin opciones de más.

Licencia: GNU GPL v3 o posterior (ver `COPYING`).

Solo correo: para chat está **RhinoChat** (XMPP) y para grupos de noticias **TildeNews** (Usenet/NNTP), de la misma familia.

## Estado: etapas 1 a 3 (lector, OpenPGP, IMAP)

- **Dos diseños** (*Ver*): clásico (lista arriba, mensaje abajo) o
  **3 columnas** (carpetas | lista | mensaje), con la lista en filas de dos
  líneas. La **vista previa se puede ocultar** (F8) para ver solo la lista;
  entonces el doble clic abre el mensaje en su propia ventana. Se recuerda
  el diseño y la posición de los divisores.
- Lee carpetas **Maildir** (`cur/`, `new/`) y carpetas con archivos `.eml`.
- Asuntos y remitentes decodificados (RFC 2047) en cualquier codificación,
  **emojis incluidos**.
- Cuerpo en texto plano; los mensajes que solo traen HTML se convierten a
  texto, sin motor web.
- **Encabezado compacto**: asunto, remitente y fecha en dos líneas. El
  botón **(+)** despliega De/Para/Cc/Fecha completos; el estado se mantiene
  al cambiar de mensaje.
- **Lista de mensajes ordenable** por adjuntos, firma/cifrado, remitente,
  asunto (ignorando "Re:"/"Fwd:"), fecha o tamaño: clic en el encabezado de
  la columna. El orden elegido se recuerda (`~/.config/pelicanmail/pelicanmail.conf`).
- **Barra lateral de adjuntos** a la derecha del cuerpo del mensaje:
  ícono, nombre y debajo tamaño · tipo. Aparece solo si hay adjuntos y se
  ensancha arrastrando el divisor:
  - **Doble clic** o Enter: abre con el programa que el sistema tiene para
    ese tipo (visor de imágenes, lector de PDF, LibreOffice…), aunque el
    adjunto venga marcado como genérico (se reconoce por la extensión).
    Si no hay ninguna, aparece un diálogo para elegirla entre las instaladas;
    con "Usar siempre" queda guardada (en `~/.config/mimeapps.list`), sin
    escribir comandos.
  - **Clic derecho**: *Abrir*, *Abrir con ▸*, *Guardar como…*.
  - Botón **Guardar todo…** y botones chicos para abrir y guardar como.
  - **Arrastrar** un adjunto al escritorio o a una carpeta lo copia ahí.
  - **Miniaturas** de las imágenes adjuntas (*Ver → Miniaturas*).
  - Pide confirmación antes de abrir adjuntos ejecutables.
- **IMAP** (TLS o STARTTLS): las carpetas del servidor aparecen debajo de
  la cuenta, con la cantidad de no leídos; los no leídos van en negrita y
  al abrir un mensaje se marca como leído también en el servidor. Cada
  cuenta trabaja en su propio hilo, así la ventana nunca se traba, y revisa
  el correo nuevo cada 5 minutos.
  - **Caché local en Maildir**, en `~/.local/share/pelicanmail/<cuenta>/`:
    encabezados de todo y mensajes completos de los últimos 30 días; los
    más viejos se bajan al abrirlos. Sin conexión se ve la copia local.
  - **Certificados**: se verifican con las autoridades del sistema. Si uno
    no es confiable (por ejemplo, autofirmado) se muestra su huella SHA-256
    y se puede confiar en ese certificado puntual.
  - Si la contraseña falta o el servidor la rechaza, se pide de nuevo.
- **Cuentas**: asistente paso a paso (la primera vez se ofrece solo) que
  reconoce Gmail, Outlook, Yahoo, iCloud, GMX, Posteo, Riseup, Disroot y
  Proton (Bridge) y completa servidores y puertos. Para otros dominios
  **detecta los servidores**: consulta el DNS del dominio (registros SRV,
  RFC 6186/8314) y prueba `imap.`, `mail.`, `pop.`, `smtp.` y el dominio en
  los puertos habituales; lo encontrado aparece en una lista desplegable y
  siempre se puede escribir uno personalizado. Botón **Probar conexión**. Diálogo *Editar → Cuentas* para
  agregar, editar (General, Recepción, Envío, Firma), eliminar y elegir la
  predeterminada. Avisa si una cuenta se conecta sin cifrar.
- **Contraseñas**: en `~/.config/pelicanmail/passwords`, aparte de la
  configuración (`accounts.conf`) y con permisos 0600. Se puede elegir no
  recordarlas. En la etapa 2 se podrán cifrar con tu clave GnuPG.
- **OpenPGP con GnuPG**: descifra y verifica PGP/MIME (cifrado, firmado y
  firmado dentro de cifrado) y PGP inline. La frase de tu clave la pide
  gpg-agent con su pinentry, como en cualquier programa de GnuPG. Una barra
  arriba del mensaje muestra el resultado:
  - **verde**: firma válida de una clave verificada;
  - **amarillo**: firma correcta pero la clave no está verificada, o falta
    la clave pública para comprobarla;
  - **rojo**: firma inválida (el mensaje se alteró), clave revocada, o no
    se pudo descifrar (con el motivo: falta tu clave privada, frase
    incorrecta, datos dañados…);
  - **azul**: cifrado sin firma.
  Al pasar el mouse por la barra se ve la huella, la fecha de la firma y la
  confianza en la clave. Los adjuntos de un mensaje cifrado aparecen ya
  descifrados en la barra lateral.

## Dependencias

| Paquete | Versión mínima | Slackware 15 |
|---|---|---|
| GTK+ 2 | 2.24 | `gtk+2` (serie l) |
| GMime | 3.2 | `gmime` (serie l); si no lo tenés, está en SlackBuilds.org |
| GLib/GIO | 2.52 | incluido |
| glib-networking | — | `glib-networking` (serie l): TLS para IMAP |
| GPGME + GnuPG 2 + pinentry | — | `gpgme`, `gnupg2`, `pinentry` (serie n); GMime tiene que estar compilado con GPGME |

Para comprobarlas:

```sh
pkg-config --modversion gtk+-2.0 gmime-3.0
```

## Compilar y probar

```sh
make
make samples                       # crea correos de prueba en tests/samples/
make crypto-samples KEY=tu@correo  # firmados y cifrados con TU clave GnuPG
./pelicanmail tests/samples
```

Uso:

```
pelicanmail                 # abre ~/Mail si existe
pelicanmail ~/Mail          # una carpeta (Maildir o .eml)
pelicanmail msg1.eml ...    # mensajes sueltos
```

Instalar: `make install` (prefijo `/usr/local`; se cambia con `PREFIX=/usr`).
Instala también el lanzador `.desktop` y el ícono en todos los tamaños.
Para desinstalar: `make uninstall`.

### Emojis

GTK2 dibuja los emojis con Pango, así que hace falta una fuente que los
tenga: *Noto Emoji* o *Noto Color Emoji*, o *Symbola*. Si en vez de emojis
ves cuadraditos, el problema es de fuentes, no del programa.

## Plan

1. ~~Lector local: Maildir/.eml, asuntos con emojis, adjuntos, orden~~ ✔
2. ~~OpenPGP con GPGME (vía GMime): descifrar PGP/MIME e inline, verificar
   firmas, indicador verde/amarillo/rojo~~ ✔
3. ~~IMAP: TLS/STARTTLS, carpetas, caché Maildir, leído/no leído~~ ✔
   (pendiente: IDLE para correo instantáneo, mover y borrar mensajes)
4. Redactar y enviar (SMTP): firmar y cifrar al enviar; adjuntar
   arrastrando archivos a la ventana de redacción
5. Varias cuentas, POP3

La red irá siempre en hilos aparte para no bloquear la interfaz.

## Estructura

```
data/           ícono y lanzador .desktop: pixel art en 16, 24 y 48 px,
                vectorial en 22, 32, 64, 128, 256 px y escalable
src/main.c      arranque, argumentos
src/mainwin.c   ventana principal, árbol de carpetas, lista de mensajes
src/msgview.c   vista del mensaje, barra de cifrado, barra de adjuntos
src/message.c   GMime: carga, cuerpo, adjuntos, detección PGP, HTML→texto
src/attach.c    guardar, extraer a temporal, abrir con la app asociada
src/account.c   cuentas: modelo, accounts.conf, passwords, autodetección
src/accountdlg.c asistente de nueva cuenta, editor y lista de cuentas
src/probe.c     detección de servidores (SRV + nombres típicos) y pruebas
src/crypto.c    OpenPGP: descifrar y verificar (GMime + GPGME)
src/imap.c      cliente IMAP sobre GIO (TLS, AUTH PLAIN/LOGIN, LIST, FETCH…)
src/mailsync.c  hilo por cuenta, sincronización y caché Maildir
tests/          generadores de correos de prueba (make samples,
                make crypto-samples)
```

Los adjuntos que se abren se copian como solo lectura en
`~/.cache/pelicanmail/adjuntos-*`. Esas copias se borran al iniciar la sesión
siguiente.
