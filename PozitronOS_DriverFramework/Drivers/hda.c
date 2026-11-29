#include <kernel/drivermgr.h>

#define HDA_VENDOR_INTEL    0x8086

#define HDA_REG_VMIN        0x02
#define HDA_REG_VMAJ        0x03
#define HDA_REG_GCTL        0x08
#define HDA_REG_STATESTS    0x0E
#define HDA_REG_GSTS        0x10
#define HDA_REG_INTCTL      0x20
#define HDA_REG_INTSTS      0x24
#define HDA_REG_CORBLBASE   0x40
#define HDA_REG_CORBUBASE   0x44
#define HDA_REG_CORBWP      0x48
#define HDA_REG_CORBRP      0x4A
#define HDA_REG_CORBCTL     0x4C
#define HDA_REG_CORBSIZE    0x4E
#define HDA_REG_RIRBLBASE   0x50
#define HDA_REG_RIRBUBASE   0x54
#define HDA_REG_RIRBWP      0x58
#define HDA_REG_RINTCNT     0x5A
#define HDA_REG_RIRBCTL     0x5C
#define HDA_REG_RIRBSIZE    0x5E

#define HDA_GCTL_CRST       (1 << 0)
#define HDA_STATESTS_ALL    0x7FFF
#define HDA_CORBRP_RST      (1 << 15)
#define HDA_RIRBWP_RST      (1 << 15)
#define HDA_CORBCTL_RUN     (1 << 1)
#define HDA_RIRBCTL_DMA_EN  (1 << 1)
#define HDA_CORBSIZE_256    0x02
#define HDA_RIRBSIZE_256    0x02

#define HDA_INTCTL_GIE      (1u << 31)
#define HDA_INTCTL_CIE      (1u << 30)
#define HDA_INTSTS_SD_MASK  0x0000000F

#define HDA_MAX_CODECS      15
#define HDA_CORB_ENTRIES    256
#define HDA_RIRB_ENTRIES    256
#define HDA_RING_SIZE       (HDA_CORB_ENTRIES * 4 + HDA_RIRB_ENTRIES * 8)

#define HDA_VERB_GET_PARAM      0xF00
#define HDA_VERB_SET_CONN_SEL   0x701
#define HDA_VERB_GET_CONN_LIST  0xF02
#define HDA_VERB_GET_CFG        0xF1C
#define HDA_VERB_SET_PWR        0x705
#define HDA_VERB_GET_PWR        0xF05
#define HDA_VERB_SET_STREAM     0x706
#define HDA_VERB_GET_STREAM     0xF06
#define HDA_VERB_SET_PIN_CTL    0x707
#define HDA_VERB_GET_PIN_CTL    0xF07
#define HDA_VERB_SET_EAPD       0x70C
#define HDA_VERB_GET_EAPD       0xF0C
#define HDA_VERB_SET_AMP        0x3
#define HDA_VERB_SET_FORMAT     0x2
#define HDA_VERB_GET_FORMAT     0xA

#define HDA_PARAM_VENDOR_ID     0x00
#define HDA_PARAM_NODE_COUNT    0x04
#define HDA_PARAM_FUNC_GROUP    0x05
#define HDA_PARAM_AUDIO_WCAP    0x09
#define HDA_PARAM_PIN_CAP       0x0C
#define HDA_PARAM_AMP_OUT_CAP   0x0D
#define HDA_PARAM_AMP_IN_CAP    0x0E
#define HDA_PARAM_CONN_LIST     0x0F

#define HDA_PWR_D0          0x00

#define HDA_WIDGET_TYPE(w)      (((w) >> 20) & 0xF)
#define HDA_WIDGET_TYPE_AUDIO_OUT   0x0
#define HDA_WIDGET_TYPE_AUDIO_SEL   0x3
#define HDA_WIDGET_TYPE_PIN         0x4

#define HDA_WCAP_IN_AMP         (1 << 1)
#define HDA_WCAP_OUT_AMP        (1 << 2)
#define HDA_WCAP_CONN_LIST      (1 << 8)

#define HDA_PINCAP_OUT          (1 << 4)
#define HDA_PINCAP_HP           (1 << 3)
#define HDA_PINCAP_EAPD         (1 << 16)

#define HDA_PINCTL_OUT_EN       (1 << 6)
#define HDA_PINCTL_HP_EN        (1 << 7)

#define HDA_AMP_SET_OUTPUT      (1 << 15)
#define HDA_AMP_SET_LEFT        (1 << 13)
#define HDA_AMP_SET_RIGHT       (1 << 12)
#define HDA_AMP_MUTE            (1 << 7)

#define HDA_SD_BASE             0x80
#define HDA_SD_SIZE             0x20
#define HDA_SD_CTL              0x00
#define HDA_SD_STS              0x03
#define HDA_SD_LPIB             0x04
#define HDA_SD_CBL              0x08
#define HDA_SD_LVI              0x0C
#define HDA_SD_FMT              0x12
#define HDA_SD_BDPL             0x18
#define HDA_SD_BDPU             0x1C

#define HDA_SD_CTL_RUN          (1 << 0)
#define HDA_SD_CTL_SRST         (1 << 1)
#define HDA_SD_CTL_INT_EN       (1 << 2)
#define HDA_SD_CTL_STRM_SHIFT   20

#define HDA_SD_STS_BCIS         (1 << 2)
#define HDA_SD_STS_FIFOERR      (1 << 4)
#define HDA_SD_STS_DESE         (1 << 3)

#define HDA_BDL_ENTRIES         4
#define HDA_PERIOD_BYTES        4096
#define HDA_TOTAL_BYTES         (HDA_BDL_ENTRIES * HDA_PERIOD_BYTES)
#define HDA_BDL_ALIGN           128

typedef struct {
    uint32_t addr;
    uint32_t len;
    uint32_t flags;
} __attribute__((packed)) hda_bdl_t;

