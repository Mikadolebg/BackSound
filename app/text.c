#include "text.h"

#include <string.h>

#include "utf8.h"

/* ------------------------------------------------------------------ */
/* Arabic letters joined                                               */

#define ARABIC_FIRST 0x0621
#define ARABIC_LAST  0x064a
#define TATWEEL      0x0640 /* joins both sides, keeps its shape */
#define LAM          0x0644

/* The isolated presentation form of each letter from U+0621 (Arabic
   Presentation Forms-B) and how many forms follow it there: 1 for a letter
   that never joins, 2 for one that joins the letter before it only
   (isolated, final), 4 for one that joins both sides (isolated, final,
   initial, medial). 0: no forms. */
static const struct
{
    uint16_t isolated;
    uint8_t forms;
} kArabic[ARABIC_LAST - ARABIC_FIRST + 1] = {
    {0xfe80, 1}, {0xfe81, 2}, {0xfe83, 2}, {0xfe85, 2}, {0xfe87, 2}, {0xfe89, 4}, {0xfe8d, 2}, /* 0621-0627 */
    {0xfe8f, 4}, {0xfe93, 2}, {0xfe95, 4}, {0xfe99, 4}, {0xfe9d, 4}, {0xfea1, 4}, {0xfea5, 4}, /* 0628-062e */
    {0xfea9, 2}, {0xfeab, 2}, {0xfead, 2}, {0xfeaf, 2}, {0xfeb1, 4}, {0xfeb5, 4}, {0xfeb9, 4}, /* 062f-0635 */
    {0xfebd, 4}, {0xfec1, 4}, {0xfec5, 4}, {0xfec9, 4}, {0xfecd, 4},                           /* 0636-063a */
    {0, 0},      {0, 0},      {0, 0},      {0, 0},      {0, 0},      {0, 0},                   /* 063b-0640 */
    {0xfed1, 4}, {0xfed5, 4}, {0xfed9, 4}, {0xfedd, 4}, {0xfee1, 4}, {0xfee5, 4}, {0xfee9, 4}, /* 0641-0647 */
    {0xfeed, 2}, {0xfeef, 2}, {0xfef1, 4},                                                     /* 0648-064a */
};

/* Combining marks (Arabic vowels, Hebrew points, Latin accents): drawn
   over the letter before them, they do not break its joining. */
static int is_mark(uint32_t c)
{
    return (c >= 0x0300 && c <= 0x036f) || (c >= 0x0591 && c <= 0x05bd) || c == 0x05bf || c == 0x05c1 ||
           c == 0x05c2 || c == 0x05c4 || c == 0x05c5 || c == 0x05c7 || (c >= 0x0610 && c <= 0x061a) ||
           (c >= 0x064b && c <= 0x065f) || c == 0x0670 || (c >= 0x06d6 && c <= 0x06dc) ||
           (c >= 0x06df && c <= 0x06e4) || c == 0x06e7 || c == 0x06e8 || (c >= 0x06ea && c <= 0x06ed);
}

/* Marks that steer the order or the joining and show nothing (LRM, RLM,
   joiners, embeddings, byte order mark): never drawn. */
static int invisible(uint32_t c)
{
    return (c >= 0x200b && c <= 0x200f) || (c >= 0x202a && c <= 0x202e) || (c >= 0x2060 && c <= 0x2064) || c == 0xfeff;
}

static int forms(uint32_t c)
{
    if(c == TATWEEL)
        return 4;
    if(c < ARABIC_FIRST || c > ARABIC_LAST)
        return 0;
    return kArabic[c - ARABIC_FIRST].forms;
}

/* Lam then this alef make one ligature (isolated; final follows it). */
static uint32_t lam_alef(uint32_t alef)
{
    switch(alef)
    {
    case 0x0622: return 0xfef5;
    case 0x0623: return 0xfef7;
    case 0x0625: return 0xfef9;
    case 0x0627: return 0xfefb;
    default: return 0;
    }
}

/* The letter next to i towards dir (+1 or -1), marks skipped: its index,
   or -1. */
