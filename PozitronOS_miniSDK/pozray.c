#include "pozitron.h"
#include "pozlib.h"
#include <stdint.h>
#include <stddef.h>

/* 16.16 fixed-point helpers */
#define FP_SHIFT       16
#define FP_ONE         (1 << FP_SHIFT)
#define INT_TO_FP(x)   ((int32_t)(x) << FP_SHIFT)
#define FP_TO_INT(x)   ((int32_t)((x) >> FP_SHIFT))
#define FP_MUL(a, b)   ((int32_t)(((int64_t)(a) * (int64_t)(b)) >> FP_SHIFT))
#define FP_DIV(a, b)   ((b) != 0 ? (int32_t)((((int64_t)(a)) << FP_SHIFT) / (int64_t)(b)) : 0)

#define MAP_W          48
#define MAP_H          48
#define TEX_COUNT      12
#define TEX_W          64
#define TEX_H          64
#define TEX_MASK       63
#define SHADE_LEVELS   16

#define DEF_WIN_W      860
#define DEF_WIN_H      540
#define MIN_WIN_W      480
#define MIN_WIN_H      320
#define TARGET_MS      16

/*
 * Map legend:
 * 0  = street / plaza / bridge deck
 * 1  = damp concrete wall / low barrier
 * 2  = grim brick building
 * 3  = rusted industrial container / warehouse
 * 4  = dark shuttered facade / grates
 * 5  = high-rise tower facade (tall building)
 * 6  = lever OFF
 * 7  = lever ON
 * 8  = sliding blast door / hatch
 * 9  = main north gate
 * 10 = elevated terrace / bridge support block
 */
static uint8_t g_map[MAP_H][MAP_W];
/* Ground elevation per cell in world units (0.0 = street, 0.35 = raised terrace/bridge) */
static float   g_floor_h[MAP_H][MAP_W];
/* Building/wall height multiplier per cell (1.0 = normal wall, 2.2..3.2 = high-rise towers) */
static float   g_wall_h[MAP_H][MAP_W];

static uint32_t g_tex_base[TEX_COUNT][TEX_H][TEX_W];
static uint32_t* g_tex_shaded[TEX_COUNT][SHADE_LEVELS];

typedef struct {
    int mx, my;
    uint8_t open;
    float anim;
} door_t;

#define MAX_DOORS 8

typedef struct {
    int window_id;
    uint32_t win_w, win_h;
    uint32_t client_w, client_h;
    uint32_t render_w, render_h;
    uint32_t res_scale;

    poz_fb_t render_fb;
    poz_fb_t out_fb;

    /* Player transform & verticality */
    float pos_x, pos_y;
    float z_pos, z_vel;
    float ground_z;
    float landing_bob;
    float angle;     /* yaw in radians */
    float pitch;     /* vertical look offset (-0.65 .. +0.65) */
    float dir_x, dir_y;
    float plane_x, plane_y;

    /* Objective state (no markers on map!) */
    uint8_t lever1_on;
    uint8_t lever2_on;
    uint8_t gate_open;
    float   gate_anim;
    uint8_t escaped;
    char    status_msg[96];

    door_t doors[MAX_DOORS];
    int door_count;

    /* Input state + watchdog timestamps against stuck keys */
    uint8_t  key_w, key_s, key_a, key_d;
    uint8_t  key_left, key_right, key_up_look, key_down_look, key_shift;
    uint64_t ts_w, ts_s, ts_a, ts_d;
    uint64_t ts_left, ts_right, ts_up_look, ts_down_look, ts_shift;

    uint8_t  mouse_right_down;
    int32_t  last_mouse_x, last_mouse_y;
    uint8_t  mouse_init;

    /* Telemetry */
    uint32_t fps;
    uint32_t frame_ms;
    uint32_t ray_us;
    uint32_t floor_us;
    uint32_t hud_us;
    uint32_t dda_steps;
    uint8_t  show_hud;
    uint8_t  show_minimap;

    uint64_t fps_accum_ns;
    uint32_t fps_frames;
} game_t;

static game_t g_game;

static uint64_t now_ns(void) {
    uint64_t ns = pozitron_get_ns();
    if (ns > 0) return ns;
    return (uint64_t)pozitron_get_ticks() * 1000000ULL;
}

static uint32_t shade_color(uint32_t c, int shade) {
    if (shade < 0) shade = 0;
    if (shade >= SHADE_LEVELS) shade = SHADE_LEVELS - 1;
    int mul = 256 - shade * 16;
    if (mul < 10) mul = 10;
    uint32_t r = (((c >> 16) & 0xFFu) * (uint32_t)mul) >> 8;
    uint32_t g = (((c >>  8) & 0xFFu) * (uint32_t)mul) >> 8;
    uint32_t b = (((c      ) & 0xFFu) * (uint32_t)mul) >> 8;
    return (r << 16) | (g << 8) | b;
}

static void set_status(const char* s) {
    poz_strncpy(g_game.status_msg, s, sizeof(g_game.status_msg) - 1);
    g_game.status_msg[sizeof(g_game.status_msg) - 1] = '\0';
}

