; The companion's side of the game module, against a stand-in: a buffer in the
; module's layout (engine\GameLayout.ahk) with every feature on and working,
; behind a "Warcraft III" window of our own (shown off screen, never
; activated, no keys sent; the injector is never run). Every status line must
; read its own field, and every push must land where the module reads it.
TwcModuleIni() {
    for sect, keys in Map("HealthBars", ["numbers", "mana", "portrait", "on", "colours"], "Display", ["widescreen", "fps", "hideUi", "wideUi", "tooltips", "fastMenu", "buffBar", "unitNames"], "Hosting", ["latency", "countdown"], "Timers", ["cooldowns", "buffs", "allies"])
        for key in keys
            IniWrite(1, iniFile, sect, key)
}
TwcModuleIni()
global twcShmBuf := Buffer(Shm.size, 0)

TwcModuleFill() {
    v := twcShmBuf.Ptr
    NumPut("uint", 0x54574331, v, Shm.magic), NumPut("uint", 32, v, Shm.layout), NumPut("uint", 7680, v, Shm.build)
    NumPut("uint", 1, v, Shm.status), NumPut("uint", 1, v, Shm.probe), NumPut("uint", 1, v, Shm.ui)
    for f in ["hbState", "hcState", "wsState", "fpsState", "latState", "stState", "itState", "hnState", "mbState", "prState", "ulState", "ttState", "fmState", "csState", "alState", "bbState", "utState"]
        NumPut("uint", 1, v, Shm.%f%)
    NumPut("uint", 3, v, Shm.uiState), NumPut("float", 0.004, v, Shm.hbDefHeight), NumPut("uint", 60, v, Shm.fpsGameLimit)
    NumPut("int", 100, v, Shm.latGame), NumPut("int", 250, v, Shm.latGame + 8)
    NumPut("uint", 12, v, Shm.hnCount), NumPut("uint", 5, v, Shm.mbCount), NumPut("float", 6, v, Shm.csGame)
    NumPut("float", 4.5, v, Shm.cdLeft), NumPut("uint", 1, v, Shm.buffCount), NumPut("uint", 1, v, Shm.buffFlags), NumPut("float", 9, v, Shm.buffLeft)
    ; your hero's buffs (layout 22): Inner Fire 4 s of 12 (positive, the game's name), an aura without a name
    NumPut("uint", 0x4870616C, v, Shm.hrHero), NumPut("uint", 1, v, Shm.hrAlive), NumPut("uint", 2, v, Shm.hrCount)
    NumPut("uint", 0x42696E66, v, Shm.hrId), NumPut("float", 4, v, Shm.hrLeft), NumPut("float", 12, v, Shm.hrTotal), NumPut("uint", 1 | 4 | 8, v, Shm.hrFlags)
    StrPut("Inner Fire", v + Shm.hrName, 48, "UTF-8")
    NumPut("uint", 0x42484164, v, Shm.hrId + 4), NumPut("uint", 1 | 2 | 4, v, Shm.hrFlags + 4)
}

