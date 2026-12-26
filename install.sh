#!/bin/sh
# install.sh - compila e instala PelicanMail (Santiago Roland Alvarez (@asterismo))
#
#   ./install.sh                  compila e instala en /usr/local
#   ./install.sh --prefix /usr    instala en otro lugar
#   ./install.sh --deps           antes instala las dependencias que falten
#                                 (Debian/Ubuntu con apt; Slackware con los
#                                 SlackBuilds de slackbuild/)
#   ./install.sh --package        Slackware: arma un paquete con el SlackBuild
#                                 y lo instala con upgradepkg (se quita con
#                                 removepkg o con ./uninstall.sh)
#   ./install.sh --help
#
# Se corre como usuario común, SIN sudo: pide la contraseña de root (con
# sudo o su) solo para instalar paquetes (--deps) y para copiar al destino.
# Si igual se corre con sudo, compila como el usuario que lo llamó.
# Funciona en Slackware 15.0 de 32 y 64 bits y en Debian/Ubuntu.

set -e
cd "$(dirname "$0")"

# ---- datos de esta app -------------------------------------------------
APP=pelicanmail
NAME=PelicanMail
# para compilar (lo mismo que pide el Makefile)
PC_DEPS="gtk+-2.0 gmime-3.0 gio-2.0 gio-unix-2.0 fontconfig"
# Debian/Ubuntu, imprescindibles:
#   compilar: build-essential pkg-config gettext y los -dev
#   al usarlo: glib-networking y ca-certificates (sin ellos no hay TLS: no
#   conecta a ningún servidor), gnupg y pinentry-gtk2 (OpenPGP y el
#   respaldo cifrado), tar (exportar/importar)
DEB_PKGS="build-essential pkg-config gettext libgtk2.0-dev libgmime-3.0-dev libglib2.0-dev
          libfontconfig-dev glib-networking ca-certificates gnupg pinentry-gtk2 tar"
# opcionales: corrector ortográfico (si no están, se compila sin él)
DEB_OPT="libgtkspell-dev hunspell-es"
SLACK_SBO=""        # lo que Slackware 15.0 no trae (SlackBuilds)
MENU="Internet"
# ------------------------------------------------------------------------

PREFIX=/usr/local
WANT_DEPS=no
WANT_PKG=no

say() { printf '%s\n' "$*"; }
die() { printf '\nError: %s\n' "$*" >&2; exit 1; }

usage() {
    sed -n '3,17p' "$0" | sed 's/^# \{0,1\}//'
    exit 0
}

while [ $# -gt 0 ]; do
    case "$1" in
        --prefix)   [ -n "$2" ] || die "--prefix necesita una carpeta"; PREFIX=$2; shift ;;
        --prefix=*) PREFIX=${1#--prefix=} ;;
        --deps)     WANT_DEPS=yes ;;
        --package)  WANT_PKG=yes ;;
        -h|--help)  usage ;;
        *)          die "opción desconocida: $1 (ver --help)" ;;
    esac
    shift
done

# Ejecuta un comando como root: directo, con sudo o con su.
quote() {
    for a; do printf "'%s' " "$(printf '%s' "$a" | sed "s/'/'\\\\''/g")"; done
}
as_root() {
    if [ "$(id -u)" -eq 0 ]; then
        "$@"
    elif command -v sudo >/dev/null 2>&1; then
        sudo "$@"
    else
        say "Hace falta la contraseña de root:"
        su -c "$(quote "$@")"
    fi
}

# Con sudo: compilar como el usuario que lo llamó (si no, la carpeta del
# código queda con archivos de root)
as_user() {
    if [ "$(id -u)" -eq 0 ] && [ -n "$SUDO_USER" ] && [ "$SUDO_USER" != root ]; then
        sudo -u "$SUDO_USER" -- "$@"
    else
        "$@"
    fi
}
if [ "$(id -u)" -eq 0 ] && [ -n "$SUDO_USER" ] && [ "$SUDO_USER" != root ]; then
    say "Nota: no hace falta sudo; install.sh lo pide solo cuando hace falta."
    say "      Se compila como $SUDO_USER y se instala como root."
fi

if [ -f /etc/slackware-version ]; then
    DISTRO=slackware
elif [ -f /etc/debian_version ] || command -v apt-get >/dev/null 2>&1; then
    DISTRO=debian
else
    DISTRO=otro
fi
ARCH=$(uname -m)
say "== $NAME: instalación en $DISTRO ($ARCH), destino $PREFIX"

# ---- herramientas ------------------------------------------------------
for t in make pkg-config; do
    command -v $t >/dev/null 2>&1 || MISSING_TOOLS="$MISSING_TOOLS $t"
done
command -v "${CC:-gcc}" >/dev/null 2>&1 || command -v cc >/dev/null 2>&1 || MISSING_TOOLS="$MISSING_TOOLS gcc"

# ---- dependencias ------------------------------------------------------
missing_pc() {
    MISSING=
    for p in $PC_DEPS; do
        pkg-config --exists "$p" 2>/dev/null || MISSING="$MISSING $p"
    done
}
missing_pc