static void build_textures(void) {
    for (int y = 0; y < TEX_H; y++) {
        for (int x = 0; x < TEX_W; x++) {
            /* 1: Damp concrete with rain streaks & cracks */
            int by = y & 15;
            int bx = (x + ((y >> 4) & 1) * 16) & 31;
            int streak = ((x * 19 + y * 3) & 63);
            uint32_t c1 = (bx == 0 || by == 0) ? 0x2B3037u : 0x676F7Au;
            if (streak < 2 && y > 4) c1 = 0x454C56u;
            if (x == ((y * 5 + 11) & 63) && y > 16 && y < 48) c1 = 0x22262Bu;
            g_tex_base[1][y][x] = c1;

            /* 2: Grim brick building with recessed dark windows */
            int row = y >> 3;
            int col = (x + (row & 1) * 8) >> 4;
            uint32_t c2 = ((row + col) & 1) ? 0x5B3A33u : 0x4D302Au;
            if ((y & 7) == 0 || (x & 15) == 0) c2 = 0x271A17u;
            if (x >= 16 && x < 48 && y >= 12 && y < 42) {
                int sill = (y == 41);
                int mullion = (x == 31 || x == 32 || y == 26);
                c2 = sill ? 0x6E747Cu : (mullion ? 0x383D44u : 0x13171Cu);
            }
            g_tex_base[2][y][x] = c2;

            /* 3: Rusted corrugated metal / industrial container */
            int rib = x & 7;
            uint32_t c3 = (rib < 3) ? 0x7E482Bu : ((rib < 6) ? 0x5C331Du : 0x3C2012u);
            if (((x * 13 + y * 17) & 31) == 0) c3 = 0x3C564Bu;
            if (y < 3 || y >= TEX_H - 3) c3 = 0x291810u;
            g_tex_base[3][y][x] = c3;

            /* 4: Dark shuttered facade / grates */
            uint32_t c4 = 0x292F36u;
            if (y >= 8 && y < 56 && x >= 8 && x < 56) {
                c4 = (y & 3) ? 0x161A1Eu : 0x4A535Cu;
                if ((x & 7) == 0) c4 = 0x353B42u;
            }
            g_tex_base[4][y][x] = c4;

            /* 5: High-rise tower facade (grid of windows + vertical ribs) */
            int win_x = x & 15;
            int win_y = y & 15;
            uint32_t c5 = 0x3A424Cu;
            if (x < 3 || x >= TEX_W - 3) c5 = 0x23282Fu;
            if (win_x >= 4 && win_x < 12 && win_y >= 3 && win_y < 12) {
                /* occasional dim interior window */
                int lit = (((x >> 4) * 7 + (y >> 4) * 13) & 15) == 0;
                c5 = lit ? 0x6D6346u : 0x141920u;
            } else if (win_y == 15) {
                c5 = 0x262B33u;
            }
            g_tex_base[5][y][x] = c5;

            /* 6: Lever OFF */
            uint32_t c6 = 0x383E46u;
            if (x >= 12 && x < 52 && y >= 12 && y < 52) {
                c6 = 0x22262Bu;
                if (x >= 28 && x < 36 && y >= 24 && y < 48) c6 = 0xA37E22u;
                if (x >= 24 && x < 40 && y >= 20 && y < 27) c6 = 0xD1A02Cu;
            }
            g_tex_base[6][y][x] = c6;

            /* 7: Lever ON */
            uint32_t c7 = 0x383E46u;
            if (x >= 12 && x < 52 && y >= 12 && y < 52) {
                c7 = 0x22262Bu;
                if (x >= 28 && x < 36 && y >= 16 && y < 40) c7 = 0x37C468u;
                if (x >= 24 && x < 40 && y >= 12 && y < 19) c7 = 0x6CF59Bu;
            }
            g_tex_base[7][y][x] = c7;

            /* 8: Sliding door / hatch */
            uint32_t c8 = 0x454E58u;
            if (x < 3 || x >= TEX_W - 3 || y < 3 || y >= TEX_H - 3) c8 = 0x22262Bu;
            else if ((y & 15) == 0) c8 = 0x2A3038u;
            else if (x >= 26 && x < 38 && y >= 26 && y < 38) c8 = 0x7E8996u;
            g_tex_base[8][y][x] = c8;

            /* 9: Main North Gate */
            uint32_t c9 = 0x323840u;
            if ((x & 7) == 0) c9 = 0x191D22u;
            if (y == 16 || y == 32 || y == 48) c9 = 0x555E6Bu;
            if (y >= 26 && y < 38 && x >= 12 && x < 52) {
                c9 = (g_game.lever1_on && g_game.lever2_on) ? 0x3AD472u : 0xC4473Bu;
            }
            g_tex_base[9][y][x] = c9;

            /* 10: Elevated terrace / bridge deck block */
            uint32_t c10 = 0x525A65u;
            if (y < 6 || y >= TEX_H - 6) c10 = 0x2C3138u;
            else if ((x & 15) == 0) c10 = 0x373D46u;
            g_tex_base[10][y][x] = c10;

            /* 11: Street / plaza paving detail texture */
            uint32_t c11 = 0x31363Du;
            if (x == 0 || y == 0) c11 = 0x23272Cu;
            else if (((x * 17 + y * 29) & 63) == 0) c11 = 0x262B31u;
            g_tex_base[11][y][x] = c11;
        }
    }
}

static void rebuild_shaded_textures(void) {
    uint32_t gate_col = (g_game.lever1_on && g_game.lever2_on) ? 0x3AD472u : 0xC4473Bu;
    for (int y = 26; y < 38; y++) {
        for (int x = 12; x < 52; x++) {
            g_tex_base[9][y][x] = gate_col;
        }
    }

    for (int t = 1; t < TEX_COUNT; t++) {
        for (int s = 0; s < SHADE_LEVELS; s++) {
            if (!g_tex_shaded[t][s]) {
                g_tex_shaded[t][s] = (uint32_t*)pozitron_malloc(TEX_W * TEX_H * sizeof(uint32_t));
            }
            if (!g_tex_shaded[t][s]) continue;
            for (int y = 0; y < TEX_H; y++) {
                for (int x = 0; x < TEX_W; x++) {
                    g_tex_shaded[t][s][y * TEX_W + x] = shade_color(g_tex_base[t][y][x], s);
                }
            }
        }
    }
}

static void free_textures(void) {
    for (int t = 1; t < TEX_COUNT; t++) {
        for (int s = 0; s < SHADE_LEVELS; s++) {
            if (g_tex_shaded[t][s]) {
                pozitron_free(g_tex_shaded[t][s]);
                g_tex_shaded[t][s] = NULL;
            }
        }
    }
}

static void place_tower(int x0, int y0, int w, int h, uint8_t tex, float height_scale) {
    for (int y = y0; y < y0 + h && y < MAP_H - 1; y++) {
        for (int x = x0; x < x0 + w && x < MAP_W - 1; x++) {
            if (x > 0 && y > 0) {
                g_map[y][x] = tex;
                g_wall_h[y][x] = height_scale;
            }
        }
    }
}

static void place_terrace(int x0, int y0, int w, int h, float elev) {
    for (int y = y0; y < y0 + h && y < MAP_H - 1; y++) {
        for (int x = x0; x < x0 + w && x < MAP_W - 1; x++) {
            if (x > 0 && y > 0 && g_map[y][x] == 0) {
                g_floor_h[y][x] = elev;
            }
        }
    }
}

static void update_dir_vectors(void) {
    float ca = poz_cos(g_game.angle);
    float sa = poz_sin(g_game.angle);
    g_game.dir_x = ca;
    g_game.dir_y = sa;
    g_game.plane_x = -sa * 0.68f;
    g_game.plane_y =  ca * 0.68f;
}

