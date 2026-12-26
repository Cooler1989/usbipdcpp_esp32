// Simulated HCD (replaces hcd_dwc.c at link time) + one HS composite USB device.
// State semantics follow ESP-IDF v5.5 hcd_dwc.c.
#include <string.h>
#include <sys/queue.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "hcd.h"
#include "usb_private.h"
#include "usb/usb_types_ch9.h"
static const char *TAG = "hcdsim";
#define VIOL(...) ESP_LOGE(TAG, "VIOLATION " __VA_ARGS__)
enum { ST_IDLE = 0, ST_PENDING = 1, ST_DONE = 3 };
typedef struct {
    bool used; hcd_pipe_callback_t cb; void *arg, *ctx; uint8_t addr, ep, type, dev_addr; int mps, interval;
    hcd_pipe_state_t state; hcd_pipe_event_t last;
    TAILQ_HEAD(, urb_s) pend, done; int npend, ndone; int64_t due; uint8_t tog;
} pipe_t_;
#define NPIPE 16   // P4 HS controller has 16 channels
static pipe_t_ P[NPIPE];
static struct { hcd_port_state_t st; hcd_port_callback_t cb; void *arg, *ctx; bool ena, evp; hcd_port_event_t ev; } port;
static SemaphoreHandle_t mx; static TaskHandle_t bus;
#define LOCK() xSemaphoreTake(mx, portMAX_DELAY)
#define UNLOCK() xSemaphoreGive(mx)

// ---------------- device ----------------
#define SECT 2048
static uint8_t *disk; static bool plugged = true; static int64_t t_unplug, t_plug;
static uint8_t d_addr, d_cfg, d_alt; static bool stalled[16][2]; static bool intr_on; static uint32_t intr_cnt, iso_cnt;
static uint32_t n_urb[4], n_cancel, n_lost; static uint8_t dt[16][2]; static bool tog_model = true;
#define LBQ 64
static struct { uint8_t *b; int len, off; } lb[LBQ]; static int lb_h, lb_n;
static uint8_t scratch[4096]; static int scratch_len;
static struct { int phase; uint32_t tag, lba, left; bool in; uint8_t resp[64]; int rlen; uint32_t residue; uint8_t status; uint8_t sense; } bot;
static const uint8_t DD[18] = {18,1,0x00,0x02,0,0,0,64, 0x09,0x12,0x01,0x00, 0x34,0x12, 1,2,3,1};
static const uint8_t CD[] = {9,2,87,0,3,1,0,0x80,50,
  9,4,0,0,2,8,6,0x50,0, 7,5,0x81,2,0,2,0, 7,5,0x02,2,0,2,0,
  9,4,1,0,3,0xff,0,0,0, 7,5,0x83,2,0,2,0, 7,5,0x04,2,0,2,0, 7,5,0x85,3,64,0,7,
  9,4,2,0,0,0xff,1,0,0, 9,4,2,1,1,0xff,1,0,0, 7,5,0x86,1,0,2,1};