TwcModuleRun() {
    fake := Gui("+ToolWindow", "Warcraft III")
    fake.Show("NA x-3000 y-3000 w200 h100")
    gameModule.DefineProp("check", { call: (*) => 0 })                  ; never inject
    gameModule.DefineProp("live", { call: (*) => (NumPut("uint", A_TickCount, twcShmBuf, Shm.heartbeat), twcShmBuf.Ptr) })
    TwcModuleFill()
    s := gameModule.state()
    TwcCheck(s.loaded && s.layout = 32 && s.live && s.probe = 1 && s.build = 7680, "state: loaded, layout 32, live, probe passed")
    TwcCheck(InStr(gameModule.statusText(), "check passed"), "module: " gameModule.statusText())
    t := gameModule.timers()
    hb := gameModule.heroBuffs()
    TwcCheck(hb && hb.hero = "Hpal" && hb.alive && hb.buffs.Length = 2 && hb.buffs[1].id = "Binf" && hb.buffs[1].name = "Inner Fire" && hb.buffs[1].left = 4
        && hb.buffs[1].positive && !hb.buffs[1].aura && hb.buffs[2].id = "BHad" && hb.buffs[2].aura && hb.buffs[2].name = "", "hero buffs: 'Hpal', Inner Fire 4 s, an aura")
    gameModule.heroWanted(true), hw1 := NumGet(twcShmBuf, Shm.hrWant, "uint"), gameModule.heroWanted(false)
    TwcCheck(hw1 = 1 && NumGet(twcShmBuf, Shm.hrWant, "uint") = 0, "heroWanted pushes hrWant")
    ; buff alerts by rawcode: watched from the hero's list, the label / the game's name, missing / running out
    TwcCheck(buffWatch.moduleReady() && buffWatch.addId("Binf", "Inner Fire") && buffWatch.addId("Bslo") && !buffWatch.addId("Binf") && !buffWatch.addId("Bi|f") && !buffWatch.addId("abc"),
        "addId: two rawcodes watched; again, a '|' or not 4 letters: refused")
    bl := buffWatch.buffs()
    TwcCheck(bl.Length = 2 && bl[1].id = "Binf" && bl[1].name = "" && bl[1].gname = "Inner Fire" && bl[2].gname = "", "saved as label|id|Binf|Inner Fire")
    hbw := buffWatch.heroBuffs(true), hw2 := NumGet(twcShmBuf, Shm.hrWant, "uint")
    missing := [], ending := []
    BuffWatchEngine.IdAlerts(bl, hbw, 5, missing, ending)
    TwcCheck(hw2 = 1 && missing.Length = 1 && missing[1] = "Bslo" && ending.Length = 1 && ending[1] = "Inner Fire 4 s", "alerts: 'Bslo missing', 'Inner Fire 4 s' (" Join(", ", missing*) " / " Join(", ", ending*) ")")
    buffWatch.rename(1, "IF"), buffWatch.rename(2, "Slow")
    missing := [], ending := [], BuffWatchEngine.IdAlerts(buffWatch.buffs(), hbw, 5, missing, ending)
    m2 := missing.Length ? missing[1] : "", e2 := ending.Length ? ending[1] : ""
    NumPut("uint", 0, twcShmBuf, Shm.hrAlive)
    missing := [], ending := [], BuffWatchEngine.IdAlerts(buffWatch.buffs(), gameModule.heroBuffs(), 5, missing, ending)
    TwcCheck(m2 = "Slow" && e2 = "IF 4 s" && !missing.Length && !ending.Length, "your labels win; the hero dead: no alerts")
    ; kept up (the module's hrFlags 16 / buffFlags 4: an aura in range): read, and never "running out"
    NumPut("uint", 1, twcShmBuf, Shm.hrAlive), NumPut("uint", 1 | 4 | 8 | 16, twcShmBuf, Shm.hrFlags)
    hk := gameModule.heroBuffs(), missing := [], ending := []
    BuffWatchEngine.IdAlerts(buffWatch.buffs(), hk, 5, missing, ending)
    NumPut("uint", 1 | 2 | 4, twcShmBuf, Shm.buffFlags), tk := gameModule.timers()
    TwcCheck(hk.buffs[1].keptUp && !ending.Length && tk.buffs[1].keptUp && tk.buffs[1].aura, "kept up (flags 16 / 4): read, and never 'running out' (" Join(", ", ending*) ")")
    NumPut("uint", 1 | 4 | 8, twcShmBuf, Shm.hrFlags), NumPut("uint", 1, twcShmBuf, Shm.buffFlags), NumPut("uint", 0, twcShmBuf, Shm.hrAlive)
    NumPut("uint", 1, twcShmBuf, Shm.hrAlive)
    TwcCheck(InStr(buffWatch.statusText(), "watching IF, Slow"), "buff alerts: " buffWatch.statusText())
    buffWatch.rename(1, ""), TwcCheck(buffWatch.buffs()[1].name = "" && InStr(buffWatch.statusText(), "watching Inner Fire"), "an empty label: the game's name again")
    buffWatch.heroBuffs(false)
    TwcCheck(NumGet(twcShmBuf, Shm.hrWant, "uint") = 0, "heroBuffs(false) stops the module's read")
    TwcCheck(t.cd[1].left = 4.5 && t.buffs.Length = 1 && t.buffs[1].left = 9, "timers: the first cooldown and buff")
    want := Map(
        "bars", [(*) => healthBars.statusText(), "0.0040 high"],
        "colours", [(*) => healthBars.colourStatus(), "by owner"],
        "numbers", [(*) => healthBars.numberStatus(), "(12 now)"],
        "mana", [(*) => healthBars.manaStatus(), "(5 now)"],
        "cooldowns", [(*) => timersHud.cooldownStatus(), "drawn on the command card and items"],
        "allies", [(*) => timersHud.alliesStatus(), "On · allies'"],
        "pings", [(*) => timersHud.pingStatus(), "On · Alt + click in the game"],
        "buffs", [(*) => timersHud.buffStatus(), "drawn under the buff icons"],
        "fps", [(*) => gameDisplay.fpsStatus(), "the game's own setting: 60"],
        "hide", [(*) => gameDisplay.hideStatus(), "time of day, minimap"],
        "latency", [(*) => gameDisplay.latencyStatus(), "LAN 100, Battle.net 250"],
        "wideUi", [(*) => gameDisplay.wideUiStatus(), "laid out for the wide window"],
        "widescreen", [(*) => gameDisplay.wsStatus(), "the world fits the window"],
        "tooltips", [(*) => gameDisplay.tooltipsStatus(), "hover the damage or armor icon"],
        "fastMenu", [(*) => gameDisplay.fastMenuStatus(), "the menus switch at once"],
        "unitNames", [(*) => gameDisplay.unitNamesStatus(), "no name over the unit under the mouse"],
        "countdown", [(*) => gameDisplay.countdownStatus(), "start 0 s after Start Game (the game's own: 6 s)"],
        "buffBar", [(*) => gameDisplay.buffBarStatus(), "On · x1.5 (with Wide UI)"])
    for name, w in want {
        st := w[1]()
        TwcCheck(InStr(st, w[2]), name ": " st)
    }
    healthBars.push(), gameDisplay.push(), timersHud.pushGame()
    v := twcShmBuf.Ptr
    TwcCheck(NumGet(v, Shm.itOn, "uint") = 3, "pushed itOn: cooldowns (1) and buffs (2)")
    TwcCheck(NumGet(v, Shm.prOn, "uint") = 0, "the portrait's regen: taken out, always pushed off")
    for f in ["hnOn", "mbOn", "hbOn", "hcOn", "wsOn", "fpsOn", "latOn", "ulOn", "ttOn", "fmOn", "csOn", "alOn", "pingOn", "utOn"]
        TwcCheck(NumGet(v, Shm.%f%, "uint") = (f = "ulOn" ? 3 : 1), "pushed " f)    ; ulOn 3: the buff bar raised by default
    TwcCheck(NumGet(v, Shm.uiHide, "uint") = 0x3D && NumGet(v, Shm.fpsLimit, "uint") = 200 && NumGet(v, Shm.latMs, "uint") = 50
        && Abs(NumGet(v, Shm.mbHeight, "float") - 0.75) < 0.001 && Abs(NumGet(v, Shm.hbHeight, "float") - 1.5) < 0.001, "pushed values: what the UI hides, FPS limit, latency, mana and bar height")
    gameDisplay.toggleHideMenu()
    TwcCheck(NumGet(v, Shm.uiHide, "uint") = 0x39, "menu buttons shown: the upper menu bar isn't hidden (" Format("{:X}", NumGet(v, Shm.uiHide, "uint")) ")")
    gameDisplay.toggleHideMenu()
    TwcCheck(gameDisplay.setCountdownSecs("2,5") = false && gameDisplay.setCountdownSecs("2.54") && NumGet(v, Shm.csSecs, "float") = 2.5
        && gameDisplay.setCountdownSecs(9) && gameDisplay.countdownSecs = 6 && gameDisplay.countdownLabel = "Countdown: 6 s", "countdown seconds: typed, tenths, at most 6 (" gameDisplay.countdownLabel ")")
    gameDisplay.setCountdownSecs(0)
    TwcCheck(NumGet(v, Shm.ulOn, "uint") = 3 && gameDisplay.buffBarLabel = "Buff bar: raised", "the buff bar raised by default: ulOn bit 2 (" NumGet(v, Shm.ulOn, "uint") ")")
    gameDisplay.toggleBuffBarUp()
    TwcCheck(NumGet(v, Shm.ulOn, "uint") = 1, "and in place when toggled")
    gameDisplay.toggleBuffBarUp()
    ; WFE's DISPLAYMINUTES: on by default now (the user's pick), a bit each
    TwcCheck(NumGet(v, Shm.tmMinutes, "uint") = 3, "minutes on by default: m:ss for cooldowns and buffs")
    timersHud.setMinutes("cdMinutes", 1), m1 := NumGet(v, Shm.tmMinutes, "uint")
    timersHud.setMinutes("buffMinutes", 1), m2 := NumGet(v, Shm.tmMinutes, "uint")
    timersHud.setMinutes("cdMinutes", 0), timersHud.setMinutes("buffMinutes", 0)
    m0 := NumGet(v, Shm.tmMinutes, "uint"), timersHud.setMinutes("cdMinutes", 1), timersHud.setMinutes("buffMinutes", 1)
    TwcCheck(m1 = 3 && m2 = 3 && m0 = 0, "minutes pushed: cooldowns 1, buffs 2 (" m1 ", " m2 ")")
    ; the cooldowns' look (layout 20): defaults x1, gold from 5 s, Ready on; typed values clamped
    TwcCheck(NumGet(v, Shm.cdSize, "float") = 1 && NumGet(v, Shm.cdGold, "float") = 5 && NumGet(v, Shm.cdReady, "uint") = 1 && NumGet(v, Shm.cdSweep, "uint") = 2, "pushed the cooldowns' look: x1, gold from 5 s, Ready, our own sweep (cdSweep bit 2, the only one)")
    ok := timersHud.setCdSize("1.25") && timersHud.setCdGold(99) && !timersHud.setCdSize("abc")
    TwcCheck(ok && NumGet(v, Shm.cdSize, "float") = 1.25 && NumGet(v, Shm.cdGold, "float") = 30, "size typed 1.25, gold 99 -> 30, not a number refused")
    timersHud.setCdSize(1), timersHud.setCdGold(5)
    ; the buffs' look (layout 22): x1, gold from 5 s, no aura seconds by default (no ring any more); their own values
    TwcCheck(NumGet(v, Shm.bfSize, "float") = 1 && NumGet(v, Shm.bfGold, "float") = 5 && NumGet(v, Shm.bfOpts, "uint") = 0, "pushed the buffs' look: x1, gold from 5 s, auras off")
    ok := timersHud.setBfSize("0.8") && timersHud.setBfGold(2) && !timersHud.setBfGold("x")
    timersHud.setBfAuras(1)
    TwcCheck(ok && Abs(NumGet(v, Shm.bfSize, "float") - 0.8) < 1e-6 && NumGet(v, Shm.bfGold, "float") = 2 && NumGet(v, Shm.bfOpts, "uint") = 1 && NumGet(v, Shm.cdSize, "float") = 1,
        "buffs x0.8, gold from 2 s, auras (1) only: bfOpts " NumGet(v, Shm.bfOpts, "uint") "; the cooldowns' untouched")
    timersHud.setBfSize(1), timersHud.setBfGold(5), timersHud.setBfAuras(0)
    ; our own sweep: one switch (bit 2), off: the game's clock
    timersHud.setCdSweep(0), nb1 := NumGet(v, Shm.cdSweep, "uint"), timersHud.setCdSweep(1), nb2 := NumGet(v, Shm.cdSweep, "uint")
    TwcCheck(nb1 = 0 && nb2 = 2, "our own cooldown sweep: off 0, on 2 (" nb1 ", " nb2 ")")
    ; Battle.net login (layout 24): the password in Credential Manager (a check's own entry, never the real one),
    ; handed over only at the login screen (blState 2), once; the switch pushed
    BattleNetLoginEngine.TARGET := "TW Companion/Battle.net (check)"
    bnetLogin.setEnabled(0), bnetLogin.tick(), off1 := NumGet(v, Shm.blOn, "uint")
    bnetLogin.setAccount("Ruzai"), saved := bnetLogin.setPassword("pä55|word"), has := bnetLogin.hasPassword()
    bnetLogin.setEnabled(1), on1 := NumGet(v, Shm.blOn, "uint")
    NumPut("uint", 1, v, Shm.blState), bnetLogin.tick(), early := NumGet(v, Shm.blSeq, "int")
    NumPut("uint", 2, v, Shm.blState), bnetLogin.tick()
    acc := StrGet(v + Shm.blAccount, 32, "UTF-8"), pwSent := StrGet(v + Shm.blPassword, 64, "UTF-8"), seq1 := NumGet(v, Shm.blSeq, "int")
    bnetLogin.tick(), seq2 := NumGet(v, Shm.blSeq, "int")
    TwcCheck(off1 = 0 && saved && has && on1 = 1 && early = 0 && acc = "Ruzai" && pwSent = "pä55|word" && seq1 = 1 && seq2 = 1,
        "battle.net login: off 0 / on 1 pushed; nothing before the login screen; then the account and the saved password, once (seq " seq1 ", " seq2 ")")
    NumPut("int", 1, v, Shm.blDone), NumPut("uint", 3, v, Shm.blState)
    ; the game restarted (a new module: its counters from 0 again) and asking again: answered again
    bnetLogin.tick(), NumPut("int", 0, v, Shm.blSeq), NumPut("int", 0, v, Shm.blDone), NumPut("uint", 2, v, Shm.blState), bnetLogin.tick()
    TwcCheck(NumGet(v, Shm.blSeq, "int") = 1 && StrGet(v + Shm.blAccount, 32, "UTF-8") = "Ruzai", "battle.net login: a new game start (counters from 0) is answered again")
    NumPut("int", 1, v, Shm.blDone), NumPut("uint", 3, v, Shm.blState)
    TwcCheck(InStr(bnetLogin.statusText(), "Ruzai · logged in"), "battle.net login: " bnetLogin.statusText())
    ; then the custom games (layout 25): on by default, the game name pushed (empty = the list only)
    after1 := NumGet(v, Shm.blAfter, "uint"), bnetLogin.setGame("TWRPG 1.0"), g1 := StrGet(v + Shm.blGame, 32, "UTF-8")
    bnetLogin.setCustomGames(0), after0 := NumGet(v, Shm.blAfter, "uint"), bnetLogin.setCustomGames(1)
    NumPut("uint", 7, v, Shm.blState), st7 := bnetLogin.statusText(), NumPut("uint", 3, v, Shm.blState)
    TwcCheck(after1 = 1 && g1 = "TWRPG 1.0" && after0 = 0 && InStr(st7, "joining TWRPG 1.0"), "battle.net login: the custom games on by default, the game pushed; status '" st7 "'")
    ; the sidebar's Join game box: the same name both ways; a space typed at the end isn't taken away while typing
    global sideGame
    sb1 := sideGame.Value, sideGame.Value := "rr ", bnetLogin.setGame(sideGame.Value), sb2 := sideGame.Value, g2 := bnetLogin.game
    bnetLogin.setGame("TWRPG 1.0"), sb3 := sideGame.Value
    TwcCheck(sb1 = "TWRPG 1.0" && sb2 = "rr " && g2 = "rr" && sb3 = "TWRPG 1.0" && StrGet(v + Shm.blGame, 32, "UTF-8") = "TWRPG 1.0",
        "sidebar Join game: shows the Options' name (" sb1 "), typing 'rr ' keeps the space (saved 'rr'), a name set elsewhere shows there")
    ; straight into the lobby (layout 51): the tries pushed (s -> ms, min -> ms), the status for a try and the lobby, the cover's line
    ; through the real class (its window isn't touched: line() only); not over a full screen game, nor in a game, nor when off
    global joinCover
    NumPut("uint", 51, v, Shm.layout), bnetLogin.setRetry(4), bnetLogin.setRetryFor(2)
    r1 := NumGet(v, Shm.blRetry, "uint"), r2 := NumGet(v, Shm.blRetryFor, "uint")
    NumPut("uint", 1, v, Shm.blWindowed), NumPut("uint", 16, v, Shm.blScreen), NumPut("uint", 9, v, Shm.blState), NumPut("uint", 2, v, Shm.blTries)
    StrPut("Unable to join game.", v + Shm.blWhy, 96, "UTF-8")
    st9 := bnetLogin.statusText(), cv9 := joinCover.line(v)
    NumPut("uint", 2, v, Shm.blState), cv2 := joinCover.line(v), NumPut("uint", 7, v, Shm.blState), cv7 := joinCover.line(v)
    NumPut("uint", 0, v, Shm.blWindowed), cvFull := joinCover.line(v), NumPut("uint", 1, v, Shm.blWindowed)
    NumPut("uint", 0xFFFFFFFF, v, Shm.blScreen), cvGame := joinCover.line(v), NumPut("uint", 16, v, Shm.blScreen)
    joinCover.setEnabled(0), cvOff := joinCover.line(v), joinCover.setEnabled(1)
    NumPut("uint", 10, v, Shm.blState), NumPut("uint", 14200, v, Shm.blT + 28), st10 := bnetLogin.statusText(), cv10 := joinCover.line(v)
    NumPut("uint", 8, v, Shm.blState), cv8 := joinCover.line(v)
    TwcCheck(r1 = 4000 && r2 = 120000 && InStr(st9, "TWRPG 1.0 isn't there yet: trying again (2 tries)") && InStr(cv9, "'TWRPG 1.0' isn't there yet · trying again (try 3)`nUnable to join game.")
        && cv2 = "Logging in as Ruzai…" && cv7 = "Joining 'TWRPG 1.0'…" && cvFull = "" && cvGame = "" && cvOff = "" && InStr(st10, "in the lobby 14.2 s after the game started (2 tries)") && cv10 = "" && cv8 = "",
        "into the lobby: tries every 4 s for 2 min pushed (" r1 ", " r2 "); '" st9 "' / '" st10 "'; the cover '" StrReplace(cv9, "`n", " / ") "', '" cv2 "', '" cv7 "', none full screen / in a game / off / in the lobby / left to you")
    ; why there's no cover, while the login runs (a user's report: none seen): full screen, an older module, not known
    NumPut("uint", 2, v, Shm.blState), NumPut("uint", 0, v, Shm.blWindowed), joinCover.lastWhy := "", joinCover.why(v, joinCover.line(v)), w1 := joinCover.lastWhy
    NumPut("uint", 1, v, Shm.blWindowed), NumPut("uint", 50, v, Shm.layout), joinCover.why(v, joinCover.line(v)), w2 := joinCover.lastWhy
    NumPut("uint", 51, v, Shm.layout), NumPut("uint", 0xFFFFFFFF, v, Shm.blScreen), joinCover.why(v, joinCover.line(v)), w3 := joinCover.lastWhy
    NumPut("uint", 16, v, Shm.blScreen), NumPut("uint", 8, v, Shm.blState), joinCover.why(v, ""), w4 := joinCover.lastWhy
    TwcCheck(InStr(w1, "full screen") && InStr(w2, "older module (layout 50)") && InStr(w3, "can't see the menus") && w4 = w3,
        "no cover, why: '" w1 "' / '" w2 "' / '" w3 "'; nothing said once the login is done")
    ; layout 54: the module draws it (full screen too): the switch pushed, the companion's window never shown for it
    NumPut("uint", 54, v, Shm.layout), NumPut("uint", 2, v, Shm.blState), NumPut("uint", 0, v, Shm.blWindowed)
    bnetLogin.tick(), lc1 := NumGet(v, Shm.lcOn, "uint"), win54 := joinCover.line(v)
    joinCover.setEnabled(0), bnetLogin.tick(), lc0 := NumGet(v, Shm.lcOn, "uint"), joinCover.setEnabled(1)
    joinCover.lastWhy := "", joinCover.why(v, ""), w5 := joinCover.lastWhy
    TwcCheck(lc1 = 1 && lc0 = 0 && win54 = "" && InStr(w5, "drawn by the game itself"),
        "a layout 54 module: the cover switch pushed (" lc1 ", off " lc0 "), drawn by the game, not the companion's window ('" w5 "')")
    NumPut("uint", 51, v, Shm.layout)
    bnetLogin.setRetry(3), bnetLogin.setRetryFor(10), NumPut("uint", 3, v, Shm.blState), NumPut("uint", 32, v, Shm.layout)
    ; W3L: found in the game's folders (or their parent) and remembered; never started here
    w3dir := A_Temp "\twc-check-w3l", DirCreate(w3dir "\Game"), FileOpen(w3dir "\w3l.exe", "w").Close()
    loader.DefineProp("installDirs", { call: (*) => [w3dir "\Game"] })
    found := bnetLogin.findW3l(), auto := bnetLogin.autoW3l(), st1 := bnetLogin.w3lStatus(), p1 := bnetLogin.w3lPath
    loader.DeleteProp("installDirs")
    FileDelete(w3dir "\w3l.exe"), DirDelete(w3dir, true)
    st2 := bnetLogin.w3lStatus(), SetIni("", "Battle.net", "w3l")
    TwcCheck(found = w3dir "\w3l.exe" && auto && p1 = found && st1 = "found automatically" && InStr(st2, "not there any more") && InStr(bnetLogin.w3lStatus(), "not set"),
        "W3L: Auto-detect finds it next to the game's folder and saves it (" st1 "); gone: '" st2 "'")
    ; Bring Game to Front (WFE's Loading Notification): a game UI after 5 s without one, the game in the background:
    ; brought forward once; not when off, not for a brief gap, not at the first look (the companion starting mid-game)
    fronts := 0, keepFront := gameDisplay.frontFn, gameDisplay.frontFn := (*) => fronts++, gameDisplay.frontReset := 1
    gameDisplay.setToFront(1), NumPut("uint", 1, v, Shm.qcState), f0 := gameDisplay.frontWatch()
    NumPut("uint", 0, v, Shm.qcState), gameDisplay.frontWatch(), NumPut("uint", 1, v, Shm.qcState), f1 := gameDisplay.frontWatch()
    NumPut("uint", 0, v, Shm.qcState), gameDisplay.frontWatch(), Sleep(5100), NumPut("uint", 1, v, Shm.qcState), f2 := gameDisplay.frontWatch(), f3 := gameDisplay.frontWatch()
    gameDisplay.setToFront(0), NumPut("uint", 0, v, Shm.qcState), gameDisplay.frontWatch(), Sleep(5100), NumPut("uint", 1, v, Shm.qcState), f4 := gameDisplay.frontWatch()
    gameDisplay.frontFn := keepFront
    TwcCheck(!f0 && !f1 && f2 && !f3 && !f4 && fronts = 1, "bring to front: once for a game after 5 s out (" f0 f1 f2 f3 f4 ", " fronts "); not at the first look, a brief gap or when off")
    ; Buff Timers / CD Timers: each its own look; each card's Reset to default puts back only its own (and leaves the allies' option alone)
    keepAllies := timersHud.allies
    timersHud.setCdSize(1.4), timersHud.setBfSize(0.8), timersHud.setCdGold(9), lk1 := timersHud.cdSize = 1.4 && timersHud.bfSize = 0.8 && timersHud.bfGold = 5
    timersHud.resetLook("buffs"), lk2 := timersHud.bfSize = 1 && timersHud.cdSize = 1.4
    timersHud.resetLook("cds"), lk3 := timersHud.cdSize = 1 && timersHud.cdGold = 5 && timersHud.allies = keepAllies
    TwcCheck(lk1 && lk2 && lk3, "Buff / CD Timers: sizes apart; each card's Reset to default: only its own, allies left as they were")
    ; Pings' Text: full as the module's, short, custom ({unit} {name} {status}); every cooldown short; stats as they are
    pf := (l, st, f := "") => TimerHud.PingText(l, st, f)
    p1 := pf("Paladin >> Holy Light | Cooldown: 8", "short") = "Holy Light: 8s" && pf("Paladin >> Holy Light | Ready!", "short") = "Holy Light: ready"
    p2 := pf("Paladin >> Holy Light | Not enough mana! 8", "short") = "Holy Light: no mana (8s)" && pf("Paladin >> Inner Fire | 12 s left", "short") = "Inner Fire: 12s left"
    p3 := pf("Paladin >> On cooldown: Holy Light 8, Potion 1:35", "short") = "On CD: Holy Light 8s, Potion 1:35" && pf("Paladin >> Nothing on cooldown", "short") = "Nothing on CD"
    p4 := pf("Paladin >> Holy Light | Cooldown: 8", "custom", "{name} in {status} ({unit})") = "Holy Light in Cooldown: 8 (Paladin)" && pf("Paladin >> Holy Light | Ready!", "full") = "Paladin >> Holy Light | Ready!"
    p5 := pf("Paladin >> HP 500 / 800", "short") = "HP 500 / 800"
    TwcCheck(p1 && p2 && p3 && p4 && p5, "ping text: short, custom and full (" p1 p2 p3 p4 p5 ")")
    ; Ping by Key: Ctrl + each slot's key (yours, else the game's), and the every-cooldown key; off: none
    keepKeys := timersHud.pingKeys, keepAll := timersHud.pingAllKey
    timersHud.setPingKeys(1), timersHud.setPingAllKey("F7"), n1 := timersHud.pingKeysReg.Length, hasQ := false, hasAll := false
    for k in timersHud.pingKeysReg
        hasQ |= k = "$^Q", hasAll |= k = "$F7"
    timersHud.setPingKeys(0), timersHud.setPingAllKey(""), n2 := timersHud.pingKeysReg.Length
    timersHud.setPingKeys(keepKeys), timersHud.setPingAllKey(keepAll)
    TwcCheck(n1 >= 13 && hasQ && hasAll && n2 = 0, "ping keys: " n1 " set (Ctrl + Q among them, F7 for every cooldown); off: " n2)
    ; W3L's launch arguments (WFE's Launch Arguments): one line, trimmed
    bnetLogin.setW3lArgs("  -window`r`n-nativefullscr "), a1 := bnetLogin.w3lArgs, bnetLogin.setW3lArgs("")
    TwcCheck(a1 = "-window -nativefullscr" && bnetLogin.w3lArgs = "", "W3L arguments: kept on one line, trimmed ('" a1 "')")
    ; the slim cursor and the inventory cover (layout 46): not pushed to an older module; pushed, their lines
    gameDisplay.setSlimCursor(1), gameDisplay.setCoverOff(1), c0 := NumGet(v, Shm.csrOn, "uint") + NumGet(v, Shm.icOn, "uint"), w0 := gameDisplay.slimCursorStatus()
    NumPut("uint", 46, v, Shm.layout), gameDisplay.push()
    c1 := NumGet(v, Shm.csrOn, "uint") = 1 && NumGet(v, Shm.icOn, "uint") = 1
    NumPut("uint", 1, v, Shm.csrState), NumPut("uint", 1, v, Shm.icState)
    w1 := gameDisplay.slimCursorStatus(), h1 := gameDisplay.hideStatus()
    gameDisplay.setHideUi(0), h2 := gameDisplay.hideStatus(), gameDisplay.setHideUi(1)
    gameDisplay.setSlimCursor(0), gameDisplay.setCoverOff(0), c2 := NumGet(v, Shm.csrOn, "uint") + NumGet(v, Shm.icOn, "uint")
    NumPut("uint", 32, v, Shm.layout)
    TwcCheck(c0 = 0 && InStr(w0, "older module") && c1 && w1 = "On · the cursor isn't stretched" && InStr(h1, "· the inventory cover removed") && h2 = "Off · the inventory cover removed" && c2 = 0
        && InStr(gameDisplay.hideStatus(), "time of day, minimap") && !InStr(gameDisplay.hideStatus(), "cover"), "slim cursor / inventory cover: not to an older module (" w0 "); pushed: '" w1 "', '" h1 "', switch off: '" h2 "'; off: 0")
    ; several accounts (2026-11-01): each its own password; the picked one is handed over at the login screen;
    ; removing one takes its password and picks the other; the old single entry moves to the account's own
    a1 := bnetLogin.setAccount("AltOne"), hasAlt0 := bnetLogin.hasPassword(), bnetLogin.setPassword("alt-pw")
    hasRuzai := bnetLogin.hasPassword("Ruzai"), list1 := Join("|", bnetLogin.accounts()*)
    NumPut("int", 0, v, Shm.blSeq), NumPut("int", 0, v, Shm.blDone), NumPut("uint", 2, v, Shm.blState), bnetLogin.answered := 0, bnetLogin.tick()
    accA := StrGet(v + Shm.blAccount, 32, "UTF-8"), pwA := StrGet(v + Shm.blPassword, 64, "UTF-8")
    NumPut("int", 1, v, Shm.blDone), NumPut("uint", 3, v, Shm.blState)
    rm := bnetLogin.removeAccount("AltOne"), afterRm := bnetLogin.account, altGone := !bnetLogin.hasPassword("AltOne")
    TwcCheck(a1 = "AltOne" && !hasAlt0 && hasRuzai && list1 = "Ruzai|AltOne" && accA = "AltOne" && pwA = "alt-pw" && rm && afterRm = "Ruzai" && altGone,
        "accounts: " list1 "; AltOne picked: its own password handed over (" accA "); removed: its password gone, Ruzai picked again")
    BattleNetLoginEngine.CredWrite(BattleNetLoginEngine.TARGET, "old-pw", "Mig"), SetIni("Mig", bnetLogin.section, "account")
    bnetLogin.migrate(), buf := Buffer(64, 0), nm := BattleNetLoginEngine.CredRead(bnetLogin.target("Mig"), buf, 64), mig := nm > 0 ? StrGet(buf, nm, "UTF-8") : ""
    oldGone := !BattleNetLoginEngine.CredHas(BattleNetLoginEngine.TARGET)
    bnetLogin.removeAccount("Mig"), bnetLogin.setAccount("Ruzai")
    TwcCheck(mig = "old-pw" && oldGone && !BattleNetLoginEngine.CredHas(bnetLogin.target("Mig")), "the old single password moved to the account's own entry ('" mig "'), the old entry gone")
    gone := bnetLogin.setPassword("") && !bnetLogin.hasPassword()
    TwcCheck(gone && InStr(bnetLogin.statusText(), "set your account and password"), "the password forgotten (Credential Manager entry removed): " bnetLogin.statusText())
    bnetLogin.setEnabled(0), BattleNetLoginEngine.TARGET := "TW Companion/Battle.net"
    for k in ["account", "accounts"]                ; (the checks' ini: no account left for the next start)
        try IniDelete(iniFile, bnetLogin.section, k)
    ; the bigger buff bar (layout 23): x1.5 by default, typed values clamped to 1-2, 0 when off
    k1 := NumGet(v, Shm.bbScale, "float"), ok := gameDisplay.setBuffBarScale("2.5") && !gameDisplay.setBuffBarScale("big")
    k2 := NumGet(v, Shm.bbScale, "float"), gameDisplay.setBuffBar(0), k3 := NumGet(v, Shm.bbScale, "float")
    gameDisplay.setBuffBar(1), gameDisplay.setBuffBarScale(1.5)
    TwcCheck(k1 = 1.5 && ok && k2 = 2 && k3 = 0 && NumGet(v, Shm.bbScale, "float") = 1.5, "buff bar: pushed x1.5, 2.5 -> 2, off 0 (" k1 " " k2 " " k3 ")")
    ; the ping key: only on a button the module says is under the cursor
    TwcCheck(!timersHud.pingActive(), "ping key: not in the game window, so the click is the game's")
    ; two pings right after each other: both asked at once and said in order (from a timer: the hotkey
    ; thread only asks and queues), no wait for Alt, no one-a-second limit. Stand-ins: the module's
    ; answer, the game in front, the chat
    said := [], lines := ["Hero >> Bolt | Ready!", "Hero >> Potion | Cooldown: 7"], asked := 0
    gm := timersHud.gm
    gm.DefineProp("command", { call: (*) => (StrPut(lines[++asked], v + Shm.pingText, 128, "UTF-8"), asked) }), gm.DefineProp("commandWait", { call: (*) => 1 })
    timersHud.chatFn := (t) => said.Push(t), timersHud.inFrontFn := (*) => true
    t0 := A_TickCount, timersHud.ping(), timersHud.ping(), Sleep(130), timersHud.ping(), quick := A_TickCount - t0
    Sleep(300)
    gm.DeleteProp("command"), gm.DeleteProp("commandWait"), timersHud.chatFn := wc3Chat, timersHud.inFrontFn := (*) => WinActive(WarcraftIII)
    TwcCheck(asked = 2 && said.Length = 2 && said[1] = lines[1] && said[2] = lines[2] && quick < 400,
        "two pings 130 ms apart (and one click seen twice): both said, in order (" said.Length ", " quick " ms; no wait for Alt)")
    rows := ModuleCheckRows(ModuleCheckLog())
    TwcCheck(rows.Length >= 20, "Module check rows: " rows.Length)
    row(rows, name) {
        for r in rows
            if r.name = name
                return r
        return { mark: "?", detail: "no row" }
    }
    ; bar size: sized in the bar's update, so a pass may never log "pass resized": the first size line is the sign
    r := row(ModuleCheckRows(["2026-10-26 10:00:00.000  health bars: the game's own size is 0.00400 high, 0.03000 wide (UI units; the width is the first unit's)"]), "Health bar size")
    TwcCheck(r.mark = "✓", "bar size from its first size line: " r.mark " " r.detail)
    ; the widescreen UI's portrait text and its handlers' faults have rows of their own
    r := row(ModuleCheckRows(["2026-10-26 10:00:00.000  portrait text: no frames (no Storm.dll in the game): the portrait's own lines stay"]), "Portrait text")
    r2 := row(ModuleCheckRows(["2026-10-26 10:00:00.000  UI layout: 102 frames laid out for a 1920x1080 window", "2026-10-26 10:00:01.000  UI layout: the chat box faulted: left out"]), "Widescreen UI")
    TwcCheck(r.mark = "✗" && r2.mark = "✗", "portrait text refused: " r.mark ", a layout group faulted: " r2.mark)
    r1 := row(ModuleCheckRows(["2026-10-26 10:00:00.000  hero buffs: your hero is 'Hpal' (unit 0A0B0C0D)"]), "Your hero's buffs (alerts)")
    r2 := row(ModuleCheckRows(["2026-10-27 10:00:00.000  cooldown sweep: the first one made (sprite 0A0B0C0D, holder 0A0B0C0E over the button 0A0B0C0F, model x)"]), "Cooldown sweep")
    r3 := row(ModuleCheckRows(["2026-10-26 10:00:00.000  buff bar size: x1.50 (9 frames resized; bar 0A0B0C0D 1x8)"]), "Bigger buff bar")
    r4 := row(ModuleCheckRows(["2026-10-26 10:00:00.000  buff bar size: resizing faulted: left to the game"]), "Bigger buff bar")
    TwcCheck(r1.mark = "✓" && r2.mark = "✓" && r3.mark = "✓" && r4.mark = "✗", "hero buffs, cooldown sweep, buff bar size rows: " r1.mark r2.mark r3.mark r4.mark)
    r := row(ModuleCheckRows(["2026-10-26 10:00:00.000    not the buff bar (+AAD510): refusing it"]), "Hide the UI")
    TwcCheck(r.mark = "✗", "Hide the UI's buff bar refused: " r.mark " " r.detail)
    ; the report's log: this module's lines (an idle second copy doesn't cut them), and the old one's unloading after a live swap
    t := "a ---- twc-game.dll loaded into pid 1`nb quickcast: clicked`nc unloading: a newer module replaces this one; turning everything off`nd unloading: everything given back`n"
        . "e unloading: retired (stays mapped, idle)`nf ---- twc-game.dll loaded into pid 1`ng probe passed`nh ---- twc-game.dll loaded again into pid 1, but the module there is alive (status 1): this copy stays idle`ni quickcast: ready`n"
    ll := ModuleCheckLines(t), l0 := ModuleCheckLines("x ---- twc-game.dll loaded into pid 2`ny probe passed`n")
    TwcCheck(ll.now.Length = 4 && SubStr(ll.now[1], 1, 1) = "f" && SubStr(ll.now[4], 1, 1) = "i" && ll.before.Length = 3 && SubStr(ll.before[1], 1, 1) = "c"
        && l0.now.Length = 2 && !l0.before.Length, "report log: from the last real load (" ll.now.Length " lines), the old module's 3 unloading lines; no swap: none")
    r := row(ModuleCheckRows(["2026-10-29 10:00:00.000  quickcast: the target mode's Enter is ours (the click goes out as the game asks for a target)"]), "Quickcast on the game thread (target mode)")
    r2 := row(ModuleCheckRows(["2026-10-29 10:00:00.000  quickcast: vtable +AAA220 entry +24 is 12345678, not the game's Enter: left as it is (the worker clicks)"]), "Quickcast on the game thread (target mode)")
    TwcCheck(r.mark = "✓" && r2.mark = "✗", "the target mode hook's row: taken " r.mark ", someone else's entry " r2.mark)
    r := row(ModuleCheckRows(["2026-10-29 12:33:57.215  quickcast keys: on (10 slots: their buttons pressed as the key comes, as WFE)", "2026-10-29 12:34:11.199  quickcast keys: slot 8's button 337B0440 isn't a game button (vtable 7AD5D9B8): the game's key"]), "Quickcast keys (as WFE)")
    TwcCheck(r.mark = "✗", "quickcast keys refusing a button: marked refused (" r.detail ")")
    ; quickcast keys as WFE (layout 28): the slots' game keys and the switch land where the module reads them
    gameModule.pushKeys([0, 0, 0, 0, 0, 0, 0, 0, 0x51, 0x57, 0, 0, 0x67], true)
    k1 := NumGet(v, Shm.qkVk + 8, "uchar") = 0x51 && NumGet(v, Shm.qkVk + 12, "uchar") = 0x67 && NumGet(v, Shm.qkVk + 13, "uchar") = 0 && NumGet(v, Shm.qkOn, "uint") = 1
    r1 := gameModule.keyCastReady(), NumPut("uint", 1, v, Shm.qkState), r2 := gameModule.keyCastReady()
    remap.pushKeys(), k2 := NumGet(v, Shm.qkOn, "uint")         ; not in a game here: off
    ; sub menu keys (layout 45): an older module's memory left alone; then the defaults (Q W E R, the top row), one changed, off
    gameModule.pushKeys([], false, [0x51, 0, 0, 0x52]), s0 := NumGet(v, Shm.qkSubVk, "uchar")
    NumPut("uint", 45, v, Shm.layout)
    remap.registerAll()
    s1 := NumGet(v, Shm.qkSubVk, "uchar") = 0x51 && NumGet(v, Shm.qkSubVk + 3, "uchar") = 0x52 && NumGet(v, Shm.qkSubVk + 4, "uchar") = 0
    s2 := remap.setSub(4, "t") && NumGet(v, Shm.qkSubVk + 3, "uchar") = 0x54 && !remap.setSub(5, "notakey") && Ini("Remap", "sub5", "") = ""
    remap.setSub(0, false), s3 := NumGet(v, Shm.qkSubVk, "uchar") = 0 && NumGet(v, Shm.qkSubVk + 3, "uchar") = 0
    remap.setSub(0, true), remap.setSub(4, "R")
    NumPut("uint", 32, v, Shm.layout)
    TwcCheck(s0 = 0 && s1 && s2 && s3 && remap.subKeys()[4] = "R", "sub menu keys: not written to an older module; Q W E R on the top row by default, T for slot 4, 'notakey' refused, off: none")
    ; a quickcast key with the module's keys ready: the key goes out first, once (not held), through sendFn (no real keys)
    NumPut("uint", 1, v, Shm.qkState)
    sent := [], keepSend := remap.sendFn, remap.sendFn := (t) => sent.Push(t)
    err := ""
    try remap.castQuick("q", "$q")
    catch as e
        err := e.Message
    remap.sendFn := keepSend
    TwcCheck(err = "" && sent.Length = 1 && sent[1] = "{q}" && !remap.holding.Get("q", false),
        "a quickcast key, the module's keys ready: sent once at once (" (sent.Length ? sent[1] : "nothing") ")" (err != "" ? " error: " err : ""))
    NumPut("uint", 0, v, Shm.qkState)
    TwcCheck(k1 && !r1 && r2 && k2 = 0, "quickcast keys: Q / W / Numpad 7 pushed and on; ready only once the module says so; off outside a game")
    ; a map's dialog (layout 49): never read from an older module; up: remaps and macros stand aside; gone: back
    NumPut("uint", 2, v, Shm.dialogState), d0 := gameModule.dialogState()
    NumPut("uint", 49, v, Shm.layout), d1 := gameModule.dialogState(), DialogPoll(), d2 := inDialog
    NumPut("uint", 1, v, Shm.dialogState), DialogPoll(), d3 := !inDialog
    NumPut("uint", 0, v, Shm.dialogState), NumPut("uint", 32, v, Shm.layout)
    TwcCheck(d0 = 0 && d1 = 2 && d2 && d3, "a map's dialog: not from an older module; up: remaps stand aside; gone: back (" d0 d1 d2 d3 ")")
    ; in a game, as the module sees the game UI (a user's report: remaps off now and then from the screen's menu bar check)
    keepQs := NumGet(v, Shm.qcState, "uint")
    NumPut("uint", 1, v, Shm.qcState), g1 := gameModule.inGameNow()
    NumPut("uint", 0, v, Shm.qcState), g0 := gameModule.inGameNow()
    NumPut("uint", 2, v, Shm.qcState), g2 := gameModule.inGameNow()
    NumPut("uint", 1, v, Shm.qcState), NumPut("uint", 26, v, Shm.layout), gOld := gameModule.inGameNow(), NumPut("uint", 32, v, Shm.layout)
    NumPut("uint", keepQs, v, Shm.qcState)
    TwcCheck(g1 = 1 && g0 = 0 && g2 = -1 && gOld = -1, "in a game from the module: its game UI 1, none 0, between games -1, an older module -1 (" g1 g0 g2 gOld ")")
    ; quickcast's state and counts (layout 27): the Module check row, and why it isn't ready
    NumPut("uint", 1, v, Shm.qcState), NumPut("uint", 40, v, Shm.qcAsked), NumPut("uint", 30, v, Shm.qcClicked), NumPut("uint", 6, v, Shm.qcNoTarget)
    NumPut("uint", 1, v, Shm.qcNotFront), NumPut("uint", 3, v, Shm.qcCancelled)
    r := row(ModuleCheckRows([]), "Quickcast now")
    NumPut("uint", 2, v, Shm.qcState), r2 := row(ModuleCheckRows([]), "Quickcast now")
    NumPut("uint", 2, v, Shm.probe), NumPut("uint", 1, v, Shm.qcState), why := gameModule.qcWhyNot(), r3 := row(ModuleCheckRows([]), "Quickcast now")
    NumPut("uint", 1, v, Shm.probe)
    TwcCheck(r.mark = "✓" && r.detail = "ready · 40 asked: 30 clicked, 6 no target in time, 1 not in front, 3 called off · keys as WFE: off, 0 pressed, 0 clicked" && r2.mark = "·" && InStr(r2.detail, "a game starting or ending")
        && InStr(why, "address check failed") && r3.mark = "✗" && gameModule.qcWhyNot() = "", "Quickcast now: " r.detail " / " r2.detail " / " r3.detail)
    ; Widescreen next to another widescreen mod (state 4): its own status line
    NumPut("uint", 4, v, Shm.wsState)
    TwcCheck(InStr(gameDisplay.wsStatus(), "another widescreen mod"), "widescreen, state 4: " gameDisplay.wsStatus())
    NumPut("uint", 1, v, Shm.wsState)
    ShowPage("wc3"), Wc3ShowVersion("128")
    for tab in Wc3Tabs()
        Wc3ShowTab(tab[1])
    TwcCheck(true, "WC3 page with the module running")
    ; every switch and button on the page, as a click does it (off -> on -> off)
    for f in Wc3Features() {
        if !Wc3OnVersion(f, "128")
            continue
        Wc3ShowTab(f.tab)
        if f.HasProp("on") {
            Wc3Switch(f), Wc3Switch(f)
            TwcCheck(true, "switch: " f.title)
        }
    }
    gameModule.setEnabled(false), RefreshWc3(), gameModule.setEnabled(true), RefreshWc3()
    TwcCheck(true, "the game module's own switch")
    TwcModuleBuffTimers()
    TwcModuleNumbers()
    TwcModuleManaColour()
    ; not 1.28 (here AutoHotkey's own window: its exe is version 2.x): never injected
    TwcCheck(!GameModuleEngine.Is128(A_ScriptHwnd) && FileGetVersion(A_AhkPath) != "", "a game window whose Game.dll / exe isn't 1.28.x: never injected (" FileGetVersion(A_AhkPath) ")")
    TwcModuleSwap()
    fake.Destroy()
    TwcCheckDone()
}
; the buffs' map timer lengths kept for good (layout 32): learned ones saved, the table handed back
TwcModuleBuffTimers() {
    global timersHud
    v := twcShmBuf.Ptr
    IniWrite(10, iniFile, "BuffTimers", "B04Q")
    timersHud.btSeq := -1, timersHud.syncBuffTimers()
    n1 := NumGet(v, Shm.btKnownN, "uint"), id1 := GameModuleEngine.IdText(NumGet(v, Shm.btKnownId, "uint")), l1 := NumGet(v, Shm.btKnownLen, "float")
    s := NumGet(v, Shm.btNewSeq, "int")
    NumPut("uint", GameModuleEngine.IdValue("B0NW"), v, Shm.btNewId + 4 * Mod(s, 16)), NumPut("float", 12, v, Shm.btNewLen + 4 * Mod(s, 16)), NumPut("int", s + 1, v, Shm.btNewSeq)
    timersHud.syncBuffTimers()
    kept := IniRead(iniFile, "BuffTimers", "B0NW", "")
    TwcCheck(n1 = 1 && id1 = "B04Q" && l1 = 10 && kept = 12 && NumGet(v, Shm.btKnownN, "uint") = 2,
        "buff timers kept: the ini's B04Q 10 s handed to the module; B0NW 12 s it learned, saved and handed back (" n1 " / " kept " / " NumGet(v, Shm.btKnownN, "uint") ")")
}
; the health numbers' look (layout 43): whose bars and the colour, through the real HealthBarsEngine.push over a
; stand-in memory of that layout
TwcModuleNumbers() {
    global healthBars
    mem := Buffer(Shm.size, 0)
    NumPut("uint", 0x54574331, mem, Shm.magic), NumPut("uint", 43, mem, Shm.layout)
    fake := { base: GameModuleEngine.Prototype, enabled: 1 }
    fake.DefineProp("live", { call: (*) => mem.Ptr })
    keep := healthBars.gm, healthBars.gm := fake
    err := ""
    try {
        for k in ["numYours", "numAllies", "numEnemies", "numNeutral", "numberColour", "numberCustom"]
            try IniDelete(iniFile, healthBars.section, k)
        healthBars.push()
        w0 := NumGet(mem, Shm.hnWho, "uint"), c0 := NumGet(mem, Shm.hnColour, "uint")
        healthBars.setNumberShows("numYours", false), healthBars.setNumberShows("numAllies", false)
        healthBars.setNumberColour("custom"), healthBars.setNumberCustom("12AB34")
        w1 := NumGet(mem, Shm.hnWho, "uint"), c1 := NumGet(mem, Shm.hnColour, "uint"), cu := NumGet(mem, Shm.hnCustom, "uint")
        healthBars.setNumberShows("numEnemies", false), healthBars.setNumberShows("numNeutral", false)
        w2 := NumGet(mem, Shm.hnWho, "uint")
        healthBars.setNumberMode(2), m2 := NumGet(mem, Shm.hnMode, "uint"), healthBars.setNumberMode(3), m3 := NumGet(mem, Shm.hnMode, "uint")
        healthBars.setNumberMode(1), m1 := NumGet(mem, Shm.hnMode, "uint")
        healthBars.setNumberColour("white"), cw := healthBars.numberColour
        ; Reset to default: the sizes alone, the colours alone, then the whole card
        healthBars.setSize("height", 3), healthBars.setColour("yours", "123456"), healthBars.setNumbers(1)
        healthBars.reset("sizes"), r1 := healthBars.height = 1.5 && healthBars.colour("yours") = "123456"
        healthBars.reset("colours"), r2 := healthBars.colour("yours") = "00FF00" && healthBars.numbers = 1
        healthBars.reset(), r3 := healthBars.numbers = 0
    } catch as e
        err := e.Message
    for k in ["numYours", "numAllies", "numEnemies", "numNeutral", "numberColour", "numberCustom"]
        try IniDelete(iniFile, healthBars.section, k)
    healthBars.gm := keep
    TwcCheck(err = "" && w0 = 15 && c0 = 1 && w1 = 12 && c1 = 3 && cu = 0x12AB34 && w2 = 0x80000000 && m2 = 3 && m3 = 2 && m1 = 0 && cw = "health" && r1 && r2 && r3,
        "health numbers to the module: all and Dynamic by default; Enemies (creeps with them) only, a custom colour 12AB34; none on isn't 'all'; Truncated = mode 3, Percent 2, Total 0; the old White reads as Dynamic; Reset to default: sizes, colours, all (" r1 r2 r3 ")" (err != "" ? " (error: " err ")" : ""))
}
; the mana bars' colour (layout 50, WFE's "Mana Bar:"): the module's blue by default, a picked one sent; not to an older module
TwcModuleManaColour() {
    global healthBars
    mem := Buffer(Shm.size, 0)
    NumPut("uint", 0x54574331, mem, Shm.magic), NumPut("uint", 50, mem, Shm.layout)
    fake := { base: GameModuleEngine.Prototype, enabled: 1 }
    fake.DefineProp("live", { call: (*) => mem.Ptr })
    keep := healthBars.gm, healthBars.gm := fake
    err := ""
    try {
        try IniDelete(iniFile, healthBars.section, "manaColour")
        healthBars.push(), c0 := NumGet(mem, Shm.mbColour, "uint")
        healthBars.setManaColour("A020F0"), c1 := NumGet(mem, Shm.mbColour, "uint")
        NumPut("uint", 0, mem, Shm.mbColour), NumPut("uint", 49, mem, Shm.layout), healthBars.push(), old := NumGet(mem, Shm.mbColour, "uint")
        healthBars.reset(), c2 := healthBars.manaColour
    } catch as e
        err := e.Message
    try IniDelete(iniFile, healthBars.section, "manaColour")
    healthBars.gm := keep
    TwcCheck(err = "" && c0 = 0xFF2060FF && c1 = 0xFFA020F0 && old = 0 && c2 = "2060FF",
        "mana bar colour to the module: the blue 2060FF by default, a picked one (A020F0) sent; none to a layout-49 module; Reset to default: the blue again" (err != "" ? " (error: " err ")" : ""))
    ; the health numbers' size (layout 53): x1 by default, a typed one kept within 0.75-2, none to an older module
    healthBars.gm := fake, err := ""
    try {
        try IniDelete(iniFile, healthBars.section, "numberSize")
        NumPut("uint", 53, mem, Shm.layout), healthBars.push(), s0 := NumGet(mem, Shm.hnSize, "float")
        healthBars.setSize("numberSize", 1.6), s1 := NumGet(mem, Shm.hnSize, "float")
        healthBars.setSize("numberSize", 9), s2 := NumGet(mem, Shm.hnSize, "float")
        NumPut("float", 0, mem, Shm.hnSize), NumPut("uint", 52, mem, Shm.layout), healthBars.push(), s3 := NumGet(mem, Shm.hnSize, "float")
    } catch as e
        err := e.Message
    try IniDelete(iniFile, healthBars.section, "numberSize")
    healthBars.gm := keep
    TwcCheck(err = "" && s0 = 1 && Abs(s1 - 1.6) < 1e-6 && s2 = 2 && s3 = 0,
        "health number size to the module: x1 by default, 1.6 typed, 9 kept at 2, none to a layout-52 module" (err != "" ? " (error: " err ")" : ""))
}
; swapping the module live: the copy the game loads, and the hand-over (no game, no injector)
TwcModuleSwap() {
    tmp := A_Temp "\twc-swapcheck"
    try DirDelete(tmp, 1)
    DirCreate(tmp)
    FileCopy(A_ScriptDir "\native\twc-game.dll", tmp "\twc-game.dll")
    FileAppend("old", tmp "\twc-game.deadbeef.dll")
    gm2 := GameModuleEngine()
    gm2.DefineProp("dir", { get: (*) => tmp })
    st := GameModuleEngine.FileStamp(tmp "\twc-game.dll")
    copy := gm2.loadCopy()
    TwcCheck(st && copy = tmp "\twc-game." Format("{:08x}", st) ".dll" && FileExist(copy) && !FileExist(tmp "\twc-game.deadbeef.dll"),
        "the game loads a stamped copy (" SubStr(copy, StrLen(tmp) + 2) "), an old copy not in use goes")
    ; a local build: used only while it's at least as new as the shipped one (a user's report: a Nov 4 local build kept loading)
    stampAs(path, t) {
        f := FileOpen(path, "rw"), f.Pos := 0x3C, pe := f.ReadUInt(), f.Pos := pe + 8, f.WriteUInt(t), f.Close()
    }
    FileCopy(tmp "\twc-game.dll", tmp "\twc-game-local.dll"), stampAs(tmp "\twc-game-local.dll", st - 86400)
    old := gm2.dllFile, stale := gm2.localStale
    stampAs(tmp "\twc-game-local.dll", st + 60)
    newer := gm2.dllFile, staleAfter := gm2.localStale
    FileDelete(tmp "\twc-game-local.dll")
    TwcCheck(old = tmp "\twc-game.dll" && stale = tmp "\twc-game-local.dll" && newer = tmp "\twc-game-local.dll" && staleAfter = "",
        "a local build older than the shipped module: the shipped one is loaded (said once); a newer local build: it's loaded")
    ; the old module unloads (status 3): its view goes, then it's loaded again
    pid := DllCall("GetCurrentProcessId")
    h := DllCall("CreateFileMapping", "ptr", -1, "ptr", 0, "uint", 4, "uint", 0, "uint", Shm.size, "str", "Local\TWC_Game_" pid, "ptr")
    v := gm2.view(pid)
    NumPut("uint", 0x54574331, v, Shm.magic), NumPut("uint", 13, v, Shm.layout), NumPut("uint", 4, v, Shm.status)
    calls := { n: 0 }
    gm2.DefineProp("check", { call: (*) => calls.n++ })
    gm2.swapping := pid, gm2.swapAt := A_TickCount
    TwcCheck(!gm2.live(), "while swapping nothing is pushed (live() is 0)")
    gm2.swapStep(pid)
    TwcCheck(gm2.swapping = pid && gm2.views.Has(pid) && !calls.n, "still unloading (status 4): waits")
    NumPut("uint", 3, v, Shm.status)
    gm2.swapStep(pid)
    TwcCheck(!gm2.swapping && !gm2.views.Has(pid) && calls.n = 1, "unloaded (status 3): the view is let go and the new one is loaded")
    ; the old module can't go (unload 2) and carries on at status 1: the swap ends, the view is kept, nothing loaded
    v := gm2.view(pid), NumPut("uint", 1, v, Shm.status), NumPut("uint", 2, v, Shm.unload)
    gm2.swapping := pid, gm2.swapAt := A_TickCount, calls.n := 0
    gm2.swapStep(pid)
    TwcCheck(!gm2.swapping && gm2.views.Has(pid) && !calls.n && gm2.live() = v, "the old module can't go (unload 2, status 1): the swap ends and it's used as before")
    NumPut("uint", 0, v, Shm.unload), NumPut("uint", 3, v, Shm.status), gm2.drop(pid)
    ; the old module still had its name open: the view opened again is the old one's (status 3) -> let go, loaded again
    v := gm2.view(pid), gm2.tried[pid] := true
    TwcCheck(v && gm2.dropUnloaded(pid, v) && !gm2.views.Has(pid) && !gm2.tried.Has(pid), "a view of an unloaded module (the old one's, in the race): let go, to be loaded again")
    v := gm2.view(pid), NumPut("uint", 1, v, Shm.status)
    TwcCheck(!gm2.dropUnloaded(pid, v) && gm2.views.Has(pid), "a running module's view: kept")
    gm2.drop(pid)
    DllCall("CloseHandle", "ptr", h)
    ; loading again after a failure, and past a retired module of the same build ("already in", no memory)
    FileAppend("", tmp "\twc-inject.exe")
    codes := [1, 2, 0], seen := []
    gm3 := GameModuleEngine()
    gm3.DefineProp("dir", { get: (*) => tmp })
    gm3.DefineProp("runInjector", { call: (self, exe, p, dll) => (seen.Push(dll), codes.RemoveAt(1)) })
    t := { n: 1, at: A_TickCount, done: false, fresh: 0 }
    gm3.injectOnce(999999, t), d1 := t.done
    gm3.injectOnce(999999, t), f1 := t.fresh
    gm3.injectOnce(999999, t)
    TwcCheck(!d1 && f1 = 1 && t.done && seen.Length = 3 && !InStr(seen[2], "-1") && InStr(seen[3], "-1.dll"),
        "a failed load isn't the end; 'already in' with no module memory: a fresh copy (" SubStr(seen[3], StrLen(tmp) + 2) ")")
    try DirDelete(tmp, 1)
}
SetTimer(TwcModuleRun, -7000)
