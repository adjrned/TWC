#Requires AutoHotkey v2.0
; ============================================================================
;  GameDisplayEngine - widescreen and FPS unlock on 1.28f, through the game
;  module (shared memory layout 7; both run on the game's thread, as WFE's).
;  Widescreen (WFE's WIDESCREEN): the world isn't stretched sideways on a
;  wide window, you see more of it (the camera's projection is narrowed by
;  the window's shape; the 2D UI stays the game's 4:3 one). FPS unlock: the game's frame limiter is
;  switched off and its frame limit setting raised to the limit here (64 at
;  least), and vsync off (WFE's ISVSYNC off: the game always presented at the
;  vertical blank, held to the refresh rate with a frame of input lag; its
;  device is reset for it); turning it off puts them back.
;  Both off by default (ini [Display] widescreen, fps, fpsLimit).
;  Also, on the same path: the lobby latency of games you host (WC3 page >
;  Hosting; WFE's [DELAY]): the game's LAN, single player and Battle.net
;  latency getters return the ms set here. Off by default (ini [Hosting]
;  latency, latencyMs). And their start countdown (WFE's [DELAY] GAMESTART):
;  the seconds set here instead of the game's 6 (ini [Hosting] countdown,
;  countdownSecs, 0 by default as WFE's).
;  And hiding the UI (layout 10, WFE's INTERFACE keys for the parts it hides
;  with their own calls): one switch, as WFE looks with its UI hidden: the
;  console's black background goes (the world shows through), and the time
;  of day, upper menu bar, resource bar, idle workers and buff bar with it; the
;  minimap, portrait, command card and inventory stay; the upper menu bar's
;  buttons can stay too ([Display] hideMenu 0). Off by default (ini
;  [Display] hideUi).
;  And the widescreen UI layout (layout 14, WFE's Upgraded UI): on a wide
;  window the module lays the UI frames out again as WFE does, so the 4:3 UI
;  isn't stretched. Off by default ([Display] wideUi); the buff bar can be
;  raised over the console as WFE's ISUPGRADEDBUFFBAR ([Display] buffBarUp).
; ============================================================================
class GameDisplayEngine {
    section := "Display"
    static LIMITS := [120, 144, 165, 200, 240, 300]
    static LATENCIES := [25, 50, 75, 100, 150, 200]
    ; the module's uiHide bits, in order; HIDE: the ones the switch hides (all but the minimap and the
    ; buff bar: WFE hides the bar with its UI, but the game shows it again by itself as it refreshes it,
    ; so every 1.5 s pass hid it again and the buffs flickered on a beat; the user, 2026-10-29)
    static PARTS := ["Time of day", "Minimap", "Upper menu bar", "Resource bar", "Idle workers", "The console's background", "Buff bar"]
    static HIDE := 0x3D

    __New(gameModule) {
        this.gm := gameModule
        this.tickFn := ObjBindMethod(this, "push")
        SetTimer(this.tickFn, 1000)
    }
    widescreen => Integer(Ini(this.section, "widescreen", 0))
    setWidescreen(on) {
        SetIni(on ? 1 : 0, this.section, "widescreen")
        this.push()
    }
    fps => Integer(Ini(this.section, "fps", 0))
    setFps(on) {
        SetIni(on ? 1 : 0, this.section, "fps")
        this.push()
    }
    fpsLimit => Integer(Ini(this.section, "fpsLimit", 200))
    ; the next limit up (wrapping back to the lowest)
    cycleLimit() {
        cur := this.fpsLimit, next := GameDisplayEngine.LIMITS[1]
        for v in GameDisplayEngine.LIMITS
            if v > cur {
                next := v
                break
            }
        SetIni(next, this.section, "fpsLimit")
        this.push()
    }
    limitLabel => "Limit " this.fpsLimit
    ; typed or slid (64-1000; false if it isn't a number)
    setFpsLimit(v) {
        if !IsNumber(v)
            return false
        SetIni(Round(Min(Max(v + 0, 64), 1000)), this.section, "fpsLimit")
        this.push()
        return true
    }
    latency => Integer(Ini("Hosting", "latency", 0))
    setLatency(on) {
        SetIni(on ? 1 : 0, "Hosting", "latency")
        this.push()
    }
    latencyMs => Integer(Ini("Hosting", "latencyMs", 50))
    cycleLatency() {
        cur := this.latencyMs, next := GameDisplayEngine.LATENCIES[1]
        for v in GameDisplayEngine.LATENCIES
            if v > cur {
                next := v
                break
            }
        SetIni(next, "Hosting", "latencyMs")
        this.push()
    }
    latencyLabel => this.latencyMs " ms"
    ; typed or slid (5-1000 ms)
    setLatencyMs(v) {
        if !IsNumber(v)
            return false
        SetIni(Round(Min(Max(v + 0, 5), 1000)), "Hosting", "latencyMs")
        this.push()
        return true
    }
    setHideMenu(on) {
        SetIni(on ? 1 : 0, this.section, "hideMenu")
        this.push()
    }
    setBuffBarUp(on) {
        SetIni(on ? 1 : 0, this.section, "buffBarUp")
        this.push()
    }
    ; the game start countdown of games you host (WFE's [DELAY] GAMESTART): layout 17, ini [Hosting] countdown, countdownSecs
    countdown => Integer(Ini("Hosting", "countdown", 0))
    setCountdown(on) {
        SetIni(on ? 1 : 0, "Hosting", "countdown")
        this.push()
    }
    countdownSecs {
        get {
            v := Ini("Hosting", "countdownSecs", 0)
            return IsNumber(v) ? Min(Max(v + 0, 0), 6) : 0
        }
    }
    ; typed or slid: 0-6 s, tenths (false if it isn't a number)
    setCountdownSecs(v) {
        if !IsNumber(v)
            return false
        SetIni(Round(Min(Max(v + 0, 0), 6), 1), "Hosting", "countdownSecs")
        this.push()
        return true
    }
    countdownLabel => "Countdown: " SecsText(this.countdownSecs) " s"
    countdownStatus() {
        if !this.countdown
            return "Off"
        if (w := this.moduleWait(17)) != ""
            return w
        v := this.gm.live(), st := NumGet(v, Shm.csState, "uint"), own := NumGet(v, Shm.csGame, "float")
        return st = 1 ? "On · games you host start " SecsText(this.countdownSecs) " s after Start Game" (own ? " (the game's own: " SecsText(own) " s)" : "")
            : st = 3 ? "On · refused by the module's checks (see the log)" : "On · waiting for the game"
    }
    hideUi => Integer(Ini(this.section, "hideUi", 0))
    hideMenu => Integer(Ini(this.section, "hideMenu", 1))
    toggleHideMenu() {
        SetIni(this.hideMenu ? 0 : 1, this.section, "hideMenu")
        this.push()
    }
    menuLabel => this.hideMenu ? "Menu buttons: hidden" : "Menu buttons: shown"
    hideMask => this.hideMenu ? GameDisplayEngine.HIDE : GameDisplayEngine.HIDE & ~4
    ; WFE's widescreen UI layout (its Upgraded UI): layout 14, ini [Display] wideUi
    wideUi => Integer(Ini(this.section, "wideUi", 0))
    setWideUi(on) {
        SetIni(on ? 1 : 0, this.section, "wideUi")
        this.push()
    }
    ; WFE's [BUFFUI] ISUPGRADEDBUFFBAR with it: the buff bar raised over the console (ulOn bit 2)
    buffBarUp => Integer(Ini(this.section, "buffBarUp", 1))       ; raised by default: buffs above the unit's name, as WFE's (the user's pick)
    toggleBuffBarUp() {
        SetIni(this.buffBarUp ? 0 : 1, this.section, "buffBarUp")
        this.push()
    }
    buffBarLabel => this.buffBarUp ? "Buff bar: raised" : "Buff bar: in place"
    wideUiStatus() {
        if !this.wideUi
            return "Off"
        if (w := this.moduleWait(14)) != ""
            return w
        v := this.gm.live(), st := NumGet(v, Shm.ulState, "uint")
        return st = 1 ? "On · " NumGet(v, Shm.ulCount, "uint") " frames laid out for the wide window"
            : st = 2 ? "On · waits for a game in a wide window (4:3 is left as it is)"
            : st = 3 ? "On · refused by the module's checks (see the log)" : "On · waiting for the game"
    }
    ; WFE's Slim Cursor: layout 46, ini [Display] slimCursor (the Widescreen card)
    slimCursor => Integer(Ini(this.section, "slimCursor", 0))
    setSlimCursor(on) {
        SetIni(on ? 1 : 0, this.section, "slimCursor")
        this.push()
    }
    slimCursorStatus() {
        if !this.slimCursor
            return "Off"
        if (w := this.moduleWait(46)) != ""
            return w
        st := NumGet(this.gm.live(), Shm.csrState, "uint")
        return st = 1 ? "On · the cursor isn't stretched" : st = 2 ? "On · waits for a wide window (4:3 is left as it is)"
            : st = 3 ? "On · refused by the module's checks (see the log)" : "On · waiting for the game"
    }
    ; the inventory cover off (WFE's [INTERFACE] ISINVENTORYCOVER unticked): layout 46, ini [Display]
    ; coverOff (the Hide the UI card's Options, whatever its switch is)
    coverOff => Integer(Ini(this.section, "coverOff", 0))
    setCoverOff(on) {
        SetIni(on ? 1 : 0, this.section, "coverOff")
        this.push()
    }
    coverStatus() {
        if !this.coverOff
            return ""
        if (w := this.moduleWait(46)) != ""
            return "the inventory cover " StrReplace(w, "On · ")
        st := NumGet(this.gm.live(), Shm.icState, "uint")
        return st = 1 ? "the inventory cover removed" : st = 3 ? "the inventory cover refused (see the log)" : "the inventory cover: waiting for a game"
    }
    ; fast menus (WFE's Fast Menu): layout 16, ini [Display] fastMenu
    fastMenu => Integer(Ini(this.section, "fastMenu", 0))
    setFastMenu(on) {
        SetIni(on ? 1 : 0, this.section, "fastMenu")
        this.push()
    }
    fastMenuStatus() {
        fr := this.toFront ? " · brings the game to the front when one starts" : ""
        if !this.fastMenu
            return "Off" fr
        if (w := this.moduleWait(16)) != ""
            return w
        st := NumGet(this.gm.live(), Shm.fmState, "uint")
        return st = 1 ? "On · the menus switch at once" fr
            : st = 3 ? "On · refused by the module's checks (see the log)" : "On · waiting for the game"
    }
    ; WFE's Loading Notification: when a game starts (the module sees the game UI appear) while Warcraft III
    ; is in the background or minimised, it's brought to the front. Ini [Display] toFront, off by default;
    ; the Fast Menu card's Options, on its own. Checked once a second (push's timer)
    toFront => Integer(Ini(this.section, "toFront", 0))
    setToFront(on) => SetIni(on ? 1 : 0, this.section, "toFront")
    frontFn := (*) => GameDisplayEngine.BringToFront()  ; (the checks swap it: no window is activated there. A lambda:
                                                        ; the bare static method, called as f(), had no 'this' and threw)
    static BringToFront(*) {
        try {
            if WinGetMinMax(WarcraftIII) = -1
                WinRestore(WarcraftIII)
            WinActivate(WarcraftIII)
        }
    }
    ; (a start: the game UI after at least 5 s without it, so a moment's odd read in a game never counts; nothing
    ; at the companion's own start, mid-game)
    frontWatch() {
        static was := -1, outSince := 0
        if this.HasProp("frontReset")                                   ; (the checks: start over)
            was := -1, outSince := 0, this.DeleteProp("frontReset")
        v := this.gm.enabled ? this.gm.live() : 0
        now := v && NumGet(v, Shm.qcState, "uint") = 1                 ; 1: the game UI is there (a game)
        if !now && was != 0
            outSince := A_TickCount
        started := was = 0 && now && A_TickCount - outSince >= 5000
        was := now ? 1 : 0
        if !started || !this.toFront || !WinExist(WarcraftIII) || WinActive(WarcraftIII)
            return false
        (f := this.frontFn)()
        DebugLog("bring to front: a game started with Warcraft III in the background")
        return true
    }
    ; the name tip over the unit under the mouse hidden (WFE's Hero Overhead Tip off): layout 26, ini [Display] unitNames
    unitNames => Integer(Ini(this.section, "unitNames", 0))
    setUnitNames(on) {
        SetIni(on ? 1 : 0, this.section, "unitNames")
        this.push()
    }
    unitNamesStatus() {
        if !this.unitNames
            return "Off · the game shows the name over the unit under the mouse"
        if (w := this.moduleWait(26)) != ""
            return w
        st := NumGet(this.gm.live(), Shm.utState, "uint")
        return st = 1 ? "On · no name over the unit under the mouse"
            : st = 3 ? "On · refused by the module's checks (see the log)" : "On · waiting for the game"
    }
    ; detailed tooltips (the info panel's damage / armor icons): layout 15, ini [Display] tooltips
    tooltips => Integer(Ini(this.section, "tooltips", 0))
    setTooltips(on) {
        SetIni(on ? 1 : 0, this.section, "tooltips")
        this.push()
    }
    tooltipsStatus() {
        if !this.tooltips
            return "Off"
        if (w := this.moduleWait(15)) != ""
            return w
        st := NumGet(this.gm.live(), Shm.ttState, "uint")
        return st = 1 ? "On · hover the damage or armor icon"
            : st = 3 ? "On · refused by the module's checks (see the log)" : "On · waiting for the game"
    }
    setHideUi(on) {
        SetIni(on ? 1 : 0, this.section, "hideUi")
        this.push()
    }
    ; a bigger buff bar: the bar and its icons times the game's size (layout 23, ini [Display] buffBar, buffBarScale 1-2)
    buffBar => Integer(Ini(this.section, "buffBar", 0))
    buffBarScale => Min(Max(Float(Ini(this.section, "buffBarScale", 1.5)), 1), 2)
    setBuffBar(on) {
        SetIni(on ? 1 : 0, this.section, "buffBar")
        this.push()
    }
    setBuffBarScale(v) => IsNumber(v) && (SetIni(Round(Min(Max(v + 0, 1), 2), 2), this.section, "buffBarScale"), this.push(), true)
    buffBarStatus() {
        if !this.buffBar
            return "Off"
        if (w := this.moduleWait(23)) != ""
            return w
        st := NumGet(this.gm.live(), Shm.bbState, "uint"), k := RTrim(RTrim(Format("{:.2f}", this.buffBarScale), "0"), ".")
        return st = 1 ? "On · x" k (this.wideUi ? " (with Wide UI)" : "")
            : st = 3 ? "On · refused by the module's checks (see the log)" : "On · waiting for the game"
    }

    ; the switches to the module in the running game (once a second, and on changes)
    push() {
        this.frontWatch()
        if !(v := this.gm.live()) || NumGet(v, Shm.layout, "uint") < 7
            return
        NumPut("uint", this.fpsLimit, v, Shm.fpsLimit)
        NumPut("uint", this.fps && this.gm.enabled ? 1 : 0, v, Shm.fpsOn)
        NumPut("uint", this.widescreen && this.gm.enabled ? 1 : 0, v, Shm.wsOn)   ; the module leaves it to another widescreen mod that's there (state 4)
        if NumGet(v, Shm.layout, "uint") < 9
            return
        NumPut("uint", this.latencyMs, v, Shm.latMs)
        NumPut("uint", this.latency && this.gm.enabled ? 1 : 0, v, Shm.latOn)
        if NumGet(v, Shm.layout, "uint") < 10
            return
        NumPut("uint", this.hideUi && this.gm.enabled ? this.hideMask : 0, v, Shm.uiHide)
        if NumGet(v, Shm.layout, "uint") >= 14
            NumPut("uint", this.wideUi && this.gm.enabled ? 1 | (this.buffBarUp ? 2 : 0) : 0, v, Shm.ulOn)
        if NumGet(v, Shm.layout, "uint") >= 15
            NumPut("uint", this.tooltips && this.gm.enabled ? 1 : 0, v, Shm.ttOn)
        if NumGet(v, Shm.layout, "uint") >= 16
            NumPut("uint", this.fastMenu && this.gm.enabled ? 1 : 0, v, Shm.fmOn)
        if NumGet(v, Shm.layout, "uint") >= 17 {
            NumPut("float", this.countdownSecs, v, Shm.csSecs)
            NumPut("uint", this.countdown && this.gm.enabled ? 1 : 0, v, Shm.csOn)
        }
        if NumGet(v, Shm.layout, "uint") >= 23
            NumPut("float", this.buffBar && this.gm.enabled ? this.buffBarScale : 0, v, Shm.bbScale)
        if NumGet(v, Shm.layout, "uint") >= 26
            NumPut("uint", this.unitNames && this.gm.enabled ? 1 : 0, v, Shm.utOn)
        if NumGet(v, Shm.layout, "uint") >= 35          ; the raise without the Widescreen UI too (with it, ulOn bit 2)
            NumPut("uint", this.buffBarUp && this.gm.enabled ? 1 : 0, v, Shm.bbUp)
        if NumGet(v, Shm.layout, "uint") >= 46 {
            NumPut("uint", this.slimCursor && this.gm.enabled ? 1 : 0, v, Shm.csrOn)
            NumPut("uint", this.coverOff && this.gm.enabled ? 1 : 0, v, Shm.icOn)
        }
    }

    ; the common part of both status lines ("" = the module is there to ask)
    moduleWait(layout := 7) {
        if !this.gm.enabled
            return "On · needs the game module (top of this page)"
        s := this.gm.state()
        if !WinExist(WarcraftIII) || !s.loaded
            return "On · starts with a 1.28f game"
        if s.layout < layout
            return "On · the game has an older module loaded: restart the game"
        if !s.live || s.probe != 1
            return "On · the module isn't ready"
        return ""
    }
    wsStatus() {
        if !this.widescreen
            return "Off"
        if (w := this.moduleWait()) != ""
            return w
        st := NumGet(this.gm.live(), Shm.wsState, "uint")
        return st = 1 ? "On · the world fits the window" : st = 2 ? "On · waiting for the game window"
            : st = 4 ? "On · another widescreen mod (e.g. RenderEdge's mix file) already does it: left to it"
            : st = 3 ? "On · refused by the module's checks (see the log)" : "On · waiting for the game"
    }
    ; the card's line: the switch's parts, and the inventory cover (on its own, whatever the switch is)
    hideStatus() {
        cv := this.coverStatus()
        if !this.hideUi
            return cv = "" ? "Off" : "Off · " cv
        if (w := this.moduleWait(10)) != ""
            return w
        st := NumGet(this.gm.live(), Shm.uiState, "uint"), names := []
        for i, n in GameDisplayEngine.PARTS
            if st & (1 << (i - 1))
                names.Push(StrLower(n))
        s := st & 0x80000000 ? "On · a part was refused by the module's checks (see the log)"
            : names.Length ? "On · hidden: " Join(", ", names*) : "On · waiting for a game"
        return cv = "" ? s : s " · " cv
    }
    latencyStatus() {
        if !this.latency
            return "Off"
        if (w := this.moduleWait(9)) != ""
            return w
        v := this.gm.live(), st := NumGet(v, Shm.latState, "uint")
        own := st = 1 ? " (the game's own: LAN " NumGet(v, Shm.latGame, "int") ", Battle.net " NumGet(v, Shm.latGame + 8, "int") ")" : ""
        return st = 1 ? "On · " this.latencyMs " ms in games you host" own
            : st = 3 ? "On · refused by the module's checks (see the log)" : "On · waiting for the game"
    }
    fpsStatus() {
        if !this.fps
            return "Off"
        if (w := this.moduleWait()) != ""
            return w
        v := this.gm.live(), st := NumGet(v, Shm.fpsState, "uint"), own := NumGet(v, Shm.fpsGameLimit, "uint")
        return st = 1 ? "On · unlocked up to " this.fpsLimit (own ? " (the game's own setting: " own ")" : "")
            : st = 3 ? "On · refused by the module's checks (see the log)" : "On · waiting for the game"
    }
}