static long neighbour(const uint32_t* cps, size_t n, size_t i, int dir)
{
    long j = (long)i + dir;
    while(j >= 0 && (size_t)j < n && is_mark(cps[j]))
        j += dir;
    return j >= 0 && (size_t)j < n ? j : -1;
}

/* Each Arabic letter in the form its neighbours give it; returns the new
   count. */
static size_t join(uint32_t* cps, size_t n)
{
    /* [joins the letter before][joins the letter after]: isolated,
       initial, final, medial. */
    static const uint8_t kForm[2][2] = {{0, 2}, {1, 3}};
    uint32_t in[TEXT_MAX];
    memcpy(in, cps, n * sizeof(*in));
    size_t out = 0;
    for(size_t i = 0; i < n; i++)
    {
        uint32_t c = in[i];
        int f = forms(c);
        if(!f || c == TATWEEL)
        {
            cps[out++] = c;
            continue;
        }
        long before = neighbour(in, n, i, -1), after = neighbour(in, n, i, 1);
        int joins_before = f >= 2 && before >= 0 && forms(in[before]) == 4;
        if(c == LAM && after >= 0 && lam_alef(in[after]))
        {
            cps[out++] = lam_alef(in[after]) + (joins_before ? 1 : 0);
            for(size_t k = i + 1; k < (size_t)after; k++) /* the lam's marks */
                cps[out++] = in[k];
            i = (size_t)after;
            continue;
        }
        int joins_after = f == 4 && after >= 0 && forms(in[after]) >= 2;
        cps[out++] = kArabic[c - ARABIC_FIRST].isolated + kForm[joins_before][joins_after];
    }
    return out;
}

/* ------------------------------------------------------------------ */
/* Order                                                               */

/* Bidirectional types (Unicode's names). */
enum bidi
{
    BIDI_L,   /* left to right letter */
    BIDI_R,   /* right to left letter (Hebrew) */
    BIDI_AL,  /* Arabic letter */
    BIDI_EN,  /* European digit */
    BIDI_ES,  /* sign of a number: + - */
    BIDI_ET,  /* after or before a number: % $ ° */
    BIDI_AN,  /* Arabic digit */
    BIDI_CS,  /* within a number: , . : / */
    BIDI_NSM, /* combining mark */
    BIDI_WS,  /* space */
    BIDI_ON   /* other neutral: punctuation, symbols */
};

static enum bidi bidi_class(uint32_t c)
{
    if(c < 0x80)
    {
        if((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))
            return BIDI_L;
        if(c >= '0' && c <= '9')
            return BIDI_EN;
        if(c == '+' || c == '-')
            return BIDI_ES;
        if(c == '#' || c == '$' || c == '%')
            return BIDI_ET;
        if(c == ',' || c == '.' || c == '/' || c == ':')
            return BIDI_CS;
        return c == ' ' || c == '\t' ? BIDI_WS : BIDI_ON;
    }
    if(is_mark(c))
        return BIDI_NSM;
    if(c == 0xa0 || c == 0x060c || c == 0x202f)
        return BIDI_CS;
    if((c >= 0xa2 && c <= 0xa5) || c == 0xb0 || c == 0xb1 || c == 0x066a || (c >= 0x2030 && c <= 0x2034) ||
       c == 0x20ac)
        return BIDI_ET;
    if(c == 0xb2 || c == 0xb3 || c == 0xb9 || (c >= 0x06f0 && c <= 0x06f9))
        return BIDI_EN;
    if((c >= 0x0660 && c <= 0x0669) || c == 0x066b || c == 0x066c)
        return BIDI_AN;
    if(c == 0x2212)
        return BIDI_ES;
    if(c == 0x200e) /* left-to-right mark */
        return BIDI_L;
    if(c == 0x200f) /* right-to-left mark */
        return BIDI_R;
    if(invisible(c))
        return BIDI_ON;
    if((c >= 0x0590 && c <= 0x05ff) || (c >= 0x07c0 && c <= 0x085f) || (c >= 0xfb1d && c <= 0xfb4f))
        return BIDI_R;
    if((c >= 0x0600 && c <= 0x07bf) || (c >= 0x0860 && c <= 0x08ff) || (c >= 0xfb50 && c <= 0xfdff) ||
       (c >= 0xfe70 && c <= 0xfefe))
        return BIDI_AL;
    if((c >= 0x2000 && c <= 0x200a) || c == 0x2028 || c == 0x205f || c == 0x3000)
        return BIDI_WS;
    if((c <= 0xbf && c != 0xaa && c != 0xb5 && c != 0xba) || c == 0xd7 || c == 0xf7 ||
       (c >= 0x2010 && c <= 0x2027) || (c >= 0x2035 && c <= 0x205e) || (c >= 0x2190 && c <= 0x2bff))
        return BIDI_ON;
    return BIDI_L;
}

