#include "pozitron.h"

poz_block_t* g_poz_heap = NULL;

static int poz_grow_heap(uint32_t bytes) {
    int cur = pozitron_brk(NULL);
    if (cur < 0) return -1;
    uint32_t new_end = (uint32_t)cur + bytes;
    int r = pozitron_brk((void*)new_end);
    if (r < 0) return -1;
    return 0;
}

static int poz_heap_init(void) {
    if (g_poz_heap) return 0;

    int start_i = pozitron_brk(NULL);
    if (start_i < 0) return -1;
    uint32_t start = (uint32_t)start_i;

    if (poz_grow_heap(POZ_HEAP_INITIAL) != 0) return -1;

    poz_block_t* b = (poz_block_t*)start;
    b->size = POZ_HEAP_INITIAL - POZ_HDR_SIZE;
    b->next = NULL;
    b->prev = NULL;
    b->free = 1;
    g_poz_heap = b;
    return 0;
}

static poz_block_t* poz_find_free(uint32_t size) {
    poz_block_t* b = g_poz_heap;
    while (b) {
        if (b->free && b->size >= size) return b;
        b = b->next;
    }
    return NULL;
}

static void poz_split(poz_block_t* b, uint32_t size) {
    if (b->size < size + POZ_HDR_SIZE + 32) return;
    uint32_t new_size = b->size - size - POZ_HDR_SIZE;
    poz_block_t* nb = (poz_block_t*)((uint8_t*)b + POZ_HDR_SIZE + size);
    nb->size = new_size;
    nb->free = 1;
    nb->next = b->next;
    nb->prev = b;
    if (nb->next) nb->next->prev = nb;
    b->size = size;
    b->next = nb;
}

static void poz_merge(poz_block_t* b) {
    if (!b->free) return;
    while (b->next && b->next->free) {
        poz_block_t* nb = b->next;
        b->size += POZ_HDR_SIZE + nb->size;
        b->next = nb->next;
        if (b->next) b->next->prev = b;
    }
    if (b->prev && b->prev->free) {
        poz_block_t* pb = b->prev;
        pb->size += POZ_HDR_SIZE + b->size;
        pb->next = b->next;
        if (b->next) b->next->prev = pb;
    }
}

void* pozitron_malloc(uint32_t size) {
    if (size == 0) return NULL;

    if (poz_heap_init() != 0) return NULL;

    size = (size + POZ_ALIGN - 1) & ~(POZ_ALIGN - 1);

    poz_block_t* b = poz_find_free(size);

    if (!b) {
        uint32_t grow = size + POZ_HDR_SIZE + POZ_HEAP_MIN_GROW;
        grow = (grow + 4095) & ~4095u;

        int cur_i = pozitron_brk(NULL);
        if (cur_i < 0) return NULL;
        uint32_t old_end = (uint32_t)cur_i;

        if (poz_grow_heap(grow) != 0) return NULL;

        poz_block_t* nb = (poz_block_t*)old_end;
        nb->size = grow - POZ_HDR_SIZE;
        nb->free = 1;
        nb->next = NULL;

        poz_block_t* last = g_poz_heap;
        while (last->next) last = last->next;
        nb->prev = last;
        last->next = nb;

        if (last->free) {
            poz_merge(last);
        }

        b = poz_find_free(size);
        if (!b) return NULL;
    }
    if (b->size > size + POZ_HDR_SIZE + 32) {
        poz_split(b, size);
    }
    b->free = 0;
    return (void*)((uint8_t*)b + POZ_HDR_SIZE);
}

void pozitron_free(void* ptr) {
    if (!ptr) return;
    poz_block_t* b = (poz_block_t*)((uint8_t*)ptr - POZ_HDR_SIZE);
    if (b->free) return;   /* double free — игнорируем */
    b->free = 1;
    poz_merge(b);
}

void* pozitron_realloc(void* ptr, uint32_t new_size) {
    if (!ptr) return pozitron_malloc(new_size);
    if (new_size == 0) { pozitron_free(ptr); return NULL; }

    new_size = (new_size + POZ_ALIGN - 1) & ~(POZ_ALIGN - 1);

    poz_block_t* b = (poz_block_t*)((uint8_t*)ptr - POZ_HDR_SIZE);

    if (new_size <= b->size) {
        if (b->size > new_size + POZ_HDR_SIZE + 32) {
            poz_split(b, new_size);
        }
        return ptr;
    }
    if (b->next && b->next->free) {
        uint32_t combined = b->size + POZ_HDR_SIZE + b->next->size;
        if (combined >= new_size) {
            poz_block_t* nb = b->next;
            b->size = combined;
            b->next = nb->next;
            if (b->next) b->next->prev = b;

            if (b->size > new_size + POZ_HDR_SIZE + 32) {
                poz_split(b, new_size);
            }
            return ptr;
        }
    }
    void* np = pozitron_malloc(new_size);
    if (!np) return NULL;
    uint32_t copy = (b->size < new_size) ? b->size : new_size;
    uint8_t* d = (uint8_t*)np;
    uint8_t* s = (uint8_t*)ptr;
    for (uint32_t i = 0; i < copy; i++) d[i] = s[i];
    pozitron_free(ptr);
    return np;
}