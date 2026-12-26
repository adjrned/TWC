// The map's multiboard read (layout 55), against a fake board built as the game's is (test_gamedll pins the
// offsets in the real Game.dll): the frame [ui+0x3ac], its grid's rows as a list, each row's cells, a cell's text
// a string (holder +8 -> data [+8] -> text [+0x1c]). Only while the damage feed is on; changes counted in muSeq;
// a part that isn't the game's: refused, nothing read.
#include "../twc-game.cpp"
#include "check.h"

static BYTE *img;
static void *__fastcall FakeGetUi(int, int) { return img + 0x10000; }
// a game string: the holder (at its place in the cell or frame), its data, the text
struct GameStr { BYTE data[0x20]; };
static void SetStr(BYTE *holder, GameStr *s, const char *text) {
    *(const char **)(s->data + 0x1c) = text;
    *(BYTE **)(holder + 8) = s->data;
}
static BYTE frame[0x400], grid[0x400], rows[6][0x100], nodes[6][0x10], cells[6][3][0x40];
static BYTE *cellPtr[6][3];
static GameStr strs[6][3], titleStr;
static void Build(int nRows, const char *const text[][3]) {
    *(DWORD *)frame = (DWORD)(img + RVA_MULTIBOARD_VT), *(BYTE **)(frame + MB_GRID) = grid;
    *(DWORD *)grid = (DWORD)(img + RVA_MB_LIST_VT), *(int *)(grid + MBL_COUNT) = nRows;
    *(BYTE **)(grid + MBL_HEAD + 4) = nRows ? nodes[0] : nullptr;
    SetStr(frame + MB_TITLE, &titleStr, "|cffffcc00Combat Meter|r");
    for (int r = 0; r < nRows; r++) {
        *(BYTE **)(nodes[r] + 4) = r + 1 < nRows ? nodes[r + 1] : (BYTE *)(DWORD)0xfffffffe;    // the end: not > 0
        *(BYTE **)(nodes[r] + 8) = rows[r];
        *(DWORD *)rows[r] = (DWORD)(img + RVA_MB_ROW_VT), *(DWORD *)(rows[r] + MBR_COUNT) = 2, *(BYTE ***)(rows[r] + MBR_CELLS) = cellPtr[r];
        for (int c = 0; c < 2; c++) {
            cellPtr[r][c] = cells[r][c];
            *(DWORD *)cells[r][c] = (DWORD)(img + RVA_MB_CELL_VT);
            SetStr(cells[r][c] + MBC_TEXT, &strs[r][c], text[r][c]);
        }
    }
}

int main() {
    strcpy_s(g_logPath, "multiboard.log"); DeleteFileA("multiboard.log");
    static Shared sh; g_shared = &sh;
    img = (BYTE *)VirtualAlloc(nullptr, 0x1000000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_base = img, g_imageSize = 0x1000000;
    g_getUi = FakeGetUi;
    BYTE *ui = img + 0x10000;
    *(BYTE **)(ui + UI_MULTIBOARD) = frame;
    static const char *const board[][3] = { { "|cffffcc00Skeleton King|r", "00:14" }, { "|cffffcc00Damage sources|r", "" },
                                            { "Lightning Blade", "42.5%" }, { "Other damage", "29.9%" }, { "Lightning Strike", "18.4%" } };
    Build(5, board);
    MultiboardPass();
    CHECK(sh.muState == 0 && sh.muSeq == 0, "the feed off: not read");
    sh.dmOn = 1;
    MultiboardPass();
    CHECK(sh.muState == 1 && sh.muSeq == 1 && sh.muRows == 5 && sh.muCols == 2 && !strcmp(sh.muTitle, "Combat Meter") && !strcmp(sh.muCell[0][0], "Skeleton King")
          && !strcmp(sh.muCell[0][1], "00:14") && !strcmp(sh.muCell[2][0], "Lightning Blade") && !strcmp(sh.muCell[4][1], "18.4%") && !sh.muCell[1][1][0],
          "the board read: its title, 5 x 2, each cell's text without the colour codes ('%s', '%s')", sh.muTitle, sh.muCell[0][0]);
    MultiboardPass();
    LONG s1 = sh.muSeq;
    Sleep(260); MultiboardPass();
    CHECK(sh.muSeq == s1, "nothing changed: the count stays (%ld)", sh.muSeq);
    static const char *const board2[][3] = { { "Skeleton King", "00:15" }, { "Damage sources", "" }, { "Lightning Blade", "40.1%" } };
    Build(3, board2);
    Sleep(260); MultiboardPass();
    CHECK(sh.muSeq == s1 + 1 && sh.muRows == 3 && !strcmp(sh.muCell[0][1], "00:15") && !strcmp(sh.muCell[2][1], "40.1%") && !sh.muCell[3][0][0],
          "a cell changed and the board shorter: read again, the old rows gone");
    *(DWORD *)rows[1] = (DWORD)(img + 0x123456);
    Sleep(260); MultiboardPass();
    CHECK(sh.muState == 3 && !sh.muRows && !sh.muCell[0][0][0], "a row that isn't the game's: refused, nothing kept");
    *(DWORD *)rows[1] = (DWORD)(img + RVA_MB_ROW_VT);
    *(DWORD *)frame = (DWORD)(img + 0x200000);
    Sleep(260); MultiboardPass();
    CHECK(sh.muState == 3, "a frame at [ui+0x3ac] that isn't a CMultiboard: refused");
    *(DWORD *)frame = (DWORD)(img + RVA_MULTIBOARD_VT), *(BYTE **)(frame + MB_GRID) = nullptr;
    Sleep(260); MultiboardPass();
    CHECK(sh.muState == 0 && !sh.muRows, "no grid (no board shown): none");
    sh.dmOn = 0; MultiboardPass();
    CHECK(sh.muState == 0, "the feed off again: off");
    Verdict();
    return g_fails;
}
