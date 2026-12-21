#Requires AutoHotkey v2.0
; ============================================================================
;  StuckKeys - a modifier Windows still holds down after you let go of it.
;  A user's report (2026-12-03): for a while neither moving nor skills worked,
;  while spamming Q and other keys, then it went away by itself. One way that
;  happens: Shift left down (every order queued behind the one going on, so
;  the hero seems to do nothing) until Shift is pressed again. Key-ups go
;  missing on that user's PC (beta.8's report), and a missed one can leave a
;  modifier down: the companion's sends put back the modifiers it believes
;  are held, and the module's click presses them again after.
;  In a game, with the game in front: a Shift / Ctrl / Alt / Win that Windows
;  has down (GetAsyncKeyState) while the keyboard hook says it's up for over
;  a second is let go, and said in companion-debug.log. Not while Sticky Keys
;  is on (it holds them on purpose). A modifier held by itself repeats, so a
;  real hold the hook missed is seen again at once.
; ============================================================================
class StuckKeysEngine {
    static KEYS := [["LShift", 0xA0], ["RShift", 0xA1], ["LControl", 0xA2], ["RControl", 0xA3],
        ["LAlt", 0xA4], ["RAlt", 0xA5], ["LWin", 0x5B], ["RWin", 0x5C]]
    static HOLD := 1000             ; ms down for Windows, up for the hook, before it's let go
    since := Map()                  ; key -> when it was first seen stuck (0 = not)
    released := 0                   ; how many let go this run (the Module check)
    ; what's read and sent, swapped by the check (never real keys there)
    osDown := (vk) => DllCall("GetAsyncKeyState", "int", vk, "short") < 0
    physDown := (name) => GetKeyState(name, "P")
    sendFn := SendInput
    stickyOn := () => StuckKeysEngine.StickyKeysOn()
    lastKeyAt := () => 0            ; when the last quickcast key was pressed (for the log)

    static StickyKeysOn() {
        sk := Buffer(8, 0), NumPut("uint", 8, sk)
        DllCall("SystemParametersInfo", "uint", 0x3A, "uint", 8, "ptr", sk, "uint", 0)   ; SPI_GETSTICKYKEYS
        return NumGet(sk, 4, "uint") & 1                                                ; SKF_STICKYKEYSON
    }
    ; one look (the timer, every 250 ms): active = in a game with the game in front
    tick(active, now := A_TickCount) {
        if !active || (this.stickyOn)() {
            this.since.Clear()
            return
        }
        for k in StuckKeysEngine.KEYS {
            name := k[1], vk := k[2]
            if !(this.osDown)(vk) || (this.physDown)(name) {
                this.since[name] := 0
                continue
            }
            at := this.since.Get(name, 0)
            if !at {
                this.since[name] := now
                continue
            }
            if now - at < StuckKeysEngine.HOLD
                continue
            this.release(name, now - at, now)
            this.since[name] := 0
        }
    }
    release(name, ms, now) {
        ; Alt or Win let go by itself would open a menu: a key of no meaning first (as the module's click does)
        mask := InStr(name, "Alt") || InStr(name, "Win") ? "{vkE8}" : ""
        (this.sendFn)("{Blind}" mask "{" name " up}")
        this.released++
        last := (this.lastKeyAt)()
        DebugLog("stuck key: " name " was down for Windows but up on the keyboard for " ms " ms: let go"
            . (last ? " (the last quickcast key " (now - last) " ms before)" : ""))
    }
}