_Static_assert(sizeof(CD) == 87, "cfg len");
static int mkstr(uint8_t *o, const char *s) { int n = strlen(s); o[0] = 2 + 2*n; o[1] = 3; for (int i = 0; i < n; i++) { o[2+2*i] = s[i]; o[3+2*i] = 0; } return o[0]; }
static void dev_reset(void) {
    d_addr = d_cfg = d_alt = 0; intr_on = false; memset(dt, 0, sizeof dt); memset(stalled, 0, sizeof stalled); memset(&bot, 0, sizeof bot);
    while (lb_n) { free(lb[lb_h].b); lb_h = (lb_h+1)%LBQ; lb_n--; }
}
// returns data length or -1 = STALL
static int dev_ctrl(uint8_t *s, uint8_t *d) {
    uint8_t rt = s[0], rq = s[1]; uint16_t v = s[2]|s[3]<<8, ix = s[4]|s[5]<<8, wl = s[6]|s[7]<<8;
    uint8_t b[128]; int n = -1;
    if (rt == 0x80 && rq == 6) {
        switch (v >> 8) {
        case 1: n = 18; memcpy(b, DD, n); break;
        case 2: n = sizeof CD; memcpy(b, CD, n); break;
        case 3: if ((v&255) == 0) { b[0]=4; b[1]=3; b[2]=9; b[3]=4; n = 4; }
                else if ((v&255) == 1) n = mkstr(b, "esp-emu"); else if ((v&255) == 2) n = mkstr(b, "HCD-sim composite");
                else if ((v&255) == 3) n = mkstr(b, "EMU0000000001"); break;
        }
    } else if (rt == 0x00 && rq == 5) { d_addr = v; return 0; }
    else if (rt == 0x00 && rq == 9) { d_cfg = v; memset(dt, 0, sizeof dt); return 0; }
    else if (rt == 0x80 && rq == 8) { b[0] = d_cfg; n = 1; }
    else if ((rt & 0xfc) == 0x80 && rq == 0) { b[0] = (rt&3)==2 ? stalled[ix&15][ix>>7&1] : 0; b[1] = 0; n = 2; }
    else if (rt == 0x02 && rq == 1 && v == 0) { stalled[ix&15][ix>>7&1] = false; dt[ix&15][ix>>7&1] = 0; return 0; }
    else if (rt == 0x01 && rq == 11) { if (ix == 2 ? v > 1 : v > 0) return -1; if (ix == 2) { d_alt = v; dt[6][1] = 0; } else if (ix == 1) dt[3][1] = dt[4][0] = dt[5][1] = 0; else dt[1][1] = dt[2][0] = 0; return 0; }
    else if (rt == 0x81 && rq == 10) { b[0] = ix == 2 ? d_alt : 0; n = 1; }
    else if (rt == 0xa1 && rq == 0xfe) { b[0] = 0; n = 1; }                   // MSC GetMaxLun
    else if (rt == 0x21 && rq == 0xff) { memset(&bot, 0, sizeof bot); return 0; } // MSC reset
    else if (rt == 0x40 && rq == 1) { if (wl > sizeof scratch) return -1; memcpy(scratch, d, wl); scratch_len = wl; return 0; }
    else if (rt == 0xc0 && rq == 1) { n = wl < scratch_len ? wl : scratch_len; memcpy(d, scratch, n); return n; }
    else if (rt == 0x40 && rq == 2) { intr_on = v; intr_cnt = 0; return 0; }
    else if (rt == 0x40 && rq == 3) { stalled[ix&15][ix>>7&1] = true; return 0; }
    else if (rt == 0x40 && rq == 4) { int64_t now = esp_timer_get_time(); t_unplug = now + v*1000LL; t_plug = t_unplug + ix*1000LL; return 0; }
    else if (rt == 0xc0 && rq == 5) { uint32_t q[8] = {n_urb[0],n_urb[1],n_urb[2],n_urb[3],n_cancel,d_alt,dt[3][1]|dt[4][0]<<1|dt[1][1]<<2|dt[2][0]<<3,n_lost}; memcpy(b, q, 32); n = 32; }
    else if (rt == 0x40 && rq == 6) { tog_model = v; return 0; }
    if (n < 0) return -1;
    if (n > wl) n = wl;
    memcpy(d, b, n); return n;
}
static void be32(uint8_t *p, uint32_t v) { p[0]=v>>24; p[1]=v>>16; p[2]=v>>8; p[3]=v; }
static bool msc_out(uint8_t *d, int len) {
    if (bot.phase == 1 && !bot.in) {
        uint32_t n = len < bot.left ? len : bot.left; memcpy(disk + bot.lba, d, n); bot.lba += n; bot.left -= n;
        if (!bot.left) bot.phase = 2; return true;
    }
    if (len != 31 || memcmp(d, "USBC", 4)) { stalled[1][1] = stalled[2][0] = true; return false; }
    uint8_t *c = d + 15; uint32_t want = d[8]|d[9]<<8|d[10]<<16|d[11]<<24;
    memcpy(&bot.tag, d+4, 4); bot.in = d[12] >> 7; bot.rlen = 0; bot.status = 0; bot.left = 0; bot.residue = 0;
    memset(bot.resp, 0, sizeof bot.resp); int bad = 0;
    switch (c[0]) {
    case 0x00: case 0x1b: case 0x1e: case 0x35: break;
    case 0x03: bot.resp[0]=0x70; bot.resp[2]=bot.sense; bot.resp[7]=10; bot.resp[12]=bot.sense?0x20:0; bot.rlen=18; bot.sense=0; break;
    case 0x12: if (c[1]&1) { bad = 1; break; }
        bot.resp[1]=0x80; bot.resp[2]=4; bot.resp[3]=2; bot.resp[4]=31; memcpy(bot.resp+8, "ESP-EMU RAMDISK         0001", 28); bot.rlen=36; break;
    case 0x1a: bot.resp[0]=3; bot.rlen=4; break;
    case 0x25: be32(bot.resp, SECT-1); be32(bot.resp+4, 512); bot.rlen=8; break;
    case 0x28: case 0x2a: { uint32_t l = (c[2]<<24|c[3]<<16|c[4]<<8|c[5]), n = c[7]<<8|c[8];
        if (l + n > SECT) { bad = 1; break; } bot.lba = l*512; bot.left = n*512; break; }
    default: bad = 1;
    }
    if (bad) { bot.status = 1; bot.sense = 5; bot.rlen = 0; }
    if (bot.rlen > (int)want) bot.rlen = want;
    bot.residue = want - (bot.left ? bot.left : bot.rlen);
    if (bot.left || bot.rlen) bot.phase = 1;
    else if (want && bot.in) { bot.phase = 2; stalled[1][1] = true; }
    else bot.phase = 2;
    return true;
}
static int msc_in(uint8_t *d, int cap) {
    if (bot.phase == 1 && bot.in) {
        int n;
        if (bot.rlen) { n = bot.rlen < cap ? bot.rlen : cap; memcpy(d, bot.resp, n); bot.phase = 2; return n; }
        n = bot.left < cap ? bot.left : cap; memcpy(d, disk + bot.lba, n); bot.lba += n; bot.left -= n; if (!bot.left) bot.phase = 2; return n;
    }
    if (bot.phase == 2) { memcpy(d, "USBS", 4); memcpy(d+4, &bot.tag, 4); memcpy(d+8, &bot.residue, 4); d[12] = bot.status; bot.phase = 0; return 13; }
    return -1;
}
// ---------------- HCD ----------------
static void finish(pipe_t_ *p, urb_t *u, usb_transfer_status_t st, int act) {
    TAILQ_REMOVE(&p->pend, u, tailq_entry); p->npend--;
    u->transfer.status = st; u->transfer.actual_num_bytes = act; u->hcd_var = ST_DONE;
    TAILQ_INSERT_TAIL(&p->done, u, tailq_entry); p->ndone++;
}
// true if the head URB completed
static bool run_head(pipe_t_ *p) {
    urb_t *u = TAILQ_FIRST(&p->pend); usb_transfer_t *t = &u->transfer; int act = -1; int num = p->ep & 15, in = p->ep >> 7;
    if (p->dev_addr != d_addr && p->type != 0) { VIOL("pipe addr %d != dev %d", p->dev_addr, d_addr); }
    if (p->type != 0 && stalled[num][in]) goto stall;
    uint8_t *od = t->data_buffer; int ol = t->num_bytes; bool lost = tog_model && (p->type == 2 || p->type == 3) && p->tog != dt[num][in];
    if (lost && !in) { int k = ol < p->mps ? ol : p->mps; od += k; ol -= k; }
    switch (p->type) {
    case 0: act = dev_ctrl(t->data_buffer, t->data_buffer + 8);
        if (act < 0) goto stall;
        if (!(t->data_buffer[0] & 0x80)) act = t->num_bytes - 8;
        act += 8; break;
    case 1: { int64_t now = esp_timer_get_time(); if (!p->due) p->due = now + (int64_t)t->num_isoc_packets * p->interval * 125;
        if (now < p->due) return false;
        p->due = 0; act = 0; int off = 0;
        for (int i = 0; i < t->num_isoc_packets; i++) {
            int n = t->isoc_packet_desc[i].num_bytes, m = n < p->mps ? n : p->mps;
            if (iso_cnt % 8 == 7) m = m < 100 ? m : 100;   // every 8th packet is short
            memset(t->data_buffer + off, iso_cnt & 255, m); if (m >= 4) memcpy(t->data_buffer + off, &iso_cnt, 4);
            iso_cnt++; t->isoc_packet_desc[i].actual_num_bytes = m; t->isoc_packet_desc[i].status = USB_TRANSFER_STATUS_COMPLETED; act += m; off += n;
        } break; }
    case 2:
        if (num == 1) act = msc_in(t->data_buffer, t->num_bytes);
        else if (num == 2) { if (ol > 0 && !msc_out(od, ol)) goto stall; act = t->num_bytes; }
        else if (num == 4) { if (lb_n == LBQ) return false; uint8_t *b = heap_caps_malloc(t->num_bytes + 1, MALLOC_CAP_SPIRAM); if (!b) return false;
            act = t->num_bytes; if (lost && !ol) free(b); else { memcpy(b, od, ol); int k = (lb_h + lb_n++) % LBQ; lb[k].b = b; lb[k].len = ol; lb[k].off = 0; } }
        else if (num == 3) { if (!lb_n) return false; int r = lb[lb_h].len - lb[lb_h].off; act = r < t->num_bytes ? r : t->num_bytes;
            memcpy(t->data_buffer, lb[lb_h].b + lb[lb_h].off, act); lb[lb_h].off += act;
            if (lb[lb_h].off == lb[lb_h].len) { free(lb[lb_h].b); lb_h = (lb_h+1)%LBQ; lb_n--; } }
        break;
    case 3: { int64_t now = esp_timer_get_time(); if (!intr_on || now < p->due) return false; p->due = now + 8000;
        memset(t->data_buffer, 0xA5, 8); memcpy(t->data_buffer, &intr_cnt, 4); intr_cnt++; act = 8; break; }
    }
    if (act < 0) return p->type == 2 && num == 1 ? (0) : false;
    if (p->type >= 2) {
        int pk = act ? (act + p->mps - 1) / p->mps : 1; if (in && act && act % p->mps == 0 && act < t->num_bytes) pk++;
        dt[num][in] ^= (lost && !in ? pk - 1 : pk) & 1; p->tog ^= (lost && in ? pk - 1 : pk) & 1;
        if (lost) { n_lost++; ESP_LOGE(TAG, "DATA TOGGLE MISMATCH ep %02x: first packet of %d-byte transfer lost", p->ep, act);
            if (in) { if (act <= p->mps && act < t->num_bytes) return false; if (act <= p->mps) return false; memmove(t->data_buffer, t->data_buffer + p->mps, act - p->mps); act -= p->mps; } }
    }
    n_urb[p->type]++; finish(p, u, USB_TRANSFER_STATUS_COMPLETED, act); p->last = HCD_PIPE_EVENT_URB_DONE; return true;
stall:
    finish(p, u, USB_TRANSFER_STATUS_STALL, 0); p->state = HCD_PIPE_STATE_HALTED; p->last = HCD_PIPE_EVENT_ERROR_STALL; return true;
}
static void port_event(hcd_port_event_t e) { port.ev = e; port.evp = true; port.cb(&port, e, port.arg, true); }
static void bus_task(void *a) {
    int64_t up = 0;
    while (1) {
        LOCK(); bool idle_poll = false; int64_t now = esp_timer_get_time();
        if (t_unplug && now >= t_unplug) { t_unplug = 0; plugged = false; ESP_LOGW(TAG, "device unplugged");
            if (port.ena) { port.ena = false; port.st = HCD_PORT_STATE_RECOVERY; port_event(HCD_PORT_EVENT_DISCONNECTION); } dev_reset(); }
        if (t_plug && now >= t_plug) { t_plug = 0; plugged = true; ESP_LOGW(TAG, "device plugged"); }
        if (port.st == HCD_PORT_STATE_DISCONNECTED && plugged && !port.evp) {
            if (!up) up = now + 300000; else if (now > up) { up = 0; port.st = HCD_PORT_STATE_DISABLED; port_event(HCD_PORT_EVENT_CONNECTION); } }
        if (port.ena && port.st == HCD_PORT_STATE_ENABLED) for (int r = 0; r < 8; r++) for (int i = 0; i < NPIPE; i++) {
            pipe_t_ *p = &P[i]; if (!p->used || p->state != HCD_PIPE_STATE_ACTIVE || !p->npend) continue;
            if (run_head(p)) p->cb(p, p->last, p->arg, false); 
            if (p->npend) idle_poll = true;
        }
        UNLOCK();
        ulTaskNotifyTake(pdTRUE, idle_poll ? 1 : pdMS_TO_TICKS(5));
    }
}
#define W(x) __wrap_##x
esp_err_t W(hcd_install)(const hcd_config_t *c) {
    if (!mx) { mx = xSemaphoreCreateMutex(); disk = heap_caps_malloc(SECT*512, MALLOC_CAP_SPIRAM); for (int i = 0; i < SECT*512; i++) disk[i] = (i>>9) ^ i; 
        xTaskCreatePinnedToCore(bus_task, "hcdsim", 4096, NULL, 19, &bus, 0); }
    ESP_LOGW(TAG, "simulated HCD active (not DWC hardware)"); return ESP_OK; }
