; A modifier Windows holds down after you let go (engine\StuckKeys.ahk): let go after a second, only in a game with the
; game in front, not with Sticky Keys on, Alt / Win with a dummy key first. Its own instance, everything stubbed:
; no key is read from the keyboard and none is sent.
TwcStuckKeysRun() {
    sk := StuckKeysEngine(), sent := [], os := Map(), phys := Map(), sticky := false
    sk.osDown := (vk) => os.Get(vk, false)
    sk.physDown := (name) => phys.Get(name, false)
    sk.sendFn := (s) => sent.Push(s)
    sk.stickyOn := () => sticky
    sk.lastKeyAt := () => 1000
    os[0xA0] := true                                    ; LShift down for Windows, up on the keyboard
    sk.tick(true, 1000), sk.tick(true, 1500)
    TwcCheck(sent.Length = 0, "Shift down for Windows, up on the keyboard for 0.5 s: left alone")
    sk.tick(true, 2100)
    TwcCheck(sent.Length = 1 && sent[1] = "{Blind}{LShift up}" && sk.released = 1, "over a second: let go (" (sent.Length ? sent[1] : "nothing") ")")
    phys["LShift"] := true, sent := [], sk.sendFn := (s) => sent.Push(s)
    sk.tick(true, 3000), sk.tick(true, 5000)
    TwcCheck(sent.Length = 0, "held on the keyboard too: never let go")
    phys["LShift"] := false
    sk.tick(false, 6000), sk.tick(false, 8000)
    TwcCheck(sent.Length = 0, "not in a game, or the game not in front: left alone")
    sticky := true
    sk.tick(true, 9000), sk.tick(true, 11000)
    TwcCheck(sent.Length = 0, "Sticky Keys on: left alone (it holds them on purpose)")
    sticky := false, os[0xA0] := false, os[0xA4] := true
    sk.tick(true, 12000), sk.tick(true, 13500)
    TwcCheck(sent.Length = 1 && sent[1] = "{Blind}{vkE8}{LAlt up}", "Alt: a dummy key first, so letting go opens no menu (" (sent.Length ? sent[1] : "nothing") ")")
    os[0xA4] := false, os[0xA2] := true
    sk.tick(true, 14000), os[0xA2] := false, sk.tick(true, 14500), os[0xA2] := true, sk.tick(true, 15200)
    TwcCheck(sent.Length = 1, "Ctrl up for Windows in between: its second starts again")
    TwcCheckDone()
}
SetTimer(TwcStuckKeysRun, -4000)