typedef struct {
    uint8_t bus, dev, func;
    uint8_t irq;

    volatile uint8_t* mmio;
    uint32_t mmio_phys;

    void*     ring_virt;
    uint32_t  ring_phys;

    volatile uint32_t* corb;
    volatile uint32_t* rirb;
    uint16_t corb_wp;
    uint16_t rirb_old_wp;

    void*     bdl_virt;
    uint32_t  bdl_phys;
    void*     buf_virt;
    uint32_t  buf_phys;

    int       sd_base;

    uint8_t   codec_addr;
    uint8_t   fg_nid;

    uint8_t   dac_nid;
    uint8_t   pin_nid;
    uint8_t   path[8];
    uint8_t   path_len;
    uint8_t   forced_path;

    uint32_t  pin_cap;
    uint32_t  pin_cfgdef;

    uint8_t   stream_tag;
    uint32_t  fmt;
    uint32_t  rate;

    driver_connector_t* conn;
    const driver_api_t* api;

    volatile uint32_t submit_count;
    volatile uint32_t done_count;
    volatile uint32_t irq_count;
    volatile uint8_t  running;
} hda_priv_t;

static hda_priv_t* g_hda = 0;

static inline uint8_t  hda_rb(hda_priv_t* p, uint32_t off) { return *(volatile uint8_t*)(p->mmio + off); }
static inline uint16_t hda_rw(hda_priv_t* p, uint32_t off) { return *(volatile uint16_t*)(p->mmio + off); }
static inline uint32_t hda_rl(hda_priv_t* p, uint32_t off) { return *(volatile uint32_t*)(p->mmio + off); }
static inline void hda_wb(hda_priv_t* p, uint32_t off, uint8_t v)  { *(volatile uint8_t*)(p->mmio + off) = v; }
static inline void hda_ww(hda_priv_t* p, uint32_t off, uint16_t v) { *(volatile uint16_t*)(p->mmio + off) = v; }
static inline void hda_wl(hda_priv_t* p, uint32_t off, uint32_t v) { *(volatile uint32_t*)(p->mmio + off) = v; }

static void hda_delay_us(hda_priv_t* p, uint32_t us) {
    p->api->sleep_us(us);
}

static int hda_controller_reset(hda_priv_t* p) {
    uint32_t gctl = hda_rl(p, HDA_REG_GCTL);
    if (gctl & HDA_GCTL_CRST) {
        hda_wl(p, HDA_REG_GCTL, gctl & ~HDA_GCTL_CRST);
        for (int i = 0; i < 2000; i++) {
            if (!(hda_rl(p, HDA_REG_GCTL) & HDA_GCTL_CRST)) break;
            hda_delay_us(p, 500);
        }
        if (hda_rl(p, HDA_REG_GCTL) & HDA_GCTL_CRST) return -1;
    }
    hda_delay_us(p, 1000);
    gctl = hda_rl(p, HDA_REG_GCTL) | HDA_GCTL_CRST;
    hda_wl(p, HDA_REG_GCTL, gctl);
    for (int i = 0; i < 2000; i++) {
        if (hda_rl(p, HDA_REG_GCTL) & HDA_GCTL_CRST) break;
        hda_delay_us(p, 500);
    }
    if (!(hda_rl(p, HDA_REG_GCTL) & HDA_GCTL_CRST)) return -1;
    hda_delay_us(p, 50000);
    return 0;
}

static int hda_corb_rirb_init(hda_priv_t* p) {
    for (uint32_t i = 0; i < (HDA_RING_SIZE / 4); i++) {
        ((volatile uint32_t*)p->ring_virt)[i] = 0;
    }

    p->corb = (volatile uint32_t*)p->ring_virt;
    p->rirb = (volatile uint32_t*)((uint8_t*)p->ring_virt + HDA_CORB_ENTRIES * 4);

    uint32_t corb_phys = p->ring_phys;
    uint32_t rirb_phys = p->ring_phys + HDA_CORB_ENTRIES * 4;

    hda_wb(p, HDA_REG_CORBCTL, 0);
    hda_wb(p, HDA_REG_RIRBCTL, 0);
    hda_delay_us(p, 1000);

    hda_wl(p, HDA_REG_CORBLBASE, corb_phys);
    hda_wl(p, HDA_REG_CORBUBASE, 0);
    hda_wb(p, HDA_REG_CORBSIZE, HDA_CORBSIZE_256);
    hda_ww(p, HDA_REG_CORBWP, 0);
    hda_ww(p, HDA_REG_CORBRP, HDA_CORBRP_RST);
    for (int i = 0; i < 1000; i++) {
        if (!(hda_rw(p, HDA_REG_CORBRP) & HDA_CORBRP_RST)) break;
        hda_delay_us(p, 10);
    }
    hda_ww(p, HDA_REG_CORBRP, 0);
    for (int i = 0; i < 1000; i++) {
        if ((hda_rw(p, HDA_REG_CORBRP) & 0xFF) == 0) break;
        hda_delay_us(p, 10);
    }
    hda_wb(p, HDA_REG_CORBCTL, HDA_CORBCTL_RUN);

    hda_wl(p, HDA_REG_RIRBLBASE, rirb_phys);
    hda_wl(p, HDA_REG_RIRBUBASE, 0);
    hda_wb(p, HDA_REG_RIRBSIZE, HDA_RIRBSIZE_256);
    hda_ww(p, HDA_REG_RIRBWP, HDA_RIRBWP_RST);
    hda_ww(p, HDA_REG_RINTCNT, 1);
    hda_wb(p, HDA_REG_RIRBCTL, HDA_RIRBCTL_DMA_EN);

    p->corb_wp = 0;
    p->rirb_old_wp = hda_rw(p, HDA_REG_RIRBWP) & 0xFF;

    return 0;
}

