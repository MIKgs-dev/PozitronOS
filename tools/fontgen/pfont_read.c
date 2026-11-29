#include "pfont_read.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int pfont_load(const char* path, loaded_font_t* out) {
    memset(out, 0, sizeof(*out));
    FILE* fp = fopen(path, "rb");
    if (!fp) return -1;
    if (fread(&out->hdr, sizeof(out->hdr), 1, fp) != 1) {
        fclose(fp);
        return -1;
    }
    if (out->hdr.magic != PFONT_MAGIC) {
        fclose(fp);
        return -1;
    }
    out->glyphs = malloc(sizeof(pfont_glyph_t) * out->hdr.glyph_count);
    if (!out->glyphs) { fclose(fp); return -1; }
    if (fread(out->glyphs, sizeof(pfont_glyph_t), out->hdr.glyph_count, fp)
        != out->hdr.glyph_count) {
        free(out->glyphs);
        fclose(fp);
        return -1;
    }
    out->data = malloc(out->hdr.data_size ? out->hdr.data_size : 1);
    if (!out->data) { free(out->glyphs); fclose(fp); return -1; }
    if (out->hdr.data_size &&
        fread(out->data, 1, out->hdr.data_size, fp) != out->hdr.data_size) {
        free(out->data);
        free(out->glyphs);
        fclose(fp);
        return -1;
    }
    fclose(fp);
    return 0;
}

void pfont_unload(loaded_font_t* f) {
    free(f->glyphs);
    free(f->data);
    memset(f, 0, sizeof(*f));
}

const pfont_glyph_t* pfont_find(const loaded_font_t* f, uint32_t cp) {
    int lo = 0;
    int hi = (int)f->hdr.glyph_count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (f->glyphs[mid].codepoint == cp) return &f->glyphs[mid];
        if (f->glyphs[mid].codepoint < cp) lo = mid + 1;
        else hi = mid - 1;
    }
    return NULL;
}