int text_rtl(const uint32_t* cps, size_t n)
{
    for(size_t i = 0; i < n; i++)
    {
        enum bidi b = bidi_class(cps[i]);
        if(b == BIDI_L)
            return 0;
        if(b == BIDI_R || b == BIDI_AL)
            return 1;
    }
    return 0;
}

/* Numbers and their signs (rules W1 to W7). */
static void resolve_weak(uint8_t* t, size_t n, int rtl)
{
    uint8_t start = rtl ? BIDI_R : BIDI_L;
    for(size_t i = 0; i < n; i++)
        if(t[i] == BIDI_NSM)
            t[i] = i ? t[i - 1] : start;
    /* Digits after an Arabic letter are Arabic numbers. */
    uint8_t strong = start;
    for(size_t i = 0; i < n; i++)
    {
        if(t[i] == BIDI_L || t[i] == BIDI_R || t[i] == BIDI_AL)
            strong = t[i];
        else if(t[i] == BIDI_EN && strong == BIDI_AL)
            t[i] = BIDI_AN;
    }
    for(size_t i = 0; i < n; i++)
        if(t[i] == BIDI_AL)
            t[i] = BIDI_R;
    for(size_t i = 1; i + 1 < n; i++)
    {
        if(t[i] == BIDI_ES && t[i - 1] == BIDI_EN && t[i + 1] == BIDI_EN)
            t[i] = BIDI_EN;
        else if(t[i] == BIDI_CS && t[i - 1] == t[i + 1] && (t[i - 1] == BIDI_EN || t[i - 1] == BIDI_AN))
            t[i] = t[i - 1];
    }
    for(size_t i = 0; i < n;)
    {
        size_t j = i;
        while(j < n && t[j] == BIDI_ET)
            j++;
        if(j > i && ((i > 0 && t[i - 1] == BIDI_EN) || (j < n && t[j] == BIDI_EN)))
            memset(t + i, BIDI_EN, j - i);
        i = j > i ? j : i + 1;
    }
    for(size_t i = 0; i < n; i++)
        if(t[i] == BIDI_ES || t[i] == BIDI_ET || t[i] == BIDI_CS)
            t[i] = BIDI_ON;
    strong = start;
    for(size_t i = 0; i < n; i++)
    {
        if(t[i] == BIDI_L || t[i] == BIDI_R)
            strong = t[i];
        else if(t[i] == BIDI_EN && strong == BIDI_L)
            t[i] = BIDI_L;
    }
}

/* Numbers count as right to left between neutrals. */
static uint8_t direction(uint8_t t)
{
    return t == BIDI_L ? BIDI_L : BIDI_R;
}

/* Spaces and punctuation take the direction around them when both sides
   agree, the line's otherwise (rules N1, N2). */
static void resolve_neutral(uint8_t* t, size_t n, int rtl)
{
    uint8_t line = rtl ? BIDI_R : BIDI_L;
    for(size_t i = 0; i < n;)
    {
        size_t j = i;
        while(j < n && (t[j] == BIDI_WS || t[j] == BIDI_ON))
            j++;
        if(j == i)
        {
            i++;
            continue;
        }
        uint8_t before = i ? direction(t[i - 1]) : line;
        uint8_t after = j < n ? direction(t[j]) : line;
        memset(t + i, before == after ? before : line, j - i);
        i = j;
    }
}

