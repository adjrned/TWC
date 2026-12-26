#Requires AutoHotkey v2.0
#SingleInstance Force
; a held quickcast key fires its hotkey on every key repeat (~30 a second, as WFE's AutoCast):
; AutoHotkey's default (70 in 2 s) stopped with "71 hotkeys have been received in the last
; 2000ms" during normal play (the user, 2026-10-29)
A_MaxHotkeysPerInterval := 2000
; a hotkey (a quickcast key) may interrupt a running timer at once, not after its first 15 ms
; (AHK's default): the companion's and the timers' ticks held keys back (2026-10-29, a delay before casting)
Thread("Interrupt", 0)
;@Ahk2Exe-SetName TW Companion
;@Ahk2Exe-SetDescription TW Companion
;@Ahk2Exe-SetCopyright By Ruzai
; ============================================================================
;  TW Companion - light native TWRPG loader for Warcraft III.
;  Borderless window on a baked background in the site's theme; native controls on top.
;  Opens loader-first; other sections are nav pages.
;
;  Control hotkeys:  hold Esc 1.5 s pause remaps (WC3) · F8 show/hide (Settings) · Pause pause (WC3)
;                    Esc hide window · Alt+Esc exit
;  Overlay (TWRPG site over the game): Shift+Space show/hide ·
;                    Ctrl+Shift+Space pin (configurable on the Overlay page)
; ============================================================================

#Include lib\Common.ahk
#Include engine\Loader.ahk
#Include engine\Macros.ahk
#Include *i private\Private.ahk          ; local-only parts, when there (not in git)
#Include engine\Quickcast.ahk
#Include engine\ChatBox.ahk
#Include engine\InGame.ahk
#Include engine\Remap.ahk
#Include engine\StuckKeys.ahk
#Include engine\Host.ahk
#Include engine\Settings.ahk
#Include engine\Updater.ahk
#Include engine\SelfUpdate.ahk
#Include engine\GameLayout.ahk
#Include engine\GameModule.ahk
#Include engine\GameCommands.ahk
#Include engine\BuffWatch.ahk
#Include engine\HealthBars.ahk
#Include engine\GameDisplay.ahk
#Include engine\BattleNetLogin.ahk
#Include engine\HudCapture.ahk
#Include ui\WindowScale.ahk
#Include ui\TimerHud.ahk
#Include ui\BossTimers.ahk
#Include ui\DamageMeter.ahk
#Include ui\Wc3Page.ahk
#Include ui\ModuleCheck.ahk
#Include ui\OverlayPanel.ahk

; ---- palette: the site's theme (src/styles/base.css) -------------------------
global C := {
    win:     "0C0D10",   ; --bg: content area, status badge     } baked into
    side:    "121419",   ; --bg2: sidebar                       } assets/bg.png
    panel:   "0C0D10",   ; behind labels/checkboxes (= --bg)
    well:    "121419",   ; --bg2: inputs
    card:    "14161B",   ; --card: lists
    border:  "23262E",   ; --border: cards
    frame:   "30343E",   ; --border2: inputs, buttons
    chip:    "191C22",   ; --bg3: .btn
    accent:  "F5A623",   ; --accent
    onAccent:"1A1004",   ; text on .btn.primary
    navOn:   "29231A",   ; .nav-link.active: accent at 10% over the sidebar
    text:    "E6E4DF",   ; --text
    muted:   "9A9EAA",   ; --muted2
    dim:     "6F7380" }  ; --muted
; window, sidebar width, and where page content starts (see assets/generate_bg.py)
global W := 880, H := 510, SIDE_W := 150, CX := 174, CY := 76
global TB_Y := 20           ; toolbar row: page title + that page's main controls
global TB_R := W - 82       ; where the toolbar row's page controls end: the window's – and ✕ come after
; Display scaling: GUI sizes and positions are in 96-DPI units (AHK scales
; them), but window regions, text measurement and screen coordinates are in
; real pixels. DPI_K converts (1.5 at 150%).
global DPI_K := A_ScreenDPI / 96
global NAV_ORDER := ["loader", "remap", "macros", "host", "wc3", "settings", "overlay"]
; Windows 11 has Segoe Fluent Icons; Windows 10 only Segoe MDL2 Assets (the same code points for
; the icons used here): without it the sidebar showed dots instead of icons
global ICON_FONT := FileExist(A_WinDir "\Fonts\SegoeIcons.ttf") ? "Segoe Fluent Icons" : "Segoe MDL2 Assets"
; the site's system-ui font on Windows 11; classic Segoe UI on older systems
global UI_FONT := FileExist(A_WinDir "\Fonts\SegUIVar.ttf") ? "Segoe UI Variable Text" : "Segoe UI"

; Set ctl's font to UI_FONT at the weight in opts ("s9 w600"). GDI only gives a
; family its Regular and Bold; Semibold (the site's 600, used by .btn and the
; nav) is a separate family, "<font> Semibold". Asking the base family for 600
; snaps to Bold, which is what made buttons look heavier than on the site.
UISetFont(ctl, opts) {
    global UI_FONT
    w := RegExMatch(opts, "\bw(\d+)", &m) ? Integer(m[1]) : 400
    if w >= 550 && w < 700
        ctl.SetFont(RegExReplace(opts, "\bw\d+", "w400"), UI_FONT " Semibold")
    else
        ctl.SetFont(opts, UI_FONT)
}
global boxes := Map()       ; control hwnd -> the Box drawn behind it (StyleControl)
global buttons := Map()     ; MkButton hwnd -> its background colour (picks the style)
global mainToggles := []    ; the main window's MkToggles (their box behind takes their look once styled)
global navItems := Map()    ; page -> { box, icon, label } in the sidebar
global popovers := Map()    ; hover popovers by name (AddPopover)
global chatHook := InputHook("V")       ; records the WC3 chat line (ChatEnter)
global toastGui := 0, toastText := 0   ; the themed toast (Toast)
global freezeDepth := 0                 ; Freeze/Thaw nesting

; ---- globals ---------------------------------------------------------------
global version := "1.4.0-beta.11"
global buildCommit := ""       ; filled in by build.ps1 for the exe (the commit it was built from)
; toolEnabled: the manual pause (hold Esc); chatting: WC3 chat is open; inGame: in a
; game, not a menu. Remaps and macros are live while the tool is on, in a
; game, with chat closed (RegisterHotkey).
global toolEnabled := true, chatting := false, inGame := false, qcCalibrating := false, chatSince := 0, chatEnterAt := 0, inDialog := false
global debugGui := 0, debugText := 0
global showMain := false
global loader, macros, quickcast, chatBox, inGameEng, remap, host, settings, updater, selfUpdate, webOverlay, gameModule, timersHud, gameCmds, buffWatch, healthBars, gameDisplay, bnetLogin, hudCapture
global mainGui, bgPic, titleText, navBar, toolOn, toolOff, searchIcon, sideGame := 0     ; sideGame: the sidebar's Join game box
global pages := Map(), currentPage := "loader"
global controlsToDrag := Map()