static void init_world_state(void) {
    poz_memset(g_map, 0, sizeof(g_map));
    for (int y = 0; y < MAP_H; y++) {
        for (int x = 0; x < MAP_W; x++) {
            g_floor_h[y][x] = 0.0f;
            g_wall_h[y][x]  = 1.0f;
        }
    }

    /* Perimeter walls & high-rise towers */
    for (int x = 0; x < MAP_W; x++) {
        g_map[0][x] = 5; g_wall_h[0][x] = 2.4f;
        g_map[MAP_H - 1][x] = 1; g_wall_h[MAP_H - 1][x] = 1.3f;
    }
    for (int y = 0; y < MAP_H; y++) {
        g_map[y][0] = 5; g_wall_h[y][0] = 2.4f;
        g_map[y][MAP_W - 1] = 5; g_wall_h[y][MAP_W - 1] = 2.4f;
    }

    /* Separate high-rise blocks & urban buildings with open avenues between them */
    /* North-West high-rises */
    place_tower(4,  4,  5, 5, 5, 2.8f);
    place_tower(12, 3,  4, 4, 2, 1.9f);
    place_tower(19, 4,  6, 5, 5, 3.1f);

    /* North-East high-rises & industrial yard */
    place_tower(28, 3,  5, 5, 5, 2.7f);
    place_tower(36, 4,  7, 6, 3, 1.5f);

    /* Central district blocks with cross-streets and passages */
    place_tower(5,  13, 6, 5, 2, 1.8f);
    place_tower(14, 12, 5, 4, 4, 1.4f);
    place_tower(22, 13, 6, 6, 5, 2.9f);
    place_tower(32, 13, 5, 5, 2, 2.1f);
    place_tower(40, 14, 5, 6, 5, 2.6f);

    /* South-West & South-Central blocks */
    place_tower(4,  23, 6, 6, 5, 2.5f);
    place_tower(13, 22, 5, 5, 3, 1.4f);
    place_tower(21, 24, 6, 5, 2, 1.8f);

    /* South-East blocks */
    place_tower(30, 23, 6, 6, 5, 3.0f);
    place_tower(39, 24, 5, 5, 4, 1.6f);

    /* Low barriers & street dividers */
    place_tower(11, 8,  2, 1, 1, 0.75f);
    place_tower(26, 9,  1, 3, 1, 0.80f);
    place_tower(11, 18, 3, 1, 1, 0.70f);
    place_tower(28, 19, 2, 1, 1, 0.75f);
    place_tower(18, 30, 4, 1, 1, 0.75f);

    /* Raised terraces / bridges / steps (terrain unevenness) */
    place_terrace(12, 16, 8, 4, 0.25f);  /* central raised plaza */
    place_terrace(15, 17, 2, 2, 0.45f);  /* higher central step */
    place_terrace(29, 9,  6, 3, 0.25f);  /* east terrace */
    place_terrace(6,  20, 5, 2, 0.22f);  /* west platform */

    /* Sliding doors on select passages */
    g_game.door_count = 0;
    const int dcoords[4][2] = { {11, 15}, {20, 10}, {29, 18}, {15, 28} };
    for (int i = 0; i < 4; i++) {
        int dx = dcoords[i][0];
        int dy = dcoords[i][1];
        g_map[dy][dx] = 8;
        g_wall_h[dy][dx] = 1.15f;
        g_game.doors[g_game.door_count].mx = dx;
        g_game.doors[g_game.door_count].my = dy;
        g_game.doors[g_game.door_count].open = 0;
        g_game.doors[g_game.door_count].anim = 0.0f;
        g_game.door_count++;
    }

    /* Two levers hidden in different corners/yards of the district */
    g_map[6][2]   = 6; g_wall_h[6][2]   = 1.0f; /* Lever 1 (NW yard) */
    g_map[27][44] = 6; g_wall_h[27][44] = 1.0f; /* Lever 2 (SE alley) */

    /* Main North Gate at (23, 0) & (24, 0) */
    g_map[0][23] = 9; g_wall_h[0][23] = 1.5f;
    g_map[0][24] = 9; g_wall_h[0][24] = 1.5f;

    g_game.lever1_on = 0;
    g_game.lever2_on = 0;
    g_game.gate_open = 0;
    g_game.gate_anim = 0.0f;
    g_game.escaped   = 0;

    /* Start on South boulevard looking North into the district */
    g_game.pos_x = 23.5f;
    g_game.pos_y = 43.0f;
    g_game.z_pos = 0.0f;
    g_game.z_vel = 0.0f;
    g_game.ground_z = 0.0f;
    g_game.landing_bob = 0.0f;
    g_game.angle = -1.5707963f;
    g_game.pitch = 0.04f;
    update_dir_vectors();

    rebuild_shaded_textures();
    set_status("Explore district, find 2 levers [E] for North Gate. [SPACE] jump.");
}

static float get_floor_at(float x, float y) {
    int mx = (int)x;
    int my = (int)y;
    if (mx < 0 || my < 0 || mx >= MAP_W || my >= MAP_H) return 0.0f;
    return g_floor_h[my][mx];
}

static int is_cell_solid(int mx, int my, float cur_z) {
    if (mx < 0 || my < 0 || mx >= MAP_W || my >= MAP_H) return 1;
    uint8_t t = g_map[my][mx];
    if (t == 0) {
        /* Allow stepping/jumping onto moderate elevation changes */
        float fh = g_floor_h[my][mx];
        if (fh - cur_z > 0.55f) return 1;
        return 0;
    }
    if (t == 8) {
        for (int i = 0; i < g_game.door_count; i++) {
            if (g_game.doors[i].mx == mx && g_game.doors[i].my == my) {
                return g_game.doors[i].anim < 0.75f ? 1 : 0;
            }
        }
    }
    if (t == 9) {
        return g_game.gate_anim < 0.75f ? 1 : 0;
    }
    return 1;
}

static int can_stand_at(float x, float y, float cur_z) {
    const float r = 0.22f;
    int x0 = (int)(x - r);
    int x1 = (int)(x + r);
    int y0 = (int)(y - r);
    int y1 = (int)(y + r);
    return !is_cell_solid(x0, y0, cur_z) &&
           !is_cell_solid(x1, y0, cur_z) &&
           !is_cell_solid(x0, y1, cur_z) &&
           !is_cell_solid(x1, y1, cur_z);
}

static void trigger_jump(void) {
    float eff_z = g_game.z_pos - g_game.ground_z;
    if (eff_z <= 0.03f && g_game.z_vel == 0.0f) {
        g_game.z_vel = 4.9f;
    }
}

static void interact_in_front(void) {
    for (float dist = 0.6f; dist <= 1.55f; dist += 0.25f) {
        int tx = (int)(g_game.pos_x + g_game.dir_x * dist);
        int ty = (int)(g_game.pos_y + g_game.dir_y * dist);
        if (tx < 0 || ty < 0 || tx >= MAP_W || ty >= MAP_H) continue;

        uint8_t t = g_map[ty][tx];
        if (t == 6) {
            g_map[ty][tx] = 7;
            if (!g_game.lever1_on) g_game.lever1_on = 1;
            else g_game.lever2_on = 1;
            rebuild_shaded_textures();
            int cnt = (g_game.lever1_on ? 1 : 0) + (g_game.lever2_on ? 1 : 0);
            set_status(cnt >= 2
                ? "Both levers ON! North Gate unlocked."
                : "Lever activated! 1 lever remaining.");
            return;
        }
        if (t == 8) {
            for (int i = 0; i < g_game.door_count; i++) {
                if (g_game.doors[i].mx == tx && g_game.doors[i].my == ty) {
                    g_game.doors[i].open = !g_game.doors[i].open;
                    set_status(g_game.doors[i].open ? "Door opened." : "Door closed.");
                    return;
                }
            }
        }
        if (t == 9) {
            if (g_game.lever1_on && g_game.lever2_on) {
                g_game.gate_open = !g_game.gate_open;
                set_status(g_game.gate_open
                    ? "North Gate OPEN! Walk through."
                    : "North Gate closed.");
            } else {
                set_status("Gate LOCKED! Find and pull both levers.");
            }
            return;
        }
    }
    set_status("Nothing interactive right in front.");
}