static uint32_t mirrored(uint32_t c)
{
    static const uint32_t kPairs[][2] = {{'(', ')'}, {'[', ']'}, {'{', '}'}, {'<', '>'}, {0xab, 0xbb}, {0x2039, 0x203a}};
    for(size_t i = 0; i < sizeof(kPairs) / sizeof(kPairs[0]); i++)
    {
        if(c == kPairs[i][0])
            return kPairs[i][1];
        if(c == kPairs[i][1])
            return kPairs[i][0];
    }
    return c;
}

static void reverse(uint16_t* order, size_t from, size_t to)
{
    while(from + 1 < to)
    {
        uint16_t x = order[from];
        order[from++] = order[--to];
        order[to] = x;
    }
}

/* From the highest level down to 1, every run at that level or above
   turns around (rule L2); a mark stays after its letter. */
static void reorder(uint16_t* order, const uint8_t* level, const uint8_t* mark, size_t n)
{
    uint8_t top = 0;
    for(size_t i = 0; i < n; i++)
    {
        order[i] = (uint16_t)i;
        if(level[i] > top)
            top = level[i];
    }
    for(uint8_t l = top; l >= 1; l--)
        for(size_t i = 0; i < n;)
        {
            size_t j = i;
            while(j < n && level[order[j]] >= l)
                j++;
            reverse(order, i, j);
            i = j > i ? j : i + 1;
        }
    for(size_t i = 0; i < n;)
    {
        size_t j = i;
        while(j < n && mark[order[j]] && level[order[j]] % 2)
            j++;
        if(j > i && j < n)
            reverse(order, i, j + 1);
        i = j + 1;
    }
}

/* The line without its invisible marks: the new count. */
static size_t drop_invisible(uint32_t* cps, size_t n)
{
    size_t kept = 0;
    for(size_t i = 0; i < n; i++)
        if(!invisible(cps[i]))
            cps[kept++] = cps[i];
    return kept;
}

size_t text_visual(uint32_t* cps, size_t n)
{
    if(n > TEXT_MAX)
        n = TEXT_MAX;
    n = join(cps, n);
    int rtl = text_rtl(cps, n);
    uint8_t t[TEXT_MAX], level[TEXT_MAX], mark[TEXT_MAX], space[TEXT_MAX];
    int mixed = rtl;
    for(size_t i = 0; i < n; i++)
    {
        t[i] = (uint8_t)bidi_class(cps[i]);
        mark[i] = t[i] == BIDI_NSM;
        space[i] = t[i] == BIDI_WS;
        mixed |= t[i] == BIDI_R || t[i] == BIDI_AL || t[i] == BIDI_AN;
    }
    if(!mixed)
        return drop_invisible(cps, n); /* left to right throughout */
    resolve_weak(t, n, rtl);
    resolve_neutral(t, n, rtl);
    for(size_t i = 0; i < n; i++)
    {
        if(rtl)
            level[i] = t[i] == BIDI_R ? 1 : 2;
        else
            level[i] = t[i] == BIDI_L ? 0 : t[i] == BIDI_R ? 1 : 2;
    }
    /* Spaces ending the line take its direction (rule L1). */
    for(size_t i = n; i > 0 && space[i - 1]; i--)
        level[i - 1] = (uint8_t)rtl;
    uint16_t order[TEXT_MAX];
    reorder(order, level, mark, n);
    uint32_t logical[TEXT_MAX];
    memcpy(logical, cps, n * sizeof(*cps));
    for(size_t i = 0; i < n; i++)
        cps[i] = level[order[i]] % 2 ? mirrored(logical[order[i]]) : logical[order[i]];
    return drop_invisible(cps, n);
}

size_t text_decode(const char* utf8, uint32_t* out, size_t max)
{
    const unsigned char* s = (const unsigned char*)utf8;
    size_t len = strlen(utf8), n = 0;
    for(size_t i = 0; i < len && n < max;)
        i += utf8_decode(s + i, len - i, &out[n++]);
    return n;
}