static int hda_send_verb(hda_priv_t* p, uint8_t codec, uint8_t nid,
                         uint16_t verb, uint16_t parm, uint32_t* out_resp) {
    uint32_t cmd = ((uint32_t)codec << 28) | ((uint32_t)nid << 20) |
                   ((uint32_t)verb << 8) | (uint32_t)parm;

    uint16_t wp = (p->corb_wp + 1) & 0xFF;
    uint16_t rp = hda_rw(p, HDA_REG_CORBRP) & 0xFF;
    if (wp == rp) return -1;

    p->corb[wp] = cmd;
    hda_ww(p, HDA_REG_CORBWP, wp);
    p->corb_wp = wp;

    for (int i = 0; i < 4000; i++) {
        uint16_t new_wp = hda_rw(p, HDA_REG_RIRBWP) & 0xFF;
        if (new_wp != p->rirb_old_wp) {
            while (p->rirb_old_wp != new_wp) {
                p->rirb_old_wp = (p->rirb_old_wp + 1) & 0xFF;
                uint32_t idx = p->rirb_old_wp * 2;
                uint32_t res = p->rirb[idx];
                uint32_t res_ex = p->rirb[idx + 1];
                uint8_t addr = res_ex & 0xF;
                if (addr == codec) {
                    if (out_resp) *out_resp = res;
                    return 0;
                }
            }
        }
        hda_delay_us(p, 20);
    }
    return -1;
}

static int hda_read_param(hda_priv_t* p, uint8_t codec, uint8_t nid,
                          uint16_t param, uint32_t* out) {
    return hda_send_verb(p, codec, nid, HDA_VERB_GET_PARAM, param, out);
}

static int hda_power_up(hda_priv_t* p, uint8_t codec, uint8_t nid) {
    uint32_t dummy = 0;
    uint32_t resp = 0;
    if (hda_send_verb(p, codec, nid, HDA_VERB_SET_PWR, HDA_PWR_D0, &dummy) != 0) return -1;

    for (int i = 0; i < 200; i++) {
        hda_delay_us(p, 2000);
        if (hda_send_verb(p, codec, nid, HDA_VERB_GET_PWR, 0, &resp) == 0) {
            uint32_t st = (resp >> 4) & 0xF;
            if (st == HDA_PWR_D0) return 0;
        }
    }
    return 0;
}

static int hda_get_conn_list(hda_priv_t* p, uint8_t codec, uint8_t nid,
                             uint8_t* out, int max, int* out_len) {
    uint32_t len = 0;
    *out_len = 0;
    if (hda_read_param(p, codec, nid, HDA_PARAM_CONN_LIST, &len) != 0) return -1;
    int count = len & 0xFF;
    int is_long = (len >> 7) & 1;
    if (count == 0) return 0;

    int shift = is_long ? 16 : 8;
    int per = 32 / shift;
    uint32_t mask = (1u << (shift - 1)) - 1;

    int total_read = 0;
    uint32_t resp = 0;
    int iter = (count + per - 1) / per;
    for (int i = 0; i < iter; i++) {
        if (hda_send_verb(p, codec, nid, HDA_VERB_GET_CONN_LIST, (uint16_t)i, &resp) != 0) break;
        for (int j = 0; j < per && total_read < count && total_read < max; j++) {
            out[total_read++] = (uint8_t)(resp & mask);
            resp >>= shift;
        }
    }
    *out_len = total_read;
    return 0;
}

static uint32_t hda_query_amp_caps(hda_priv_t* p, uint8_t codec, uint8_t nid, int dir) {
    uint32_t caps = 0;
    uint32_t parm = (dir == 0) ? HDA_PARAM_AMP_OUT_CAP : HDA_PARAM_AMP_IN_CAP;
    if (hda_read_param(p, codec, nid, parm, &caps) != 0) return 0;
    return caps;
}

static void hda_apply_amp_unmute(hda_priv_t* p, uint8_t codec, uint8_t nid,
                                 int dir, int out_amp) {
    uint32_t caps = hda_query_amp_caps(p, codec, nid, dir);
    uint32_t num_steps = (caps >> 8) & 0x7F;

    uint32_t gain = (num_steps > 0) ? num_steps : 0;

    uint32_t payload = gain;
    if (out_amp) payload |= HDA_AMP_SET_OUTPUT;
    payload |= HDA_AMP_SET_LEFT | HDA_AMP_SET_RIGHT;

    uint32_t dummy = 0;
    hda_send_verb(p, codec, nid, HDA_VERB_SET_AMP, (uint16_t)payload, &dummy);
}

static int hda_is_dac(hda_priv_t* p, uint8_t codec, uint8_t nid, uint32_t* wcap) {
    uint32_t w = 0;
    if (hda_read_param(p, codec, nid, HDA_PARAM_AUDIO_WCAP, &w) != 0) return 0;
    if (HDA_WIDGET_TYPE(w) != HDA_WIDGET_TYPE_AUDIO_OUT) return 0;
    if (!(w & HDA_WCAP_OUT_AMP)) return 0;
    if (wcap) *wcap = w;
    return 1;
}

static int hda_is_output_pin(hda_priv_t* p, uint8_t codec, uint8_t nid,
                             uint32_t* pincap_out, uint32_t* cfg_out, uint32_t* wcap_out) {
    uint32_t w = 0, pincap = 0, cfg = 0;
    if (hda_read_param(p, codec, nid, HDA_PARAM_AUDIO_WCAP, &w) != 0) return 0;
    if (HDA_WIDGET_TYPE(w) != HDA_WIDGET_TYPE_PIN) return 0;
    if (hda_read_param(p, codec, nid, HDA_PARAM_PIN_CAP, &pincap) != 0) return 0;
    if (!(pincap & HDA_PINCAP_OUT)) return 0;
    hda_send_verb(p, codec, nid, HDA_VERB_GET_CFG, 0, &cfg);
    if (pincap_out) *pincap_out = pincap;
    if (cfg_out) *cfg_out = cfg;
    if (wcap_out) *wcap_out = w;
    return 1;
}