static void release_all_movement_keys(void) {
    g_game.key_w = 0;
    g_game.key_s = 0;
    g_game.key_a = 0;
    g_game.key_d = 0;
    g_game.key_left = 0;
    g_game.key_right = 0;
    g_game.key_up_look = 0;
    g_game.key_down_look = 0;
    g_game.key_shift = 0;
}

static void update_world_and_player(float dt) {
    if (dt > 0.1f) dt = 0.1f;

    /* Watchdog: if no repeat/down event arrives for >240ms, clear stuck key */
    uint64_t now = now_ns();
    const uint64_t KEY_HOLD_TIMEOUT_NS = 240000000ULL;
    if (g_game.key_w         && (now - g_game.ts_w)         > KEY_HOLD_TIMEOUT_NS) g_game.key_w = 0;
    if (g_game.key_s         && (now - g_game.ts_s)         > KEY_HOLD_TIMEOUT_NS) g_game.key_s = 0;
    if (g_game.key_a         && (now - g_game.ts_a)         > KEY_HOLD_TIMEOUT_NS) g_game.key_a = 0;
    if (g_game.key_d         && (now - g_game.ts_d)         > KEY_HOLD_TIMEOUT_NS) g_game.key_d = 0;
    if (g_game.key_left      && (now - g_game.ts_left)      > KEY_HOLD_TIMEOUT_NS) g_game.key_left = 0;
    if (g_game.key_right     && (now - g_game.ts_right)     > KEY_HOLD_TIMEOUT_NS) g_game.key_right = 0;
    if (g_game.key_up_look   && (now - g_game.ts_up_look)   > KEY_HOLD_TIMEOUT_NS) g_game.key_up_look = 0;
    if (g_game.key_down_look && (now - g_game.ts_down_look) > KEY_HOLD_TIMEOUT_NS) g_game.key_down_look = 0;
    if (g_game.key_shift     && (now - g_game.ts_shift)     > KEY_HOLD_TIMEOUT_NS) g_game.key_shift = 0;

    window_info_t wi;
    if (pozitron_get_window_info(g_game.window_id, &wi) == 0) {
        if (!wi.is_focused) {
            release_all_movement_keys();
        }
    }

    /* Doors & main gate animation */
    for (int i = 0; i < g_game.door_count; i++) {
        door_t* d = &g_game.doors[i];
        if (d->open && d->anim < 1.0f) {
            d->anim += dt * 2.5f;
            if (d->anim > 1.0f) d->anim = 1.0f;
        } else if (!d->open && d->anim > 0.0f) {
            d->anim -= dt * 2.5f;
            if (d->anim < 0.0f) d->anim = 0.0f;
        }
    }

    if (g_game.gate_open && g_game.gate_anim < 1.0f) {
        g_game.gate_anim += dt * 1.4f;
        if (g_game.gate_anim > 1.0f) g_game.gate_anim = 1.0f;
    } else if (!g_game.gate_open && g_game.gate_anim > 0.0f) {
        g_game.gate_anim -= dt * 1.4f;
        if (g_game.gate_anim < 0.0f) g_game.gate_anim = 0.0f;
    }

    /* Pitch look up/down */
    float pitch_speed = 1.15f * dt;
    if (g_game.key_up_look)   g_game.pitch += pitch_speed;
    if (g_game.key_down_look) g_game.pitch -= pitch_speed;
    if (g_game.pitch >  0.60f) g_game.pitch =  0.60f;
    if (g_game.pitch < -0.60f) g_game.pitch = -0.60f;

    /* Yaw turn */
    float rot_speed = 2.25f * dt;
    if (g_game.key_left)  { g_game.angle -= rot_speed; update_dir_vectors(); }
    if (g_game.key_right) { g_game.angle += rot_speed; update_dir_vectors(); }

    /* Horizontal movement */
    float move_speed = (g_game.key_shift ? 5.6f : 3.5f) * dt;
    float mx = 0.0f, my = 0.0f;
    if (g_game.key_w) { mx += g_game.dir_x; my += g_game.dir_y; }
    if (g_game.key_s) { mx -= g_game.dir_x; my -= g_game.dir_y; }
    if (g_game.key_a) { mx += g_game.dir_y; my -= g_game.dir_x; }
    if (g_game.key_d) { mx -= g_game.dir_y; my += g_game.dir_x; }

    if (mx != 0.0f || my != 0.0f) {
        float len = poz_sqrt(mx * mx + my * my);
        if (len > 0.0001f) {
            mx = (mx / len) * move_speed;
            my = (my / len) * move_speed;
        }
        float nx = g_game.pos_x + mx;
        float ny = g_game.pos_y + my;
        if (can_stand_at(nx, g_game.pos_y, g_game.z_pos)) g_game.pos_x = nx;
        if (can_stand_at(g_game.pos_x, ny, g_game.z_pos)) g_game.pos_y = ny;
    }

    /* Ground elevation & jump/gravity */
    float target_ground = get_floor_at(g_game.pos_x, g_game.pos_y);
    if (target_ground > g_game.ground_z + 0.01f) {
        g_game.ground_z += dt * 4.0f;
        if (g_game.ground_z > target_ground) g_game.ground_z = target_ground;
    } else if (target_ground < g_game.ground_z - 0.01f) {
        g_game.ground_z -= dt * 5.0f;
        if (g_game.ground_z < target_ground) g_game.ground_z = target_ground;
    } else {
        g_game.ground_z = target_ground;
    }

    if (g_game.z_pos > g_game.ground_z || g_game.z_vel != 0.0f) {
        g_game.z_pos += g_game.z_vel * dt;
        g_game.z_vel -= 14.0f * dt;
        if (g_game.z_pos <= g_game.ground_z) {
            g_game.z_pos = g_game.ground_z;
            g_game.landing_bob = -0.11f;
            g_game.z_vel = 0.0f;
        }
    } else {
        g_game.z_pos = g_game.ground_z;
    }

    if (g_game.landing_bob < 0.0f) {
        g_game.landing_bob += dt * 0.70f;
        if (g_game.landing_bob > 0.0f) g_game.landing_bob = 0.0f;
    }

    /* Escape check */
    if (!g_game.escaped && g_game.pos_y < 0.9f &&
        g_game.pos_x >= 22.8f && g_game.pos_x <= 25.2f) {
        g_game.escaped = 1;
        set_status("LEFT THE DISTRICT! Press [R] to start over.");
    }
}

