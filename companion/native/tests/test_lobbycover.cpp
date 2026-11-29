// The menus' cover drawn by the game (CoverPass, layout 54), against a stand-in D3D9 device: while the
// login runs, the device's Present slot is ours and each frame is cleared black, the line's pixels and
// the bar drawn over it in a few Clears (the viewport and the scissor test put back after), then the
// game's Present; no cover in a game, with the cover off, once the login is done (the slot given back)
// or when nothing moved for 45 s; a slot someone else changed is left as it is.
#include "../twc-game.cpp"
#include "check.h"

static BYTE *img;
static void *devVt[120], *surfVt[20];
static struct { void **vt; } dev = { devVt }, surf = { surfVt };
static BYTE renderer[0x800];
static int presents, clears, bigClears, textRects, blackClears, sets, rsSets;
static DWORD lastColour;
static DevViewport curVp = { 10, 20, 300, 200, 0, 1 };
static DWORD scissor = 1;
static HRESULT __stdcall FPresent(void *, const RECT *, const RECT *, HWND, const void *) { presents++; return 0; }
static HRESULT __stdcall FOtherPresent(void *, const RECT *, const RECT *, HWND, const void *) { return 0; }
static HRESULT __stdcall FClear(void *d, DWORD n, const DevRect *r, DWORD flags, DWORD colour, float, DWORD) {
    clears++, lastColour = colour;
    if (!n && colour == 0xFF000000 && flags == 1 && curVp.w == 1920 && curVp.h == 1080 && !scissor)
        blackClears++;                                      // the whole back buffer: the viewport set to all of it, no scissor
    if (n > 50 && colour == 0xFFE8E8E8)
        textRects = (int)n, bigClears++;
    return 0;
}
static HRESULT __stdcall FGetVp(void *, DevViewport *v) { *v = curVp; return 0; }
static HRESULT __stdcall FSetVp(void *, DevViewport *v) { curVp = *v; sets++; return 0; }
static HRESULT __stdcall FGetRs(void *, DWORD s, DWORD *v) { *v = s == RS_SCISSOR ? scissor : 0; return 0; }
static HRESULT __stdcall FSetRs(void *, DWORD s, DWORD v) { if (s == RS_SCISSOR) scissor = v, rsSets++; return 0; }
static HRESULT __stdcall FBackBuffer(void *, UINT, UINT, DWORD, void **out) { *out = &surf; return 0; }
static HRESULT __stdcall FDesc(void *, DWORD *d) { d[6] = 1920, d[7] = 1080; return 0; }
static ULONG __stdcall FRelease(void *) { return 0; }
static void *gameUi;
static void *__fastcall FakeGetUi(int, int) { return gameUi; }
static HRESULT Frame() { return ((PresentFn)devVt[DEV_PRESENT])(&dev, nullptr, nullptr, nullptr, nullptr); }