static int hda_pin_score(uint32_t cfg, uint32_t pincap) {
    uint8_t connect = (cfg >> 30) & 0x3;
    uint8_t device  = (cfg >> 20) & 0xF;
    uint8_t loc     = (cfg >> 24) & 0xF;

    if (connect == 0x1) return -1000;
    if (connect == 0x3) return -500;

    int score = 0;
    if (connect == 0x0) score += 10;

    if (device == 0x2) score += 40;
    else if (device == 0x0) score += 30;
    else if (device == 0x1) score += 10;
    else if (device == 0x4) score += 5;

    if (device == 0x2 && loc == 0x1) score += 5;
    if (pincap & HDA_PINCAP_HP) score += 3;

    return score;
}

static int hda_bfs_path(hda_priv_t* p, uint8_t codec, uint8_t src,
                        uint8_t dst_or_any,
                        uint8_t* out_path, int* out_len, int max,
                        uint8_t* out_found_dac) {
    uint8_t queue[64];
    uint8_t parent[64];
    uint8_t parent_valid[64];
    int qh = 0, qt = 0;

    parent[0] = 0;
    parent_valid[0] = 0;
    queue[qt++] = src;
    *out_len = 0;

    while (qh < qt && qt < 64) {
        uint8_t cur = queue[qh];
        int cur_ni = qh;
        qh++;

        int match = 0;
        if (dst_or_any == 0xFF) {
            uint32_t w = 0;
            if (hda_is_dac(p, codec, cur, &w)) match = 1;
        } else {
            if (cur == dst_or_any) match = 1;
        }

        if (match) {
            if (out_found_dac) *out_found_dac = cur;
            uint8_t rev[16];
            int n = 0;
            int ni = cur_ni;
            while (n < 16) {
                rev[n++] = queue[ni];
                if (!parent_valid[ni]) break;
                ni = parent[ni];
            }
            if (n > max) n = max;
            for (int i = 0; i < n; i++) out_path[i] = rev[n - 1 - i];
            *out_len = n;
            return 0;
        }

        uint8_t conns[32];
        int conn_len = 0;
        if (hda_get_conn_list(p, codec, cur, conns, 32, &conn_len) != 0) continue;

        for (int i = 0; i < conn_len; i++) {
            uint8_t cn = conns[i];
            if (cn == 0) continue;

            int found = 0;
            for (int k = 0; k < qt; k++) if (queue[k] == cn) { found = 1; break; }
            if (found) continue;

            if (qt >= 64) break;
            queue[qt] = cn;
            parent[qt] = (uint8_t)cur_ni;
            parent_valid[qt] = 1;
            qt++;
        }
    }
    return -1;
}

static int hda_find_playback_path(hda_priv_t* p) {
    uint8_t codec = p->codec_addr;
    uint8_t fg = p->fg_nid;

    uint32_t nc = 0;
    if (hda_read_param(p, codec, fg, HDA_PARAM_NODE_COUNT, &nc) != 0) return -1;
    uint8_t start = (nc >> 16) & 0xFF;
    uint8_t count = nc & 0xFF;

    uint8_t dacs[16];
    int n_dacs = 0;
    for (uint8_t i = 0; i < count && n_dacs < 16; i++) {
        uint8_t nid = start + i;
        uint32_t wcap = 0;
        if (hda_is_dac(p, codec, nid, &wcap)) {
            dacs[n_dacs++] = nid;
        }
    }
    if (n_dacs == 0) return -1;

    int cand_pins[8], cand_scores[8], cand_caps[8], cand_cfgs[8];
    int n_cand = 0;
    for (uint8_t i = 0; i < count && n_cand < 8; i++) {
        uint8_t nid = start + i;
        uint32_t pincap = 0, cfg = 0, wcap = 0;
        if (!hda_is_output_pin(p, codec, nid, &pincap, &cfg, &wcap)) continue;

        int score = hda_pin_score(cfg, pincap);
        if (score < 0) continue;

        int dup = 0;
        for (int k = 0; k < n_cand; k++) if (cand_pins[k] == nid) { dup = 1; break; }
        if (dup) continue;

        int ins = n_cand;
        for (int k = 0; k < n_cand; k++) if (score > cand_scores[k]) { ins = k; break; }
        for (int k = n_cand; k > ins; k--) {
            cand_pins[k] = cand_pins[k-1];
            cand_scores[k] = cand_scores[k-1];
            cand_caps[k] = cand_caps[k-1];
            cand_cfgs[k] = cand_cfgs[k-1];
        }
        cand_pins[ins] = nid;
        cand_scores[ins] = score;
        cand_caps[ins] = (int)pincap;
        cand_cfgs[ins] = (int)cfg;
        n_cand++;
    }
    if (n_cand == 0) return -1;

    int total_clen = 0;
    for (int i = 0; i < n_cand; i++) {
        uint8_t conns[32];
        int clen = 0;
        hda_get_conn_list(p, codec, (uint8_t)cand_pins[i], conns, 32, &clen);
        total_clen += clen;
    }

    for (int i = 0; i < n_cand; i++) {
        uint8_t pin = (uint8_t)cand_pins[i];
        uint8_t path[16];
        int path_len = 0;
        uint8_t found_dac = 0;

        if (hda_bfs_path(p, codec, pin, 0xFF, path, &path_len, 16, &found_dac) == 0) {
            uint8_t rev[16];
            if (path_len > 16) path_len = 16;
            for (int k = 0; k < path_len; k++) rev[k] = path[path_len - 1 - k];

            if (path_len > 8) path_len = 8;
            for (int k = 0; k < path_len; k++) p->path[k] = rev[k];
            p->path_len = (uint8_t)path_len;
            p->pin_nid = pin;
            p->dac_nid = found_dac;
            p->pin_cap = (uint32_t)cand_caps[i];
            p->pin_cfgdef = (uint32_t)cand_cfgs[i];
            p->forced_path = 0;
            return 0;
        }
    }

    if (total_clen == 0) {
        p->dac_nid = dacs[0];
        p->pin_nid = (uint8_t)cand_pins[0];
        p->path[0] = p->dac_nid;
        p->path[1] = p->pin_nid;
        p->path_len = 2;
        p->pin_cap = (uint32_t)cand_caps[0];
        p->pin_cfgdef = (uint32_t)cand_cfgs[0];
        p->forced_path = 1;
        return 0;
    }

    return -1;
}

