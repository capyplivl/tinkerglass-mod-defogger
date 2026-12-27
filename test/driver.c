/* The mod against a temp folder and a pretended DJI UI (exported below, found as on the goggles).
 * Each start() is a fresh dji_glasses; reboot() is a new power-on, which turns DJI's defogging off. */
#include "../defogger.c"
#include <stdlib.h>
#include <stdarg.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

static int fan, sets, stuck, osd_there, osd_vmt;
static const char *dir;
static char mode[32] = "Always on";
void *__vmt_DuOSDView = &osd_vmt;               /* only its address counts */
static void *osd_view = &__vmt_DuOSDView;
int CoreGroup_CountViews(void *g) { (void)g; return osd_there; }
void *CoreGroup_GetViewAtIndex(void *g, int i) { (void)g; (void)i; return &osd_view; }
char DeviceFanControlgState, __vmt_DeviceFanControlState;
void *EwGetAutoObject(void *o, void *c) { CHECK(osd_there && c == &__vmt_DeviceFanControlState); return o; }
/* bytes above the low one are garbage, as DJI's bool getters may leave them */
int DeviceFanControlState_OnGetLockToMaxSpeedStatus(void *s) { CHECK(s == &DeviceFanControlgState); return 0x100 | fan; }
void DeviceFanControlState_OnSetLockToMaxSpeedStatus(void *s, int v) { CHECK(s == &DeviceFanControlgState && v == 1); sets++; if (!stuck) fan = v; }

static void h_log(char l, const char *c, const char *f, ...) { va_list a; va_start(a, f); printf("%c %s ", l, c); vprintf(f, a); puts(""); va_end(a); }
static int h_cfg(const char *m, const char *k, char *o, int n) { (void)m; CHECK(!strcmp(k, "mode")); return snprintf(o, (size_t)n, "%s", mode); }
static int h_path(int kind, const char *m, char *o, int n) { (void)m; return snprintf(o, (size_t)n, "%s/%s", dir, kind == TG_PATH_KIND_RUN ? "run" : "data"); }
static tg_host host = { .sdk = "x", .mod_id = "defogger", .log = h_log, .cfg_get = h_cfg, .path = h_path };

static int64_t now = 1000;
static int boot;
static void run_s(double s) { for (int i = 0; i < s * 1000; i += TICK_MS) { now += TICK_MS; sample(&host); turn(now); } }
static void start(void) {
    g_value = -1; g_press = 0; g_reload = 1; g_mode = -1; g_pending = g_tries = g_failed = g_base = 0;
    g_seen_at = g_pressed_at = g_on_at = g_changed_at = 0; memset(&S, 0, sizeof S);
    snprintf(g_boot, sizeof g_boot, "boot-%d", boot);
    osd_there = 0; sets = 0;
    CHECK(tg_mod_init(&host) == 0 && resolve() == 0);
    run_s(3); CHECK(!sets && g_value < 0);      /* the UI is not up: its objects are not touched */
    osd_there = 1;
}
static void reboot(void) { boot++; fan = 0; start(); }
static void set_mode(const char *m) { snprintf(mode, sizeof mode, "%s", m); tg_mod_changed(TG_CHANGED_CONFIG); }
static void forget(void) { char p[500]; h_path(TG_PATH_KIND_DATA, NULL, p, 480); strcat(p, "/state"); unlink(p); }
static int says(const char *want) {
    char p[500], t[400] = ""; h_path(TG_PATH_KIND_RUN, NULL, p, 400); strcat(p, "/" TG_HOME_STATUS);
    FILE *f = fopen(p, "r"); CHECK(f); size_t n = fread(t, 1, sizeof t - 1, f); t[n] = 0; fclose(f);
    if (!strstr(t, want)) fprintf(stderr, "status: %s\n", t);
    return strstr(t, want) != NULL;
}

int main(int argc, char **argv) {
    CHECK(argc == 2); dir = argv[1];

    /* Always on: at each power-on, once */
    reboot(); run_s(4); CHECK(!fan); run_s(4); CHECK(fan && sets == 1); run_s(20); CHECK(sets == 1 && says("value=On"));
    reboot(); run_s(12); CHECK(fan && sets == 1);
    /* off by hand: stays off, also when only the UI starts again; on again at the next power-on */
    fan = 0; run_s(30); CHECK(!fan && sets == 1);
    start(); run_s(30); CHECK(!fan && !sets);
    reboot(); run_s(12); CHECK(fan);
    /* the UI starts again and the fan forgot: as it was */
    fan = 0; start(); run_s(12); CHECK(fan && sets == 1);
    /* on already: nothing to press */
    boot++; fan = 1; start(); run_s(12); CHECK(fan && !sets);

    /* Last setting */
    set_mode("Last setting"); run_s(1);
    reboot(); run_s(12); CHECK(fan && sets == 1);
    fan = 0; run_s(10); reboot(); run_s(12); CHECK(!fan && !sets);
    fan = 1; run_s(10); reboot(); run_s(12); CHECK(fan);
    fan = 0; run_s(1);                          /* it drops while the goggles switch off: not the user's */
    reboot(); run_s(12); CHECK(fan);

    /* Stock: never pressed; what is on when "last setting" is chosen counts */
    set_mode("Stock"); reboot(); run_s(30); CHECK(!fan && !sets);
    set_mode("Last setting"); run_s(1); reboot(); run_s(12); CHECK(!fan && !sets);
    /* "Always on" chosen while running: now */
    set_mode("Always on"); run_s(1); CHECK(fan && sets == 1);

    /* a switch that does not follow: three tries, then left alone; "last setting" is not lost by it */
    stuck = 1; reboot(); run_s(60); CHECK(!fan && sets == TRIES && says("does not follow"));
    set_mode("Last setting"); stuck = 0; reboot(); run_s(12);
    set_mode("Always on"); run_s(5); set_mode("Last setting"); run_s(5); CHECK(fan);
    stuck = 1; reboot(); run_s(60); CHECK(!fan && sets == TRIES);
    stuck = 0; reboot(); run_s(12); CHECK(fan);

    /* a press that takes the UI down: not repeated in this power-on, once more at the next, then never */
    set_mode("Always on"); forget();
    reboot(); while (!sets) run_s(0.25);
    fan = 0; start(); run_s(30); CHECK(!sets && says("the UI stopped"));
    reboot(); while (!sets) run_s(0.25);
    reboot(); run_s(30); CHECK(!sets && !fan && says("the UI stopped"));
    /* until the user asks for it again */
    set_mode("Stock"); run_s(1); set_mode("Always on"); run_s(5); CHECK(fan);
    reboot(); run_s(12); CHECK(fan);

    /* a damaged file counts as none */
    char p[500]; h_path(TG_PATH_KIND_DATA, NULL, p, 480); strcat(p, "/state");
    FILE *f = fopen(p, "w"); CHECK(f); fputs("garbage", f); fclose(f);
    reboot(); run_s(12); CHECK(fan);
    puts("defogger ok");
    return 0;
}
