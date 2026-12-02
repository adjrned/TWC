// Requests to the game thread (PostOnce): one post while one is on its way; a request whose message never
// arrives (taken by the game's loop without passing it on) is posted again after a second instead of
// blocking that pass for good (a user's report, 2026-12-02: cooldown numbers and sweeps frozen); a post
// that fails clears the flag so the next round tries again.
#include "../twc-game.cpp"
#include "check.h"

static int Waiting(HWND w, UINT msg) {
    int n = 0;
    MSG m;
    while (PeekMessageA(&m, w, msg, msg, PM_REMOVE))
        n++;
    return n;
}

int main() {
    strcpy_s(g_logPath, "postonce.log"); DeleteFileA("postonce.log");
    static Shared sh; g_shared = &sh;
    HWND w = CreateWindowExA(0, "STATIC", "twc test", 0, 0, 0, 10, 10, HWND_MESSAGE, nullptr, nullptr, nullptr);
    g_gameWnd = w;
    UINT msg = RegisterWindowMessageA("TWC_TestPostOnce");
    volatile LONG flag = 0;
    PostOnce(&flag, msg, "test");
    PostOnce(&flag, msg, "test");                   // still on its way: not posted again
    int first = Waiting(w, msg);
    CHECK(first == 1 && flag == 1, "one post while one is on its way (%d)", first);
    // the message was taken but never handled (the flag stays set): after a second, asked again
    PostOnce(&flag, msg, "test");
    int early = Waiting(w, msg);
    Sleep(1100);
    PostOnce(&flag, msg, "test");
    int again = Waiting(w, msg);
    CHECK(early == 0 && again == 1, "a request not taken in a second is posted again (%d, then %d)", early, again);
    // handled as usual: the flag cleared, the next one goes at once
    flag = 0;
    PostOnce(&flag, msg, "test");
    CHECK(Waiting(w, msg) == 1, "handled: the next request posted at once");
    // a post that fails (no window): the flag cleared, so it's tried again next round
    flag = 0; g_gameWnd = (HWND)(UINT_PTR)0x12345678;
    PostOnce(&flag, msg, "test");
    CHECK(flag == 0, "a failed post leaves the flag clear (%ld)", flag);
    char log[4096] = "";
    FILE *f = nullptr;
    if (!fopen_s(&f, "postonce.log", "rb") && f)
        log[fread(log, 1, sizeof(log) - 1, f)] = 0, fclose(f);
    CHECK(strstr(log, "game thread: the test request wasn't taken in") != nullptr, "the lost request is said in the log");
    DestroyWindow(w);
    Verdict();
    return g_fails;
}