static int hda_setup_selector_chain(hda_priv_t* p) {
    uint8_t codec = p->codec_addr;

    for (int i = 0; i + 1 < p->path_len; i++) {
        uint8_t nid = p->path[i];
        uint8_t next = p->path[i + 1];
        uint32_t w = 0;
        if (hda_read_param(p, codec, nid, HDA_PARAM_AUDIO_WCAP, &w) != 0) return -1;
        uint8_t t = HDA_WIDGET_TYPE(w);
        if (t != HDA_WIDGET_TYPE_AUDIO_SEL) continue;

        uint8_t conns[32];
        int conn_len = 0;
        if (hda_get_conn_list(p, codec, nid, conns, 32, &conn_len) != 0) return -1;

        int idx = -1;
        for (int k = 0; k < conn_len; k++) if (conns[k] == next) { idx = k; break; }
        if (idx < 0) return -1;
        uint32_t dummy = 0;
        hda_send_verb(p, codec, nid, HDA_VERB_SET_CONN_SEL, (uint16_t)idx, &dummy);
    }
    return 0;
}

static void hda_apply_format(hda_priv_t* p, uint32_t rate, uint8_t channels, uint8_t bits) {
    uint32_t base_mult = 1;
    uint32_t base_div = 1;
    uint32_t base = 48000;

    if (rate == 44100 || rate == 88200 || rate == 176400) base = 44100;

    if (base == 48000) {
        if (rate == 48000)       { base_mult = 1; base_div = 1; }
        else if (rate == 96000)  { base_mult = 2; base_div = 1; }
        else if (rate == 16000)  { base_mult = 1; base_div = 3; }
        else if (rate == 8000)   { base_mult = 1; base_div = 6; }
        else                     { base_mult = 1; base_div = 1; rate = 48000; }
    } else {
        if (rate == 44100)       { base_mult = 1; base_div = 1; }
        else if (rate == 22050)  { base_mult = 1; base_div = 2; }
        else if (rate == 11025)  { base_mult = 1; base_div = 4; }
        else if (rate == 88200)  { base_mult = 2; base_div = 1; }
        else if (rate == 176400) { base_mult = 4; base_div = 1; }
        else                     { base_mult = 1; base_div = 1; rate = 44100; }
    }

    uint32_t fmt = 0;
    if (base == 48000) fmt |= 0;
    else               fmt |= (1u << 14);
    fmt |= ((base_mult - 1) << 11);
    fmt |= ((base_div - 1) << 8);

    uint32_t bits_code = 1;
    if (bits == 8) bits_code = 0;
    else if (bits == 16) bits_code = 1;
    else if (bits == 20) bits_code = 2;
    else if (bits == 24) bits_code = 3;
    else if (bits == 32) bits_code = 4;
    fmt |= (bits_code << 4);

    fmt |= ((channels - 1) & 0xF);

    p->fmt = fmt;
    p->rate = rate;
}

static void hda_sd_reset(hda_priv_t* p) {
    int base = p->sd_base;
    hda_wl(p, base + HDA_SD_CTL, 0);
    hda_wb(p, base + HDA_SD_CTL, HDA_SD_CTL_SRST);
    for (int i = 0; i < 1000; i++) {
        if (!(hda_rb(p, base + HDA_SD_CTL) & HDA_SD_CTL_SRST)) break;
        hda_delay_us(p, 10);
    }
    hda_wb(p, base + HDA_SD_CTL, 0);
}

static int hda_stream_setup(hda_priv_t* p) {
    hda_bdl_t* bdl = (hda_bdl_t*)p->bdl_virt;
    for (int i = 0; i < HDA_BDL_ENTRIES; i++) {
        bdl[i].addr  = p->buf_phys + i * HDA_PERIOD_BYTES;
        bdl[i].len   = HDA_PERIOD_BYTES;
        bdl[i].flags = 0x1;
    }

    hda_sd_reset(p);

    int base = p->sd_base;
    uint32_t ctl_base = ((uint32_t)p->stream_tag << HDA_SD_CTL_STRM_SHIFT);
    hda_wl(p, base + HDA_SD_CTL, ctl_base);
    hda_ww(p, base + HDA_SD_FMT, (uint16_t)p->fmt);

    hda_wl(p, base + HDA_SD_BDPL, p->bdl_phys);
    hda_wl(p, base + HDA_SD_BDPU, 0);
    hda_wl(p, base + HDA_SD_CBL, HDA_TOTAL_BYTES);
    hda_wb(p, base + HDA_SD_LVI, 0);
    hda_wb(p, base + HDA_SD_STS, HDA_SD_STS_BCIS | HDA_SD_STS_FIFOERR | HDA_SD_STS_DESE);
    hda_wl(p, base + HDA_SD_CTL, ctl_base | HDA_SD_CTL_INT_EN);

    return 0;
}

