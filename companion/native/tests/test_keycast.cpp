// harness: quickcast keys as WFE does them (KeyCast): the key's button pressed on the game thread
// through its own click (vtable +0x6c, 1, [+0x138] bit 2 during), then the click at the cursor
// when the game wants a target; the key kept from the game. A fake game image and a fake
// "Warcraft III" window of our own (never shown in front, no real keys or clicks: g_click is ours,
// key states are faked)
#define GetKeyState FakeKeyState
#define GetAsyncKeyState FakeAsync
#include "../twc-game.cpp"
#include "check.h"
#undef GetKeyState
#undef GetAsyncKeyState
static int syncVk[256], asyncVk[256];
SHORT WINAPI FakeKeyState(int vk) { return syncVk[vk & 0xff] ? (SHORT)0x8000 : 0; }
SHORT WINAPI FakeAsync(int vk) { return asyncVk[vk & 0xff] ? (SHORT)0x8000 : 0; }
static BYTE *img;
static BYTE ui[0x400], card[0x200], btns[12][0x200], *rowBtns[3][4], rowsTab[3][16], chat[0x200], upper[0x200];
static BYTE inv[0x200], invTab[6][8], items[6][0x200], datas[18][0x700], abils[18][0x100], targetMode[0x40];
static void *__fastcall FakeGetUi(int, int) { return ui; }
static int presses, pressArg, flagsSeen; static void *pressThis; static bool aims[0x1000];
static int __fastcall FakePress(BYTE *b, int, int arg) {
    presses++, pressArg = arg, pressThis = b, flagsSeen = *(DWORD *)(b + BTN_FLAGS);
    if (aims[(b - (BYTE *)0) & 0xfff])
        *(DWORD *)(ui + UI_MODE) = *(DWORD *)(ui + UI_TARGET_MODE);  // a targeted ability: the game asks for a target
    return 1;
}
static int __fastcall FaultPress(BYTE *, int, int) { return *(volatile int *)8; }
static int clicks, rightUps, rightUpAtPress; static DWORD clickFlags;
static void FakeClick(DWORD f) { clicks++, clickFlags = f; }
static void FakeRightUp() { rightUps++, rightUpAtPress = presses; }
static LPARAM extra;
static LPARAM WINAPI FakeExtra() { return extra; }
static int gameKeys, gameChars, gameEsc;
static DWORD fakeNow;
static DWORD WINAPI FakeNow() { return fakeNow; }
static LRESULT CALLBACK GameProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_KEYDOWN)
        gameKeys++, gameEsc += wp == VK_ESCAPE;
    if (m == WM_CHAR)
        gameChars++;
    return DefWindowProcA(w, m, wp, lp);
}
static void Stub(DWORD rva, void *to) { BYTE *p = img + rva; p[-1] = 0xCC; p[0] = 0xE9; *(LONG *)(p + 1) = (LONG)((BYTE *)to - (p + 5)); }
static void Button(BYTE *b, int k, bool aim, DWORD vt) {
    *(DWORD *)b = vt; *(DWORD *)(b + BTN_FLAGS) = 0x10; *(BYTE **)(b + BTN_DATA) = datas[k];
    *(BYTE **)(datas[k] + 0x6d4) = abils[k]; *(DWORD *)(abils[k] + 0x34) = 'AHtb';
    aims[(b - (BYTE *)0) & 0xfff] = aim;
}
static void Idle() { *(DWORD *)(ui + UI_MODE) = 0x99; }
int main() {
    strcpy_s(g_logPath, "keycast.log"); DeleteFileA("keycast.log");
    static Shared sh; g_shared = &sh;
    img = (BYTE *)VirtualAlloc(nullptr, 0x1000000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    g_base = img; g_imageSize = 0x1000000;
    Stub(0x200000, FakePress); Stub(0x200100, FaultPress);
    DWORD old; VirtualProtect(img + 0xaaa000, 0x4000, PAGE_READWRITE, &old);
    DWORD *btnVt = (DWORD *)(img + 0xaac000); btnVt[BTN_CLICK / 4] = (DWORD)(img + 0x200000);
    DWORD *badVt = (DWORD *)(img + 0xaac400); badVt[BTN_CLICK / 4] = (DWORD)(img + 0x200100);
    *(DWORD *)ui = (DWORD)(img + RVA_UI_VTABLE); g_uiVtable = *(DWORD *)ui;
    *(BYTE **)(ui + UI_TARGET_MODE) = targetMode; Idle();
    *(BYTE **)(ui + 0x3c8) = card; *(BYTE **)(ui + UI_CHAT_STATE) = chat; *(BYTE **)(ui + UI_UPPER_BAR) = upper; *(DWORD *)(upper + 0x164) = 1;
    *(int *)(card + 0x124) = 3; *(int *)(card + 0x128) = 4; *(BYTE **)(card + 0x154) = (BYTE *)rowsTab;
    for (int i = 0; i < 12; i++) { Button(btns[i], i, i != 9, (DWORD)btnVt); rowBtns[i / 4][i % 4] = btns[i]; }
    for (int r = 0; r < 3; r++) { *(DWORD *)(rowsTab[r] + 4) = 4; *(BYTE ***)(rowsTab[r] + 8) = rowBtns[r]; }
    BYTE *console = ui + 0x300; *(BYTE **)(ui + 0x3c4) = console; *(BYTE **)(console + 0x148) = inv;
    *(int *)(inv + 0x12c) = 6; *(BYTE **)(inv + 0x130) = (BYTE *)invTab;
    for (int i = 0; i < 6; i++) { Button(items[i], 12 + i, false, (DWORD)btnVt); *(BYTE **)(invTab[i] + 4) = items[i]; }
    g_getUi = FakeGetUi; g_click = FakeClick; g_rightUp = FakeRightUp; g_msgExtra = FakeExtra;
    // TWRPG's keys: Q W E R the bottom row (slots 8-11), items on the numpad
    g_shared->qkVk[8] = 'Q', g_shared->qkVk[9] = 'W', g_shared->qkVk[10] = 'E', g_shared->qkVk[12] = VK_NUMPAD7;
    WNDCLASSA wc = {}; wc.lpfnWndProc = GameProc; wc.lpszClassName = "Warcraft III"; wc.hInstance = GetModuleHandleA(0);
    RegisterClassA(&wc);
    HWND wnd = CreateWindowA("Warcraft III", "Warcraft III", WS_OVERLAPPEDWINDOW, -3000, -3000, 200, 100, 0, 0, wc.hInstance, 0);
    ShowWindow(wnd, SW_SHOWNOACTIVATE);

    CHECK(!KeyCast('Q') && presses == 0, "off (the companion hasn't asked): nothing");
    g_shared->qkOn = 1; FollowKeyCast(0);
    CHECK(g_shared->qkState == 1 && g_oldProc, "on: the game window is ours (state %lu)", g_shared->qkState);
    bool r = KeyCast('Q');
    CHECK(r && presses == 1 && pressThis == btns[8] && pressArg == 1 && (flagsSeen & 2) && *(DWORD *)(btns[8] + BTN_FLAGS) == 0x10 && clicks == 1 && clickFlags == 0
        && g_shared->qkPressed == 1 && g_shared->qkClicked == 1,
        "Q: slot 8's button pressed with 1 (bit 2 during, flags back), the game wants a target: clicked at once, no Shift");
    Idle();
    r = KeyCast('W');
    CHECK(r && presses == 2 && pressThis == btns[9] && clicks == 1, "W: an instant ability: pressed, no click, the key kept from the game");
    *(DWORD *)(abils[10] + 0x20) = 0x200;
    r = KeyCast('E');
    CHECK(!r && presses == 2, "E cooling down: not pressed, the key goes to the game (as WFE)");
    *(DWORD *)(abils[10] + 0x20) = 0;
    *(DWORD *)(btns[10] + BTN_DATA) = 0;
    CHECK(!KeyCast('E') && presses == 2, "an empty slot: the game's key");
    *(BYTE **)(btns[10] + BTN_DATA) = datas[10];
    CHECK(!KeyCast('R') && !KeyCast('Z') && presses == 2, "keys that don't quickcast: the game's");
    syncVk[VK_CONTROL] = 1;
    CHECK(!KeyCast('Q') && presses == 2, "Ctrl+Q: the game's (a control group or so)");
    syncVk[VK_CONTROL] = 0;
    // the keys passed on to the game, counted by why (the 10 s log line): cooling, empty, Ctrl; keys that don't quickcast not
    CHECK(g_kcPass[KP_COOLING] >= 1 && g_kcPass[KP_EMPTY] >= 1 && g_kcPass[KP_MODS] == 1 && g_kcPass[KP_CHAT] == 0,
        "passed on, counted by why: cooling %ld, empty %ld, Ctrl %ld (keys that don't quickcast not counted)", g_kcPass[KP_COOLING], g_kcPass[KP_EMPTY], g_kcPass[KP_MODS]);
    KcPassLog(g_kcNow() + 20000);
    CHECK(g_kcPass[KP_COOLING] == 0 && g_kcPass[KP_EMPTY] == 0 && g_kcPass[KP_MODS] == 0, "logged: the counts start again");
    syncVk[VK_SHIFT] = asyncVk[VK_SHIFT] = 1; Idle();
    KeyCast('Q');
    DWORD held = clickFlags;
    asyncVk[VK_SHIFT] = 0; Idle();
    KeyCast('Q');
    syncVk[VK_SHIFT] = 0;
    CHECK(held == 1 && clickFlags == 3 && clicks == 3, "Shift (a queued order): kept while held (1), pressed around the click once it's up (3)");
    // WFE's checks (0x10066a86..abb)
    int before = presses;
    *(DWORD *)(ui + UI_BUSY) = 1; bool c1 = KeyCast('Q'); *(DWORD *)(ui + UI_BUSY) = 0;
    *(DWORD *)(upper + 0x164) = 0; bool c2 = KeyCast('Q'); *(DWORD *)(upper + 0x164) = 1;
    *(DWORD *)(chat + 0x1dc) = 1; bool c3 = KeyCast('Q'); *(DWORD *)(chat + 0x1dc) = 0;
    CHECK(!c1 && !c2 && !c3 && presses == before, "WFE's checks: [ui+0x258], the upper bar's +0x164 = 0, [[ui+0x3fc]+0x1dc]: not now");
    *(DWORD *)(ui + UI_DIALOG_MODE) = 0x77; *(DWORD *)(ui + UI_MODE) = 0x77; bool d1 = KeyCast('Q'); Idle();
    bool d2 = KeyCast('W'); *(DWORD *)(ui + UI_DIALOG_MODE) = 0;
    CHECK(!d1 && d2 && presses == before + 1, "a map's dialog up ([ui+0x1b4] = its mode [ui+0x244]): Q is the dialog's; gone: W pressed again");
    Idle();
    r = KeyCast(VK_NUMPAD7);
    CHECK(r && pressThis == items[0] && pressArg == 1, "Numpad 7: the first item's button pressed");
    // through the game window: a quickcast key never reaches the game, others do
    Idle(); gameKeys = 0;
    SendMessageA(wnd, WM_KEYDOWN, 'Q', 0);
    SendMessageA(wnd, WM_CHAR, 'q', 0);
    SendMessageA(wnd, WM_KEYDOWN, 'Z', 0);
    SendMessageA(wnd, WM_CHAR, 'z', 0);
    CHECK(gameKeys == 1 && gameChars == 1, "through the window: Q and its character kept from the game, Z and its character passed on (%d, %d)", gameKeys, gameChars);
    g_shared->qkOn = 0; FollowKeyCast(0); gameKeys = 0;
    SendMessageA(wnd, WM_KEYDOWN, 'Q', 0);
    CHECK(g_shared->qkState == 0 && gameKeys == 1, "off again: Q goes to the game");
    g_shared->qkOn = 1; FollowKeyCast(0);
    // held: the key's repeat while our click is out (the reticle still up) neither presses nor clicks again;
    // another key waits for the target mode to end; after 250 ms (the click surely read) it's a new aim
    g_kcNow = FakeNow; fakeNow = 1000; Idle();
    int p1 = presses, k1 = clicks;
    KeyCast('Q'); fakeNow += 30;
    bool rep = KeyCast('Q');
    CHECK(rep && presses == p1 + 1 && clicks == k1 + 1, "Q held: its repeat 30 ms later, the reticle still up: dropped (one press, one click)");
    fakeNow += 10;
    KeyCast(VK_NUMPAD7);
    bool heldBack = g_kcHeldVk == VK_NUMPAD7 && presses == p1 + 1;
    FollowKeyCast(1); KeyCastHeld();                // still aiming: the worker doesn't post yet... but the game thread re-checks
    bool stillHeld = presses == p1 + 1 && g_kcHeldVk == VK_NUMPAD7;
    Idle(); fakeNow += 16;                          // the game read our click: cast, the target mode over
    KeyCastHeld();
    CHECK(heldBack && stillHeld && presses == p1 + 2 && pressThis == items[0] && !g_kcHeldVk, "Numpad 7 meanwhile: held back while the reticle is up, pressed once it ends");
    // the click missed (the reticle still up): the same key clicks again at once, as WFE, no Esc, no press
    KeyCast('Q'); fakeNow += 300;
    int p2 = presses, k2 = clicks, e0 = gameEsc;
    bool took = KeyCast('Q');
    CHECK(took && presses == p2 && clicks == k2 + 1 && gameEsc == e0 && !g_kcHeldVk,
          "the reticle still up 300 ms after our click (it missed): Q clicks again at once (no Esc, no press)");
    // the compromise: once the game has our click (its button-up with our mark through the window), 50 ms on
    Idle(); fakeNow += 1000; KeyCast('Q');
    int p8 = presses, k8 = clicks;
    extra = 0; SendMessageA(wnd, WM_LBUTTONUP, 0, 0);     // the user's own click: not ours
    bool notOurs = !g_kcLandedAt;
    extra = (LPARAM)KC_CLICK_TAG; SendMessageA(wnd, WM_LBUTTONUP, 0, 0); extra = 0;
    bool landed = g_kcLandedAt == fakeNow;
    fakeNow += 20; KeyCast('Q');
    bool early = presses == p8 && clicks == k8;
    fakeNow += 40; KeyCast('Q');
    CHECK(notOurs && landed && early && presses == p8 && clicks == k8 + 1,
          "our click reached the game: its repeat 20 ms on dropped, 60 ms on (still aiming: it missed) clicked again");
    fakeNow += 30; KeyCast('Q');
    CHECK(clicks == k8 + 1, "that second click out, not reached the game yet: the next repeat dropped again");
    // another key with our reticle up and the click had: Esc, then that key (as before)
    extra = (LPARAM)KC_CLICK_TAG; SendMessageA(wnd, WM_LBUTTONUP, 0, 0); extra = 0;
    fakeNow += 60;
    int e3 = gameEsc, p7 = presses;
    took = KeyCast(VK_NUMPAD7);
    bool esc = took && gameEsc == e3 + 1 && g_kcHeldVk == VK_NUMPAD7 && !g_kcAimVk;
    Idle(); KeyCastHeld();
    CHECK(esc && presses == p7 + 1 && pressThis == items[0], "Numpad 7 with Q's reticle up (Q's click had): Esc, then the item");
    // a reticle gone in between: none of ours
    KeyCast('Q'); FollowKeyCast(0);
    CHECK(!g_kcAimVk, "no reticle up (the worker's round): none of ours");
    g_shared->qkOn = 1; FollowKeyCast(0);
    // the right button down: let go before the press (as WFE 0x10067938), the click told so (flags 4)
    Idle(); fakeNow += 1000; g_kcFiredAt = 0; syncVk[VK_RBUTTON] = 1;
    int r0 = rightUps, pr = presses;
    KeyCast('Q'); syncVk[VK_RBUTTON] = 0;
    CHECK(rightUps == r0 + 1 && rightUpAtPress == pr && (clickFlags & 4), "the right button down: let go before the press, the click doesn't again");
    Idle(); fakeNow += 1000; KeyCast('Q');
    CHECK(rightUps == r0 + 1 && !(clickFlags & 4), "the right button up: nothing let go");
    // another ability's reticle up (waiting for a target), then a quickcast key: cancelled, then that key's ability
    Idle(); g_kcFiredAt = 0; fakeNow += 1000;
    *(DWORD *)(ui + UI_MODE) = *(DWORD *)(ui + UI_TARGET_MODE);
    int p4 = presses, e1 = gameEsc;
    took = KeyCast(VK_NUMPAD7);
    bool c4 = took && presses == p4 && gameEsc == e1 + 1;
    Idle(); KeyCastHeld();
    CHECK(c4 && presses == p4 + 1 && pressThis == items[0], "a reticle already up (another ability's), then Numpad 7: Esc to the game, then the item pressed");
    // the same with a card key, as the game has it: with the reticle up the card shows only Cancel (its buttons
    // empty), so the slot's button can't tell (the user, 2026-10-31: another ability or A didn't work)
    g_shared->qkVk[4] = 'A';
    *(BYTE **)(btns[5] + BTN_DATA) = 0;          // (slot 5 empty before the reticle too)
    g_shared->qkVk[5] = 'S';
    Idle(); fakeNow += 1000; KeyCastSnapshot();
    bool had = g_kcHad[9] && g_kcHad[4] && !g_kcHad[5];
    *(DWORD *)(ui + UI_MODE) = *(DWORD *)(ui + UI_TARGET_MODE);
    for (int i = 0; i < 12; i++)
        *(BYTE **)(btns[i] + BTN_DATA) = 0;
    KeyCastSnapshot();                          // (aiming: what it had is kept)
    int p5 = presses, e2 = gameEsc;
    took = KeyCast('W');
    bool c5 = took && presses == p5 && gameEsc == e2 + 1 && g_kcHeldVk == 'W';
    bool empty = !KeyCast('S') && gameEsc == e2 + 1;
    for (int i = 0; i < 12; i++)
        *(BYTE **)(btns[i] + BTN_DATA) = i == 5 ? nullptr : datas[i];
    Idle(); KeyCastHeld();
    bool wPressed = presses == p5 + 1 && pressThis == btns[9];
    *(DWORD *)(ui + UI_MODE) = *(DWORD *)(ui + UI_TARGET_MODE);
    for (int i = 0; i < 12; i++)
        *(BYTE **)(btns[i] + BTN_DATA) = 0;
    fakeNow += 200, g_kcCancelAt = 0;
    took = KeyCast('A');
    for (int i = 0; i < 12; i++)
        *(BYTE **)(btns[i] + BTN_DATA) = i == 5 ? nullptr : datas[i];
    Idle(); KeyCastHeld();
    CHECK(had && c5 && empty && wPressed && took && presses == p5 + 2 && pressThis == btns[4],
          "a reticle up, the card only Cancel: W (its slot had an ability before) cancels it and is pressed after; A the same; S (empty before too) stays the game's");
    *(BYTE **)(btns[5] + BTN_DATA) = datas[5];
    g_shared->qkVk[4] = 0, g_shared->qkVk[5] = 0;
    Idle(); KeyCast('Q'); fakeNow += 30; KeyCast('W'); fakeNow += 600; Idle();
    int p3 = presses; KeyCastHeld();
    CHECK(presses == p3 && !g_kcHeldVk, "a key held back over 500 ms: dropped, not pressed late");
    g_kcNow = GetTickCount; Idle(); g_kcFiredAt = 0;
    // Allies' abilities on: CCommandButton's click entry is its hook, which passes the click on to the game's
    DWORD *allyVt = (DWORD *)(img + 0xaac800); allyVt[BTN_CLICK / 4] = (DWORD)AllyClickHook;
    Stub(RVA_BUTTON_CLICK, FakePress);
    *(DWORD *)btns[8] = (DWORD)allyVt; Idle();
    int p0 = presses, c0 = clicks;
    r = KeyCast('Q');
    *(DWORD *)btns[8] = (DWORD)btnVt;
    CHECK(r && presses == p0 + 1 && pressThis == btns[8] && pressArg == 1 && clicks == c0 + 1, "Allies' abilities' click hook in the entry: still pressed (through it) and clicked");
    // a sub menu open (the Paladin's: its abilities on the top row, Cancel at slot 11): the card's keys from
    // qkSubVk, never qkVk's (R was slot 11 = Cancel); the items' still; a node with +8 = 0 isn't one
    static BYTE menuNode[0x20];
    Idle(); g_kcFiredAt = 0; g_kcHeldVk = 0;
    g_shared->qkVk[11] = 'R';
    g_shared->qkSubVk[0] = 'Q', g_shared->qkSubVk[3] = 'R';
    *(BYTE **)(card + CARD_MENUS) = menuNode; *(DWORD *)(menuNode + 8) = 1;
    int p6 = presses;
    bool subR = KeyCast('R') && presses == p6 + 1 && pressThis == btns[3];
    Idle();
    bool subQ = KeyCast('Q') && presses == p6 + 2 && pressThis == btns[0];
    Idle();
    bool subW = !KeyCast('W') && presses == p6 + 2;
    bool subItem = KeyCast(VK_NUMPAD7) && pressThis == items[0];
    Idle();
    *(DWORD *)(menuNode + 8) = 0;
    bool plainR = KeyCast('R') && pressThis == btns[11];
    Idle();
    *(DWORD *)(card + CARD_MENUS) = ~(DWORD)(card + 0x1b8);      // empty: the list's end tag (the ctor's)
    bool emptyR = KeyCast('R') && pressThis == btns[11];
    CHECK(subR && subQ && subW && subItem && plainR && emptyR && g_shared->qkSubSeen == 4,
          "a sub menu open: R and Q press its slots 3 and 0 (not Cancel at 11), W (no sub menu key) is the game's, Numpad 7 still the item; "
          "a node with +8 = 0 or the empty list's tag: the card's keys again (sub menu keys seen %lu)", g_shared->qkSubSeen);
    g_shared->qkSubVk[0] = g_shared->qkSubVk[3] = 0;
    *(BYTE **)(card + CARD_MENUS) = menuNode; *(DWORD *)(menuNode + 8) = 1; Idle();
    bool offR = KeyCast('R') && pressThis == btns[11];
    CHECK(offR && g_shared->qkSubSeen == 4, "sub menu keys off (none set): the card's keys even with the list's node set");
    Idle();
    *(DWORD *)(card + CARD_MENUS) = 0;
    // a button that faults: off for good, the key to the game
    Idle(); g_kcFiredAt = 0; g_kcHeldVk = 0;
    *(DWORD *)btns[11] = (DWORD)badVt; g_shared->qkVk[11] = 'T';
    r = KeyCast('T');
    CHECK(!r && g_shared->qkState == 3 && !KeyCast('Q'), "a press faulting: caught, quickcast keys off (state 3)");
    // the click's inputs (built, never sent): the right button down (a right-click attack spammed with the keys)
    // let go first, as WFE's fire (0x10066640); on the game thread its own key state
    {
        INPUT in[32];
        auto has = [&](int n, DWORD f) { for (int i = 0; i < n; i++) if (in[i].type == INPUT_MOUSE && in[i].mi.dwFlags == f) return i; return -1; };
        int n = ClickInputs(in, 0);
        CHECK(n == 2 && has(n, MOUSEEVENTF_LEFTDOWN) == 0 && has(n, MOUSEEVENTF_LEFTUP) == 1 && has(n, MOUSEEVENTF_RIGHTUP) < 0,
            "click, no button down: left down, left up only (%d inputs)", n);
        syncVk[VK_RBUTTON] = 1;
        n = ClickInputs(in, 0);
        CHECK(n == 3 && has(n, MOUSEEVENTF_RIGHTUP) == 0 && has(n, MOUSEEVENTF_LEFTDOWN) == 1,
            "click with the right button down (the game thread's state): right up first, then the click");
        syncVk[VK_RBUTTON] = 0, asyncVk[VK_RBUTTON] = 1;
        n = ClickInputs(in, 0);
        CHECK(n == 2, "on the game thread only its own state counts (as WFE's GetKeyState): an async-only right button left alone");
        HWND keep = g_gameWnd; g_gameWnd = nullptr;
        n = ClickInputs(in, 0);
        CHECK(n == 3 && has(n, MOUSEEVENTF_RIGHTUP) == 0, "off the game thread (the old request path): the mouse as it is");
        g_gameWnd = keep, asyncVk[VK_RBUTTON] = 0;
    }
    Unsubclass(); DestroyWindow(wnd);
    Verdict();
    return g_fails;
}