static int realloc_buffers(void) {
    uint32_t cw = g_game.client_w ? g_game.client_w : DEF_WIN_W;
    uint32_t ch = g_game.client_h ? g_game.client_h : DEF_WIN_H;
    uint32_t sc = g_game.res_scale;
    if (sc < 1) sc = 1;
    if (sc > 4) sc = 4;

    uint32_t rw = cw / sc;
    uint32_t rh = ch / sc;
    if (rw < 160) rw = 160;
    if (rh < 100) rh = 100;

    g_game.render_w = rw;
    g_game.render_h = rh;

    if (poz_fb_resize(&g_game.render_fb, rw, rh) != 0) return -1;
    if (poz_fb_resize(&g_game.out_fb, cw, ch) != 0) return -1;
    return 0;
}

static void check_window_resize(void) {
    window_info_t wi;
    if (pozitron_get_window_info(g_game.window_id, &wi) != 0) return;
    uint32_t nw = wi.width, nh = wi.height;
    if (nw < MIN_WIN_W) nw = MIN_WIN_W;
    if (nh < MIN_WIN_H) nh = MIN_WIN_H;
    if (nw != g_game.win_w || nh != g_game.win_h ||
        wi.client_width != g_game.client_w || wi.client_height != g_game.client_h) {
        g_game.win_w = nw;
        g_game.win_h = nh;
        g_game.client_w = wi.client_width ? wi.client_width : nw;
        g_game.client_h = wi.client_height ? wi.client_height : nh;
        realloc_buffers();
    }
}

static int get_horizon_px(int h) {
    float v_shift = (g_game.pitch + (g_game.z_pos + g_game.landing_bob) * 0.35f) * 0.55f * (float)h;
    int hy = (h >> 1) + (int)v_shift;
    if (hy < 24) hy = 24;
    if (hy > h - 24) hy = h - 24;
    return hy;
}

static void render_floor_and_sky(void) {
    int w = (int)g_game.render_w;
    int h = (int)g_game.render_h;
    int horizon = get_horizon_px(h);
    uint32_t* px = g_game.render_fb.pixels;

    float ray_dir_x0 = g_game.dir_x - g_game.plane_x;
    float ray_dir_y0 = g_game.dir_y - g_game.plane_y;
    float ray_dir_x1 = g_game.dir_x + g_game.plane_x;
    float ray_dir_y1 = g_game.dir_y + g_game.plane_y;

    float pos_z = 0.5f * (float)h;

    /* Ground & raised terraces below horizon */
    for (int y = horizon + 1; y < h; y++) {
        int p = y - horizon;
        if (p <= 0) continue;
        float row_dist = pos_z / (float)p;
        int shade = (int)(row_dist * 0.55f);
        if (shade >= SHADE_LEVELS) shade = SHADE_LEVELS - 1;

        float step_x = row_dist * (ray_dir_x1 - ray_dir_x0) / (float)w;
        float step_y = row_dist * (ray_dir_y1 - ray_dir_y0) / (float)w;
        float fx = g_game.pos_x + row_dist * ray_dir_x0;
        float fy = g_game.pos_y + row_dist * ray_dir_y0;

        uint32_t* row = px + y * w;
        for (int x = 0; x < w; x++) {
            int cx = (int)fx;
            int cy = (int)fy;
            int tx = (int)((fx - (float)cx) * TEX_W) & TEX_MASK;
            int ty = (int)((fy - (float)cy) * TEX_H) & TEX_MASK;
            fx += step_x;
            fy += step_y;

            float fh = (cx >= 0 && cy >= 0 && cx < MAP_W && cy < MAP_H) ? g_floor_h[cy][cx] : 0.0f;
            if (fh > 0.05f) {
                /* Raised platform / terrace */
                uint32_t pcol = (tx < 2 || ty < 2) ? 0x2F353Eu : 0x565F6Bu;
                row[x] = shade_color(pcol, shade);
            } else {
                row[x] = g_tex_shaded[11][shade][ty * TEX_W + tx];
            }
        }
    }

    /* Overcast sky above horizon */
    for (int y = 0; y < horizon; y++) {
        int p = horizon - y;
        if (p <= 0) continue;
        float row_dist = pos_z / (float)p;
        int shade = (int)(row_dist * 0.35f);
        if (shade >= SHADE_LEVELS) shade = SHADE_LEVELS - 1;

        float step_x = row_dist * (ray_dir_x1 - ray_dir_x0) / (float)w;
        float step_y = row_dist * (ray_dir_y1 - ray_dir_y0) / (float)w;
        float fx = g_game.pos_x + row_dist * ray_dir_x0;
        float fy = g_game.pos_y + row_dist * ray_dir_y0;

        uint32_t* row = px + y * w;
        for (int x = 0; x < w; x++) {
            int cx = (int)fx;
            int cy = (int)fy;
            fx += step_x;
            fy += step_y;

            int band = ((cx * 7 + cy * 13 + (y >> 3)) & 7);
            uint32_t sky = (band == 0) ? 0x262D36u : ((band < 4) ? 0x36404Cu : 0x424E5Cu);
            row[x] = shade_color(sky, shade);
        }
    }
}