static void hda_setup_codec(hda_priv_t* p, uint32_t rate, uint8_t channels, uint8_t bits) {
    uint8_t codec = p->codec_addr;

    hda_power_up(p, codec, p->fg_nid);

    for (int i = 0; i < p->path_len; i++) {
        hda_power_up(p, codec, p->path[i]);
    }

    hda_setup_selector_chain(p);

    for (int i = 0; i < p->path_len; i++) {
        uint8_t nid = p->path[i];
        uint32_t w = 0;
        if (hda_read_param(p, codec, nid, HDA_PARAM_AUDIO_WCAP, &w) != 0) continue;
        if (w & HDA_WCAP_OUT_AMP) hda_apply_amp_unmute(p, codec, nid, 0, 1);
        if (w & HDA_WCAP_IN_AMP)  hda_apply_amp_unmute(p, codec, nid, 1, 0);
    }

    hda_apply_format(p, rate, channels, bits);

    uint32_t dummy = 0;

    hda_send_verb(p, codec, p->dac_nid, HDA_VERB_SET_STREAM,
                  (uint16_t)((p->stream_tag << 4) | 0), &dummy);
    hda_send_verb(p, codec, p->dac_nid, HDA_VERB_SET_FORMAT, (uint16_t)p->fmt, &dummy);

    uint32_t pinctl = HDA_PINCTL_OUT_EN;
    if (p->pin_cap & HDA_PINCAP_HP) pinctl |= HDA_PINCTL_HP_EN;

    hda_send_verb(p, codec, p->pin_nid, HDA_VERB_SET_PIN_CTL, (uint16_t)pinctl, &dummy);

    if (p->pin_cap & HDA_PINCAP_EAPD) {
        hda_send_verb(p, codec, p->pin_nid, HDA_VERB_SET_EAPD, 0x02, &dummy);
    }

    hda_apply_amp_unmute(p, codec, p->pin_nid, 0, 1);
}

static void hda_irq_handler(void* data) {
    hda_priv_t* p = (hda_priv_t*)data;
    if (!p) return;

    p->irq_count++;

    uint32_t intsts = hda_rl(p, HDA_REG_INTSTS);
    if (intsts == 0 || intsts == 0xFFFFFFFF) return;

    uint32_t sd_bits = intsts & HDA_INTSTS_SD_MASK;
    for (int sd = 0; sd < 4; sd++) {
        if (!(sd_bits & (1u << sd))) continue;

        int base = HDA_SD_BASE + sd * HDA_SD_SIZE;
        uint8_t sts = hda_rb(p, base + HDA_SD_STS);
        if (sts == 0xFF) continue;

        hda_wb(p, base + HDA_SD_STS, sts);

        if (sts & HDA_SD_STS_BCIS) {
            p->done_count++;
            if (p->conn && p->conn->audio_period_done) {
                p->conn->audio_period_done(p->conn->private_data);
            }
        }
    }

    hda_wl(p, HDA_REG_INTSTS, intsts & HDA_INTSTS_SD_MASK);
}

static int hda_conn_query_formats(void* priv, audio_format_capability_t* out,
                                  uint32_t max_entries, uint32_t* out_count) {
    (void)priv;
    if (!out || max_entries < 1) { if (out_count) *out_count = 1; return -1; }
    audio_format_capability_t* cap = &out[0];
    cap->fmt.rate = 48000;
    cap->fmt.channels = 2;
    cap->fmt.layout = AUDIO_CHANNEL_STEREO;
    cap->fmt.sample_format = AUDIO_SAMPLE_S16;
    cap->fmt.bits = 16;
    cap->min_rate = 8000;
    cap->max_rate = 192000;
    cap->continuous_rate = 1;
    if (out_count) *out_count = 1;
    return 0;
}

static int hda_conn_open_ex(void* priv, const audio_format_t* request, audio_format_t* actual) {
    hda_priv_t* p = (hda_priv_t*)priv;
    if (!p || !request || !actual) return -1;
    if (request->channels != 2) return -1;
    if (request->bits != 16) return -1;

    uint32_t rate = request->rate;
    if (rate < 8000) rate = 8000;
    if (rate > 192000) rate = 192000;

    if (p->running) {
        hda_wl(p, p->sd_base + HDA_SD_CTL, 0);
        for (int i = 0; i < 100; i++) {
            if (!(hda_rl(p, p->sd_base + HDA_SD_CTL) & HDA_SD_CTL_RUN)) break;
            hda_delay_us(p, 100);
        }
        p->running = 0;
    }

    hda_setup_codec(p, rate, 2, 16);
    if (hda_stream_setup(p) != 0) return -1;

    p->submit_count = 0;
    p->done_count = 0;
    p->irq_count = 0;

    actual->rate = p->rate;
    actual->channels = 2;
    actual->layout = AUDIO_CHANNEL_STEREO;
    actual->sample_format = AUDIO_SAMPLE_S16;
    actual->bits = 16;

    return 0;
}

static int hda_conn_submit(void* priv, const void* data, uint32_t size) {
    hda_priv_t* p = (hda_priv_t*)priv;
    if (!p || !data) return -1;
    if (size != HDA_PERIOD_BYTES) return -1;

    uint32_t slot = p->submit_count % HDA_BDL_ENTRIES;
    uint8_t* dst = (uint8_t*)p->buf_virt + slot * HDA_PERIOD_BYTES;
    const uint8_t* src = (const uint8_t*)data;
    for (uint32_t i = 0; i < size; i++) dst[i] = src[i];

    p->submit_count++;
    uint8_t lvi = (uint8_t)((p->submit_count - 1) % HDA_BDL_ENTRIES);
    hda_wb(p, p->sd_base + HDA_SD_LVI, lvi);

    if (!p->running) {
        uint32_t ctl = hda_rl(p, p->sd_base + HDA_SD_CTL);
        ctl |= HDA_SD_CTL_RUN;
        hda_wl(p, p->sd_base + HDA_SD_CTL, ctl);
        p->running = 1;
    }

    return 0;
}

static void hda_conn_close(void* priv) {
    hda_priv_t* p = (hda_priv_t*)priv;
    if (!p) return;
    hda_wl(p, p->sd_base + HDA_SD_CTL, 0);
    for (int i = 0; i < 100; i++) {
        if (!(hda_rl(p, p->sd_base + HDA_SD_CTL) & HDA_SD_CTL_RUN)) break;
        hda_delay_us(p, 100);
    }
    p->running = 0;
}

