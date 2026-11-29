// The chat and the trigger messages hidden (MsgHidePass, layout 52), against a fake game UI: the two
// CSimpleMessageFrames at [ui+0x3ec] / [ui+0x3e8] hidden with their vt+0x64 and shown with vt+0x68 (the
// game's simple frame hide / show, stubbed), each on its own bit, hidden again when the game shows one, shown
// again once when turned off, a new game's frames fresh; a frame of another class refused (nothing called).
#include "../twc-game.cpp"
#include "check.h"

static BYTE *img;
static BYTE ui[0x500], ui2[0x500], chat[0x200], msgs[0x200], other[0x200], vtable[0x100], badVt[0x100];
static int hides[3], shows[3];
static void *fakeUi;
static int Idx(void *f) { return f == chat ? 0 : f == msgs ? 1 : 2; }
static void __fastcall FHide(BYTE *f, int) { hides[Idx(f)]++; *(DWORD *)(f + 0x94) = 0; }
static void __fastcall FShow(BYTE *f, int) { shows[Idx(f)]++; *(DWORD *)(f + 0x94) = 1; }
static void *__fastcall FakeGetUi(int, int) { return fakeUi; }
static void Stub(DWORD rva, const void *fn) { img[rva - 1] = 0xCC, img[rva] = 0xE9, *(LONG *)(img + rva + 1) = (LONG)((BYTE *)fn - (img + rva + 5)); }

int main() {
    strcpy_s(g_logPath, "msghide.log"); DeleteFileA("msghide.log");
    static Shared sh; g_shared = &sh;
    img = (BYTE *)VirtualAlloc(nullptr, 0x1000000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    g_base = img; g_imageSize = 0x1000000;
    Stub(RVA_SIMPLE_HIDE, FHide), Stub(RVA_SIMPLE_SHOW, FShow);
    // the frames' vtable in the image's data, as the game's: +0x64 the hide, +0x68 the show
    BYTE *vt = img + RVA_MSG_FRAME_VT;
    *(DWORD *)(vt + 0x64) = (DWORD)(img + RVA_SIMPLE_HIDE), *(DWORD *)(vt + 0x68) = (DWORD)(img + RVA_SIMPLE_SHOW);
    BYTE *vt2 = img + 0xa00000;
    *(DWORD *)(vt2 + 0x64) = (DWORD)(img + RVA_SIMPLE_HIDE), *(DWORD *)(vt2 + 0x68) = (DWORD)(img + RVA_SIMPLE_SHOW);
    DWORD old;                                              // data, not code (UiFrame refuses a vtable on an executable page)
    VirtualProtect(vt, 0x1000, PAGE_READWRITE, &old), VirtualProtect(vt2, 0x1000, PAGE_READWRITE, &old);
    for (BYTE *f : { chat, msgs })
        *(DWORD *)f = (DWORD)vt, *(DWORD *)(f + 0x94) = 1;
    g_getUi = FakeGetUi;
    *(DWORD *)ui = *(DWORD *)ui2 = 0x1234; g_uiVtable = 0x1234;
    *(BYTE **)(ui + UI_CHAT) = chat, *(BYTE **)(ui + UI_MESSAGES) = msgs;

    // not in a game / nothing wanted: nothing
    MsgHidePass();
    fakeUi = ui;
    MsgHidePass();
    CHECK(!hides[0] && !hides[1] && !shows[0] && !shows[1] && sh.mhState == 0, "nothing wanted: no calls");
    // the chat hidden at once; the messages left alone
    sh.mhOn = 1; MsgHidePass();
    bool chatOnly = hides[0] == 1 && !hides[1] && sh.mhState == 1;
    MsgHidePass();
    bool notAgain = hides[0] == 1;                          // still hidden (and the 1.5 s not up): nothing
    *(DWORD *)(chat + 0x94) = 1;                            // the game showed it: hidden again on the next 1.5 s pass
    Sleep(1600); MsgHidePass();
    CHECK(chatOnly && notAgain && hides[0] == 2 && !hides[1], "the chat hidden at once (bit 1 only), not called while hidden, hidden again when the game shows it");
    // both; then the chat off: shown again once, the messages stay
    sh.mhOn = 3; MsgHidePass();
    bool both = hides[1] == 1 && sh.mhState == 3;
    sh.mhOn = 2; MsgHidePass(); MsgHidePass();
    CHECK(both && shows[0] == 1 && !shows[1] && sh.mhState == 2 && *(DWORD *)(chat + 0x94) == 1, "both hidden (3); the chat off: shown again once, the messages still hidden (state %lu)", sh.mhState);
    // a new game: its frames fresh (hidden again); out of a game: the state cleared
    *(DWORD *)(msgs + 0x94) = 1; fakeUi = ui2; *(BYTE **)(ui2 + UI_MESSAGES) = msgs, *(BYTE **)(ui2 + UI_CHAT) = chat;
    MsgHidePass();
    bool fresh = hides[1] == 2;
    fakeUi = nullptr; MsgHidePass();
    CHECK(fresh && sh.mhState == 0, "a new game: hidden at once again; between games: nothing hidden");
    // off: shown again, once
    fakeUi = ui; sh.mhOn = 2; MsgHidePass(); sh.mhOn = 0; MsgHidePass(); MsgHidePass();
    CHECK(shows[1] == 1 && sh.mhState == 0, "turned off: the messages shown again once (%d)", shows[1]);
    // a frame of another class at the chat's place: refused, nothing called, for good
    *(DWORD *)other = (DWORD)vt2, *(DWORD *)(other + 0x94) = 1;
    *(BYTE **)(ui + UI_CHAT) = other;
    int h0 = hides[2] + hides[0];
    sh.mhOn = 1; MsgHidePass(); MsgHidePass();
    CHECK(hides[2] + hides[0] == h0 && (sh.mhState & 0x80000000) && g_mhBad, "a frame that isn't a CSimpleMessageFrame: refused (nothing called, state %08lX)", sh.mhState);
    Verdict();
    return g_fails;
}
