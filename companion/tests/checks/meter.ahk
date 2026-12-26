; The damage meter (ui\DamageMeter.ahk): fights, standings, number format, and its window
; with the sample (shown without the focus, its rows, rebuilt for another row count).
TwcMeterRun() {
    global dmgMeter
    m := dmgMeter
    TwcCheck(DamageMeter.Short(812) = "812" && DamageMeter.Short(45600) = "45.6K" && DamageMeter.Short(1234567) = "1.23M" && DamageMeter.Short(250000000) = "250M"
        && DamageMeter.Clock(83) = "1:23", "numbers: 812, 45.6K, 1.23M, 250M; 1:23 (" DamageMeter.Short(45600) ", " DamageMeter.Short(1234567) ")")
    m.reset(), t := 1000000
    m.hit(0, 3000, t), m.hit(1, 9000, t + 500), m.hit(0, 3000, t + 4000), m.hit(2, 0, t + 4000)
    s := m.standings(t + 4000)
    TwcCheck(s.Length = 2 && s[1].player = 1 && s[1].dmg = 9000 && s[2].dmg = 6000 && Abs(s[1].share - 0.6) < 0.001 && Abs(s[1].dps - 2250) < 1,
        "standings: most first, shares, DPS over the fight's 4 s (" s[1].dmg " / " s[2].dmg ", " Round(s[1].dps) "/s)")
    TwcCheck(Abs(m.fightSecs(t + 60000) - 4) < 0.01, "a fight over (no damage for its idle time): its length stays 4 s")
    m.hit(3, 100, t + 4000 + m.idleSecs * 1000 + 1)
    s := m.standings(t + 20000)
    TwcCheck(s.Length = 1 && s[1].player = 3 && s[1].name = "Player 4", "a hit after the idle time starts a new fight (" s.Length " rows, '" s[1].name "')")
    ; layout 33's hits: dealt and taken, the breakdown, the history, the whole game, the pin, the chat line
    m.reset(), m.names := Map(0, "Ruzai", 1, "Kaelith"), m.typeNames := Map("Hpal", "Paladin", "nogl", "Ogre Lord", "ngh1", "Ghoul")
    t := 2000000
    H(from, to, amt, src, tgt, attack, dt, at) => m.addHit({ amount: amt, from: from, to: to, src: src, tgt: tgt, attack: attack, dmgType: dt }, at)
    H(0, 12, 1000, "Hpal", "nogl", 1, 4, t), H(0, 12, 3000, "Hpal", "nogl", 0, 14, t + 1000), H(1, 12, 500, "Hblm", "ngh1", 0, 8, t + 1000)
    H(12, 0, 700, "nogl", "Hpal", 1, 4, t + 2000)
    s := m.standings(t + 2000)
    b := m.breakdown(0, "src", t + 2000), bt := m.breakdown(0, "tgt", t + 2000)
    TwcCheck(s.Length = 2 && s[1].dmg = 4000 && s[1].hits = 2 && s[1].max = 3000 && b.Length = 2 && b[1].name = "Magic spell · Paladin" && b[1].dmg = 3000
        && b[2].name = "Attack · Paladin" && Abs(b[1].share - 0.75) < 0.001 && bt.Length = 1 && bt[1].name = "Ogre Lord",
        "dealt: Ruzai 4000 in 2 hits (top 3000); sources '" (b.Length ? b[1].name : "") "' 75%, 'Attack · Paladin'; targets: Ogre Lord")
    m.mode := "taken"
    s := m.standings(t + 2000)
    TwcCheck(s.Length = 1 && s[1].player = 0 && s[1].dmg = 700 && m.breakdown(0, "src", t + 2000)[1].name = "Attack · Ogre Lord",
        "taken: Ruzai took 700, from 'Attack · Ogre Lord' (the creeps' hits on players)")
    m.mode := "dealt", m.filter := "ngh1", m.filterName := "Ghoul"
    s := m.standings(t + 2000)
    TwcCheck(s.Length = 1 && s[1].player = 1 && s[1].dmg = 500, "the pin on Ghoul: only Kaelith's 500 on it")
    m.filter := "nogl", m.filterName := "Ogre Lord"
    rl := m.reportLines(t + 2000)
    TwcCheck(rl.Length = 2 && rl[1] = "Damage on Ogre Lord (fight 0:02):" && rl[2] = "1. Ruzai 4K (100%, 2K/s)", "the chat lines: '" (rl.Length ? rl[1] : "") "' / '" (rl.Length > 1 ? rl[2] : "") "'")
    m.filter := "", m.filterName := ""
    H(1, 12, 9000, "Hblm", "nogl", 0, 8, t + 2000 + m.idleSecs * 1000 + 1)          ; a new fight
    s := m.standings(t + 30000)
    old := (m.page := 1, m.standings(t + 30000)), whole := (m.page := -1, m.standings(t + 30000))
    m.page := 0
    TwcCheck(m.fights.Length = 1 && s.Length = 1 && s[1].dmg = 9000 && old.Length = 2 && old[1].dmg = 4000 && whole[1].player = 1 && whole[1].dmg = 9500
        && whole[2].dmg = 4000 && m.pages().Length = 3 && InStr(m.pageLabel(t + 30000), "Last fight"),
        "a second fight: this one 9000, the one before kept (4000), the whole game adds them (" (whole.Length ? whole[1].dmg : "") "), pages game / before / now")
    m.stepPage(-1), p1 := m.page, m.stepPage(-1), p2 := m.page, m.stepPage(-1), p3 := m.page, m.stepPage(1), m.stepPage(1), m.stepPage(1)
    TwcCheck(p1 = 1 && p2 = -1 && p3 = -1 && m.page = 0, "‹ goes to the fight before, then the whole game (and stops); › back to now")
    ; the feed end to end: the real GameModuleEngine readers over a stand-in layout-33 memory (the ring's
    ; reader once threw on every read, swallowed by tick's try: the meter showed nothing)
    mem := Buffer(Shm.size, 0)
    NumPut("uint", 0x54574331, mem, Shm.magic), NumPut("uint", 34, mem, Shm.layout), NumPut("uint", 1, mem, Shm.dmState)
    StrPut("Ruzai", mem.Ptr + Shm.dmName, 32, "UTF-8"), NumPut("int", 0, mem, Shm.dmColour)
    PutHit(i, amt, from, to, src, tgt, flags, dt, ab := 0, how := 0) {
        p := mem.Ptr + Shm.dmRing + 24 * i
        NumPut("float", amt, p, 0), NumPut("uint", src, p, 4), NumPut("uint", tgt, p, 8), NumPut("uint", 0x1234, p, 12)
        NumPut("uchar", from, p, 16), NumPut("uchar", to, p, 17), NumPut("uchar", flags, p, 18), NumPut("uchar", dt, p, 19), NumPut("uchar", how, p, 22)
        NumPut("uint", ab, mem, Shm.dmRingAbility + 4 * i)
    }
    fake := { base: GameModuleEngine.Prototype }
    fake.DefineProp("live", { call: (*) => mem.Ptr })
    m.reset(), m.names := Map(), m.typeNames := Map(), m.typeN := 0, m.ringSeq := -1, m.lost := 0
    keepGm := m.gm, keepOn := Ini("DamageMeter", "on", 0), m.gm := fake
    IniWrite(1, iniFile, "DamageMeter", "on")
    err := ""
    try {
        m.feed()                                        ; the first read: from where the ring is
        PutHit(0, 1500, 0, 12, 0x4870616C, 0x6E6F676C, 1 | 4, 4)            ; 'Hpal' attacks 'nogl'
        PutHit(1, 700, 12, 0, 0x6E6F676C, 0x4870616C, 1 | 8, 4)             ; and takes a hit back
        PutHit(2, 900, 0, 12, 0x4870616C, 0x6E6F676C, 4, 26, 0x41484662, 1)    ; 'AHfb' by its spell event
        PutHit(3, 400, 0, 12, 0x4870616C, 0x6E6F676C, 4, 26, 0x41484662, 2)    ;   and once by the last cooldown
        PutHit(4, 2000, 0, 12, 0x4870616C, 0x6E6F676C, 4, 26, 0x41303031, 2)   ; 'A001' only guessed
        PutHit(5, 300, 0, 12, 0x4870616C, 0x6E6F676C, 4, 26, 0x41484662, 3)    ; 'AHfb' by the map timer it started
        PutHit(6, 250, 0, 12, 0x4870616C, 0x6E6F676C, 4, 26, 0, 4)             ; inside its attack: on hit
        PutHit(7, 150, 0, 12, 0x4870616C, 0x6E6F676C, 4, 26, 0, 5)             ; inside a hit on it: when hit
        NumPut("int", 8, mem, Shm.dmRingSeq)
        NumPut("uint", 0x4870616C, mem, Shm.dmTypeId), StrPut("Paladin", mem.Ptr + Shm.dmTypeName, 32, "UTF-8")
        NumPut("uint", 0x41484662, mem, Shm.dmTypeId + 4), StrPut("Fire Bolt", mem.Ptr + Shm.dmTypeName + 32, 32, "UTF-8")
        NumPut("uint", 0x41303031, mem, Shm.dmTypeId2), StrPut("Nova", mem.Ptr + Shm.dmTypeName2, 32, "UTF-8")
        NumPut("int", 129, mem, Shm.dmTypeN)
        loop 126
            NumPut("uint", 0x58000000 + A_Index, mem, Shm.dmTypeId + 4 * (A_Index + 1))
        m.feed()
    } catch as e
        err := e.Message
    s := m.standings(), m.mode := "taken", tk := m.standings(), m.mode := "dealt"
    b := s.Length ? m.breakdown(0, "src") : []
    bn := ""
    for r in b
        bn .= (bn = "" ? "" : ", ") r.name " " Round(r.dmg)
    TwcCheck(err = "" && s.Length = 1 && s[1].name = "Ruzai" && s[1].dmg = 5500 && tk.Length = 1 && tk[1].dmg = 700
        && bn = "~Nova 2000, Attack · Paladin 1500, Fire Bolt 1200, ~Fire Bolt 400, On-hit effects · Paladin 250, When-hit effects · Paladin 150",
        "the feed through the real readers: dealt 5500 by 'Ruzai', taken 700; by skill: " bn " (a name from the second table; a guess (~) its own row, never in the skill's; a timer's hit exact; on-hit / when-hit rows)" (err != "" ? " (error: " err ")" : ""))
    m.gm := keepGm, IniWrite(keepOn, iniFile, "DamageMeter", "on")
    m.reset(), m.ringSeq := -1
    m.setSample(true)
    Sleep(1200)
    m.tick()
    hw := m.gui ? m.gui.Hwnd : 0
    vis := hw && DllCall("IsWindowVisible", "ptr", hw)
    shown := 0
    for r in m.rows
        shown += r.name.Visible
    TwcCheck(vis && shown >= 5 && WinGetExStyle(hw) & 0x08000000 && winScale.Has(hw) && winScale[hw].kind = "meter",
        "the sample: the window shows (never takes the focus, scalable as 'meter'), " shown " rows")
    ; a click on the 3rd row's name opens that player's breakdown (it opened row 1's: the binding took the inner loop's index)
    SetTimer(m.sampleFn, 0)                         ; no new hits meanwhile (the rows reordered between the read and the click)
    m.paint(), want := m.shown.Length >= 3 ? m.shown[3].player : -9
    PostMessage(0x201, 1, 0x00050005, m.rows[3].name), PostMessage(0x202, 0, 0x00050005, m.rows[3].name)     ; a click, no focus taken
    Sleep(300)
    got3 := m.detail
    m.closeDetail()
    PostMessage(0x201, 1, 0x00050005, m.rows[2].dmg), PostMessage(0x202, 0, 0x00050005, m.rows[2].dmg)
    Sleep(300)
    TwcCheck(want >= 0 && got3 = want && m.detail >= 0 && m.detail != want, "a row clicked: its own player's breakdown (row 3 -> player " got3 ", wanted " want "; row 2's damage -> player " m.detail ")")
    ; the breakdown's columns: hits and the biggest hit, no DPS; the players' again: DPS
    m.paint(), r1 := m.rows[1], bd := m.breakdown(m.detail)
    r1.name.GetPos(&nx, , &nw), r1.max.GetPos(&mx, , &mw)
    inBd := r1.hits.Visible && r1.max.Visible && !r1.dps.Visible && bd.Length && r1.hits.Text = bd[1].hits "×" && r1.max.Text = "max " DamageMeter.Short(bd[1].max) && nx + nw <= mx && mw > 0
    m.closeDetail(), m.paint()
    r1.dps.GetPos(, , &dw)
    TwcCheck(inBd && r1.dps.Visible && !r1.hits.Visible && !r1.max.Visible && dw > 0,
        "the breakdown: hits and the biggest hit as columns (" r1.hits.Text " / " r1.max.Text "), the name clear of them; the players: DPS again")
    ; the map's own meter (TWRPG's multiboard, layout 55): parsed, and as a view of your own breakdown
    b := DamageMeter.ParseBoard({ state: 1, title: "전투 측정기", cells: [["Skeleton King", "00:14"], ["피해 출처", ""], ["Lightning Blade", "42.5%"],
        ["기타 피해", "29.9%"], ["Lightning Strike", "18.4 %"], ["-r: 측정기 보기", ""]] })
    parsed := b && b.boss = "Skeleton King" && b.time = "00:14" && b.skills.Length = 3 && b.skills[1].name = "Lightning Blade" && b.skills[1].pct = 42.5 && b.skills[3].pct = 18.4
    none := !DamageMeter.ParseBoard({ state: 1, title: "Quests", cells: [["Kills", "12"], ["Gold", "300"]] }) && !DamageMeter.ParseBoard({ state: 0, cells: [] })
    m.mode := "dealt", m.paint(), m.openDetail(1)
    m.board := b, m.localPlayer := m.detail, m.paint()
    chip := m.mapChip.Visible
    m.setKind("map")
    p := m.viewFight().dealt[m.detail], r1 := m.rows[1]
    inMap := r1.name.Text = "Lightning Blade" && r1.share.Text = "42.5%" && r1.dmg.Text = "≈" DamageMeter.Short(p.dmg * 0.425) && !r1.hits.Visible && InStr(m.pageText.Text, "Skeleton King")
    rep := m.reportLines()
    m.localPlayer := m.detail + 1, m.paint()
    gone := !m.mapChip.Visible && m.detailKind = "src"
    m.board := 0, m.localPlayer := -1
    TwcCheck(parsed && none && chip && inMap && rep.Length = 4 && InStr(rep[1], "the map's meter, Skeleton King 00:14") && rep[2] = "1. Lightning Blade 42.5%" && gone,
        "the map's meter: its board parsed (boss, time, 3 sources; a board without % rows: none); your breakdown's Map's view: its split on your total (" r1.dmg.Text ", " r1.share.Text "), into the chat; not yours: Sources again")
    m.closeDetail(), SetTimer(m.sampleFn, 200)
    WinGetPos(, , , &h1, m.gui)
    m.setRows(10), m.tick()
    WinGetPos(, , , &h2, m.gui)
    TwcCheck(m.rows.Length = 10 && h2 > h1, "10 rows: rebuilt taller (" h1 " -> " h2 " px)")
    IniWrite(1, iniFile, "DamageMeter", "on"), m.setSample(false), m.setHidden(true), m.hit(0, 500)
    TwcCheck(!m.wanted() && InStr(m.statusText(), "Hidden") && m.standings().Length, "hidden: not shown, still counting (" m.statusText() ")")
    m.setHidden(false), IniWrite(0, iniFile, "DamageMeter", "on")
    m.setRows(6), m.setSample(false), m.tick()
    TwcCheck(!m.gui || !DllCall("IsWindowVisible", "ptr", m.gui.Hwnd), "the sample off, the meter off: hidden")
    TwcModuleDamage()
    TwcCheckDone()
}
; the damage meter's feed (layout 29; was in tests\checks\module.ahk), over a stand-in memory of its own: the switch pushed, the names, the totals' differences as hits
TwcModuleDamage() {
    global dmgMeter
    mem := Buffer(Shm.size, 0), v := mem.Ptr, m := dmgMeter
    NumPut("uint", 0x54574331, mem, Shm.magic), NumPut("uint", 32, mem, Shm.layout), NumPut("uint", 1, mem, Shm.status)   ; (layout 32: the per-player totals, as the module check had it)
    fake := { base: GameModuleEngine.Prototype }
    fake.DefineProp("live", { call: (*) => mem.Ptr })
    keepGm := m.gm, m.gm := fake
    SetTimer(m.tickFn, 0)                       ; only this check reads the feed (the meter's own 4-a-second read took the hits first now and then)
    IniWrite(1, iniFile, "DamageMeter", "on"), m.reset(), m.names := Map()
    NumPut("uint", 1, v, Shm.dmState), StrPut("Ruzai", v + Shm.dmName + 32 * 3, 32, "UTF-8")
    loop 16
        NumPut("int", -1, v, Shm.dmColour + 4 * (A_Index - 1))
    NumPut("int", 5, v, Shm.dmColour + 4 * 3)                   ; player 3 is orange in this game
    NumPut("int", 6, v, Shm.dmLocal), IniWrite("ruzai#1877", iniFile, "Battle.net", "account")   ; you: slot 6 (your login isn't used)
    NumPut("double", 1000, v, Shm.dmTotal + 8 * 3), NumPut("int", 5, v, Shm.dmSeq)
    m.feed()                                    ; the first read: from here on (what came before isn't this fight's)
    s1 := m.standings().Length
    NumPut("double", 1750, v, Shm.dmTotal + 8 * 3), NumPut("double", 400, v, Shm.dmTotal + 8 * 6), NumPut("uint", 4, v, Shm.dmHits + 4 * 3), NumPut("int", 9, v, Shm.dmSeq)
    m.feed()
    s := m.standings()
    TwcCheck(NumGet(v, Shm.dmOn, "uint") = 1 && !s1 && s.Length = 2 && s[1].player = 3 && s[1].dmg = 750 && s[1].name = "Ruzai" && s[2].dmg = 400 && s[2].name = "Player 7",
        "the feed: switched on, the first read a baseline, then 750 for 'Ruzai' and 400 for slot 6 (the game's name, empty: not your login) (" s.Length " rows, '" s[2].name "')")
    TwcCheck(InStr(m.statusText(), "counting (4 hits"), "its status: " m.statusText())
    TwcCheck(m.colours.Has(3) && m.colours[3] = 5 && !m.colours.Has(6), "colours: player 3's the game's (orange), player 7 none (its slot's)")
    NumPut("double", 0, v, Shm.dmTotal + 8 * 3), NumPut("int", 1, v, Shm.dmSeq), m.feed()      ; a new module: back at 0
    NumPut("double", 50, v, Shm.dmTotal + 8 * 3), NumPut("int", 2, v, Shm.dmSeq), m.feed()
    TwcCheck(m.standings()[1].dmg = 800, "a new module's totals (back at 0): nothing taken off, then counted on (" m.standings()[1].dmg ")")
    others := GameModuleEngine.feedWants.Clone()           ; (any other reader of the feed: off for this, put back after)
    GameModuleEngine.feedWants.Clear(), fake.damageWanted(true, "meter")
    IniWrite(0, iniFile, "DamageMeter", "on"), m.feed()
    TwcCheck(NumGet(v, Shm.dmOn, "uint") = 0, "the meter off: the feed switched off")
    for who, w in others
        if who != "meter"
            GameModuleEngine.feedWants[who] := w
    SetTimer(m.tickFn, 250), m.gm := keepGm
}
SetTimer(TwcMeterRun, -7000)