esp_err_t W(hcd_uninstall)(void) { return ESP_OK; }
esp_err_t W(hcd_port_init)(int n, const hcd_port_config_t *c, hcd_port_handle_t *h) { LOCK(); port.cb = c->callback; port.arg = c->callback_arg; port.ctx = c->context; port.st = HCD_PORT_STATE_NOT_POWERED; UNLOCK(); *h = &port; return ESP_OK; }
esp_err_t W(hcd_port_deinit)(hcd_port_handle_t h) { return ESP_OK; }
esp_err_t W(hcd_port_command)(hcd_port_handle_t h, hcd_port_cmd_t c) {
    esp_err_t r = ESP_ERR_INVALID_STATE; if (c == HCD_PORT_CMD_RESET) vTaskDelay(pdMS_TO_TICKS(30));
    LOCK(); if (!port.evp) switch (c) {
    case HCD_PORT_CMD_POWER_ON: if (port.st == HCD_PORT_STATE_NOT_POWERED) { port.st = HCD_PORT_STATE_DISCONNECTED; r = ESP_OK; } break;
    case HCD_PORT_CMD_POWER_OFF: port.st = HCD_PORT_STATE_NOT_POWERED; port.ena = false; r = ESP_OK; break;
    case HCD_PORT_CMD_RESET: if (port.st == HCD_PORT_STATE_DISABLED || port.st == HCD_PORT_STATE_ENABLED) { dev_reset(); port.st = HCD_PORT_STATE_ENABLED; port.ena = true; r = ESP_OK; } break;
    case HCD_PORT_CMD_DISABLE: port.st = HCD_PORT_STATE_DISABLED; port.ena = false; r = ESP_OK; break;
    case HCD_PORT_CMD_SUSPEND: port.st = HCD_PORT_STATE_SUSPENDED; r = ESP_OK; break;
    case HCD_PORT_CMD_RESUME: port.st = HCD_PORT_STATE_ENABLED; r = ESP_OK; break; }
    UNLOCK(); return r; }
