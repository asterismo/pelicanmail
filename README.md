<p align="center"><img src="data/icons/hicolor/128x128/apps/pelicanmail.png" alt="PelicanMail" width="128"></p>

# PelicanMail

*El pelícano lleva tu correo en el buche.* — *A lightweight GTK2 mail
client in C, Sylpheed-style, with OpenPGP.*

Cliente de correo liviano, escrito en C con GTK+ 2, en la línea
de Sylpheed y de Evolution 2.x: tres paneles, rápido y sin opciones de más.

Solo correo: para chat está **RhinoChat** (XMPP) y para grupos de noticias
**OtterNews** (Usenet/NNTP).

## La familia Sculptor Astro Soft

Cinco programas chicos y rápidos en C con GTK+ 2, con el mismo aspecto, el
mismo instalador y las mismas traducciones. Andan bien en máquinas viejas y
en Slackware 15.0 de 32 bits. Los logos son del mismo juego, en estilo
GNUstep / WindowMaker: cada animal, de perfil, con su objeto.

| | Programa | Para qué |
|---|---|---|
| <img src="https://raw.githubusercontent.com/asterismo/lynxview/main/data/icons/hicolor/48x48/apps/lynxview.png" width="32" alt=""> | [**LynxView**](https://github.com/asterismo/lynxview) | visor de imágenes al estilo IrfanView |
| <img src="https://raw.githubusercontent.com/asterismo/rhinochat/main/data/icons/rhinochat-48.png" width="32" alt=""> | [**RhinoChat**](https://github.com/asterismo/rhinochat) | mensajería XMPP (Jabber) al estilo Pidgin |
| <img src="https://raw.githubusercontent.com/asterismo/pelicanmail/main/data/icons/hicolor/48x48/apps/pelicanmail.png" width="32" alt=""> | [**PelicanMail**](https://github.com/asterismo/pelicanmail) | correo al estilo Sylpheed, con OpenPGP |
| <img src="https://raw.githubusercontent.com/asterismo/otternews/main/data/icons/hicolor/48x48/apps/otternews.png" width="32" alt=""> | [**OtterNews**](https://github.com/asterismo/otternews) | grupos de noticias (Usenet/NNTP) leídos como un foro |
| <img src="https://raw.githubusercontent.com/asterismo/crowfiler/main/data/icons/hicolor/48x48/apps/crowfiler.png" width="32" alt=""> | [**CrowFiler**](https://github.com/asterismo/crowfiler) | archivos, a medio camino entre ROX-Filer y PCManFM |

Todos se compilan con `make`, se instalan con `make install` y traen
SlackBuild; los que ya tienen `./install.sh` y `./uninstall.sh` los usan
igual.

## Qué hace (versión 0.2.0)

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

**Slackware 15.0** (32 o 64 bits)

| Paquete | Serie | Para qué |
|---|---|---|
| `gtk+2`, `glib2`, `gmime` | l | interfaz y mensajes MIME |
| `glib-networking` | l | TLS para IMAP |
| `gpgme`, `gnupg2`, `pinentry` | n | OpenPGP (GMime tiene que estar compilado con GPGME, como el de Slackware) |
| `gcc`, `make`, `pkg-config` | d | compilar |
| `gettext-tools` | d | traducciones (opcional) |

Todo viene en la instalación completa de Slackware 15.0 (GMime 3.2.7).

**Debian / Ubuntu**

```sh
sudo apt install build-essential pkg-config gettext libgtk2.0-dev libgmime-3.0-dev \
    glib-networking gnupg pinentry-gtk2
```

## Instalar

La forma fácil, desde la carpeta del código:

```sh
./install.sh                  # compila e instala en /usr/local
./install.sh --deps           # además instala lo que falte (ver abajo)
./install.sh --prefix /usr    # en otro lugar
```

`install.sh` detecta el sistema y revisa las dependencias. Si falta algo,
dice qué instalar; con `--deps` lo instala solo: con `apt` en
Debian/Ubuntu; en Slackware no hace falta, ya viene todo. Pide la contraseña de root (con `sudo` o
`su`) solo para el paso de instalar.

Queda en el menú, en *Internet* (y como programa para abrir archivos `.eml`), con su ícono en todos
los tamaños.

**A mano, con make**

```sh
make
sudo make install             # PREFIX=/usr/local por defecto
```

**Paquete de Slackware (SlackBuild)**

```sh
./install.sh --package
```

Eso usa `slackbuild/build-all.sh`: arma el `.tgz` de
PelicanMail con `slackbuild/pelicanmail.SlackBuild` y lo instala con `upgradepkg`.
Los paquetes quedan en `/tmp`. El SlackBuild detecta solo si la máquina es
i586/i686 (32 bits) o x86_64, y también sirve suelto, al estilo
SlackBuilds.org, con `pelicanmail-0.2.0.tar.gz` en `slackbuild/`.

## Desinstalar

```sh
./uninstall.sh                # quita lo que instaló install.sh o el paquete
./uninstall.sh --purge        # además borra tu configuración (pregunta antes)
```

Si se instaló como paquete de Slackware, `uninstall.sh` usa `removepkg`
(también se puede correr `removepkg pelicanmail` directamente). Si se instaló a
mano: `sudo make uninstall`, con el mismo `PREFIX`.

`--purge` borra `~/.config/pelicanmail`, `~/.local/share/pelicanmail` y
`~/.cache/pelicanmail`: las cuentas y el correo descargado. Lo que está
en el servidor IMAP no se toca, ni tus claves de GnuPG.

## Idiomas

| Idioma | Código |
|---|---|
| Español | `es` |
| English (idioma base del código) | `en` |
| Português (Brasil) | `pt` |
| Français | `fr` |
| Italiano | `it` |
| Deutsch | `de` |

PelicanMail usa el idioma del sistema (`LANG`). Para probar otro sin cambiar
nada:

```sh
LANGUAGE=fr pelicanmail
```

Si el idioma del sistema no está en la lista, aparece en inglés. Las
traducciones están en `po/` y se compilan con `msgfmt` (paquete
`gettext-tools` en Slackware, `gettext` en Debian/Ubuntu); sin él, el
programa se compila igual, pero solo en inglés. Las correcciones son
bienvenidas: se editan en `po/LANG.po` y se prueban con `make` y
`./pelicanmail`, que encuentra solo las traducciones de la carpeta `locale/`.

Para agregar un idioma:

```sh
msginit -i po/pelicanmail.pot -o po/nl.po -l nl_NL.UTF-8   # crear y traducir
echo nl >> po/LINGUAS
make
```

Después de cambiar textos en el código, `make pot` actualiza la plantilla
y los `.po`.

## Uso

```
pelicanmail                 # abre ~/Mail si existe
pelicanmail ~/Mail          # una carpeta (Maildir o .eml)
pelicanmail msg1.eml ...    # mensajes sueltos
```

## Correos de prueba

```sh
make
make samples                       # crea correos de prueba en tests/samples/
make crypto-samples KEY=tu@correo  # firmados y cifrados con TU clave GnuPG
./pelicanmail tests/samples
```

## Emojis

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
data/           logo (SVG y PNG de 16 a 256 px, dibujado en
                data/icons/make_icons.py) y lanzador .desktop
po/             traducciones (plantilla .pot y un .po por idioma)
slackbuild/     SlackBuild y build-all.sh para el paquete .tgz
install.sh      instalador; uninstall.sh lo deshace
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

## Ícono

El logo está dibujado en `data/icons/make_icons.py`, el mismo archivo en los
cinco programas de la familia, así todos siguen siendo del mismo juego
(estilo GNUstep / WindowMaker: luz arriba a la izquierda, sombra suave,
contorno fino y el animal de perfil con su objeto). Para retocarlo se edita
ahí y se corre `make icons`, que escribe el SVG y los PNG de 16 a 256 px.
Necesita `rsvg-convert` (librsvg, serie l de Slackware; `librsvg2-bin` en
Debian/Ubuntu). `python3 data/icons/make_icons.py --hoja logos.png` dibuja
los cinco juntos.

## Licencia

Código: GNU GPL v3 o posterior (ver `COPYING`). © Sculptor Astro Soft.
