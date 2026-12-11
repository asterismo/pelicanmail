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

/* ---- árbol de carpetas (estilo Sylpheed, dibujo propio) ---- */

static const char *xpm_tree_folder[] = {
"16 16 6 1",
". c None",
"d c #4572AE",
"h c #E3EEFB",
"l c #A8C8F0",
"m c #6F9AD6",
"o c #2B4C7E",
"................",
"................",
".oooo...........",
"ohhhho..........",
"ommmmmooooooo...",
"ommmmmmmmmmmmo..",
"ooooooooooooooo.",
"ohhhhhhhhhhhhho.",
"olllllllllllllo.",
"olllllllllllllo.",
"olllllllllllllo.",
"ommmmmmmmmmmmmo.",
"odddddddddddddo.",
"ooooooooooooooo.",
"................",
"................"
};

static const char *xpm_tree_account[] = {
"16 16 11 1",
". c None",
"P c #3F3428",
"R c #8E1F15",
"d c #4572AE",
"h c #E3EEFB",
"l c #A8C8F0",
"m c #6F9AD6",
"o c #2B4C7E",
"p c #6B5A45",
"r c #D23A2A",
"w c #FFFFFF",
"..........R.....",
"..........Rrrr..",
"..oooooooRrrrr..",
".ohhhhhhhRo.....",
"ohllllllllRo....",
"ohlooooolllo....",
"ohlowwwolllo....",
"ohlooooolllo....",
"ommmmmmmmmmo....",
"odddddddddddo...",
".oooooooooooo...",
".....pP.........",
".....pP.........",
".....pP.........",
"...PPPPPP.......",
"................"
};

static const char *xpm_tree_inbox[] = {
"16 16 10 1",
". c None",
"d c #4572AE",
"e c #D9D9D9",
"g c #6E6E6E",
"h c #E3EEFB",
"l c #A8C8F0",
"m c #6F9AD6",
"o c #2B4C7E",
"w c #FFFFFF",
"y c #E8B923",
"................",
"...gggggggggg...",
"...gwwwwwwwwg...",
"...gweewweewg...",
"...gwwewwewwg...",
"...gwwweewwwg...",
"o..gwwwwwwwwg..o",
"oo.gggggggggg.oo",
"ohoooooooooooolo",
"ohllllllllllllmo",
"ohlllooooooollmo",
"ohllloyyyyollldo",
"ommmmoooooommmdo",
"oddddddddddddddo",
"oooooooooooooooo",
"................"
};

static const char *xpm_tree_sent[] = {
"16 16 5 1",
". c None",
"a c #2E9B3A",
"e c #C9D3DD",
"g c #5F6A75",
"w c #FFFFFF",
"................",
"................",
"................",
"gggggggggggg....",
"gweeeeeeeeeg....",
"gwgwwwwwwgwg.a..",
"gwwgwwwwgwwg.aa.",
"gwwwgggggaaaaaaa",
"gwwwwwwwwaaaaaaa",
"gwwwwwwwwwwg.aa.",
"gwwwwwwwwwwg.a..",
"gggggggggggg....",
"................",
"................",
"................",
"................"
};

static const char *xpm_tree_queue[] = {
"16 16 6 1",
". c None",
"b c #333333",
"e c #C9D3DD",
"g c #5F6A75",
"k c #C07A12",
"w c #FFFFFF",
"................",
"................",
"................",
"gggggggggggg....",
"gweeeeeeeeeg....",
"gwgwwwwwwgwg....",
"gwwgwwwwkkkkk...",
"gwwwggggkwwwwk..",
"gwwwwwwkwwwbwwk.",
"gwwwwwwkwwbwwwk.",
"gwwwwwwkwwbbbwk.",
"gggggggkwwwwwwk.",
"........kwwwwk..",
".........kkkk...",
"................",
"................"
};

static const char *xpm_tree_junk[] = {
"16 16 5 1",
". c None",
"e c #C9D3DD",
"g c #5F6A75",
"r c #D0302A",
"w c #FFFFFF",
"................",
"................",
"................",
"gggggggggggg....",
"gweeeeeeeeeg....",
"gwgwwwwwwgwg....",
"gwwgwwwwgwwg....",
"gwwwggggrrwg.rr.",
"gwwwwwwwwrrwrr..",
"gwwwwwwwwwrrr...",
"gwwwwwwwwwrrr...",
"ggggggggggrgrr..",
"..........rr.rr.",
"................",
"................",
"................"
};

static const char *xpm_tree_drafts[] = {
"16 16 8 1",
". c None",
"Y c #B8860B",
"e c #B8C4D0",
"g c #6E6E6E",
"k c #333333",
"p c #E7A0A0",
"w c #FFFFFF",
"y c #F2C230",
"................",
"..ggggggggg.....",
"..gwwwwwwwgg....",
"..gweeeeewwgg...",
"..gwwwwwwwwwg...",
"..gweeeeeeewg.p.",
"..gwwwwwwwwwgpyY",
"..gweeeeeewwyyY.",
"..gwwwwwwwwyyY..",
"..gweeeeewyyYg..",
"..gwwwwwwyyYwg..",
"..gweeeekkYewg..",
"..gwwwwwkwwwwg..",
"..ggggggggggg...",
"................",
"................"
};

static const char *xpm_tree_trash[] = {
"16 16 6 1",
". c None",
"d c #606A73",
"h c #E6EAEE",
"l c #B7C0C8",
"m c #8C969F",
"o c #404850",
"................",
"......oooo......",
"..oooooooooooo..",
"..ohhhhhhhhhho..",
"..oooooooooooo..",
"...ohlmlmlmlo...",
"...ohlmlmlmlo...",
"...ohlmlmlmlo...",
"...ohlmlmlmlo...",
"...ohlmlmlmlo...",
"...ohlmlmlmlo...",
"...ohlmlmlmlo...",
"...odlmlmlmdo...",
"....oooooooo....",
"................",
"................"
};

static const char *xpm_replied[] = {
"16 16 4 1",
". c None",
"h c #F7D676",
"o c #6B4A12",
"y c #E9A920",
"................",
"................",
"................",
".....o..........",
"....oyo.........",
"...oyhoooooo....",
"..oyhhhhhhhyo...",
".oyyyyyyyyyyyo..",
"..oyyyooooyyyo..",
"...oyo....oyyo..",
"....o.....oyyo..",
"..........oyyo..",
"..........oooo..",
"................",
"................",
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
                       : k == ICON_CONTACT_ADD ? xpm_contact_add : k == ICON_GROUP ? xpm_group
                       : k == ICON_FOLDER ? xpm_tree_folder : k == ICON_ACCOUNT ? xpm_tree_account
                       : k == ICON_INBOX ? xpm_tree_inbox : k == ICON_SENT ? xpm_tree_sent
                       : k == ICON_QUEUE ? xpm_tree_queue : k == ICON_JUNK ? xpm_tree_junk
                       : k == ICON_DRAFTS ? xpm_tree_drafts : k == ICON_TRASH ? xpm_tree_trash
                       : xpm_replied;
        cache[k] = gdk_pixbuf_new_from_xpm_data(x);
    }
    return cache[k];
}