hcd_port_state_t W(hcd_port_get_state)(hcd_port_handle_t h) { return port.st; }
esp_err_t W(hcd_port_get_speed)(hcd_port_handle_t h, usb_speed_t *s) { *s = USB_SPEED_HIGH; return port.ena ? ESP_OK : ESP_ERR_INVALID_STATE; }
hcd_port_event_t W(hcd_port_handle_event)(hcd_port_handle_t h) { LOCK(); hcd_port_event_t e = port.evp ? port.ev : HCD_PORT_EVENT_NONE; port.evp = false; UNLOCK(); return e; }
esp_err_t W(hcd_port_recover)(hcd_port_handle_t h) { LOCK(); int n = 0; for (int i = 0; i < NPIPE; i++) n += P[i].used; esp_err_t r = ESP_ERR_INVALID_STATE;
    if (port.st == HCD_PORT_STATE_RECOVERY && !n) { port.st = HCD_PORT_STATE_NOT_POWERED; port.evp = false; r = ESP_OK; } else VIOL("recover st=%d pipes=%d", port.st, n); UNLOCK(); return r; }
void *W(hcd_port_get_context)(hcd_port_handle_t h) { return port.ctx; }
esp_err_t W(hcd_pipe_alloc)(hcd_port_handle_t h, const hcd_pipe_config_t *c, hcd_pipe_handle_t *o) {
    LOCK(); pipe_t_ *p = NULL; for (int i = 0; i < NPIPE; i++) if (!P[i].used) { p = &P[i]; break; }
    if (!p || !port.ena) { UNLOCK(); return p ? ESP_ERR_INVALID_STATE : ESP_ERR_NOT_SUPPORTED; }
    memset(p, 0, sizeof *p); TAILQ_INIT(&p->pend); TAILQ_INIT(&p->done); p->used = true; p->cb = c->callback; p->arg = c->callback_arg; p->ctx = c->context; p->dev_addr = c->dev_addr;
    if (c->ep_desc) { p->ep = c->ep_desc->bEndpointAddress; p->type = c->ep_desc->bmAttributes & 3; p->mps = USB_EP_DESC_GET_MPS(c->ep_desc); p->interval = p->type == 1 ? 1 << (c->ep_desc->bInterval - 1) : 1; }
    else p->mps = 64;
    UNLOCK(); *o = p; return ESP_OK; }