static void render_buildings_dda(void) {
    int w = (int)g_game.render_w;
    int h = (int)g_game.render_h;
    int horizon = get_horizon_px(h);
    uint32_t* px = g_game.render_fb.pixels;

    int32_t pos_x_fp = (int32_t)(g_game.pos_x * (float)FP_ONE);
    int32_t pos_y_fp = (int32_t)(g_game.pos_y * (float)FP_ONE);
    uint32_t steps_total = 0;

    for (int x = 0; x < w; x++) {
        float camera_x = 2.0f * (float)x / (float)w - 1.0f;
        float ray_dir_x = g_game.dir_x + g_game.plane_x * camera_x;
        float ray_dir_y = g_game.dir_y + g_game.plane_y * camera_x;

        int32_t rdx_fp = (int32_t)(ray_dir_x * (float)FP_ONE);
        int32_t rdy_fp = (int32_t)(ray_dir_y * (float)FP_ONE);

        int map_x = FP_TO_INT(pos_x_fp);
        int map_y = FP_TO_INT(pos_y_fp);

        int32_t delta_x = (rdx_fp != 0) ? poz_abs(FP_DIV(FP_ONE, rdx_fp)) : 0x3FFFFFFF;
        int32_t delta_y = (rdy_fp != 0) ? poz_abs(FP_DIV(FP_ONE, rdy_fp)) : 0x3FFFFFFF;

        int step_x, step_y;
        int32_t side_dist_x, side_dist_y;

        if (rdx_fp < 0) {
            step_x = -1;
            side_dist_x = FP_MUL(pos_x_fp - INT_TO_FP(map_x), delta_x);
        } else {
            step_x = 1;
            side_dist_x = FP_MUL(INT_TO_FP(map_x + 1) - pos_x_fp, delta_x);
        }

        if (rdy_fp < 0) {
            step_y = -1;
            side_dist_y = FP_MUL(pos_y_fp - INT_TO_FP(map_y), delta_y);
        } else {
            step_y = 1;
            side_dist_y = FP_MUL(INT_TO_FP(map_y + 1) - pos_y_fp, delta_y);
        }

        int hit = 0;
        int side = 0;
        uint8_t tile = 1;

        while (!hit) {
            steps_total++;
            if (side_dist_x < side_dist_y) {
                side_dist_x += delta_x;
                map_x += step_x;
                side = 0;
            } else {
                side_dist_y += delta_y;
                map_y += step_y;
                side = 1;
            }
            if (map_x < 0 || map_y < 0 || map_x >= MAP_W || map_y >= MAP_H) {
                hit = 1;
                tile = 5;
                break;
            }
            uint8_t t = g_map[map_y][map_x];
            if (t > 0) {
                hit = 1;
                tile = t;
            }
        }

        int32_t perp_wall_fp = (side == 0)
            ? (side_dist_x - delta_x)
            : (side_dist_y - delta_y);
        if (perp_wall_fp < 2048) perp_wall_fp = 2048;

        float perp_dist = (float)perp_wall_fp / (float)FP_ONE;
        float wh_scale = (map_x >= 0 && map_y >= 0 && map_x < MAP_W && map_y < MAP_H)
            ? g_wall_h[map_y][map_x] : 1.0f;

        float base_h = (float)h / perp_dist;
        int wall_px_h = (int)(base_h * wh_scale);
        if (wall_px_h < 1) wall_px_h = 1;

        int open_shift_px = 0;
        if (tile == 8) {
            for (int i = 0; i < g_game.door_count; i++) {
                if (g_game.doors[i].mx == map_x && g_game.doors[i].my == map_y) {
                    open_shift_px = (int)(g_game.doors[i].anim * (float)wall_px_h);
                    break;
                }
            }
        } else if (tile == 9) {
            open_shift_px = (int)(g_game.gate_anim * (float)wall_px_h);
        }

        /* Ground level at hit cell */
        float cell_fh = (map_x >= 0 && map_y >= 0 && map_x < MAP_W && map_y < MAP_H)
            ? g_floor_h[map_y][map_x] : 0.0f;
        int floor_shift_px = (int)((cell_fh - g_game.z_pos) * base_h * 0.5f);

        int bottom_y = horizon + (int)(base_h * 0.5f) + floor_shift_px - open_shift_px;
        int top_y    = bottom_y - wall_px_h;

        int draw_start = top_y;
        int draw_end   = bottom_y;
        if (draw_start < 0) draw_start = 0;
        if (draw_end >= h) draw_end = h - 1;
        if (draw_start > draw_end) continue;

        int32_t wall_x_fp = (side == 0)
            ? (pos_y_fp + FP_MUL(perp_wall_fp, rdy_fp))
            : (pos_x_fp + FP_MUL(perp_wall_fp, rdx_fp));
        wall_x_fp &= (FP_ONE - 1);

        int tex_x = (int)(((int64_t)wall_x_fp * TEX_W) >> FP_SHIFT) & TEX_MASK;
        if ((side == 0 && rdx_fp > 0) || (side == 1 && rdy_fp < 0)) {
            tex_x = TEX_MASK - tex_x;
        }

        int shade = (int)(perp_dist * 0.55f) + (side ? 2 : 0);
        if (shade < 0) shade = 0;
        if (shade >= SHADE_LEVELS) shade = SHADE_LEVELS - 1;

        uint8_t tex_id = (tile < TEX_COUNT) ? tile : 1;
        const uint32_t* sh_tex = g_tex_shaded[tex_id][shade];
        if (!sh_tex) continue;

        /* Tile texture vertically across tower height */
        int v_tiles = (int)(wh_scale + 0.49f);
        if (v_tiles < 1) v_tiles = 1;
        int32_t tex_span_fp = INT_TO_FP(TEX_H * v_tiles);
        int32_t step_fp = FP_DIV(tex_span_fp, INT_TO_FP(wall_px_h));
        int32_t tex_pos_fp = FP_MUL(INT_TO_FP(draw_start - top_y), step_fp);

        for (int y = draw_start; y <= draw_end; y++) {
            int tex_y = FP_TO_INT(tex_pos_fp) & TEX_MASK;
            tex_pos_fp += step_fp;
            px[y * w + x] = sh_tex[tex_y * TEX_W + tex_x];
        }
    }

    g_game.dda_steps = steps_total;
}

static void upscale_to_output(void) {
    uint32_t cw = g_game.out_fb.width;
    uint32_t ch = g_game.out_fb.height;
    uint32_t rw = g_game.render_fb.width;
    uint32_t rh = g_game.render_fb.height;
    const uint32_t* src = g_game.render_fb.pixels;
    uint32_t* dst = g_game.out_fb.pixels;
    if (!src || !dst || cw == 0 || ch == 0 || rw == 0 || rh == 0) return;

    if (cw == rw && ch == rh) {
        poz_memcpy(dst, src, cw * ch * sizeof(uint32_t));
        return;
    }

    for (uint32_t y = 0; y < ch; y++) {
        uint32_t sy = (y * rh) / ch;
        const uint32_t* srow = src + sy * rw;
        uint32_t* drow = dst + y * cw;
        for (uint32_t x = 0; x < cw; x++) {
            uint32_t sx = (x * rw) / cw;
            drow[x] = srow[sx];
        }
    }
}

static void append_str(char* buf, int* pos, int cap, const char* s) {
    while (*s && *pos < cap - 1) {
        buf[(*pos)++] = *s++;
    }
    buf[*pos] = '\0';
}

static void append_int(char* buf, int* pos, int cap, int v) {
    char tmp[24];
    pozitron_itoa(v, tmp, 10);
    append_str(buf, pos, cap, tmp);
}