static uint32_t hda_conn_get_period_bytes(void* priv) { (void)priv; return HDA_PERIOD_BYTES; }
static uint32_t hda_conn_get_num_periods(void* priv) { (void)priv; return HDA_BDL_ENTRIES; }
static uint32_t hda_conn_get_buffer_alignment(void* priv) { (void)priv; return HDA_BDL_ALIGN; }

static void hda_set_volume(uint8_t vol) {
    hda_priv_t* p = g_hda;
    if (!p) return;

    uint32_t caps = hda_query_amp_caps(p, p->codec_addr, p->dac_nid, 0);
    uint32_t num_steps = (caps >> 8) & 0x7F;

    if (num_steps == 0) {
        uint32_t payload = HDA_AMP_SET_OUTPUT | HDA_AMP_SET_LEFT | HDA_AMP_SET_RIGHT;
        uint32_t dummy = 0;
        hda_send_verb(p, p->codec_addr, p->dac_nid, HDA_VERB_SET_AMP, (uint16_t)payload, &dummy);
        return;
    }

    uint32_t gain = (num_steps * vol) / 255;
    if (gain > num_steps) gain = num_steps;

    uint32_t payload = gain | HDA_AMP_SET_OUTPUT | HDA_AMP_SET_LEFT | HDA_AMP_SET_RIGHT;
    uint32_t dummy = 0;
    hda_send_verb(p, p->codec_addr, p->dac_nid, HDA_VERB_SET_AMP, (uint16_t)payload, &dummy);
}

static int hda_attach(driver_module_t* mod, hw_device_t* hw, driver_connector_t* conn) {
    const driver_api_t* api = mod->api;
    if (!api) return -1;

    hda_priv_t* p = (hda_priv_t*)api->kmalloc(sizeof(hda_priv_t));
    if (!p) return -1;
    api->memset(p, 0, sizeof(*p));

    p->bus = hw->pci.bus;
    p->dev = hw->pci.device;
    p->func = hw->pci.function;
    p->irq = (uint8_t)(api->pci_read(p->bus, p->dev, p->func, 0x3C, 1) & 0xFF);
    p->conn = conn;
    p->api = api;
    p->stream_tag = 1;

    api->pci_enable_memory_space(p->bus, p->dev, p->func);
    api->pci_enable_bus_master(p->bus, p->dev, p->func);

    uint32_t bar0 = api->pci_read(p->bus, p->dev, p->func, 0x10, 4);
    if (bar0 == 0 || bar0 == 0xFFFFFFFF || (bar0 & 1)) {
        goto fail;
    }
    uint32_t mmio_phys = bar0 & 0xFFFFFFF0;
    p->mmio = (volatile uint8_t*)api->mmio_map(mmio_phys, 0x4000);
    if (!p->mmio) { goto fail; }
    p->mmio_phys = mmio_phys;

    if (hda_controller_reset(p) != 0) {
        goto fail;
    }

    uint16_t statests = hda_rw(p, HDA_REG_STATESTS);
    uint16_t codec_mask = statests & HDA_STATESTS_ALL;
    if (!codec_mask) {
        hda_delay_us(p, 100000);
        statests = hda_rw(p, HDA_REG_STATESTS);
        codec_mask = statests & HDA_STATESTS_ALL;
    }
    if (!codec_mask) { goto fail; }
    hda_ww(p, HDA_REG_STATESTS, HDA_STATESTS_ALL);

    uint32_t ring_phys = 0;
    void* ring_virt = api->dma_alloc(HDA_RING_SIZE, &ring_phys);
    if (!ring_virt) { goto fail; }
    p->ring_virt = ring_virt;
    p->ring_phys = ring_phys;

    if (hda_corb_rirb_init(p) != 0) { goto fail_ring; }

    uint8_t codec = 0xFF;
    for (uint8_t c = 0; c < HDA_MAX_CODECS; c++) if (codec_mask & (1 << c)) { codec = c; break; }
    if (codec == 0xFF) { goto fail_ring; }
    p->codec_addr = codec;

    hda_power_up(p, codec, 0);

    uint32_t vendor = 0, root_nc = 0;
    if (hda_read_param(p, codec, 0, HDA_PARAM_VENDOR_ID, &vendor) != 0) {
        goto fail_ring;
    }
    hda_read_param(p, codec, 0, HDA_PARAM_NODE_COUNT, &root_nc);

    if (vendor == 0) {
        hda_power_up(p, codec, 0);
        hda_read_param(p, codec, 0, HDA_PARAM_VENDOR_ID, &vendor);
        hda_read_param(p, codec, 0, HDA_PARAM_NODE_COUNT, &root_nc);
    }

    uint8_t root_start = (root_nc >> 16) & 0xFF;
    uint8_t root_count = root_nc & 0xFF;
    uint8_t afg = 0;
    for (uint8_t i = 0; i < root_count; i++) {
        uint8_t fg_nid = root_start + i;
        uint32_t fg_type = 0;
        if (hda_read_param(p, codec, fg_nid, HDA_PARAM_FUNC_GROUP, &fg_type) != 0) continue;
        if ((fg_type & 0xFF) == 0x01) { afg = fg_nid; break; }
    }
    if (!afg) { goto fail_ring; }
    p->fg_nid = afg;

    hda_power_up(p, codec, afg);

    if (hda_find_playback_path(p) != 0) {
        goto fail_ring;
    }

    void* bdl_virt = api->dma_alloc(sizeof(hda_bdl_t) * HDA_BDL_ENTRIES, &p->bdl_phys);
    if (!bdl_virt) { goto fail_ring; }
    p->bdl_virt = bdl_virt;
    api->memset(bdl_virt, 0, sizeof(hda_bdl_t) * HDA_BDL_ENTRIES);

    void* buf_virt = api->dma_alloc(HDA_TOTAL_BYTES, &p->buf_phys);
    if (!buf_virt) { goto fail_bdl; }
    p->buf_virt = buf_virt;
    api->memset(buf_virt, 0, HDA_TOTAL_BYTES);

    int sd = -1;
    for (int i = 0; i < 4; i++) {
        int base = HDA_SD_BASE + i * HDA_SD_SIZE;
        uint32_t ctl = hda_rl(p, base + HDA_SD_CTL);
        if ((ctl & 0x00FF0000) == 0) { sd = i; break; }
    }
    if (sd < 0) { goto fail_buf; }
    p->sd_base = HDA_SD_BASE + sd * HDA_SD_SIZE;

    hda_wl(p, HDA_REG_INTCTL, HDA_INTCTL_GIE | HDA_INTCTL_CIE);
    hda_wl(p, HDA_REG_INTSTS, HDA_INTSTS_SD_MASK);

    if (api->irq_register(p->irq, hda_irq_handler, p) != 0) {
        goto fail_buf;
    }

    conn->type = DRV_TYPE_AUDIO;
    conn->name = "hda";
    conn->device = hw;
    conn->private_data = p;
    conn->audio_query_formats = hda_conn_query_formats;
    conn->audio_open_ex = hda_conn_open_ex;
    conn->audio_submit = hda_conn_submit;
    conn->audio_close = hda_conn_close;
    conn->audio_get_period_bytes = hda_conn_get_period_bytes;
    conn->audio_get_num_periods = hda_conn_get_num_periods;
    conn->audio_get_buffer_alignment = hda_conn_get_buffer_alignment;
    conn->audio_set_volume = hda_set_volume;
    conn->audio_stop = 0;

    g_hda = p;
    mod->private_data = p;
    return 0;

fail_buf:
    api->dma_free(p->buf_virt, HDA_TOTAL_BYTES);
fail_bdl:
    api->dma_free(p->bdl_virt, sizeof(hda_bdl_t) * HDA_BDL_ENTRIES);
fail_ring:
    api->dma_free(p->ring_virt, HDA_RING_SIZE);
fail:
    api->kfree(p);
    return -1;
}

