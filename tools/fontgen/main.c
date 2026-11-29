#include "pfont.h"
#include "ttf.h"
#include "raster.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

typedef struct { uint32_t lo, hi; } range_t;

typedef struct {
    const char* name;
    range_t* ranges;
    int nranges;
} charset_t;

static range_t R_LATIN[]    = {{0x0020, 0x007E}};
static range_t R_LATIN1[]   = {{0x00A0, 0x00FF}};
static range_t R_LATINEXT[] = {{0x0100, 0x017F}};
static range_t R_CYRILLIC[] = {{0x0400, 0x04FF}};
static range_t R_PUNCT[]    = {{0x2000, 0x206F}};
static range_t R_ARROWS[]   = {{0x2190, 0x21FF}};
static range_t R_SYMBOLS[]  = {{0x2600, 0x26FF}};
static range_t R_TECH[]     = {{0x2300, 0x23FF}};
static range_t R_SHAPES[]   = {{0x25A0, 0x25FF}};

static charset_t CHARSETS[] = {
    {"latin",      R_LATIN,     1},
    {"latin1",     R_LATIN1,    1},
    {"latinext-a", R_LATINEXT,  1},
    {"cyrillic",   R_CYRILLIC,  1},
    {"punct",      R_PUNCT,     1},
    {"arrows",     R_ARROWS,    1},
    {"symbols",    R_SYMBOLS,   1},
    {"tech",       R_TECH,      1},
    {"shapes",     R_SHAPES,    1},
    {NULL, NULL, 0}
};

static int parse_charset(const char* s, range_t* out, int max) {
    int n = 0;
    char buf[256];
    strncpy(buf, s, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    char* p = buf;
    while (p && *p) {
        char* comma = strchr(p, ',');
        if (comma) *comma = '\0';
        while (*p == ' ' || *p == '\t') p++;
        char* e = p + strlen(p);
        while (e > p && (e[-1] == ' ' || e[-1] == '\t')) *--e = '\0';

        for (int k = 0; CHARSETS[k].name; k++) {
            if (strcmp(CHARSETS[k].name, p) == 0) {
                for (int r = 0; r < CHARSETS[k].nranges && n < max; r++) {
                    out[n++] = CHARSETS[k].ranges[r];
                }
                break;
            }
        }
        if (!comma) break;
        p = comma + 1;
    }
    return n;
}

static uint8_t* read_file(const char* path, uint32_t* size_out) {
    FILE* fp = fopen(path, "rb");
    if (!fp) return NULL;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0) { fclose(fp); return NULL; }
    uint8_t* buf = malloc((size_t)sz);
    if (!buf) { fclose(fp); return NULL; }
    if (fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
        free(buf);
        fclose(fp);
        return NULL;
    }
    fclose(fp);
    *size_out = (uint32_t)sz;
    return buf;
}

int main(int argc, char** argv) {
    const char* input = NULL;
    const char* output = NULL;
    int px_size = 16;
    int supersample = 4;
    const char* charset_str = "latin,cyrillic";

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-i") == 0 && i + 1 < argc) input = argv[++i];
        else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) output = argv[++i];
        else if (strcmp(argv[i], "-s") == 0 && i + 1 < argc) px_size = atoi(argv[++i]);
        else if (strcmp(argv[i], "--charset") == 0 && i + 1 < argc) charset_str = argv[++i];
        else if (strcmp(argv[i], "--supersample") == 0 && i + 1 < argc) supersample = atoi(argv[++i]);
        else { fprintf(stderr, "unknown arg: %s\n", argv[i]); return 1; }
    }
    if (!input || !output) {
        fprintf(stderr, "usage: fontgen -i <ttf> -o <pfont> -s <px> [--charset ...]\n");
        return 1;
    }

    uint32_t ttf_size = 0;
    uint8_t* ttf_data = read_file(input, &ttf_size);
    if (!ttf_data) { fprintf(stderr, "cannot read %s\n", input); return 1; }

    ttf_font_t font;
    if (ttf_open(&font, ttf_data, ttf_size) != 0) {
        fprintf(stderr, "invalid TTF: %s\n", input);
        free(ttf_data);
        return 1;
    }

    range_t ranges[32];
    int nranges = parse_charset(charset_str, ranges, 32);
    if (nranges == 0) {
        fprintf(stderr, "empty charset\n");
        free(ttf_data);
        return 1;
    }

    int total_cp = 0;
    for (int i = 0; i < nranges; i++) {
        total_cp += (int)(ranges[i].hi - ranges[i].lo + 1);
    }

    int cap = total_cp + 8;
    built_glyph_t* glyphs = calloc((size_t)cap, sizeof(built_glyph_t));
    if (!glyphs) { free(ttf_data); return 1; }

    int n = 0;
    int skipped = 0;
    int has_latin = 0;
    int has_cyrillic = 0;
    int has_greek = 0;

    for (int r = 0; r < nranges; r++) {
        for (uint32_t cp = ranges[r].lo; cp <= ranges[r].hi; cp++) {
            uint16_t gid;
            if (ttf_glyph_index(&font, cp, &gid) != 0) { skipped++; continue; }
            raster_glyph_t rg;
            int rc = raster_glyph(&font, gid, cp, px_size, supersample, &rg);
            if (rc < 0) { skipped++; continue; }
            glyphs[n].g.codepoint = cp;
            glyphs[n].g.advance   = rg.advance;
            glyphs[n].g.bearing_x = rg.bearing_x;
            glyphs[n].g.bearing_y = rg.bearing_y;
            glyphs[n].g.width     = rg.width;
            glyphs[n].g.height    = rg.height;
            glyphs[n].g.data_offset = 0;
            glyphs[n].alpha       = rg.alpha;
            n++;

            if (cp >= 0x0041 && cp <= 0x007A) has_latin = 1;
            if (cp >= 0x0410 && cp <= 0x044F) has_cyrillic = 1;
            if (cp >= 0x0391 && cp <= 0x03C9) has_greek = 1;
        }
    }

    double scale = (double)px_size / (double)font.units_per_em;
    int ascent  = (int)lround((double)font.ascent * scale);
    int descent = (int)lround((double)(-font.descent) * scale);
    int linegap = (int)lround((double)font.line_gap * scale);
    if (linegap < 0) linegap = 0;
    int line_height = ascent + descent + linegap;
    int baseline = ascent;

    int rc = pfont_write(output, px_size, line_height, baseline, glyphs, n);
    for (int i = 0; i < n; i++) free(glyphs[i].alpha);
    free(glyphs);
    free(ttf_data);
    if (rc != 0) { fprintf(stderr, "write failed\n"); return 1; }

    printf("generated %s: %d glyphs, %d px, %d skipped\n",
           output, n, px_size, skipped);
    printf("coverage: latin=%d cyrillic=%d greek=%d\n",
           has_latin, has_cyrillic, has_greek);
    return 0;
}