static void render_hud_and_minimap(void) {
    poz_fb_t* fb = &g_game.out_fb;
    if (!fb->pixels) return;

    if (g_game.show_hud) {
        int box_x = 8, box_y = 8;
        int box_w = 328, box_h = 114;
        poz_draw_rect(fb, box_x, box_y, box_w, box_h, 0x0D1115u);
        poz_draw_rect_outline(fb, box_x, box_y, box_w, box_h, 0x455666u);

        char line[104];
        int p;
        int levers = (g_game.lever1_on ? 1 : 0) + (g_game.lever2_on ? 1 : 0);

        p = 0;
        append_str(line, &p, sizeof(line), "FPS:");
        append_int(line, &p, sizeof(line), (int)g_game.fps);
        append_str(line, &p, sizeof(line), " (");
        append_int(line, &p, sizeof(line), (int)g_game.frame_ms);
        append_str(line, &p, sizeof(line), "ms) SC:1/");
        append_int(line, &p, sizeof(line), (int)g_game.res_scale);
        append_str(line, &p, sizeof(line), " LEV:");
        append_int(line, &p, sizeof(line), levers);
        append_str(line, &p, sizeof(line), "/2");
        poz_draw_string(fb, box_x + 8, box_y + 8, line, 0x7CFF7Cu, -1);

        p = 0;
        append_str(line, &p, sizeof(line), "RES:");
        append_int(line, &p, sizeof(line), (int)g_game.render_w);
        append_str(line, &p, sizeof(line), "x");
        append_int(line, &p, sizeof(line), (int)g_game.render_h);
        append_str(line, &p, sizeof(line), " DDA:");
        append_int(line, &p, sizeof(line), (int)g_game.dda_steps);
        poz_draw_string(fb, box_x + 8, box_y + 20, line, 0xDCE6F0u, -1);

        p = 0;
        append_str(line, &p, sizeof(line), "US R:");
        append_int(line, &p, sizeof(line), (int)g_game.ray_us);
        append_str(line, &p, sizeof(line), " F:");
        append_int(line, &p, sizeof(line), (int)g_game.floor_us);
        append_str(line, &p, sizeof(line), " H:");
        append_int(line, &p, sizeof(line), (int)g_game.hud_us);
        poz_draw_string(fb, box_x + 8, box_y + 32, line, 0x9BC4E2u, -1);

        char num[16];
        p = 0;
        append_str(line, &p, sizeof(line), "X:");
        pozitron_ftoa(g_game.pos_x, num, 1);
        append_str(line, &p, sizeof(line), num);
        append_str(line, &p, sizeof(line), " Y:");
        pozitron_ftoa(g_game.pos_y, num, 1);
        append_str(line, &p, sizeof(line), num);
        append_str(line, &p, sizeof(line), " Z:");
        pozitron_ftoa(g_game.z_pos, num, 2);
        append_str(line, &p, sizeof(line), num);
        append_str(line, &p, sizeof(line), " P:");
        pozitron_ftoa(g_game.pitch, num, 2);
        append_str(line, &p, sizeof(line), num);
        poz_draw_string(fb, box_x + 8, box_y + 44, line, 0xDCE6F0u, -1);

        poz_draw_string(fb, box_x + 8, box_y + 60,
                        "WASD/ARR:MOVE  Q/Z:PITCH  SPC:JUMP", 0xA4B0BCu, -1);
        poz_draw_string(fb, box_x + 8, box_y + 72,
                        "E:USE  1-4:SCALE  H:HUD  M:MAP  R:RST", 0xA4B0BCu, -1);
        poz_draw_string(fb, box_x + 8, box_y + 88,
                        g_game.status_msg,
                        g_game.escaped ? 0x6BF299u : 0xF0C654u, -1);
    }

    /* Minimap shows streets, buildings, and player position/facing only (no objective markers) */
    if (g_game.show_minimap && (int)fb->width > MAP_W * 3 + 24 && (int)fb->height > MAP_H * 3 + 24) {
        const int cell = 3;
        int mw = MAP_W * cell;
        int mh = MAP_H * cell;
        int mx0 = (int)fb->width - mw - 10;
        int my0 = 10;

        poz_draw_rect(fb, mx0 - 2, my0 - 2, mw + 4, mh + 4, 0x0B0E12u);
        poz_draw_rect_outline(fb, mx0 - 2, my0 - 2, mw + 4, mh + 4, 0x455666u);

        for (int y = 0; y < MAP_H; y++) {
            for (int x = 0; x < MAP_W; x++) {
                uint8_t t = g_map[y][x];
                uint32_t col = (g_floor_h[y][x] > 0.05f) ? 0x28303Au : 0x171B20u;
                if (t == 1) col = 0x676F7Au;
                else if (t == 2) col = 0x7A4B42u;
                else if (t == 3) col = 0x8A5232u;
                else if (t == 4) col = 0x39424Cu;
                else if (t == 5) col = 0x525C68u;
                else if (t == 8 || t == 9) col = 0x72808Eu;
                poz_draw_rect(fb, mx0 + x * cell, my0 + y * cell, cell, cell, col);
            }
        }

        int px = mx0 + (int)(g_game.pos_x * (float)cell);
        int py = my0 + (int)(g_game.pos_y * (float)cell);
        poz_draw_rect(fb, px - 1, py - 1, 3, 3, 0xFF4444u);
        poz_draw_line(fb, px, py,
                      px + (int)(g_game.dir_x * 7.0f),
                      py + (int)(g_game.dir_y * 7.0f),
                      0xFFFF77u);
    }
}

static void handle_key_scancode_down(uint8_t k, uint64_t t) {
    if (k == POZ_KEY_ESC)       pozitron_exit(0);
    if (k == POZ_KEY_W)         { g_game.key_w = 1; g_game.ts_w = t; }
    if (k == POZ_KEY_S)         { g_game.key_s = 1; g_game.ts_s = t; }
    if (k == POZ_KEY_A)         { g_game.key_a = 1; g_game.ts_a = t; }
    if (k == POZ_KEY_D)         { g_game.key_d = 1; g_game.ts_d = t; }
    if (k == POZ_KEY_UP)        { g_game.key_w = 1; g_game.ts_w = t; }
    if (k == POZ_KEY_DOWN)      { g_game.key_s = 1; g_game.ts_s = t; }
    if (k == POZ_KEY_LEFT)      { g_game.key_left = 1; g_game.ts_left = t; }
    if (k == POZ_KEY_RIGHT)     { g_game.key_right = 1; g_game.ts_right = t; }
    if (k == POZ_KEY_Q)         { g_game.key_up_look = 1; g_game.ts_up_look = t; }
    if (k == POZ_KEY_Z)         { g_game.key_down_look = 1; g_game.ts_down_look = t; }
    if (k == POZ_KEY_LSHIFT || k == POZ_KEY_RSHIFT) { g_game.key_shift = 1; g_game.ts_shift = t; }

    if (k == POZ_KEY_SPACE)     trigger_jump();
    if (k == POZ_KEY_E)         interact_in_front();
    if (k == POZ_KEY_H)         g_game.show_hud = !g_game.show_hud;
    if (k == POZ_KEY_M)         g_game.show_minimap = !g_game.show_minimap;
    if (k == POZ_KEY_R)         init_world_state();

    if (k == POZ_KEY_1)         { g_game.res_scale = 1; realloc_buffers(); }
    if (k == POZ_KEY_2)         { g_game.res_scale = 2; realloc_buffers(); }
    if (k == POZ_KEY_3)         { g_game.res_scale = 3; realloc_buffers(); }
    if (k == POZ_KEY_4)         { g_game.res_scale = 4; realloc_buffers(); }
}