int W(hcd_pipe_get_mps)(hcd_pipe_handle_t h) { return ((pipe_t_ *)h)->mps; }
esp_err_t W(hcd_pipe_free)(hcd_pipe_handle_t h) { pipe_t_ *p = h; LOCK(); esp_err_t r = ESP_ERR_INVALID_STATE; if (!p->npend && !p->ndone) { p->used = false; r = ESP_OK; } else VIOL("pipe_free ep %02x with urbs", p->ep); UNLOCK(); return r; }
esp_err_t W(hcd_pipe_update_mps)(hcd_pipe_handle_t h, int m) { ((pipe_t_ *)h)->mps = m; return ESP_OK; }
esp_err_t W(hcd_pipe_update_dev_addr)(hcd_pipe_handle_t h, uint8_t a) { ((pipe_t_ *)h)->dev_addr = a; return ESP_OK; }
void *W(hcd_pipe_get_context)(hcd_pipe_handle_t h) { return ((pipe_t_ *)h)->ctx; }
hcd_pipe_state_t W(hcd_pipe_get_state)(hcd_pipe_handle_t h) { return ((pipe_t_ *)h)->state; }
unsigned W(hcd_pipe_get_num_urbs)(hcd_pipe_handle_t h) { pipe_t_ *p = h; return p->npend + p->ndone; }
hcd_pipe_event_t W(hcd_pipe_get_event)(hcd_pipe_handle_t h) { pipe_t_ *p = h; hcd_pipe_event_t e = p->last; p->last = HCD_PIPE_EVENT_NONE; return e; }
esp_err_t W(hcd_pipe_command)(hcd_pipe_handle_t h, hcd_pipe_cmd_t c) {
    pipe_t_ *p = h; esp_err_t r = ESP_OK; LOCK();
    if (c == HCD_PIPE_CMD_HALT) p->state = HCD_PIPE_STATE_HALTED;
    else if (c == HCD_PIPE_CMD_FLUSH) { if (p->state != HCD_PIPE_STATE_HALTED) r = ESP_ERR_INVALID_STATE; else { bool any = false; urb_t *u; int st = port.ena ? USB_TRANSFER_STATUS_CANCELED : USB_TRANSFER_STATUS_NO_DEVICE;
        while ((u = TAILQ_FIRST(&p->pend))) { for (int i = 0; i < u->transfer.num_isoc_packets; i++) { u->transfer.isoc_packet_desc[i].actual_num_bytes = 0; u->transfer.isoc_packet_desc[i].status = st; }
            finish(p, u, st, 0); n_cancel++; any = true; } p->due = 0; if (any) p->cb(p, HCD_PIPE_EVENT_URB_DONE, p->arg, false); } }
    else if (c == HCD_PIPE_CMD_RESET_DATA_TOGGLE) { if (p->state != HCD_PIPE_STATE_HALTED) r = ESP_ERR_INVALID_STATE; else p->tog = 0; }
    else { if (p->state != HCD_PIPE_STATE_HALTED || !port.ena) r = ESP_ERR_INVALID_STATE; else p->state = HCD_PIPE_STATE_ACTIVE; }
    UNLOCK(); xTaskNotifyGive(bus); return r; }