# Debian/Ubuntu: paquetes que faltan (también los de uso, que pkg-config no ve)
deb_missing() {
    for p; do
        dpkg-query -W -f='${Status}' "$p" 2>/dev/null | grep -q 'install ok installed' ||
            printf '%s ' "$p"
    done
}
if [ $DISTRO = debian ] && command -v dpkg-query >/dev/null 2>&1; then
    DEB_MISSING=$(deb_missing $DEB_PKGS)
    OPT_MISSING=$(deb_missing $DEB_OPT)
    if [ $WANT_DEPS = yes ] && [ -n "$DEB_MISSING$OPT_MISSING" ]; then
        say "Instalando:$( [ -n "$DEB_MISSING" ] && printf ' %s' $DEB_MISSING)$( [ -n "$OPT_MISSING" ] && printf ' %s(opcional)' $OPT_MISSING)"
        as_root apt-get update
        [ -z "$DEB_MISSING" ] || as_root apt-get install -y $DEB_MISSING
        # los opcionales de a uno: si alguno no existe en esta versión, se sigue
        for p in $OPT_MISSING; do
            as_root apt-get install -y "$p" || say "Aviso: no se pudo instalar $p (opcional); sigo sin él."
        done
        MISSING_TOOLS=
        for t in make pkg-config; do
            command -v $t >/dev/null 2>&1 || MISSING_TOOLS="$MISSING_TOOLS $t"
        done
        missing_pc
    elif [ -n "$DEB_MISSING" ] && [ -z "$MISSING_TOOLS$MISSING" ]; then
        # compila, pero algo de lo que usa al andar no está
        say "Aviso: faltan paquetes que PelicanMail usa al andar: $DEB_MISSING"
        case " $DEB_MISSING " in *" glib-networking "*|*" ca-certificates "*)
            say "       Sin glib-networking y ca-certificates no puede conectarse a ningún servidor (TLS)." ;;
        esac
        say "       Se instalan con:  sudo apt install $DEB_MISSING"
        say "       o con:            ./install.sh --deps"
    fi
    if [ -n "$OPT_MISSING" ] && [ $WANT_DEPS != yes ]; then
        say "Opcional (corrector ortográfico): sudo apt install $OPT_MISSING"
    fi
fi

if [ -n "$MISSING_TOOLS$MISSING" ]; then
    say "Faltan:$MISSING_TOOLS$MISSING"
    case "$DISTRO" in
    debian)
        say ""
        say "En Debian/Ubuntu se instalan con:"
        say "    sudo apt install" $DEB_PKGS
        say "o volviendo a correr:  ./install.sh --deps"
        exit 1 ;;
    slackware)
        if [ -n "$MISSING_TOOLS" ]; then
            die "faltan herramientas de compilación ($MISSING_TOOLS): están en la serie d de Slackware"
        fi
        if [ -n "$SLACK_SBO" ] && [ $WANT_DEPS = yes ]; then
            as_root sh slackbuild/build-all.sh --deps-only
        elif [ -n "$SLACK_SBO" ]; then
            say ""
            say "Slackware 15.0 trae todo salvo: $SLACK_SBO"
            say "Se compila e instala con su SlackBuild (incluido en slackbuild/deps/):"
            say "    ./install.sh --deps"
            exit 1
        else
            die "Slackware 15.0 trae todo lo necesario en la instalación completa; revisá que estén las series l y d"
        fi ;;
    *)
        die "instalá con tu gestor de paquetes los equivalentes a:$MISSING (con sus archivos de desarrollo)" ;;
    esac
    missing_pc
    [ -z "$MISSING" ] || die "siguen faltando:$MISSING"
fi
if [ $DISTRO = slackware ]; then
    # vienen en la instalación completa, pero conviene avisar si alguien
    # hizo una mínima
    for f in /usr/lib*/gio/modules/libgiognutls.so; do
        [ -e "$f" ] || say "Aviso: falta glib-networking (serie l): sin eso no hay TLS y no conecta."
        break
    done
    command -v gpg >/dev/null 2>&1 || say "Aviso: falta gnupg2 (serie n): sin eso no hay OpenPGP ni respaldo cifrado."
fi

command -v msgfmt >/dev/null 2>&1 || say "Aviso: sin msgfmt (gettext-tools en Slackware, gettext en Debian) la app queda solo en inglés."

# ---- compilar e instalar -----------------------------------------------
if [ $WANT_PKG = yes ]; then
    [ $DISTRO = slackware ] || die "--package es para Slackware; en otros sistemas usá ./install.sh solo"
    as_root sh slackbuild/build-all.sh --app-only
    say ""
    say "Listo: $NAME quedó instalado como paquete de Slackware (removepkg $APP lo quita)."
    exit 0
fi

JOBS=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)
as_user make -j"$JOBS" PREFIX="$PREFIX"

if [ "$(id -u)" -ne 0 ] && { [ -w "$PREFIX" ] || { [ ! -e "$PREFIX" ] && [ -w "$(dirname "$PREFIX")" ]; }; }; then
    make install PREFIX="$PREFIX"
else
    as_root make install PREFIX="$PREFIX"
fi
as_user sh -c 'printf "%s\n" "$1" > .installed-prefix' sh "$PREFIX"

say ""
say "Listo: $NAME quedó en $PREFIX/bin/$APP"
say "Está en el menú, en $MENU. Para desinstalar: ./uninstall.sh"