static void handle_key_scancode_up(uint8_t k) {
    if (k == POZ_KEY_W)         g_game.key_w = 0;
    if (k == POZ_KEY_S)         g_game.key_s = 0;
    if (k == POZ_KEY_A)         g_game.key_a = 0;
    if (k == POZ_KEY_D)         g_game.key_d = 0;
    if (k == POZ_KEY_UP)        g_game.key_w = 0;
    if (k == POZ_KEY_DOWN)      g_game.key_s = 0;
    if (k == POZ_KEY_LEFT)      g_game.key_left = 0;
    if (k == POZ_KEY_RIGHT)     g_game.key_right = 0;
    if (k == POZ_KEY_Q)         g_game.key_up_look = 0;
    if (k == POZ_KEY_Z)         g_game.key_down_look = 0;
    if (k == POZ_KEY_LSHIFT || k == POZ_KEY_RSHIFT) g_game.key_shift = 0;
}

static void poll_events_and_input(void) {
    event_t ev;
    while (pozitron_poll_event(g_game.window_id, &ev) > 0) {
        if (ev.type == POZ_EVENT_WINDOW_CLOSE_REQUEST ||
            ev.type == POZ_EVENT_BUTTON_CLICK) {
            pozitron_exit(0);
        }
    }

    uint64_t t = now_ns();
    input_event_t ie;
    while (pozitron_poll_input(g_game.window_id, &ie) > 0) {
        if (ie.type == POZ_EVENT_KEY_DOWN) {
            uint8_t raw = ie.key.scancode;
            uint8_t k = raw & 0x7F;
            if (raw & 0x80) handle_key_scancode_up(k);
            else            handle_key_scancode_down(k, t);
        } else if (ie.type == POZ_EVENT_KEY_UP) {
            handle_key_scancode_up(ie.key.scancode & 0x7F);
        } else if (ie.type == POZ_EVENT_MOUSE_BUTTON) {
            if (pozitron_left_button(ie.mouse.buttons)) {
                interact_in_front();
            }
        } else if (ie.type == POZ_EVENT_MOUSE_MOVE) {
            if (pozitron_right_button(ie.mouse.buttons)) {
                if (!g_game.mouse_init) {
                    g_game.last_mouse_x = ie.mouse.x;
                    g_game.last_mouse_y = ie.mouse.y;
                    g_game.mouse_init = 1;
                } else {
                    int32_t dx = ie.mouse.x - g_game.last_mouse_x;
                    int32_t dy = ie.mouse.y - g_game.last_mouse_y;
                    g_game.last_mouse_x = ie.mouse.x;
                    g_game.last_mouse_y = ie.mouse.y;
                    g_game.angle += (float)dx * 0.008f;
                    g_game.pitch -= (float)dy * 0.004f;
                    if (g_game.pitch >  0.60f) g_game.pitch =  0.60f;
                    if (g_game.pitch < -0.60f) g_game.pitch = -0.60f;
                    update_dir_vectors();
                }
            } else {
                g_game.mouse_init = 0;
            }
        }
    }
}

int main(void) {
    poz_memset(&g_game, 0, sizeof(g_game));
    g_game.window_id = -1;
    g_game.res_scale = 1;
    g_game.show_hud = 1;
    g_game.show_minimap = 1;

    win_params_t wp;
    wp.title  = "PozRay - Highrise Sector";
    wp.x      = 70;
    wp.y      = 45;
    wp.width  = DEF_WIN_W;
    wp.height = DEF_WIN_H;
    wp.flags  = WINDOW_CLOSABLE | WINDOW_MOVABLE | WINDOW_RESIZABLE |
                WINDOW_HAS_TITLE | WINDOW_MINIMIZABLE | WINDOW_MAXIMIZABLE;

    g_game.window_id = pozitron_create_window(&wp);
    if (g_game.window_id < 0) return 1;

    if (pozitron_enable_canvas(g_game.window_id) != 0) {
        pozitron_close_window(g_game.window_id);
        return 1;
    }
    pozitron_enable_input(g_game.window_id, 1);

    window_info_t wi;
    if (pozitron_get_window_info(g_game.window_id, &wi) == 0) {
        g_game.win_w = wi.width;
        g_game.win_h = wi.height;
        g_game.client_w = wi.client_width ? wi.client_width : wi.width;
        g_game.client_h = wi.client_height ? wi.client_height : wi.height;
    } else {
        g_game.win_w = DEF_WIN_W;
        g_game.win_h = DEF_WIN_H;
        g_game.client_w = DEF_WIN_W;
        g_game.client_h = DEF_WIN_H - 20;
    }

    if (realloc_buffers() != 0) {
        poz_fb_free(&g_game.render_fb);
        poz_fb_free(&g_game.out_fb);
        pozitron_close_window(g_game.window_id);
        return 1;
    }

    build_textures();
    init_world_state();

    uint64_t prev_ns = now_ns();

    while (1) {
        uint64_t frame_start = now_ns();
        float dt = (float)(frame_start - prev_ns) / 1000000000.0f;
        if (dt <= 0.0f || dt > 0.25f) dt = 0.016f;
        prev_ns = frame_start;

        check_window_resize();
        poll_events_and_input();
        update_world_and_player(dt);

        uint64_t t0 = now_ns();
        render_floor_and_sky();
        uint64_t t1 = now_ns();
        render_buildings_dda();
        uint64_t t2 = now_ns();
        upscale_to_output();
        render_hud_and_minimap();
        uint64_t t3 = now_ns();

        g_game.floor_us = (uint32_t)((t1 - t0) / 1000ULL);
        g_game.ray_us   = (uint32_t)((t2 - t1) / 1000ULL);
        g_game.hud_us   = (uint32_t)((t3 - t2) / 1000ULL);

        if (g_game.out_fb.pixels) {
            pozitron_blit(g_game.window_id, 0, 0,
                          (int)g_game.client_w, (int)g_game.client_h,
                          g_game.out_fb.pixels);
            pozitron_flush_window(g_game.window_id);
        }

        uint64_t frame_end = now_ns();
        uint64_t elapsed_ns = frame_end - frame_start;
        g_game.frame_ms = (uint32_t)(elapsed_ns / 1000000ULL);

        g_game.fps_accum_ns += elapsed_ns;
        g_game.fps_frames++;
        if (g_game.fps_accum_ns >= 500000000ULL) {
            g_game.fps = (uint32_t)((uint64_t)g_game.fps_frames * 1000000000ULL / g_game.fps_accum_ns);
            g_game.fps_accum_ns = 0;
            g_game.fps_frames = 0;
        }

        uint32_t elapsed_ms = g_game.frame_ms;
        if (elapsed_ms < TARGET_MS) {
            pozitron_msleep(TARGET_MS - elapsed_ms);
        }
    }

    free_textures();
    poz_fb_free(&g_game.render_fb);
    poz_fb_free(&g_game.out_fb);
    pozitron_close_window(g_game.window_id);
    return 0;
}