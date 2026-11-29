#include "pfont.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int cmp_cp(const void* a, const void* b) {
    const built_glyph_t* ga = (const built_glyph_t*)a;
    const built_glyph_t* gb = (const built_glyph_t*)b;
    if (ga->g.codepoint < gb->g.codepoint) return -1;
    if (ga->g.codepoint > gb->g.codepoint) return 1;
    return 0;
}

int pfont_write(const char* path,
                int px_size, int line_height, int baseline,
                built_glyph_t* glyphs, int n) {
    qsort(glyphs, (size_t)n, sizeof(built_glyph_t), cmp_cp);

    uint32_t data_size = 0;
    for (int i = 0; i < n; i++) {
        glyphs[i].g.data_offset = data_size;
        data_size += (uint32_t)glyphs[i].g.width * glyphs[i].g.height;
    }

    FILE* fp = fopen(path, "wb");
    if (!fp) return -1;

    pfont_header_t hdr;
    hdr.magic = PFONT_MAGIC;
    hdr.version = PFONT_VERSION;
    hdr.px_size = px_size;
    hdr.line_height = line_height;
    hdr.baseline = baseline;
    hdr.glyph_count = (uint32_t)n;
    hdr.flags = PFONT_FLAG_ALPHA8;
    hdr.data_size = data_size;

    fwrite(&hdr, sizeof(hdr), 1, fp);
    for (int i = 0; i < n; i++) {
        fwrite(&glyphs[i].g, sizeof(pfont_glyph_t), 1, fp);
    }
    for (int i = 0; i < n; i++) {
        if (glyphs[i].g.width && glyphs[i].g.height && glyphs[i].alpha) {
            fwrite(glyphs[i].alpha, 1,
                   (size_t)glyphs[i].g.width * glyphs[i].g.height, fp);
        }
    }
    fclose(fp);
    return 0;
}