static int hda_detach(driver_module_t* mod) {
    if (!mod->api) return 0;
    hda_priv_t* p = (hda_priv_t*)mod->private_data;
    if (!p) return 0;

    if (p->irq) mod->api->irq_unregister(p->irq);
    hda_wl(p, HDA_REG_INTCTL, 0);

    if (p->sd_base) {
        hda_wl(p, p->sd_base + HDA_SD_CTL, 0);
    }

    hda_wb(p, HDA_REG_RIRBCTL, 0);
    hda_wb(p, HDA_REG_CORBCTL, 0);

    if (p->buf_virt) mod->api->dma_free(p->buf_virt, HDA_TOTAL_BYTES);
    if (p->bdl_virt) mod->api->dma_free(p->bdl_virt, sizeof(hda_bdl_t) * HDA_BDL_ENTRIES);
    if (p->ring_virt) mod->api->dma_free(p->ring_virt, HDA_RING_SIZE);

    mod->api->kfree(p);
    mod->private_data = 0;
    g_hda = 0;
    return 0;
}

static int hda_unload(driver_module_t* mod) {
    if (mod->active) hda_detach(mod);
    return 0;
}

static int hda_init(driver_module_t* mod, const driver_api_t* api) {
    (void)mod;
    (void)api;
    return 0;
}

static int hda_probe(driver_module_t* mod, hw_device_t* hw) {
    (void)mod;
    if (!hw || hw->bus != BUS_PCI) return -1;
    if (hw->pci.vendor_id != HDA_VENDOR_INTEL) return -1;
    if (hw->pci.class_code != 0x04) return -1;
    if (hw->pci.subclass != 0x03) return -1;
    return 0;
}

static void str_copy(char* d, const char* s, int n) {
    int i; for (i = 0; i < n - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0;
}

__attribute__((section(".drv_meta"), used))
static const struct {
    uint32_t magic, version, type;
    uint16_t vendor_id, device_id;
    uint8_t class_code, subclass;
    char name[32], version_str[16], author[32];
} drv_meta = {
    .magic = 0x4452564C, .version = 1, .type = DRV_TYPE_AUDIO,
    .vendor_id = HDA_VENDOR_INTEL, .device_id = 0xFFFF,
    .class_code = 0x04, .subclass = 0x03,
    .name = "hda", .version_str = "1.0", .author = "PozitronOS Team",
};

__attribute__((section(".drv_module"), used))
static driver_module_t driver_module = {
    .magic = DRV_MAGIC,
    .api_version_major = DRV_API_VERSION_MAJOR,
    .api_version_minor = DRV_API_VERSION_MINOR,
    .api_version_patch = DRV_API_VERSION_PATCH,
    .name = "", .version = "", .author = "",
    .type = DRV_TYPE_AUDIO,
    .vendor_id = HDA_VENDOR_INTEL, .device_id = 0xFFFF,
    .class_code = 0x04, .subclass = 0x03,
    .match_any_vendor = 0, .match_any_device = 1,
    .bus = DRV_BUS_PCI,
    .match_type = DEV_UNKNOWN,
    .device_name = "Intel HD Audio",
    .device_description = "Intel High Definition Audio Controller",
    .device_type = DEV_AUDIO_HD,
    .state = DRV_STATE_LOADED, .refcount = 0, .loaded = 1, .active = 0,
    .private_data = 0,
    .init = hda_init, .probe = hda_probe,
    .attach = hda_attach, .detach = hda_detach, .unload = hda_unload,
};

driver_module_t* driver_entry(const driver_api_t* api) {
    str_copy(driver_module.name, "hda", 64);
    str_copy(driver_module.version, "1.0", 32);
    str_copy(driver_module.author, "PozitronOS Team", 64);
    driver_module.api = api;
    return &driver_module;
}