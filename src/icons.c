/* icons.c - íconos chicos dibujados en pixel art, dentro del programa
 *
 * No dependen del tema de íconos: GTK2 con temas viejos no trae
 * «mail-attachment» y mostraba una X roja.
 *
 * Copyright (C) 2026 Santiago Roland Alvarez (@asterismo)
 * Licencia: GNU GPL v3 o posterior. Ver COPYING.
 */
#include "icons.h"

static const char *xpm_clip[] = {
"16 16 3 1",
". c None",
"a c #4A5560",
"b c #A9B4BF",
"................",
"..........aaa...",
".........ab.ba..",
"........ab...a..",
".......ab.a..a..",
"......ab.ab.ba..",
".....ab.ab.ba...",
"....ab.ab.ba....",
"...ab.ab.ba.....",
"..ab.ab.ba......",
"..a.ab.ba.......",
"..a..aba........",
"..ab....a.......",
"...ab..ba.......",
"....aaaa........",
"................"
};

static const char *xpm_lock[] = {
"16 16 5 1",
". c None",
"a c #5A6168",
"b c #A0A7AE",
"c c #C8960A",
"d c #F2C94C",
"................",
"......aaaa......",
".....abbbba.....",
"....ab....ba....",
"....a......a....",
"....a......a....",
"....a......a....",
"...cccccccccc...",
"...cddddddddc...",
"...cddddddddc...",
"...cdddaadddc...",
"...cdddaadddc...",
"...cddddadddc...",
"...cddddddddc...",
"...cccccccccc...",
"................"
};

static const char *xpm_seal[] = {
"16 16 5 1",
". c None",
"a c #1F5FA8",
"b c #4D8FD6",
"c c #FFFFFF",
"d c #A33A2A",
"................",
"......aaaa......",
"....aabbbbaa....",
"...abbbbbbbba...",
"...abbbbbbcba...",
"..abbbbbbcbbba..",
"..abcbbbcbbbba..",
"..abbcbcbbbbba..",
"...abbcbbbbba...",
"...abbbbbbbba...",
"....aabbbbaa....",
".....dadaad.....",
".....dd..dd.....",
"....dd....dd....",
"....d......d....",
"................"
};

static const char *xpm_online[] = {
"16 16 4 1",
". c None",
"a c #3B4248",
"b c #8A949C",
"g c #2E9E3E",
"................",
"................",
"....aaaabaaa....",
"...aaaaabaaaa...",
"bbbaaaaabaaaabbb",
"...aaaaabaaaa...",
"....aaaabaaa....",
"................",
"................",
"...........g....",
"..........gg....",
".....g...gg.....",
".....gg.gg......",
"......ggg.......",
".......g........",
"................"
};

static const char *xpm_offline[] = {
"16 16 4 1",
". c None",
"a c #3B4248",
"b c #8A949C",
"r c #C82828",
"................",
"................",
"..aaaa....aaaa..",
".aaaaabb..aaaaa.",
"baaaaa....aaaaab",
".aaaaabb..aaaaa.",
"..aaaa....aaaa..",
"................",
"................",
".....r....r.....",
"......r..r......",
".......rr.......",
".......rr.......",
"......r..r......",
".....r....r.....",
"................"
};

static const char *xpm_contact[] = {
"16 16 4 1",
". c None",
"a c #3C5A8C",
"b c #7FA2D6",
"s c #F2C9A0",
"................",
"......aaaa......",
".....assssa.....",
"....assssssa....",
"....assssssa....",
"....assssssa....",
".....assssa.....",
"......aaaa......",
"....aaaaaaaa....",
"...abbbbbbbba...",
"..abbbbbbbbbba..",
"..abbbbbbbbbba..",
"..abbbbbbbbbba..",
"..aaaaaaaaaaaa..",
"................",
"................"
};

static const char *xpm_contact_add[] = {
"16 16 6 1",
". c None",
"a c #3C5A8C",
"b c #7FA2D6",
"s c #F2C9A0",
"g c #2E9E3E",
"w c #FFFFFF",
"................",
"....aaaa........",
"...assssa.......",
"..assssssa......",
"..assssssa......",
"..assssssa......",
"...assssa.......",
"....aaaa..ggg...",
"..aaaaaa..gwg...",
".abbbbbggggwggg.",
"abbbbbbgwwwwwg..",
"abbbbbbggggwggg.",
"abbbbbbbbbgwg...",
"aaaaaaaaaaggg...",
"................",
"................"
};

static const char *xpm_group[] = {
"16 16 7 1",
". c None",
"a c #3C5A8C",
"b c #7FA2D6",
"s c #F2C9A0",
"c c #6E4A20",
"d c #D9A066",
"t c #E8BF94",
"................",
".........cccc...",
"........cttttc..",
"........cttttc..",
"........cttttc..",
".........cccc...",
"...aaaa.cccccc..",
"..assssaddddddc.",
"..assssaddddddc.",
"..assssaccccccc.",
"...aaaa.........",
"..aaaaaa........",
".abbbbbba.......",
".abbbbbba.......",
".aaaaaaaa.......",
"................"
};

GdkPixbuf *
icon_get(IconKind k)
{
    static GdkPixbuf *cache[ICON_N];
    if (k < 0 || k >= ICON_N)
        return NULL;
    if (!cache[k]) {
        const char **x = k == ICON_ATTACH ? xpm_clip : k == ICON_LOCK ? xpm_lock
                       : k == ICON_SEAL ? xpm_seal : k == ICON_ONLINE ? xpm_online
                       : k == ICON_OFFLINE ? xpm_offline : k == ICON_CONTACT ? xpm_contact
                       : k == ICON_CONTACT_ADD ? xpm_contact_add : xpm_group;
        cache[k] = gdk_pixbuf_new_from_xpm_data(x);
    }
    return cache[k];
}
