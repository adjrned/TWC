; The game command keys (engine\GameCommands.ahk) and the quickcast switches (RemapQcSwitch): no keys are
; sent and no game runs. A key set to Clear messages and Clear chat runs both (users, 2026-11-29: neither
; did); the game hook and Screen quickcast can both be off (users, 2026-11-29: the hook off showed Screen on).
TwcGameKeysRun() {
    global gameCmds, gameModule
    ; game commands: one hotkey for the shared key, both commands run in turn through a stand-in module
    IniWrite(1, iniFile, "Game", "clear")
    IniWrite("F7", iniFile, "GameKeys", "clearMessages"), IniWrite("f7", iniFile, "GameKeys", "clearChat"), IniWrite("F9", iniFile, "GameKeys", "multiboard")
    fns := Map()                                ; what bind() hands to Hotkey, per key (the real add() too)
    realAdd := GameCommandsEngine.Prototype.add
    gameCmds.DefineProp("add", { call: (self, hk, fn, cond) => (fns[hk] := fn, realAdd(self, hk, fn, cond)) })
    gameCmds.bind()
    gameCmds.DeleteProp("add")
    hks := []
    for b in gameCmds.bound
        hks.Push(b.hk)
    sent := []
    keepGm := gameCmds.gm
    gameCmds.gm := { command: (self, cmd, arg := 0) => (sent.Push(cmd), sent.Length), commandWait: (self, seq, ms) => 1 }
    if fns.Has("$F7")
        fns["$F7"]()                            ; the key pressed: its callback, no key sent
    gameCmds.gm := keepGm
    TwcCheck(hks.Length = 2 && fns.Has("$F7") && fns.Has("$F9") && sent.Length = 2 && sent[1] = 1 && sent[2] = 2,
        "one key (F7 / f7) for Clear messages and Clear chat: one hotkey (" Join(", ", hks*) "), both commands sent in turn (" Join(", ", sent*) ")")
    ; the chat / messages hidden (layout 52): the toggle key (sharing F9 with the multiboard: both run), what's picked
    ; pushed to a stand-in module's memory, nothing with the switch off or an older module
    mem := Buffer(Shm.size, 0), NumPut("uint", 52, mem, Shm.layout)
    gameCmds.gm := { enabled: 1, state: (self) => { live: 1, probe: 1, layout: 52, loaded: 1 }, live: (self) => mem.Ptr, command: (self, cmd, arg := 0) => (sent.Push(cmd), sent.Length), commandWait: (self, seq, ms) => 1 }
    IniWrite("F9", iniFile, "GameKeys", "hideToggle"), IniDelete(iniFile, "Game", "hidden"), IniDelete(iniFile, "Game", "hideWhat")
    fns := Map(), gameCmds.DefineProp("add", { call: (self, hk, fn, cond) => (fns[hk] := fn, realAdd(self, hk, fn, cond)) })
    gameCmds.bind(), gameCmds.DeleteProp("add")
    m0 := NumGet(mem, Shm.mhOn, "uint"), sent := []
    fns["$F9"](), m1 := NumGet(mem, Shm.mhOn, "uint"), multi := sent.Length = 1 && sent[1] = 3
    gameCmds.setHideWhat(1), m2 := NumGet(mem, Shm.mhOn, "uint")
    gameCmds.setHideWhat(2), m3 := NumGet(mem, Shm.mhOn, "uint")
    fns["$F9"](), m4 := NumGet(mem, Shm.mhOn, "uint")
    gameCmds.setHidden(1), IniWrite(0, iniFile, "Game", "clear"), gameCmds.push(), m5 := NumGet(mem, Shm.mhOn, "uint")
    IniWrite(1, iniFile, "Game", "clear"), NumPut("uint", 51, mem, Shm.layout), NumPut("uint", 0, mem, Shm.mhOn), gameCmds.push(), m6 := NumGet(mem, Shm.mhOn, "uint")
    st := (NumPut("uint", 52, mem, Shm.layout), gameCmds.statusText())
    gameCmds.gm := keepGm
    TwcCheck(m0 = 0 && m1 = 3 && multi && m2 = 1 && m3 = 2 && m4 = 0 && m5 = 0 && m6 = 0 && InStr(st, "hide F9"),
        "hide / show: shown at first (" m0 "), the key hides chat and messages (" m1 ", the multiboard on the same key too), chat only " m2 ", messages only " m3 ", the key again: shown " m4 "; the switch off " m5 ", an older module " m6 "; '" st "'")
    IniDelete(iniFile, "Game", "hidden"), IniDelete(iniFile, "GameKeys", "hideToggle")
    IniWrite(0, iniFile, "Game", "clear"), gameCmds.bind()
    TwcCheck(gameCmds.bound.Length = 0, "the switch off: no keys bound")
    ; quickcast: the hook on (the default), Screen never set; hook off -> both off; Screen on -> the hook stays off; Screen off -> both off
    IniDelete(iniFile, "Quickcast", "screen"), gameModule.setQuickcast(true)
    a := [gameModule.quickcast, QuickcastScreenOn()]
    RemapQcSwitch("hook"), b := [gameModule.quickcast, QuickcastScreenOn()]
    RemapQcSwitch("screen"), c := [gameModule.quickcast, QuickcastScreenOn()]
    RemapQcSwitch("screen"), d := [gameModule.quickcast, QuickcastScreenOn()]
    RemapQcSwitch("hook"), e := [gameModule.quickcast, QuickcastScreenOn()]
    RemapQcSwitch("screen"), f := [gameModule.quickcast, QuickcastScreenOn()]
    st := (p) => p[1] "/" (p[2] ? 1 : 0)
    TwcCheck(st(a) = "1/0" && st(b) = "0/0" && st(c) = "0/1" && st(d) = "0/0" && st(e) = "1/0" && st(f) = "0/1",
        "quickcast hook / screen: " st(a) " -> hook off " st(b) " (both off) -> screen on " st(c) " -> screen off " st(d) " -> hook on " st(e) " -> screen on " st(f) " (one at a time)")
    gameModule.setQuickcast(true), IniDelete(iniFile, "Quickcast", "screen")
    TwcCheckDone()
}
SetTimer(TwcGameKeysRun, -7000)