int main() {
    strcpy_s(g_logPath, "lobbycover.log"); DeleteFileA("lobbycover.log");
    static Shared sh; g_shared = &sh;
    img = (BYTE *)VirtualAlloc(nullptr, 0x1000000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    g_base = img; g_imageSize = 0x1000000;
    g_getUi = FakeGetUi;
    // the renderer the game keeps at +d1aca8, its device at +0x5a0
    *(DWORD *)renderer = (DWORD)(img + RVA_RENDERER_VT), *(void **)(renderer + R_DEVICE) = &dev;
    *(BYTE **)(img + RVA_RENDERER) = renderer;
    devVt[DEV_PRESENT] = (void *)FPresent, devVt[DEV_CLEAR] = (void *)FClear, devVt[DEV_GET_VIEWPORT] = (void *)FGetVp, devVt[DEV_SET_VIEWPORT] = (void *)FSetVp;
    devVt[DEV_GET_RENDER_STATE] = (void *)FGetRs, devVt[DEV_SET_RENDER_STATE] = (void *)FSetRs, devVt[DEV_GET_BACK_BUFFER] = (void *)FBackBuffer;
    surfVt[SURF_GET_DESC] = (void *)FDesc, surfVt[2] = (void *)FRelease;

    // off: the slot left alone
    sh.blOn = 1, g_blStep = 1, sh.blState = 1;
    CoverPass();
    CHECK(devVt[DEV_PRESENT] == (void *)FPresent && !g_lcLine[0] && sh.lcState == 0, "the cover off: Present left alone");
    // on, connecting: Present ours, a frame painted over and then presented
    sh.lcOn = 1;
    CoverPass();
    bool hooked = devVt[DEV_PRESENT] == (void *)CoverPresent && sh.lcState == 1 && !strcmp(g_lcLine, "Connecting to Battle.net...");
    Frame();
    CHECK(hooked && presents == 1 && blackClears == 1 && bigClears == 1 && textRects > 50 && lastColour == 0xFFF5A623,
          "connecting: Present ours, the frame cleared black over all of it, the line as %d rects, the bar, then the game's Present", textRects);
    CHECK(curVp.x == 10 && curVp.w == 300 && scissor == 1 && rsSets == 2, "the viewport and the scissor test put back after (%lu x %lu, scissor %lu)", curVp.w, curVp.h, scissor);
    // the same line: not drawn again (the rects kept); another line: drawn again
    int r0 = textRects;
    Frame();
    sh.blState = 9, sh.blTries = 2, g_blStep = 14;
    strcpy_s(sh.blGame, "TWRPG 1.0"), strcpy_s(sh.blWhy, "Unable to join game.");
    CoverPass(); Frame();
    FILE *f = nullptr;                                         // for a look at it: x1 y1 x2 y2 a line
    if (!fopen_s(&f, "cover_rects.txt", "w") && f) {
        for (int i = 0; i < g_lcRectN; i++)
            fprintf(f, "%ld %ld %ld %ld\n", g_lcRects[i].x1, g_lcRects[i].y1, g_lcRects[i].x2, g_lcRects[i].y2);
        fclose(f);
    }
    CHECK(presents == 3 && strstr(g_lcLine, "'TWRPG 1.0' isn't there yet - trying again (try 3)") && strstr(g_lcLine, "Unable to join game.") && textRects != r0,
          "a try that failed: '%s' (%d rects)", g_lcLine, textRects);
    // a game: no cover (the frame presented as it is)
    static BYTE uiObj[0x10]; *(DWORD *)uiObj = 0x1234; g_uiVtable = 0x1234; gameUi = uiObj;
    int b0 = blackClears;
    CoverPass(); Frame();
    CHECK(!g_lcLine[0] && blackClears == b0 && presents == 4, "in a game: no cover, the frame presented as it is");
    gameUi = nullptr;
    // nothing moving for 45 s: no cover
    sh.blState = 2, g_blStep = 2;
    CoverPass();
    bool back = g_lcLine[0] != 0;
    g_lcStateAt -= 46000; CoverPass();
    CHECK(back && !g_lcLine[0], "the same step for 45 s: no cover");
    // the login done: the slot given back
    g_blStep = 9, sh.blState = 10;
    CoverPass();
    CHECK(devVt[DEV_PRESENT] == (void *)FPresent && !g_lcSlot && sh.lcState == 0, "the login done: the game's Present again");
    // someone else's hook in the slot since ours: left as it is
    g_blStep = 1, sh.blState = 1, g_lcStateKey = 0xFFFFFFFF;
    CoverPass();
    devVt[DEV_PRESENT] = (void *)FOtherPresent;
    g_blStep = 9; CoverPass();
    CHECK(devVt[DEV_PRESENT] == (void *)FOtherPresent && !g_lcSlot, "a slot changed by someone else since: left as it is");
    devVt[DEV_PRESENT] = (void *)FPresent;
    // unload: no line, the slot back
    g_blStep = 1; CoverPass(); CoverOff();
    CHECK(devVt[DEV_PRESENT] == (void *)FPresent && !g_lcLine[0], "unload: the slot given back");
    Verdict();
    return g_fails;
}