esp_err_t W(hcd_urb_enqueue)(hcd_pipe_handle_t h, urb_t *u) {
    pipe_t_ *p = h; usb_transfer_t *t = &u->transfer;
    if (u->hcd_ptr || u->hcd_var != ST_IDLE) { VIOL("urb busy"); return ESP_ERR_INVALID_STATE; }
    if (t->num_bytes > t->data_buffer_size) VIOL("num_bytes %d > buffer %d", t->num_bytes, t->data_buffer_size);
    if (p->type == 3 && (t->num_bytes == 0 || (t->num_bytes + p->mps - 1) / p->mps > 32)) VIOL("intr qtd len=%d mps=%d", t->num_bytes, p->mps);
    if (p->type == 2 && t->num_bytes > 0x1ffff) VIOL("bulk len=%d", t->num_bytes);
    if (p->type == 1) { if (t->num_isoc_packets * p->interval > 64) return ESP_ERR_INVALID_SIZE; if (t->num_isoc_packets * p->interval > 61) VIOL("iso desc %d", t->num_isoc_packets * p->interval); }
    LOCK(); if (port.st != HCD_PORT_STATE_ENABLED || p->state != HCD_PIPE_STATE_ACTIVE) { UNLOCK(); return ESP_ERR_INVALID_STATE; }
    u->hcd_ptr = p; u->hcd_var = ST_PENDING; TAILQ_INSERT_TAIL(&p->pend, u, tailq_entry); p->npend++; UNLOCK(); xTaskNotifyGive(bus); return ESP_OK; }
urb_t *W(hcd_urb_dequeue)(hcd_pipe_handle_t h) { pipe_t_ *p = h; LOCK(); urb_t *u = TAILQ_FIRST(&p->done); if (u) { TAILQ_REMOVE(&p->done, u, tailq_entry); p->ndone--; u->hcd_ptr = NULL; u->hcd_var = ST_IDLE; } UNLOCK(); return u; }
esp_err_t W(hcd_urb_abort)(urb_t *u) { return ESP_ERR_NOT_SUPPORTED; }
