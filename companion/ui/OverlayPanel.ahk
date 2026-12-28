#Requires AutoHotkey v2.0
; ============================================================================
;  OverlayPanel - the TWRPG site (builds, items, bosses...) in a WebView2 panel
;  docked over Warcraft III, PoE-overlay style. Without the game running (or
;  with "Open full window"), it's a normal window instead: title bar, move,
;  resize, maximise, a taskbar button, and it stays open when you click
;  elsewhere; its size and place are kept (ini [Overlay] window). Keys:
;    Shift+Space       show + focus / hide (configurable)
;    Ctrl+Shift+Space  pin: stays on screen, see-through and click-through,
;                      so the game keeps focus (configurable)
;    Esc               hide (when Esc didn't close something in the page)
;  The docked panel's inner edge sets its width and its bottom edge its height
;  (drag them; both kept: ini [Overlay] width / height, 0 = the default).
;  The docked panel hides when you click back into the game or switch to
;  another app, and gives focus back to the game (or the app you opened it from).
;  Served offline from web\TWC as https://twc.local/TWC/ (see UpdaterEngine).
;  The WebView is created on first use and closed after sitting hidden for a
;  while, so it costs nothing until you open it.
; ============================================================================
#Include ..\lib\WebView2\WebView2.ahk

class OverlayPanel {
    section := "Overlay"
    static HOST := "twc.local"
    static HOME := "https://twc.local/TWC/index.html"
    static GRIP := 6         ; resize strips on the panel's inner and bottom edges, px
    static MIN_W := 380, MIN_H := 300

    gui := 0, wvc := 0, wv := 0, grip := 0, gripH := 0
    shown := false, pinned := false, ready := false
    pending := []            ; messages to post once the page says "ready"
    updating := false
    hkShow := "", hkPin := ""
    prevWin := 0             ; window that had focus before show, when not WC3
    windowMode := false      ; a normal window (no game, or "Open full window") rather than the docked panel

    __New(updater) {
        this.updater := updater
        this.hotIfFn := (*) => this.hotkeyActive()
        this.watchFn := ObjBindMethod(this, "watchFocus")
        this.unloadFn := ObjBindMethod(this, "unload")
        this.bindHotkeys()
        OnMessage(0x201, ObjBindMethod(this, "onLButtonDown"))
        OnMessage(0x20, ObjBindMethod(this, "onSetCursor"))
    }

    ; -- settings ------------------------------------------------------------
    get() {
        return {
            hotkey: Ini(this.section, "hotkey", "+Space"),
            pinHotkey: Ini(this.section, "pinHotkey", "^+Space"),
            side: Ini(this.section, "side", "right"),
            width: Integer(Ini(this.section, "width", 0)),
            height: Integer(Ini(this.section, "height", 0)),
            opacity: Integer(Ini(this.section, "opacity", 100)),
            pinOpacity: Integer(Ini(this.section, "pinOpacity", 70)),
            unloadMinutes: Integer(Ini(this.section, "unloadMinutes", 10)),
            outsideGame: Integer(Ini(this.section, "outsideGame", 0)),
            checkOnStart: Integer(Ini(this.section, "checkOnStart", 1)),
            autoInstall: Integer(Ini(this.section, "autoInstall", 0)),
            version: this.updater.localVersion()
        }
    }

    set(key, value) {
        SetIni(value, this.section, key)
        if key = "hotkey" || key = "pinHotkey" || key = "outsideGame"
            this.bindHotkeys()
        else if this.shown
            this.applyLayout()
    }

    ; -- hotkeys -------------------------------------------------------------
    ; Active in Warcraft III, anywhere while the game isn't running (or with
    ; outsideGame) and in the overlay itself, but never while typing in WC3
    ; chat so Shift+Space stays a space.
    hotkeyActive() {
        global chatting
        if this.gui && WinActive("ahk_id " this.gui.Hwnd)
            return true
        if WinActive(WarcraftIII)
            return !chatting
        return !WinExist(WarcraftIII) || Ini(this.section, "outsideGame", 0)
    }

    bindHotkeys() {
        s := this.get()
        HotIf(this.hotIfFn)
        for old in [this.hkShow, this.hkPin]
            if old
                try Hotkey(old, "Off")
        this.hkShow := s.hotkey ? "$" s.hotkey : ""
        this.hkPin := s.pinHotkey ? "$" s.pinHotkey : ""
        if this.hkShow
            try Hotkey(this.hkShow, (*) => this.toggle(), "On")
        if this.hkPin
            try Hotkey(this.hkPin, (*) => this.togglePin(), "On")
        HotIf()
    }

    ; -- show / hide / pin ---------------------------------------------------
    toggle() {
        if this.shown && this.windowMode && !WinActive("ahk_id " this.gui.Hwnd)
            return this.show(true)              ; a window behind others: to the front
        if this.shown && !this.pinned
            this.hide()
        else
            this.show()
    }

    ; full: a normal window even with the game running (else: only without it)
    show(full := false) {
        a := WinExist("A")
        if !this.ensure()
            return
        wasWin := this.shown && this.windowMode          ; already open as a window: just to the front, where it is
        win := full || this.windowMode && this.shown || !WinExist(WarcraftIII) || WinGetMinMax(WarcraftIII) = -1
        if !this.shown && a && a != this.gui.Hwnd && !WinActive(WarcraftIII)
            this.prevWin := a
        SetTimer(this.unloadFn, 0)
        this.setPinned(false)
        if win != this.windowMode && this.shown
            this.saveWindow(), this.gui.Hide()  ; the styles change while hidden (the taskbar button follows)
        this.setWindowMode(win)
        if win && wasWin {
            if WinGetMinMax(this.gui) = -1
                WinRestore(this.gui)
        } else if win {
            this.showWindow()
        } else {
            this.applyLayout()
            this.gui.Show("NA")
        }
        this.wvc.IsVisible := true
        this.shown := true
        WinActivate("ahk_id " this.gui.Hwnd)
        try this.wvc.MoveFocus(0)
        SetTimer(this.watchFn, win ? 0 : 200)
    }
    showFull() => this.show(true)

    ; -- the normal window ------------------------------------------------------
    setWindowMode(on) {
        if this.windowMode = on
            return
        this.windowMode := on
        if on {
            this.gui.Opt("-AlwaysOnTop -ToolWindow +Caption +Border +Resize +MinimizeBox +MaximizeBox +SysMenu")
            ; a dark title bar, like the site under it (Windows 10 2004+ / 11; older ones ignore it)
            DllCall("dwmapi\DwmSetWindowAttribute", "ptr", this.gui.Hwnd, "int", 20, "int*", 1, "int", 4)
        } else
            this.gui.Opt("+AlwaysOnTop +ToolWindow -Caption -Border -Resize -MinimizeBox -MaximizeBox -SysMenu")
        WinSetTransparent("Off", this.gui)
    }
    ; where it was last ("x,y,w,h,maximised", outer pixels), or 80% of the work
    ; area under the mouse, in the middle
    showWindow() {
        r := StrSplit(Ini(this.section, "window", ""), ",")
        if r.Length = 5 && this.onScreen(r[1] + 0, r[2] + 0, r[3] + 0, r[4] + 0) {
            this.gui.Show("NA x" r[1] " y" r[2] " w" r[3] " h" r[4])
            WinMove(r[1], r[2], r[3], r[4], this.gui)          ; outer size (Show sizes the client)
            if r[5] = 1
                WinMaximize(this.gui)
        } else {
            t := this.target(true), w := Round(t.w * 0.8), h := Round(t.h * 0.85)
            this.gui.Show("NA")
            WinMove(t.x + (t.w - w) // 2, t.y + (t.h - h) // 2, w, h, this.gui)
        }
        WinGetClientPos(, , &cw, &ch, this.gui)
        this.layoutChildren(cw, ch)
    }
    onScreen(x, y, w, h) {
        if w < 300 || h < 200
            return false
        loop MonitorGetCount() {
            MonitorGetWorkArea(A_Index, &l, &t, &r, &b)
            if x + 100 < r && x + w - 100 > l && y >= t - 20 && y + 50 < b
                return true
        }
        return false
    }
    saveWindow() {
        if !this.gui || !this.windowMode || !this.shown
            return
        mm := WinGetMinMax(this.gui)
        if mm = -1
            return
        old := StrSplit(Ini(this.section, "window", ""), ",")
        if mm = 1 && old.Length = 5                 ; maximised: keep the size it comes back to
            return SetIni(old[1] "," old[2] "," old[3] "," old[4] ",1", this.section, "window")
        if mm = 1 {                                 ; maximised before any save: its restored place (WINDOWPLACEMENT.rcNormalPosition)
            wp := Buffer(44, 0), NumPut("uint", 44, wp)
            if DllCall("GetWindowPlacement", "ptr", this.gui.Hwnd, "ptr", wp) {
                l := NumGet(wp, 28, "int"), t := NumGet(wp, 32, "int")
                return SetIni(l "," t "," (NumGet(wp, 36, "int") - l) "," (NumGet(wp, 40, "int") - t) ",1", this.section, "window")
            }
        }
        WinGetPos(&x, &y, &w, &h, this.gui)
        SetIni(x "," y "," w "," h "," (mm = 1 ? 1 : 0), this.section, "window")
    }
    onSize(g, minMax, w, h) {
        if this.windowMode && minMax != -1
            this.layoutChildren(w, h)
    }

    hide(refocusGame := true) {
        if !this.shown
            return
        SetTimer(this.watchFn, 0)
        this.setPinned(false)
        this.saveWindow()
        if this.windowMode
            refocusGame := false                ; a normal window: nothing to hand focus back to
        this.gui.Hide()
        try this.wvc.IsVisible := false    ; lets WebView2 throttle while hidden
        this.shown := false
        this.saveUrl()
        if refocusGame
            this.refocus()
        mins := Ini(this.section, "unloadMinutes", 10)
        if mins > 0
            SetTimer(this.unloadFn, -mins * 60000)
    }

    togglePin() {
        if this.windowMode && this.shown
            return                              ; pinning is for the panel over the game
        if this.pinned {
            this.show()          ; unpin -> back to interactive
            return
        }
        if !this.shown
            this.show()
        this.setPinned(true)
        SetTimer(this.watchFn, 0)
        this.refocus()
    }

    ; back to the game, or without it to the window the overlay was opened from
    refocus() {
        if FocusWarcraft()
            return
        if this.prevWin && WinExist("ahk_id " this.prevWin)
            try WinActivate("ahk_id " this.prevWin)
    }

    setPinned(on) {
        if !this.gui || this.pinned = on
            return
        this.pinned := on
        s := this.get()
        WinSetExStyle((on ? "+" : "-") "0x20", this.gui)    ; WS_EX_TRANSPARENT: clicks go to the game
        this.applyOpacity(on ? s.pinOpacity : s.opacity)
    }

    applyOpacity(pct) {
        pct := Max(20, Min(100, pct))
        WinSetTransparent(pct >= 100 && !this.pinned ? "Off" : Round(pct * 2.55), this.gui)
    }

    ; hide when focus moves to the game or another app (not to our own
    ; dialogs, e.g. the tracker's file picker, or WebView2 popups)
    watchFocus() {
        if !this.shown || this.pinned
            return
        a := WinExist("A")
        if !a || a = this.gui.Hwnd
            return
        try {
            if WinGetPID("ahk_id " a) = ProcessExist()
                return
            if WinGetProcessName("ahk_id " a) = "msedgewebview2.exe"
                return
            if DllCall("GetWindow", "ptr", a, "uint", 4, "ptr") = this.gui.Hwnd    ; GW_OWNER
                return
        }
        this.hide(false)
    }

    ; -- layout --------------------------------------------------------------
    ; Docks to the WC3 client area (or the work area of the screen under the
    ; mouse when the game isn't running).
    target(screenOnly := false) {
        if !screenOnly && WinExist(WarcraftIII) && WinGetMinMax(WarcraftIII) != -1 {
            WinGetClientPos(&x, &y, &w, &h, WarcraftIII)
            if w > 200
                return { x: x, y: y, w: w, h: h }
        }
        CoordMode("Mouse", "Screen")
        MouseGetPos(&mx, &my)
        loop MonitorGetCount() {
            MonitorGetWorkArea(A_Index, &l, &t, &r, &b)
            if mx >= l && mx < r && my >= t && my < b
                return { x: l, y: t, w: r - l, h: b - t }
        }
        MonitorGetWorkArea(MonitorGetPrimary(), &l, &t, &r, &b)
        return { x: l, y: t, w: r - l, h: b - t }
    }

    applyLayout() {
        s := this.get(), t := this.target()
        if s.side = "full" {
            x := t.x, w := t.w
        } else {
            w := s.width ? s.width : Round(t.w * 0.45)
            w := Max(Min(w, t.w), Min(OverlayPanel.MIN_W, t.w))
            x := s.side = "left" ? t.x : t.x + t.w - w
        }
        h := s.height ? Max(Min(s.height, t.h), Min(OverlayPanel.MIN_H, t.h)) : t.h     ; from the top down
        this.gui.Move(x, t.y, w, h)
        this.layoutChildren(w, h)
        this.applyOpacity(this.pinned ? s.pinOpacity : s.opacity)
    }

    layoutChildren(w, h) {
        g := OverlayPanel.GRIP, side := Ini(this.section, "side", "right")
        full := side = "full" || this.windowMode
        gx := side = "left" ? w - g : 0
        docked := !this.windowMode
        this.grip.Move(gx, 0, g, h)
        this.grip.Visible := !full
        this.gripH.Move(0, h - g, w, g)         ; the bottom edge: the panel's height (also when it's full width)
        this.gripH.Visible := docked
        left := full || side = "left" ? 0 : g
        right := full || side != "left" ? w : w - g
        rc := Buffer(16)
        NumPut("int", left, "int", 0, "int", right, "int", docked ? h - g : h, rc)
        try this.wvc.Bounds := rc
    }

    ; drag a grip to resize: the inner edge's width or the bottom edge's height, saved when you let go
    onLButtonDown(wParam, lParam, msg, hwnd) {
        if this.gripH && hwnd = this.gripH.Hwnd
            return this.dragHeight()
        if !this.grip || hwnd != this.grip.Hwnd
            return
        CoordMode("Mouse", "Screen")
        this.gui.GetPos(&x, &y, &w, &h)
        left := Ini(this.section, "side", "right") = "left"
        t := this.target()
        while GetKeyState("LButton", "P") {
            MouseGetPos(&mx)
            nw := left ? mx - x : x + w - mx
            nw := Max(OverlayPanel.MIN_W, Min(t.w, nw))
            this.gui.Move(left ? x : x + w - nw, , nw)
            this.layoutChildren(nw, h)
            Sleep(15)
        }
        this.gui.GetPos(, , &w)
        SetIni(w, this.section, "width")
        return 0
    }

    dragHeight() {
        CoordMode("Mouse", "Screen")
        this.gui.GetPos(&x, &y, &w, &h)
        t := this.target()
        while GetKeyState("LButton", "P") {
            MouseGetPos(, &my)
            nh := Max(Min(OverlayPanel.MIN_H, t.h), Min(t.y + t.h - y, my - y))
            this.gui.Move(, , , nh)
            this.layoutChildren(w, nh)
            Sleep(15)
        }
        this.gui.GetPos(, , , &h)
        SetIni(h >= t.h ? 0 : h, this.section, "height")          ; dragged back down to the bottom: full height again
        return 0
    }

    onSetCursor(wParam, lParam, msg, hwnd) {
        if this.gripH && wParam = this.gripH.Hwnd {
            DllCall("SetCursor", "ptr", DllCall("LoadCursor", "ptr", 0, "ptr", 32645, "ptr"))   ; IDC_SIZENS
            return true
        }
        if this.grip && wParam = this.grip.Hwnd {
            DllCall("SetCursor", "ptr", DllCall("LoadCursor", "ptr", 0, "ptr", 32644, "ptr"))   ; IDC_SIZEWE
            return true
        }
    }

    ; -- WebView lifetime ----------------------------------------------------
    ensure() {
        if this.wv
            return true
        if !FileExist(this.updater.appDir "\index.html") {
            if Dialog("The overlay's offline copy of the TWRPG site isn't installed yet. Download it now? (about 10 MB)", "Overlay data", ["Download", "Not now"]) = "Download"
                this.runUpdate(true)
            if !FileExist(this.updater.appDir "\index.html")
                return false
        }
        try {
            this.build()
            return true
        } catch as e {
            this.unload()
            Dialog("WebView2 said: " e.Message "`n`nIs the Microsoft Edge WebView2 Runtime installed?", "Overlay couldn't start")
            return false
        }
    }

    build() {
        g := Gui("+AlwaysOnTop -Caption +ToolWindow -DPIScale", "TWRPG - TW Companion")
        g.BackColor := "0C0D10"
        g.OnEvent("Close", (*) => this.hide())
        g.OnEvent("Size", ObjBindMethod(this, "onSize"))
        this.windowMode := false
        this.grip := g.AddText("x0 y0 w" OverlayPanel.GRIP " h100 Background30343E")
        this.gripH := g.AddText("x0 y94 w100 h" OverlayPanel.GRIP " Background30343E")
        this.gui := g
        g.Show("Hide w800 h600")

        dataDir := A_AppData "\tw-companion\webview"
        DirCreate(dataDir)
        ; the loader DLL by full path: a compiled companion has no script folder of
        ; its own for WebView2.ahk to look next to
        dll := A_ScriptDir "\lib\WebView2\" (A_PtrSize * 8) "bit\WebView2Loader.dll"
        this.wvc := WebView2.create(g.Hwnd, , 0, dataDir, "", 0, dll)
        try this.wvc.DefaultBackgroundColor := 0x100D0CFF    ; site --bg #0C0D10 (bytes A,R,G,B): no white flash
        z := Ini(this.section, "zoom", "")
        if z
            this.wvc.ZoomFactor := z + 0
        this.wvc.add_ZoomFactorChanged((c, *) => SetIni(Round(c.ZoomFactor, 2), this.section, "zoom"))

        wv := this.wv := this.wvc.CoreWebView2
        st := wv.Settings
        st.IsStatusBarEnabled := false
        wv.SetVirtualHostNameToFolderMapping(OverlayPanel.HOST, this.updater.webDir, WebView2.HOST_RESOURCE_ACCESS_KIND.ALLOW)
        wv.add_WebMessageReceived((s, args) => this.onMessage(args.TryGetWebMessageAsString(), OverlayPanel.SourceOf(args, wv)))
        wv.add_NewWindowRequested(ObjBindMethod(this, "onNewWindow"))
        wv.add_ProcessFailed((*) => SetTimer(() => (this.hide(false), this.unload()), -10))
        wv.Navigate(this.startUrl())
    }

    unload() {
        SetTimer(this.watchFn, 0)
        if this.shown
            return
        this.saveUrl()
        try this.wvc.Close()
        try this.gui.Destroy()
        this.gui := 0, this.wvc := 0, this.wv := 0, this.grip := 0, this.gripH := 0
        this.ready := false, this.pinned := false
    }

    startUrl() {
        u := Ini(this.section, "lastUrl", "")
        return InStr(u, "https://" OverlayPanel.HOST "/TWC/") = 1 ? u : OverlayPanel.HOME
    }

    saveUrl() {
        try {
            u := this.wv.Source
            if InStr(u, "https://" OverlayPanel.HOST "/TWC/") = 1
                SetIni(u, this.section, "lastUrl")
        }
    }

    onNewWindow(sender, args) {
        args.Handled := true
        this.openExternal(args.Uri)
    }

    openExternal(url) {
        if RegExMatch(url, "i)^https?://") {
            if this.shown && !this.pinned
                this.hide(false)
            Run(url)
        }
    }

    ; -- page <-> AHK messages -----------------------------------------------
    ; the page that sent a message (the event's own, else the frame's)
    static SourceOf(args, wv) {
        try return args.Source
        try return wv.Source
        return ""
    }
    ; only the companion's own page (https://twc.local/TWC/) is listened to: a page it navigated to by some
    ; other way can't ask for anything (a security check, 2026-10-31)
    onMessage(msg, src := "") {
        if src != "" && InStr(src, "https://" OverlayPanel.HOST "/TWC/") != 1 {
            static told := 0
            if told++ < 3
                DebugLog("overlay: a message from " SubStr(src, 1, 80) " ignored (not the companion's page)")
            return
        }
        if msg = "ready" {
            this.ready := true
            this.post({ type: "version", version: this.updater.localVersion(), pickfile: 1 })   ; pickfile: see pickFile
            for m in this.pending
                this.post(m)
            this.pending := []
        } else if msg = "hide" {
            if !this.windowMode                 ; Esc in the page: closes the panel, not the window
                this.hide()
        } else if msg = "update" {
            SetTimer(() => this.runUpdate(true), -10)
        } else if InStr(msg, "open|") = 1 {
            this.openExternal(SubStr(msg, 6))
        } else if msg = "pickfile" {
            SetTimer(() => this.pickFile(), -10)
        }
    }

    ; the tracker's "choose a save file", shown by the companion: WebView2's own picker opened
    ; nothing in the overlay (Elu's report and the user's, 2026-12-28; the companion runs as
    ; administrator, and a WebView2 page outside it opened its picker fine). Answers { type: "file" }
    ; with name + text, cancelled, or error. Starts in the loader's save folder.
    pickFile() {
        dir := ""
        try dir := loader.folder
        try {
            this.gui.Opt("+OwnDialogs")
            path := FileSelect(1, dir, "Choose a TWRPG save file", "Save files (*.txt)")
            if path = ""
                return this.post({ type: "file", cancelled: 1 })
            text := FileRead(path, "UTF-8")
        } catch as e {
            try DebugLog("overlay: the file picker failed: " e.Message)
            return this.post({ type: "file", error: e.Message })
        }
        SplitPath(path, &name)
        this.post({ type: "file", name: name, text: text })
    }

    post(obj) {
        if !this.wv || !this.ready {
            this.pending.Push(obj)
            return
        }
        try this.wv.PostWebMessageAsJson(JsonObj(obj))
    }

    ; -- updates -------------------------------------------------------------
    ; manual: started by a button (report "up to date"/errors); otherwise a
    ; background check on startup that only speaks up when there's news.
    runUpdate(manual := false, install := true) {
        if this.updating
            return
        this.updating := true
        try {
            this.postUpdate("checking", manual)
            r := this.updater.check()
            if r.state = "error" {
                this.postUpdate("error", manual, { message: r.message })
                if manual
                    Toast(r.message, "error")
                return
            }
            if r.state = "current" {
                this.postUpdate("current", manual)
                if manual
                    Toast("Overlay data is up to date")
                return
            }
            if !install {
                this.postUpdate("available", manual, { version: r.version })
                Toast("TWRPG overlay data update available - open the overlay or Settings to install")
                return
            }
            this.postUpdate("downloading", manual, { done: 0, total: r.changed })
            onProgress(done, total) {
                this.postUpdate("downloading", manual, { done: done, total: total })
                Toast("Updating overlay data  " done " / " total, "", 0)
            }
            res := this.updater.apply(onProgress, () => this.releaseFiles())
            HideToast()
            if !res.ok {
                this.postUpdate("error", manual, { message: res.message })
                Toast(res.message, "error")
                this.reloadPage()
                return
            }
            this.reloadPage()
            this.post({ type: "version", version: res.version })
            this.postUpdate("current", true)
            Toast("Overlay data updated (" res.version ")")
        } finally {
            this.updating := false
        }
    }

    postUpdate(state, manual, extra := 0) {
        m := { type: "update", state: state, manual: manual ? 1 : 0 }
        if extra
            for k, v in extra.OwnProps()
                m.%k% := v
        if this.wv
            this.post(m)
    }

    ; leave the page so nothing in web\TWC is in use during the folder swap
    releaseFiles() {
        if !this.wv
            return
        this.saveUrl()
        this.ready := false
        try this.wv.Navigate("about:blank")
        Sleep(400)
    }

    reloadPage() {
        if this.wv && this.wv.Source = "about:blank"
            this.wv.Navigate(this.startUrl())
    }

    startupCheck() {
        s := this.get()
        if s.checkOnStart
            this.runUpdate(false, s.autoInstall && !this.shown)
    }
}

; flat object -> JSON (strings and numbers only, which is all we post)
JsonObj(obj) {
    out := ""
    for k, v in obj.OwnProps()
        out .= (out = "" ? "" : ",") JsonStr(k) ":" (IsNumber(v) ? v : JsonStr(v))
    return "{" out "}"
}
JsonStr(s) {
    s := StrReplace(s, "\", "\\")
    s := StrReplace(s, '"', '\"')
    s := StrReplace(s, "`n", "\n")
    s := StrReplace(s, "`r", "\r")
    s := StrReplace(s, "`t", "\t")
    loop 31                                     ; any other control character (a save file's text goes through here)
        if InStr(s, Chr(A_Index))
            s := StrReplace(s, Chr(A_Index), Format("\u{:04x}", A_Index))
    return '"' s '"'
}