; loader controls
global searchEdit, hiddenChip, helpBtn, msgLabel, msgSummary, msgInfo, msgEdit, loadBtn
global emptyTitle, emptySub, emptyBtn
global saveRows := [], saveCard, saveBar, saveThumb      ; the custom save list (BuildSaveList)
global saveFiles := [], saveOffset := 0, saveSel := "", showHidden := false, expanded := Map(), saveCache := 0
global saveRowAt := Map()       ; a save row's control hwnd -> its row (the right-click menu)
global SAVE_ROWS := 10, SAVE_ROW_H := 34
; what changed since the save before (the user's ask, 2026-11-16): the list's last DIFF_ROWS rows
; give way to it while a numbered save is selected (ShowSaveDiff); saveRowsShown = the rows in view
global DIFF_ROWS := 3, saveRowsShown := SAVE_ROWS, diffSep, diffHead, diffLevel, diffGained, diffLost
; macros
global macroNewBtn, macroHelpBtn, macroPasteCb, macroPasteLbl, macroLblKey, macroKeyText, macroSummary, macroCapBtn, macroClearBtn, macroHint, macroMsgEdit
global macroLblMsg
global macroKind := "chat"      ; the editor's kind: chat, or an extension's (MacrosEngine.ext)
global macroRows := [], macroRowAt := Map(), macroCard, macroBar, macroThumb, macroDropLine, macroEmptyTitle, macroEmptySub    ; the custom list (BuildMacroList)
global macroSel := -1, macroOffset := 0, macroDraftHK := ""     ; macroSel 0 = a new macro being made
global MACRO_ROWS := 6, MACRO_ROW_H := 36
; remap
global remapListBox, remapListHdr, remapDetail, remapStatus, remapInfo, remapSetBtn, remapClearBtn, remapQcBtn
global remapProfileBtn, remapViewBtns := Map(), remapTiles := [], remapTileAt := Map(), remapListCtrls := [], remapHudCtrls := []
global remapSlots := [], remapSel := { group: "card", index: 9 }      ; Skill Q
global remapListCache := "", remapViewShown := ""
global remapQcCtrls := Map(), remapCard, REMAP_CARD_Y := 346      ; the detail card under the HUD / list (window y)
; host
global hostEdits := Map(), hostLbls := Map(), hostHelpBtn, hostIncBtn, hostAddBtn, hostPrivBtn, hostPubBtn, hostNote
global hostRows := [], hostCard, hostBar, hostThumb, hostOffset := 0, HOST_ROWS := 7, HOST_ROW_H := 30   ; the bot list (BuildHostList)
; settings
global setChecks := Map(), loadDelayEdit, postDelayEdit, folderEdit, folderLabel, setOvKeyBtn, setShowKeyBtn, updLabel, updBtn, updPill := 0, trayDebug
; overlay
global ovHkBtn, ovPinBtn, ovSideBtns := Map(), ovOpacityEdit, ovPinOpacityEdit, ovUnloadEdit, ovChecks := Map(), ovVersionText

; ---- run elevated ----------------------------------------------------------
if !A_IsAdmin {
    try {
        if A_IsCompiled
            Run '*RunAs "' A_ScriptFullPath '" /restart'
        else
            Run '*RunAs "' A_AhkPath '" /restart "' A_ScriptFullPath '"'
    }
    ExitApp
}

ProcessSetPriority("High")
; Cinzel (the site's display font) for headings, loaded for this process only.
; Headings use q4 (grayscale smoothing): ClearType's coloured fringes blur
; its thin serifs on the dark background
DllCall("gdi32\AddFontResourceEx", "str", A_ScriptDir "\assets\Cinzel.ttf", "uint", 0x10, "ptr", 0)
SetKeyDelay(Integer(Ini("Settings", "keyDelay", 10)))
; the companion's icon (tray, windows); a built exe has it inside (build.ps1)
if !A_IsCompiled && FileExist(A_ScriptDir "\assets\twc.ico")
    TraySetIcon(A_ScriptDir "\assets\twc.ico")

loader := LoaderEngine()
macros := MacrosEngine()
quickcast := QuickcastEngine()
chatBox := ChatBoxEngine()
inGameEng := InGameEngine()
remap := RemapEngine()
host := HostEngine()
settings := SettingsEngine()
updater := UpdaterEngine()
selfUpdate := SelfUpdateEngine()
StartStagedUpdate()             ; an update downloaded while it last ran goes in now (and it starts again with it)
OnExit(ExitStagedUpdate)        ; or as it exits
gameModule := GameModuleEngine()
timersHud := TimerHud(gameModule)
gameCmds := GameCommandsEngine(gameModule)
buffWatch := BuffWatchEngine(timersHud)
healthBars := HealthBarsEngine(gameModule)
gameDisplay := GameDisplayEngine(gameModule)
bnetLogin := BattleNetLoginEngine(gameModule)
hudCapture := HudCaptureEngine(quickcast, timersHud)
bossBars := BossTimers(gameModule)
dmgMeter := DamageMeter(gameModule)
stuckKeys := StuckKeysEngine()
stuckKeys.lastKeyAt := () => remap.lastNew.at
for fn in Extensions.onStart                ; parts loaded besides (their engines), now that the others are
    fn()
webOverlay := OverlayPanel(updater)

BuildWindow()
UpdateFlag()                    ; one waiting from before (the sidebar's arrow)
ApplyShowKey()                  ; the open / hide key (F8 unless set in Settings)

; startup behaviour
if Ini("Settings", "hideOnStart", 0)
    mainGui.Hide()
else {
    ShowMainWindow()
}

; the tray icon (the user, 2026-10-31): a click opens the companion; its menu only what's ours (AutoHotkey's own
; items, Window Spy, Edit Script, Pause..., gone)
A_TrayMenu.Delete()
A_TrayMenu.Add("Open TW Companion", (*) => ShowMainWindow())
A_TrayMenu.Add("Open the TWRPG overlay", (*) => webOverlay.showFull())
A_TrayMenu.Add()
A_TrayMenu.Add("Check for updates", (*) => (SelfUpdateCheck(true), webOverlay.runUpdate(true)))
A_TrayMenu.Add("Update now", (*) => UpdateNow())
trayDebug := Menu()
trayDebug.Add("Show status in game", DebugStatusToggle)
trayDebug.Add("Save HUD pictures (15 s)", (*) => hudCapture.start())
A_TrayMenu.Add("Debug", trayDebug)
A_TrayMenu.Add()
A_TrayMenu.Add("Reload", (*) => Reload())          ; back by the user's ask (2026-11-01): starts the companion again
A_TrayMenu.Add("Exit", (*) => ExitApp())
A_TrayMenu.Default := "Open TW Companion"
A_TrayMenu.ClickCount := 1
SetTimer(() => webOverlay.startupCheck(), -8000)
SetTimer(ChatWatch, 250)       ; record WC3 chat only while WC3 is focused
SetTimer(ChatBoxPoll, 200)     ; and check the chat box on screen
SetTimer(DialogPoll, 100)      ; a map's dialog on screen: remaps stand aside
SetTimer(LoaderWatch, 1000)    ; the save list follows the save folder
SetTimer(InGamePoll, 1000)     ; in a game or in a menu?
SetTimer(() => stuckKeys.tick(inGame && toolEnabled && WinActive(WarcraftIII)), 250)    ; a modifier left down after you let go (engine\StuckKeys.ahk)
SetTimer(() => gameModule.check(), 1000)    ; the 1.28 game module, when it's on (soon after the game starts: the Battle.net login waits on it)
SetTimer(StartUpdateCheck, -4000)         ; source copies follow the beta branch:
SetTimer(SelfUpdateCheck, 60 * 60000)     ; on start, then once an hour (the user's pick, 2026-10-29; was every 5 minutes)

; ============================================================================
;  Window construction
; ============================================================================
BuildWindow() {
    global
    mainGui := Gui("-Caption +MinimizeBox", "TW Companion")     ; the box: the taskbar button minimizes / restores it too
    MakeScalable(mainGui, "main")                               ; drag an edge or corner: all of it bigger or smaller
    OnRescale(mainGui, (*) => MainRegion())
    mainGui.BackColor := C.win
    mainGui.SetFont("s10", UI_FONT)
    mainGui.OnEvent("Close", (*) => HideMainWindow())
    mainGui.OnEvent("Escape", (*) => EscHide())

    bgPic := mainGui.AddPicture("x0 y0 w" W " h" H, BgImage())
    ScaleImage(bgPic, BgImage)                                  ; drawn again for each size

    ; sidebar nav, like the site's .nav-link: icon + label, the active one tinted
    ; with an orange icon and an accent bar on the sidebar's edge
    for i, name in NAV_ORDER {
        y := 84 + (i - 1) * 38
        bx := Box("", 10, y, SIDE_W - 20, 34, C.side, C.side, 4)
        ic := mainGui.AddText("x22 y" y " w22 h34 0x200 +Background" C.side " c" C.muted, PageInfo(name).icon)
        ic.SetFont("s11", ICON_FONT)
        lb := mainGui.AddText("x52 y" y " w" (SIDE_W - (name = "settings" ? 92 : 66)) " h34 0x200 +Background" C.side " c" C.muted, PageInfo(name).nav)
        UISetFont(lb, "s10 w500")
        for t in [ic, lb]
            t.OnEvent("Click", NavClick.Bind(name))
        navItems[name] := { box: bx, icon: ic, label: lb }
        ; an update waiting (UpdateFlag): a download arrow at the Settings row's end; a click: Update now
        if name = "settings" {
            updPill := mainGui.AddText("x" (SIDE_W - 38) " y" (y + 7) " w20 h20 Center 0x200 Hidden +Background" C.side " c" C.accent, Chr(0xE896))
            updPill.SetFont("s10", ICON_FONT)
            updPill.OnEvent("Click", (*) => UpdateNow())
            navItems[name].badge := updPill
        }
    }
    navBar := mainGui.AddText("x0 y84 w3 h34 +Background" C.accent)

    ; under the nav (the user's place for them): the game the Battle.net login joins by its name (the
    ; same name as in its Options) and W3L, eurobattle.net's launcher (its place: Settings > W3L)
    ; (above the line bg.png draws over the footer, 12 px over it; the label is the box's hint)
    local gy := H - 64 - 82, gw := SIDE_W - 28, gb
    Box("", 14, gy, gw, 26, C.well, C.frame, 4)
    sideGame := mainGui.AddEdit("x20 y" (gy + 4) " w" (gw - 12) " h19 -E0x200 -TabStop +Background" C.well " c" C.text " Limit31", bnetLogin.game)
    UISetFont(sideGame, "s9")
    SendMessage(0x1501, 1, StrPtr("Game Name"), sideGame)     ; EM_SETCUEBANNER
    sideGame.OnEvent("Change", (src, *) => bnetLogin.setGame(src.Value))
    gb := MkButton("Launch W3L", 14, gy + 32, gw, 28, C.chip, C.text, (*) => bnetLogin.launchW3l())
    Box.Round(gb, gw, 28, 4)

    ; sidebar footer: tool On | Off as a full-width segmented control (like
    ; the site's language switcher)
    ; like the site's .sidebar-footer: the switch, then a small credit line
    ; (version left, author right)
    local fy := H - 64, sw := SIDE_W - 28, half := (sw - 3) // 2
    Box("", 14, fy, sw, 30, C.side, C.frame, 5)
    toolOn := mainGui.AddText("x16 y" (fy + 2) " w" half " h26 Center 0x200 +Background" C.side, "On")
    mainGui.AddText("x" (16 + half) " y" (fy + 1) " w1 h28 +Background" C.frame)    ; divider, full height
    toolOff := mainGui.AddText("x" (17 + half) " y" (fy + 2) " w" (sw - 4 - half - 1) " h26 Center 0x200 +Background" C.side, "Off")
    for t in [toolOn, toolOff] {
        UISetFont(t, "s9 w600"), t.OnEvent("Click", (*) => ToggleTool())
        t.GetPos(, , &tw, &th), Box.Round(t, tw, th, 4)
    }
    verText := mainGui.AddText("x14 y" (fy + 38) " w66 h16 +Background" C.side " c" C.dim, "v" version)
    UISetFont(verText, "s8")
    ; "By" muted, the name in the accent (the site's "Made by Ruzai")
    nameText := mainGui.AddText("x" (SIDE_W - 84) " y" (fy + 38) " w70 h16 Right +Background" C.side " c" C.accent, "Ruzai")
    UISetFont(nameText, "s8 w600")
    nw := TextWidth(nameText, "Ruzai")
    byText := mainGui.AddText("x" (SIDE_W - 14 - nw - 22) " y" (fy + 38) " w18 h16 Right +Background" C.side " c" C.dim, "By")
    UISetFont(byText, "s8")

    ; – minimizes to the taskbar; ✕ hides to the tray (F8 or the tray icon brings it back)
    MkButton("–", W - 70, TB_Y + 1, 26, 26, C.panel, C.muted, (*) => mainGui.Minimize())
    MkButton("✕", W - 40, TB_Y + 1, 26, 26, C.panel, C.muted, (*) => HideMainWindow())

    ; toolbar: compact Cinzel page title (the divider under it is baked into
    ; bg.png); pages put their main controls on the same row
    titleText := mainGui.AddText("x" CX " y" TB_Y " w150 h28 0x200 +Background" C.panel " c" C.text, "")
    titleText.SetFont("s14 w700 q4", "Cinzel")

    ; pages are laid out from (40, 160); shift them into the content area
    BuildLoaderPage()
    BuildRemapPage()
    BuildMacrosPage()
    BuildHostPage()
    BuildWc3Page()
    BuildSettingsPage()
    BuildOverlayPage()
    for pg, arr in pages
        for ctl in arr {        ; not `c`: names are case-insensitive, that's the palette
            ctl.GetPos(&x, &y)
            ctl.Move(x + CX - 40, y + CY - 160)
        }
    LayoutLoader()
    LayoutRemap()
    LayoutMacros()
    LayoutHost()
    for pg, arr in pages.Clone()
        for ctl in arr.Clone()
            StyleControl(pg, ctl)
    for t in mainToggles
        SetToggle(t, ToggleOn(t))
    BuildSaveList()
    BuildMacroList()
    BuildHostList()
    BuildRemapTiles()
    ; search icon inside the loader's search box, like the site's search inputs.
    ; The edit starts right of it: an edit repaints its whole rect, so any
    ; overlap would wipe the icon.
    sb := boxes[searchEdit.Hwnd]
    searchIcon := mainGui.AddText("x" (sb.x + 1) " y" (sb.y + 1) " w30 h" (sb.h - 2) " Center 0x200 +Background" C.well " c" C.dim, Chr(0xE721))
    searchIcon.SetFont("s9", ICON_FONT)
    AddToPage("loader", searchIcon)
    searchEdit.GetPos(, &sy, , &sh)
    searchEdit.Move(sb.x + 31, sy, sb.w - 32, sh)
    SendMessage(0xD3, 1, 0, searchEdit)     ; EM_SETMARGINS left: the icon is the padding

    OnMessage(0x201, WM_LBUTTONDOWN)
    UpdateToolPill()
}

; Loader: search, ? and Show ignored share the toolbar row with the title; the
; load-message row sits at the bottom, under the save list
LayoutLoader() {
    global
    local R := TB_R                        ; stop short of the window buttons
    hiddenChip.Move(R - 140, TB_Y, 140, 28)
    helpBtn.Move(R - 178, TB_Y, 30, 28)
    searchEdit.Move(CX + 160, TB_Y, R - 186 - (CX + 160), 28)
    msgLabel.Move(CX, H - 82), msgSummary.Move(CX + 250, H - 82), msgInfo.Move(CX + 522, H - 84)
    msgEdit.Move(CX, H - 62, 540, 32)
    loadBtn.Move(CX + 560, H - 64, 120, 36)
}

PageInfo(name) {
    static info := Map(
        "loader",   { nav: "Loader",   icon: Chr(0xE8E5), title: "Loader" },
        "remap",    { nav: "Remap",    icon: Chr(0xE8AB), title: "Remap" },
        "macros",   { nav: "Macros",   icon: Chr(0xE765), title: "Macros" },
        "host",     { nav: "Host",     icon: Chr(0xE716), title: "Host" },
        "wc3",      { nav: "WC3",      icon: Chr(0xE7FC), title: "WC3" },
        "settings", { nav: "Settings", icon: Chr(0xE713), title: "Settings" },
        "overlay",  { nav: "Overlay",  icon: Chr(0xE8A7), title: "Overlay" })
    return info[name]
}

; A filled, bordered, rounded rectangle drawn *behind* other controls: two Text
; controls slotted just after the background picture in the z-order, rounded
; with a window region. Gives native controls the site's input/card/button look.
class Box {
    __New(page, x, y, w, h, fill, border, radius := 4) {
        global mainGui, bgPic
        this.r := radius
        this.outer := mainGui.AddText("x0 y0 w1 h1 +Background" border)
        this.inner := mainGui.AddText("x0 y0 w1 h1 +Background" fill)
        ; siblings paint in z-order, so each insert after the picture goes
        ; under what's already there: inner first, then outer below it
        for t in [this.inner, this.outer]
            DllCall("SetWindowPos", "ptr", t.Hwnd, "ptr", bgPic.Hwnd, "int", 0, "int", 0, "int", 0, "int", 0, "uint", 0x13)
        if page
            AddToPage(page, this.outer, this.inner)
        this.Move(x, y, w, h)
    }
    Move(x, y, w, h) {
        this.x := x, this.y := y, this.w := w, this.h := h
        this.outer.Move(x, y, w, h)
        this.inner.Move(x + 1, y + 1, w - 2, h - 2)
        Box.Round(this.outer, w, h, this.r)
        Box.Round(this.inner, w - 2, h - 2, Max(0, this.r - 1))
    }
    Visible {
        set => (this.outer.Visible := Value, this.inner.Visible := Value)
    }
    Fill {
        set => (this.inner.Opt("+Background" Value), this.inner.Redraw())
    }
    Border {
        set => (this.outer.Opt("+Background" Value), this.outer.Redraw())
    }
    static Round(ctl, w, h, r) {
        if r <= 0
            return
        k := UiK(ctl.Gui), rgn := DllCall("CreateRoundRectRgn", "int", 0, "int", 0, "int", Round(w * k) + 1, "int", Round(h * k) + 1,
            "int", Round(r * 2 * k), "int", Round(r * 2 * k), "ptr")
        DllCall("SetWindowRgn", "ptr", ctl.Hwnd, "ptr", rgn, "int", 1)
        if winScale.Has(ctl.Gui.Hwnd)
            scRgn[ctl.Hwnd] := [w, h, r]
    }
}

; Restyle a page control like its site counterpart (native borders are thick
; and white): inputs get a --bg2 box with a --border2 edge and centred text,
; lists sit in a --card box with padding, .btn-style buttons get a bordered box,
; primary (orange) buttons just get rounded corners.
StyleControl(page, ctrl) {
    global boxes, buttons, C
    if ctrl.Type = "Edit" || ctrl.Type = "ListBox" {
        ctrl.Opt("-E0x200 -Border")
        DllCall("SetWindowPos", "ptr", ctrl.Hwnd, "ptr", 0, "int", 0, "int", 0, "int", 0, "int", 0, "uint", 0x37)   ; FRAMECHANGED
        ctrl.GetPos(&x, &y, &w, &h)
        if ctrl.Type = "ListBox" {
            ctrl.Opt("+Background" C.card)
            boxes[ctrl.Hwnd] := Box(page, x, y, w, h, C.card, C.border, 6)
        } else {
            boxes[ctrl.Hwnd] := Box(page, x, y, w, h, C.well, C.frame, 4)
            SendMessage(0xD3, 3, 10 | (10 << 16), ctrl)    ; EM_SETMARGINS: 10px left/right
        }
        PlaceInBox(ctrl)
    } else if ctrl.Type = "Text" && buttons.Has(ctrl.Hwnd) {
        ctrl.GetPos(&x, &y, &w, &h)
        bg := buttons[ctrl.Hwnd]
        if bg = C.chip {
            boxes[ctrl.Hwnd] := Box(page, x, y, w, h, C.chip, C.frame, 4)
            ctrl.Move(x + 1, y + 1, w - 2, h - 2)
        } else if bg = C.accent {
            Box.Round(ctrl, w, h, 4)
        }
    }
}
; fit a control inside its box (after the box moves)
PlaceInBox(ctrl) {
    global boxes
    b := boxes[ctrl.Hwnd]
    if ctrl.Type = "ListBox"
        ctrl.Move(b.x + 8, b.y + 6, b.w - 10, b.h - 12)          ; padding; scrollbar keeps the right edge
    else if ControlGetStyle(ctrl) & 0x4                           ; ES_MULTILINE
        ctrl.Move(b.x + 2, b.y + 4, b.w - 4, b.h - 8)
    else
        ctrl.Move(b.x + 1, b.y + (b.h - 20) // 2, b.w - 2, 20)   ; text vertically centred
}
; show/hide a control together with its box
SetShown(ctrl, v) {
    global boxes
    ctrl.Visible := v
    if boxes.Has(ctrl.Hwnd)
        boxes[ctrl.Hwnd].Visible := v
}

; bg.png drawn for this screen's scale (bg@150.png at 150%...), so the
; wordmark and lines aren't a stretched 100% image; else the next bigger one
; (k: pixels per unit: the window's size counts too)
BgImage(k := DPI_K) {
    pct := Round(k * 100), best := "", bestPct := 0
    for s in [100, 125, 150, 175, 200] {
        f := A_ScriptDir "\assets\" (s = 100 ? "bg.png" : "bg@" s ".png")
        if !FileExist(f)
            continue
        if !best || (bestPct < pct && s > bestPct) || (s >= pct && s < bestPct)
            best := f, bestPct := s
    }
    return best ? best : A_ScriptDir "\assets\bg.png"
}

; drag window by clicking the background
; drag the window from any empty spot. Clicks on the background picture and on
; plain labels fall through to the window itself (statics are transparent to
; the mouse), so both mean "empty space".
WM_LBUTTONDOWN(wParam, lParam, msg, hwnd) {
    global bgPic, mainGui, macroRowAt
    if ScClick(hwnd)                                        ; a window's edge: resize; a dialog's empty spot: move
        return 0
    if IsSet(mainGui) && (hwnd = mainGui.Hwnd || hwnd = bgPic.Hwnd) {
        PostMessage(0xA1, 2, , , "ahk_id " mainGui.Hwnd)    ; WM_NCLBUTTONDOWN, HTCAPTION
        return 0
    }
    if macroRowAt.Has(hwnd) {                               ; a macro row: click or drag
        MacroRowDown(macroRowAt[hwnd])
        return 0
    }
}

StrTitle(s) => StrUpper(SubStr(s, 1, 1)) SubStr(s, 2)

; make a Text control that behaves like a flat button (styled by StyleControl)
MkButton(label, x, y, w, h, bg, fg, handler) {
    global mainGui, buttons
    b := mainGui.AddText("x" x " y" y " w" w " h" h " Center 0x200 +Background" bg " c" fg, label)
    UISetFont(b, "s9 w600")
    b.OnEvent("Click", handler)
    buttons[b.Hwnd] := bg
    return b
}

; an On/Off switch where a checkbox was (the WC3 cards' look: lit when on, the user's ask 2026-11-01:
; no checkboxes, one look). on: its state; set(on) when it's clicked. ToggleOn / SetToggle read and change it.
MkToggle(g, x, y, on, set, w := 56, h := 24) {
    global mainGui, buttons, mainToggles, C
    t := g.AddText("x" x " y" y " w" w " h" h " Center 0x200 +Background" C.chip " c" C.muted, "")
    UISetFont(t, "s9 w600")
    if IsSet(mainGui) && g = mainGui
        buttons[t.Hwnd] := C.chip, mainToggles.Push(t)     ; a box behind it, as MkButton's (StyleControl)
    else
        Box.Round(t, w, h, 4)
    SetToggle(t, on)
    t.OnEvent("Click", (src, *) => (SetToggle(src, !ToggleOn(src)), set(ToggleOn(src))))
    return t
}
ToggleOn(t) => t.Text = "On"
SetToggle(t, on) => Wc3SetSwitch(t, on)

AddToPage(name, ctrls*) {
    global pages
    if !pages.Has(name)
        pages[name] := []
    for c in ctrls
        pages[name].Push(c)
}

; ============================================================================
;  Navigation
; ============================================================================
NavClick(name, *) => ShowPage(name)

; Painting is frozen while a page switches or the save list re-fills, then
; done once: otherwise each of ~100 control changes repaints on its own
; (page switches took 110-400 ms). Nested freezes paint when the outer ends.
Freeze() {
    global freezeDepth, mainGui
    if freezeDepth++ = 0
        SendMessage(0x0B, 0, 0, mainGui)                       ; WM_SETREDRAW off
}
; a Box's area as a RECT in real pixels (Box sizes are 96-DPI units)
BoxRect(b) {
    rc := Buffer(16), k := UiK(mainGui)
    NumPut("int", Floor(b.x * k), "int", Floor(b.y * k), "int", Ceil((b.x + b.w) * k), "int", Ceil((b.y + b.h) * k), rc)
    return rc
}
Thaw(rect := 0) {
    global freezeDepth, mainGui
    if --freezeDepth > 0
        return
    SendMessage(0x0B, 1, 0, mainGui)                           ; WM_SETREDRAW on
    DllCall("RedrawWindow", "ptr", mainGui.Hwnd, "ptr", rect, "ptr", 0, "uint", 0x485)   ; INVALIDATE|ERASE|ALLCHILDREN|UPDATENOW
}

ShowPage(name) {
    global pages, navItems, navBar, titleText, currentPage, C, mainGui
    static shown := ""                     ; page whose controls are visible now
    Freeze()
    try ShowPageInner(name, shown)
    shown := name
    Thaw()                                 ; also clears corner pixels of the page we left
}
ShowPageInner(name, shown) {
    global pages, navItems, navBar, titleText, currentPage, C, mainGui
    currentPage := name
    ; only the page we leave and the one we open change (first time: all)
    for pg, arr in pages
        if shown = "" || pg = shown || pg = name
            for pageCtl in arr                  ; not "c": that's the global C (names ignore case)
                pageCtl.Visible := (pg = name)
    titleText.Text := PageInfo(name).title
    for nm, it in navItems {
        on := nm = name
        bg := on ? C.navOn : C.side
        it.box.Fill := bg
        it.icon.Opt("+Background" bg " +c" (on ? C.accent : C.muted)), it.icon.Redraw()
        it.label.Opt("+Background" bg " +c" (on ? C.text : C.muted)), it.label.Redraw()
        if it.HasProp("badge")
            it.badge.Opt("+Background" bg), it.badge.Redraw()
        if on {
            it.label.GetPos(, &y)
            navBar.Move(, y), navBar.Redraw()
        }
    }
    switch name {
        case "loader":   RefreshFiles()
        case "remap":    RefreshRemap()
        case "macros":   RefreshMacros()
        case "host":     RefreshHost()
        case "wc3":      Wc3PageOpened()
        case "settings": RefreshSettings()
        case "overlay":  RefreshOverlay()
    }
}

; ============================================================================
;  Loader page
; ============================================================================
BuildLoaderPage() {
    global
    searchEdit := mainGui.AddEdit("x40 y162 w482 h28 +Background" C.well " c" C.text, "")
    UISetFont(searchEdit, "s10")
    searchEdit.OnEvent("Change", (*) => SearchChanged())
    SendMessage(0x1501, 1, StrPtr("Search saves…"), searchEdit)    ; EM_SETCUEBANNER
    hiddenChip := MkButton("", 570, 162, 150, 28, C.chip, C.muted, (*) => ToggleShowHidden())
    helpBtn := MkButton("?", 530, 162, 30, 28, C.chip, C.muted, (*) => ShowPopover("commands"))
    AddToPage("loader", searchEdit, hiddenChip, helpBtn)

    ; load message for the selected save (rows themselves: BuildSaveList)
    msgLabel := mainGui.AddText("x40 y486 w250 h18 +Background" C.panel " c" C.muted, "Load message")
    ; what will actually be sent, and an ⓘ explaining how it works
    msgSummary := mainGui.AddText("x290 y486 w266 h18 Right +Background" C.panel " c" C.dim, "")
    UISetFont(msgSummary, "s9")
    msgInfo := mainGui.AddText("x562 y484 w18 h20 Center 0x200 +Background" C.panel " c" C.muted, Chr(0xE946))
    msgInfo.SetFont("s9", ICON_FONT)
    msgInfo.OnEvent("Click", (*) => ShowPopover("message"))     ; also makes it report hovers
    AddToPage("loader", msgSummary, msgInfo)
    msgEdit := mainGui.AddEdit("x40 y506 w540 h32 +Background" C.well " c" C.text, "")
    UISetFont(msgEdit, "s10")
    msgEdit.OnEvent("Change", (*) => SaveMessageChanged())
    SendMessage(0x1501, 1, StrPtr("e.g.  gl hf | sniper time | brb   (optional)"), msgEdit)
    loadBtn := MkButton("LOAD", 600, 504, 120, 36, C.accent, C.onAccent, (*) => LoadSelected())
    AddToPage("loader", msgLabel, msgEdit, loadBtn)
}

; The save list, drawn like the site's item rows: ☆/★ favourite, name, message
; badge, date, and a hide toggle per row. A fixed pool of row controls is
; re-filled as you scroll (wheel / arrows); built after the page shift, so it
; uses window coordinates.
BuildSaveList() {
    global
    local x := CX, y := CY, w := 680, h := SAVE_ROWS * SAVE_ROW_H + 2
    saveCard := Box("loader", x, y, w, h, C.card, C.border, 6)
    saveBar := mainGui.AddText("x" (x + 1) " y0 w3 h" (SAVE_ROW_H - 1) " +Background" C.accent)
    saveThumb := mainGui.AddText("x" (x + w - 6) " y" (y + 4) " w3 h20 +Background" C.frame)
    AddToPage("loader", saveBar, saveThumb)
    ; columns: star | name | message badge | date | hide
    local cols := [["star", 4, 36], ["name", 40, 290], ["count", 330, 110], ["msg", 440, 30], ["date", 470, 160], ["eye", 630, 40]]
    loop SAVE_ROWS {
        local i := A_Index, ry := y + 1 + (i - 1) * SAVE_ROW_H, row := { idx: i }
        for col in cols {
            local opt := "x" (x + col[2]) " y" ry " w" col[3] " h" (SAVE_ROW_H - 1) " 0x200 +Background" C.card
            if col[1] = "date"
                opt .= " Right"
            else if col[1] != "name"
                opt .= " Center"
            local t := mainGui.AddText(opt, "")
            if col[1] = "name" || col[1] = "date" || col[1] = "count"
                UISetFont(t, col[1] = "name" ? "s10 w500" : "s9")
            else
                t.SetFont("s10", ICON_FONT)
            row.%col[1]% := t
            saveRowAt[t.Hwnd] := i
            AddToPage("loader", t)
        }
        row.sep := mainGui.AddText("x" (x + 1) " y" (ry + SAVE_ROW_H - 1) " w" (w - 2) " h1 +Background" C.border)
        AddToPage("loader", row.sep)
        row.star.OnEvent("Click", SaveRowClick.Bind(i, "star"))
        row.count.OnEvent("Click", SaveRowClick.Bind(i, "expand"))
        row.eye.OnEvent("Click", SaveRowClick.Bind(i, "eye"))
        for k in ["name", "msg", "date"] {
            row.%k%.OnEvent("Click", SaveRowClick.Bind(i, "select"))
            row.%k%.OnEvent("DoubleClick", SaveRowClick.Bind(i, "load"))
        }
        saveRows.Push(row)
    }
    ; what changed since the save before: the bottom DIFF_ROWS rows of the card (ShowSaveDiff)
    local dy := y + 1 + (SAVE_ROWS - DIFF_ROWS) * SAVE_ROW_H
    diffSep := mainGui.AddText("x" (x + 1) " y" dy " w" (w - 2) " h1 +Background" C.frame)
    diffHead := mainGui.AddText("x" (x + 16) " y" (dy + 8) " w380 h20 0x200 +Background" C.card " c" C.text, "")
    UISetFont(diffHead, "s9 w600")
    diffLevel := mainGui.AddText("x" (x + w - 276) " y" (dy + 8) " w260 h20 0x200 Right +Background" C.card " c" C.muted, "")
    UISetFont(diffLevel, "s9")
    diffGained := mainGui.AddText("x" (x + 16) " y" (dy + 32) " w316 h" (DIFF_ROWS * SAVE_ROW_H - 38) " +Background" C.card " c" C.text, "")
    diffLost := mainGui.AddText("x" (x + 344) " y" (dy + 32) " w316 h" (DIFF_ROWS * SAVE_ROW_H - 38) " +Background" C.card " c" C.muted, "")
    for ctl in [diffGained, diffLost]
        UISetFont(ctl, "s9")
    AddToPage("loader", diffSep, diffHead, diffLevel, diffGained, diffLost)
    ; empty state sits in the card
    emptyTitle := mainGui.AddText("x" x " y0 w" w " h24 Center +Background" C.card " c" C.text, "")
    UISetFont(emptyTitle, "s11 w600")
    emptySub := mainGui.AddText("x" x " y0 w" w " h40 Center +Background" C.card " c" C.muted, "")
    emptyBtn := MkButton("Choose folder", 0, 0, 160, 32, C.accent, C.onAccent, (*) => (loader.setFolder(Map()), RefreshFiles()))
    Box.Round(emptyBtn, 160, 32, 4)
    AddToPage("loader", emptyTitle, emptySub, emptyBtn)
    OnMessage(0x20A, SaveListWheel)
    AddPopover("commands", helpBtn, [
        ["Load from Warcraft III chat", ""],
        ["-l sniper", "loads the closest match: exact name, then starts with, then contains"],
        ["-l 2", "loads your 2nd ★ favourite (other numbers match names: -l 92 finds knight#92)"],
        ["-l  /  -ll", "reloads the save you loaded last"],
        ["-sn", "saves the next number of the save you loaded with the companion: after knight#92 it types -save knight#93 (lowercase, no spaces, like TWRPG names its files) and copies knight#93 to the clipboard, then says when TWRPG has written it (or warns after 10 s if it hasn't)"],
        ["", "Also -load and -loadlast. Loader commands are never sent to chat. Keyboard and mouse are held for the second or two a load takes."]])
    AddPopover("message", msgInfo, [
        ["Load message", ""],
        ["What", "A chat line the companion types in Warcraft III each time this save loads, right after its -load codes."],
        ["When", "Every load: LOAD, double-click, Enter, -l, -ll and favourites."],
        ["Random", "Separate options with  |  and one of them is picked at random each load."],
        ["Example", "gl hf | sniper time | brb    →  sends one of these three"],
        ["Name", "% is the save's name: the default  % time!  sends  knight time!  for knight#92."],
        ["Series", "Numbered saves (knight#91, #92…) share one message for the whole series."],
        ["Empty", "Clear it to send nothing."],
        ["", "It's sent like anything you type in chat, so other players can see it."]], "above-right")
    OnMessage(0x200, PopoverHover)         ; WM_MOUSEMOVE: open a popover when its anchor is hovered
}

; The rows come from the loader (LoaderEngine.rows: grouping, names, order), so the list and -l
; agree; here they're only filtered and drawn. reload := false keeps the rows already listed
; (expand, show ignored); a new search lists them again (cheap: only changed files are read)
RefreshFiles(reload := true) {
    global
    local q := searchEdit.Value, e, f, hiddenCount := 0
    static lastQ := ""
    if reload || !IsObject(saveCache) || q != lastQ
        saveCache := loader.rows(q), lastQ := q
    for e in saveCache
        if e.hidden
            hiddenCount++
    saveFiles := []
    for e in saveCache {
        if e.hidden && !showHidden
            continue
        saveFiles.Push(e)
        if e.kind = "series" && expanded.Has(e.key)
            for f in e.files                        ; every save in it, newest first
                saveFiles.Push({ kind: "child", id: f.name, name: f.name, key: e.key, label: f.label,
                    pinned: 0, hidden: e.hidden, msg: e.msg, date: f.date, sortKey: f.sortKey, files: 0 })
    }
    hiddenChip.Text := (showHidden ? "Hide ignored" : "Show ignored") (hiddenCount ? "  (" hiddenCount ")" : "")
    if !SaveIndex(saveSel)
        saveSel := saveFiles.Length ? saveFiles[1].id : ""
    saveOffset := Max(0, Min(saveOffset, saveFiles.Length - saveRowsShown))
    RenderSaves()
    ShowEmptyState(saveFiles.Length ? "" : EmptyReason())
    ShowSelectedMessage()
}

SearchChanged() {
    global saveOffset := 0
    RefreshFiles(false)
}
ToggleShowHidden() {
    global showHidden := !showHidden
    RefreshFiles(false)
}

RenderSaves() {
    global
    ; paint once at the end instead of once per row control (~60 of them)
    Freeze()
    try RenderSaveRows()
    local c := saveCard
    Thaw(BoxRect(c))
}
RenderSaveRows() {
    global
    local sel := SaveIndex(saveSel)
    saveBar.Visible := false
    for row in saveRows {
        local idx := saveOffset + row.idx, has := idx <= saveFiles.Length && row.idx <= saveRowsShown
        for k in ["star", "name", "count", "msg", "date", "eye", "sep"]
            row.%k%.Visible := has
        if !has
            continue
        local f := saveFiles[idx], on := idx = sel, bg := on ? C.navOn : C.card, child := f.kind = "child"
        row.star.Text := child ? "" : Chr(f.pinned ? 0xE735 : 0xE734)
        row.star.Opt("+Background" bg " +c" (f.pinned ? C.accent : C.dim))
        row.name.Text := (child ? "      " : "") f.label
        row.name.Opt("+Background" bg " +c" (f.hidden || child ? C.dim : C.text))
        row.count.Text := f.kind = "series" && f.files.Length > 1
            ? f.files.Length " saves  " (expanded.Has(f.key) ? "▾" : "▸") : ""
        row.count.Opt("+Background" bg " +c" C.muted)
        row.msg.Text := CustomMessage(f.msg) ? Chr(0xE8BD) : ""
        row.msg.Opt("+Background" bg " +c" C.muted)
        row.date.Text := f.date "  "
        row.date.Opt("+Background" bg " +c" C.muted)
        row.msg.Text := CustomMessage(f.msg) && !child ? Chr(0xE8BD) : ""
        row.eye.Text := child ? "" : Chr(f.hidden ? 0xED1A : 0xE890)
        row.eye.Opt("+Background" bg " +c" (f.hidden ? C.accent : C.dim))
        if on {
            row.name.GetPos(, &ry)
            saveBar.Move(, ry), saveBar.Visible := true
        }
    }
    ; scroll position, like a thin overlay scrollbar
    local over := saveFiles.Length > saveRowsShown
    saveThumb.Visible := over
    if over {
        local trackH := saveRowsShown * SAVE_ROW_H - 6, th := Max(18, trackH * saveRowsShown // saveFiles.Length)
        saveThumb.Move(, saveCard.y + 4 + (trackH - th) * saveOffset // (saveFiles.Length - saveRowsShown), , th)
    }
}

SaveIndex(id) {
    global saveFiles
    for i, f in saveFiles
        if f.id == id
            return i
    return 0
}

SaveRowClick(i, what, *) {
    global saveFiles, saveOffset, saveSel, loader, expanded
    idx := saveOffset + i
    if idx > saveFiles.Length
        return
    f := saveFiles[idx]
    switch what {
        case "star":
            if f.kind != "child"
                loader.pinToggle(Map("name", f.key)), RefreshFiles()
        case "eye":
            if f.kind != "child"
                loader.hideToggle(Map("name", f.key)), RefreshFiles()
        case "expand":
            if f.kind = "series" && f.files.Length > 1 {
                if expanded.Has(f.key)
                    expanded.Delete(f.key)
                else
                    expanded[f.key] := 1
                saveSel := f.id, RefreshFiles(false)
            }
        case "load": saveSel := f.id, LoadSelected()
        default:     saveSel := f.id, RenderSaves(), ShowSelectedMessage()
    }
}

; move the selection by n rows, keeping it in view
SaveMove(n) {
    global saveFiles, saveOffset, saveSel, saveRowsShown
    if !saveFiles.Length
        return
    i := Max(1, Min(saveFiles.Length, SaveIndex(saveSel) + n))
    saveSel := saveFiles[i].id
    if i <= saveOffset
        saveOffset := i - 1
    else if i > saveOffset + saveRowsShown
        saveOffset := i - saveRowsShown
    RenderSaves(), ShowSelectedMessage()
}

SaveListWheel(wParam, lParam, msg, hwnd) {
    global mainGui, currentPage, saveCard, saveOffset, saveFiles, saveRowsShown
    if currentPage != "loader" || !WinActive("ahk_id " mainGui.Hwnd)
        return
    mx := lParam << 48 >> 48, my := lParam << 32 >> 48       ; signed screen coords
    WinGetClientPos(&wx, &wy, , , mainGui)
    mx := (mx - wx) / UiK(mainGui), my := (my - wy) / UiK(mainGui)
    if mx < saveCard.x || mx > saveCard.x + saveCard.w || my < saveCard.y || my > saveCard.y + saveCard.h
        return
    step := (wParam << 32 >> 48) > 0 ? -3 : 3
    saveOffset := Max(0, Min(saveOffset + step, saveFiles.Length - saveRowsShown))
    RenderSaves()
    return 0
}

ShowSelectedMessage() {
    global saveSel, msgEdit, msgLabel, msgSummary, loader, saveFiles
    i := SaveIndex(saveSel)
    msgEdit.Enabled := i > 0
    msgLabel.Text := !i ? "Load message"
        : "Load message  ·  " (saveFiles[i].kind = "file" ? saveFiles[i].label : "every " RegExReplace(saveFiles[i].key, "#\*$") " save")
    v := i ? saveFiles[i].msg : ""
    if msgEdit.Value != v
        msgEdit.Value := v
    msgSummary.Text := i ? MessageSummary(v) : ""
    ShowSaveDiff()
}

; What changed since the save before, for the selected save of a series (its row: the newest
; number; an expanded row: that one) against the next lower number. Hero and level at the right,
; items gained on the left, lost on the right (LoaderEngine.compare). No save before: the rows
; take the space back.
ShowSaveDiff() {
    global saveSel, saveFiles, saveCache, saveOffset, saveRowsShown, loader, DIFF_ROWS, SAVE_ROWS
    global diffSep, diffHead, diffLevel, diffGained, diffLost
    name := "", prev := "", d := 0
    if (i := SaveIndex(saveSel)) && (row := saveFiles[i]).kind != "file" {
        for e in saveCache
            if e.kind = "series" && e.key = row.key {
                name := row.kind = "child" ? row.name : e.files[1].name
                for k, f in e.files
                    if f.name = name && k < e.files.Length
                        prev := e.files[k + 1].name
            }
        if prev != ""
            d := loader.compare(name, prev)
    }
    shown := d ? SAVE_ROWS - DIFF_ROWS : SAVE_ROWS
    for ctl in [diffSep, diffHead, diffLevel, diffGained, diffLost]
        ctl.Visible := !!d
    if d {
        diffHead.Text := RegExReplace(name, "i)\.txt$") "   vs   " LoaderEngine.ShortName(prev, name)
        diffLevel.Text := Trim(d.cls " " (d.from = d.to || d.from = "" ? d.to : d.from " → " d.to))
        diffGained.Text := DiffLines(d.gained, "+", d.lost.Length ? "" : "Same items as " LoaderEngine.ShortName(prev, name))
        diffLost.Text := DiffLines(d.lost, "−", "")
    }
    if shown != saveRowsShown {
        saveRowsShown := shown
        ; the selection stays in view
        if i && i > saveOffset + saveRowsShown
            saveOffset := i - saveRowsShown
        saveOffset := Max(0, Min(saveOffset, saveFiles.Length - saveRowsShown))
        RenderSaves()
    }
}
; up to 4 lines: "+ Calamity   (inventory 2)"; more: the last says how many more
DiffLines(items, mark, none) {
    if !items.Length
        return none
    out := ""
    for k, it in items {
        if k = 4 && items.Length > 4
            return out mark " " (items.Length - 3) " more"
        out .= mark " " it.name "   (" it.where ")`n"
    }
    return RTrim(out, "`n")
}

; what a load message will send: nothing / the line / one of N at random
MessageSummary(raw) {
    n := 0
    for o in StrSplit(raw, "|")
        if Trim(o) != ""
            n++
    return n = 0 ? "nothing is sent" : n = 1 ? "sent once per load" : n " options · one picked at random"
}

SaveMessageChanged() {
    global saveSel, msgEdit, msgSummary, loader, saveFiles, saveCache
    i := SaveIndex(saveSel)
    if !i
        return
    e := saveFiles[i]
    loader.setMessage(Map("name", e.key, "msg", Trim(msgEdit.Value)))
    msgSummary.Text := MessageSummary(msgEdit.Value)
    had := CustomMessage(e.msg)
    for f in saveFiles                      ; a series shares one message
        if f.key = e.key
            f.msg := Trim(msgEdit.Value)
    for f in saveCache                      ; keep the cached read in step
        if f.key = e.key
            f.msg := Trim(msgEdit.Value)
    if had != CustomMessage(e.msg)
        RenderSaves()
}
; the row badge marks a message you wrote (not the "% time!" default)
CustomMessage(m) => m != "" && m != LoaderEngine.DEFAULT_MSG

; why the save list is empty -> [title, subtitle, show "Choose folder"]
EmptyReason() {
    global loader, searchEdit, showHidden
    cfg := loader.config(Map())
    if !cfg.found
        return ["No TWRPG save folder found",
            "Looked in Documents\Warcraft III\CustomMapData\TWRPG (including OneDrive)`nand Warcraft III's install folder. Pick the folder with your saves.", true]
    if searchEdit.Value != ""
        return ['No saves match "' searchEdit.Value '"', "", false]
    return ["No saves in this folder yet", cfg.folder "`nTWRPG writes your saves here. Wrong folder? Pick another one.", true]
}

ShowEmptyState(reason) {
    global emptyTitle, emptySub, emptyBtn, saveCard
    on := reason != ""
    for ctl in [emptyTitle, emptySub]
        ctl.Visible := on
    emptyBtn.Visible := on && reason[3]
    if !on
        return
    b := saveCard
    top := b.y + Max(16, (b.h - 120) // 2)
    emptyTitle.Move(b.x + 2, top, b.w - 4), emptyTitle.Text := reason[1]
    emptySub.Move(b.x + 2, top + 30, b.w - 4), emptySub.Text := reason[2]
    emptyBtn.Move(b.x + (b.w - 160) // 2, top + 80)
}

LoadSelected() {
    global saveSel, saveFiles, loader
    if i := SaveIndex(saveSel) {
        r := loader.load(Map("name", saveFiles[i].name))      ; a series row loads its newest number
        if r.HasProp("error") && r.error = "not found"         ; deleted outside the companion
            RefreshFiles()
    }
    else
        Toast("Select a save first", "error")
}

; ---- hover popovers (the "?" and ⓘ helps) ------------------------------------
; A popover is a small card that opens while the mouse is over its anchor (or
; after a click) and closes once the mouse leaves both. Lines:
;   ["Title", ""]      heading
;   ["key", "text"]    a row; text wraps
;   ["", "text"]       muted footnote
AddPopover(name, anchor, lines, place := "below-right") {
    global popovers
    popovers[name] := { anchor: anchor, lines: lines, place: place, gui: 0, w: 0, h: 0 }
}
ShowPopover(name, show := true) {
    global popovers, mainGui, C
    p := popovers[name]
    if !show {
        if p.gui
            p.gui.Hide()
        return
    }
    if !p.gui {
        g := Gui("-Caption +ToolWindow +Owner" mainGui.Hwnd)
        g.MarginX := 0, g.MarginY := 0
        w := 470, card := DialogCard(g, w)
        y := 14
        for line in p.lines {
            if line[2] = "" {
                t := g.AddText("x18 y" y " w" (w - 36) " h20 +Background" C.card " c" C.text, line[1])
                UISetFont(t, "s10 w600")
                y += 26
            } else if line[1] = "" {
                t := g.AddText("x18 y" (y + 2) " w" (w - 36) " +Background" C.card " c" C.dim, line[2])
                UISetFont(t, "s9")
                th := TextHeight(t, line[2], w - 36), t.Move(, , , th)
                y += th + 10
            } else {
                k := g.AddText("x18 y" y " w80 h18 +Background" C.card " c" C.accent, line[1])
                UISetFont(k, "s9 w600")
                v := g.AddText("x100 y" y " w" (w - 118) " +Background" C.card " c" C.muted, line[2])
                UISetFont(v, "s9")
                th := Max(18, TextHeight(v, line[2], w - 118)), v.Move(, , , th)
                y += th + 8
            }
        }
        h := y + 6
        card.Move(, , , h - 2)
        g.Show("Hide w" w " h" h)
        p.gui := g, p.w := w, p.h := h
    }
    p.anchor.GetPos(&ax, &ay, &aw, &ah)
    WinGetClientPos(&wx, &wy, , , mainGui)
    k := UiK(mainGui)
    x := Round(InStr(p.place, "right") ? wx + (ax + aw) * k - p.w * DPI_K : wx + ax * k)
    y := Round(InStr(p.place, "above") ? wy + ay * k - (p.h + 6) * DPI_K : wy + (ay + ah) * k + 6 * DPI_K)
    p.gui.Show("NA x" x " y" y)
    SetTimer(PopoverHoverCheck, 120)
}
PopoverHoverCheck() {
    global popovers
    MouseGetPos(, , &win, &ctl, 2)
    anyOpen := false
    for name, p in popovers {
        if !p.gui || !DllCall("IsWindowVisible", "ptr", p.gui.Hwnd)
            continue
        if ctl = p.anchor.Hwnd || win = p.gui.Hwnd
            anyOpen := true
        else
            p.gui.Hide()
    }
    if !anyOpen
        SetTimer(PopoverHoverCheck, 0)
}
PopoverHover(wParam, lParam, msg, hwnd) {
    global popovers
    for name, p in popovers
        if hwnd = p.anchor.Hwnd && !(p.gui && DllCall("IsWindowVisible", "ptr", p.gui.Hwnd))
            ShowPopover(name)
}

; insertion sort with a comparator (save lists are small)
SortBy(arr, cmp) {
    loop arr.Length - 1 {
        i := A_Index + 1, v := arr[i], j := i - 1
        while j >= 1 && cmp(arr[j], v) > 0
            arr[j + 1] := arr[j], j--
        arr[j + 1] := v
    }
}

; ============================================================================
;  Macros page - the macros as a card list like the Loader's saves (key, what
;  it does, count, ✕ to delete; drag a row to reorder), and an editor under it
;  for the selected one that saves as you go: the chat lines on the left, the
;  hotkey (Bind Key / Clear, like Remap) on the right. A macro types chat
;  lines, or (an invisible spot in the bottom-right corner) presses game keys, e.g. several
;  items at once. New macro starts an empty one: it's added with its first
;  line or key. The rows are a fixed pool of controls re-filled as you scroll.
; ============================================================================
BuildMacrosPage() {
    global
    macroNewBtn := MkButton("+  New macro", 40, 160, 140, 28, C.accent, C.onAccent, (*) => MacroNew())
    macroHelpBtn := MkButton("?", 40, 160, 30, 28, C.chip, C.muted, (*) => ShowPopover("macros"))
    ; left: what it sends
    macroLblMsg := mainGui.AddText("x40 y160 w250 h18 +Background" C.panel " c" C.muted, "")
    macroSummary := mainGui.AddText("x40 y160 w240 h18 Right +Background" C.panel " c" C.dim, "")
    UISetFont(macroSummary, "s9")
    macroMsgEdit := mainGui.AddEdit("x40 y160 w500 h132 Multi -Wrap -VScroll +Background" C.well " c" C.text, "")
    UISetFont(macroMsgEdit, "s10")
    macroMsgEdit.OnEvent("Change", (*) => SetTimer(MacroCommit, -400))
    ApplyDark(macroMsgEdit.Hwnd)
    ; right: the hotkey, like Remap's detail
    macroLblKey := mainGui.AddText("x40 y160 w160 h18 +Background" C.panel " c" C.muted, "Hotkey")
    macroKeyText := mainGui.AddText("x40 y160 w160 h30 0x200 +Background" C.panel " c" C.text, "")
    UISetFont(macroKeyText, "s13 w600")
    macroCapBtn := MkButton("Bind Key", 40, 160, 77, 26, C.accent, C.onAccent, (*) => MacroCapture())
    macroClearBtn := MkButton("Clear", 40, 160, 77, 26, C.chip, C.text, (*) => MacroClearKey())
    macroHint := mainGui.AddText("x40 y160 w160 h34 +Background" C.panel " c" C.dim, "")
    UISetFont(macroHint, "s8")
    macroPasteLbl := mainGui.AddText("x40 y160 w100 h24 0x200 +Background" C.panel " c" C.text, "Paste chat lines")
    UISetFont(macroPasteLbl, "s9")
    macroPasteCb := MkToggle(mainGui, 40, 160, ChatPasteOn(), (on) => SetIni(on ? 1 : 0, "Chat", "paste"))
    AddToPage("macros", macroNewBtn, macroHelpBtn, macroLblMsg, macroSummary, macroMsgEdit)
    AddToPage("macros", macroLblKey, macroKeyText, macroCapBtn, macroClearBtn, macroHint, macroPasteLbl, macroPasteCb)
    if MacrosEngine.ext                         ; an extension's editor parts
        MacrosEngine.ext.build()
    AddPopover("macros", macroHelpBtn, [
        ["Macros", ""],
        ["What", "One key that types chat lines in Warcraft III: each row is sent as its own line, in order. Empty rows are skipped."],
        ["When", "In a game, with chat closed, while the tool is On (hold Esc 1.5 s to pause it)."],
        ["Hotkey", "Bind Key, then any key, combo or mouse button (Mouse 4/5, middle, wheel). Keys the companion already uses (remaps, the overlay, the open / hide key, Enter...) are refused. Clear turns the macro off but keeps it."],
        ["List", "Drag a row to reorder, ✕ deletes. Changes save as you go."],
        ["Paste", "Each chat line is pasted (Ctrl+V) instead of typed: faster for long lines, any characters. Your clipboard is put back after. Also for loading and hosting. If lines come out empty, turn it off."]])
}
; editor under the list (window coordinates; runs before StyleControl boxes them)
LayoutMacros() {
    global
    local R := TB_R, ey := CY + MACRO_ROWS * MACRO_ROW_H + 2 + 18, rx := CX + 520
    macroNewBtn.Move(R - 140, TB_Y, 140, 28)
    macroHelpBtn.Move(R - 178, TB_Y, 30, 28)
    macroLblMsg.Move(CX, ey)
    macroSummary.Move(CX + 260, ey)
    macroMsgEdit.Move(CX, ey + 22, 500, 132)
    macroLblKey.Move(rx, ey)
    macroKeyText.Move(rx, ey + 20)
    macroCapBtn.Move(rx, ey + 56, 77, 26)
    macroClearBtn.Move(rx + 83, ey + 56, 77, 26)
    macroHint.Move(rx, ey + 94)
    macroPasteLbl.Move(rx, ey + 132)
    macroPasteCb.Move(rx + 104, ey + 132, 56, 24)
    if MacrosEngine.ext
        MacrosEngine.ext.layout(ey)
}
BuildMacroList() {
    global
    local x := CX, y := CY, w := 680, h := MACRO_ROWS * MACRO_ROW_H + 2
    macroCard := Box("macros", x, y, w, h, C.card, C.border, 6)
    ; made before the rows so they draw over them: the selection bar, the
    ; scroll thumb and the drop line while dragging
    macroBar := mainGui.AddText("x" (x + 1) " y0 w3 h" (MACRO_ROW_H - 1) " +Background" C.accent)
    macroThumb := mainGui.AddText("x" (x + w - 6) " y" (y + 4) " w3 h20 +Background" C.frame)
    macroDropLine := mainGui.AddText("x" (x + 1) " y" y " w" (w - 2) " h2 Hidden +Background" C.accent)
    AddToPage("macros", macroBar, macroThumb, macroDropLine)
    ; columns: padding | key | what it does | count | delete
    local cols := [["pad", 4, 12], ["key", 16, 140], ["msg", 156, 404], ["lines", 560, 76], ["del", 636, 32]]
    loop MACRO_ROWS {
        local i := A_Index, ry := y + 1 + (i - 1) * MACRO_ROW_H, row := { idx: i }
        for col in cols {
            ; 0x100 (SS_NOTIFY): the cells get the mouse, for click / drag (MacroRowDown)
            local t := mainGui.AddText("x" (x + col[2]) " y" ry " w" col[3] " h" (MACRO_ROW_H - 1)
                " 0x200 0x100 +Background" C.card (col[1] = "lines" ? " Right" : col[1] = "del" ? " Center" : ""), "")
            if col[1] = "del" {
                t.SetFont("s8", ICON_FONT)
                t.OnEvent("Click", MacroRowDelete.Bind(i))
            } else {
                UISetFont(t, col[1] = "key" ? "s10 w600" : col[1] = "msg" ? "s10" : "s9")
                macroRowAt[t.Hwnd] := i
            }
            row.%col[1]% := t
            AddToPage("macros", t)
        }
        row.sep := mainGui.AddText("x" (x + 1) " y" (ry + MACRO_ROW_H - 1) " w" (w - 2) " h1 +Background" C.border)
        AddToPage("macros", row.sep)
        macroRows.Push(row)
    }
    macroEmptyTitle := mainGui.AddText("x" x " y" (y + 70) " w" w " h24 Center +Background" C.card " c" C.text, "No macros yet")
    UISetFont(macroEmptyTitle, "s11 w600")
    macroEmptySub := mainGui.AddText("x" x " y" (y + 100) " w" w " h40 Center +Background" C.card " c" C.muted,
        "A macro types chat lines in Warcraft III with one key.`nPress New macro to make one.")
    AddToPage("macros", macroEmptyTitle, macroEmptySub)
    OnMessage(0x20A, MacroListWheel)
}

; page shown: keep the selection if it still exists, else the first macro
RefreshMacros() {
    global macros, macroSel
    n := macros.list().Length
    if macroSel > n || macroSel < 0
        macroSel := n ? 1 : 0
    LoadMacroEditor()
    RenderMacros()
}
RenderMacros() {
    global
    Freeze()
    try RenderMacroRows()
    Thaw()                                 ; the editor changes with the list
}
RenderMacroRows() {
    global
    local list := macros.list()
    macroOffset := Max(0, Min(macroOffset, list.Length - MACRO_ROWS))
    macroBar.Visible := false, macroDropLine.Visible := false    ; (opening the page shows every control)
    for row in macroRows {
        local idx := macroOffset + row.idx, has := idx <= list.Length
        for k in ["pad", "key", "msg", "lines", "del", "sep"]
            row.%k%.Visible := has
        if !has
            continue
        local m := list[idx], bg := idx = macroSel ? C.navOn : C.card
        local n := MacroLines(m.text).Length
        row.key.Text := m.label != "" ? m.label : "no key"
        row.msg.Text := m.summary
        row.lines.Text := m.kind != "chat" ? (MacrosEngine.ext ? MacrosEngine.ext.countText(m) : "") : n > 1 ? n " lines" : ""
        row.del.Text := Chr(0xE711)                         ; ✕ (Segoe Fluent "Cancel")
        row.pad.Opt("+Background" bg)
        row.key.Opt("+Background" bg " +c" (m.label != "" ? C.accent : C.dim))
        row.msg.Opt("+Background" bg " +c" (m.label != "" ? C.text : C.muted))
        row.lines.Opt("+Background" bg " +c" C.muted)
        row.del.Opt("+Background" bg " +c" C.dim)
        if idx = macroSel {
            row.key.GetPos(, &ry)
            macroBar.Move(, ry), macroBar.Visible := true
        }
    }
    macroEmptyTitle.Visible := macroEmptySub.Visible := !list.Length
    local over := list.Length > MACRO_ROWS
    macroThumb.Visible := over
    if over {
        local trackH := macroCard.h - 8, th := Max(18, trackH * MACRO_ROWS // list.Length)
        macroThumb.Move(, macroCard.y + 4 + (trackH - th) * macroOffset // (list.Length - MACRO_ROWS), , th)
    }
}
; the rows that are sent (empty ones are skipped, as when sending)
MacroLines(text) {
    out := []
    for l in StrSplit(StrReplace(text, "`r"), "`n")
        if Trim(l) != ""
            out.Push(l)
    return out
}

; fill the editor from the selected macro (macroSel 0: the new one being made
; keeps what's there)
LoadMacroEditor() {
    global
    local m := macroSel ? macros.list()[macroSel] : 0
    if m {
        macroKind := m.kind
        if MacrosEngine.ext
            MacrosEngine.ext.load(m)
        macroMsgEdit.Value := m.kind = "chat" ? m.text : ""
    }
    ShowMacroEditor()
}
; show the editor's state: chat box or keys, hotkey, status
ShowMacroEditor() {
    global
    local m := macroSel ? macros.list()[macroSel] : 0
    local hk := m ? m.hotkey : macroDraftHK, other := macroKind != "chat", ext := MacrosEngine.ext
    macroKeyText.Text := hk ? ReadableHotkey(hk) : "None"
    macroKeyText.Opt("+c" (hk ? C.accent : C.dim)), macroKeyText.Redraw()
    macroLblMsg.Text := !other ? "Chat lines  ·  one per row" : ext ? ext.title() : "Not available in this version"
    SetShown(macroMsgEdit, !other)
    if ext
        ext.show(other)
    macroHint.Text := !hk ? "No hotkey: Bind Key to use it."
        : (other ? "Pressed" : "Sent") " in a game with chat closed, while the tool is On."
    macroSummary.Text := MacroStatus()
}
MacroStatus() {
    global
    local m := macroSel ? macros.list()[macroSel] : 0
    local ext := macroKind != "chat" ? MacrosEngine.ext : 0
    if macroKind != "chat" && !ext
        return "not available in this version"
    local n := ext ? ext.count() : MacroLines(macroMsgEdit.Value).Length
    local what := ext ? "a key to press" : "a line"
    if !m
        return "new macro: add " what
    if m.kind != macroKind && !n
        return "add " what " to switch it"
    if ext
        return ext.status(n)
    return !n ? "empty: not saved, ✕ deletes it" : n = 1 ? "1 line" : n " lines, sent in order"
}

; save the editor (chat is debounced while typing); a new macro is added with
; its first line or key
MacroCommit() {
    global
    SetTimer(MacroCommit, 0)
    local list := macros.list(), m := macroSel ? list[macroSel] : 0, hk := m ? m.hotkey : macroDraftHK
    local ext := macroKind != "chat" ? MacrosEngine.ext : 0
    if macroKind != "chat" && !ext
        return                                  ; another kind, no extension: left as it is
    local text := ext ? ext.text() : RegExReplace(StrReplace(macroMsgEdit.Value, "`r"), "\n+$")
    local n := ext ? ext.count() : MacroLines(text).Length
    if n && !(m && m.text == text && m.kind = macroKind) {
        local args := Map("hotkey", hk, "text", text, "kind", macroKind)
        if m
            args["index"] := macroSel
        macros.save(args)
        if !m {
            macroSel := macros.list().Length, macroDraftHK := ""
            macroOffset := Max(0, macroSel - MACRO_ROWS)
        }
        RenderMacros()
    }
    macroSummary.Text := MacroStatus()
}
MacroSelect(idx) {
    global
    if idx > macros.list().Length || idx = macroSel
        return
    MacroCommit()
    macroSel := idx
    if MacrosEngine.ext
        MacrosEngine.ext.reset()
    LoadMacroEditor()
    RenderMacros()
}
; a press on a row: a click selects it, a drag moves it (a line shows where it
; lands; let go to drop)
MacroRowDown(i) {
    global
    local idx := macroOffset + i, n := macros.list().Length
    if idx > n
        return
    CoordMode("Mouse", "Client")
    MouseGetPos(, &y0)
    local dragging := false, slot := 0
    while GetKeyState("LButton", "P") {
        MouseGetPos(, &my)
        if !dragging && Abs(my - y0) > 5 * DPI_K
            dragging := true
        if dragging {
            ; the gap between rows nearest the mouse: 0 = above the first shown
            slot := Max(0, Min(Min(MACRO_ROWS, n - macroOffset), Round((my / UiK(mainGui) - macroCard.y - 1) / MACRO_ROW_H)))
            macroDropLine.Move(, macroCard.y + Max(1, slot * MACRO_ROW_H - 1))
            macroDropLine.Visible := true
        }
        Sleep(15)
    }
    macroDropLine.Visible := false
    if !dragging
        return MacroSelect(idx)
    local before := macroOffset + slot + 1           ; dropped above this one (n + 1 = at the end)
    local to := before > idx ? before - 1 : before
    if to = idx
        return RenderMacros()
    MacroCommit()
    macros.move(Map("from", idx, "to", to))
    macroSel := to
    LoadMacroEditor()
    RenderMacros()
}
MacroRowDelete(i, *) {
    global
    local idx := macroOffset + i, list := macros.list()
    if idx > list.Length
        return
    local m := list[idx]
    if Dialog("Delete the " (m.label != "" ? m.label " macro" : 'macro "' m.summary '"') "?", "Delete macro", ["Delete", "Cancel"]) != "Delete"
        return
    SetTimer(MacroCommit, 0)
    macros.delete(Map("index", idx))
    if macroSel = idx
        macroSel := Min(idx, macros.list().Length)
    else if macroSel > idx
        macroSel--
    if !macroSel
        macroMsgEdit.Value := "", macroKind := "chat", MacrosEngine.ext ? MacrosEngine.ext.reset() : 0
    LoadMacroEditor()
    RenderMacros()
}
MacroNew() {
    global
    MacroCommit()
    macroSel := 0, macroDraftHK := "", macroKind := "chat"
    if MacrosEngine.ext
        MacrosEngine.ext.reset()
    macroMsgEdit.Value := ""
    ShowMacroEditor()
    RenderMacros()
    macroMsgEdit.Focus()
}
MacroCapture() {
    global
    macroCapBtn.Text := "press a key…"
    local r := macros.capture(Map())
    macroCapBtn.Text := "Bind Key"
    if r.hotkey {
        if why := MacroKeyConflict(r.hotkey)
            Toast(r.label " is " why ".", "error")
        else
            MacroSetKey(r.hotkey)
    }
    ShowMacroEditor()
}
MacroClearKey() {
    global
    MacroSetKey("")
    ShowMacroEditor()
}
MacroSetKey(hk) {
    global
    if !macroSel {
        macroDraftHK := hk
        return
    }
    local m := macros.list()[macroSel]
    macros.save(Map("index", macroSel, "hotkey", hk, "text", m.text, "kind", m.kind))
    RenderMacros()
}
; why a key can't be this macro's: the companion's own keys, the overlay keys,
; another macro, or a Remap key ("" = free)
MacroKeyConflict(hk) {
    global macros, remap, macroSel
    k := Norm(hk), list := macros.list()
    if macroSel && Norm(list[macroSel].hotkey) = k
        return ""
    if why := remap.reserved(hk)
        return why
    for g in ["card", "inv", "mouse"]
        loop remap.count(g)
            if (o := remap.yourKey(g, A_Index)) && Norm(o) = k
                return "your Remap key for " remap.slotName(g, A_Index)
    return ""
}
MacroListWheel(wParam, lParam, msg, hwnd) {
    global
    if currentPage != "macros" || !WinActive("ahk_id " mainGui.Hwnd)
        return
    local mx := lParam << 48 >> 48, my := lParam << 32 >> 48
    WinGetClientPos(&wx, &wy, , , mainGui)
    mx := (mx - wx) / UiK(mainGui), my := (my - wy) / UiK(mainGui)
    local c := macroCard
    if mx < c.x || mx > c.x + c.w || my < c.y || my > c.y + c.h
        return
    macroOffset += (wParam << 32 >> 48) > 0 ? -1 : 1
    RenderMacros()
    return 0
}

; ============================================================================
;  Remap page - two views of the same slots: HUD (laid out like the WC3 HUD:
;  inventory, command card, mouse) and List (a table). Both share the detail row.
; ============================================================================
BuildRemapPage() {
    global
    ; view switch, moved to the toolbar row by LayoutRemap
    for v in ["hud", "list"] {
        local b := MkButton(v = "hud" ? "HUD" : "List", 40, 160, 50, 24, C.chip, C.muted, RemapSetView.Bind(v))
        UISetFont(b, "s8 w600")
        remapViewBtns[v] := b
        AddToPage("remap", b)
    }

    ; the profile in use, left of the view switch: a click opens the profiles' menu
    remapProfileBtn := MkButton("", 40, 160, 190, 24, C.chip, C.text, (*) => RemapProfileMenu())
    UISetFont(remapProfileBtn, "s8 w600")
    AddToPage("remap", remapProfileBtn)
    ; List: column header over a list (left of the quickcast panel, which both views show)
    remapListHdr := mainGui.AddText("x49 y160 w470 h18 +Background" C.panel " c" C.dim,
        Fmt("Slot", 12) Fmt("Game key", 11) Fmt("Your key", 18) "Quickcast")
    remapListHdr.SetFont("s10", "Consolas")
    remapListBox := mainGui.AddListBox("x40 y182 w520 h232 0x100 +Background" C.well " c" C.text, [])     ; 0x100: no integral height, fill down to the card
    remapListBox.SetFont("s10", "Consolas")
    remapListBox.OnEvent("Change", (*) => RemapListSelect())
    remapListBox.OnEvent("DoubleClick", (*) => RemapCapture())
    ApplyDark(remapListBox.Hwnd)
    remapListCtrls := [remapListHdr, remapListBox]
    ; selected slot (the card under both views, placed by LayoutRemap): name,
    ; what it does, a note, and its buttons
    remapDetail := mainGui.AddText("x40 y160 w380 h26 0x200 +Background" C.card " c" C.text, "")
    UISetFont(remapDetail, "s13 w600")
    remapStatus := mainGui.AddText("x40 y160 w380 h20 0x200 +Background" C.card " c" C.muted, "")
    UISetFont(remapStatus, "s10")
    remapInfo := mainGui.AddText("x40 y160 w380 h40 +Background" C.card " c" C.dim, "")
    UISetFont(remapInfo, "s9")
    ; the size of the HUD + List pair in the toolbar
    remapSetBtn := MkButton("Bind Key", 40, 160, 102, 24, C.accent, C.onAccent, (*) => RemapCapture())
    remapClearBtn := MkButton("Clear", 40, 160, 102, 24, C.chip, C.text, (*) => RemapClear())
    remapQcBtn := MkButton("", 40, 160, 102, 24, C.chip, C.text, (*) => RemapToggleQc())
    for b in [remapSetBtn, remapClearBtn, remapQcBtn]
        UISetFont(b, "s8 w600")
    AddToPage("remap", remapListHdr, remapListBox, remapDetail, remapStatus, remapInfo, remapSetBtn, remapClearBtn, remapQcBtn)
}
; the view switch sits on the toolbar row, right of the title
LayoutRemap() {
    global
    local R := TB_R
    remapViewBtns["hud"].Move(R - 104, TB_Y + 2)
    remapViewBtns["list"].Move(R - 52, TB_Y + 2)
    remapProfileBtn.Move(R - 104 - 8 - 190, TB_Y + 2, 190, 24)
    ; detail card along the bottom (its box: BuildRemapTiles)
    local y := REMAP_CARD_Y, bx := CX + 680 - 18 - 102
    remapDetail.Move(CX + 18, y + 14)
    remapStatus.Move(CX + 18, y + 44)
    remapInfo.Move(CX + 18, y + 72)
    remapSetBtn.Move(bx, y + 26), remapClearBtn.Move(bx, y + 56), remapQcBtn.Move(bx, y + 86)   ; one column, centred
}
; HUD: tiles laid out like the game (window coordinates, built after the
; page shift): inventory 2x3 | command card 4x3 | the quickcast panel
BuildRemapTiles() {
    global
    local tw := 76, th := 72, gap := 8, y0 := CY + 22
    remapCard := Box("remap", CX, REMAP_CARD_Y, 680, H - 28 - REMAP_CARD_Y, C.card, C.border, 6)
    local groups := [["inv", "Inventory", CX, 2], ["card", "Command Card", CX + 176, 4]]
    local gr, hdr, ctl
    for gr in groups {
        hdr := mainGui.AddText("x" gr[3] " y" CY " w200 h18 +Background" C.panel " c" C.muted, gr[2])
        UISetFont(hdr, "s9 w600")
        AddToPage("remap", hdr), remapHudCtrls.Push(hdr)
        loop remap.count(gr[1]) {
            local i := A_Index, col := Mod(i - 1, gr[4]), row := (i - 1) // gr[4]
            local x := gr[3] + col * (tw + gap), y := y0 + row * (th + gap)
            local t := { group: gr[1], index: i, box: Box("remap", x, y, tw, th, C.card, C.frame, 5) }
            local qcOk := remap.qcAllowed(gr[1], i)
            t.top := mainGui.AddText("x" (x + 7) " y" (y + 4) " w" (tw - (qcOk ? 36 : 12)) " h16 +Background" C.card " c" C.muted, "")
            UISetFont(t.top, "s8")
            t.mid := mainGui.AddText("x" (x + 2) " y" (y + 22) " w" (tw - 4) " h28 Center 0x200 +Background" C.card " c" C.text, "")
            t.game := mainGui.AddText("x" (x + 7) " y" (y + 53) " w" (tw - 14) " h14 Right +Background" C.card " c" C.dim, "")
            UISetFont(t.game, "s7")
            for ctl in [t.top, t.mid, t.game]
                ctl.OnEvent("Click", RemapTileClick.Bind(gr[1], i)), remapTileAt[ctl.Hwnd] := t
            AddToPage("remap", t.top, t.mid, t.game)
            remapHudCtrls.Push(t.top, t.mid, t.game)
            ; quickcast pill, top right: always shown where quickcast applies, click to toggle
            t.qc := 0
            if qcOk {
                t.qc := mainGui.AddText("x" (x + tw - 30) " y" (y + 5) " w24 h14 Center 0x200 +Background" C.chip " c" C.dim, "QC")
                UISetFont(t.qc, "s7 w700")
                Box.Round(t.qc, 24, 14, 3)
                t.qc.OnEvent("Click", RemapTileQc.Bind(gr[1], i)), remapTileAt[t.qc.Hwnd] := t
                AddToPage("remap", t.qc), remapHudCtrls.Push(t.qc)
            }
            remapTiles.Push(t)
        }
    }
    mainGui.OnEvent("ContextMenu", RemapContext)     ; right-click a slot: toggle its quickcast
    ; quickcast, right of the command card (and of the List view's table: shown in both views):
    ; a switch and Options per game version
    local qx := CX + 530, qw := 150
    local qh := mainGui.AddText("x" qx " y" CY " w" qw " h18 +Background" C.panel " c" C.muted, "Quickcast")
    UISetFont(qh, "s9 w600")
    local qb := Box("remap", qx, y0, qw, 3 * (th + gap) - gap, C.card, C.frame, 5)
    AddToPage("remap", qh)
    local qy := y0 + 8
    for v in [["hook", "Game hook", "1.28f", "Injected into the game: it knows when a target is wanted. No setup."],
        ["screen", "Screen", "1.28f · Reforged · WIP", "Reads the screen, nothing injected. Set up once per window size."]] {
        local vl := mainGui.AddText("x" (qx + 10) " y" qy " w" (qw - 20 - 46) " h18 +Background" C.card " c" C.text, v[2])
        UISetFont(vl, "s9 w600")
        local vt := mainGui.AddText("x" (qx + 10) " y" (qy + 17) " w" (qw - 20) " h15 +Background" C.card " c" C.accent, v[3])
        UISetFont(vt, "s7 w600")
        local vd := mainGui.AddText("x" (qx + 10) " y" (qy + 33) " w" (qw - 20) " h44 +Background" C.card " c" C.dim, v[4])
        UISetFont(vd, "s8")
        local sw := MkButton("Off", qx + qw - 50, qy, 40, 18, C.chip, C.muted, RemapQcSwitch.Bind(v[1]))     ; top right, as a slot's QC pill
        local ob := MkButton("Options", qx + 10, qy + 80, qw - 20, 22, C.chip, C.text, ((ver, *) => QuickcastSettings(ver)).Bind(v[1]))
        for b in [sw, ob]
            UISetFont(b, "s8 w600")
        AddToPage("remap", vl, vt, vd, sw, ob)
        remapQcCtrls[v[1]] := { label: vl, sw: sw, ob: ob }
        qy += 112
    }
    remapQcCtrls["box"] := qb
}
; Only what changed is touched, each control repainting itself: repainting the
; whole window on every click (Freeze/Thaw) made the page flicker.
; a button and its box to x, y (window units)
RemapMoveBtn(b, x, y) {
    global boxes
    if boxes.Has(b.Hwnd) {
        bx := boxes[b.Hwnd], bx.Move(x, y, bx.w, bx.h), b.Move(x + 1, y + 1)
    } else
        b.Move(x, y)
}
; the quickcast switches: the game hook (1.28f, the injected game module: [Game] quickcast) and the
; screen (1.28f and Reforged: [Quickcast] screen; it was "reforged" for a while)
; one quickcast method at a time (the user, 2026-10-31): switching one on switches the other off; switching
; one off never switches the other on (users, 2026-11-29: the game hook off showed Screen on by itself, its
; setting never written (on by default, hidden while the hook was on), so both off looked impossible)
RemapQcSwitch(which, *) {
    global gameModule
    if which = "hook" {
        on := !gameModule.quickcast
        gameModule.setQuickcast(on)
        SetIni(0, "Quickcast", "screen")            ; it was off while the hook was on: it stays off
    } else {
        on := !QuickcastScreenOn()
        SetIni(on ? 1 : 0, "Quickcast", "screen")
        if on
            gameModule.setQuickcast(false)
    }
    RemapQcRefresh()
}
; the screen method: never with the game hook on (one at a time: settings from before, both on, keep the hook)
QuickcastScreenOn() {
    global gameModule
    return !(IsSet(gameModule) && gameModule && gameModule.quickcast) && Integer(Ini("Quickcast", "screen", Ini("Quickcast", "reforged", 1)))
}
RemapQcRefresh() {
    global remapQcCtrls, gameModule
    if !remapQcCtrls.Has("hook")
        return
    Wc3SetSwitch(remapQcCtrls["hook"].sw, gameModule.quickcast)
    Wc3SetSwitch(remapQcCtrls["screen"].sw, QuickcastScreenOn())
}
RefreshRemap(capturing := false) {
    global remap, remapSel, remapSlots, remapViewBtns, remapListCtrls, remapHudCtrls, remapTiles, remapListBox,
        remapDetail, remapStatus, remapQcBtn, remapInfo, remapListCache, remapViewShown, currentPage, boxes, C, remapQcCtrls, remapProfileBtn
    RemapQcRefresh()
    SetIf(remapProfileBtn, "Profile: " remap.profile "  ▾")
    d := remap.get(), view := Ini("Remap", "view", "hud") = "list" ? "list" : "hud", hud := view = "hud", sel := 0
    remapSlots := d.slots
    for s in d.slots
        if s.group = remapSel.group && s.index = remapSel.index
            sel := s
    ; view switch, selected one tinted (like the Overlay page's Dock)
    if remapViewShown != view {
        remapViewShown := view
        for v, b in remapViewBtns {
            bg := v = view ? C.navOn : C.chip
            b.Opt("+Background" bg " +c" (v = view ? C.accent : C.muted)), b.Redraw()
            boxes[b.Hwnd].Fill := bg
        }
    }
    if currentPage = "remap" {
        for ctl in remapListCtrls
            SetShown(ctl, !hud)
        for ctl in remapHudCtrls
            SetShown(ctl, hud)
        for t in remapTiles
            t.box.Visible := hud
    }
    ; List
    items := []
    for s in d.slots
        items.Push(Fmt(s.name, 12) Fmt(s.gameLabel ? s.gameLabel : "-", 11)
            Fmt(capturing && s = sel ? "press a key…" : s.key ? s.keyLabel : "-", 18)
            (s.qcAllowed ? (s.qc ? "on" : "off") : ""))
    joined := ""
    for it in items
        joined .= it "`n"
    if joined != remapListCache {
        remapListCache := joined
        remapListBox.Delete()
        remapListBox.Add(items)
    }
    for i, s in d.slots
        if s = sel && remapListBox.Value != i
            remapListBox.Choose(i)
    ; HUD
    for t in remapTiles {
        s := RemapSlot(t.group, t.index), on := s = sel, bg := on ? C.navOn : C.card
        border := on ? C.accent : s.key ? C.muted : C.frame
        mid := capturing && on ? "press…" : s.key ? s.keyLabel : s.gameLabel ? s.gameLabel : "–"
        midC := s.key || (capturing && on) ? C.accent : C.dim
        game := s.key && s.gameLabel ? "→ " s.gameLabel : ""
        state := bg "|" border "|" mid "|" midC "|" game "|" s.name
        if !t.HasProp("state") || t.state != state {
            t.state := state
            t.box.Border := border          ; outer first: its repaint covers the inner fill
            t.box.Fill := bg
            t.top.Text := s.name, t.mid.Text := mid, t.game.Text := game
            UISetFont(t.mid, (StrLen(mid) > 6 ? "s9" : "s13") " w600")
            t.mid.Opt("+c" midC)
            for ctl in [t.top, t.mid, t.game]
                ctl.Opt("+Background" bg), ctl.Redraw()
        }
        if t.qc && (!t.HasProp("qcOn") || t.qcOn != s.qc) {
            t.qcOn := s.qc
            t.qc.Opt("+Background" (s.qc ? C.accent : C.chip) " +c" (s.qc ? C.onAccent : C.dim)), t.qc.Redraw()
        }
    }
    ; detail card
    if !sel
        return
    SetText(remapDetail, sel.name)
    does := sel.group = "mouse" ? sel.name : sel.gameLabel
    status := capturing ? "Press a key…"
        : sel.key ? "Your key  " sel.keyLabel "   →   " (sel.group = "mouse" ? "clicks " StrLower(sel.game) : "sends " does) (sel.qc ? "   ·   quickcast" : "")
        : sel.qc ? "No key of its own   ·   " does " quickcasts"
        : "No key set   ·   the game's " does " works as usual"
    if remapStatus.Text != status
        remapStatus.Opt("+c" (capturing || sel.key ? C.text : C.muted)), remapStatus.Text := status
    if currentPage = "remap" {
        SetShown(remapQcBtn, sel.qcAllowed)
    }
    SetText(remapQcBtn, "Slot QC: " (sel.qc ? "On" : "Off"))
    qcHow := !sel.qcAllowed ? " " sel.name " takes no target: no quickcast."
        : hud ? " QC or right-click switches quickcast on that slot." : " Slot QC switches its quickcast."
    info := sel.note ? sel.note
        : capturing ? "Any key, combo or mouse button (Mouse 4/5, middle, wheel).  Esc or Backspace clears the slot."
        : hud ? "Click a slot, then press a key or mouse button (Mouse 4/5, middle, wheel)." qcHow
        : "Double-click a row (or Bind Key), then press a key or mouse button (Mouse 4/5, middle, wheel)." qcHow
    if remapInfo.Text != info
        remapInfo.Opt("+c" (sel.note ? C.accent : C.dim)), remapInfo.Text := info
}
; set a control's text only when it differs (every set repaints it)
SetText(ctl, v) {
    if ctl.Text != v
        ctl.Text := v
}
Fmt(s, n) {
    s := "" s
    while StrLen(s) < n
        s .= " "
    return s
}
RemapSlot(group, index) {
    global remapSlots
    for s in remapSlots
        if s.group = group && s.index = index
            return s
    return 0
}
; switching views shows/hides ~70 controls: paint the content area once
RemapSetView(v, *) {
    global SIDE_W, W, H
    SetIni(v, "Remap", "view")
    Freeze()
    try RefreshRemap()
    rc := Buffer(16), NumPut("int", SIDE_W + 1, "int", 0, "int", W, "int", H, rc)
    Thaw(rc)
}
RemapListSelect() {
    global remapListBox, remapSlots, remapSel
    i := remapListBox.Value
    if i && i <= remapSlots.Length
        remapSel := { group: remapSlots[i].group, index: remapSlots[i].index }
    RefreshRemap()
}
RemapTileQc(group, index, *) {
    global remapSel := { group: group, index: index }
    RemapToggleQc()
}
; the Remap page's profiles (engine: RemapEngine profiles): switch, a new one (a copy of these keys,
; or empty), rename, delete
RemapProfileMenu() {
    global remap
    m := Menu(), cur := remap.profile
    for p in remap.profiles() {
        m.Add(p, ((pn, *) => (remap.useProfile(pn), RefreshRemap())).Bind(p))
        if p = cur
            m.Check(p)
    }
    m.Add()
    m.Add("New profile (a copy of these keys)…", (*) => RemapProfileNew(true))
    m.Add("New empty profile…", (*) => RemapProfileNew(false))
    m.Add("Rename '" cur "'…", (*) => RemapProfileRename())
    m.Add("Delete '" cur "'", (*) => RemapProfileDelete())
    if remap.profiles().Length < 2
        m.Disable("Delete '" cur "'")
    m.Show()
}
RemapProfileNew(copy) {
    global remap
    name := AskText("New remap profile", "A name for it (e.g. the hero it's for). Link it to a save from the Loader: right-click the save > Remap profile.", "")
    if name = ""
        return
    if remap.newProfile(name, copy) = ""
        return Toast("That name is taken or empty", "error")
    RefreshRemap()
}
RemapProfileRename() {
    global remap
    cur := remap.profile
    name := AskText("Rename profile", "A new name for '" cur "'. Saves linked to it stay linked.", cur)
    if name = "" || name == cur
        return
    if remap.renameProfile(cur, name) = ""
        return Toast("That name is taken or empty", "error")
    RefreshRemap()
}
RemapProfileDelete() {
    global remap
    cur := remap.profile
    if Dialog("Delete the remap profile '" cur "'? Saves linked to it are unlinked.", "Delete profile", ["Delete", "Cancel"]) != "Delete"
        return
    remap.deleteProfile(cur), RefreshRemap()
}
RemapContext(gui, ctrl, *) {
    global remapTileAt, saveRowAt
    if ctrl && saveRowAt.Has(ctrl.Hwnd)
        return SaveContext(saveRowAt[ctrl.Hwnd])
    if ctrl && remapTileAt.Has(ctrl.Hwnd) && (t := remapTileAt[ctrl.Hwnd]).qc
        RemapTileQc(t.group, t.index)
}
; right-click a save row (the user, 2026-11-01): Load, Favourite, Ignore (the row's eye: out of the list
; and of -l's guesses, still loadable by its exact name or with Show ignored), Show in folder. A save
; of a series (an expanded row) ignores / stars the whole series, as its eye and star do.
SaveContext(i) {
    global saveFiles, saveOffset, saveSel, loader, remap
    idx := saveOffset + i
    if idx > saveFiles.Length
        return
    f := saveFiles[idx], saveSel := f.id, RenderSaves(), ShowSelectedMessage()
    m := Menu()
    m.Add("Load", (*) => SaveRowClick(i, "load"))
    m.Default := "Load"
    m.Add()
    series := f.kind != "file" ? " (the series)" : ""
    m.Add((f.pinned || (f.kind = "child" && SaveKeyPinned(f.key)) ? "Remove from favourites" : "Favourite") series,
        (*) => (loader.pinToggle(Map("name", f.key)), RefreshFiles()))
    m.Add((f.hidden ? "Stop ignoring" : "Ignore") series, (*) => (loader.hideToggle(Map("name", f.key)), RefreshFiles()))
    ; its Remap profile: loading it switches to it (a series: all of it)
    pm := Menu(), cur := loader.profileFor(f.name)
    pm.Add("None (keep the one in use)", (*) => (loader.setProfileFor(f.name, ""), RefreshFiles(false)))
    if cur = ""
        pm.Check("None (keep the one in use)")
    for p in remap.profiles() {
        pm.Add(p, ((pn, *) => (loader.setProfileFor(f.name, pn), RefreshFiles(false))).Bind(p))
        if p = cur
            pm.Check(p)
    }
    m.Add("Remap profile" (cur != "" ? ": " cur : "") series, pm)
    ; a series' older saves to the Archive folder (the user's ask, 2026-11-16)
    if f.kind != "file" {
        am := Menu(), opts := 0
        for keep in [1, 3, 5, 10]
            if (cnt := loader.archiveCount(f.key, keep)) > 0
                am.Add("Keep the newest " keep "  (moves " cnt ")", ((k, *) => ArchiveSeries(f.key, k)).Bind(keep)), opts++
        if opts
            m.Add("Archive older saves", am)
    }
    m.Add()
    m.Add("Show in folder", (*) => Run('explorer.exe /select,"' loader.folder "\" f.name '"'))
    m.Show()
}
; asks, then moves all but the newest `keep` saves of a series to <save folder>\Archive
ArchiveSeries(key, keep) {
    global loader, mainGui
    if !(n := loader.archiveCount(key, keep))
        return
    label := RegExReplace(key, "#\*$")
    if MsgBox("Move the " n " older " label " saves to the Archive folder?`n`n" loader.folder "\" LoaderEngine.ARCHIVE
            "`n`nThey leave the list and -l; the newest " keep " stay. Nothing is deleted.",
            "TW Companion", "OKCancel 0x40000 Owner" mainGui.Hwnd) != "OK"
        return
    r := loader.archiveSeries(key, keep)
    Toast(r.moved = n ? "Archived " n " " label " saves" : "Archived " r.moved " of " n " " label " saves (see the log)", r.moved = n ? "ok" : "error")
    RefreshFiles()
}
; the save list follows the folder (the user's ask, 2026-11-16): a save written, added or removed
; shows while the Loader page is open (the page lists them again whenever it's opened anyway)
LoaderWatch() {
    global loader, currentPage, mainGui
    if loader.folderChanged() && currentPage = "loader" && DllCall("IsWindowVisible", "ptr", mainGui.Hwnd)
        RefreshFiles()
}
SaveKeyPinned(key) {
    global loader
    for n in loader.pinned()
        if n == key
            return true
    return false
}
RemapTileClick(group, index, *) {
    global remapSel := { group: group, index: index }
    RemapCapture()
}
RemapCapture() {
    global remap, remapSel
    RefreshRemap(true)
    r := remap.capture()
    if r.key {
        res := remap.setKey(Map("group", remapSel.group, "index", remapSel.index, "key", r.key))
        if res.msg
            Toast(res.msg, res.ok ? "" : "error")
    }
    RefreshRemap()
}
RemapClear() {
    global remap, remapSel
    remap.setKey(Map("group", remapSel.group, "index", remapSel.index, "key", "-"))
    RefreshRemap()
}
; Quickcast Setup window, in the .modal style of Dialog: the status for the
; running game, the three in-game steps, hold to repeat, and the buttons
; ver: "hook" (the game hook: 1.28f, injected, no setup) or "screen" (1.28f and Reforged, set
; up per window size); default: the hook in a 1.28f game, else the screen
QuickcastSettings(ver := "") {
    global C, mainGui, quickcast, gameModule, UI_FONT, wc3Ver, remap
    static g := 0
    if g
        try g.Destroy()
    if ver = ""
        ver := Wc3RunningVer() = "128" ? "hook" : "screen"
    mod128 := ver = "hook", s := quickcast.get(mod128 ? "hook" : "screen"), w := 460, x := 26, tw := w - 52
    g := Gui("-Caption +ToolWindow +AlwaysOnTop +Owner" mainGui.Hwnd)
    MakeScalable(g, "popup")
    g.MarginX := 0, g.MarginY := 0
    card := DialogCard(g, w)
    t := g.AddText("x" x " y22 w" tw " h28 +Background" C.card " c" C.text, mod128 ? "Quickcast · Game hook" : "Quickcast · Screen")
    t.SetFont("s13 w700 q4", "Cinzel")
    where := WC3WindowName(s.window)
    ok := mod128 ? gameModule.qcReady() : s.calibrated
    status := mod128 ? gameModule.qcStatusText()
        : !s.window ? "Start Warcraft III to set it up"
        : s.calibrated ? "Set up for " where
        : "Not set up for " where " yet"
    st := g.AddText("x" x " y56 w" tw " h20 +Background" C.card " c" (ok ? C.accent : C.muted), (ok ? "✓  " : "") status)
    UISetFont(st, "s10 w600")
    intro := mod128 ? "1.28f only. The companion's game module is injected into Warcraft III and asks the game "
        . "itself when it waits for a target: the moment it does, it clicks at the cursor, so a cooldown "
        . "or missing mana never clicks a unit. No setup. Which keys quickcast: QC on their slot. "
        . "On, it switches Screen quickcast off: one at a time."
        : "1.28f and Reforged. Nothing is injected: it reads the command card on the screen to see when "
        . "the game waits for a target, then clicks at the cursor. Set it up once per window size. "
        . "On, it switches the game hook off: one at a time."
    it := g.AddText("x" x " y82 w" tw " +Background" C.card " c" C.dim, intro)
    UISetFont(it, "s9")
    y := 82 + TextHeight(it, intro, tw) + 18
    it.Move(, , , y - 100)
    if mod128
        y -= 4
    else {

        ; the three steps, as on screen during the setup (Reforged only)
        hd := g.AddText("x" x " y" y " w" tw " h18 +Background" C.card " c" C.muted, "SETUP IN GAME")
        UISetFont(hd, "s8 w600")
        y += 26
        for i, step in QuickcastEngine.STEPS {
            n := g.AddText("x" x " y" y " w20 h20 Center 0x200 +Background" C.navOn " c" C.accent, i)
            UISetFont(n, "s8 w700"), Box.Round(n, 20, 20, 10)
            l := g.AddText("x" (x + 32) " y" (y + 1) " w" (tw - 32) " +Background" C.card " c" C.text, step)
            UISetFont(l, "s9")
            lh := Max(20, TextHeight(l, step, tw - 32)), l.Move(, , , lh)
            y += lh + 10
    }
    nt := g.AddText("x" (x + 32) " y" y " w" (tw - 32) " h18 +Background" C.card " c" C.dim, "Once per window size. Esc cancels.")
    UISetFont(nt, "s8")
    y += 30
    }
    g.AddText("x" x " y" y " w" tw " h1 +Background" C.border)     ; divider
    y += 16

    g.SetFont("s10", UI_FONT)
    g.AddText("x" x " y" (y + 2) " w" (tw - 64) " h20 +Background" C.card " c" C.text, "Hold the key to repeat")
    rep := MkToggle(g, x + tw - 56, y - 1, s.repeat, (on) => quickcast.set("repeat", on ? 1 : 0))
    g.SetFont("s10", UI_FONT)
    y += 30
    ; a tap isn't a hold: while mashing keys each is down 80-150 ms, and repeating at once cast them twice
    g.AddText("x" (x + 22) " y" (y + 2) " w204 h20 +Background" C.card " c" C.muted, "once held for")
    hv := g.AddEdit("x" (x + 230) " y" y " w48 h22 Number Center +Background" C.well " c" C.text, s.holdDelay)
    g.AddText("x" (x + 284) " y" (y + 2) " w30 h20 +Background" C.card " c" C.muted, "ms")
    hv.OnEvent("Change", (src, *) => (src.Value != "" && quickcast.set(mod128 ? "hookHoldDelay" : "holdDelay", Max(0, Min(1000, src.Value + 0)))))
    y += 30
    g.AddText("x" (x + 22) " y" (y + 2) " w204 h20 +Background" C.card " c" C.muted, "then every")
    iv := g.AddEdit("x" (x + 230) " y" y " w48 h22 Number Center +Background" C.well " c" C.text, s.interval)
    ms := g.AddText("x" (x + 284) " y" (y + 2) " w30 h20 +Background" C.card " c" C.text, "ms")
    iv.OnEvent("Change", (src, *) => (src.Value != "" && quickcast.set(mod128 ? "hookInterval" : "interval", Max(15, Min(1000, src.Value + 0)))))
    y += 30
    ; after a cast it waits longer, so the reticle doesn't reopen while the hero gets there
    gl := g.AddText("x" (x + 22) " y" (y + 2) " w204 h20 +Background" C.card " c" C.muted, "and after a cast, wait")
    gv := g.AddEdit("x" (x + 230) " y" y " w48 h22 Number Center +Background" C.well " c" C.text, s.castGap)
    g.AddText("x" (x + 284) " y" (y + 2) " w30 h20 +Background" C.card " c" C.muted, "ms")
    gv.OnEvent("Change", (src, *) => (src.Value != "" && quickcast.set(mod128 ? "hookCastGap" : "castGap", Max(0, Min(3000, src.Value + 0)))))
    y += 44
    if mod128 {
        ; sub menus (the Paladin's): a key per card slot while one is open (RemapEngine.subKeys), as WFE's "SA" keys
        g.AddText("x" x " y" (y - 12) " w" tw " h1 +Background" C.border)
        y += 4
        sd := g.AddText("x" x " y" y " w" tw " h18 +Background" C.card " c" C.muted, "SUB MENUS")
        UISetFont(sd, "s8 w600")
        y += 24
        g.AddText("x" x " y" (y + 2) " w" (tw - 64) " h20 +Background" C.card " c" C.text, "Quickcast in sub menus")
        subBoxes := []
        subCb := MkToggle(g, x + tw - 56, y - 1, remap.subOn(), (on) => (remap.setSub(0, on), SubBoxesOn(subBoxes, on)))
        g.SetFont("s10", UI_FONT)
        y += 28
        subTxt := "A skill that opens a sub menu (the Paladin's) puts its buttons where the card's were. "
            . "While one is open, these keys quickcast its slots, laid out as the card. Empty: the game's key."
        sd := g.AddText("x" x " y" y " w" tw " +Background" C.card " c" C.dim, subTxt)
        UISetFont(sd, "s9")
        sh := TextHeight(sd, subTxt, tw), sd.Move(, , , sh)
        y += sh + 10
        for i, sk in remap.subKeys() {
            se := g.AddEdit("x" (x + Mod(i - 1, 4) * 56) " y" (y + (i - 1) // 4 * 30) " w48 h24 Center Uppercase Limit12 +Background" C.well " c" C.text, sk)
            ; not a key (yet): dimmed and not saved; leaving the box shows what is
            se.OnEvent("Change", ((n, src, *) => (src.Opt("+c" (remap.setSub(n, src.Value) ? C.text : C.dim)), 0)).Bind(i))
            se.OnEvent("LoseFocus", ((n, src, *) => (src.Opt("+c" C.text), src.Value := remap.subKeys()[n])).Bind(i))
            se.Enabled := ToggleOn(subCb)
            subBoxes.Push(se)
        }
        y += 3 * 30 + 16
    }
    close := g.AddText("x" (w - x - 104) " y" y " w104 h34 Center 0x200 +Background" C.chip " c" C.text, "Close")
    btns := [close]
    if !mod128 {
        setup := g.AddText("x" (w - x - 104 - 8 - 150) " y" y " w150 h34 Center 0x200 +Background" C.accent " c" C.onAccent, s.calibrated ? "Set up again" : "Set up in game")
        setup.OnEvent("Click", (*) => (g.Destroy(), WinExist(WarcraftIII) && HideMainWindow(), quickcast.calibrateStart(QuickcastSetupDone)))
        btns.Push(setup)
    }
    for b in btns
        UISetFont(b, "s9 w600"), b.GetPos(, , &bw, &bh), Box.Round(b, bw, bh, 4)
    close.OnEvent("Click", (*) => (g.Destroy(), RefreshRemap()))      ; opened from the Remap page (RefreshWc3 here drew the WC3 cards over it)
    h := y + 34 + 24
    card.Move(, , , h - 2)
    g.OnEvent("Escape", (*) => g.Destroy())
    DialogStyle(g)
    WinGetPos(&ox, &oy, &ow, &oh, mainGui)
    g.Show("x" Round(ox + (ow - w * UiK(g)) / 2) " y" Round(oy + (oh - h * UiK(g)) / 2) " w" w " h" h)
    DialogRepaint(g)
    return g
}
SubBoxesOn(ctls, on) {
    for b in ctls
        b.Enabled := on
}
; A dialog's look: the window itself in the card colour, and a 1px frame drawn as four
; thin lines once its height is known (card.Move(, , , h - 2), as the dialogs call it).
; Not one card-sized control under the others: overlapping siblings repaint in no set
; order, and the dialogs tore as they opened.
class DialogCard {
    __New(g, w) {
        global C
        this.g := g, this.w := w, g.BackColor := C.card
    }
    Move(x := "", y := "", ww := "", hh := "") {
        global C
        h := hh + 2, w := this.w
        for r in [[0, 0, w, 1], [0, h - 1, w, 1], [0, 0, 1, h], [w - 1, 0, 1, h]]
            this.g.AddText("x" r[1] " y" r[2] " w" r[3] " h" r[4] " +Background" C.frame)
    }
}
; once shown: no dotted focus box (WM_CHANGEUISTATE: UIS_SET UISF_HIDEFOCUS), then the whole
; window and its controls painted again at once (RDW_INVALIDATE | ERASE | ALLCHILDREN | UPDATENOW)
DialogRepaint(g) {
    SendMessage(0x127, 0x10001, 0, g)
    DllCall("RedrawWindow", "ptr", g.Hwnd, "ptr", 0, "ptr", 0, "uint", 0x1 | 0x4 | 0x80 | 0x100)
}
; before it shows: a dialog's text boxes in the pages' look (StyleControl's): no native border
; (white on the dark card), a --bg2 box with a --border2 edge behind, the text centred in it
DialogStyle(g) {
    global C
    edits := []
    for hw, ctl in g
        if ctl.Type = "Edit"
            edits.Push(ctl)
    for e in edits {
        e.Opt("-E0x200 -Border")
        DllCall("SetWindowPos", "ptr", e.Hwnd, "ptr", 0, "int", 0, "int", 0, "int", 0, "int", 0, "uint", 0x37)   ; FRAMECHANGED
        e.GetPos(&ex, &ey, &ew, &eh)
        ; at the bottom of the z-order, the fill first: the edge goes under it; WS_CLIPSIBLINGS, or
        ; they paint over the box above them (siblings repaint in no set order)
        for part in [[ex + 1, ey + 1, ew - 2, eh - 2, C.well, 3], [ex, ey, ew, eh, C.frame, 4]] {
            bx := g.AddText("x" part[1] " y" part[2] " w" part[3] " h" part[4] " +0x4000000 +Background" part[5])
            DllCall("SetWindowPos", "ptr", bx.Hwnd, "ptr", 1, "int", 0, "int", 0, "int", 0, "int", 0, "uint", 0x13)   ; HWND_BOTTOM
            Box.Round(bx, part[3], part[4], part[6])
        }
        e.Move(ex + 2, ey + (eh - 20) // 2, ew - 4, 20)              ; 2 in: the 1px edge stays whole at any scale
        if !(ControlGetStyle(e) & 0x1)                                  ; not ES_CENTER: the pages' padding
            SendMessage(0xD3, 3, 6 | (6 << 16), e)                      ; EM_SETMARGINS
    }
}
; the in-game setup ended: its toast already said how it went
QuickcastSetupDone(ok, msg) {
}
RemapToggleQc() {
    global remap, remapSel
    s := RemapSlot(remapSel.group, remapSel.index)
    if !s || !s.qcAllowed
        return
    remap.setQc(Map("group", s.group, "index", s.index, "value", s.qc ? 0 : 1))
    RefreshRemap()
}

; ============================================================================
;  Host page
; ============================================================================
; Host page: the bots as a card list like the Loader's saves (name, trigger,
; extra commands; ✕ on ones you added), the selected bot's settings and the
; game name under it, and the host buttons. The rows are a fixed pool of
; controls re-filled as you scroll.
BuildHostPage() {
    global
    hostHelpBtn := MkButton("?", 40, 160, 30, 28, C.chip, C.muted, (*) => ShowPopover("host"))
    AddToPage("host", hostHelpBtn)
    lbl(id, text) {
        hostLbls[id] := mainGui.AddText("x40 y160 w330 h18 +Background" C.panel " c" C.muted, text)
        AddToPage("host", hostLbls[id])
    }
    field(id, cue := "") {
        e := mainGui.AddEdit("x40 y160 w100 h28 +Background" C.well " c" C.text, "")
        UISetFont(e, "s10")
        if cue
            SendMessage(0x1501, 1, StrPtr(cue), e)            ; EM_SETCUEBANNER
        e.OnEvent("Change", HostFieldChanged.Bind(id))
        hostEdits[id] := e
        AddToPage("host", e)
    }
    lbl("trigger", "Trigger"), field("trigger")
    lbl("gameName", "Game name"), field("gameName")
    hostIncBtn := MkButton("+1", 40, 160, 40, 28, C.chip, C.accent, (*) => HostInc())
    lbl("newBot", "Add a bot"), field("newBot", "bot name")
    hostAddBtn := MkButton("Add", 40, 160, 54, 28, C.chip, C.accent, (*) => HostAddBot())
    lbl("exBefore", "Extra command before host"), field("exBefore", "optional")
    lbl("exAfter", "Extra command after host"), field("exAfter", "optional")
    hostPrivBtn := MkButton("HOST PRIVATE LOBBY", 40, 160, 330, 36, C.accent, C.onAccent, (*) => host.doHost(1))
    hostPubBtn := MkButton("HOST PUBLIC LOBBY", 40, 160, 330, 36, C.chip, C.accent, (*) => host.doHost(0))
    hostNote := mainGui.AddText("x40 y160 w680 h18 +Background" C.panel " c" C.dim,
        "From the game's chat:  -h <bot> <game>  private,  -hp  public,  -h  alone: the selected bot and game.")
    UISetFont(hostNote, "s9")
    AddToPage("host", hostIncBtn, hostAddBtn, hostPrivBtn, hostPubBtn, hostNote)
    AddPopover("host", hostHelpBtn, [
        ["Host from Warcraft III chat", ""],
        ["-h lee sey", "private lobby on leebot named sey (the bot by name: exact, starts with, or contains)"],
        ["-hp lee sey", "the same, public"],
        ["-h sey", "the selected bot, lobby sey (a word that isn't a bot is the game name)"],
        ["-h  /  -hp", "the selected bot and the last game name"],
        ["Sent", "/w <bot> <trigger>priv <game>, then  Game Name: <game>. Extra commands go to the bot just before / after."],
        ["", "Also -host and -hostpub. Host commands are never sent to chat. Each bot keeps its own trigger and extras; changes save as you type."]])
}
; window coordinates; runs before StyleControl boxes them
LayoutHost() {
    global
    local R := TB_R, y := CY + HOST_ROWS * HOST_ROW_H + 2 + 16
    hostHelpBtn.Move(R - 30, TB_Y, 30, 28)
    hostLbls["trigger"].Move(CX, y), hostLbls["gameName"].Move(CX + 116, y), hostLbls["newBot"].Move(CX + 412, y)
    hostEdits["trigger"].Move(CX, y + 20, 100, 28)
    hostEdits["gameName"].Move(CX + 116, y + 20, 230, 28)
    hostIncBtn.Move(CX + 352, y + 20, 40, 28)
    hostEdits["newBot"].Move(CX + 412, y + 20, 208, 28)
    hostAddBtn.Move(CX + 626, y + 20, 54, 28)
    y += 60
    hostLbls["exBefore"].Move(CX, y), hostLbls["exAfter"].Move(CX + 350, y)
    hostEdits["exBefore"].Move(CX, y + 20, 330, 28)
    hostEdits["exAfter"].Move(CX + 350, y + 20, 330, 28)
    y += 62
    hostPrivBtn.Move(CX, y, 330, 36), hostPubBtn.Move(CX + 350, y, 330, 36)
    hostNote.Move(CX, y + 44)
}
BuildHostList() {
    global
    local x := CX, y := CY, w := 680, h := HOST_ROWS * HOST_ROW_H + 2
    hostCard := Box("host", x, y, w, h, C.card, C.border, 6)
    ; made before the rows so they draw over them
    hostBar := mainGui.AddText("x" (x + 1) " y" y " w3 h" (HOST_ROW_H - 1) " +Background" C.accent)
    hostThumb := mainGui.AddText("x" (x + w - 6) " y" (y + 4) " w3 h20 +Background" C.frame)
    AddToPage("host", hostBar, hostThumb)
    ; columns: padding | bot | what's its own (a trigger other than the usual, extra commands) | remove (to the
    ; card's edge: the selected row's colour ran short of it)
    local cols := [["pad", 4, 12], ["name", 16, 200], ["extra", 216, 420], ["del", 636, w - 637]]
    loop HOST_ROWS {
        local i := A_Index, ry := y + 1 + (i - 1) * HOST_ROW_H, row := { idx: i }
        for col in cols {
            local t := mainGui.AddText("x" (x + col[2]) " y" ry " w" col[3] " h" (HOST_ROW_H - 1)
                " 0x200 +Background" C.card (col[1] = "del" ? " Center" : ""), "")
            if col[1] = "del" {
                t.SetFont("s8", ICON_FONT)
                t.OnEvent("Click", HostRowDelete.Bind(i))
            } else {
                UISetFont(t, col[1] = "name" ? "s10 w600" : "s9")
                t.OnEvent("Click", HostRowClick.Bind(i))
            }
            row.%col[1]% := t
            AddToPage("host", t)
        }
        row.sep := mainGui.AddText("x" (x + 1) " y" (ry + HOST_ROW_H - 1) " w" (w - 2) " h1 +Background" C.border)
        AddToPage("host", row.sep)
        hostRows.Push(row)
    }
    OnMessage(0x20A, HostListWheel)
}

RefreshHost() {
    global host, hostEdits
    hostEdits["gameName"].Value := host.gameName
    ShowHostBot()
    RenderHost()
}
; the selected bot's own trigger and extra commands in the fields
ShowHostBot() {
    global host, hostEdits, hostLbls
    bot := host.selected
    ; the fields are the selected bot's own: their labels say whose
    SetIf(hostLbls["trigger"], "Trigger" (bot != "" ? " · " bot : ""))
    SetIf(hostLbls["exBefore"], "Command before hosting" (bot != "" ? " · " bot : ""))
    SetIf(hostLbls["exAfter"], "Command after hosting" (bot != "" ? " · " bot : ""))
    for id in ["trigger", "exBefore", "exAfter"]
        if hostEdits[id].Value != (v := host.field(bot, id))
            hostEdits[id].Value := v
}
RenderHost() {
    global
    Freeze()
    try RenderHostRows()
    HostButtonsText()
    Thaw()
}
; the host buttons say what they'll do: "HOST PRIVATE  ·  sey on leebot" (the plain label with no game name)
HostButtonsText() {
    global host, hostEdits, hostPrivBtn, hostPubBtn
    game := Trim(hostEdits["gameName"].Value), bot := host.selected
    if StrLen(game) > 18
        game := SubStr(game, 1, 17) "…"
    for b in [[hostPrivBtn, "PRIVATE"], [hostPubBtn, "PUBLIC"]]
        SetIf(b[1], game = "" || bot = "" ? "HOST " b[2] " LOBBY" : "HOST " b[2] "  ·  " game " on " bot)
}
RenderHostRows() {
    global
    local bots := host.bots(), cur := host.selected
    hostOffset := Max(0, Min(hostOffset, bots.Length - HOST_ROWS))
    hostBar.Visible := false
    for row in hostRows {
        local idx := hostOffset + row.idx, has := idx <= bots.Length
        for k in ["pad", "name", "extra", "del", "sep"]
            row.%k%.Visible := has
        if !has
            continue
        local b := bots[idx], on := b = cur, bg := on ? C.navOn : C.card
        local ex := [], before := host.field(b, "exBefore"), after := host.field(b, "exAfter"), trig := host.field(b, "trigger")
        if trig != Ini(host.section, "trigger", "!")           ; (the usual one isn't repeated on every row)
            ex.Push("trigger " trig)
        if before != ""
            ex.Push("before: " before)
        if after != ""
            ex.Push("after: " after)
        row.name.Text := b
        row.extra.Text := Join("   ·   ", ex*)
        row.del.Text := host.isKnown(b) ? "" : Chr(0xE711)          ; ✕ on bots you added
        row.pad.Opt("+Background" bg)
        row.name.Opt("+Background" bg " +c" (on ? C.accent : C.text))
        row.extra.Opt("+Background" bg " +c" C.muted)
        row.del.Opt("+Background" bg " +c" C.dim)
        if on {
            row.name.GetPos(, &ry)
            hostBar.Move(, ry), hostBar.Visible := true
        }
    }
    local over := bots.Length > HOST_ROWS
    hostThumb.Visible := over
    if over {
        local trackH := hostCard.h - 8, th := Max(18, trackH * HOST_ROWS // bots.Length)
        hostThumb.Move(, hostCard.y + 4 + (trackH - th) * hostOffset // (bots.Length - HOST_ROWS), , th)
    }
}
HostRowClick(i, *) {
    global host, hostOffset
    bots := host.bots(), idx := hostOffset + i
    if idx > bots.Length
        return
    host.select(bots[idx])
    ShowHostBot()
    RenderHost()
}
HostRowDelete(i, *) {
    global host, hostOffset
    bots := host.bots(), idx := hostOffset + i
    if idx > bots.Length || host.isKnown(bots[idx])
        return
    host.removeBot(bots[idx])
    ShowHostBot()
    RenderHost()
}
HostAddBot() {
    global host, hostEdits, hostOffset, HOST_ROWS
    if (b := host.addBot(hostEdits["newBot"].Value)) = ""
        return
    hostEdits["newBot"].Value := ""
    host.select(b)
    hostOffset := Max(0, host.bots().Length - HOST_ROWS)
    ShowHostBot()
    RenderHost()
}
HostFieldChanged(id, ctrl, *) {
    global host
    v := Trim(ctrl.Value)
    if id = "gameName"
        SetIni(v, host.section, "gameName"), HostButtonsText()
    else if id != "newBot" {
        host.setField(host.selected, id, v)
        RenderHost()
    }
}
HostInc() {
    global host, hostEdits
    v := host.increment(hostEdits["gameName"].Value)
    hostEdits["gameName"].Value := v
    SetIni(v, host.section, "gameName"), HostButtonsText()
}
HostListWheel(wParam, lParam, msg, hwnd) {
    global
    if currentPage != "host" || !WinActive("ahk_id " mainGui.Hwnd)
        return
    local mx := lParam << 48 >> 48, my := lParam << 32 >> 48
    WinGetClientPos(&wx, &wy, , , mainGui)
    mx := (mx - wx) / UiK(mainGui), my := (my - wy) / UiK(mainGui)
    local c := hostCard
    if mx < c.x || mx > c.x + c.w || my < c.y || my > c.y + c.h
        return
    hostOffset += (wParam << 32 >> 48) > 0 ? -1 : 1
    RenderHost()
    return 0
}

; ============================================================================
;  Settings page
; ============================================================================
BuildSettingsPage() {
    global
    ; cards, as the WC3 page's (the user, 2026-10-31: "clean up the design"): Keys and Loading side by side,
    ; Folders under them, then updates and Reset
    local x := 40, y := 160, cw := 682, half := (cw - 12) // 2, rx := x + half + 12, pad := 14
    lbl(t, xx, yy, w, col := "") {
        local ctl := mainGui.AddText("x" xx " y" yy " w" w " h20 0x200 +Background" C.card " c" (col = "" ? C.text : col), t)
        UISetFont(ctl, "s9")
        AddToPage("settings", ctl)
        return ctl
    }
    head(t, xx, yy) {
        local ctl := mainGui.AddText("x" xx " y" yy " w200 h16 +Background" C.card " c" C.muted, t)
        UISetFont(ctl, "s8 w600")
        AddToPage("settings", ctl)
    }
    ; -- Keys ------------------------------------------------------------------------------
    Box("settings", x, y, half, 138, C.card, C.border, 6)
    head("KEYS", x + pad, y + 12)
    lbl("Open / hide TW Companion", x + pad, y + 38, 180)
    setShowKeyBtn := MkButton("", x + half - pad - 130, y + 35, 130, 26, C.chip, C.text, (*) => SettingsShowKey())
    lbl("Overlay (show / hide)", x + pad, y + 72, 180)
    setOvKeyBtn := MkButton("", x + half - pad - 130, y + 69, 130, 26, C.chip, C.text, (*) => (OverlayCapture("hotkey", setOvKeyBtn), RefreshSettings()))
    lbl("Hide the window on start", x + pad, y + 106, 180)
    local tg := MkToggle(mainGui, x + half - pad - 56, y + 103, 0, SettingToggle.Bind("hideOnStart"))
    setChecks["hideOnStart"] := tg
    AddToPage("settings", setShowKeyBtn, setOvKeyBtn, tg)
    ; -- Loading ---------------------------------------------------------------------------
    Box("settings", rx, y, half, 138, C.card, C.border, 6)
    head("LOADING", rx + pad, y + 12)
    lbl("Delay between codes", rx + pad, y + 38, 180)
    loadDelayEdit := mainGui.AddEdit("x" (rx + half - pad - 110) " y" (y + 36) " w80 h24 Number Right +Background" C.chip " c" C.text, "200")
    lbl("ms", rx + half - pad - 24, y + 38, 24, C.dim)
    lbl("Delay after a load", rx + pad, y + 72, 180)
    postDelayEdit := mainGui.AddEdit("x" (rx + half - pad - 110) " y" (y + 70) " w80 h24 Number Right +Background" C.chip " c" C.text, "1000")
    lbl("ms", rx + half - pad - 24, y + 72, 24, C.dim)
    local ln := mainGui.AddText("x" (rx + pad) " y" (y + 104) " w" (half - 2 * pad) " h28 +Background" C.card " c" C.dim,
        "The bag is summoned back after each load, and -convert sent before it.")
    UISetFont(ln, "s8")
    loadDelayEdit.OnEvent("Change", (*) => settings.set(Map("key", "loadDelay", "value", loadDelayEdit.Value + 0)))
    postDelayEdit.OnEvent("Change", (*) => settings.set(Map("key", "postLoadDelay", "value", postDelayEdit.Value + 0)))
    AddToPage("settings", loadDelayEdit, postDelayEdit, ln)
    ; -- Folders ---------------------------------------------------------------------------
    local fy := y + 138 + 12, fw := cw - 2 * pad - 3 * 84 - 3 * 6
    Box("settings", x, fy, cw, 150, C.card, C.border, 6)
    head("FOLDERS", x + pad, fy + 12)
    lbl("TWRPG folder", x + pad, fy + 34, 120)
    folderLabel := lbl("", x + pad + 124, fy + 34, cw - 2 * pad - 124, C.dim)
    folderEdit := mainGui.AddEdit("x" (x + pad) " y" (fy + 56) " w" fw " h24 ReadOnly +Background" C.chip " c" C.text, "")
    local bx := x + pad + fw + 6
    local setBtn := MkButton("Change", bx, fy + 55, 84, 26, C.chip, C.text, (*) => (loader.setFolder(Map()), RefreshSettings()))
    local openBtn := MkButton("Open", bx + 90, fy + 55, 84, 26, C.chip, C.text, (*) => loader.openFolder(Map()))
    local autoBtn := MkButton("Auto-detect", bx + 180, fy + 55, 84, 26, C.chip, C.text, (*) => (loader.autoFolder(Map()), RefreshSettings()))
    lbl("W3L", x + pad, fy + 90, 40)
    w3lLabel := lbl("", x + pad + 44, fy + 90, bx - 82 - (x + pad + 44), C.dim)
    ; the arguments W3L starts the game with (WFE's Launch Arguments), saved as you type
    lbl("Arguments", bx - 76, fy + 90, 70)
    w3lArgsEdit := mainGui.AddEdit("x" bx " y" (fy + 86) " w264 h22 +Background" C.chip " c" C.text, "")
    SendMessage(0x1501, 1, StrPtr("e.g. -window  -nativefullscr  -opengl"), w3lArgsEdit)      ; EM_SETCUEBANNER
    w3lArgsEdit.OnEvent("Change", (ed, *) => bnetLogin.setW3lArgs(ed.Value))
    w3lEdit := mainGui.AddEdit("x" (x + pad) " y" (fy + 112) " w" fw " h24 ReadOnly +Background" C.chip " c" C.text, "")
    local w3lSet := MkButton("Change", bx, fy + 111, 84, 26, C.chip, C.text, (*) => (bnetLogin.pickW3l(), RefreshSettings()))
    local w3lAutoBtn := MkButton("Auto-detect", bx + 180, fy + 111, 84, 26, C.chip, C.text, (*) => (bnetLogin.autoW3l() || Toast("No w3l.exe in the game's folders: pick it with Change"), RefreshSettings()))
    AddToPage("settings", folderEdit, setBtn, openBtn, autoBtn, w3lEdit, w3lSet, w3lAutoBtn, w3lArgsEdit)
    ; -- updates, and Reset ------------------------------------------------------------------
    local uy := fy + 150 + 14
    local resetBtn := MkButton("Reset all settings", x, uy, 150, 28, C.chip, C.muted, (*) => ResetAll())
    updLabel := mainGui.AddText("x" (x + 166) " y" (uy + 4) " w" (cw - 166 - 170 - 160) " h20 Right +Background" C.panel " c" C.muted, "")
    UISetFont(updLabel, "s9")
    ; the update channel: stable for everyone, beta only when opted in (the user, 2026-11-26)
    local betaLbl := mainGui.AddText("x" (x + cw - 160 - 154) " y" (uy + 4) " w88 h20 Right +Background" C.panel " c" C.muted, "Beta updates")
    UISetFont(betaLbl, "s9")
    local betaTgl := MkToggle(mainGui, x + cw - 160 - 62, uy + 2, selfUpdate.channel = "beta", (on) => BetaChannel(on))
    updBtn := MkButton("Check for updates", x + cw - 160, uy, 160, 28, C.chip, C.text, (*) => UpdateButton())
    AddToPage("settings", resetBtn, updLabel, betaLbl, betaTgl, updBtn)
}
; the key that opens / hides the companion: [Settings] showKey (F8 by default; the user, 2026-10-31: it was fixed)
ShowKey() => Ini("Settings", "showKey", "F8")
ApplyShowKey() {
    static current := ""
    if current != ""
        try Hotkey(current, "Off")
    current := ""
    if (k := ShowKey()) = ""
        return
    hk := RegExMatch(k, "[\^!+#]") ? "$" k : "$*" k          ; (a plain key: with any modifiers, as F8 always was)
    try {
        Hotkey(hk, (*) => ShowHideMain(), "On")
        current := hk
    } catch as e
        DebugLog("settings: the open / hide key " k " couldn't be set: " e.Message)
}
SettingsShowKey() {
    global setShowKeyBtn, remap
    setShowKeyBtn.Text := "press keys… (Esc = none)"
    combo := RegExReplace(KeyWaitCombo(), "[<>]")
    if combo != "" {
        k := combo = "Escape" ? "" : combo
        if k != "" && Norm(k) != Norm(ShowKey()) && (why := remap.reserved(k)) != ""
            Toast(ReadableHotkey(k) " is already " why, "error")
        else
            SetIni(k, "Settings", "showKey"), ApplyShowKey()
    }
    RefreshSettings()
}
RefreshSettings() {
    global settings, setChecks, loadDelayEdit, postDelayEdit, folderEdit, folderLabel, setOvKeyBtn, setShowKeyBtn, loader, w3lEdit, w3lArgsEdit, w3lLabel, bnetLogin, webOverlay
    s := settings.get()
    for key, tg in setChecks
        SetToggle(tg, s.HasProp(key) ? s.%key% : 0)
    loadDelayEdit.Value := s.loadDelay
    postDelayEdit.Value := s.postLoadDelay
    cfg := loader.config(Map())
    SetIf(setOvKeyBtn, (hk := webOverlay.get().hotkey) ? ReadableHotkey(hk) : "none")
    SetIf(setShowKeyBtn, (sk := ShowKey()) != "" ? ReadableHotkey(sk) : "none")
    folderEdit.Value := cfg.folder
    folderLabel.Text := !cfg.found ? "not found: pick it with Change" : cfg.auto ? "found automatically" : "chosen by you"
    w3lEdit.Value := bnetLogin.w3lPath
    if w3lArgsEdit.Value != bnetLogin.w3lArgs
        w3lArgsEdit.Value := bnetLogin.w3lArgs
    w3lLabel.Text := "launcher  ·  " bnetLogin.w3lStatus()
    RefreshUpdateLabel()
}
SettingToggle(key, on) => settings.set(Map("key", key, "value", on ? 1 : 0))
ResetAll() {
    if Dialog("This clears every setting, macro, remap and favourite, then restarts the companion.", "Reset settings", ["Reset", "Cancel"]) = "Reset"
        settings.reset(Map())
}

; ============================================================================
;  Overlay page - the TWRPG site over the game (ui\OverlayPanel.ahk)
; ============================================================================
BuildOverlayPage() {
    global
    lbl(text, x, y, w) {
        t := mainGui.AddText("x" x " y" y " w" w " h20 0x200 +Background" C.panel " c" C.muted, text)
        AddToPage("overlay", t)
        return t
    }
    num(key, x, y) {
        e := mainGui.AddEdit("x" x " y" y " w60 h24 Number +Background" C.well " c" C.text, "")
        UISetFont(e, "s10")
        e.OnEvent("Change", (c, *) => (c.Value != "" && webOverlay.set(key, c.Value + 0)))
        AddToPage("overlay", e)
        return e
    }
    lbl("Show / hide", 40, 164, 150)
    ovHkBtn := MkButton("", 200, 160, 160, 28, C.chip, C.text, (*) => OverlayCapture("hotkey", ovHkBtn))
    lbl("Pin (click-through)", 380, 164, 150)
    ovPinBtn := MkButton("", 540, 160, 160, 28, C.chip, C.text, (*) => OverlayCapture("pinHotkey", ovPinBtn))
    AddToPage("overlay", ovHkBtn, ovPinBtn)

    lbl("Dock", 40, 208, 150)
    for i, side in ["right", "left", "full"] {
        b := MkButton(StrTitle(side), 200 + (i - 1) * 76, 204, 70, 28, C.chip, C.muted, OverlaySide.Bind(side))
        ovSideBtns[side] := b
        AddToPage("overlay", b)
    }
    lbl("Drag the panel's inner edge to resize.", 440, 208, 280)

    lbl("Opacity %", 40, 252, 150)
    ovOpacityEdit := num("opacity", 200, 250)
    lbl("Pinned opacity %", 380, 252, 150)
    ovPinOpacityEdit := num("pinOpacity", 540, 250)
    lbl("Unload after (min)", 40, 296, 150)
    ovUnloadEdit := num("unloadMinutes", 200, 294)
    lbl("Frees memory while hidden. 0 = keep loaded.", 270, 296, 440)

    labels := [["outsideGame", "Hotkeys also work in other apps while Warcraft III runs"],
        ["checkOnStart", "Check for TWRPG data updates on start"],
        ["autoInstall", "Install updates automatically"]]
    y := 336
    for pair in labels {
        lbl(pair[2], 40, y + 2, 440)
        tg := MkToggle(mainGui, 484, y, 0, OverlayCheck.Bind(pair[1]))
        ovChecks[pair[1]] := tg
        AddToPage("overlay", tg)
        y += 30
    }
    ovVersionText := lbl("", 40, 434, 680)
    local ovOpen := MkButton("Open full window", 40, 466, 150, 32, C.accent, C.onAccent, (*) => (HideMainWindow(), webOverlay.showFull()))
    local ovUpd := MkButton("Update data now", 200, 466, 170, 32, C.chip, C.accent, (*) => (webOverlay.runUpdate(true), RefreshOverlay()))
    local ovModes := mainGui.AddText("x384 y466 w470 h32 +Background" C.panel " c" C.dim,
        "Opens as a normal window (move, resize, maximise). With Warcraft III running, the show / hide key docks it over the game.")
    UISetFont(ovModes, "s8")
    AddToPage("overlay", ovOpen, ovUpd, ovModes)
}
RefreshOverlay() {
    global ovHkBtn, ovPinBtn, ovSideBtns, ovOpacityEdit, ovPinOpacityEdit, ovUnloadEdit, ovChecks, ovVersionText, webOverlay, C, boxes
    s := webOverlay.get()
    ovHkBtn.Text := s.hotkey ? ReadableHotkey(s.hotkey) : "none"
    ovPinBtn.Text := s.pinHotkey ? ReadableHotkey(s.pinHotkey) : "none"
    for side, b in ovSideBtns {          ; selected one tinted, like the site's locale switcher
        bg := side = s.side ? C.navOn : C.chip
        b.Opt("+Background" bg " +c" (side = s.side ? C.accent : C.muted)), b.Redraw()
        boxes[b.Hwnd].Fill := bg
    }
    ovOpacityEdit.Value := s.opacity
    ovPinOpacityEdit.Value := s.pinOpacity
    ovUnloadEdit.Value := s.unloadMinutes
    for key, tg in ovChecks
        SetToggle(tg, s.%key%)
    ovVersionText.Text := s.version ? "Offline data: " s.version : "Offline data: not installed (Update data now)"
}
OverlayCapture(key, btn) {
    btn.Text := "press keys… (Esc = none)"
    combo := KeyWaitCombo()
    combo := RegExReplace(combo, "[<>]")     ; either Shift/Ctrl/Alt
    if combo != ""                           ; "": cancelled (the key stays as it was)
        webOverlay.set(key, combo = "Escape" ? "" : combo)
    RefreshOverlay()
}
OverlaySide(side, *) {
    webOverlay.set("side", side)
    RefreshOverlay()
}
OverlayCheck(key, on) => webOverlay.set(key, on ? 1 : 0)

; ============================================================================
;  Shared: tool toggle, overlay, show/hide, toast
; ============================================================================
; Esc held 1.5 s / the sidebar switch: pause remaps and macros by hand (e.g. to use the
; game's own keys for a moment, or if chat tracking ever gets it wrong)
ToggleTool() {
    global toolEnabled := !toolEnabled
    DebugLog(toolEnabled ? "tool on" : "tool paused")
    UpdateToolPill()
    macros.refresh()
    remap.refresh()
    Toast(toolEnabled ? "Remaps and macros on" : "Remaps and macros paused (hold Esc to resume)", "", 2000)
}

UpdateToolPill() {
    global toolOn, toolOff, C
    if !IsSet(toolOn)
        return
    toolOn.Opt("+Background" (toolEnabled ? C.navOn : C.side) " +c" (toolEnabled ? C.accent : C.dim)), toolOn.Redraw()
    toolOff.Opt("+Background" (!toolEnabled ? C.navOn : C.side) " +c" (!toolEnabled ? C.accent : C.dim)), toolOff.Redraw()
}

ShowMainWindow() {
    global showMain := true
    ShowPage(currentPage)               ; before Show, so other pages' controls never flash
    if WinExist("ahk_id " mainGui.Hwnd) && WinGetMinMax(mainGui) = -1
        mainGui.Restore()               ; minimized: F8 / the tray brings it back up
    mainGui.Show("w" W " h" H)
}
; the main window's round corners, at its size
MainRegion() {
    global mainGui, W, H
    k := UiK(mainGui)
    try WinSetRegion("0-0 w" Round(W * k) " h" Round(H * k) " R" Round(14 * k) "-" Round(14 * k), mainGui.Hwnd)
}
; Esc hides the window, except when it was the answer to "press a key"
EscHide() {
    if !KeyCaptureActive()
        HideMainWindow()
}
HideMainWindow() {
    global showMain := false
    try mainGui.Hide()
}
; F8: open behind the game (after starting, or a click back into it) counts
; as not shown, so one press always brings it up
ShowHideMain() {
    global showMain, mainGui
    if showMain && WinActive("ahk_id " mainGui.Hwnd)
        HideMainWindow()
    else
        ShowMainWindow()
}
PauseGame() => SendInput("{F10}{m}{F10}")

; ---- WC3 chat ---------------------------------------------------------------
; Loader commands are spotted by what was typed, not by tracking whether chat is
; open (that can drift: menus, alt-tab, the lobby's always-open chat box).
; chatHook records keys typed in WC3 since the last Enter / Esc / click. On
; Enter, if that is exactly a loader or host command (-l, -sn, -h...), the chat box is
; emptied and closed with an empty Enter (no message, nothing in the lobby)
; and the command runs; otherwise Enter goes through untouched.
; `chatting` is only kept for the tool's auto-disable while typing.
ChatEnter(hk) {
    global chatting, chatHook, loader, host, gameModule, chatEnterAt
    key := InStr(hk, "+") ? "+{Enter}" : InStr(hk, "Numpad") ? "{NumpadEnter}" : "{Enter}"
    line := chatHook.Input
    ChatRestart()
    ; loader (-l, -sn...) and host (-h, -hp...) commands: erased, never sent
    for owner in [loader, host]
        if owner.isCommand(line) {
            SendInput("{End}{BS " (StrLen(line) + 16) "}{Enter}")
            ChatClosed("command")
            ; then forget what the command itself typed (-load codes, -save, whispers...).
            ; Bound now: a for loop's variable is restored when the loop is left
            run := ObjBindMethod(owner, "command", line)
            SetTimer(() => (run(), ChatRestart()), -80)
            return
        }
    ; open or closed before this Enter: the game's word (1.28f, the module), else the count (it can drift).
    ; Not right after an Enter: the game reads it a frame later, and a quick second one would read the old
    st := A_TickCount - chatEnterAt > 300 ? gameModule.chatState() : 0
    open := st ? st = 2 : chatting
    SendInput(key), chatEnterAt := A_TickCount
    if open
        ChatClosed("Enter")
    else
        ChatOpened("Enter")
}
; start a fresh line (only while WC3 is the active window: never record what
; you type in other apps)
ChatRestart() {
    global chatHook
    chatHook.Stop()
    if WinActive(WarcraftIII)
        chatHook.Start()
}
ChatWatch() {
    global chatHook
    if !WinActive(WarcraftIII) {
        if chatHook.InProgress
            chatHook.Stop()
    } else if !chatHook.InProgress {
        chatHook.Start()
    }
}
; A click leaves the game's chat box open (it only starts a fresh line to record). It used to count as
; chat closed: remaps came back while typing (5 typed 1, a user's report, 2026-11-01). Only when nothing
; can check the chat box (no module, no chat box found on screen) it still does, so a non-chat Enter
; (a dialog) doesn't leave remaps off until the next Enter
ChatClicked() {
    global chatBox, gameModule
    if !gameModule.chatState() && !chatBox.current()
        ChatClosed("click, nothing to check the chat box")
    ChatRestart()
}
; while chat is open, remaps and macros stand aside so typing works
ChatOpened(why := "") {
    global chatting, chatBox, chatSince
    if !chatting
        DebugLog("chat open (" why ")")
    chatting := true, chatSince := A_TickCount
    macros.refresh(), remap.refresh()
    ; first chat in this game window: find where its chat box is drawn
    if WinActive(WarcraftIII) && !chatBox.current()
        SetTimer(() => chatBox.locate(), -150)
}
ChatClosed(why := "") {
    global chatting
    if !chatting
        return
    DebugLog("chat closed (" why ")")
    chatting := false
    macros.refresh(), remap.refresh()
}
; The screen has the last word on chat: Enter tracking is instant but can
; drift (chat opened or closed by clicking, menus), so the chat box itself is
; checked 5 times a second. Closing only follows a box that was seen open, so
; the lobby (always-open chat, no box) keeps the Enter tracking.
ChatBoxPoll() {
    global chatBox, chatting, inGame, inGameEng, chatSince, chatHook, gameModule, chatEnterAt
    static seenOpen := false
    if !WinActive(WarcraftIII)
        return
    ; 1.28f with the game module: the game's own chat box state, nothing else (the screen and the count
    ; can drift: a click counted as chat closed, and remaps typed into the chat: 5 as an item's key
    ; typed 1, a user's report, 2026-11-01). Not within 300 ms of an Enter: the game hasn't read it yet
    if st := gameModule.chatState() {
        if A_TickCount - chatEnterAt < 300
            return
        if st = 2 && !chatting
            ChatOpened("the game's chat box is open")
        else if st = 1 && chatting
            ChatClosed("the game's chat box is closed")
        return
    }
    if !(g := chatBox.current()) {
        ; no chat box to check in this window yet: chat counted open with
        ; nothing typed for 20 s was an Enter that wasn't chat (a dialog, a
        ; shop). Don't leave remaps off until the next Enter.
        if chatting && inGame && chatHook.Input = "" && A_TickCount - chatSince > 20000
            ChatClosed("nothing typed for 20 s, no chat box to check")
        return
    }
    if chatBox.isOpen(g) {
        seenOpen := true
        if !inGame {                    ; chat in a game, but no menu bar seen: a HUD
            inGameEng.distrust()        ; we can't read, so count it as in a game
            InGamePoll()
        }
        if !chatting
            ChatOpened("chat box on screen")
    } else if seenOpen {
        seenOpen := false
        if chatting
            ChatClosed("chat box gone")
    } else if chatting && inGame && inGameEng.reliable() && A_TickCount - chatSince > 800 {
        ; "chatting" but no chat box in a game: an Enter or Esc that wasn't
        ; chat (closing the game menu, a dialog). Don't leave remaps off.
        ChatClosed("no chat box on screen")
    }
}
; A map's dialog (the teleport menu: [1] Alfon Village...) takes its buttons' keys, so remaps and macros stand
; aside while one's up, as for chat (the user, 2026-11-01: 1, remapped to an item, never reached it). The game
; module (1.28f) says when (layout 49); without it, nothing changes.
DialogPoll() {
    global inDialog, gameModule, macros, remap
    open := gameModule.dialogState() = 2
    if open = inDialog
        return
    inDialog := open
    DebugLog(open ? "a map's dialog is up: remaps and macros stand aside" : "the map's dialog is gone: remaps and macros back")
    macros.refresh(), remap.refresh()
}
; Esc in the game: the game gets one Esc (however long it's held, so nothing
; spams it), chat counts as closed, a quickcast setup is cancelled, and
; holding it 1.5 s pauses / resumes remaps and macros.
EscInGame() {
    SendInput("{Esc}")
    ChatClosed("Esc"), ChatRestart()
    if quickcast.cal
        return quickcast.calibrateEnd(0, "Quickcast Setup cancelled")
    if timersHud.cal
        return timersHud.setupEnd(0, "Buff bar setup cancelled")
    if buffWatch.capturing
        return buffWatch.captureEnd(0, "Adding a buff cancelled")
    if !KeyWait("Esc", "T1.5") {
        ToggleTool()
        KeyWait("Esc")
    }
}
; remaps and macros only in a game: in menus they'd type into text fields.
; Into a game at once; out of it only once the bar has been missing for 3
; looks in a row (3 s), so one bad read (a frame mid-redraw, a dialog over the
; bar) never switches remaps off. The pinned overlay can cover the bar, so
; nothing changes while it's on screen.
InGamePoll() {
    global inGame, inGameEng, webOverlay, gameModule
    static misses := 0
    if !WinActive(WarcraftIII) || webOverlay.shown
        return
    ; 1.28f with the game module: its own view of the game UI, not the screen (see GameModule.inGameNow)
    if (m := gameModule.inGameNow()) >= 0 {
        if m != inGame {
            inGame := m, misses := 0
            DebugLog(m ? "in a game (the game module sees the game UI)" : "not in a game (the game module sees no game UI)")
            macros.refresh(), remap.refresh()
        }
        return
    }
    v := inGameEng.inGame()
    if v
        misses := 0
    else if inGame && ++misses < 3
        return
    if v != inGame {
        inGame := v, misses := 0
        DebugLog(v ? "in a game (menu bar seen)" : "not in a game (no menu bar)")
        macros.refresh(), remap.refresh()
    }
}
; refresh every gated hotkey (tool pause, chat, in game, quickcast setup)
RefreshHotkeys() {
    if IsSet(macros) && macros
        macros.refresh()
    if IsSet(remap) && remap
        remap.refresh()
}
; ---- debug log + live status (tray: Debug) ----------------------------------
; companion-debug.log next to the script: every state change and each quickcast,
; with the time, to send when something misbehaves. The status line is the
; same state, live, over the top left of the game.
DebugLog(msg) {
    static path := A_ScriptDir "\companion-debug.log", started := false
    if !started {
        started := true
        try if FileGetSize(path) > 512 * 1024
            FileDelete(path)
        DebugLog("---- companion " version " started")
    }
    try FileAppend(FormatTime(, "yyyy-MM-dd HH:mm:ss") "." Format("{:03}", A_MSec) "  " msg "`n", path, "UTF-8")
}
DebugStatusToggle(*) {
    global debugGui, debugText
    if debugGui {
        SetTimer(DebugStatusUpdate, 0), debugGui.Destroy(), debugGui := 0
        trayDebug.Uncheck("Show status in game")
        return
    }
    debugGui := Gui("+AlwaysOnTop -Caption +ToolWindow +E0x20", "twc-debug")      ; click-through
    debugGui.BackColor := "0C0D10"
    debugText := debugGui.AddText("x8 y4 w620 h20 c" C.accent, "")
    UISetFont(debugText, "s9 w600")
    WinSetTransparent(220, debugGui)
    debugGui.Show("x0 y40 w636 h28 NoActivate")
    trayDebug.Check("Show status in game")
    SetTimer(DebugStatusUpdate, 250)
}
DebugStatusUpdate() {
    global debugText, toolEnabled, chatting, inGame, qcCalibrating, quickcast
    k := WC3WindowKey()
    debugText.Text := (toolEnabled ? "tool on" : "PAUSED") "  ·  " (inGame ? "in game" : "NOT IN GAME")
        . "  ·  " (chatting ? "CHATTING" : "chat closed") (qcCalibrating ? "  ·  SETUP RUNNING" : "")
        . "  ·  quickcast " (quickcast.current() ? "set up" : "NOT SET UP") " (" (k ? k : "no game") ")"
}
MsgEditFocused() {
    global msgEdit
    try return ControlGetFocus("ahk_id " mainGui.Hwnd) = msgEdit.Hwnd
    return false
}

; ---- themed toast + dialog (instead of ToolTip / MsgBox) ---------------------
; Toast mirrors the site's #toast: dark card, 1px accent border, bold accent
; text (square corners: window regions can't keep a 1px border on a curve). Over the game it sits top-centre; otherwise at the bottom of the
; window (or screen). ms = 0 keeps it up until the next Toast / HideToast().
Toast(msg, kind := "", ms := 3500) {
    global toastGui, toastText, C, UI_FONT, mainGui, W, H
    ; tw/th, not w/h: names are case-insensitive and W/H are the window size
    if !toastGui {
        toastGui := Gui("+AlwaysOnTop -Caption +ToolWindow +E0x08000000")    ; never takes focus
        toastGui.BackColor := C.accent                                         ; = the 1px border
        toastGui.MarginX := 0, toastGui.MarginY := 0
        toastText := toastGui.AddText("x1 y1 w10 h10 Center 0x200 +Background13151A c" C.accent, "")
        UISetFont(toastText, "s10 w700")
    }
    tw := TextWidth(toastText, msg) + 54, th := 40
    toastText.Move(1, 1, tw - 2, th - 2), toastText.Text := msg
    ; across the middle of the screen, a little under it (the user's pick, 2026-10-29: first the middle,
    ; then "a little lower"; it was near the top of the game, or the bottom of the window): the game's
    ; when it's in front, else the screen the companion's window is on
    if WinActive(WarcraftIII) {
        WinGetClientPos(&ax, &ay, &aw, &ah, WarcraftIII)
        l := ax, t := ay, r := ax + aw, b := ay + ah
    } else {
        mon := MonitorGetPrimary()
        if IsSet(mainGui) && DllCall("IsWindowVisible", "ptr", mainGui.Hwnd) {
            WinGetPos(&ax, &ay, &aw, &ah, mainGui)
            loop MonitorGetCount()
                if MonitorGet(A_Index, &ml, &mt, &mr, &mb) && ax + aw / 2 >= ml && ax + aw / 2 < mr && ay + ah / 2 >= mt && ay + ah / 2 < mb
                    mon := A_Index
        }
        MonitorGetWorkArea(mon, &l, &t, &r, &b)
    }
    tx := Round(l + (r - l - tw * DPI_K) / 2), ty := Round(t + (b - t) * 0.65 - th * DPI_K / 2)     ; its middle at 65% down
    toastGui.Show("NA x" tx " y" ty " w" tw " h" th)
    SetTimer(HideToast, ms > 0 ? -ms : 0)
}
HideToast() {
    global toastGui
    if toastGui
        toastGui.Hide()
}
; width of s in ctl's font (in GUI units, like control sizes)
TextWidth(ctl, s) {
    hdc := DllCall("GetDC", "ptr", ctl.Hwnd, "ptr")
    old := DllCall("SelectObject", "ptr", hdc, "ptr", SendMessage(0x31, 0, 0, ctl), "ptr")   ; WM_GETFONT
    DllCall("GetTextExtentPoint32W", "ptr", hdc, "str", s, "int", StrLen(s), "int64*", &size := 0)
    DllCall("SelectObject", "ptr", hdc, "ptr", old)
    DllCall("ReleaseDC", "ptr", ctl.Hwnd, "ptr", hdc)
    return Round((size & 0xFFFFFFFF) / UiK(ctl.Gui))
}

; height of s word-wrapped to width in ctl's font (GUI units in and out)
TextHeight(ctl, s, width) {
    hdc := DllCall("GetDC", "ptr", ctl.Hwnd, "ptr")
    old := DllCall("SelectObject", "ptr", hdc, "ptr", SendMessage(0x31, 0, 0, ctl), "ptr")
    rc := Buffer(16, 0), NumPut("int", Round(width * UiK(ctl.Gui)), rc, 8)
    DllCall("DrawTextW", "ptr", hdc, "str", s, "int", -1, "ptr", rc, "uint", 0x410)   ; DT_CALCRECT | DT_WORDBREAK
    DllCall("SelectObject", "ptr", hdc, "ptr", old)
    DllCall("ReleaseDC", "ptr", ctl.Hwnd, "ptr", hdc)
    return Round(NumGet(rc, 12, "int") / UiK(ctl.Gui))
}

; Modal dialog in the site's .modal style (card, Cinzel title, muted text,
; .btn buttons; the first button is the primary one). Returns the label
; clicked, or the last button's label on Esc / close.
Dialog(text, title := "TW Companion", buttons := ["OK"]) {
    global C, UI_FONT, mainGui
    owned := IsSet(mainGui) && DllCall("IsWindowVisible", "ptr", mainGui.Hwnd)
    g := Gui("-Caption +ToolWindow +AlwaysOnTop" (owned ? " +Owner" mainGui.Hwnd : ""))
    MakeScalable(g, "popup")
    g.MarginX := 0, g.MarginY := 0
    w := 440, res := { v: buttons[buttons.Length] }
    card := DialogCard(g, w)
    t := g.AddText("x26 y22 w" (w - 52) " h28 +Background" C.card " c" C.text, title)
    t.SetFont("s13 w700 q4", "Cinzel")
    body := g.AddText("x26 y58 w" (w - 52) " +Background" C.card " c" C.muted, text)
    UISetFont(body, "s10")
    bh := TextHeight(body, text, w - 52)
    body.Move(, , , bh)
    by := 58 + bh + 24, bx := w - 26
    loop buttons.Length {
        i := buttons.Length - A_Index + 1, label := buttons[i]
        primary := i = 1
        b := g.AddText("x" (bx - 104) " y" by " w104 h34 Center 0x200 +Background" (primary ? C.accent : C.chip)
            " c" (primary ? C.onAccent : C.text), label)
        UISetFont(b, "s9 w600")
        b.OnEvent("Click", ((l, *) => (res.v := l, g.Destroy())).Bind(label))
        Box.Round(b, 104, 34, 4)
        bx -= 112
    }
    h := by + 34 + 24
    card.Move(, , , h - 2)
    g.OnEvent("Escape", (*) => g.Destroy())
    g.OnEvent("Close", (*) => g.Destroy())
    if owned {
        WinGetPos(&ox, &oy, &ow, &oh, mainGui)
        pos := "x" Round(ox + (ow - w * UiK(g)) / 2) " y" Round(oy + (oh - h * UiK(g)) / 2)
    } else {
        pos := "Center"
    }
    g.Show(pos " w" w " h" h)
    WinWaitClose("ahk_id " g.Hwnd)
    return res.v
}
; a line of text asked for, in the dialogs' look: what was typed ("" when cancelled)
AskText(title, text, default := "") {
    global C, UI_FONT, mainGui
    owned := IsSet(mainGui) && DllCall("IsWindowVisible", "ptr", mainGui.Hwnd)
    g := Gui("-Caption +ToolWindow +AlwaysOnTop" (owned ? " +Owner" mainGui.Hwnd : ""))
    MakeScalable(g, "popup")
    g.MarginX := 0, g.MarginY := 0
    w := 440, res := { v: "" }
    card := DialogCard(g, w)
    t := g.AddText("x26 y22 w" (w - 52) " h28 +Background" C.card " c" C.text, title)
    t.SetFont("s13 w700 q4", "Cinzel")
    body := g.AddText("x26 y58 w" (w - 52) " +Background" C.card " c" C.muted, text)
    UISetFont(body, "s10")
    bh := TextHeight(body, text, w - 52), body.Move(, , , bh)
    ey := 58 + bh + 14
    ed := g.AddEdit("x26 y" ey " w" (w - 52) " h26 +Background" C.well " c" C.text, default)
    UISetFont(ed, "s10")
    by := ey + 26 + 22
    ok := g.AddText("x" (w - 26 - 104) " y" by " w104 h34 Center 0x200 +Background" C.accent " c" C.onAccent, "OK")
    no := g.AddText("x" (w - 26 - 216) " y" by " w104 h34 Center 0x200 +Background" C.chip " c" C.text, "Cancel")
    for b in [ok, no]
        UISetFont(b, "s9 w600"), Box.Round(b, 104, 34, 4)
    done(v) => (res.v := v, g.Destroy())
    ok.OnEvent("Click", (*) => done(Trim(ed.Value)))
    no.OnEvent("Click", (*) => done(""))
    h := by + 34 + 24
    card.Move(, , , h - 2)
    g.OnEvent("Escape", (*) => done(""))
    g.OnEvent("Close", (*) => done(""))
    pos := "Center"
    if owned {
        WinGetPos(&ox, &oy, &ow, &oh, mainGui)
        pos := "x" Round(ox + (ow - w * UiK(g)) / 2) " y" Round(oy + (oh - h * UiK(g)) / 2)
    }
    g.Show(pos " w" w " h" h)
    ed.Focus()
    win := "ahk_id " g.Hwnd                 ; (kept: once it's closed, g has no window to ask)
    HotIfWinActive(win)
    Hotkey("Enter", (*) => done(Trim(ed.Value)), "On")
    HotIfWinActive()
    WinWaitClose(win)
    HotIfWinActive(win)
    try Hotkey("Enter", "Off")
    HotIfWinActive()
    return res.v
}
Push(event, data) {
    if event = "toast"
        Toast(data.msg, data.HasProp("kind") ? data.kind : "")
}

; dark-mode a control (best effort)
ApplyDark(hwnd) {
    try DllCall("uxtheme\SetWindowTheme", "ptr", hwnd, "str", "DarkMode_Explorer", "ptr", 0)
}

; ---- updates -------------------------------------------------------------------
; Found on start and once an hour, downloaded at once, but put in only when the companion next starts or
; exits (the user, 2026-11-01: it restarted by itself for every update, in the middle of playing). Until
; then the sidebar's Update pill (on the Settings row) shows one is waiting; Update now (the pill, or
; Settings) puts it in at once. Source copies: the changed files, staged (SelfUpdateEngine.stage); the exe:
; its Setup, run at the next start. Parts loaded besides (Extensions.updates) the same way.
; A ".no-self-update" file next to the script turns it off (the dev machine, whose files are ahead of GitHub).
SelfUpdateCheck(manual := false) {
    global selfUpdate
    if A_IsCompiled
        return ExeUpdateCheck(manual)
    if FileExist(A_ScriptDir "\.no-self-update") || (!manual && !selfUpdate.enabled)
        return manual ? Toast("Self-update is off on this computer (.no-self-update)") : 0
    try r := selfUpdate.check()
    catch as e
        return manual ? Toast("Couldn't check for updates: " e.Message, "error") : 0
    SetIni(A_Now, selfUpdate.section, "lastCheck")
    if !r.files.Length {
        SetIni(r.commit, selfUpdate.section, "commit")
        if selfUpdate.staged != ""
            selfUpdate.dropStaged()             ; (the files are what it had: nothing to put in)
        UpdateFlag()
        return manual ? Toast("The companion is up to date (" SubStr(r.commit, 1, 7) ")") : 0
    }
    if selfUpdate.staged = r.commit && FileExist(selfUpdate.stageDir "\.staged-files") {
        UpdateFlag()
        return manual ? Toast("An update is ready: it goes in when the companion restarts (or Update now)") : 0
    }
    try selfUpdate.stage(r)
    catch as e {
        selfUpdate.dropStaged()
        return manual ? Toast("Companion update failed: " e.Message, "error") : DebugLog("update: the download failed: " e.Message)
    }
    n := r.files.Length " file" (r.files.Length = 1 ? "" : "s")
    DebugLog("update: " SubStr(r.commit, 1, 7) " downloaded (" n "): it goes in when the companion restarts")
    UpdateReadyToast(manual)
    UpdateFlag()
}
UpdateReadyToast(manual) {
    if manual || !WinActive(WarcraftIII)
        Toast("Update ready: it goes in when TW Companion restarts (Update on the sidebar: now)", "", 6000)
}
; anything waiting to go in (the companion's own, or a part's)
UpdateReady() {
    global selfUpdate
    if A_IsCompiled ? selfUpdate.pendingSetup.commit != "" : selfUpdate.staged != ""
        return true
    for u in Extensions.updates
        if u.ready()
            return true
    return false
}
; the sidebar pill and the Settings row follow what's waiting
UpdateFlag() {
    global updPill, updBtn
    ready := UpdateReady()
    if IsSet(updPill) && updPill
        updPill.Visible := ready
    if IsSet(updBtn) && updBtn
        updBtn.Text := ready ? "Update now" : "Check for updates"
    RefreshUpdateLabel()
}
; Settings: "Updates: beta · 84486dc · checked 2 min ago"
RefreshUpdateLabel() {
    global updLabel, updBtn, selfUpdate, version
    if !IsSet(updLabel)
        return
    last := Ini(selfUpdate.section, "lastCheck", ""), ago := ""
    if last {
        m := DateDiff(A_Now, last, "Minutes")
        ago := m < 1 ? "just now" : m < 60 ? m " min ago" : m < 1440 ? (m // 60) " h ago" : (m // 1440) " d ago"
    }
    if UpdateReady() {
        c := A_IsCompiled ? selfUpdate.pendingSetup.commit : selfUpdate.staged
        updLabel.Text := "Update ready" (c != "" ? " (" SubStr(c, 1, 7) ")" : "") ": it goes in when the companion restarts"
        return
    }
    if A_IsCompiled {
        global buildCommit
        updLabel.Text := "Updates: " selfUpdate.channel "  ·  " version (buildCommit ? " (" SubStr(buildCommit, 1, 7) ")" : "")
            . (ago ? "  ·  checked " ago : "") "  ·  checked every hour"
        return
    }
    if FileExist(A_ScriptDir "\.no-self-update") {
        updLabel.Text := "Updates are off on this computer (.no-self-update)"
        return
    }
    c := selfUpdate.commit
    updLabel.Text := "Updates: " selfUpdate.branch "  ·  " (c ? SubStr(c, 1, 7) : "not checked yet")
        . (ago ? "  ·  checked " ago : "") "  ·  checked every hour"
}
UpdateButton() => UpdateReady() ? UpdateNow() : SelfUpdateCheck(true)
; Settings' Beta updates: the channel switched, and the other channel's version looked for at once (a beta
; copy going back to stable gets the stable version, older or not)
BetaChannel(on) {
    global selfUpdate
    if !selfUpdate.setChannel(on ? "beta" : "stable")
        return
    Toast(on ? "Beta updates on: new features before everyone else (they may not be finished)" : "Beta updates off: back to the stable version")
    RefreshUpdateLabel()
    if !A_IsCompiled && FileExist(A_ScriptDir "\.no-self-update")
        return
    SelfUpdateCheck(true)
}
; Update now: what's waiting goes in at once, and the companion restarts
UpdateNow() {
    global selfUpdate
    if !UpdateReady()
        return SelfUpdateCheck(true)
    if Dialog("Install the update now? TW Companion restarts.", "Update", ["Update now", "Later"]) != "Update now"
        return
    restart := false
    for u in Extensions.updates
        if u.ready()
            try restart := u.apply() || restart
    if A_IsCompiled {
        p := selfUpdate.pendingSetup
        if p.commit != "" {
            if SelfUpdateEngine.SetupMatches(p.path, p.sha)
                return InstallUpdate(p.path)
            selfUpdate.setPendingSetup()
            UpdateFlag()
            return Toast("The downloaded update is gone or changed: check for updates again", "error")
        }
    } else if selfUpdate.staged != "" {
        try restart := selfUpdate.applyStaged() > 0 || restart
        catch as e
            return Toast("Companion update failed: " e.Message, "error")
    }
    UpdateFlag()
    if restart {
        Toast("Updating the companion…")
        SetTimer(() => Reload(), -800)
    }
}
; on start, before anything else runs: what was downloaded while it ran goes in (and it starts again with it)
StartStagedUpdate() {
    global selfUpdate, buildCommit
    if A_IsCompiled {
        p := selfUpdate.pendingSetup
        if p.commit = ""
            return
        if p.commit = buildCommit || !SelfUpdateEngine.SetupMatches(p.path, p.sha)
            return selfUpdate.setPendingSetup()         ; installed (this is it), or the file's gone
        DebugLog("update: installing " SubStr(p.commit, 1, 7) " at the start")
        return InstallUpdate(p.path, false)
    }
    restart := false
    for u in Extensions.updates
        try restart := u.start() || restart
    if !FileExist(A_ScriptDir "\.no-self-update") {
        n := 0
        try n := selfUpdate.applyStaged()
        catch as e
            DebugLog("update: the staged files couldn't go in: " e.Message)
        if n
            DebugLog("update: " n " files put in at the start"), restart := true
    }
    if restart
        Reload()
}
; on exit: the staged files go in (a source copy: the next start is the new one; the exe's Setup waits for it)
ExitStagedUpdate(*) {
    global selfUpdate
    if !A_IsCompiled && !FileExist(A_ScriptDir "\.no-self-update")
        try selfUpdate.applyStaged()
}
; on start: when the last check was under an hour ago (the user's ask, 2026-10-30), not now but once that hour is up
StartUpdateCheck() {
    global selfUpdate
    UpdateFlag()
    m := 60
    try m := DateDiff(A_Now, Ini(selfUpdate.section, "lastCheck", ""), "Minutes")
    if m >= 0 && m < 60 {
        DebugLog("update: the start's check skipped (the last was " m " min ago), the next in " (60 - m) " min")
        return SetTimer(() => SelfUpdateCheck(), -(60 - m) * 60000)   ; its own timer: SelfUpdateCheck's is the hourly one
    }
    SelfUpdateCheck()
}
; The installed exe follows its channel's release (stable-latest, or beta-latest when opted in; rebuilt by GitHub
; on every push to that branch): a build from
; another commit has its Setup downloaded (checked by its SHA-256) and run at the next start (silently: it
; keeps the settings and starts the new version), or at once with Update now.
ExeUpdateCheck(manual) {
    global selfUpdate, buildCommit
    if !buildCommit
        return manual ? Toast("This build doesn't know its version, so it can't update itself", "error") : 0
    try r := selfUpdate.checkRelease()
    catch as e
        return manual ? Toast("Couldn't check for updates: " e.Message, "error") : 0
    SetIni(A_Now, selfUpdate.section, "lastCheck")
    if r.commit = buildCommit {
        selfUpdate.setPendingSetup()
        UpdateFlag()
        return manual ? Toast("The companion is up to date (" SubStr(buildCommit, 1, 7) ")") : 0
    }
    p := selfUpdate.pendingSetup
    if p.commit = r.commit && SelfUpdateEngine.SetupMatches(p.path, p.sha) {
        UpdateFlag()
        return manual ? Toast("An update is ready: it installs when the companion restarts (or Update now)") : 0
    }
    DebugLog("update: " SubStr(buildCommit, 1, 7) " -> " SubStr(r.commit, 1, 7))
    try path := selfUpdate.downloadSetup(r)
    catch as e {
        selfUpdate.setPendingSetup()
        return manual ? Toast("Companion update failed: " e.Message, "error") : DebugLog("update: the download failed: " e.Message)
    }
    selfUpdate.setPendingSetup(path, r.sha, r.commit)
    UpdateReadyToast(manual)
    UpdateFlag()
}
InstallUpdate(path, toast := true) {
    if toast {
        Toast("Updating the companion…", "", 0)
        Sleep(800)
    }
    Run('"' path '" /S')                ; closes this companion, installs, starts the new one
    ExitApp
}
RestartWhenIdle() {
    if !WinActive(WarcraftIII) && !KeyCaptureActive()
        Reload()
}

; ============================================================================
;  Control hotkeys
; ============================================================================
#HotIf WinActive("TW Companion")
$~Esc:: EscHide()
#HotIf WinActive("TW Companion") && currentPage = "loader" && !MsgEditFocused()
Up:: SaveMove(-1)
Down:: SaveMove(1)
PgUp:: SaveMove(-saveRowsShown)
PgDn:: SaveMove(saveRowsShown)
Enter:: LoadSelected()
#HotIf

$!Esc:: ExitApp

#HotIf WinActive(WarcraftIII)
$~Pause:: PauseGame()
$Enter::
$NumpadEnter::
$+Enter:: ChatEnter(ThisHotkey)
$~LButton:: ChatClicked()
$Esc:: EscInGame()
#HotIf
