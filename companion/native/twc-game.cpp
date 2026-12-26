// ============================================================================
//  twc-game.dll - the TW Companion's in-game module for Warcraft III 1.28f.
//  Loaded into the game by twc-inject.exe when Settings > Game module is on.
//  It does nothing unless the game is exactly 1.28f (build 7680): every
//  address it uses belongs to that build. Before it touches anything it
//  probes those addresses (Probe); if the probe fails it stays idle.
//
//  It talks to the companion through shared memory "Local\TWC_Game_<pid>"
//  (the layout is Shared below; engine/GameModule.ahk reads it): a heartbeat,
//  the game build, the probe result, whether the game waits for a target,
//  and quickcast requests (the companion sends the ability's key and asks
//  for a click, and sets the event "Local\TWC_GameQc_<pid>"; the module
//  clicks the moment the game wants a target).
//  It logs to twc-game.log next to this DLL.
//
//  Every feature is off until the companion turns it on. Quickcast only reads
//  the game UI (through the game's own getter) and clicks with SendInput, as
//  WFE does; game calls that change something run on the game's thread. The
//  writes into the game's code and data: five entries of the health bar's
//  vtable (update, set-unit, hide, show, dtor), the portrait update's entry
//  or its two call sites, the info panel icons' update entries (tooltips),
//  the camera's call to its projection (widescreen), the menu animation's
//  first 6 bytes (Fast menu, the one detour), the FPS unlock's one byte and
//  the latency getters' first 6 bytes; each is checked to still be the
//  game's (or ours) before it's changed, and put back when turned off and on
//  unload (RestoreAll). Frames it adds (timers in the game, health numbers,
//  mana bars, the portrait text) are made with the game's own Storm.dll and
//  constructors; frames it moves or hides are put back by their passes.
//
//  Build: native\build.bat (32-bit, MSVC). Tests: native\tests\run-tests.bat.
// ============================================================================
#include <windows.h>
#include <algorithm>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <math.h>
#include <intrin.h>
#include <initializer_list>

#pragma comment(lib, "version.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "winmm.lib")

static const DWORD BUILD_128F = 7680;

#pragma pack(push, 4)
// layout 33: one hit of the damage feed (UnitDamage), as the record and the units have it
static const int DM_RING = 2048, DM_TYPES = 128, DM_NAMES = 2 * DM_TYPES;
static const int MU_ROWS = 16, MU_COLS = 4;     // layout 55: the multiboard's cells read
struct DmHit {
    float amount;           // what was dealt (after armor and type)
    DWORD srcType, tgtType; // the source's and the target's unit type ([unit+0x30], 'Hpal')
    DWORD target;           // the target unit (its address: an id while it lives)
    BYTE from, to;          // their owners (0-15: 12-15 the neutrals)
    BYTE flags;             // DMH_*: an attack, ranged, the source a hero, the target a hero
    BYTE dmgType;           // the damage type (DAMAGE_TYPE_*: the bit set in the record's +0x14), 0xff none
    BYTE atkType;           // the attack type (ATTACK_TYPE_*: the record's +0x20)
    BYTE weapon;            // the weapon type (the record's +4)
    BYTE how;               // layout 34: how dmRingAbility's ability was found: DMA_* (was padding: 0)
    BYTE pad;
};
// layout 34: a spell hit's ability: the map's spell event it was dealt in, or the source's last cooldown;
// since then (no new fields): 3 the map timer it was dealt in (started in that spell), 4 dealt inside your
// own hit's damage (an on-hit effect: the outer hit's ability, 0 an attack), 5 inside a hit on your unit (a reaction)
static const BYTE DMA_NONE = 0, DMA_EVENT = 1, DMA_COOLDOWN = 2, DMA_TIMER = 3, DMA_ONHIT = 4, DMA_WHENHIT = 5;
static const BYTE DMH_ATTACK = 1, DMH_RANGED = 2, DMH_SRC_HERO = 4, DMH_TGT_HERO = 8;
// layout 36: an enemy's spell as the game fires its SPELL_EFFECT (the boss timers' feed)
static const int BC_RING = 128;
struct BcCast {
    DWORD at;               // GetTickCount() then
    DWORD unit;             // the caster (its address: an id while it lives)
    DWORD unitType;         // its type ([unit+0x30])
    DWORD ability;          // the ability's rawcode ([ability+0x34])
    float hp, hpMax;        // the caster's HP then (0 / 0: not read)
    BYTE owner, pad[3];
};
struct Shared {             // keep in step with engine/GameModule.ahk
    DWORD magic;            // 'TWC1'
    DWORD layout;           // 28
    DWORD build;            // the game's build number (7680 = 1.28f)
    DWORD status;           // 0 starting, 1 running, 2 not 1.28f (idle), 3 stopping / unloaded, 4 unloading (layout 13), 5 can't unload (see the log)
    DWORD heartbeat;        // GetTickCount() at the last update
    DWORD targeting;        // 1 while the game waits for a target
    // layout 2
    DWORD probe;            // 0 not run, 1 passed, 2 failed (probeText says why): nothing acts unless 1
    DWORD ui;               // 0 no game UI seen yet, 1 seen and it checked out
    volatile LONG qcSeq;    // companion: +1 per quickcast request (written last)
    DWORD qcUntil;          // companion: GetTickCount() deadline of the request (0 = cancelled)
    DWORD qcFlags;          // companion: 1 = keep Shift down (a queued order)
    volatile LONG qcDone;   // module: the request it answered
    DWORD qcResult;         // module: 1 clicked, 2 no target wanted in time, 3 the game wasn't in front
    DWORD qcMs;             // module: ms from the request to the click
    char probeText[112];    // "passed" or why it failed
    // layout 3: cooldown and buff timers of the selected unit (ReadTimers)
    DWORD tmWant;           // companion: 1 = keep them up to date (its timer display is on)
    volatile LONG tmSeq;    // module: +1 after each update
    DWORD tmFlags;          // module: 1 cooldowns read, 2 buffs read, 4 items read (layout 11), 0x100 a game getter was refused (see the log)
    float cdLeft[12];       // command card, row by row (4 a row): seconds of cooldown left, 0 = ready / none
    float cdTotal[12];      //   and the full cooldown (0 = unknown)
    DWORD buffCount;        // buff bar slots read (<= 16)
    float buffLeft[16];     // buff bar, left to right: seconds left (0 = none or no timer)
    float buffTotal[16];    //   and its full duration (0 = unknown)
    DWORD buffFlags[16];    //   1 a buff is shown, 2 it's an aura, 4 kept up (refreshed on a beat: its seconds mean nothing; BuffKeptUp),
                            //   8 its time is the map's own timer's (BuffMapTimer: the left / total are that timer's)
    DWORD buffId[16];       //   its type id ('Bxxx', 0 = unknown)
    // layout 4: commands run on the game's thread (RunCommand)
    volatile LONG cmdSeq;   // companion: +1 per command (written last)
    DWORD cmd;              // companion: 1 clear messages, 2 clear chat, 3 multiboard minimise / maximise,
                            //   4 autocast toggle on the command card slot cmdArg (unused since 2026-10-26),
                            //   5 the cooldown ping of the button under the cursor (layout 18: pingText),
                            //   6 the same for card slot cmdArg (0-11 row by row, 12-17 the inventory), 7 every
                            //   card and inventory button on cooldown in one line (layout 47)
    volatile LONG cmdDone;  // module: the command it answered
    DWORD cmdResult;        // module: 1 done, 2 refused (see the log), 3 the game thread didn't run it in time
    // layout 5: health bar size (BarsPass)
    DWORD hbOn;             // companion: 1 = keep the bars at the sizes below (0 = put them back once)
    float hbHeight;         // companion: height, times the game's own (1 = unchanged)
    float hbWidth;          // companion: width, times the game's own (experimental)
    DWORD hbState;          // module: 0 not yet, 1 applied, 2 no health bars seen, 3 refused (see the log)
    float hbDefHeight;      // module: the game's own bar height / width, as first seen
    float hbDefWidth;
    DWORD hbCount;          // module: bars resized in the last pass
    // layout 6: health bar colours (BarUpdateHook)
    DWORD hcOn;             // companion: 1 = colour the bars
    DWORD hcMode;           // companion: 0 by owner, 1 by health
    DWORD hcColours[5];     // companion: 0xAARRGGBB for yours, allies, enemies, neutral hostile, neutral passive (alpha 0: the owner's player colour, layout 12)
    DWORD hcState;          // module: 0 off, 1 on (the bar update is ours), 2 refused (see the log)
    // layout 7: widescreen and FPS unlock (DisplayPass)
    DWORD wsOn;             // companion: 1 = widescreen in games
    DWORD wsState;          // module: 0 off, 1 on in this game, 2 on, waiting for a game, 3 refused (see the log)
    DWORD fpsOn;            // companion: 1 = FPS unlocked
    DWORD fpsLimit;         // companion: the frame rate ceiling (64 at least, as WFE)
    DWORD fpsState;         // module: 0 off, 1 unlocked, 3 refused (see the log)
    DWORD fpsGameLimit;     // module: the game's own frame limit setting, as first read (0 = not read)
    // layout 8: self-cast (WatchSelfCast) and the autocast toggle (command 4)
    DWORD scHeld;           // companion: 0 self-cast off, 1 on, 2 on and its key held (the companion keeps the key from the game)
    DWORD scState;          // module: 0 off, 1 watching, 3 refused (see the log)
    DWORD scCount;          // module: self-casts done
    DWORD cmdArg;           // companion: command 4's command card slot (0-11, row by row)
    // layout 9: lobby latency (LatencyPass)
    DWORD latOn;            // companion: 1 = games you host use latMs
    DWORD latMs;            // companion: the latency, ms (5-1000)
    DWORD latState;         // module: 0 the game's own, 1 set, 3 refused (see the log)
    DWORD latGame[3];       // module: what the game's LAN / single player / Battle.net getters returned (-1 = faulted)
    // layout 10: hiding parts of the UI (UiHidePass)
    DWORD uiHide;           // companion: frames to hide, bits: 1 time of day, 2 minimap, 4 upper menu bar, 8 resource bar, 0x10 idle workers, 0x20 the console's background, 0x40 the buff bar
    DWORD uiState;          // module: frames hidden now (same bits); 0x80000000 = one was refused (see the log)
    // layout 11: frames added to the game (Storm.dll's SMemAlloc)
    DWORD stState;          // module: 0 not checked yet, 1 the game's Storm.dll checks out, 2 none loaded in the game, 3 refused (see the log)
    DWORD itOn;             // companion: timers drawn in the game (TimerFramesPass), bits: 1 cooldowns (card, items), 2 buffs
    DWORD itState;          // module: 0 off, 1 on, 2 waiting (no game yet, or no Storm.dll), 3 refused (see the log)
    DWORD frCount;          // module: text frames made in this game
    DWORD hnOn;             // companion: 1 = health numbers over the health bars (BarExtras)
    DWORD hnMode;           // companion: 0 current, 1 current / max, 2 percent, 3 truncated (13k, 1.5M; an older module: as 0)
    DWORD hnState;          // module: as itState
    DWORD mbOn;             // companion: 1 = mana bars under the health bars of units with mana
    float mbHeight;         // companion: the mana bar's height, times the health bar's (0.25-2)
    DWORD mbState;          // module: as itState
    DWORD hnCount;          // module: health numbers in use
    DWORD mbCount;          // module: mana bars in use
    float itemLeft[6];      // module: inventory slots (in the game's order): seconds of cooldown left (read with the others)
    float itemTotal[6];     //   and the full cooldown
    DWORD prOn;             // companion: 1 = the portrait's HP / mana lines with regen (PortraitHook)
    DWORD prMode;           // companion: 1 = and the percent
    DWORD prState;          // module: 0 off, 1 on, 2 waiting for a game, 3 refused (see the log)
    // layout 12
    float mbWidth;          // companion: the mana bar's width, times the health bar's (0.25-2; 0 = 1)
    // layout 13: a newer module replaces this one while the game runs
    DWORD unload;           // companion: 1 = turn everything off, give it all back and unload (status 4, then 3)
    DWORD stamp;            // module: its own build stamp (the PE header's TimeDateStamp)
    // layout 14: WFE's widescreen UI layout (UiLayoutPass)
    DWORD ulOn;             // companion: 1 = lay the UI out for a wide window as WFE's Upgraded UI does; | 2 = the buff bar raised (WFE's [BUFFUI] ISUPGRADEDBUFFBAR)
    DWORD ulState;          // module: 0 off, 1 laid out, 2 waiting (no game, or the window isn't wide), 3 refused (see the log)
    DWORD ulCount;          // module: frames moved in this game
    // layout 15: detailed tooltips (TooltipHook)
    DWORD ttOn;             // companion: 1 = the info panel's damage / armor tooltips get WFE-style extra lines
    DWORD ttState;          // module: 0 off, 1 on, 3 refused (see the log)
    // layout 16: fast menus (FastMenuPass)
    DWORD fmOn;             // companion: 1 = the menus' transitions near instant, as WFE's Fast Menu
    DWORD fmState;          // module: 0 off, 1 on, 3 refused (see the log)
    // layout 17: the game start countdown of games you host (CountdownPass)
    DWORD csOn;             // companion: 1 = games you host start csSecs after Start Game
    float csSecs;           // companion: the seconds (0-6; WFE's [DELAY] GAMESTART, default 0)
    DWORD csState;          // module: 0 the game's own, 1 set, 3 refused (see the log)
    float csGame;           // module: the game's own countdown, as read (0 = not read)
    // layout 18: allies' abilities on the command card, and cooldown pings
    DWORD alOn;             // companion: 1 = allied units' abilities and cooldowns on the command card (WFE's ISALLYABILITYBAR);
                            //   | 2 = enemies' too (bosses, creeps: AL_ENEMIES, a bit so older modules just see it on)
    DWORD alState;          // module: 0 off, 1 on, 3 refused (see the log)
    DWORD pingOn;           // companion: 1 = keep `hover` up to date (the ping key is on)
    DWORD hover;            // module: 1 the cursor is on a command card or inventory button
    char pingText[128];     // module: command 5's message ("" = nothing to ping)
    // layout 19: WFE's DISPLAYMINUTES, and where the chat opens for a ping
    DWORD tmMinutes;        // companion: m:ss from a minute up, bits: 1 cooldowns ([COOLDOWNUI] DISPLAYMINUTES), 2 buffs ([BUFFUI]); off (WFE's default): whole seconds
    DWORD pingChat;         // module, with command 5: where Enter opens the chat (the Chat dialog's recipient): 0 unknown, 1 all, 2 allies, 3 observers, 4 one player
    // layout 20: how the cooldowns drawn in the game look (every text drawn has a black outline)
    float cdSize;           // companion: their size, times 0.014 (0.75-1.5; 0 = 1)
    float cdGold;           // companion: red from this many seconds left down (0 = always white; the name is from when it was gold)
    DWORD cdReady;          // companion: 1 = "Ready" in green for half a second when one is over
    // layout 21
    DWORD cdSweep;          // companion, while cooldowns are drawn: bit 2 = the game's cooldown clock hidden on command card and inventory buttons and our own sweep drawn in its place (bits 1, 4, 8 are retired, never set: the number badge hide, our ring, 'no shade')
    // layout 22: your hero's buffs, read from the unit itself, whatever is selected (ReadHeroBuffs), and how the buff seconds look
    DWORD hrWant;           // companion: 1 = read them too (with the other timers: tmWant on as well)
    DWORD hrHero;           // module: the hero's type id ('Hpal'; 0 = no hero of yours found)
    DWORD hrAlive;          // module: 1 the hero is alive (its health > 0), 0 dead or none (no alerts then)
    DWORD hrCount;          // module: buffs below (<= 24), in the unit's own order
    DWORD hrId[24];         //   the rawcode ([buff+0x34])
    float hrLeft[24];       //   seconds left (0 = no timer)
    float hrTotal[24];      //   the full time (0 = unknown)
    DWORD hrFlags[24];      //   1 a buff, 2 an aura, 4 positive (the game shows its name green), 8 hrName is the game's, 16 kept up (as buffFlags 4)
    char hrName[24][48];    //   the game's name for it (its Bufftip, colour codes taken out; UTF-8), "" = none found
    float bfSize;           // companion: the buff seconds' size, times WFE's 0.013 (0.75-1.5; 0 = 1)
    float bfGold;           // companion: red from this many seconds left down (0 = always white)
    DWORD bfOpts;           // companion, bits: 1 seconds on auras too (WFE's ISDRAWAURADURATION); 2 (our ring round the buffs) is retired, never set
    // layout 23: a bigger buff bar (BuffBarSizePass; with the widescreen UI on, its UlBuffs)
    float bbScale;          // companion: the buff bar and its icons, times the game's size (1-2; 0 or 1 = the game's own)
    DWORD bbState;          // module: 0 the game's own, 1 bigger now, 2 waiting (no buff bar yet), 3 refused (see the log)
    // layout 24: Battle.net login at game start (LoginPass)
    DWORD blOn;             // companion: 1 = at the main menu go to Battle.net and log in (once per game start; Shift held skips)
    DWORD blState;          // module: 0 idle, 1 Battle.net clicked, 2 at the login screen: asking for the account, 3 Logon clicked, 4 left to you (the log says why), 5 refused
    volatile LONG blSeq;    // companion: +1 once blAccount / blPassword are written (written last)
    volatile LONG blDone;   // module: the blSeq it used
    char blAccount[32];     // companion: the account name (UTF-8)
    char blPassword[64];    // companion: its password, only while blState is 2; the module wipes it once typed in
    // layout 25: after the login, the custom games (AfterLoginPass); blState then: 6 the custom games list open (no game
    // to join: it stays), 7 Join clicked for blGame, 8 the list left to you (a game was selected, or it never got ready)
    DWORD blAfter;          // companion: 1 = once logged in, open the custom games and join blGame if one is set
    char blGame[32];        // companion: the game to join by its name (UTF-8; "" = only open the list)
    // layout 26: the name tip over the unit under the mouse hidden (WFE's [UPGRADEDUI] ISHEROOVERHEADTIP off)
    DWORD utOn;             // companion: 1 = the game never shows it
    DWORD utState;          // module: 0 off, 1 on (its show is ours), 3 refused (see the log)
    // layout 27: quickcast's own state and counts (QcStateLog, QcCount), for the Module check
    DWORD qcState;          // module: 0 no game UI (menus, lobby), 1 ready (the game UI checks out), 2 the getter gives
                            //   something that isn't the game UI (a game ending or starting), 3 reading it faulted, 4 off (the address check failed)
    DWORD qcAsked;          // module: requests answered (this module's life)
    DWORD qcClicked;        //   clicked (or self-cast took the aim)
    DWORD qcNoTarget;       //   the game didn't want a target by the deadline
    DWORD qcNotFront;       //   it did, but the game wasn't in front
    DWORD qcCancelled;      //   the companion called it off first (a key or click during a late watch, a new press)
    // layout 28: quickcast keys as WFE does them (KeyCast): the key's own button pressed on the game thread, then the click
    DWORD qkOn;             // companion: 1 = handle the keys below (0: off, the chat open, the tool paused)
    BYTE qkVk[20];          // companion: the game key (virtual key) of each slot that quickcasts, 0 = none:
                            //   0-11 the command card row by row, 12-17 the inventory (18, 19 unused)
    DWORD qkState;          // module: 0 off, 1 on (the window is ours), 3 refused (see the log)
    DWORD qkPressed;        // module: buttons pressed this way
    DWORD qkClicked;        //   and of those, clicked at the cursor (the game wanted a target)
    // layout 29: the damage feed (UnitDamage): what each player's units deal to other players' units
    DWORD dmOn;             // companion: 1 = watch the damage
    DWORD dmState;          // module: 0 off, 1 on (CUnit's damage entry is ours), 3 refused (see the log)
    volatile LONG dmSeq;    // module: +1 a hit
    DWORD dmPad;            // unused (Shared is packed to 4: the doubles needn't be 8-aligned)
    double dmTotal[16];     // module: damage dealt by each player's units since this module started (the companion takes differences)
    DWORD dmHits[16];       //   and their hits
    char dmName[16][32];    // module: the players' names now (UTF-8), "" for an empty slot; colour codes taken out (layout 30).
                            //   A name changes with the map's -convert (a save's owner's name), as the game's own does
    // layout 30
    int dmColour[16];       // module: each player's colour as GetPlayerColor gives it (0 red ... 11 brown; -1 none)
    // layout 31
    int dmLocal;            // module: your own slot (the game state's local player, -1 none)
    // layout 32: the buffs' map timer lengths kept for good (BuffMatchTimer): the companion's table (ini
    // [BuffTimers]) and the ones the module learns (a buff matched alone, or the last left of several)
    volatile LONG btKnownSeq;  // companion: +1 once the table below is written
    DWORD btKnownN;         // companion: entries in use (64 at most)
    DWORD btKnownId[64];    //   a buff's rawcode
    float btKnownLen[64];   //   its map timer's length (s)
    volatile LONG btNewSeq; // module: +1 a buff's length learned (written first, at [seq & 15])
    DWORD btNewId[16];
    float btNewLen[16];
    // layout 33: the damage feed's hits one by one (players' units against anyone's, the neutrals' against
    // players'), the unit types' names, your selection; the map's text lines (DisplayTextToPlayer & co)
    volatile LONG dmRingSeq; // module: hits written in all; hit n is dmRing[n & (DM_RING - 1)], written before the +1
    DmHit dmRing[DM_RING];
    DWORD dmSelUnit;        // module: your selection's active unit (its address: an id), 0 none
    DWORD dmSelType;        //   its type
    int dmSelOwner;         //   its owner
    volatile LONG dmTypeN;  // module: unit types named below (each written before the +1; DM_TYPES at most)
    DWORD dmTypeId[DM_TYPES];
    char dmTypeName[DM_TYPES][32];  // the type's name as GetUnitName gives it (UTF-8, the codes out)
    volatile LONG mtSeq;    // module: the map's text lines shown to you; line n is mtText[n & 7], written before the +1
    char mtText[8][128];    //   the codes out
    // layout 34: each ring hit's ability (dmRingAbility[n & (DM_RING - 1)], written with the hit, 0 none:
    // an attack or not found; DmHit.how says how), and names 128-255 (dmTypeN counts both tables;
    // abilities are named there too: their rawcodes don't clash with units')
    DWORD dmRingAbility[DM_RING];
    DWORD dmTypeId2[DM_TYPES];
    char dmTypeName2[DM_TYPES][32];
    // layout 35
    DWORD bbUp;             // companion: 1 = the buff bar raised over the console without the Widescreen UI too
                            //   (BuffBarRaisePass; with it on, its layout raises the bar: ulOn bit 2)
    DWORD bbUpState;        // module: 0 off, 1 raised, 2 waiting for the bar (no game), 3 refused (see the log)
    // layout 36: the boss timers' feed: the enemies' spells (BossCastHook) and the boss engaged's HP
    DWORD bcOn;             // companion: 1 = recorded
    DWORD bcState;          // module: 0 off, 1 on, 3 refused (see the log)
    volatile LONG bcSeq;    // module: casts recorded; cast n is bcRing[n & (BC_RING - 1)], written before the +1
    BcCast bcRing[BC_RING];
    DWORD bcWatch;          // companion: a unit to follow (the boss engaged), 0 none
    float bcWatchHp, bcWatchMax;    // module: its HP now and its maximum (each display pass)
    DWORD bcWatchAlive;     // module: 1 alive, 0 dead, gone or none
    // layouts 37-42: reserved for a local part (not in git; see the end of this file): 15 words, its own
    DWORD pvData[15];
    // layout 43: the health numbers' look (the user, 2026-10-31: colours, allies' / enemies' only)
    DWORD hnWho;            // companion: whose bars get a number, bits: 1 yours, 2 allies, 4 enemies, 8 neutral (creeps); 0 = all
    DWORD hnColour;         // companion: 0 white, 1 by health (green, yellow, red), 2 its bar's colour, 3 hnCustom
    DWORD hnCustom;         // companion: the colour of its own, 0xAARRGGBB
    // layout 44: more reserved for the local part: 16 words, its own
    DWORD pvMore[16];
    // layout 45: quickcast keys in a sub menu (a skill that opens one, the Paladin's: WFE's "SA" keybinds)
    BYTE qkSubVk[12];       // companion: while the card shows a sub menu, the game key of each card slot that
                            //   quickcasts there, 0 = none (qkVk's card keys aren't used then: the game's)
    DWORD qkSubSeen;        // module: quickcast keys that came with a sub menu open
    // layout 46: WFE's Slim Cursor (CursorPass) and its INTERFACE ISINVENTORYCOVER off (UiLayoutPass)
    DWORD csrOn;            // companion: 1 = the cursor narrowed back to its shape on a wide window
    DWORD csrState;         // module: 0 off, 1 narrowed, 2 waiting (no cursor model, or the window isn't wide), 3 refused (see the log)
    DWORD icOn;             // companion: 1 = the inventory cover (over the inventory of a unit that has none) moved off the screen
    DWORD icState;          // module: 0 off, 1 moved off, 2 waiting for a game, 3 refused (see the log)
    // layout 48: the chat box as the game has it, for the companion's remaps (FollowChat)
    DWORD chatState;        // module: 0 no game UI (menus, the lobby, loading), 1 closed, 2 open
    // layout 49: a map's dialog on screen (DialogDisplay: the teleport menu...), for the companion's remaps
    DWORD dialogState;      // module: 0 no game UI, 1 none, 2 one shown (its buttons' keys are the game's then)
    // layout 50: the mana bars' colour (WFE's "Mana Bar:" colour; a user's ask, 2026-11-04)
    DWORD mbColour;         // companion: 0xAARRGGBB, 0 = MANA_COLOUR
    // layout 51: straight into the lobby (LoginPass / AfterLoginPass): the join watched and tried again, the steps' times.
    // blState then also: 9 the game wasn't there (blWhy): trying again after blRetry ms, 10 in the lobby
    DWORD blScreen;         // module: the menus' screen ([glue+0x180]: 11 the lobby, 15 Battle.net, 16 the chat room, 17 between
                            //   screens), 0xFFFFFFFF no menus (in a game) or not known
    DWORD blWindowed;       // module: 1 the game is in a window (a window can go over it), 0 full screen, 2 not known yet
    DWORD blRetry;          // companion: ms between tries of the join while the game isn't there (0 = no second try)
    DWORD blRetryFor;       // companion: tries go on for this many ms from the first one
    DWORD blTries;          // module: tries of the join since this game start
    DWORD blT[8];           // module: ms from the game's start to each step (0 = not reached): 0 the main menu up, 1 Battle.net
                            //   clicked, 2 the login screen ready, 3 Logon clicked, 4 Custom Game clicked, 5 the first Join,
                            //   6 the last Join, 7 the lobby
    char blWhy[96];         // module: the game's message from the last try that failed (colour codes taken out; "" none)
    // layout 52: the chat and the trigger messages hidden (MsgHidePass; a user's ask, 2026-11-29)
    DWORD mhOn;             // companion, bits: 1 the chat hidden, 2 the trigger messages hidden
    DWORD mhState;          // module: the bits hidden now; | 0x80000000 refused (see the log)
    // layout 53: the health numbers' size (a user's ask, 2026-11-29)
    float hnSize;           // companion: times NUM_TEXT (0.75-2; 0 = 1)
    // layout 54: the menus' cover (removed in 1.4.0-beta.9: the menus only ran on under it); kept so the layout stays
    DWORD lcOn;             // unused
    DWORD lcState;          // unused
    // layout 55: the map's multiboard as it's shown (MultiboardPass, while the damage feed is on; the user, 2026-12-26:
    // TWRPG's own damage meter is one, its split by skill the map's own)
    LONG muSeq;             // module: one up each time what's below changed (the companion reads it again if it moved meanwhile)
    DWORD muState;          // module: 0 off / none shown, 1 read, 3 refused (a part wasn't the game's: see the log)
    DWORD muRows, muCols;   // module: the board's size (the cells: the first MU_ROWS x MU_COLS)
    char muTitle[64];       // module: its title (UTF-8, colour codes out)
    char muCell[MU_ROWS][MU_COLS][48];  // module: each cell's text (UTF-8, colour codes out)
};
#pragma pack(pop)

// -- 1.28f addresses ---------------------------------------------------------
// Offsets into the game module (from the WFE study, ahk/unryze-wfe-tools/
// FINDINGS.md), each checked in the 1.28f Game.dll (test_gamedll). WFE's base
// is GetModuleHandle("Game.dll"), or the exe when there's no Game.dll (the
// user's 1.28f has a Game.dll); the same rule is used here (Probe).
static const DWORD RVA_GET_UI = 0x3a0b70;       // CGameUI *__fastcall GetGameUI(0, 0): the game UI or 0
static const DWORD RVA_UI_VTABLE = 0xaaa730;    // CGameUI's vtable (WFE files it under "CGameUI")
static const DWORD UI_MODE = 0x1b4;             // CGameUI: the current input mode
static const DWORD UI_TARGET_MODE = 0x210;      // CGameUI: the "pick a target" mode; current == it -> targeting

// The functions later features will use. Probe only checks that each one is
// code in the game module; nothing calls them yet.
struct Known { const char *name; DWORD rva; };
static const Known KNOWN[] = {
    { "game UI getter (targeting check)", RVA_GET_UI },
    { "key input dispatch",                0x3a5ab0 },
    { "game start countdown",              0x324100 },
    { "message frame clear",               0x144750 },
    { "multiboard state 0",                0x4127d0 },
    { "multiboard state 1",                0x4128d0 },
    { "camera projection (widescreen)",    0x1554f0 },
    { "its call (widescreen)",             0x1e0829 },
    { "FPS limiter function",              0x0a5090 },
    { "FPS limiter (patched byte)",        0x0a50ba },
    { "game options",                      0x06bf60 },
    { "game option set",                   0x06dbc0 },
    { "game option apply",                 0x06b3a0 },
    { "game option get",                   0x06c030 },
    { "control click (self-cast)",         0x1407b0 },
    { "latency getter (LAN)",              0x924730 },
    { "latency getter (single player)",    0x929670 },
    { "latency getter (Battle.net)",       0x925f00 },
    { "health bar draw",                   0x09b9d0 },
    { "bar visibility getter",             0x35fcc0 },
    { "bar update",                        0x2dd7d0 },
    { "bar position setter",               0x86a3e0 },
    { "ability display update",            0x6b2700 },
    { "ability matcher",                   0x6a2d90 },
    { "unit regen update",                 0x3e1cb0 },
};

typedef void *(__fastcall *GetUiFn)(int, int);

static HMODULE g_self;
static HANDLE g_map;
static HANDLE g_wake;           // "Local\TWC_GameQc_<pid>": the companion sets it after a request
static Shared *g_shared;
static volatile LONG g_stop;
static char g_logPath[MAX_PATH];
static BYTE *g_base;            // the game module the offsets belong to
static GetUiFn g_getUi;         // set only once the probe passed
static DWORD g_uiVtable;
static DWORD g_imageSize;
static BYTE *g_ui;              // the game UI from the last Targeting() that checked out (0 = none)

static void Log(const char *fmt, ...) {
    FILE *f = nullptr;
    if (fopen_s(&f, g_logPath, "a") || !f)
        return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d.%03d  ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list a;
    va_start(a, fmt);
    vfprintf(f, fmt, a);
    va_end(a);
    fputc('\n', f);
    fclose(f);
}

// the game's build: the low word of its file version ("1.28.5.7680" -> 7680)
static DWORD GameBuild() {
    char exe[MAX_PATH];
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    DWORD h = 0, n = GetFileVersionInfoSizeA(exe, &h);
    if (!n)
        return 0;
    void *buf = HeapAlloc(GetProcessHeap(), 0, n);
    DWORD build = 0;
    VS_FIXEDFILEINFO *fi = nullptr;
    UINT len = 0;
    if (buf && GetFileVersionInfoA(exe, 0, n, buf) && VerQueryValueA(buf, "\\", (void **)&fi, &len) && fi)
        build = LOWORD(fi->dwFileVersionLS);
    if (buf)
        HeapFree(GetProcessHeap(), 0, buf);
    return build;
}

// -- memory checks (nothing here faults: every page is queried first) ----------
static const DWORD EXEC = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
static const DWORD READ = EXEC | PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY;

static bool PageIs(const void *p, DWORD kinds) {
    MEMORY_BASIC_INFORMATION mi;
    return VirtualQuery(p, &mi, sizeof(mi)) && mi.State == MEM_COMMIT && (mi.Protect & kinds) && !(mi.Protect & PAGE_GUARD);
}
static DWORD ImageSize(BYTE *mod) {
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)mod;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        return 0;
    IMAGE_NT_HEADERS32 *nt = (IMAGE_NT_HEADERS32 *)(mod + dos->e_lfanew);
    return nt->Signature == IMAGE_NT_SIGNATURE ? nt->OptionalHeader.SizeOfImage : 0;
}
static bool InImage(DWORD addr, DWORD size) {
    return addr >= (DWORD)g_base && addr - (DWORD)g_base < size;
}

// bytes at a module offset, if that memory is code ("" if not)
static void Bytes(BYTE *mod, DWORD rva, char *out, size_t n) {
    out[0] = 0;
    BYTE *p = mod + rva;
    if (!PageIs(p, EXEC) || !PageIs(p + 7, EXEC))
        return;
    size_t o = 0;
    for (int i = 0; i < 8 && o + 4 < n; i++)
        o += sprintf_s(out + o, n - o, "%02X ", p[i]);
}

// The MSVC RTTI class name of a vtable (".?AVCGameUI@@"), or "" if the game
// has no RTTI there: vtable[-1] -> CompleteObjectLocator -> TypeDescriptor.
static void RttiName(DWORD vt, DWORD size, char *out, size_t n) {
    out[0] = 0;
    DWORD *slot = (DWORD *)vt - 1;
    if (!PageIs(slot, READ))
        return;
    DWORD col = *slot;
    if (!InImage(col, size) || !PageIs((void *)col, READ) || !PageIs((void *)(col + 15), READ) || ((DWORD *)col)[0] != 0)
        return;
    DWORD td = ((DWORD *)col)[3];
    if (!InImage(td, size) || !PageIs((void *)td, READ) || !PageIs((void *)(td + 8 + 63), READ))
        return;
    const char *name = (const char *)(td + 8);
    if (name[0] != '.' || name[1] != '?')
        return;
    strncpy_s(out, n, name, _TRUNCATE);
}

// -- the probe ------------------------------------------------------------------
// Which module the offsets belong to, and whether they look right for 1.28f.
// Logged in full; the companion shows the verdict. Nothing is called here.
static bool Probe(char *why, size_t n) {
    HMODULE exe = GetModuleHandleA(nullptr), game = GetModuleHandleA("Game.dll");
    g_base = (BYTE *)(game ? game : exe);
    Log("modules: Warcraft III.exe at %p, Game.dll at %p; using %s", exe, game, game ? "Game.dll" : "the exe");
    DWORD size = g_imageSize = ImageSize(g_base);
    Log("  image size %08lX", size);
    if (size <= RVA_UI_VTABLE + 16) {
        sprintf_s(why, n, "the game module is too small (%lX)", size);
        return false;
    }
    int code = 0;
    for (const Known &k : KNOWN) {
        char a[64];
        Bytes(g_base, k.rva, a, sizeof(a));
        code += a[0] != 0;
        Log("  %-34s +%06lX  %s", k.name, k.rva, a[0] ? a : "(not code)");
    }
    Log("  %d of %d known offsets are code", code, (int)(sizeof(KNOWN) / sizeof(KNOWN[0])));
    // the getter: code, at a function start (MSVC pads between functions with CC / 90)
    BYTE *get = g_base + RVA_GET_UI;
    if (!PageIs(get, EXEC)) {
        strcpy_s(why, n, "the game UI getter isn't code");
        return false;
    }
    if (get[-1] != 0xCC && get[-1] != 0x90 && get[-1] != 0xC3) {
        sprintf_s(why, n, "the game UI getter isn't a function start (%02X before it)", get[-1]);
        return false;
    }
    // the vtable: data (not code) in the module, its first entries code in the module
    DWORD vt = (DWORD)(g_base + RVA_UI_VTABLE);
    if (!PageIs((void *)vt, READ) || PageIs((void *)vt, EXEC)) {
        strcpy_s(why, n, "the game UI vtable isn't data");
        return false;
    }
    for (int i = 0; i < 4; i++) {
        DWORD f = ((DWORD *)vt)[i];
        if (!InImage(f, size) || !PageIs((void *)f, EXEC)) {
            sprintf_s(why, n, "game UI vtable entry %d (%08lX) isn't game code", i, f);
            return false;
        }
    }
    char rtti[64];
    RttiName(vt, size, rtti, sizeof(rtti));
    Log("  game UI vtable +%06lX: RTTI name %s", RVA_UI_VTABLE, rtti[0] ? rtti : "(none)");
    if (rtti[0] && !strstr(rtti, "CGameUI@")) {
        sprintf_s(why, n, "the vtable at +%lX is %s, not CGameUI", RVA_UI_VTABLE, rtti);
        return false;
    }
    g_uiVtable = vt;
    // For detailed tooltips later (study_tooltips2.md): does the game reach the
    // info panel's damage / armor icon updates through their vtables? Logged
    // only (which entry, if any); nothing is changed.
    static const struct { const char *name; DWORD vt, fn; } TIPS[] = {
        { "damage icon", 0xaaf5a8, 0x4089d0 }, { "armor icon", 0xaaf61c, 0x4083a0 } };
    for (const auto &t : TIPS) {
        DWORD *v = (DWORD *)(g_base + t.vt);
        char name[64];
        RttiName((DWORD)v, size, name, sizeof(name));
        int slot = -1;
        for (int i = 0; i < 128 && PageIs(v + i, READ); i++)
            if (v[i] == (DWORD)(g_base + t.fn)) {
                slot = i;
                break;
            }
        if (slot >= 0)
            Log("  tooltips: the %s update +%06lX is vtable +%06lX entry +%X (RTTI %s)", t.name, t.fn, t.vt, slot * 4, name[0] ? name : "(none)");
        else
            Log("  tooltips: the %s update +%06lX isn't in the first 128 entries of vtable +%06lX (RTTI %s)", t.name, t.fn, t.vt, name[0] ? name : "(none)");
    }
    strcpy_s(why, n, "passed");
    return true;
}

// -- Storm.dll ---------------------------------------------------------------------
// The features that add frames to the game (health numbers, mana bars, timers
// drawn in the game) allocate them with Storm's SMemAlloc (ordinal 401), as WFE
// does: the game frees its frames with its own Storm, so only the Storm.dll the
// game has loaded will do, never a copy loaded here (study_storm.md). Checked
// once: ordinals 401 / 403 must be SMemAlloc / SMemFree as in the 1.28f
// Storm.dll (each pushes its own name for its error message).
typedef void *(__stdcall *SMemAllocFn)(DWORD size, const char *name, DWORD line, DWORD flags);
typedef BOOL(__stdcall *SMemFreeFn)(void *p, const char *name, DWORD line, DWORD flags);
static const DWORD STORM_128F_STAMP = 0x5956EFF4, STORM_128F_SIZE = 0x62000;   // the 1.28f Storm.dll (2017-07-01)

static SMemAllocFn g_smemAlloc;
static SMemFreeFn g_smemFree;

// does f start with head and push (at +at) a pointer to name inside the image
static bool StormFn(BYTE *storm, DWORD size, const BYTE *f, const BYTE *head, int nhead, int at, const char *name) {
    if ((DWORD)(f - storm) >= size || !PageIs(f, EXEC) || !PageIs(f + at + 4, EXEC))
        return false;
    if (memcmp(f, head, nhead) || f[at] != 0x68)
        return false;
    DWORD s = *(const DWORD *)(f + at + 1);
    size_t n = strlen(name) + 1;
    return s - (DWORD)storm < size && PageIs((void *)s, READ) && PageIs((void *)(s + n - 1), READ) && !memcmp((void *)s, name, n);
}

// the module and its two functions: 1 checks out, 2 none in the game, 3 not the functions expected
static int StormCheckAt(BYTE *storm, const BYTE *alloc, const BYTE *freeFn) {
    static const BYTE A[] = { 0x55, 0x8B, 0xEC, 0x51, 0x83, 0x3D }, F[] = { 0x55, 0x8B, 0xEC, 0x83, 0x3D };
    if (!storm)
        return 2;
    DWORD size = ImageSize(storm);
    if (!size || storm == g_base)
        return 3;
    IMAGE_NT_HEADERS32 *nt = (IMAGE_NT_HEADERS32 *)(storm + ((IMAGE_DOS_HEADER *)storm)->e_lfanew);
    DWORD stamp = nt->FileHeader.TimeDateStamp;
    bool known = stamp == STORM_128F_STAMP && size == STORM_128F_SIZE;
    Log("Storm.dll: loaded at %p, built %08lX, image %lX (%s)", storm, stamp, size, known ? "the 1.28f Storm.dll" : "not the known 1.28f build");
    if (!alloc || !freeFn || !StormFn(storm, size, alloc, A, sizeof(A), 0x15, "SMemAlloc()") || !StormFn(storm, size, freeFn, F, sizeof(F), 0x27, "SMemFree()")) {
        Log("  refused: ordinals 401 / 403 aren't SMemAlloc / SMemFree as in 1.28f");
        if (alloc && PageIs(alloc, READ) && PageIs(alloc + 31, READ)) {
            char b[3 * 32 + 1];
            for (int i = 0; i < 32; i++)
                sprintf_s(b + 3 * i, sizeof(b) - 3 * i, "%02X ", alloc[i]);
            Log("  401 at %p: %s", alloc, b);
        }
        return 3;
    }
    g_smemAlloc = (SMemAllocFn)alloc, g_smemFree = (SMemFreeFn)freeFn;
    Log("  SMemAlloc (401) at %p, SMemFree (403) at %p: check out", alloc, freeFn);
    return 1;
}

// once, the first time a frame feature is on (1 = SMemAlloc can be used)
static int StormCheck() {
    static int r;
    if (!r) {
        HMODULE st = GetModuleHandleA("Storm.dll");
        if (!st)
            Log("Storm.dll isn't loaded in the game: health numbers, mana bars and timers in the game stay off");
        r = StormCheckAt((BYTE *)st, st ? (BYTE *)GetProcAddress(st, MAKEINTRESOURCEA(401)) : nullptr,
                         st ? (BYTE *)GetProcAddress(st, MAKEINTRESOURCEA(403)) : nullptr);
        g_shared->stState = r;
    }
    return r;
}

// -- the game UI -------------------------------------------------------------------
// The game's getter with (0, 0) only returns the UI (0 outside a game), never
// creates it; WFE calls it the same way. Called from this thread, so every
// read is guarded.
static void *ReadUi(DWORD *vt, DWORD *mode, DWORD *target) {
    __try {
        void *ui = g_getUi(0, 0);
        if (ui) {
            *vt = *(DWORD *)ui;
            *mode = *(DWORD *)((BYTE *)ui + UI_MODE);
            *target = *(DWORD *)((BYTE *)ui + UI_TARGET_MODE);
        }
        return ui;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return (void *)-1;
    }
}

// 1 = waiting for a target, 0 = not, -1 = no game UI (or it can't be trusted)
static DWORD g_qcSt;                // quickcast's state as Targeting last saw it (Shared::qcState's values)
static int Targeting() {
    if (!g_getUi)
        return g_qcSt = 4, -1;
    DWORD vt = 0, mode = 0, target = 0;
    void *ui = ReadUi(&vt, &mode, &target);
    if (ui == (void *)-1) {
        static int faults;
        if (faults++ < 5)
            Log("reading the game UI faulted");
        return g_qcSt = 3, -1;
    }
    g_ui = nullptr;
    static int odd;                     // reads in a row whose object wasn't the game UI
    if (!ui)
        return odd = 0, g_qcSt = 0, -1;
    if (vt != g_uiVtable) {
        // the getter returned something that isn't the game UI: the game UI being torn down as a
        // game ends (a C++ destructor leaves its base classes' vtables in it meanwhile) or not built
        // yet. Never a stop: until it's the game UI again, no targeting, so no click. It was a stop
        // for good after 5 reads (150 ms): quickcast died at the end of a game until WC3 was
        // restarted (the user, 2026-10-27); then (1fa7dca) after 50 reads if the game UI was never
        // seen, still a stop for good (and reads come every 1 ms while a request is open). Wrong
        // addresses for a game would only mean no targeting ever: logged once, not a stop
        if (++odd == 1)
            Log("the game UI's getter returned %p with vtable %08lX, not +%lX: watching", ui, vt, RVA_UI_VTABLE);
        static bool told;
        if (odd == 50 && !g_shared->ui && !told) {
            told = true;
            Log("the game UI's getter never gave the game UI yet (50 odd reads, vtable %08lX): quickcast waits for it "
                "(if no 'game UI at ...' line ever follows, its addresses are wrong for this game)", vt);
        }
        return g_qcSt = 2, -1;
    }
    if (odd >= 5)
        Log("the game UI is back (after %d odd reads)", odd);
    odd = 0;
    g_qcSt = 1;
    if (!g_shared->ui) {
        g_shared->ui = 1;
        Log("game UI at %p (vtable checks out); mode %08lX, target mode %08lX", ui, mode, target);
    }
    g_ui = (BYTE *)ui;
    return target && mode == target;
}

// -- calling the game's getters --------------------------------------------------
// Buff and cooldown times come from the game's own timer objects, through
// their getters (as WFE does), called on the game's thread (TimersPass). A
// tiny x86 decoder walks each one to its ret first and refuses it if it calls
// out (other than into such getters, up to 3 calls deep: 1.28f's cooldown
// time left is one), jumps indirectly, or uses an instruction it doesn't
// know. A refused getter is logged with its bytes (and the function in it
// that was refused) and never called.
enum { I_BAD = -1, I_OK, I_RET, I_CALL, I_JMP, I_JCC };

static int ModrmLen(const BYTE *p) {        // the ModRM byte, SIB and displacement
    int mod = p[0] >> 6, rm = p[0] & 7, n = 1;
    if (mod == 3)
        return 1;
    if (rm == 4) {
        n++;
        if (mod == 0 && (p[1] & 7) == 5)
            n += 4;
    } else if (mod == 0 && rm == 5)
        n += 4;
    return n + (mod == 1 ? 1 : mod == 2 ? 4 : 0);
}

// one instruction's length (0 and I_BAD if it's not one this allows)
static int Decode(const BYTE *p, int *kind, const BYTE **target) {
    const BYTE *s = p;
    bool o16 = false;
    *kind = I_OK;
    for (;;) {
        BYTE b = *p;
        if (b == 0x66)
            o16 = true, p++;
        else if (b == 0xF2 || b == 0xF3 || b == 0x2E || b == 0x3E || b == 0x26 || b == 0x36 || b == 0x64 || b == 0x65)
            p++;
        else
            break;
        if (p - s > 4)
            return *kind = I_BAD, 0;
    }
    int iz = o16 ? 2 : 4, n = 0;
    BYTE op = *p++;
    if (op < 0x40 && op != 0x0F) {
        if ((op & 7) >= 6)
            return *kind = I_BAD, 0;            // segment push/pop, BCD
        n = (op & 7) < 4 ? ModrmLen(p) : (op & 7) == 4 ? 1 : iz;
    } else if (op >= 0x40 && op <= 0x5F)
        n = 0;
    else if (op == 0x68)
        n = iz;
    else if (op == 0x6A)
        n = 1;
    else if (op == 0x69)
        n = ModrmLen(p) + iz;
    else if (op == 0x6B)
        n = ModrmLen(p) + 1;
    else if (op >= 0x70 && op <= 0x7F)
        *kind = I_JCC, *target = p + 1 + (signed char)*p, n = 1;
    else if (op == 0x80 || op == 0x83 || op == 0xC0 || op == 0xC1 || op == 0xC6)
        n = ModrmLen(p) + 1;
    else if (op == 0x81 || op == 0xC7)
        n = ModrmLen(p) + iz;
    else if ((op >= 0x84 && op <= 0x8B) || op == 0x8D || (op >= 0xD0 && op <= 0xD3) || (op >= 0xD8 && op <= 0xDF))
        n = ModrmLen(p);
    else if ((op >= 0x90 && op <= 0x99) || op == 0x9E || op == 0x9F || op == 0xC9)
        n = 0;
    else if (op >= 0xA0 && op <= 0xA3)
        n = 4;
    else if (op == 0xA8 || (op >= 0xB0 && op <= 0xB7))
        n = 1;
    else if (op == 0xA9 || (op >= 0xB8 && op <= 0xBF))
        n = iz;
    else if (op == 0xC3)
        *kind = I_RET;
    else if (op == 0xC2)
        *kind = I_RET, n = 2;
    else if (op == 0xE8 || op == 0xE9)
        *kind = op == 0xE8 ? I_CALL : I_JMP, *target = p + 4 + *(const LONG *)p, n = 4;
    else if (op == 0xEB)
        *kind = I_JMP, *target = p + 1 + (signed char)*p, n = 1;
    else if (op == 0xF6 || op == 0xF7)
        n = ModrmLen(p) + (((*p >> 3) & 7) < 2 ? (op == 0xF6 ? 1 : iz) : 0);
    else if (op == 0xFE || op == 0xFF) {
        int reg = (*p >> 3) & 7;                // FF /2 /3 call, /4 /5 jmp: refused
        if (reg >= 2 && !(op == 0xFF && reg == 6))
            return *kind = I_BAD, 0;
        n = ModrmLen(p);
    } else if (op == 0x0F) {
        BYTE o2 = *p++;
        if (o2 >= 0x80 && o2 <= 0x8F)
            *kind = I_JCC, *target = p + 4 + *(const LONG *)p, n = 4;
        else if (o2 == 0x10 || o2 == 0x11 || o2 == 0x14 || o2 == 0x15 || o2 == 0x1F || (o2 >= 0x28 && o2 <= 0x2F && o2 != 0x2B)
                 || (o2 >= 0x40 && o2 <= 0x4F) || (o2 >= 0x51 && o2 <= 0x5F) || o2 == 0x6E || o2 == 0x7E || (o2 >= 0x90 && o2 <= 0x9F)
                 || o2 == 0xAF || o2 == 0xB6 || o2 == 0xB7 || o2 == 0xBC || o2 == 0xBD || o2 == 0xBE || o2 == 0xBF || o2 == 0xD6 || o2 == 0xE6)   // BC / BD bsf / bsr (the game's float maths)
            n = ModrmLen(p);
        else
            return *kind = I_BAD, 0;
    } else
        return *kind = I_BAD, 0;
    return (int)(p - s) + n;
}

static bool IsGameCode(const BYTE *p) {
    return g_base && p >= g_base && (DWORD)(p - g_base) < g_imageSize && PageIs(p, EXEC);
}

static void LogBytes(const char *what, const BYTE *f) {
    char b[3 * 48 + 1];
    int o = 0;
    for (int i = 0; i < 48 && PageIs(f + i, READ); i++)
        o += sprintf_s(b + o, sizeof(b) - o, "%02X ", f[i]);
    b[o] = 0;
    Log("  %s +%06lX: %s", what, (DWORD)(f - g_base), b);
}

// Walks a getter to its last ret. A function at depth < most may call (or
// tail-jump to) functions that pass at depth + 1; at most, none. g_walkBad is
// where the walk was refused (the function's start).
static const BYTE *g_walkBad;
static bool WalkGetter(const BYTE *f, int depth, int most = 1) {
    g_walkBad = f;
    if (!IsGameCode(f))
        return false;
    const BYTE *p = f, *furthest = f;              // furthest: the furthest branch target inside it
    for (int i = 0; i < 200; i++) {
        if (!IsGameCode(p) || !PageIs(p + 15, EXEC))
            return false;
        int kind;
        const BYTE *t = nullptr;
        int n = Decode(p, &kind, &t);
        if (kind == I_BAD || n <= 0)
            return false;
        bool inside = t && t >= f && t < f + 1024;
        if (kind == I_CALL && (depth >= most || !WalkGetter(t, depth + 1, most)))
            return false;
        if (kind == I_JCC) {
            if (!inside)
                return g_walkBad = f, false;
            if (t > furthest)
                furthest = t;
        }
        if (kind == I_JMP) {
            if (inside) {
                if (t > furthest)
                    furthest = t;
            } else if (depth >= most || !WalkGetter(t, depth + 1, most))
                return false;
        }
        p += n;
        // the end: a ret or an unconditional jump, with no branch landing further on
        if ((kind == I_RET || kind == I_JMP) && p > furthest)
            return true;
        g_walkBad = f;
    }
    return false;
}

static const int GETTER_DEPTH = 3;

// cached verdict per getter; a refused one is logged once with its bytes
static bool SafeGetter(const BYTE *f) {
    static struct { const BYTE *f; bool ok; } seen[32];
    static int n;
    for (int i = 0; i < n; i++)
        if (seen[i].f == f)
            return seen[i].ok;
    bool ok = WalkGetter(f, 0, GETTER_DEPTH);
    if (n < 32) {
        seen[n].f = f, seen[n].ok = ok, n++;
        if (!ok) {
            Log("timers: refused to call the game getter at +%06lX (not a plain getter):", (DWORD)(f - g_base));
            LogBytes("bytes", f);
            if (g_walkBad != f && IsGameCode(g_walkBad))
                LogBytes("refused in the function", g_walkBad);
        } else
            Log("timers: game getter at +%06lX checks out", (DWORD)(f - g_base));
    }
    if (!ok)
        g_shared->tmFlags |= 0x100;
    return ok;
}

// obj's virtual function at byte offset slot, if it's a game getter that's safe to call
static const BYTE *Virtual(const void *obj, DWORD slot) {
    DWORD fn = 0;
    __try {
        DWORD vt = *(const DWORD *)obj;
        if (vt < (DWORD)g_base || vt - (DWORD)g_base >= g_imageSize)
            return nullptr;
        fn = *(const DWORD *)(vt + slot);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
    return SafeGetter((const BYTE *)fn) ? (const BYTE *)fn : nullptr;
}

static DWORD GameCall(const void *fn, DWORD rc, DWORD rd, int n, const DWORD *a);
static bool Finite(float f) { return f == f && f >= 0 && f < 1e6f; }

// timer->getter(&out): vtable +0x18 the time left, +0x10 the full time (WFE's use). Through
// GameCall: whichever class the object is, esp is right after it (the 1.28f ones pop 4,
// the buff's int getters none; the decoder doesn't look at a ret's size)
static float TimerValue(const void *timer, DWORD slot) {
    const BYTE *f = Virtual(timer, slot);
    if (!f)
        return 0;
    float out = 0;
    __try {
        DWORD a = (DWORD)&out;
        GameCall(f, (DWORD)timer, 0, 1, &a);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
    return Finite(out) ? out : 0;
}
static int VirtualInt(const void *obj, DWORD slot) {
    const BYTE *f = Virtual(obj, slot);
    if (!f)
        return 0;
    __try {
        return (int)GameCall(f, (DWORD)obj, 0, 0, nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

// -- cooldown and buff timers ----------------------------------------------------
// Read the way WFE's Cooldown UI and BUFFUI do (study_cooldownui.md,
// study_buffs.md): the command card ([ui+0x3c8]) and the buff bar
// ([[[ui+0x3c4]+0x130]+0x16c]) are both grids: rows +0x124, columns +0x128, a
// row table at +0x154 (16 bytes a row: +4 count, +8 the buttons).
static const DWORD RVA_COMMAND_BUTTON_VTABLE = 0xaad9b8;    // CCommandButton ([0x1013a6ec]): a simple frame, anchored to as it is
static const DWORD ID_AHER = 'AHer', ID_ASID = 'Asid', ID_ASUD = 'Asud', ID_ASEI = 'Asei', ID_AMAI = 'Amai', ID_ASEL = 'Asel', ID_APIT = 'Apit';

static BYTE *GridButton(BYTE *bar, int row, int col) {
    BYTE *rows = *(BYTE **)(bar + 0x154);
    if (!rows)
        return nullptr;
    BYTE *r = rows + row * 16;
    if ((DWORD)col >= *(DWORD *)(r + 4) || !*(BYTE **)(r + 8))
        return nullptr;
    return (*(BYTE ***)(r + 8))[col];
}

// a command or inventory button's cooldown (WFE's 0x10023850 without its shop path)
// a rawcode as it's written ('AHhb'; in memory its bytes are the other way round)
struct IdText { char s[5]; IdText(DWORD id) { for (int i = 0; i < 4; i++) s[i] = (char)(id >> (24 - 8 * i)); s[4] = 0; } };
// -> what it found, for the cooldowns' log: CD_BUTTON, | CD_ABILITY data and an ability with a
// cooldown to show, | CD_COOLING its flags say cooling down, | CD_MODEL the game's cooldown sweep
// [+0x19c] (+0x3e1a60 makes it the first time the button shows a cooldown, +0x4070f4). The times
// are read only with the sweep there, as WFE's Cooldown UI; the rest is counted for the log.
static const int CD_BUTTON = 1, CD_MODEL = 2, CD_ABILITY = 4, CD_COOLING = 8;
static int ButtonCooldown(BYTE *btn, float *left, float *total) {
    BYTE *data, *ab;
    if (!btn)
        return 0;
    int found = CD_BUTTON | (*(DWORD *)(btn + 0x19c) ? CD_MODEL : 0);
    if (!(data = *(BYTE **)(btn + 0x190)) || !(ab = *(BYTE **)(data + 0x6d4)))
        return found;
    DWORD id = *(DWORD *)(ab + 0x34), fl = *(DWORD *)(ab + 0x20);
    if (id == ID_AHER || id == ID_ASID || id == ID_ASUD || id == ID_ASEI || id == ID_AMAI || id == ID_ASEL || id == ID_APIT)
        return found;                           // hero skill menu, shops: no cooldown to show
    bool cooling = (fl & 0x200) && !(fl & 0x400);
    found |= CD_ABILITY | (cooling ? CD_COOLING : 0);
    // the first in-game test showed no cooldowns on the card and nothing static explains it
    // (study_cd2.md): the first abilities seen and the first cooling down ones go to the log
    static int seen, cools;
    if (seen < 4)
        seen++, Log("cooldowns: button %p ability '%s' flags %08lX (cooling: %s, cooldown model: %s)", btn, IdText(id).s, fl, cooling ? "yes" : "no", found & CD_MODEL ? "yes" : "none yet");
    if (!cooling || !(found & CD_MODEL))
        return found;
    *left = TimerValue(ab + 0xd0, 0x18);
    *total = TimerValue(ab + 0xd0, 0x10);
    if (cools < 3)
        cools++, Log("cooldowns: '%s' %.1f s of %.1f left (timer vtable +%06lX)", IdText(id).s, *left, *total, *(DWORD *)(ab + 0xd0) - (DWORD)g_base);
    return found;
}

// what a read of the card found, logged a few times (the first in-game test showed no
// cooldowns and nothing in the log said why): the first read, the first with an ability on a
// button with its cooldown model, the first with one cooling down; an unreadable card once
static void CooldownsLog(BYTE *card, int rows, int cols, const int *found, int n) {
    static int logged;                      // bits: 1 first read, 2 an ability, 4 cooling, 8 unreadable
    int buttons = 0, models = 0, abilities = 0, cooling = 0, cmd = 0;
    for (int i = 0; i < n; i++) {
        buttons += (found[i] & CD_BUTTON) != 0, models += (found[i] & CD_MODEL) != 0;
        abilities += (found[i] & CD_ABILITY) != 0, cooling += (found[i] & CD_COOLING) != 0;
    }
    for (int r = 0; r < rows; r++)
        for (int c = 0; c < cols; c++) {
            BYTE *b = GridButton(card, r, c);
            cmd += b && *(DWORD *)b == (DWORD)(g_base + RVA_COMMAND_BUTTON_VTABLE);
        }
    int why = !(logged & 1) ? 1 : abilities && !(logged & 2) ? 2 : cooling && !(logged & 4) ? 4 : 0;
    if (!why)
        return;
    logged |= why;
    if (why == 1)
        logged |= (abilities ? 2 : 0) | (cooling ? 4 : 0);   // the first read says it all already
    Log("cooldowns: the command card %p is %dx%d: %d buttons (%d command buttons, vtable +%06lX), %d with an ability, %d cooling down, %d with the game's cooldown model [+0x19C]",
        card, rows, cols, buttons, cmd, RVA_COMMAND_BUTTON_VTABLE, abilities, cooling, models);
}
static void ReadCooldowns(BYTE *ui) {
    BYTE *card = *(BYTE **)(ui + 0x3c8);
    int rows = card ? *(int *)(card + 0x124) : 0, cols = card ? *(int *)(card + 0x128) : 0;
    if (!card || rows <= 0 || cols <= 0 || rows > 3 || cols > 4) {
        static bool said;
        if (!said)
            said = true, Log("cooldowns: the command card [ui+0x3C8] = %p (%d x %d) isn't readable: no cooldowns", card, rows, cols);
        return;
    }
    int found[12] = {};
    for (int r = 0; r < rows; r++)
        for (int c = 0; c < cols; c++)
            found[r * 4 + c] = ButtonCooldown(GridButton(card, r, c), &g_shared->cdLeft[r * 4 + c], &g_shared->cdTotal[r * 4 + c]);
    CooldownsLog(card, rows, cols, found, 12);
    g_shared->tmFlags |= 1;
}

// The inventory, as WFE's Cooldown UI finds it (0x1008255e..0x10082892):
// [[ui+0x3c4]+0x148], count +0x12c, 8-byte entries at [+0x130], the button at +4
static BYTE *ItemButton(BYTE *ui, int i) {
    BYTE *p = *(BYTE **)(ui + 0x3c4);
    if (!p || !(p = *(BYTE **)(p + 0x148)))
        return nullptr;
    int n = *(int *)(p + 0x12c);
    BYTE *a = *(BYTE **)(p + 0x130);
    return a && i < n && n <= 6 ? *(BYTE **)(a + i * 8 + 4) : nullptr;
}
static void ReadItems(BYTE *ui) {
    for (int i = 0; i < 6; i++)
        ButtonCooldown(ItemButton(ui, i), &g_shared->itemLeft[i], &g_shared->itemTotal[i]);
    g_shared->tmFlags |= 4;
}

// The buff bar's buffs, as WFE's BUFFUI reads them (study_buffs2.md; read by hand in
// WFEDll and checked in the 1.28f Game.dll): each indicator [+0x90] shown / [+0x94] visible
// (the game's show / hide set them), its buff [+0x978]; aura: vt+0x1e8 (CBuff 0, CBuffAura 1);
// the rawcode [buff+0x34] (the game looks its data up with it, +0x45b9e8); time left from the
// timer at +0x84 (CAgentTimerExtended, vt+0x18), or +0xac while [+0x48] > 0 (paused); the full
// time [+0xc8] when the buff's unit (AgentOwner) is a hero, else [+0xc0] (WFE's 0x10038600,
// its hero test 0x100417b0: a CUnit whose type id starts with a capital, or [unit+0x1f0]).
// Four kinds ('Bpsd', 'BIpd', 'Bcsd', 'Bssd' by their vt+0x1c tag) keep their time on a
// linked buff: the handle pair at +0x114 -> [obj+0x54], tagged 'B...' (WFE's 0x10038550).
static BYTE *V(BYTE *f);
static const DWORD RVA_HANDLE_LOOKUP = 0x7e090; // __fastcall obj(id1, id2) (WFE's [0x1013ba2c])
typedef void *(__fastcall *LookupFn)(DWORD, DWORD);
static const DWORD RVA_UNIT_VT = 0xb68914;       // CUnit (its vt+0xec is the owner [+0x58], +0x6b9f30)
static const DWORD BUFF_UNIT = 0x30, BUFF_ID = 0x34, BUFF_LINK = 0x114;
// A buff's or ability's unit (both are agents): [+0x30] once the game has cached it, else
// through the agent's own handle pair +0xc / +0x10, as the game's +0x7f820 does (lookup
// +0x7e090, tagged '+agl' at [+0xc], its [+0x30] u, alive when [u+0x20] == 0, the unit
// [u+0x54]; e.g. its ability code +0x460914: [+0x30], else +0x7f820). Done by hand as WFE's
// 0x1007f649 (the game's dereferences a refused lookup), with the game's tag check added.
static const DWORD AGENT_HANDLE = 0xc, AGENT_OWNER = 0x30, HANDLE_TAG = 0xc, HANDLE_OWNER = 0x30, HANDLE_DEAD = 0x20, HANDLE_OBJ = 0x54;
static BYTE *AgentObject(DWORD *pair) {
    if (pair[0] == 0xFFFFFFFF || pair[1] == 0xFFFFFFFF)
        return nullptr;
    BYTE *x = (BYTE *)((LookupFn)(g_base + RVA_HANDLE_LOOKUP))(pair[0], pair[1]);
    return x && *(DWORD *)(x + HANDLE_TAG) == '+agl' ? x : nullptr;
}
static BYTE *AgentOwner(BYTE *a) {
    BYTE *u = *(BYTE **)(a + AGENT_OWNER), *x;
    if (u)
        return u;
    if (!(x = AgentObject((DWORD *)(a + AGENT_HANDLE))) || !(u = *(BYTE **)(x + HANDLE_OWNER)))
        return nullptr;
    return !*(DWORD *)(u + HANDLE_DEAD) ? *(BYTE **)(u + HANDLE_OBJ) : nullptr;
}
static bool IsUnit(BYTE *u) {
    return u && (DWORD)(u - (BYTE *)0x10000) <= 0x7ffeffff && *(DWORD *)u == (DWORD)(g_base + RVA_UNIT_VT);
}
// WFE's hero test 0x100417b0: a CUnit whose own handle is alive, with a type id starting with
// a capital, or [unit+0x1f0]
static bool IsHero(BYTE *u) {
    BYTE *x;
    if (!IsUnit(u) || !(x = AgentObject((DWORD *)(u + AGENT_HANDLE))) || *(DWORD *)(x + HANDLE_DEAD))
        return false;
    DWORD id = *(DWORD *)(u + 0x30);
    return (id >> 24) >= 'A' && (id >> 24) <= 'Z' || *(DWORD *)(u + 0x1f0) != 0;
}
// where the buff's times are: itself, or for the four linked kinds the buff they point at
static BYTE *BuffTimes(BYTE *buff) {
    DWORD tag = (DWORD)VirtualInt(buff, 0x1c);
    if (tag != 'Bpsd' && tag != 'BIpd' && tag != 'Bcsd' && tag != 'Bssd')
        return buff;
    DWORD *pair = (DWORD *)(buff + BUFF_LINK);
    if (pair[0] == 0xFFFFFFFF || pair[1] == 0xFFFFFFFF)
        return buff;
    BYTE *o = (BYTE *)((LookupFn)(g_base + RVA_HANDLE_LOOKUP))(pair[0], pair[1]);
    BYTE *b2 = o ? V(*(BYTE **)(o + 0x54)) : nullptr;
    return b2 && ((DWORD)VirtualInt(b2, 0x1c) >> 24) == 'B' ? b2 : buff;
}
// Settled in the 1.28f Game.dll (test_gamedll): +0xc0 / +0xc8 are FloatMini values (objects at
// +0xbc / +0xc4, CBuff's ctor +0x41e632) the game packs (+0x41f509) where it puts an ability's
// level data Dur / HeroDur (+0x4490d0 / +0x449650: level record +8 / +0xc, loaded under "Dur" /
// "HeroDur" at +0x6db8b4 / +0x6db8e9): the normal and the hero duration. [+0xa4] (FloatMini at
// +0xa0) is the time already run when the buff was paused (+0x565540 saves the timer's elapsed
// there and its time left at +0xac; a fresh start +0x566c70 zeroes it); the game's own full time
// (+0x563650) is the timer's total + [+0xa4], or [+0xac] + [+0xa4] while paused ([+0x48] > 0).
static const DWORD BUFF_RAN = 0xa4, BUFF_PAUSED_LEFT = 0xac, BUFF_PAUSED = 0x48, BUFF_DUR = 0xc0, BUFF_HERO_DUR = 0xc8, BUFF_TIMER = 0x84;
static float BuffGameTotal(BYTE *b) {
    float ran = *(float *)(b + BUFF_RAN), t = *(int *)(b + BUFF_PAUSED) > 0 ? *(float *)(b + BUFF_PAUSED_LEFT) : TimerValue(b + BUFF_TIMER, 0x10);
    ran = Finite(ran) ? ran : 0;
    return Finite(t) ? t + ran : 0;
}
// a buff's seconds left and full time, as WFE's 0x1007f530: the hero test on the buff's own
// unit, the times on its source (BuffTimes), whose full time needs a unit of its own
// (0x10038679, else none: then the game's own total). -> the source
static BYTE *BuffTimeOf(BYTE *buff, bool aura, float *left, float *total) {
    BYTE *t = BuffTimes(buff);
    bool hero = IsHero(AgentOwner(buff));
    float l = *(int *)(t + BUFF_PAUSED) > 0 ? *(float *)(t + BUFF_PAUSED_LEFT) : TimerValue(t + BUFF_TIMER, 0x18);
    l = Finite(l) ? l : 0;
    float f = aura ? TimerValue(t + BUFF_TIMER, 0x10) : AgentOwner(t) ? *(float *)(t + (hero ? BUFF_HERO_DUR : BUFF_DUR)) : 0;
    if (!Finite(f) || f <= 0 || f < l)
        f = BuffGameTotal(t);
    *left = l, *total = Finite(f) ? f : 0;
    return t;
}
// -- buffs kept up ------------------------------------------------------------------------
// An aura (or a buff the map gives again on a beat) has a short timer the game starts again at
// each refresh: read as it is, its seconds count down and jump back (the user, 2026-10-29: "they
// count down then reset"). From the reads alone (10 a second): each buff's time left is followed
// by its unit and rawcode, a jump back up is a refresh, and the time from one refresh to the
// next is its beat. While its last refresh is within the beat (+ 0.4 s) it's kept up: nothing
// runs out, no seconds; once the refreshes stop (out of the aura's range, its source gone) its
// time left is real. An aura before its beat is known: kept up its first 2.5 s and 2.5 s after
// its first refresh. A buff that isn't an aura needs the same beat twice (within 30%, under 5 s):
// one cast again by hand isn't a beat.
struct BuffTrack { BYTE *unit; DWORD id, refreshAt, seenAt, beat; float last; int refreshes; };
static BuffTrack g_bt[48];
static BuffTrack *TrackOf(BYTE *unit, DWORD id) {
    for (BuffTrack &b : g_bt)
        if (b.id == id && b.unit == unit)
            return &b;
    return nullptr;
}
static const DWORD BT_GRACE = 400, BT_FIRST = 2500, BT_BEAT_MAX = 5000, BT_LOST = 1000;
static bool BuffKeptUp(BYTE *unit, DWORD id, bool aura, float left, DWORD now) {
    BuffTrack *t = nullptr, *free = &g_bt[0];
    for (BuffTrack &b : g_bt) {
        if (b.id == id && b.unit == unit) {
            t = &b;
            break;
        }
        if (free->id && (!b.id || (LONG)(b.seenAt - free->seenAt) < 0))
            free = &b;                      // an empty one, else the one seen longest ago
    }
    if (!t || now - t->seenAt > BT_LOST) {  // new, or out of sight a while: from the start
        t = t ? t : free;
        *t = { unit, id, now, now, 0, left, 0 };
        return aura;
    }
    if (left > t->last + 0.15f) {           // jumped back up: refreshed
        DWORD gap = now - t->refreshAt;
        if (t->refreshes && t->beat && !aura && (gap * 10 < t->beat * 7 || gap * 10 > t->beat * 13))
            t->refreshes = 1;               // not the same beat: it counts as the first gap again
        if (t->refreshes)
            t->beat = gap;                  // from a refresh to the next (not from first seen)
        t->refreshes++, t->refreshAt = now;
    }
    t->last = left, t->seenAt = now;
    DWORD since = now - t->refreshAt;
    if (!t->beat)
        return aura && since < BT_FIRST;
    return (aura || t->refreshes >= 3) && t->beat <= BT_BEAT_MAX && since <= t->beat + BT_GRACE;
}

// -- the map's timers next to new buffs (a probe: logged only) -----------------------------------
// TWRPG's skill and item buffs are auras (their 4 s restarts all the time; the user, 2026-10-29): a
// map gives the aura and takes it away with a timer of its own. If so, that timer starts as the buff
// comes. Every map timer starts through CTimerWar3's start +0x27c160 (thiscall(timer, float *timeout,
// periodic, code), ret 0xc; from TimerStart +0x2492f0 and +0x272922; its countdown the agent timer at
// +0x24, its start +0x8a520). Its first 5 bytes (push ebp; mov ebp, esp; push esi; push edi) are
// detoured to a recorder that only notes (when, timeout, periodic) and goes on into the game's own.
// A buff first seen on the buff bar is logged with the timers of 0.5 s or more started from 1 s before
// to 1 s after it, the nearest first: whether a one-shot timer of its duration comes with each buff.
// (TWRPG starts some 400 timers a second, nearly all 0.03 s one-shots: the user's first report had
// only those, its 256 notes covering 0.6 s.)
static const DWORD RVA_MAP_TIMER_START = 0x27c160;
typedef void(__fastcall *TimerStartFn)(void *, int, float *, int, void *);
struct TimerStartRec { DWORD at; float timeout; DWORD periodic; void *timer; void *code; };
static TimerStartRec g_tsRing[4096];
static volatile LONG g_tsN;
static BYTE *g_tsTramp;
static bool g_tsHooked, g_tsBad;
static bool WriteCode(BYTE *p, const BYTE *b, int n);
static bool FnStart(DWORD rva);
static void DamageTimerStarted(void *timer, float timeout, int periodic, DWORD now);
static void __fastcall TimerStartHook(void *timer, int edx, float *timeout, int periodic, void *code) {
    __try {
        TimerStartRec &r = g_tsRing[(InterlockedIncrement(&g_tsN) - 1) & 4095];
        r.at = GetTickCount(), r.timeout = timeout ? *timeout : -1, r.periodic = (DWORD)periodic, r.timer = timer, r.code = code;
        if (g_shared->dmOn)
            DamageTimerStarted(timer, r.timeout, periodic, r.at);      // the damage feed: the spell it was started in
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    ((TimerStartFn)g_tsTramp)(timer, edx, timeout, periodic, code);
}
// on the game thread: the detour in or out. false: refused (logged)
static bool TimerStartWatch(bool on) {
    if (on == g_tsHooked || (on && g_tsBad))
        return on == g_tsHooked;
    BYTE *f = g_base + RVA_MAP_TIMER_START;
    static const BYTE PROLOGUE[5] = { 0x55, 0x8B, 0xEC, 0x56, 0x57 };
    if (on) {
        if (!FnStart(RVA_MAP_TIMER_START) || memcmp(f, PROLOGUE, 5)) {
            g_tsBad = true;
            Log("buff timers: the map's timer start +%06lX isn't as 1.28f has it (another mod?): no probe", RVA_MAP_TIMER_START);
            LogBytes("  +27C160", f);
            return false;
        }
        if (!g_tsTramp && (g_tsTramp = (BYTE *)VirtualAlloc(nullptr, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE)) != nullptr) {
            memcpy(g_tsTramp, f, 5);
            g_tsTramp[5] = 0xE9, *(LONG *)(g_tsTramp + 6) = (LONG)((f + 5) - (g_tsTramp + 10));
            FlushInstructionCache(GetCurrentProcess(), g_tsTramp, 16);
        }
        BYTE jmp[5] = { 0xE9 };
        *(LONG *)(jmp + 1) = (LONG)((BYTE *)TimerStartHook - (f + 5));
        if (!g_tsTramp || !WriteCode(f, jmp, 5)) {
            g_tsBad = true;
            Log("buff timers: writing the timer probe failed");
            return false;
        }
        g_tsHooked = true;
        Log("buff timers: the map's timers are watched (+%06lX detoured: when each starts, how long)", RVA_MAP_TIMER_START);
        return true;
    }
    if (f[0] == 0xE9 && f + 5 + *(LONG *)(f + 1) == (BYTE *)TimerStartHook)
        WriteCode(f, PROLOGUE, 5);
    else
        Log("buff timers: +%06lX was changed by someone else: left as it is", RVA_MAP_TIMER_START);
    g_tsHooked = false;
    return true;
}
// The map's timer of a buff (the user's game of 2026-10-29: an item's B04Q, an aura whose own 4 s
// restarts, came 32 ms after a 10 s one-shot timer and the two items' cooldown timers, 30 s and 75 s,
// as their buttons showed). When a buff is first seen: the one-shot map timers of 1.5 s or more started
// in the 0.25 s before, less those as long as a cooldown on the command card or the inventory (within
// 0.1 s); exactly one left (one length): that's its timer, and its time left is the buff's while the
// timer runs (its agent timer at +0x24, CAgentTimer's vtable checked). None or more than one: nothing.
// Several at once (two items used together, the user, 2026-10-29: neither got its time): each buff
// that once matched alone is remembered with its timer's callback (the code the map's TimerStart
// gives it, the item's own function) and length; among several, a buff takes the one with its own
// callback (else its length), and a timer another buff has taken isn't taken twice.
static const DWORD RVA_AGENT_TIMER_VT[2] = { 0xa6f780, 0xa6fcd0 };   // CAgentTimer, CAgentTimerExtended
struct BuffMapTimer { BYTE *unit; DWORD id; BYTE *timer; float timeout; };
static BuffMapTimer g_bmt[16];
struct BuffTimerKnown { DWORD id; void *code; float len; };
static BuffTimerKnown g_btk[32];          // learned from buffs that matched one timer alone
static BuffTimerKnown *KnownTimer(DWORD id) {
    for (BuffTimerKnown &k : g_btk)
        if (k.id == id)
            return &k;
    return nullptr;
}
static bool TimerTaken(BYTE *timer) {
    for (BuffMapTimer &m : g_bmt)
        if (m.id && m.timer == timer)
            return true;
    return false;
}
static int g_bmtLogs;
static bool CooldownLike(float t) {
    for (int i = 0; i < 12; i++)
        if (fabsf(g_shared->cdTotal[i] - t) < 0.1f)
            return true;
    for (int i = 0; i < 6; i++)
        if (fabsf(g_shared->itemTotal[i] - t) < 0.1f)
            return true;
    return false;
}
// a buff's length as the companion keeps it (ini [BuffTimers], layout 32), 0 if none
static float SavedLen(DWORD id) {
    DWORD n = g_shared->layout >= 32 ? min(g_shared->btKnownN, 64u) : 0;
    for (DWORD i = 0; i < n; i++)
        if (g_shared->btKnownId[i] == id)
            return g_shared->btKnownLen[i];
    return 0;
}
// learned: kept here with its callback, and handed to the companion to keep for good (a new length)
static void Learn(const BuffTimerKnown *known, DWORD id, void *code, float len) {
    BuffTimerKnown *k = (BuffTimerKnown *)known;
    for (BuffTimerKnown &e : g_btk)
        if (!k && !e.id)
            k = &e;
    if (k)
        *k = { id, code, len };
    if (fabsf(SavedLen(id) - len) >= 0.05f) {
        LONG seq = g_shared->btNewSeq;
        g_shared->btNewId[seq & 15] = id, g_shared->btNewLen[seq & 15] = len;
        InterlockedIncrement(&g_shared->btNewSeq);
    }
}
// several lengths and none known yet: tried again over the next reads, once the others started with it
// have taken theirs (the last one left is its, by elimination)
static struct BuffPending { BYTE *unit; DWORD id, at; int tries; } g_bpend[8];
// Still none (an item gives two buffs at once, two new timers: B0D0 and B0CY with 5 s and 6 s, the user's
// game of 2026-10-29): told by when it ends. An aura is refreshed on its beat while the map's timer runs
// (BuffKeptUp); once its refreshes stop, its timer ended after the last refresh (it still ran then; 0.1 s
// slack, the reads' step) and within a beat of it: the one timer that did is its own, learned and kept
// (the next time it's matched by its length). None or two: not learned.
struct BuffAmbigCand { DWORD start; float len; void *code; };
static struct BuffAmbig { BYTE *unit; DWORD id, at; int n; BuffAmbigCand c[4]; } g_bamb[8];
static bool BuffMatchTimer(BYTE *unit, DWORD id, DWORD now, bool retry = false) {
    BYTE *pick = nullptr, *byCode = nullptr, *byLen = nullptr;
    void *code = nullptr, *pickCode = nullptr;
    float len = 0, codeLen = 0, lenLen = 0;
    int lengths = 0, cds = 0, taken = 0, nc = 0;
    BuffAmbigCand cands[4];
    const BuffTimerKnown *known = KnownTimer(id);
    float kLen = known ? known->len : SavedLen(id);
    LONG last = g_tsN;
    for (LONG k = last - 1; k >= 0 && k >= last - 4096; k--) {
        const TimerStartRec &r = g_tsRing[k & 4095];
        LONG d = (LONG)(r.at - now);
        if (d < -250)
            break;                          // the notes are in order: the rest are older
        if (d > 0 || r.periodic || !(r.timeout >= 1.5f))
            continue;
        if (CooldownLike(r.timeout)) {
            cds++;
            continue;
        }
        if (TimerTaken((BYTE *)r.timer)) {
            taken++;
            continue;                       // another buff's (started with it)
        }
        if (nc < 4)
            cands[nc++] = { r.at, r.timeout, r.code };
        if (known && !byCode && r.code == known->code)
            byCode = (BYTE *)r.timer, codeLen = r.timeout;
        if (kLen > 0 && !byLen && fabsf(r.timeout - kLen) < 0.05f)
            byLen = (BYTE *)r.timer, lenLen = r.timeout, code = r.code;
        if (!pick || fabsf(r.timeout - len) > 0.05f)
            lengths += !pick || fabsf(r.timeout - len) > 0.05f;
        if (!pick)
            pick = (BYTE *)r.timer, len = r.timeout, pickCode = r.code;
    }
    const char *how = retry ? "the last one left" : "alone";
    if (lengths != 1)
        pick = nullptr;
    else if (!known || known->code != pickCode)  // the only one: learned (its callback and length)
        Learn(known, id, pickCode, len);
    if (!pick && (byCode || byLen)) {       // several: its own callback, else its length
        pick = byCode ? byCode : byLen, len = byCode ? codeLen : lenLen, how = byCode ? "by its callback" : "by its length";
        if (!byCode && !known)
            Learn(nullptr, id, code, len);  // its callback learned too, from the length kept
    }
    if (pick) {
        for (BuffAmbig &e : g_bamb)
            if (e.id == id && e.unit == unit)
                e.id = 0;
        BuffMapTimer *slot = &g_bmt[0];
        for (BuffMapTimer &m : g_bmt)
            if (!m.id || (m.id == id && m.unit == unit)) {
                slot = &m;
                break;
            }
        *slot = { unit, id, pick, len };
    } else if (!retry && lengths > 1) {
        for (BuffPending &p : g_bpend)
            if (!p.id) {
                p = { unit, id, now, 0 };
                break;
            }
        BuffAmbig *a = nullptr;
        for (BuffAmbig &e : g_bamb)
            if (!a && (!e.id || (e.id == id && e.unit == unit)))
                a = &e;
        if (a && kLen <= 0) {
            *a = { unit, id, now, nc };
            memcpy(a->c, cands, sizeof(cands));
        }
    }
    if (g_bmtLogs < 24 && (pick || !retry)) {
        g_bmtLogs++;
        if (pick)
            Log("buff timers: '%s' goes with the map's %.2f s timer %p (%s; %d cooldown-long, %d another buff's left out)", IdText(id).s, len, pick, how, cds, taken);
        else
            Log("buff timers: '%s': no map timer of its own yet (%d lengths, %d cooldown-long, %d another buff's left out; %s)", IdText(id).s, lengths, cds, taken,
                kLen > 0 ? "its own callback / length not among them" : lengths > 1 ? "tried again once the others have theirs" : "not seen alone yet");
    }
    return pick != nullptr;
}
static BuffTrack *TrackOf(BYTE *unit, DWORD id);
// each read: an ambiguous one whose refreshes have stopped, told by which timer ended then
static void BuffAmbigResolve(DWORD now) {
    for (BuffAmbig &a : g_bamb) {
        if (!a.id)
            continue;
        if (now - a.at > 300000) {
            a.id = 0;                       // 5 minutes: let go
            continue;
        }
        BuffTrack *t = TrackOf(a.unit, a.id);
        if (!t || !t->beat || (LONG)(t->refreshAt - a.at) < 500 || now - t->refreshAt <= t->beat + BT_GRACE)
            continue;                       // still kept up (or not refreshed since it came)
        DWORD last = t->refreshAt;
        int hits = 0, hit = -1;
        for (int i = 0; i < a.n; i++) {
            LONG d = (LONG)((a.c[i].start + (DWORD)(a.c[i].len * 1000)) - last);   // its end after the last refresh
            if (d >= -100 && d <= (LONG)t->beat + 300)
                hits++, hit = i;
        }
        if (hits == 1) {
            Learn(KnownTimer(a.id), a.id, a.c[hit].code, a.c[hit].len);
            if (g_bmtLogs < 24)
                g_bmtLogs++, Log("buff timers: '%s' learned by when it ended: the map's %.2f s timer (of %d started with it)", IdText(a.id).s, a.c[hit].len, a.n);
        } else if (g_bmtLogs < 24)
            g_bmtLogs++, Log("buff timers: '%s' ended, but %d of its %d timers ended then: not learned", IdText(a.id).s, hits, a.n);
        a.id = 0;
    }
}
// each read: the pending ones again (3 reads at most)
static void BuffPendingRetry() {
    for (BuffPending &p : g_bpend)
        if (p.id && (BuffMatchTimer(p.unit, p.id, p.at, true) || ++p.tries >= 3))
            p.id = 0;
}
// the time left of a buff's map timer, or false (none, or it's run out / gone)
static bool BuffMapLeft(BYTE *unit, DWORD id, float *left, float *total) {
    for (BuffMapTimer &m : g_bmt) {
        if (!m.id || m.id != id || m.unit != unit)
            continue;
        BYTE *at = m.timer + 0x24;
        DWORD vt = *(DWORD *)at - (DWORD)g_base;
        float l = vt == RVA_AGENT_TIMER_VT[0] || vt == RVA_AGENT_TIMER_VT[1] ? TimerValue(at, 0x18) : -1;
        if (!(l > 0.05f && l <= m.timeout + 0.5f)) {
            m.id = 0;                       // run out, or not that timer any more
            return false;
        }
        *left = l, *total = m.timeout;
        return true;
    }
    return false;
}

// buffs first seen (by unit and rawcode, not seen for 2 s before), a short line each (the first 16)
struct BuffSeen { BYTE *unit; DWORD id, at; };
static BuffSeen g_bsSeen[64];
static int g_bsLogs;
static void BuffAppeared(BYTE *unit, DWORD id, bool aura, float left, float total, DWORD now) {
    BuffSeen *s = nullptr, *old = &g_bsSeen[0];
    for (BuffSeen &b : g_bsSeen) {
        if (b.id == id && b.unit == unit) {
            s = &b;
            break;
        }
        if ((LONG)(b.at - old->at) < 0)
            old = &b;
    }
    bool fresh = !s || now - s->at > 2000;
    s = s ? s : old;
    s->unit = unit, s->id = id, s->at = now;
    bool watched = g_tsHooked && (g_shared->itOn & 2);     // (the damage feed watches the timers too)
    if (fresh && watched && aura)           // auras only: a buff has its own time (B0BU, a 9999 s passive, took an 8 s timer)
        BuffMatchTimer(unit, id, now);
    if (fresh && watched && g_bsLogs < 16)
        g_bsLogs++, Log("buff timers: new '%s' %s (%.1f s of %.1f)", IdText(id).s, aura ? "aura" : "buff", left, total);
}

static void ReadBuffs(BYTE *ui) {
    BYTE *p = *(BYTE **)(ui + 0x3c4);
    if (!p || !(p = *(BYTE **)(p + 0x130)) || !(p = *(BYTE **)(p + 0x16c)))
        return;
    int rows = *(int *)(p + 0x124), cols = *(int *)(p + 0x128);
    if (rows <= 0 || cols <= 0 || rows * cols > 16)
        return;
    for (int r = 0; r < rows; r++)
        for (int c = 0; c < cols; c++) {
            int i = r * cols + c;
            BYTE *btn = GridButton(p, r, c), *buff;
            if (!btn || !*(DWORD *)(btn + 0x90) || !*(DWORD *)(btn + 0x94) || !(buff = V(*(BYTE **)(btn + 0x978))))
                continue;
            bool aura = VirtualInt(buff, 0x1e8) != 0;
            g_shared->buffFlags[i] = aura ? 3 : 1;
            g_shared->buffId[i] = *(DWORD *)(buff + BUFF_ID);
            float left, total;
            BYTE *t = BuffTimeOf(buff, aura, &left, &total);
            if (left > 0 && BuffKeptUp(AgentOwner(buff), *(DWORD *)(buff + BUFF_ID), aura, left, GetTickCount()))
                g_shared->buffFlags[i] |= 4;
            BuffAppeared(AgentOwner(buff), *(DWORD *)(buff + BUFF_ID), aura, left, total, GetTickCount());
            float ml, mt;
            if (BuffMapLeft(AgentOwner(buff), *(DWORD *)(buff + BUFF_ID), &ml, &mt))
                left = ml, total = mt, g_shared->buffFlags[i] = (g_shared->buffFlags[i] & ~4u) | 8;   // the map's timer: drawn, aura or not
            g_shared->buffLeft[i] = left;
            g_shared->buffTotal[i] = total;
            static int logs;
            if (left > 0 && logs < 3)
                logs++, Log("buffs: '%s' %s, %.1f s of %.1f left%s", IdText(g_shared->buffId[i]).s, aura ? "aura" : "buff", left, g_shared->buffTotal[i], t != buff ? " (its linked buff's)" : "");
        }
    g_shared->buffCount = rows * cols;
    g_shared->tmFlags |= 2;
    BuffPendingRetry();
    BuffAmbigResolve(GetTickCount());
}

static void ReadHeroBuffs();
// all of them, guarded: a fault keeps what was read before it
static void ReadTimersGuarded(BYTE *ui) {
    __try {
        ReadCooldowns(ui);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    __try {
        ReadItems(ui);                      // before the buffs: their map timers leave the items' cooldowns out
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    __try {
        ReadBuffs(ui);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    if (g_shared->hrWant)
        __try {
            ReadHeroBuffs();
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
}

// ui: the worker's last g_ui, or the game thread's own when it draws them in the game
static SRWLOCK g_timersLock = SRWLOCK_INIT;     // the worker and the game thread may both read them (switching over)

static void ReadTimers(BYTE *ui) {
    AcquireSRWLockExclusive(&g_timersLock);
    DWORD keep = g_shared->tmFlags & 0x100;
    ZeroMemory(g_shared->cdLeft, (BYTE *)(g_shared->buffId + 16) - (BYTE *)g_shared->cdLeft);
    ZeroMemory(g_shared->itemLeft, sizeof(g_shared->itemLeft) + sizeof(g_shared->itemTotal));
    g_shared->tmFlags = keep;
    if (ui)
        ReadTimersGuarded(ui);
    InterlockedIncrement(&g_shared->tmSeq);
    ReleaseSRWLockExclusive(&g_timersLock);
}

// -- the game's thread -------------------------------------------------------------
// Game functions that change something (clearing messages, later the
// multiboard, widescreen...) must run on the game's own thread. The module
// subclasses the game window: its window procedure runs on that thread
// (WFE's timer callbacks run there and call the game the same way). No game
// code is patched. It's installed only when a command first needs it, and
// taken out on unload if it's still ours.
static const DWORD RVA_MSG_CLEAR = 0x144750;    // __fastcall ClearMessages(frame, 0) (WFE's [0x1013a954])
static const DWORD UI_MESSAGES = 0x3e8, UI_CHAT = 0x3ec;   // CGameUI: trigger messages / chat frame

static HWND g_gameWnd;
static WNDPROC g_oldProc;
static bool g_wide;
static UINT g_runMsg;
static volatile LONG g_running;     // the command handed to the game thread (0 = none)
static DWORD g_gameTid;

static BOOL CALLBACK FindGameWnd(HWND w, LPARAM) {
    DWORD pid = 0;
    char cls[64];
    GetWindowThreadProcessId(w, &pid);
    if (pid == GetCurrentProcessId() && IsWindowVisible(w) && GetClassNameA(w, cls, sizeof(cls)) && !strcmp(cls, "Warcraft III")) {
        g_gameWnd = w;
        return FALSE;
    }
    return TRUE;
}

static int RunOnGameThread(DWORD cmd);
static void *GameUi();
static bool KeyCast(WPARAM vk);
static void KeyCastLanded();
// how long a quickcast key waited in the game's message queue before its window got it (the message's
// time to now; both GetTickCount, ~16 ms steps): every 25, the median and the slowest, logged
static void KeyQueueTime(DWORD ms) {
    static DWORD list[25];
    static int n, logs;
    if (ms > 5000)
        return;                         // a key sent long ago (or the clock wrapped): not one to count
    list[n++] = ms;
    if (n < 25)
        return;
    n = 0;
    DWORD s[25];
    memcpy(s, list, sizeof(s));
    std::sort(s, s + 25);
    if (logs++ < 40)
        Log("quickcast keys: the last 25 presses waited %lu ms in the game's queue (median; slowest %lu; in ~16 ms steps)", s[12], s[24]);
}
static void PortraitSitesPass();
static void FinalPass();
static UINT g_finalMsg;
static UINT g_kcMsg;                // "TWC_GameThreadKeyCast": a quickcast key held back (KeyCast) is done now
static volatile LONG g_kcHeldVk;    // that key (0 = none), since g_kcHeldAt
static volatile DWORD g_kcHeldAt;
static void KeyCastHeld();
static UINT g_prMsg;                // "TWC_GameThreadPortrait": PortraitSitesPass on the game thread
static volatile LONG g_prQueued;
static void BarsPass();
static UINT g_barsMsg;              // "TWC_GameThreadBars": run BarsPass on the game thread
static volatile LONG g_barsQueued;
static void DisplayPass();
static UINT g_dispMsg;              // "TWC_GameThreadDisplay": run DisplayPass on the game thread
static volatile LONG g_dispQueued;
static int ToggleMultiboard(BYTE *ui);
static int AutocastToggle(BYTE *ui, DWORD slot);
static int PingCommand(BYTE *ui);
static int PingSlot(BYTE *ui, DWORD slot);
static int PingAllCooldowns(BYTE *ui);
static void SelfCast();
static UINT g_selfMsg;              // "TWC_GameThreadSelfCast": run SelfCast on the game thread
static void FramesPass();
static UINT g_framesMsg;            // "TWC_GameThreadFrames": run FramesPass on the game thread
static UINT g_timersMsg;            // "TWC_GameThreadTimers": read the timers on the game thread (for the overlay)
static volatile LONG g_timersQueued;
static volatile LONG g_framesQueued;
static UINT g_sweepMsg;             // "TWC_GameThreadSweeps": redraw the cooldown sweeps between timer reads (SweepsTick)
static volatile LONG g_sweepQueued;
static void SweepsTick();
// A request to the game thread: posted once, its flag cleared when the game thread runs it. A post
// that never arrives (PostMessage failing, or a message the game's loop takes without passing it on)
// left the flag set for good, and that pass never ran again: a user's report, 2026-12-02, cooldown
// numbers and sweeps frozen on the card after the skills were ready. So: a failed post clears the
// flag at once, and a request not taken within a second is posted again (said the first 3 times).
static void PostOnce(volatile LONG *flag, UINT msg, const char *what) {
    static DWORD postedAt[16];
    static UINT msgs[16];
    static int lost;
    int k = 0;
    while (k < 15 && msgs[k] && msgs[k] != msg)
        k++;
    msgs[k] = msg;
    DWORD now = GetTickCount();
    if (InterlockedExchange(flag, 1)) {
        if (now - postedAt[k] < 1000)
            return;                                 // still on its way
        if (lost++ < 3)
            Log("game thread: the %s request wasn't taken in %lu ms (a message lost?): asked again", what, now - postedAt[k]);
    }
    postedAt[k] = now;
    if (!PostMessageA(g_gameWnd, msg, 0, 0))
        InterlockedExchange(flag, 0);               // not posted: the next round tries again
}

// the local part's hooks (the end of the file; without it they do nothing)
static bool PvWants();
static bool PvTimer(HWND w, WPARAM id);
static bool PvKey(WPARAM vk, LPARAM lp);
static void PvCast(BYTE *unit, BYTE *ability);
static void PvUnitMade(BYTE *u, DWORD type);
static void PvUnitGone(BYTE *u);
static void PvHit(BYTE *src, BYTE *target, float dealt, DWORD ability, bool attack);
static void PvPass();
static void PvOff();
static LRESULT CALLBACK GameWndProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_TIMER && PvTimer(w, wp))
        return 0;
    if (m == g_barsMsg && g_barsMsg) {
        InterlockedExchange(&g_barsQueued, 0);
        BarsPass();
        return 0;
    }
    if (m == g_dispMsg && g_dispMsg) {
        InterlockedExchange(&g_dispQueued, 0);
        DisplayPass();
        return 0;
    }
    if (m == g_selfMsg && g_selfMsg) {
        SelfCast();
        return 0;
    }
    if (m == g_sweepMsg && g_sweepMsg) {
        InterlockedExchange(&g_sweepQueued, 0);
        SweepsTick();
        return 0;
    }
    if (m == g_framesMsg && g_framesMsg) {
        InterlockedExchange(&g_framesQueued, 0);
        FramesPass();
        return 0;
    }
    if (m == g_kcMsg && g_kcMsg) {
        KeyCastHeld();
        return 0;
    }
    if (m == g_finalMsg && g_finalMsg) {
        FinalPass();
        return 0;                   // not to the game: it's ours
    }
    if (m == g_prMsg && g_prMsg) {
        InterlockedExchange(&g_prQueued, 0);
        PortraitSitesPass();
        return 0;
    }
    if (m == g_timersMsg && g_timersMsg) {
        InterlockedExchange(&g_timersQueued, 0);
        ReadTimers((BYTE *)GameUi());
        return 0;
    }
    if (m == g_runMsg && g_runMsg) {
        LONG cmd = InterlockedExchange(&g_running, 0);
        if (cmd) {
            if (!g_gameTid) {
                g_gameTid = GetCurrentThreadId();
                Log("game thread: %lu (the game window's)", g_gameTid);
            }
            g_shared->cmdResult = RunOnGameThread((DWORD)cmd);
            InterlockedExchange(&g_shared->cmdDone, (LONG)wp);
        }
        return 0;
    }
    // a quickcast key: its button pressed here and the click sent, the key kept from the game (KeyCast),
    // and the character Windows makes of it too (the game reads both)
    static bool dropChar;
    if (m == WM_LBUTTONUP)
        KeyCastLanded();
    if (m == WM_KEYDOWN || m == WM_SYSKEYDOWN) {
        if (PvKey(wp, lp)) {
            dropChar = true;                   // the local part's key: kept from the game
            return 0;
        }
        dropChar = g_shared->qkOn && KeyCast(wp);
        if (dropChar) {
            KeyQueueTime(GetTickCount() - (DWORD)GetMessageTime());
            return 0;
        }
    } else if ((m == WM_CHAR || m == WM_SYSCHAR) && dropChar) {
        dropChar = false;
        return 0;
    }
    return g_wide ? CallWindowProcW(g_oldProc, w, m, wp, lp) : CallWindowProcA(g_oldProc, w, m, wp, lp);
}

static bool Subclass() {
    if (g_oldProc)
        return true;
    if (!g_gameWnd)
        EnumWindows(FindGameWnd, 0);
    if (!g_gameWnd) {
        Log("game thread: no game window found");
        return false;
    }
    g_runMsg = RegisterWindowMessageA("TWC_GameThreadCall");
    g_barsMsg = RegisterWindowMessageA("TWC_GameThreadBars");
    g_dispMsg = RegisterWindowMessageA("TWC_GameThreadDisplay");
    g_selfMsg = RegisterWindowMessageA("TWC_GameThreadSelfCast");
    g_framesMsg = RegisterWindowMessageA("TWC_GameThreadFrames");
    g_sweepMsg = RegisterWindowMessageA("TWC_GameThreadSweeps");
    g_timersMsg = RegisterWindowMessageA("TWC_GameThreadTimers");
    g_prMsg = RegisterWindowMessageA("TWC_GameThreadPortrait");
    g_finalMsg = RegisterWindowMessageA("TWC_GameThreadFinal");
    g_kcMsg = RegisterWindowMessageA("TWC_GameThreadKeyCast");
    g_wide = IsWindowUnicode(g_gameWnd) != 0;
    g_oldProc = (WNDPROC)(g_wide ? SetWindowLongPtrW(g_gameWnd, GWLP_WNDPROC, (LONG_PTR)GameWndProc)
                                 : SetWindowLongPtrA(g_gameWnd, GWLP_WNDPROC, (LONG_PTR)GameWndProc));
    Log(g_oldProc ? "game thread: window %p subclassed (%s)" : "game thread: subclassing window %p failed", g_gameWnd, g_wide ? "W" : "A");
    return g_oldProc != nullptr;
}
static void Unsubclass() {
    if (!g_oldProc)
        return;
    LONG_PTR now = g_wide ? GetWindowLongPtrW(g_gameWnd, GWLP_WNDPROC) : GetWindowLongPtrA(g_gameWnd, GWLP_WNDPROC);
    if (now == (LONG_PTR)GameWndProc) {     // else someone subclassed after us: leave theirs (and ours) in place
        g_wide ? SetWindowLongPtrW(g_gameWnd, GWLP_WNDPROC, (LONG_PTR)g_oldProc) : SetWindowLongPtrA(g_gameWnd, GWLP_WNDPROC, (LONG_PTR)g_oldProc);
        g_oldProc = nullptr;
    }
}

// a frame the game UI holds, if it has a vtable in the game's data (message frames, the multiboard)
static BYTE *UiFrame(BYTE *ui, DWORD off) {
    __try {
        BYTE *f = *(BYTE **)(ui + off);
        if (!f)
            return nullptr;
        DWORD vt = *(DWORD *)f;
        if (vt < (DWORD)g_base || vt - (DWORD)g_base >= g_imageSize || PageIs((void *)vt, EXEC))
            return nullptr;
        return f;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

typedef void(__fastcall *FrameFn)(void *, int);

static int CallClear(BYTE *frame) {
    __try {
        ((FrameFn)(g_base + RVA_MSG_CLEAR))(frame, 0);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 3;
    }
}

// the game UI, on the game thread (0 outside a game, or if it doesn't check out)
static void *GameUi() {
    __try {
        void *ui = g_getUi(0, 0);
        return ui && *(DWORD *)ui == g_uiVtable ? ui : nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

// on the game thread: 1 done, 2 refused
static int RunOnGameThread(DWORD cmd) {
    if (!g_getUi || !IsGameCode(g_base + RVA_MSG_CLEAR))
        return 2;
    void *ui = GameUi();
    if (!ui)
        return 2;                       // not in a game
    if (cmd == 1 || cmd == 2) {
        BYTE *f = UiFrame((BYTE *)ui, cmd == 1 ? UI_MESSAGES : UI_CHAT);
        static int logged[3];       // 1 logged, 2 refused for good
        if (!logged[cmd]) {
            logged[cmd] = true;
            char rtti[64] = "";
            if (f)
                RttiName(*(DWORD *)f, g_imageSize, rtti, sizeof(rtti));
            Log("clear %s: frame %p, vtable +%06lX, RTTI %s", cmd == 1 ? "messages" : "chat", f, f ? *(DWORD *)f - (DWORD)g_base : 0, rtti[0] ? rtti : "(none)");
            if (rtti[0] && !strstr(rtti, "MessageFrame")) {
                Log("  not a message frame: refusing (this and later clears of it)");
                logged[cmd] = 2;
            }
        }
        if (!f || logged[cmd] == 2)
            return 2;
        int r = CallClear(f);
        if (r == 3)
            Log("clear %s: the game's clear faulted", cmd == 1 ? "messages" : "chat");
        return r == 1 ? 1 : 2;
    }
    if (cmd == 3)
        return ToggleMultiboard((BYTE *)ui);
    if (cmd == 4)
        return AutocastToggle((BYTE *)ui, g_shared->cmdArg);
    if (cmd == 5)
        return PingCommand((BYTE *)ui);
    if (cmd == 6)
        return PingSlot((BYTE *)ui, g_shared->cmdArg);
    if (cmd == 7)
        return PingAllCooldowns((BYTE *)ui);
    return 2;
}

// -- health bar size ----------------------------------------------------------------
// Like WFE's HEALTHBAR HEIGHT (study_healthbar.md): every unit's health bar
// ([[unit+0x50]+0xc], a CStatBar: vtable +0xaad83c, kind [+0x138] = 5) gets the
// wanted height (+0x5c), in the bar's own update (BarAfter) and a few times a
// second on the game thread (BarsPass), then the game's layout refresh. The
// game makes every health bar 0.004 high (+0x3c67f9) and never changes it, so
// the height is absolute: the game's own, from the first bar seen (logged),
// times the setting, put back when turned off. The width isn't: the game's
// per-unit bar work +0x3c6700 sets each bar's width for its unit type on every
// pass ([type+0x54] x SelectionCircle / ScaleFactor x 0.0005, +0x3c68ce..
// +0x3c6905, through +0x13fce0) right before it calls the bar's set-unit +0x78
// (+0x3c68ab) or update +0x74 (+0x3c6912). So the width is multiplied only in
// those two calls (their return address), and the game's next pass puts its
// own back by itself (WFE never writes the width: experimental here).
static const DWORD RVA_UNIT_LIST = 0xd328f0;    // { ?, count +4, units +8 } (WFE's [0x1013a990])
static const DWORD RVA_UNIT_EXTRA = 0xd32900;   // one more unit: [it] is the unit itself (the game: mov eax, [it]; inc [eax+4], +0x3c64ff;
                                                // WFE's slot holds this address, so its [[slot]] is our [it], 0x100414a1)
static const DWORD RVA_BAR_WIDTH_SET_UNIT_RET = 0x3c68ae, RVA_BAR_WIDTH_UPDATE_RET = 0x3c6915;   // right after +0x3c6700's two calls
static const DWORD RVA_STATBAR_VTABLE = 0xaad83c;
static const DWORD RVA_LAYOUT_REFRESH = 0x13f9b0;   // __fastcall(frame, 0, int 0) (WFE's [0x1013a21c])
static const DWORD UNIT_BARS = 0x50, BARS_HEALTH = 0xc, BAR_KIND = 0x138, BAR_WIDTH = 0x58, BAR_HEIGHT = 0x5c;

typedef void(__fastcall *RefreshFn)(void *, int, int);
static float g_defH, g_defW;            // the game's own bar size (0 = not seen yet)
static volatile bool g_barsApplied;     // something was resized and not put back yet

static bool SaneSize(float f) { return f == f && f > 0.0001f && f < 0.5f; }

// the size wanted now (false: none, the bars are the game's)
static bool BarSizeWanted(float *h, float *w) {
    if (!g_shared->hbOn)
        return false;
    *h = g_shared->hbHeight, *w = g_shared->hbWidth;
    *h = *h >= 0.25f && *h <= 4 ? *h : 1, *w = *w >= 0.25f && *w <= 4 ? *w : 1;
    return true;
}
static int SizeThisBar(BYTE *bar, float h, float w, bool freshWidth);
// one unit's health bar (its height: the width is only set in the game's bar work): 1 resized, 0 nothing to do or not a health bar
static int SizeBar(BYTE *unit, float h) {
    __try {
        BYTE *bars = *(BYTE **)(unit + UNIT_BARS), *bar;
        if (!bars || !(bar = *(BYTE **)(bars + BARS_HEALTH)))
            return 0;
        return SizeThisBar(bar, h, 1, false);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
// RenderEdge_Widescreen (the user's mix file) hooks the game's per-unit bar work +0x3c6700
// (called once, from +0x688f65) and divides each unit's health bar width by 0.75 * W/H after
// it, so after our multiplier in the bar's update: the two add up. Only the mana bars, sized
// in that same update, would come out wider than their health bar: they're divided too.
static bool ForeignDetour(DWORD rva, char *who, size_t n);
static float WideK();
static const DWORD RVA_UNIT_BAR_WORK = 0x3c6700;
static bool OtherBarWidth() {
    static int r;                   // 1 ours, 2 another mod's
    if (!r) {
        char who[64];
        r = ForeignDetour(RVA_UNIT_BAR_WORK, who, sizeof(who)) ? 2 : 1;
        if (r == 2)
            Log("health bars: +%06lX is hooked by %s (it narrows the bars for the window after the game's): the mana bars follow it", RVA_UNIT_BAR_WORK, who);
    }
    return r == 2;
}
// a health bar: 1 resized, 0 nothing to do or not a health bar. freshWidth: the game has just
// set the width for the bar's unit (the bar's update called from +0x3c6700): it's multiplied
static int SizeThisBar(BYTE *bar, float h, float w, bool freshWidth) {
    __try {
        if (*(DWORD *)bar != (DWORD)(g_base + RVA_STATBAR_VTABLE) || *(DWORD *)(bar + BAR_KIND) != 5)
            return 0;
        float *ph = (float *)(bar + BAR_HEIGHT), *pw = (float *)(bar + BAR_WIDTH);
        if (!g_defH) {
            if (!SaneSize(*ph) || !SaneSize(*pw))
                return 0;
            g_defH = *ph, g_defW = *pw;
            g_shared->hbDefHeight = g_defH, g_shared->hbDefWidth = g_defW;
            Log("health bars: the game's own size is %.5f high, %.5f wide (UI units; the width is the first unit's)", g_defH, g_defW);
        }
        float th = g_defH * h, tw = freshWidth && SaneSize(*pw) ? *pw * w : *pw;
        if (fabsf(*ph - th) < 1e-6f && fabsf(*pw - tw) < 1e-6f)
            return 0;
        *ph = th, *pw = tw;
        ((RefreshFn)(g_base + RVA_LAYOUT_REFRESH))(bar, 0, 0);
        if (h != 1)
            g_barsApplied = true;       // to put back when turned off (the bar's update sizes most of them, not BarsPass)
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// on the game thread
static void BarsPass() {
    static bool refused;
    if (refused || !g_getUi)
        return;
    if (!IsGameCode(g_base + RVA_LAYOUT_REFRESH) || PageIs(g_base + RVA_STATBAR_VTABLE, EXEC)) {
        refused = true, g_shared->hbState = 3;
        Log("health bars: refused (the layout refresh isn't code, or the bar vtable isn't data)");
        return;
    }
    bool on = g_shared->hbOn != 0;
    float h = on ? g_shared->hbHeight : 1, w = on ? g_shared->hbWidth : 1;
    h = h >= 0.25f && h <= 4 ? h : 1, w = w >= 0.25f && w <= 4 ? w : 1;
    int n = 0, faults = 0;
    __try {
        BYTE *list = g_base + RVA_UNIT_LIST;
        DWORD count = *(DWORD *)(list + 4);
        BYTE **units = *(BYTE ***)(list + 8);
        for (DWORD i = 0; units && i < count && i < 4096; i++)
            if (units[i]) {
                int r = SizeBar(units[i], h);
                n += r > 0, faults += r < 0;
            }
        BYTE *extra = *(BYTE **)(g_base + RVA_UNIT_EXTRA);
        if (extra) {
            int r = SizeBar(extra, h);
            n += r > 0, faults += r < 0;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        faults++;
    }
    static int faultLogs;
    if (faults && faultLogs++ < 3)
        Log("health bars: %d reads faulted in a pass", faults);
    if (n)
        g_barsApplied = on;
    // the first passes are logged: if the count stays high, the game resets the size every frame
    static int passLogs;
    if (n && passLogs < 6)
        passLogs++, Log("health bars: pass resized %d bars (height x%.2f, width x%.2f)", n, h, w);
    g_shared->hbCount = n;
    g_shared->hbState = g_defH ? 1 : 2;
}

// the worker's part: hand a pass to the game thread 4 times a second while on,
// and once more after turning off (to put the bars back)
static void QueueBars() {
    static DWORD at;
    DWORD now = GetTickCount();
    if (!g_getUi || now - at < 250 || (!g_shared->hbOn && !g_barsApplied))
        return;
    at = now;
    if (!g_shared->hbOn)
        g_barsApplied = false;          // this pass puts them back
    if (Subclass())
        PostOnce(&g_barsQueued, g_barsMsg, "health bars");
}

// the timers for the overlay: the game thread reads them (its getters run there)
static void QueueTimers() {
    if (g_getUi && Subclass())
        PostOnce(&g_timersQueued, g_timersMsg, "timers");
}

// -- health bar colours ---------------------------------------------------------------
// The game repaints a bar's colour on every update of the bar, so the colour
// is set right after the game's own update, as WFE does (study_hpcolours.md).
// WFE gives every bar its own copy of the CStatBar vtable; here the one shared
// entry for the update (vtable +0x74) points at BarUpdateHook while colours are
// on, which calls the game's original first. That's a 4-byte data write in the
// game's vtable, nothing else; it's put back when colours go off or on unload
// (if it's still ours). The hook runs on the game's thread (the game calls it).
static const DWORD STATBAR_UPDATE = 0x74;       // __fastcall Update(bar, 0, unit), ret 4
static const DWORD RVA_PLAYERS = 0xd305e0;      // [it] = the game state: local player id word +0x28, player count +0x54, players +0x58
                                                // (one deref: the game's own +0x22b560 / +0x213720; WFE's slot holds this address, so its [[slot]] is ours [it])
static const DWORD RVA_UNIT_HP = 0x81b30;       // __fastcall(unit + 0x98, 0, float *hp) (WFE's [0x1013ce3c])
static const DWORD BAR_UNIT = 0x154, BAR_FILL = 0x134;      // the bar's unit; its fill (the coloured part)
static const DWORD UNIT_OWNER = 0x58, UNIT_HP = 0x98, UNIT_MAXHP_HANDLE = 0xa0;

typedef void(__fastcall *BarUpdateFn)(void *, int, void *);
typedef void(__fastcall *HpFn)(void *, int, float *);
typedef void(__fastcall *ColourFn)(void *, int);

static BarUpdateFn g_gameBarUpdate;     // the game's own update: set once, never cleared (a call may be in flight)
static bool g_barHooked;
static DWORD g_colourLogged;            // the players whose colour index was logged

// is player b allied to player a (WFE's 0x1003c2a0: a's alliance flags, bit b's slot)
static bool Allied(BYTE *state, int a, int b) {
    BYTE *pa = *(BYTE **)(state + 0x58 + a * 4), *pb = *(BYTE **)(state + 0x58 + b * 4);
    if (!pa || !pb)
        return false;
    BYTE *h = *(BYTE **)(pa + 0x38);
    if (!h)
        return false;
    DWORD *pair = (DWORD *)(h + 0x40);
    if (pair[0] == 0xFFFFFFFF || pair[1] == 0xFFFFFFFF)
        return false;
    BYTE *flags = (BYTE *)((LookupFn)(g_base + RVA_HANDLE_LOOKUP))(pair[0], pair[1]);
    return flags && (*(DWORD *)(flags + 0x78) & (1u << *(BYTE *)(pb + 0x30)));
}

// The owner's player colour, as WFE's player-colour mode (0x100778da): the
// colour index [player+0x264] of players[owner] into the game's 12 colours
// (WFE's own table holds them too, WFEGameColours.ini; these are the game's).
// Neutrals and anything past 11: dark grey.
static const DWORD PLAYER_COLOURS[12] = { 0xFFFF0303, 0xFF0042FF, 0xFF1CE6B9, 0xFF540081, 0xFFFFFC01, 0xFFFE8A0E,
                                          0xFF20C000, 0xFFE55BB0, 0xFF959697, 0xFF7EBFF1, 0xFF106246, 0xFF4E2A04 };
static const DWORD PLAYER_COLOUR = 0x264, NO_PLAYER_COLOUR = 0xFF2E2D2E;
static DWORD PlayerColour(BYTE *state, int owner) {
    BYTE *pl = *(BYTE **)(state + 0x58 + owner * 4);
    DWORD i = pl ? *(DWORD *)(pl + PLAYER_COLOUR) : 0xFFFFFFFF;
    if (!(g_colourLogged >> owner & 1)) {
        g_colourLogged |= 1u << owner;
        Log("health bar colours: player %d's colour index is %ld", owner, (LONG)i);
    }
    return i < 12 ? PLAYER_COLOURS[i] : NO_PLAYER_COLOUR;
}

// -- your hero's buffs, from the unit (buff alerts on 1.28f) -----------------------------
// Not the buff bar: the unit's own list, as the game's bar fill lists it (+0x6b2460, read by
// hand; study_buffs2.md "Settled"): the ability chain from the handle pair [unit+0x1dc], each
// next at [ability+0x24], resolved as +0x8ae90 does (the lookup, alive [x+0x20] == 0, [x+0x54]);
// a buff when vt+0x1e0 (negative) or vt+0x1e4 (positive) says so (CBuff's own both say 0) and its
// class tag is 'buff' or 'B...' (the game asks +0x76930, which allocates: all 224 buff classes'
// tags are those, one 'AItb' item ability aside). Its name: the buff UI table the bar fill uses
// (+0x3de2dc: [+0xd33150] buckets of 12 bytes, mask [+0xd33158], bucket id & mask, chain from
// [bucket+8] through [rec + [bucket] + 4] while > 0, key [rec], name rec+0x11c (64 bytes),
// filled by the game when a buff is first applied, RegisterBuffOnce +0x3fe210), read here.
// The hero: the selection's active unit [[player+0x34]+0x1e0] when it's a hero of yours
// (remembered by its handle), else the one remembered, else the first hero of yours in the
// unit list. All reads; on the game thread with the other timers.
static const DWORD UNIT_ABILITIES = 0x1dc, ABILITY_NEXT = 0x24, BUFF_UI_BUCKETS = 0xd33150, BUFF_UI_MASK = 0xd33158, BUFF_UI_NAME = 0x11c;
static const DWORD SEL_PLAYER_SELECTION = 0x34, SEL_ACTIVE = 0x1e0;
static DWORD g_heroPair[2] = { 0xFFFFFFFF, 0xFFFFFFFF };
// an agent from its handle pair, as the game's +0x8ae90 (none: both -1, as the game's test)
static BYTE *PairObject(const DWORD *pair) {
    if ((pair[0] & pair[1]) == 0xFFFFFFFF)
        return nullptr;
    BYTE *x = (BYTE *)((LookupFn)(g_base + RVA_HANDLE_LOOKUP))(pair[0], pair[1]);
    return x && !*(DWORD *)(x + HANDLE_DEAD) ? *(BYTE **)(x + HANDLE_OBJ) : nullptr;
}
static int LocalPlayer(BYTE **state) {
    *state = *(BYTE **)(g_base + RVA_PLAYERS);
    int local = *state ? *(short *)(*state + 0x28) : -1;
    return local >= 0 && local <= 15 && local < *(int *)(*state + 0x54) ? local : -1;
}
static bool MyHero(BYTE *u, int local) { return IsUnit(u) && *(int *)(u + UNIT_OWNER) == local && IsHero(u); }
static BYTE *FindMyHero() {
    BYTE *state;
    int local = LocalPlayer(&state);
    if (local < 0)
        return nullptr;
    BYTE *player = *(BYTE **)(state + 0x58 + 4 * local), *sel = player ? *(BYTE **)(player + SEL_PLAYER_SELECTION) : nullptr;
    BYTE *u = sel ? *(BYTE **)(sel + SEL_ACTIVE) : nullptr;
    if (!MyHero(u, local)) {
        u = PairObject(g_heroPair);
        if (!MyHero(u, local)) {
            u = nullptr;
            BYTE *list = g_base + RVA_UNIT_LIST;
            DWORD count = *(DWORD *)(list + 4);
            BYTE **units = *(BYTE ***)(list + 8);
            for (DWORD i = 0; units && i < count && i < 4096 && !u; i++)
                if (MyHero(units[i], local))
                    u = units[i];
        }
    }
    if (u)
        g_heroPair[0] = *(DWORD *)(u + AGENT_HANDLE), g_heroPair[1] = *(DWORD *)(u + AGENT_HANDLE + 4);
    return u;
}
// a getter that's just "mov eax, imm32; ret" or "xor eax, eax; ret": its value without a call
static bool ConstGetter(const BYTE *f, DWORD *v) {
    if (!IsGameCode(f))
        return false;
    if (f[0] == 0xB8 && f[5] == 0xC3)
        return *v = *(const DWORD *)(f + 1), true;
    if (f[0] == 0x33 && f[1] == 0xC0 && f[2] == 0xC3)
        return *v = 0, true;
    return false;
}
static DWORD VirtualConst(BYTE *obj, DWORD slot) {
    DWORD vt = *(DWORD *)obj, v;
    if (vt < (DWORD)g_base || vt - (DWORD)g_base >= g_imageSize)
        return 0;
    return ConstGetter(*(const BYTE **)(vt + slot), &v) ? v : (DWORD)VirtualInt(obj, slot);
}
// the game's name for a buff (Bufftip), "|cAARRGGBB" / "|r" taken out, "|n" a space; false: none
static bool BuffName(DWORD id, char *out, int n) {
    out[0] = 0;
    BYTE *buckets = *(BYTE **)(g_base + BUFF_UI_BUCKETS);
    DWORD mask = *(DWORD *)(g_base + BUFF_UI_MASK);
    if (!buckets || mask == 0xFFFFFFFF)
        return false;
    BYTE *b = buckets + (id & mask) * 12, *rec = *(BYTE **)(b + 8);
    for (int k = 0; (LONG)(DWORD)rec > 0 && k < 256; k++) {
        if (*(DWORD *)rec == id) {
            const char *s = (const char *)(rec + BUFF_UI_NAME);
            int o = 0;
            for (int i = 0; i < 64 && s[i] && o < n - 1; i++) {
                if (s[i] == '|' && (s[i + 1] == 'c' || s[i + 1] == 'C') && i + 9 < 64) {
                    i += 9;
                    continue;
                }
                if (s[i] == '|' && (s[i + 1] == 'r' || s[i + 1] == 'R' || s[i + 1] == 'n' || s[i + 1] == 'N')) {
                    if (s[i + 1] == 'n' || s[i + 1] == 'N')
                        out[o++] = ' ';
                    i++;
                    continue;
                }
                out[o++] = s[i];
            }
            while (o && out[o - 1] == ' ')
                o--;
            out[o] = 0;
            return o > 0;
        }
        rec = *(BYTE **)(rec + *(DWORD *)b + 4);
    }
    return false;
}
static void ReadHeroBuffs() {
    Shared *s = g_shared;
    BYTE *u = FindMyHero();
    DWORD count = 0;
    s->hrHero = u ? *(DWORD *)(u + 0x30) : 0;
    float hp = 0;
    if (u)
        ((HpFn)(g_base + RVA_UNIT_HP))(u + UNIT_HP, 0, &hp);
    s->hrAlive = u && hp == hp && hp > 0;     // the unit state +0x81b30 on +0x98, as the health bar colours read it
    static BYTE *logged;                    // the hero last logged; the first rawcodes seen, logged once each
    static DWORD seen[8];
    static int nSeen;
    if (u && u != logged)
        logged = u, Log("hero buffs: your hero is '%s' (unit %p)", IdText(s->hrHero).s, u);
    const DWORD *pair = u ? (DWORD *)(u + UNIT_ABILITIES) : nullptr;
    for (int k = 0; pair && k < 64 && count < 24; k++) {
        BYTE *a = PairObject(pair);
        if (!a || *(DWORD *)a < (DWORD)g_base || *(DWORD *)a - (DWORD)g_base >= g_imageSize)
            break;
        pair = (DWORD *)(a + ABILITY_NEXT);
        DWORD neg = VirtualConst(a, 0x1e0), pos = neg ? 0 : VirtualConst(a, 0x1e4), tag = VirtualConst(a, 0x1c);
        if (!neg && !pos || tag != 'buff' && (tag >> 24) != 'B')
            continue;
        bool aura = VirtualConst(a, 0x1e8) != 0;
        int i = (int)count++;
        float left, total;
        BuffTimeOf(a, aura, &left, &total);
        s->hrId[i] = *(DWORD *)(a + BUFF_ID), s->hrLeft[i] = left, s->hrTotal[i] = total;
        bool named = BuffName(s->hrId[i], s->hrName[i], sizeof(s->hrName[i]));
        bool kept = left > 0 && BuffKeptUp(u, s->hrId[i], aura, left, GetTickCount());
        s->hrFlags[i] = 1 | (aura ? 2 : 0) | (pos ? 4 : 0) | (named ? 8 : 0) | (kept ? 16 : 0);
        bool known = false;
        for (int j = 0; j < nSeen; j++)
            known |= seen[j] == s->hrId[i];
        if (!known && nSeen < 8)
            seen[nSeen++] = s->hrId[i], Log("hero buffs: '%s' %s%s, named '%s'%s, %.1f s of %.1f left", IdText(s->hrId[i]).s, pos ? "positive" : "negative",
                                           aura ? " aura" : "", s->hrName[i], named ? "" : " (not in the game's buff names)", left, total);
    }
    for (DWORD i = count; i < 24; i++)
        s->hrId[i] = s->hrFlags[i] = 0, s->hrLeft[i] = s->hrTotal[i] = 0, s->hrName[i][0] = 0;
    s->hrCount = count;
    static bool none;
    if (!u && !none)
        none = true, Log("hero buffs: no hero of yours found (selection, unit list)");
}

// WFE's by-health colour: green over half, then to yellow, then to red
static DWORD HealthColour(float r) {
    r = r < 0 ? 0 : r > 1 ? 1 : r;
    float g = r >= 0.5f ? 1 : 2 * r, rd = r <= 0.5f ? 1 : 1 - 2 * (r - 0.5f);
    return 0xFF000000 | ((DWORD)(rd * 255) << 16) | ((DWORD)(g * 255) << 8);
}

// whose a unit is: 0 yours, 1 an ally's, 2 an enemy's, 3 neutral hostile (player 13, the creeps), 4 neutral passive
// (player 16); -1 not known (no game state)
static int OwnerClass(BYTE *unit, BYTE **stateOut = nullptr) {
    int owner = *(int *)(unit + UNIT_OWNER);
    BYTE *state = *(BYTE **)(g_base + RVA_PLAYERS);
    int local = state ? *(short *)(state + 0x28) : -1;
    if (stateOut)
        *stateOut = state;
    if (!state || owner < 0 || owner > 15 || local < 0 || local > 15)
        return -1;
    return owner == local ? 0 : owner == 12 ? 3 : owner == 15 ? 4 : Allied(state, local, owner) ? 1 : 2;
}
static DWORD BarColour(BYTE *unit) {
    if (g_shared->hcMode == 1) {
        float hp = 0;
        ((HpFn)(g_base + RVA_UNIT_HP))(unit + UNIT_HP, 0, &hp);
        DWORD *pair = (DWORD *)(unit + UNIT_MAXHP_HANDLE);
        BYTE *mx = pair[0] != 0xFFFFFFFF ? (BYTE *)((LookupFn)(g_base + RVA_HANDLE_LOOKUP))(pair[0], pair[1]) : nullptr;
        float max = mx ? *(float *)(mx + 0x84) : 0;
        return max > 0 && hp == hp ? HealthColour(hp / max) : 0;
    }
    int owner = *(int *)(unit + UNIT_OWNER);
    BYTE *state = *(BYTE **)(g_base + RVA_PLAYERS);
    int players = state ? *(int *)(state + 0x54) : 0, local = state ? *(short *)(state + 0x28) : -1;
    static bool logged;
    if (!logged) {
        logged = true;
        Log("health bar colours: game state %p, local player %d, %d players; the first bar's owner %d", state, local, players, owner);
    }
    int k = OwnerClass(unit);
    if (k < 0)
        return 0;
    DWORD r = g_shared->hcColours[k];
    return r >> 24 ? r : PlayerColour(state, owner);
}

// after the game's update: the fill's colour bytes (A, B, G, R at +0x68), then its redraw
static void ColourBar(BYTE *bar, BYTE *unit) {
    static int faults;
    __try {
        if (*(DWORD *)(bar + BAR_KIND) != 5)
            return;
        if (!unit)
            unit = *(BYTE **)(bar + BAR_UNIT);
        BYTE *fill = *(BYTE **)(bar + BAR_FILL);
        if (!unit || !fill)
            return;
        DWORD c = BarColour(unit);
        if (!c)
            return;
        fill[0x68] = (BYTE)(c >> 24), fill[0x69] = (BYTE)c, fill[0x6a] = (BYTE)(c >> 8), fill[0x6b] = (BYTE)(c >> 16);
        DWORD fvt = *(DWORD *)fill, f = *(DWORD *)(fvt + 0x24);
        if (f >= (DWORD)g_base && f - (DWORD)g_base < g_imageSize)
            ((ColourFn)f)(fill, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (faults++ < 3)
            Log("health bar colours: colouring a bar faulted");
    }
}

static bool g_extrasHooked;                 // mana bars / health numbers: the bar's hide, show and dtor entries are ours too
static bool g_barFresh;                     // BarExtras runs in the game's bar work: the bar's width isn't another mod's yet
static void BarExtras(BYTE *bar, BYTE *unit);

static int SizeThisBar(BYTE *bar, float h, float w, bool freshWidth);
static bool BarSizeWanted(float *h, float *w);

// after the game repainted a bar (its update +0x74, or its set-unit +0x78, which repaints
// without the update): the colour, the size (WFE writes the height here too, every update,
// so the game's own size never shows in between; the width only when the game's bar work
// has just set it, ret = where the hook returns to), the extras
static void BarAfter(BYTE *bar, BYTE *unit, const void *ret) {
    if (g_shared->hcOn)
        ColourBar(bar, unit);
    float h, w;
    bool fresh = ret == g_base + RVA_BAR_WIDTH_SET_UNIT_RET || ret == g_base + RVA_BAR_WIDTH_UPDATE_RET;
    if (BarSizeWanted(&h, &w))
        SizeThisBar(bar, h, w, fresh);
    if (g_extrasHooked)
        g_barFresh = fresh, BarExtras(bar, unit), g_barFresh = false;
}
static void __fastcall BarUpdateHook(void *bar, int edx, void *unit) {
    g_gameBarUpdate(bar, edx, unit);        // the game's own update, untouched
    BarAfter((BYTE *)bar, (BYTE *)unit, _ReturnAddress());
}
// vt+0x78 (+0x4101c0): sets the bar's unit and repaints it, through the update or on its own
// (WFE replaces it, 0x100793e0; here the game's runs first)
static BarUpdateFn g_gameBarSetUnit;
static void __fastcall BarSetUnitHook(void *bar, int edx, void *unit) {
    g_gameBarSetUnit(bar, edx, unit);
    BarAfter((BYTE *)bar, (BYTE *)unit, _ReturnAddress());
}

// point the shared vtable entries (update +0x74, set-unit +0x78) at the hooks (on) or back at the game's (off)
static const DWORD STATBAR_SET_UNIT = 0x78;
static bool SwapBarUpdate(bool on) {
    DWORD *slot = (DWORD *)(g_base + RVA_STATBAR_VTABLE + STATBAR_UPDATE), *slot2 = slot + (STATBAR_SET_UNIT - STATBAR_UPDATE) / 4;
    if (on == g_barHooked)
        return true;
    if (!PageIs(slot, READ) || PageIs(slot, EXEC))
        return false;
    DWORD cur = *slot, cur2 = *slot2;
    if (on && ((!g_gameBarUpdate && !IsGameCode((BYTE *)cur)) || (!g_gameBarSetUnit && !IsGameCode((BYTE *)cur2)))) {
        Log("health bar colours: refused, the bar update / set-unit entries (%08lX / %08lX) aren't game code", cur, cur2);
        return false;
    }
    if (!on && (cur != (DWORD)BarUpdateHook || cur2 != (DWORD)BarSetUnitHook)) {
        Log("health bar colours: the bar update entries were changed by someone else: left as they are");
        return false;
    }
    if (on && !g_gameBarUpdate)
        g_gameBarUpdate = (BarUpdateFn)cur;   // before the swap: the hooks call them
    if (on && !g_gameBarSetUnit)
        g_gameBarSetUnit = (BarUpdateFn)cur2;
    DWORD want = on ? (DWORD)BarUpdateHook : (DWORD)g_gameBarUpdate, want2 = on ? (DWORD)BarSetUnitHook : (DWORD)g_gameBarSetUnit, old;
    if (!VirtualProtect(slot, 8, PAGE_READWRITE, &old))
        return false;
    InterlockedExchange((volatile LONG *)slot, (LONG)want);
    InterlockedExchange((volatile LONG *)slot2, (LONG)want2);
    VirtualProtect(slot, 8, old, &old);
    g_barHooked = on;
    Log(on ? "bar update: wrapped (+%06lX, set-unit +%06lX)" : "bar update: the game's own again (+%06lX, set-unit +%06lX)",
        (DWORD)g_gameBarUpdate - (DWORD)g_base, (DWORD)g_gameBarSetUnit - (DWORD)g_base);
    return true;
}

static volatile LONG g_extrasWant;      // the game thread: mana bars / health numbers need the bar update wrapped

// the worker's part: follow the companion's switch (and keep the update wrapped
// while mana bars or health numbers need it)
static void FollowColours() {
    static bool refused, colours;
    if (!g_getUi || refused)
        return;
    bool want = g_shared->hcOn || g_extrasWant || g_shared->hbOn;
    if (want && !g_barHooked) {
        if (!IsGameCode(g_base + RVA_HANDLE_LOOKUP) || !IsGameCode(g_base + RVA_UNIT_HP) || !SwapBarUpdate(true)) {
            refused = true, g_shared->hcState = 2;
            Log("health bar colours: refused (the bar update can't be wrapped)");
            return;
        }
    } else if (!want && g_barHooked)
        SwapBarUpdate(false);
    bool c = g_shared->hcOn && g_barHooked;
    if (c != colours)
        colours = c, Log(c ? "health bar colours: on" : "health bar colours: off");
    g_shared->hcState = c ? 1 : 0;
}

static bool FnStart(DWORD rva);

// -- frames added to the game ---------------------------------------------------------
// Timers drawn in the game, health numbers and mana bars (study_timerframes.md,
// study_hpmp_bars.md, study_storm.md; every address re-checked by hand in WFE's
// 1.28f branches). New frames are made as WFE makes them: the game's Storm
// SMemAlloc, then the game's own constructor, on the game thread.
// Text frames are children of the game UI: the game frees them when the game
// ends, and the module only forgets them then (another game UI, or none).
// A mana bar is a second CStatBar made by the game's own constructor for a
// unit's health bar (WFE packs the two into one object of its own instead):
// it's updated, shown and hidden with the health bar, and destroyed with it,
// through the hide, show and dtor entries of the shared CStatBar vtable (data
// writes, as the update's; put back when both features are off and no mana
// bar is left).
static const DWORD RVA_TEXT_CTOR = 0x12b3d0;        // CTextFrame __fastcall(mem, 0, parent, layer, id) -> it (WFE's [0x1013a5a0])
static const DWORD RVA_TEXT_FLAGS = 0x12c240;       // __fastcall(text, 0, flags changed) ([0x1013a5a4])
static const DWORD RVA_TEXT_SET = 0x12c500;         // __fastcall(text, 0, const char *): the game copies it ([0x1013a5a8])
static const DWORD RVA_SET_FONT = 0x11f210;         // __fastcall(text, 0, path, float height, flags) ([0x1013a1e4])
static const DWORD RVA_SET_POINT = 0x13fc20;        // __fastcall(layout, 0, point, relative, its point, float x, float y, 1) ([0x1013a220])
static const DWORD RVA_SET_ABS_POINT = 0x13fbb0;    // __fastcall(layout, 0, point, float x, float y, 1) ([0x1013a228])
static const DWORD RVA_SKIN_LOOKUP = 0x3761e0;      // __fastcall(key, 0) -> const char * ([0x1013c87c]: "MasterFont" -> the font file)
static const DWORD RVA_TEXT_VTABLE = 0xa7b3d0;      // CTextFrame ([0x1013a598])
static const DWORD RVA_TEXT_LAYOUT_VTABLE = 0xa7b4e4;   // its layout part, at +0xb4 ([0x1013a59c])
static const DWORD RVA_BAR_CTOR = 0x3d57f0;         // CStatBar __fastcall(mem, 0, 0, [health bar+0x154], kind) -> it ([0x1013a970])
static const DWORD RVA_BAR_LEVEL = 0x3a7ca0;        // __fastcall(bar, 0, [health bar+0x84]) ([0x1013a980])
static const DWORD RVA_REGION_HIDE = 0x141ce0;      // a region's (texture, font string) hide, __fastcall(region, 0) ([0x1013aa3c]): WFE hides a bar's own text [bar+0x140] with it
static const DWORD RVA_REGION_SHOW = 0x141e80;      // and its show ([0x1013aa40])
static const DWORD TEXT_LAYOUT = 0xb4, TEXT_FLAGS = 0x1f0, TEXT_COLOURS = 0x1f4, TEXT_SIZE = 0x240, TEXT_ID = 0x1388;
static const DWORD TEXT_HIDE = 0xd0, TEXT_SHOW = 0xd4, TEXT_SHADOW = 0x200, TEXT_SHADOW_OFFSET = 0x208;
static const DWORD BAR_SIZE = 0x160;                // WFE fits two in 0x2bc (the second at +0x158)
static const DWORD BAR_DTOR = 0x08, BAR_HIDE = 0x64, BAR_SHOW = 0x68, BAR_RATIO = 0x6c;
static const DWORD BAR_POS = 0xc, BAR_SHOWN = 0x94, BAR_LEVEL_ARG = 0x84, BAR_TEXT = 0x140, BAR_CUR = 0x148, BAR_MAX = 0x14c;
static const DWORD UNIT_MANA = 0xb8, UNIT_MAXMANA_HANDLE = 0xc0;
enum { PT_TOP = 1, PT_CENTER = 4, PT_BOTTOM = 7 };

// A game function with ecx, edx and n stack arguments. esp is put back after
// the call whoever cleans the stack, so the call can't unbalance it. Floats
// go as their bits (F).
static __declspec(noinline) DWORD GameCall(const void *fn, DWORD rc, DWORD rd, int n, const DWORD *a) {
    DWORD r;
    __asm {
        mov esi, esp
        mov edi, a
        mov eax, n
    push_next:
        test eax, eax
        jz call_it
        dec eax
        push dword ptr [edi + eax * 4]
        jmp push_next
    call_it:
        mov ecx, rc
        mov edx, rd
        mov eax, fn
        call eax
        mov esp, esi
        mov r, eax
    }
    return r;
}
static DWORD Game(DWORD rva, const void *ecx, std::initializer_list<DWORD> a = {}) {
    return GameCall(g_base + rva, (DWORD)ecx, 0, (int)a.size(), a.begin());
}
static DWORD Virt(const void *obj, DWORD slot, std::initializer_list<DWORD> a = {}) {
    return GameCall(*(void **)(*(BYTE **)obj + slot), (DWORD)obj, 0, (int)a.size(), a.begin());
}
static DWORD F(float f) {
    DWORD d;
    memcpy(&d, &f, 4);
    return d;
}

// data in the game module whose first entries (and these) are game code
// an entry that's ours: one of the module's own hooks swapped in (the bar update when colours went on first)
static bool OurCode(const void *p) {
    HMODULE m = nullptr;            // this module (g_self; or, in a test, whatever holds this code)
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&OurCode, &m))
        m = g_self;
    BYTE *b = (BYTE *)m;
    return b && (BYTE *)p >= b && (DWORD)((BYTE *)p - b) < ImageSize(b);
}
static bool GameVtable(DWORD rva, std::initializer_list<DWORD> slots) {
    DWORD *vt = (DWORD *)(g_base + rva);
    if (!PageIs(vt, READ) || PageIs(vt, EXEC) || !IsGameCode((BYTE *)vt[0]) || !IsGameCode((BYTE *)vt[1]))
        return false;
    for (DWORD s : slots)
        if (!PageIs(vt + s / 4, READ) || (!IsGameCode((BYTE *)vt[s / 4]) && !OurCode((BYTE *)vt[s / 4])))
            return false;
    return true;
}

// Once: Storm, and every game function and vtable the frames use. 1 ready,
// 2 no Storm.dll in the game, 3 refused (logged)
static int FramesCheck() {
    static int r;
    if (r)
        return r;
    int s = g_smemAlloc ? 1 : StormCheck();
    if (s != 1)
        return r = s;
    static const struct { const char *name; DWORD rva; } FNS[] = {
        { "text frame constructor", RVA_TEXT_CTOR }, { "text flags", RVA_TEXT_FLAGS }, { "text setter", RVA_TEXT_SET },
        { "font setter", RVA_SET_FONT }, { "anchor", RVA_SET_POINT }, { "position", RVA_SET_ABS_POINT },
        { "skin lookup", RVA_SKIN_LOOKUP }, { "layout refresh", RVA_LAYOUT_REFRESH }, { "bar constructor", RVA_BAR_CTOR },
        { "bar level", RVA_BAR_LEVEL }, { "region hide", RVA_REGION_HIDE }, { "unit state", RVA_UNIT_HP },
        { "handle lookup", RVA_HANDLE_LOOKUP } };
    for (const auto &f : FNS)
        if (!FnStart(f.rva)) {
            Log("frames: refused, the %s +%06lX isn't a function start", f.name, f.rva);
            if (PageIs(g_base + f.rva, READ))
                LogBytes("  its bytes", g_base + f.rva);
            return r = 3;
        }
    if (!GameVtable(RVA_TEXT_VTABLE, { TEXT_HIDE, TEXT_SHOW }) || !GameVtable(RVA_TEXT_LAYOUT_VTABLE, {})
        || !GameVtable(RVA_COMMAND_BUTTON_VTABLE, {}) || !GameVtable(RVA_STATBAR_VTABLE, { BAR_DTOR, BAR_HIDE, BAR_SHOW, BAR_RATIO, STATBAR_UPDATE })) {
        Log("frames: refused, a vtable (text frame +%06lX / +%06lX, command button +%06lX, bar +%06lX) isn't game data with code entries",
            RVA_TEXT_VTABLE, RVA_TEXT_LAYOUT_VTABLE, RVA_COMMAND_BUTTON_VTABLE, RVA_STATBAR_VTABLE);
        return r = 3;
    }
    Log("frames: the game's frame functions check out");
    return r = 1;
}

// the game's own font for the frames ("MasterFont" in its skin), read once
static const char *FontPath() {
    static char path[MAX_PATH];
    if (!path[0]) {
        const char *p = nullptr;
        __try {
            p = (const char *)Game(RVA_SKIN_LOOKUP, "MasterFont");
            if (p && PageIs(p, READ))
                strncpy_s(path, p, _TRUNCATE);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            path[0] = 0;
        }
        if (!path[0] || !strchr(path, '.'))
            strcpy_s(path, "Fonts\\FRIZQT__.TTF");
        Log("frames: font %s (%s)", path, p ? "the skin's MasterFont" : "the default");
    }
    return path;
}

static bool g_framesBad;            // a new frame didn't check out, or a frame call faulted: no more frames (logged)

static void FramesStop(const char *why) {
    if (!g_framesBad)
        Log("frames: %s: no more frames in this session", why);
    g_framesBad = true;
}

static void TextColour(BYTE *t, DWORD argb) {
    DWORD *c = (DWORD *)(t + TEXT_COLOURS);
    if (c[0] != argb || c[1] != argb || c[2] != argb)
        c[0] = c[1] = c[2] = argb, *(DWORD *)(t + 0x22c) = 1;
}

// a new CTextFrame under the game UI (hidden), in the game's font: WFE's
// 0x100214f0 + 0x10080f60. 0 if refused or it didn't work (then never again)
static BYTE *NewText(BYTE *ui, DWORD layer, float height, DWORD argb) {
    if (g_framesBad)
        return nullptr;
    void *mem = g_smemAlloc(TEXT_SIZE, "TWC text frame", __LINE__, 0);
    if (!mem) {
        FramesStop("SMemAlloc gave no memory");
        return nullptr;
    }
    BYTE *t;
    __try {
        t = (BYTE *)Game(RVA_TEXT_CTOR, mem, { (DWORD)ui, layer, TEXT_ID });
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        FramesStop("the text frame constructor faulted");      // the memory is left: the game may hold it
        return nullptr;
    }
    if (t != mem || *(DWORD *)t != (DWORD)(g_base + RVA_TEXT_VTABLE) || *(DWORD *)(t + TEXT_LAYOUT) != (DWORD)(g_base + RVA_TEXT_LAYOUT_VTABLE)) {
        Log("frames: the new text frame %p (memory %p) has vtables %08lX / %08lX, not +%06lX / +%06lX", t, mem,
            t == mem ? *(DWORD *)t : 0, t == mem ? *(DWORD *)(t + TEXT_LAYOUT) : 0, RVA_TEXT_VTABLE, RVA_TEXT_LAYOUT_VTABLE);
        FramesStop("a text frame didn't check out");
        return nullptr;
    }
    __try {
        Game(RVA_SET_FONT, t, { (DWORD)FontPath(), F(height), 0 });
        *(DWORD *)(t + 0x220) = 1, *(DWORD *)(t + 0x21c) = 1, *(DWORD *)(t + 0x224) = 1;
        DWORD *fl = *(DWORD **)(t + TEXT_FLAGS);
        if (fl) {
            DWORD old = fl[0], now = old | fl[1] | 0x8c;
            fl[0] = now;
            if (now ^ old)
                Game(RVA_TEXT_FLAGS, t, { now ^ old });
            *(DWORD *)(t + 0x224) = 1, *(DWORD *)(t + 0x22c) = 1, *(DWORD *)(t + 0x230) = 1, *(DWORD *)(t + 0x23c) = 1;
        }
        TextColour(t, argb);
        // no shadow of its own: the game's constructor gives a text frame a black one 0.015 right
        // and down (+0x200 = FF000000, +0x210 / +0x214 = 0.015 / -0.015, +0x12b48a): the dark
        // second number beside each health number (the user's screenshot). As WFE's 0x10080f60:
        // +0x200 = 0, the 16 bytes at +0x208 cleared, then marked to be laid out again.
        *(DWORD *)(t + TEXT_SHADOW) = 0, *(DWORD *)(t + 0x22c) = 1;
        memset(t + TEXT_SHADOW_OFFSET, 0, 16);
        *(DWORD *)(t + 0xc) |= *(DWORD *)(t + 0x10) | 2;
        Virt(t, TEXT_HIDE);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        FramesStop("setting up a text frame faulted");
        return nullptr;
    }
    if (!g_shared->frCount++)
        Log("frames: the first text frame %p checks out", t);
    return t;
}

static void TextShow(BYTE *t, bool on) { Virt(t, on ? TEXT_SHOW : TEXT_HIDE); }
static void TextSet(BYTE *t, const char *s) { Game(RVA_TEXT_SET, t, { (DWORD)s }); }
// anchored to another frame (WFE's refresh, then its anchor)
static void TextAnchor(BYTE *t, BYTE *to, int pt, int toPt, float x, float y) {
    Game(RVA_LAYOUT_REFRESH, t + TEXT_LAYOUT, { 1 });
    Game(RVA_SET_POINT, t + TEXT_LAYOUT, { (DWORD)pt, (DWORD)to, (DWORD)toPt, F(x), F(y), 1 });
}
// at a spot on the screen (UI units), not tied to any frame
static void TextAt(BYTE *t, int pt, float x, float y) {
    Game(RVA_SET_ABS_POINT, t + TEXT_LAYOUT, { (DWORD)pt, F(x), F(y), 1 });
}

// -- timers drawn in the game ----------------------------------------------------------
// As WFE's Cooldown UI and BUFFUI, text only (no models): seconds left in the
// middle of each command card and inventory button that's cooling down (both
// CCommandButtons: WFE's class 0x2d is only that vtable), and under each buff
// icon (WFE's spot: bottom to bottom, 0.0115 lower). The times are read here on
// the game thread, 10 times a second.
// Better seen than WFE's (which puts four black copies under white): every text has a
// full black outline, eight copies around it (the game's text frames have only one
// drop shadow, and its font flags no outline); cooldowns can be bigger (cdSize), turn
// red near the end (cdGold, the name kept) and say "Ready" in green for half a second when over
// (cdReady); the buffs' seconds the same with bfSize / bfGold, and on auras with bfOpts 1.
// The copies go first, so the text is drawn over them.
static const int OUTLINES = 8;
struct TimerSlot { BYTE *btn, *text, *out[OUTLINES]; char shown[12]; float height; DWORD colour; float last; DWORD readyUntil; };
static TimerSlot g_tCd[12], g_tBuff[16], g_tItem[6];
static BYTE *g_framesUi;            // the game UI the text frames belong to (another one: they're gone)
static const float OUTLINE = 0.0008f, CD_TEXT = 0.014f, BUFF_TEXT_Y = -0.0115f, READY_SIZE = 0.75f;
static const DWORD WHITE = 0xFFFFFFFF, BLACK = 0xFF000000, WARN = 0xFFFF4040, GREEN = 0xFF40FF40;   // WARN: red near the end (was gold, the user 2026-11-01)
static const float OUT_DIR[OUTLINES][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 }, { 0.7f, 0.7f }, { -0.7f, 0.7f }, { 0.7f, -0.7f }, { -0.7f, -0.7f } };
// WFE's [BUFFUI] TEXTSIZE 0.013, 0.0105 with its Upgraded UI on and the buff bar not raised;
// times bfSize (0.75-1.5), as the cooldowns' cdSize
static float BuffTextHeight() {
    float k = g_shared->bfSize;
    return (g_shared->ulOn && !(g_shared->ulOn & 2) ? 0.0105f : 0.013f) * (k >= 0.75f && k <= 1.5f ? k : 1);
}
// a buff bar slot gets its seconds: a buff, or an aura with bfOpts bit 1 (WFE's ISDRAWAURADURATION:
// its 0x1007f774..0x1007f785 takes the aura switch for auras, the duration switch for the rest);
// not while it's kept up (buffFlags 4: an aura in range, a buff given again on a beat)
static const DWORD BF_AURAS = 1;       // bit 2 (our ring round buffs) is retired: never set
static bool BuffSlotDrawn(DWORD flags) { return (flags & 1) && ((flags & 8) || !(flags & 4) && (!(flags & 2) || (g_shared->bfOpts & BF_AURAS))); }
// the cooldowns' size (cdSize, 0.75-1.5 times 0.014)
static float CdTextHeight() {
    float k = g_shared->cdSize;
    return CD_TEXT * (k >= 0.75f && k <= 1.5f ? k : 1);
}

// as WFE's 0x10033b60: tenths under 1 s, else whole seconds rounded up; m:ss from a minute
// only with DISPLAYMINUTES (tmMinutes; WFE's default is off: 0x1006c70e reads it with 0)
static const DWORD MIN_COOLDOWNS = 1, MIN_BUFFS = 2;
static void TimeText(float s, char *b, size_t n, bool minutes) {
    if (!(s > 0) || s > 99 * 60)
        b[0] = 0;
    else if (s < 1)
        sprintf_s(b, n, "%.1f", s);
    else {
        int c = (int)ceilf(s);
        if (c < 60 || !minutes)
            sprintf_s(b, n, "%d", c);
        else
            sprintf_s(b, n, "%d:%02d", c / 60, c % 60);
    }
}

static void SlotHide(TimerSlot &s) {
    if (s.shown[0] && s.text) {
        for (BYTE *o : s.out)
            if (o)
                TextShow(o, false);
        TextShow(s.text, false);
    }
    s.shown[0] = 0;
}

// a slot's text on its button: the buffs' where WFE's BUFFUI puts them (bottom to the icon's
// bottom 0.0115 lower), the cooldowns' in the middle; each with its outline
static void SlotDraw(BYTE *ui, TimerSlot &s, BYTE *btn, float left, bool buff) {
    char t[12];
    TimeText(left, t, sizeof(t), (g_shared->tmMinutes & (buff ? MIN_BUFFS : MIN_COOLDOWNS)) != 0);
    // a cooldown that just ran out on the same button (not another unit selected): "Ready"
    DWORD now = GetTickCount();
    if (!buff && btn && btn == s.btn && !t[0] && s.last > 0 && s.last < 0.6f && g_shared->cdReady)
        s.readyUntil = now + 500;
    s.last = btn ? left : 0;
    bool ready = !buff && !t[0] && btn && btn == s.btn && s.readyUntil && (LONG)(now - s.readyUntil) < 0;
    if (!ready)
        s.readyUntil = 0;
    if (ready)
        strcpy_s(t, "Ready");
    if (!t[0] || !btn) {
        SlotHide(s);
        return;
    }
    float h = buff ? BuffTextHeight() : CdTextHeight() * (ready ? READY_SIZE : 1);
    if (!s.text) {
        for (BYTE *&o : s.out)
            if (!(o = NewText(ui, buff ? 0 : 4, h, BLACK)))
                return;                     // frames stopped (logged): nothing more is made
        if (!(s.text = NewText(ui, buff ? 0 : 4, h, WHITE)))
            return;
        s.btn = nullptr, s.height = h, s.colour = WHITE;
    }
    if (s.height != h) {                    // another size: the widescreen UI's buff bar, cdSize, "Ready"
        for (BYTE *o : s.out)
            Game(RVA_SET_FONT, o, { (DWORD)FontPath(), F(h), 0 });
        Game(RVA_SET_FONT, s.text, { (DWORD)FontPath(), F(h), 0 });
        s.height = h;
        if (s.btn == btn)
            s.btn = nullptr;                // anchored again: the outline's distance follows the size
    }
    if (s.btn != btn) {
        int pt = buff ? PT_BOTTOM : PT_CENTER;
        float y = buff ? BUFF_TEXT_Y : 0, d = OUTLINE * h / CD_TEXT;
        for (int i = 0; i < OUTLINES; i++)
            TextAnchor(s.out[i], btn, pt, pt, d * OUT_DIR[i][0], y + d * OUT_DIR[i][1]);
        TextAnchor(s.text, btn, pt, pt, 0, y);
        s.btn = btn;
    }
    float gold = buff ? g_shared->bfGold : g_shared->cdGold;
    DWORD c = ready ? GREEN : gold > 0 && left <= gold ? WARN : WHITE;
    if (c != s.colour)
        TextColour(s.text, c), s.colour = c;
    if (strcmp(t, s.shown)) {
        for (BYTE *o : s.out)
            TextSet(o, t);
        TextSet(s.text, t);
        if (!s.shown[0]) {
            for (BYTE *o : s.out)
                TextShow(o, true);
            TextShow(s.text, true);
        }
        strcpy_s(s.shown, t);
    }
}

// the command card button at a slot, if it's a command button
static BYTE *CardButton(BYTE *card, int i) {
    BYTE *b = GridButton(card, i / 4, i % 4);
    if (b && *(DWORD *)b != (DWORD)(g_base + RVA_COMMAND_BUTTON_VTABLE)) {
        static int logs;
        if (logs++ < 3)
            Log("timers in the game: the command card button %p has vtable +%06lX, not +%06lX: no text on it", b, *(DWORD *)b - (DWORD)g_base, RVA_COMMAND_BUTTON_VTABLE);
        return nullptr;
    }
    return b;
}
// a buff bar button, if its vtable is game data
static BYTE *BuffButton(BYTE *bar, int cols, int i) {
    BYTE *b = GridButton(bar, i / cols, i % cols);
    return b && InImage(*(DWORD *)b, g_imageSize) && !PageIs((void *)*(DWORD *)b, EXEC) ? b : nullptr;
}

// the frames, from what's in shared memory
static void TimerFramesDraw(BYTE *ui) {
    bool cds = (g_shared->itOn & 1) != 0, buffs = (g_shared->itOn & 2) != 0;
    BYTE *card = *(BYTE **)(ui + 0x3c8);
    int rows = card ? *(int *)(card + 0x124) : 0, cols = card ? *(int *)(card + 0x128) : 0;
    bool cardOk = rows > 0 && cols > 0 && rows <= 3 && cols <= 4;
    for (int i = 0; i < 12; i++)
        SlotDraw(ui, g_tCd[i], cds && cardOk && i / 4 < rows && i % 4 < cols ? CardButton(card, i) : nullptr, g_shared->cdLeft[i], false);
    static bool cdDrawn;                    // the end of the cooldowns' trail in the log: one is on screen
    for (int i = 0; i < 12 && !cdDrawn; i++)
        if (g_tCd[i].shown[0])
            cdDrawn = true, Log("timers in the game: the first cooldown drawn ('%s' on the command card button %p, slot %d)", g_tCd[i].shown, g_tCd[i].btn, i + 1);
    BYTE *bar = *(BYTE **)(ui + 0x3c4);
    if (bar && (bar = *(BYTE **)(bar + 0x130)))
        bar = *(BYTE **)(bar + 0x16c);
    rows = bar ? *(int *)(bar + 0x124) : 0, cols = bar ? *(int *)(bar + 0x128) : 0;
    bool barOk = rows > 0 && cols > 0 && rows * cols <= 16;
    for (int i = 0; i < 16; i++)
        SlotDraw(ui, g_tBuff[i], buffs && barOk && i < rows * cols && BuffSlotDrawn(g_shared->buffFlags[i]) ? BuffButton(bar, cols, i) : nullptr, g_shared->buffLeft[i], true);
    for (int i = 0; i < 6; i++) {
        BYTE *b = ItemButton(ui, i);
        SlotDraw(ui, g_tItem[i], cds && b && *(DWORD *)b == (DWORD)(g_base + RVA_COMMAND_BUTTON_VTABLE) ? b : nullptr, g_shared->itemLeft[i], false);
    }
}

static volatile bool g_itReading;   // the game thread reads the timers (the worker leaves them)

// the buff bar (its grid as ReadBuffs reads it) and its buttons, or 0
static BYTE *BuffBarOf(BYTE *ui, int *rows, int *cols) {
    BYTE *bar = ui ? *(BYTE **)(ui + 0x3c4) : nullptr;
    if (bar && (bar = *(BYTE **)(bar + 0x130)))
        bar = *(BYTE **)(bar + 0x16c);
    *rows = bar ? *(int *)(bar + 0x124) : 0, *cols = bar ? *(int *)(bar + 0x128) : 0;
    return bar && *rows > 0 && *cols > 0 && *rows * *cols <= 16 ? bar : nullptr;
}
// The game's cooldown clock (over a button cooling down) hidden while our sweep is drawn in its
// place (cdSweep bit 2): the button's [+0x19c] (CommandButtonCooldown, +0x3e1a60), a sprite frame
// whose model is squeezed flat (x 0) the way WFE hides it with its indicator off (study_ul2_cooldown:
// S.x 0 "which hides it"): its matrix written as the Widescreen UI's squeeze does (ModelMatrix,
// saved first), 10 times a second so a reset by the game is undone at once. Command card and
// inventory buttons. Put back (the matrix as found, or as the Widescreen UI found it) when off;
// forgotten with the game UI. The Widescreen UI leaves these models alone meanwhile. TWRPG
// replaces the model (UI-Cooldown-Indicator.mdx included) with its clock badge and timer: they go
// with it, which is why our sweep draws no model.
static float *ModelMatrix(BYTE *frame, BYTE **sprite);
static BYTE *P(BYTE *f, DWORD off);
struct ClockSave { BYTE *frame, *sprite; float orig[9]; };
static ClockSave g_clocks[24];
static int g_clockN;
static bool g_clockBad, g_clockHidden;
static float *UlOriginal(BYTE *sprite);
static void ClockHide(BYTE *b) {
    BYTE *s, *f = b ? P(b, 0x19c) : nullptr;
    float *m = f ? ModelMatrix(f, &s) : nullptr;
    if (!m)
        return;
    ClockSave *sv = nullptr;
    for (int i = 0; i < g_clockN && !sv; i++)
        if (g_clocks[i].sprite == s)
            sv = &g_clocks[i];
    if (!sv) {
        static const int OFF[] = { 1, 2, 3, 5, 6, 7 };
        for (int i : OFF)
            if (fabsf(m[i]) > 1e-4f)
                return;                     // turned: left alone (as the Widescreen UI's squeeze)
        if (m[0] <= 0 || m[4] <= 0 || m[8] <= 0 || g_clockN >= 24)
            return;
        sv = &g_clocks[g_clockN++];
        sv->frame = f, sv->sprite = s;
        float *ul = UlOriginal(s);
        memcpy(sv->orig, ul ? ul : m, sizeof(sv->orig));
        static bool logged;
        if (!logged)
            logged = true, Log("sweeps: the game's cooldown clock hidden (model %p, x %.3f -> 0)", s, m[0]);
    }
    m[0] = 0;
}
static void ClockHidePass(BYTE *ui, bool on) {
    if (g_clockBad)
        return;
    __try {
        g_clockHidden = on && ui;
        if (!g_clockHidden) {
            for (int i = 0; i < g_clockN && ui; i++) {
                BYTE *s2 = nullptr;
                float *m2 = ModelMatrix(g_clocks[i].frame, &s2);
                if (m2 && s2 == g_clocks[i].sprite)     // still the same model on that button
                    memcpy(m2, g_clocks[i].orig, sizeof(g_clocks[i].orig));
            }
            if (g_clockN && ui)
                Log("sweeps: the game's cooldown clocks shown again (%d)", g_clockN);
            g_clockN = 0;
            return;
        }
        if (BYTE *card = P(ui, 0x3c8)) {
            int rows = *(int *)(card + 0x124), cols = *(int *)(card + 0x128);
            for (int r = 0; rows > 0 && rows <= 3 && cols > 0 && cols <= 4 && r < rows; r++)
                for (int c = 0; c < cols; c++)
                    ClockHide(GridButton(card, r, c));
        }
        for (int i = 0; i < 6; i++)
            ClockHide(ItemButton(ui, i));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_clockBad = true, g_clockHidden = false;
        Log("sweeps: hiding the game's cooldown clock faulted: left to the game");
    }
}

// Our sweep, drawn by us (cdSweep bit 2). The first try made the game's own sweep sprite on
// Blizzard's standard model path, but the user's screenshots showed TWRPG's clock badge and timer
// on it again (the map replaces that file too) and the wrong size; so no model: the dark part is
// our own squares. Per button a simple frame of ours over it, made the way the game makes the
// number badge (+0x3e1cb0): CSimpleFrame +0x13ae90(mem, button), ret 4 (its level is the
// button's + 1, +0x13c310, so it's drawn over the button's icon); SetAllPoints +0x13fad0 onto it,
// shown as SetNumber shows the badge: [+0x90] = 1, vt+0x68. In it textures (CSimpleTexture
// +0x141fe0(mem, frame, layer 2, shown 1), ret 12; SetTexture +0x1435f0(path, 0), ret 8: the
// game's team colour square, tinted black and see-through: a texture's alpha +0x68 and colour
// +0x69..+0x6b, applied by its vt+0x24 +0x141d00, pinned in test_gamedll), made as they're needed.
// The button is cut into 64 rows (about 1 px each on a 1080p button: 16 showed as steps in the
// user's screenshot), each in a left and a right half; in each half-row the part still to come
// (clockwise from 12 o'clock, on the button's own width and height, so a narrowed button gets a
// squeezed circle as the game's model does) is one interval. A row whose two halves meet at the
// centre is one interval, and rows with the same interval (whole rows, half rows: most of the
// dark part) are one square together, so a button has a few dozen squares at most, not 128.
// Each square is anchored to the frame's top left (SetPoint +0x13fc20, ret 24) and sized with the
// width / height setters (+0x13fce0 / +0x13fb40, the layout's +0x58 / +0x5c); unused ones hidden
// with the region hide. Only squares whose place or size changed are touched. Kept with the game
// UI (the game frees them with it). Our text frames (CTextFrames, not simple frames) stay over the
// squares, as the timers drawn in the game stayed over the buttons.
static const DWORD RVA_SIMPLEFRAME_CTOR = 0x13ae90, RVA_SIMPLEFRAME_VT = 0xa7cc14, RVA_TEXTURE_CTOR = 0x141fe0, SWEEP_TEXTURE_VT = 0xa7d13c;
static const DWORD RVA_SET_TEXTURE = 0x1435f0, RVA_SET_ALL_POINTS = 0x13fad0, RVA_SET_WIDTH = 0x13fce0, RVA_SET_HEIGHT = 0x13fb40;
static const DWORD SIMPLEFRAME_SIZE = 0x124, TEXTURE_SIZE = 0xe8, LAYOUT_WIDTH = 0x58, LAYOUT_HEIGHT = 0x5c, LAYOUT_RECT = 0x44;
static const char SWEEP_TEXTURE[] = "ReplaceableTextures\\TeamColor\\TeamColor04.blp";
static const float BUTTON_SIZE = 0.039f;
static const DWORD CD_SWEEP = 2;           // cdSweep: the only bit sent (1, 4 and 8 retired: never set)
static const int SWEEP_ROWS = 64, SWEEP_CELLS = 2 * SWEEP_ROWS;   // the most squares a button could need
// a square: from the button's left x, its top t down, w x h (UI units)
struct SweepCell { BYTE *tex; float x, t, w, h; bool shown; };
struct Sweep { BYTE *btn, *frame; int made; SweepCell cell[SWEEP_CELLS]; };
static const int SWEEPS = 12 + 6;          // the command card, the inventory
static Sweep g_sw[SWEEPS];
static int g_swN;
static bool g_swBad;
static const BYTE SWEEP_ALPHA = 0x99;      // 60% black, about the game's own sweep
static const float PI_2 = 6.2831853f;

// a button's frame, made the first time it cools down (nullptr: refused, logged); its squares come as needed
static Sweep *SweepFor(BYTE *btn) {
    for (int i = 0; i < g_swN; i++)
        if (g_sw[i].btn == btn)
            return &g_sw[i];
    if (g_swN >= SWEEPS || g_framesBad || g_swBad)
        return nullptr;
    Sweep *r = &g_sw[g_swN];
    ZeroMemory(r, sizeof(*r));
    void *mem = g_smemAlloc(SIMPLEFRAME_SIZE, "TWC cooldown sweep", __LINE__, 0);
    if (!mem)
        return nullptr;
    BYTE *f = (BYTE *)Game(RVA_SIMPLEFRAME_CTOR, mem, { (DWORD)btn });
    if (f != mem || *(DWORD *)f != (DWORD)(g_base + RVA_SIMPLEFRAME_VT)) {
        Log("cooldown sweep: the new frame %p has vtable %08lX, not +%06lX: no sweeps", f, f == mem ? *(DWORD *)f : 0, RVA_SIMPLEFRAME_VT);
        g_swBad = true;
        return nullptr;
    }
    Game(RVA_SET_ALL_POINTS, f, { (DWORD)btn, 1 });
    *(DWORD *)(f + 0x90) = 1;
    Virt(f, 0x68);
    r->btn = btn, r->frame = f;
    if (!g_swN++)
        Log("cooldown sweep: the first one made (%d rows, squares made as needed, in the frame %p over the button %p)", SWEEP_ROWS, f, btn);
    return r;
}
// the square k of a sweep, made now if it's new (nullptr: refused, logged)
static SweepCell *SweepCellAt(Sweep *r, int k) {
    if (k < r->made)
        return &r->cell[k];
    void *tm = g_smemAlloc(TEXTURE_SIZE, "TWC cooldown sweep", __LINE__, 0);
    BYTE *t = tm ? (BYTE *)Game(RVA_TEXTURE_CTOR, tm, { (DWORD)r->frame, 2, 1 }) : nullptr;
    if (!t || t != tm || *(DWORD *)t != (DWORD)(g_base + SWEEP_TEXTURE_VT)) {
        Log("cooldown sweep: a new texture %p isn't a CSimpleTexture: no sweeps", t);
        g_swBad = true;
        return nullptr;
    }
    Game(RVA_SET_TEXTURE, t, { (DWORD)SWEEP_TEXTURE, 0 });
    t[0x68] = SWEEP_ALPHA, t[0x69] = t[0x6a] = t[0x6b] = 0;
    Virt(t, 0x24);
    Game(RVA_REGION_HIDE, t);
    SweepCell *c = &r->cell[r->made++];
    c->tex = t, c->x = c->t = c->w = c->h = -1, c->shown = false;
    return c;
}
// the angle of (x, y) clockwise from 12 o'clock, 0..2pi (x right, y up, about the centre)
static float ClockAngle(float x, float y) {
    float a = atan2f(x, y);
    return a < 0 ? a + PI_2 : a;
}
// the dark part of a half-row at height y (-1..1, up) from x0 to x1 (-1..1, x0 < x1): the points whose
// angle is past A (the part to come). The angle runs one way along a half-row, so that's a prefix or a
// suffix of it: -> [*l, *r] in -1..1 (empty: *r <= *l)
static void SweepSpan(float y, float x0, float x1, float A, float *l, float *r) {
    // the left half's right end over the centre is 12 o'clock reached from the left: 2pi, not 0
    // (the preview showed no sweep at all for the last tenth without this)
    float a0 = ClockAngle(x0, y), a1 = x1 == 0 && y > 0 ? PI_2 : ClockAngle(x1, y);
    bool d0 = a0 >= A, d1 = a1 >= A;
    if (d0 == d1) {
        *l = x0, *r = d0 ? x1 : x0;
        return;
    }
    float lo = x0, hi = x1;                     // the edge: where the angle crosses A
    for (int k = 0; k < 14; k++) {                // 1/8192 of the half-row
        float m = (lo + hi) / 2;
        ((ClockAngle(m, y) >= A) == d0 ? lo : hi) = m;
    }
    float e = (lo + hi) / 2;
    if (d0)
        *l = x0, *r = e;
    else
        *l = e, *r = x1;
}
// a button's size as drawn: its laid-out rect, y first: bottom +0x44, left +0x48, top +0x4c, right
// +0x50 (a grid's vt+0 +0x13cc90 divides the rect's +4..+0xc span by its column count [+0x128], and
// +0x13bc72 pairs that span with the frame's +0x48 / +0x50; reading it x first swapped width and
// height: the user's screenshot of 2026-10-27 showed the squares 1.4 x too wide and 0.7 x too low on
// the Widescreen UI's 0.0275 x 0.039 buttons). So a button sized by its anchors (no +0x58 / +0x5c of
// its own) or narrowed by the Widescreen UI is right too; else its width / height; else the game's 0.039
static void ButtonSize(BYTE *btn, float *w, float *h) {
    float *rc = (float *)(btn + LAYOUT_RECT);
    *w = rc[3] - rc[1], *h = rc[2] - rc[0];
    if (!(*w > 0.005f && *w < 0.2f))
        *w = *(float *)(btn + LAYOUT_WIDTH);
    if (!(*h > 0.005f && *h < 0.2f))
        *h = *(float *)(btn + LAYOUT_HEIGHT);
    *w = *w > 0.005f && *w < 0.2f ? *w : BUTTON_SIZE, *h = *h > 0.005f && *h < 0.2f ? *h : BUTTON_SIZE;
}
// the part to come: 1 at the cast, 0 when it's ready (f), on a button w x h
static void SweepDraw(Sweep *r, float f, float w, float h) {
    float A = PI_2 * (1 - f), rowH = h / SWEEP_ROWS;
    // the dark intervals row by row (-1..1), the two halves joined where they meet at the centre,
    // then rows with the same single interval stacked into one square
    struct Box { float l, r; int row, rows; } box[SWEEP_CELLS];
    int n = 0;
    for (int row = 0; f > 0.001f && row < SWEEP_ROWS; row++) {
        float y = 1 - (row + 0.5f) * 2 / SWEEP_ROWS, s[2][2];
        SweepSpan(y, -1.0f, 0.0f, A, &s[0][0], &s[0][1]);
        SweepSpan(y, 0.0f, 1.0f, A, &s[1][0], &s[1][1]);
        bool e0 = s[0][1] - s[0][0] < 1e-4f, e1 = s[1][1] - s[1][0] < 1e-4f;
        float iv[2][2];
        int m = 0;
        if (!e0 && !e1 && s[0][1] == 0 && s[1][0] == 0)
            iv[m][0] = s[0][0], iv[m][1] = s[1][1], m++;
        else {
            if (!e0)
                iv[m][0] = s[0][0], iv[m][1] = s[0][1], m++;
            if (!e1)
                iv[m][0] = s[1][0], iv[m][1] = s[1][1], m++;
        }
        bool one = m == 1;
        for (int i = 0; i < m; i++) {
            Box *last = n ? &box[n - 1] : nullptr;
            if (one && last && last->row + last->rows == row && last->l == iv[i][0] && last->r == iv[i][1]
                && (n < 2 || box[n - 2].row != last->row))      // the row before had only this one too
                last->rows++;
            else
                box[n++] = { iv[i][0], iv[i][1], row, 1 };
        }
    }
    for (int k = 0; k < n; k++) {
        SweepCell *c = SweepCellAt(r, k);
        if (!c)
            return;
        // Its top and bottom pinned to the frame (top left and bottom left points) at the very numbers the
        // squares above and below use, so stacked squares meet exactly. Each was "a hair taller"
        // (0.00005, ~0.1 px) so no gap showed: where that overlap took a pixel row's centre the row was
        // dark twice, black lines across the card (the user, 2026-10-29, once it moved every frame).
        float x = (box[k].l + 1) / 2 * w, cw = (box[k].r - box[k].l) / 2 * w;     // from the button's left, and its width
        float t = box[k].row * rowH, tb = (box[k].row + box[k].rows) * rowH, ch = tb - t;
        if (fabsf(x - c->x) > 0.0002f || fabsf(cw - c->w) > 0.0002f || t != c->t || ch != c->h) {
            Game(RVA_SET_POINT, c->tex, { 0, (DWORD)r->frame, 0, F(x), F(-t), 1 });
            Game(RVA_SET_POINT, c->tex, { 6, (DWORD)r->frame, 0, F(x), F(-tb), 1 });
            Game(RVA_SET_WIDTH, c->tex, { F(cw) }), Game(RVA_SET_HEIGHT, c->tex, { F(ch) });
            c->x = x, c->w = cw, c->t = t, c->h = ch;
        }
        if (!c->shown)
            Game(RVA_REGION_SHOW, c->tex), c->shown = true;
    }
    for (int k = n; k < r->made; k++)
        if (r->cell[k].shown)
            Game(RVA_REGION_HIDE, r->cell[k].tex), r->cell[k].shown = false;
}
// a button's sweep for its time left of its full time (none: hidden; nothing made until it cools down)
static void SweepSet(BYTE *btn, float left, float total) {
    bool on = btn && left > 0 && total > 0;
    Sweep *r = nullptr;
    for (int i = 0; i < g_swN && !r; i++)
        if (g_sw[i].btn == btn)
            r = &g_sw[i];
    if (!on && !r)
        return;
    if (on && !r && !(r = SweepFor(btn)))
        return;
    float w, h;
    ButtonSize(btn, &w, &h);
    SweepDraw(r, on ? min(1.0f, left / total) : 0, w, h);
}
// The times are read 10 times a second (with the timers in the game); drawn only then, a sweep
// moved in tenth-second steps: a 0.5 s cooldown in 5 jumps (the user, 2026-10-29: "not smooth at
// all"). In between it's redrawn about every frame (SweepsTick, ~60 a second while one shows),
// with the time since the read taken off (game time runs as real time; the next read corrects
// it). The numbers stay at the reads.
static DWORD g_tmReadAt;            // when the times were last read (TimerFramesPass)
static bool g_swAny;                // a sweep showed at the last pass (a time left of a full time)
// our sweeps on the command card and inventory buttons cooling down (on), else all hidden;
// since: seconds since the times were read
static void SweepsPass(BYTE *ui, bool on, float since = 0) {
    if (g_swBad || g_framesBad)
        return;
    __try {
        BYTE *card = ui ? *(BYTE **)(ui + 0x3c8) : nullptr;
        int rows = card ? *(int *)(card + 0x124) : 0, cols = card ? *(int *)(card + 0x128) : 0;
        bool cardOk = rows > 0 && cols > 0 && rows <= 3 && cols <= 4;
        // every sweep hidden first unless its button is still counting (another unit selected: other buttons)
        for (int i = 0; i < g_swN; i++) {
            bool still = false;
            for (int s = 0; on && cardOk && s < 12 && !still; s++)
                still = s / 4 < rows && s % 4 < cols && GridButton(card, s / 4, s % 4) == g_sw[i].btn && g_shared->cdLeft[s] > 0;
            for (int s = 0; on && s < 6 && !still; s++)
                still = ItemButton(ui, s) == g_sw[i].btn && g_shared->itemLeft[s] > 0;
            if (!still)
                SweepSet(g_sw[i].btn, 0, 0);
        }
        g_swAny = false;
        if (!ui || !on)
            return;
        // the time left now: what was read, less the time since (a hair above 0 until the next read says it's over)
        auto now = [since](float left) { return left > 0 ? max(0.001f, left - since) : 0.0f; };
        for (int s = 0; cardOk && s < 12; s++)
            if (s / 4 < rows && s % 4 < cols)
                if (BYTE *b = CardButton(card, s)) {
                    SweepSet(b, now(g_shared->cdLeft[s]), g_shared->cdTotal[s]);
                    g_swAny |= g_shared->cdLeft[s] > 0 && g_shared->cdTotal[s] > 0;
                }
        for (int s = 0; s < 6; s++) {
            BYTE *b = ItemButton(ui, s);
            if (b && *(DWORD *)b == (DWORD)(g_base + RVA_COMMAND_BUTTON_VTABLE)) {
                SweepSet(b, now(g_shared->itemLeft[s]), g_shared->itemTotal[s]);
                g_swAny |= g_shared->itemLeft[s] > 0 && g_shared->itemTotal[s] > 0;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_swBad = true;
        Log("cooldown sweep: a frame call faulted: no more sweeps");
    }
}

// our sweep wanted and possible: the game's clock is only hidden then (ours refused: the game's stays)
static bool SweepWanted() {
    return (g_shared->itOn & 1) && (g_shared->cdSweep & CD_SWEEP) && !g_swBad && !g_framesBad;
}

// on the game thread
static void TimerFramesPass(BYTE *ui) {
    TimerStartWatch((g_shared->itOn & 2) || g_shared->dmOn);    // the map's timers: next to new buffs, and the spells they were started in
    bool sweep = SweepWanted();
    ClockHidePass(ui, sweep);
    if (!g_shared->itOn) {
        g_itReading = false;
        SweepsPass(ui, false);
        __try {
            for (TimerSlot &s : g_tCd)
                SlotHide(s);
            for (TimerSlot &s : g_tBuff)
                SlotHide(s);
            for (TimerSlot &s : g_tItem)
                SlotHide(s);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            FramesStop("timers in the game: hiding them faulted");
        }
        g_shared->itState = 0;
        return;
    }
    int fc = FramesCheck();
    if (fc != 1 || g_framesBad) {
        g_itReading = false;
        g_shared->itState = fc == 2 ? 2 : 3;
        return;
    }
    if (!ui) {
        g_itReading = false;
        g_shared->itState = 2;
        return;
    }
    g_itReading = true;
    ReadTimers(ui);
    g_tmReadAt = GetTickCount();
    __try {
        TimerFramesDraw(ui);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        FramesStop("timers in the game: a frame call faulted");
    }
    SweepsPass(ui, sweep);
    static bool logged;
    if (!logged && g_shared->frCount)
        logged = true, Log("timers in the game: drawing (%lu text frames)", g_shared->frCount);
    g_shared->itState = g_framesBad ? 3 : 1;
}

// on the game thread, between the reads: the sweeps a frame further on
static void SweepsTick() {
    if (!g_swAny || !g_itReading || !SweepWanted() || !g_getUi)
        return;
    BYTE *ui = (BYTE *)GameUi();
    DWORD since = GetTickCount() - g_tmReadAt;
    if (ui && since < 1000)
        SweepsPass(ui, true, since / 1000.0f);
}
// the worker's part: ask for it about every 16 ms while a sweep shows
static void QueueSweeps() {
    static DWORD at;
    DWORD now = GetTickCount();
    if (!g_swAny || now - at < 16 || !g_gameWnd || !g_sweepMsg)
        return;
    at = now;
    PostOnce(&g_sweepQueued, g_sweepMsg, "sweeps");
}

// -- health numbers and mana bars ------------------------------------------------------
// Per health bar (kind 5), from the bar update the game calls (the vtable
// entry wrapped above): its number just over it (a text frame placed at the
// bar's own spot each update, tied to no frame), and its mana bar just under
// it (WFE's 0.002 gap), filled and coloured like WFE's.
// shown: the health bar's own visibility, from [+0x94] when the entry is made (WFE's
// test), then from the game's hide / show calls only
struct BarExtra { BYTE *bar, *mana, *text; char last[32]; bool shown, manaShown, textShown; DWORD colour; float height; };   // last: the number shown; colour: its (0 not known); height: its font's (0 not known)
static const int BX_N = 2048;
static BarExtra g_bx[BX_N];         // open addressing on the bar's address
static int g_bxCount;
static BYTE *g_textPool[512];       // hidden number frames of this game UI, free to use
static int g_textPoolN;
static BYTE *g_textHide[BX_N];      // numbers of bars that went away: hidden on the next pass (one per entry at most)
static int g_textHideN;
static bool g_manaBad;              // a mana bar didn't check out: no more of them
static const float NUM_TEXT = 0.0085f, NUM_Y = 0.0008f, MANA_GAP = 0.002f;
// the numbers' font height: NUM_TEXT times hnSize (0.75-2, layout 53; else 1)
static float NumTextHeight() {
    float k = g_shared->hnSize;
    return NUM_TEXT * (k >= 0.75f && k <= 2 ? k : 1);
}
static const DWORD MANA_COLOUR = 0xFF2060FF;

typedef DWORD(__fastcall *BarFn)(void *, int);
typedef DWORD(__fastcall *BarDtorFn)(void *, int, int);
static BarFn g_gameBarHide, g_gameBarShow;      // the game's own: set once, never cleared
static BarDtorFn g_gameBarDtor;

static DWORD BxHome(const BYTE *bar) { return ((DWORD)bar >> 3) * 2654435761u >> 21; }   // 11 bits
static BarExtra *BxFind(BYTE *bar, bool add) {
    for (DWORD i = BxHome(bar), k = 0; k < (DWORD)BX_N; k++, i = (i + 1) & (BX_N - 1)) {
        if (g_bx[i].bar == bar)
            return &g_bx[i];
        if (!g_bx[i].bar) {
            if (!add || g_bxCount >= BX_N * 3 / 4)
                return nullptr;
            ZeroMemory(&g_bx[i], sizeof(BarExtra));
            g_bx[i].bar = bar;
            g_bxCount++;
            return &g_bx[i];
        }
    }
    return nullptr;
}
static void BxRemove(BarExtra *e) {
    DWORD i = (DWORD)(e - g_bx), j = i;
    ZeroMemory(e, sizeof(BarExtra));
    g_bxCount--;
    for (;;) {                                      // shift back what probed past the hole
        j = (j + 1) & (BX_N - 1);
        if (!g_bx[j].bar)
            return;
        DWORD k = BxHome(g_bx[j].bar);
        if (i <= j ? (k <= i || k > j) : (k <= i && k > j)) {
            g_bx[i] = g_bx[j];
            ZeroMemory(&g_bx[j], sizeof(BarExtra));
            i = j;
        }
    }
}

// a unit's state value now and its maximum (HP: +0x98 / +0xa0, mana: +0xb8 / +0xc0), as WFE's 0x10044440
static bool UnitStat(BYTE *unit, DWORD state, DWORD maxHandle, float *cur, float *max, BYTE **maxObj = nullptr) {
    float c = 0;
    ((HpFn)(g_base + RVA_UNIT_HP))(unit + state, 0, &c);
    DWORD *pair = (DWORD *)(unit + maxHandle);
    BYTE *mx = pair[0] != 0xFFFFFFFF && pair[1] != 0xFFFFFFFF ? (BYTE *)((LookupFn)(g_base + RVA_HANDLE_LOOKUP))(pair[0], pair[1]) : nullptr;
    *cur = c, *max = mx ? *(float *)(mx + 0x84) : 0;
    if (maxObj)
        *maxObj = mx;
    return *max > 0 && c == c;
}

static void ManaDestroy(BYTE *m) {
    __try {
        g_gameBarDtor(m, 0, 0);                     // destroy only (WFE calls it on its inner bar too)
        g_smemFree(m, "TWC mana bar", __LINE__, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("mana bars: destroying one faulted");
        g_manaBad = true;
    }
    g_shared->mbCount--;
}

static float ManaHeight(float h) {
    float k = g_shared->mbHeight;
    return h * (k >= 0.25f && k <= 2 ? k : 0.75f);
}
static float ManaWidth(float w) {
    float k = g_shared->mbWidth;
    w *= k >= 0.25f && k <= 2 ? k : 1;
    // in the game's bar work, with RenderEdge's hook on it: the health bar gets narrowed by
    // 0.75 * W/H after this, so the mana bar is now (OtherBarWidth)
    float r = g_barFresh && OtherBarWidth() ? WideK() : 0;
    return r > 0.25f && r < 4 ? w / r : w;
}

// a mana bar for a health bar, as WFE's 0x10078400 makes its inner one (0 = refused / failed)
static BYTE *NewManaBar(BYTE *bar) {
    void *mem = g_smemAlloc(BAR_SIZE, "TWC mana bar", __LINE__, 0);
    if (!mem)
        return nullptr;
    BYTE *m = (BYTE *)Game(RVA_BAR_CTOR, mem, { 0, *(DWORD *)(bar + BAR_UNIT), 0 });
    if (m != mem || *(DWORD *)m != (DWORD)(g_base + RVA_STATBAR_VTABLE) || *(DWORD *)(m + BAR_KIND) != 0) {
        Log("mana bars: the new bar %p (memory %p) has vtable %08lX, kind %lu, not +%06lX, 0: no more mana bars", m, mem,
            m == mem ? *(DWORD *)m : 0, m == mem ? *(DWORD *)(m + BAR_KIND) : 0, RVA_STATBAR_VTABLE);
        g_manaBad = true;                           // left as it is: it may be half made
        return nullptr;
    }
    *(DWORD *)(m + BAR_UNIT) = *(DWORD *)(bar + BAR_UNIT);
    *(float *)(m + BAR_WIDTH) = ManaWidth(*(float *)(bar + BAR_WIDTH));
    Game(RVA_LAYOUT_REFRESH, m, { 0 });
    *(float *)(m + BAR_HEIGHT) = ManaHeight(*(float *)(bar + BAR_HEIGHT));
    Game(RVA_LAYOUT_REFRESH, m, { 0 });
    Game(RVA_BAR_LEVEL, m, { *(DWORD *)(bar + BAR_LEVEL_ARG) });
    g_gameBarHide(m, 0);
    if (!g_shared->mbCount++)
        Log("mana bars: the first one %p checks out (for the bar %p)", m, bar);
    return m;
}

// after the health bar's update: the mana bar's own update, size, place, fill and colour
static void ManaUpdate(BarExtra *e, BYTE *unit, float cur, float max, bool shown) {
    BYTE *bar = e->bar, *m = e->mana;
    g_gameBarUpdate(m, 0, unit);
    float h = *(float *)(bar + BAR_HEIGHT), w = ManaWidth(*(float *)(bar + BAR_WIDTH)), mh = ManaHeight(h);
    if (*(float *)(m + BAR_WIDTH) != w || *(float *)(m + BAR_HEIGHT) != mh) {
        *(float *)(m + BAR_WIDTH) = w, *(float *)(m + BAR_HEIGHT) = mh;
        Game(RVA_LAYOUT_REFRESH, m, { 0 });
    }
    BYTE *pos = *(BYTE **)(bar + BAR_POS);
    if (pos)
        Game(RVA_SET_ABS_POINT, m, { PT_TOP, F(*(float *)(pos + 4)), F(*(float *)(pos + 8) - (h + MANA_GAP)), 1 });
    *(int *)(m + BAR_CUR) = (int)cur, *(int *)(m + BAR_MAX) = (int)max;
    Virt(m, BAR_RATIO, { F(cur / max) });
    if (*(BYTE **)(m + BAR_TEXT))
        Game(RVA_REGION_HIDE, *(BYTE **)(m + BAR_TEXT));
    BYTE *fill = *(BYTE **)(m + BAR_FILL);
    if (fill && IsGameCode(*(BYTE **)(*(BYTE **)fill + 0x24))) {
        DWORD c = g_shared->mbColour ? g_shared->mbColour : MANA_COLOUR;
        fill[0x68] = (BYTE)(c >> 24), fill[0x69] = (BYTE)c, fill[0x6a] = (BYTE)(c >> 8), fill[0x6b] = (BYTE)(c >> 16);
        Virt(fill, 0x24);
    }
    if (shown != e->manaShown)
        (shown ? g_gameBarShow : g_gameBarHide)(m, 0), e->manaShown = shown;
}

// 13000 -> 13k, 1599 -> 1.5k, 2340000 -> 2.3M: cut, never rounded up (a decimal under 10 of the unit)
static void ShortNumber(int c, char *b, size_t n) {
    static const struct { int unit; char sfx; } U[] = { { 1000000000, 'B' }, { 1000000, 'M' }, { 1000, 'k' } };
    for (auto &u : U)
        if (c >= u.unit) {
            int whole = c / u.unit, tenth = c % u.unit / (u.unit / 10);
            if (whole < 10 && tenth)
                sprintf_s(b, n, "%d.%d%c", whole, tenth, u.sfx);
            else
                sprintf_s(b, n, "%d%c", whole, u.sfx);
            return;
        }
    sprintf_s(b, n, "%d", c);
}
static void NumberText(int mode, float cur, float max, char *b, size_t n) {
    int c = (int)ceilf(cur);
    if (mode == 3)
        ShortNumber(c, b, n);
    else if (mode == 2)
        sprintf_s(b, n, "%d%%", (int)ceilf(cur * 100 / max));
    else if (mode == 1)
        sprintf_s(b, n, "%d / %d", c, (int)max);
    else
        sprintf_s(b, n, "%d", c);
}

// whose bars get a number (hnWho: 1 yours, 2 allies, 4 enemies, 8 neutral; 0 or not known: all)
static bool NumberWanted(BYTE *unit) {
    DWORD who = g_shared->hnWho;
    int k = who ? OwnerClass(unit) : -1;
    static const DWORD BIT[5] = { 1, 2, 4, 8, 8 };
    return k < 0 || (who & BIT[k]) != 0;
}
// a number's colour: white, by health, its bar's (the bar colours' own, or the owner's player colour), or one of its own
static DWORD NumberColour(BYTE *unit, float cur, float max) {
    DWORD c = 0;
    switch (g_shared->hnColour) {
    case 1: c = max > 0 ? HealthColour(cur / max) : 0; break;
    case 2: c = BarColour(unit); break;
    case 3: c = g_shared->hnCustom ? 0xFF000000 | g_shared->hnCustom : 0; break;
    }
    return c ? c : 0xFFFFFFFF;
}
static void NumberUpdate(BarExtra *e, BYTE *ui, BYTE *unit, float cur, float max, bool shown) {
    if (!e->text) {
        bool fresh = !g_textPoolN;
        e->text = g_textPoolN ? g_textPool[--g_textPoolN] : NewText(ui, 0, NumTextHeight(), 0xFFFFFFFF);
        if (!e->text)
            return;
        e->last[0] = 0, e->textShown = false, e->colour = fresh ? 0xFFFFFFFF : 0;     // (a pooled one: whatever it last had)
        e->height = fresh ? NumTextHeight() : 0;
        if (!g_shared->hnCount++) {
            static int logs;
            if (logs++ < 3)
                Log("health numbers: the first one %p (for the bar %p)", e->text, e->bar);
        }
    }
    float h = NumTextHeight();
    if (e->height != h) {                   // another size (hnSize), or a pooled frame of a size not known
        Game(RVA_SET_FONT, e->text, { (DWORD)FontPath(), F(h), 0 });
        e->height = h, e->last[0] = 0;      // its text set again: laid out at the new size
        static int logs;
        if (logs++ < 2)
            Log("health numbers: font height %.4f (x%.2f)", h, h / NUM_TEXT);
    }
    char t[sizeof(e->last)];
    NumberText(g_shared->hnMode <= 3 ? (int)g_shared->hnMode : 0, cur, max, t, sizeof(t));
    if (strcmp(t, e->last)) {
        TextSet(e->text, t);
        strcpy_s(e->last, t);
    }
    DWORD c = NumberColour(unit, cur, max);
    if (c != e->colour)
        TextColour(e->text, c), e->colour = c;
    BYTE *pos = *(BYTE **)(e->bar + BAR_POS);
    if (pos)
        TextAt(e->text, PT_BOTTOM, *(float *)(pos + 4), *(float *)(pos + 8) + NUM_Y);
    if (shown != e->textShown)
        TextShow(e->text, shown), e->textShown = shown;
}

static void NumberDrop(BarExtra *e) {
    if (!e->text)
        return;
    if (e->textShown)
        TextShow(e->text, false);
    if (g_textPoolN < 512)
        g_textPool[g_textPoolN++] = e->text;
    e->text = nullptr;
    g_shared->hnCount--;
}

// in the game's bar update, on the game thread
static void BarExtras(BYTE *bar, BYTE *unit) {
    static int faults;
    __try {
        if (*(DWORD *)(bar + BAR_KIND) != 5)
            return;
        bool hn = g_shared->hnOn && !g_framesBad, mb = g_shared->mbOn && !g_manaBad;
        int before = g_bxCount;
        BarExtra *e = BxFind(bar, hn || mb);
        if (!e)
            return;
        if (g_bxCount != before)                    // just added
            e->shown = *(DWORD *)(bar + BAR_SHOWN) != 0;
        if (!unit)
            unit = *(BYTE **)(bar + BAR_UNIT);
        bool shown = e->shown;
        float cur, max;
        if (mb && unit && UnitStat(unit, UNIT_MANA, UNIT_MAXMANA_HANDLE, &cur, &max)) {
            if (!e->mana)
                e->mana = NewManaBar(bar), e->manaShown = false;
            if (e->mana)
                ManaUpdate(e, unit, cur, max, shown);
        } else if (e->mana) {
            ManaDestroy(e->mana);
            e->mana = nullptr;
        }
        BYTE *ui = hn ? (BYTE *)GameUi() : nullptr;
        bool want = hn && unit && NumberWanted(unit);
        if (want && ui && ui == g_framesUi && UnitStat(unit, UNIT_HP, UNIT_MAXHP_HANDLE, &cur, &max)) {
            NumberUpdate(e, ui, unit, cur, max, shown);
            if (*(BYTE **)(bar + BAR_TEXT))             // the bar's own text, a dark copy beside ours: hidden as WFE does (0x100796a1)
                Game(RVA_REGION_HIDE, *(BYTE **)(bar + BAR_TEXT));
        }
        else if (e->text && (!want || ui == g_framesUi))
            NumberDrop(e);
        if (!e->mana && !e->text)
            BxRemove(e);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (faults++ < 3)
            Log("health numbers / mana bars: a bar's update faulted");
        if (faults >= 3)
            g_manaBad = true, FramesStop("health numbers / mana bars faulted 3 times");
    }
}

// the hide / show / dtor entries: the game's own first (the dtor's last), then the bar's extras
static DWORD __fastcall BarHideHook(void *bar, int edx) {
    DWORD r = g_gameBarHide(bar, edx);
    BarExtra *e = g_bxCount ? BxFind((BYTE *)bar, false) : nullptr;
    if (e)
        __try {
            e->shown = false;
            if (e->mana && e->manaShown)
                g_gameBarHide(e->mana, 0), e->manaShown = false;
            if (e->text && e->textShown)
                TextShow(e->text, false), e->textShown = false;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    return r;
}
static DWORD __fastcall BarShowHook(void *bar, int edx) {
    DWORD r = g_gameBarShow(bar, edx);
    BarExtra *e = g_bxCount ? BxFind((BYTE *)bar, false) : nullptr;
    if (e)
        __try {
            e->shown = true;
            if (e->mana && !e->manaShown)
                g_gameBarShow(e->mana, 0), e->manaShown = true;
            if (e->text && !e->textShown)
                TextShow(e->text, true), e->textShown = true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    return r;
}
static DWORD __fastcall BarDtorHook(void *bar, int edx, int flags) {
    BarExtra *e = g_bxCount ? BxFind((BYTE *)bar, false) : nullptr;
    if (e) {
        if (e->mana)
            ManaDestroy(e->mana);
        if (e->text) {                              // the game UI may be going too: hidden on the next pass, if it's still there
            if (g_textHideN < BX_N)
                g_textHide[g_textHideN++] = e->text;
            g_shared->hnCount--;
        }
        BxRemove(e);
    } else if (g_shared->mbCount) {
        // one of the mana bars, destroyed by the game itself (if its constructor
        // put it in a list of the game's): forget it, so it isn't destroyed twice
        __try {
            if (*(DWORD *)((BYTE *)bar + BAR_KIND) == 0)
                for (BarExtra &x : g_bx)
                    if (x.bar && x.mana == bar) {
                        x.mana = nullptr;
                        g_shared->mbCount--;
                        static int logs;
                        if (logs++ < 3)
                            Log("mana bars: the game destroyed the mana bar %p itself (its health bar %p stays)", bar, x.bar);
                        break;
                    }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    return g_gameBarDtor(bar, edx, flags);
}

// the three entries: ours (on) or the game's again (off, where they're still ours)
static bool SwapBarExtras(bool on) {
    if (on == g_extrasHooked)
        return true;
    DWORD *vt = (DWORD *)(g_base + RVA_STATBAR_VTABLE);
    DWORD *slots[3] = { vt + BAR_HIDE / 4, vt + BAR_SHOW / 4, vt + BAR_DTOR / 4 };
    DWORD hooks[3] = { (DWORD)BarHideHook, (DWORD)BarShowHook, (DWORD)BarDtorHook };
    if (on && !g_gameBarDtor) {
        for (int i = 0; i < 3; i++)
            if (!IsGameCode((BYTE *)*slots[i])) {
                Log("health numbers / mana bars: refused, the bar's entry +%lX (%08lX) isn't game code", (DWORD)((BYTE *)slots[i] - (BYTE *)vt), *slots[i]);
                return false;
            }
        g_gameBarHide = (BarFn)*slots[0], g_gameBarShow = (BarFn)*slots[1], g_gameBarDtor = (BarDtorFn)*slots[2];
    }
    DWORD orig[3] = { (DWORD)g_gameBarHide, (DWORD)g_gameBarShow, (DWORD)g_gameBarDtor };
    DWORD old;
    if (!VirtualProtect(vt, BAR_SHOW + 4, PAGE_READWRITE, &old))
        return false;
    for (int i = 0; i < 3; i++)
        if (on || *slots[i] == hooks[i])
            InterlockedExchange((volatile LONG *)slots[i], (LONG)(on ? hooks[i] : orig[i]));
        else
            Log("health numbers / mana bars: the bar's entry +%lX was changed by someone else: left as it is", (DWORD)((BYTE *)slots[i] - (BYTE *)vt));
    VirtualProtect(vt, BAR_SHOW + 4, old, &old);
    g_extrasHooked = on;
    Log(on ? "health numbers / mana bars: the bar's hide, show and dtor are wrapped" : "health numbers / mana bars: the bar's hide, show and dtor are the game's again");
    return true;
}

// on the game thread: switch on and off, numbers left over from bars that went away, and the states
static void ExtrasPass(BYTE *ui) {
    bool hn = g_shared->hnOn != 0, mb = g_shared->mbOn != 0;
    int fc = hn || mb ? FramesCheck() : 1;
    if ((hn || mb) && !g_extrasHooked && fc == 1 && g_barHooked && !g_framesBad)
        SwapBarExtras(true);
    __try {
        for (int i = 0; i < g_textHideN; i++)
            if (ui && ui == g_framesUi) {
                TextShow(g_textHide[i], false);
                if (g_textPoolN < 512)
                    g_textPool[g_textPoolN++] = g_textHide[i];
            }
        g_textHideN = 0;
        if (!hn || !mb || g_framesBad || g_manaBad) {           // turned off: take them away (the bar update does it for bars it sees)
            for (int i = 0; i < BX_N; i++) {
                BarExtra *e = &g_bx[i];
                if (!e->bar)
                    continue;
                if (e->mana && (!mb || g_manaBad))
                    ManaDestroy(e->mana), e->mana = nullptr;
                if (e->text && (!hn || g_framesBad) && ui == g_framesUi)
                    NumberDrop(e);
            }
            for (int i = 0; i < BX_N; i++)                      // then the empty ones
                while (g_bx[i].bar && !g_bx[i].mana && !g_bx[i].text)
                    BxRemove(&g_bx[i]);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        FramesStop("health numbers / mana bars: cleaning up faulted");
    }
    if (!hn && !mb && g_extrasHooked && !g_bxCount)
        SwapBarExtras(false);
    InterlockedExchange(&g_extrasWant, (hn || mb || g_bxCount) && fc == 1 ? 1 : 0);
    bool hooksBad = g_shared->hcState == 2 || fc == 3;     // the bar update couldn't be wrapped, or a check failed
    g_shared->hnState = !hn ? 0 : hooksBad || g_framesBad ? 3 : g_extrasHooked && ui ? 1 : 2;
    g_shared->mbState = !mb ? 0 : hooksBad || g_manaBad ? 3 : g_extrasHooked && ui ? 1 : 2;
}

// another game UI (or none): its text frames are gone with the last one. A
// new game UI: any bar still listed is from the last game (its bars are gone
// by now, even if their dtor never came through ours), so forgotten too
static void FramesForget(BYTE *newUi) {
    ZeroMemory(g_tCd, sizeof(g_tCd));
    ZeroMemory(g_tBuff, sizeof(g_tBuff));
    ZeroMemory(g_tItem, sizeof(g_tItem));
    g_clockN = 0, g_swN = 0;    // the clocks hidden and our sweeps went with the game UI
    g_textPoolN = g_textHideN = 0;
    for (BarExtra &e : g_bx)
        if (e.bar && e.text)
            e.text = nullptr, g_shared->hnCount--;
    if (newUi && g_bxCount) {
        Log("frames: %d bars from the last game were still listed (%lu mana bars): forgotten, not touched", g_bxCount, g_shared->mbCount);
        ZeroMemory(g_bx, sizeof(g_bx));
        g_bxCount = 0, g_shared->mbCount = 0, g_shared->hnCount = 0;
    }
    g_shared->frCount = 0;
}

static void HoverPass(BYTE *ui);
static void FramesPass() {
    if (!g_getUi)
        return;
    BYTE *ui = (BYTE *)GameUi();
    if (ui != g_framesUi) {
        if (g_framesUi)
            Log("frames: the game UI changed (%p -> %p): its frames are the game's to free", g_framesUi, ui);
        FramesForget(ui);
        g_framesUi = ui;
    }
    TimerFramesPass(ui);
    ExtrasPass(ui);
    if (g_shared->pingOn)
        HoverPass(ui);
}

// while any is on, and from then on (a pass also hides and cleans up after them)
static bool FramesWork() {
    static bool used;
    used |= g_shared->itOn || g_shared->hnOn || g_shared->mbOn || g_shared->pingOn;
    return used;
}

// the worker's part: a pass 10 times a second
static void QueueFrames() {
    static DWORD at;
    DWORD now = GetTickCount();
    if (!g_getUi || now - at < 100 || !FramesWork())
        return;
    at = now;
    if (Subclass())
        PostOnce(&g_framesQueued, g_framesMsg, "frames");
}

// -- the portrait's HP / mana lines with regen ------------------------------------------
// WFE (study_portrait.md) detours the portrait update +0x40d0e0 and draws
// frames of its own over the game's lines. Here the update is wrapped through
// its CPortraitButton vtable entry (found at run time), and right after the
// game's own update its two lines (CSimpleFontStrings) get the full text:
// "cur / max", the regen in green (red when losing), and the percent if asked.
// Off: the entry is the game's again, and the game's next update writes its
// own text back. Nothing new is made, so no Storm.dll is needed.
// 1.28f doesn't have it in that vtable (the first in-game report): then the
// game UI's own portrait's vtable is searched, and failing that, the update's
// direct callers (call / jmp rel32 to it in the game's code, at most 8) are
// pointed at the hook instead, on the game thread, and put back when off.
static const DWORD RVA_PORTRAIT_VTABLE = 0xab05b4;     // CPortraitButton (WFE's [0x1013a48c])
static const DWORD RVA_PORTRAIT_VTABLE2 = 0xab06dc;    // its second one ([0x1013a490]): another base, another this (logged only)
static const DWORD UI_PORTRAIT = 0x3f4;                // the game UI's portrait (also self-cast's)
static const DWORD RVA_PORTRAIT_UPDATE = 0x40d0e0;     // its update, __fastcall(portrait, 0) ([0x1013a4a4])
static const DWORD RVA_FONTSTRING_VTABLE = 0xa7d178;   // CSimpleFontString ([0x1013aa0c])
static const DWORD RVA_FONTSTRING_SET = 0x143430;      // __fastcall(string, 0, const char *) ([0x1013aa28])
static const DWORD PORTRAIT_UNIT = 0x238, PORTRAIT_HP = 0x240, PORTRAIT_MP = 0x244, STAT_REGEN = 0x7c;

typedef DWORD(__fastcall *PortraitFn)(void *, int);
static PortraitFn g_gamePortrait;       // the game's own update: set once, never cleared
static DWORD *g_portraitSlot;           // its vtable entry (0 = not found yet)
static bool g_portraitHooked;
static volatile LONG g_portraitCalls;

// one line: "250 / 500 +1.3" (+ " (50%)"), regen and percent as asked; regen NAN: the game's own "250 / 500"
static void StatLine(float cur, float max, float regen, bool pct, char *b, size_t n) {
    int o = sprintf_s(b, n, "%d / %d", (int)ceilf(cur), (int)max);
    if (regen == regen && fabsf(regen) >= 0.05f && regen < 1e5f && regen > -1e5f)
        o += sprintf_s(b + o, n - o, " |cFF%s%+.1f|r", regen > 0 ? "40E040" : "E04040", regen);
    if (pct)
        sprintf_s(b + o, n - o, " (%d%%)", (int)ceilf(cur * 100 / max));
}

static void PortraitLine(BYTE *p, DWORD off, BYTE *unit, DWORD state, DWORD maxHandle, bool plain = false) {
    BYTE *fs = *(BYTE **)(p + off);
    if (!fs || *(DWORD *)fs != (DWORD)(g_base + RVA_FONTSTRING_VTABLE))
        return;
    float cur, max;
    BYTE *mx;
    if (!UnitStat(unit, state, maxHandle, &cur, &max, &mx))
        return;
    char t[96];
    StatLine(cur, max, plain ? NAN : mx ? *(float *)(mx + STAT_REGEN) : 0, !plain && (g_shared->prMode & 1) != 0, t, sizeof(t));
    Game(RVA_FONTSTRING_SET, fs, { (DWORD)t });
}

static bool g_portraitBad;              // writing a line faulted 3 times: no more (the companion can't turn it back on)
static bool g_ptOn;                     // the widescreen UI's portrait text is on (UlPortraitText): it needs the update wrapped too
static void PortraitTextUpdate(BYTE *p);
static volatile bool g_prPutBack;       // regen just went off: the next update writes the plain lines, then it's unwrapped
static bool PortraitWanted() { return g_shared->prOn || g_ptOn || g_prPutBack; }

static DWORD __fastcall PortraitHook(void *portrait, int edx) {
    DWORD r = g_gamePortrait(portrait, edx);
    if (PortraitWanted() && !g_portraitBad) {
        static int faults;
        __try {
            BYTE *p = (BYTE *)portrait, *unit = *(BYTE **)(p + PORTRAIT_UNIT);
            if (unit && g_shared->prOn) {
                PortraitLine(p, PORTRAIT_HP, unit, UNIT_HP, UNIT_MAXHP_HANDLE);
                PortraitLine(p, PORTRAIT_MP, unit, UNIT_MANA, UNIT_MAXMANA_HANDLE);
            } else if (g_prPutBack) {
                // regen just went off: the game writes a line only when its value changes, so
                // the regen would stay until then; the plain "cur / max" now, then unwrapped
                if (unit)
                    PortraitLine(p, PORTRAIT_HP, unit, UNIT_HP, UNIT_MAXHP_HANDLE, true), PortraitLine(p, PORTRAIT_MP, unit, UNIT_MANA, UNIT_MAXMANA_HANDLE, true);
                g_prPutBack = false;
            }
            PortraitTextUpdate(p);
            if (InterlockedIncrement(&g_portraitCalls) == 1)
                Log("portrait: the first update wrapped (portrait %p, unit %p, lines +%lX %08lX / +%lX %08lX)", p, unit,
                    PORTRAIT_HP, *(DWORD *)(p + PORTRAIT_HP), PORTRAIT_MP, *(DWORD *)(p + PORTRAIT_MP));
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            if (faults++ < 3)
                Log("portrait: writing a line faulted");
            if (faults >= 3)
                g_portraitBad = true, g_shared->prState = 3, Log("portrait: stopping");
        }
    }
    return r;
}

static bool WriteCode(BYTE *p, const BYTE *b, int n) {
    DWORD old;
    if (!VirtualProtect(p, n, PAGE_EXECUTE_READWRITE, &old))
        return false;
    memcpy(p, b, n);
    VirtualProtect(p, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, n);
    return true;
}

static bool SwapPortrait(bool on) {
    if (on == g_portraitHooked)
        return true;
    DWORD want = on ? (DWORD)PortraitHook : (DWORD)g_gamePortrait, old;
    if (!on && *g_portraitSlot != (DWORD)PortraitHook) {
        Log("portrait: the update entry was changed by someone else: left as it is");
        g_portraitHooked = false;
        return false;
    }
    if (!VirtualProtect(g_portraitSlot, 4, PAGE_READWRITE, &old))
        return false;
    InterlockedExchange((volatile LONG *)g_portraitSlot, (LONG)want);
    VirtualProtect(g_portraitSlot, 4, old, &old);
    g_portraitHooked = on;
    Log(on ? "portrait: on (its update +%06lX is wrapped)" : "portrait: off (the update is the game's again)", RVA_PORTRAIT_UPDATE);
    return true;
}

// -- its direct callers
static BYTE *g_prSite[8];
static int g_prSites;                   // > 0: the update is wrapped at these call sites (no vtable entry)
static bool g_prSitesBad;

static const BYTE *SiteTarget(const BYTE *site) { return site + 5 + *(const LONG *)(site + 1); }

// the call / jmp rel32 in the game's code that go to fn: their count, the first `most` in out
static int FindCallSites(const BYTE *fn, BYTE **out, int most) {
    int n = 0;
    for (DWORD pg = 0; pg + 5 <= g_imageSize; pg += 0x1000) {
        BYTE *p = g_base + pg;
        if (!PageIs(p, EXEC))
            continue;
        DWORD end = g_imageSize - pg < 0x1000 ? g_imageSize - pg : 0x1000;
        if (!(end == 0x1000 && pg + 0x1000 < g_imageSize && PageIs(p + 0x1000, EXEC)))
            end -= 4;                       // the rel32 mustn't run off the code
        for (DWORD i = 0; i < end; i++)
            if ((p[i] == 0xE8 || p[i] == 0xE9) && SiteTarget(p + i) == fn) {
                if (n < most)
                    out[n] = p + i;
                n++;
            }
    }
    return n;
}

// on the game thread (and on unload): every site to the hook, or back
static bool PointSites(bool on) {
    const BYTE *from = on ? (BYTE *)g_gamePortrait : (BYTE *)PortraitHook, *to = on ? (BYTE *)PortraitHook : (BYTE *)g_gamePortrait;
    for (int i = 0; i < g_prSites; i++)
        if (SiteTarget(g_prSite[i]) != from && SiteTarget(g_prSite[i]) != to) {
            Log("portrait: the call at +%06lX was changed by someone else: stopping", (DWORD)(g_prSite[i] - g_base));
            return false;
        }
    for (int i = 0; i < g_prSites; i++) {
        LONG rel = (LONG)(to - (g_prSite[i] + 5));
        if (SiteTarget(g_prSite[i]) != to && !WriteCode(g_prSite[i] + 1, (const BYTE *)&rel, 4)) {
            Log("portrait: writing the call at +%06lX failed", (DWORD)(g_prSite[i] - g_base));
            return false;
        }
    }
    g_portraitHooked = on;
    if (on)
        Log("portrait: on (its update +%06lX is wrapped at %d call sites)", RVA_PORTRAIT_UPDATE, g_prSites);
    else
        Log("portrait: off (its %d call sites go to the game's update again)", g_prSites);
    return true;
}
static void PortraitSitesPass() {
    bool on = PortraitWanted() && !g_portraitBad;
    if (g_prSites && !g_prSitesBad && on != g_portraitHooked && !PointSites(on))
        g_prSitesBad = true, g_shared->prState = 3;
}

// the update's entry in a vtable's first 128
static DWORD *FindEntry(DWORD *vt, DWORD fn) {
    for (int i = 0; i < 128 && PageIs(vt + i, READ); i++)
        if (vt[i] == fn)
            return vt + i;
    return nullptr;
}

// where to wrap the update: true = a vtable entry or call sites found, false = refused (logged)
static bool FindPortrait() {
    DWORD *vt = (DWORD *)(g_base + RVA_PORTRAIT_VTABLE), fn = (DWORD)(g_base + RVA_PORTRAIT_UPDATE);
    bool ok = PageIs(vt, READ) && !PageIs(vt, EXEC) && FnStart(RVA_PORTRAIT_UPDATE) && FnStart(RVA_FONTSTRING_SET)
        && FnStart(RVA_UNIT_HP) && FnStart(RVA_HANDLE_LOOKUP) && PageIs(g_base + RVA_FONTSTRING_VTABLE, READ) && !PageIs(g_base + RVA_FONTSTRING_VTABLE, EXEC);
    if (!ok) {
        Log("portrait: refused (its functions or vtables aren't where 1.28f has them)");
        return false;
    }
    g_gamePortrait = (PortraitFn)fn;
    if ((g_portraitSlot = FindEntry(vt, fn)) != nullptr) {
        Log("portrait: the update +%06lX is vtable +%06lX entry +%X", RVA_PORTRAIT_UPDATE, RVA_PORTRAIT_VTABLE, (DWORD)((BYTE *)g_portraitSlot - (BYTE *)vt));
        return true;
    }
    Log("portrait: the update +%06lX isn't in the first 128 entries of vtable +%06lX", RVA_PORTRAIT_UPDATE, RVA_PORTRAIT_VTABLE);
    DWORD *vt2 = (DWORD *)(g_base + RVA_PORTRAIT_VTABLE2), *e;
    if (PageIs(vt2, READ) && !PageIs(vt2, EXEC) && (e = FindEntry(vt2, fn)) != nullptr)
        Log("  it's entry +%X of the second vtable +%06lX (not used: that one passes another this)", (DWORD)((BYTE *)e - (BYTE *)vt2), RVA_PORTRAIT_VTABLE2);
    // the game UI's own portrait may be of a class of its own
    BYTE *pb = g_ui ? UiFrame(g_ui, UI_PORTRAIT) : nullptr;
    if (pb) {
        DWORD pv = *(DWORD *)pb;
        char rtti[96];
        RttiName(pv, g_imageSize, rtti, sizeof(rtti));
        Log("  the game UI's portrait %p: vtable +%06lX, RTTI %s", pb, pv - (DWORD)g_base, rtti[0] ? rtti : "(none)");
        if (pv != (DWORD)vt && strstr(rtti, "Portrait") && (g_portraitSlot = FindEntry((DWORD *)pv, fn)) != nullptr) {
            Log("portrait: the update +%06lX is vtable +%06lX entry +%X", RVA_PORTRAIT_UPDATE, pv - (DWORD)g_base, (DWORD)((BYTE *)g_portraitSlot - (BYTE *)pv));
            return true;
        }
    }
    int n = FindCallSites((const BYTE *)fn, g_prSite, 8);
    for (int i = 0; i < n && i < 8; i++)
        Log("  called directly at +%06lX (%s)", (DWORD)(g_prSite[i] - g_base), g_prSite[i][0] == 0xE8 ? "call" : "jmp");
    if (n < 1 || n > 8) {
        Log("portrait: refused, %d direct calls to the update (1 to 8 are wrapped)", n);
        return false;
    }
    g_prSites = n;
    Log("portrait: the update will be wrapped at its %d call sites (on the game thread)", n);
    return true;
}

// the worker's part: find where to wrap it once (in a game), then follow the switch
static void FollowPortrait() {
    static bool refused, wasOn;
    if (!g_getUi || refused)
        return;
    bool pr = g_shared->prOn != 0;
    if (wasOn && !pr && g_portraitHooked && !g_portraitBad)
        g_prPutBack = true;             // one more update, with the plain lines
    wasOn = pr;
    bool on = PortraitWanted();
    if (on && !g_portraitSlot && !g_prSites) {
        if (!g_ui) {
            g_shared->prState = 2;              // waits for a game: the game UI's portrait is one place to look
            return;
        }
        if (!FindPortrait()) {
            refused = true, g_shared->prState = 3;
            return;
        }
    }
    if (g_prSites) {
        if ((on && !g_portraitBad) != g_portraitHooked && Subclass())
            PostOnce(&g_prQueued, g_prMsg, "portrait");
        if (g_prSitesBad)
            refused = true, g_shared->prState = 3;
    } else if (g_portraitSlot) {
        if (on != g_portraitHooked && !SwapPortrait(on))
            refused = true, g_shared->prState = 3;
        if (g_portraitBad && g_portraitHooked)
            SwapPortrait(false);
    }
    if (g_portraitBad && !g_portraitHooked)
        refused = true, g_shared->prState = 3;
    else if (g_shared->prState != 3)
        g_shared->prState = !g_shared->prOn ? 0 : g_ui ? 1 : 2;
}

// -- allies' abilities on the command card (WFE's [UPGRADEDUI] ISALLYABILITYBAR) ----------
// WFE (study_cd2.md; read by hand: 0x10095f30, 0x100960a0, its installer 0x100320e0) has
// the game show allied units' abilities on the command card the way observers see them;
// the cooldowns are then drawn on them as on yours. Two places, checked in the 1.28f
// Game.dll:
//  +0x6bffd0 "the local player sees every unit's commands" (no stack arguments, ret 0; the
//  game's ignores ecx, its 24 callers all pass the unit there, e.g. +0x39ea4e, +0x3a0554):
//  its first 7 bytes (push esi; mov esi, [+0xd305e0]) go to a copy that jumps back, and the
//  start to AllySeesHook: the game's answer, or true for your and allies' units;
//  +0x3e4060 the per-ability display callback (fastcall(unit, ability), ret 0; its only
//  reference is the push at +0x3fae1a, given to the enumerator +0x2c2250): it updates an
//  ability's display (+0x6b2700, ret 4) only for units the local player controls
//  (+0x6a2d90 with ecx = the unit, +0x3e4081: +0x6a2da0(unit, local player), the owner
//  [+0x58] or shared control); the push is pointed at AllyAbilityHook, which also does it
//  for allies' units it doesn't (as WFE's 0x100960a0, which calls it with the unit too).
// Clicking an ally's ability: the button's click (vt+0x6c +0x13d7f0) posts event 0x30064
// to the game UI, whose normal mode's handler +0x3c6da0 calls +0x3c6b60: it returns at once
// unless the local player controls the selection's active unit [[player+0x34]+0x1e0]
// (+0x3c6b67..+0x3c6b95, the same +0x6a2d90), so no order is issued and no targeting starts.
// Before that gate it sends the skill / build menu's "show" net command (+0x3c6e22..: the
// orders [+0xb68840..+0xb68858]), so the click is dropped here too (AllyClickHook, a swap of
// CCommandButton's vtable entry +0x6c, as the bar and tooltip hooks) while the card shows a
// unit only this feature shows: an ally's you don't control, when you aren't an observer.
// With alOn's bit 2 the same goes for enemies' units (bosses, creeps): the card an observer sees.
// All on the game thread, put back when off and on unload.
// The card's fill (+0x3fad60) runs two callbacks over the selection: +0x3e4020 first (pushed at +0x3fae04,
// its only reference; the enumerator +0x2c2250 or +0x2c2380), which makes each ability's buttons
// (+0x6b2650, ret 4: the abilities' vt+0x1c0), then +0x3e4060, which updates them (+0x6b2700: vt+0x1c4).
// Both only for units you control (+0x6a2d90). WFE (and this until 2026-10-30) took only the second: an
// ally's or a boss's buttons were updated but never made, and the card stayed empty (the user's report:
// every ask answered yes, 'the first ability shown', the card empty). Now both pushes are ours.
static const DWORD RVA_ABILITY_MAKE_CB = 0x3e4020, RVA_ABILITY_MAKE_PUSH = 0x3fae04, RVA_ABILITY_MAKE = 0x6b2650;
static const DWORD RVA_SEES_ALL = 0x6bffd0, RVA_ABILITY_CB = 0x3e4060, RVA_ABILITY_CB_PUSH = 0x3fae1a,
    RVA_CONTROLS = 0x6a2d90, RVA_ABILITY_DISPLAY = 0x6b2700, DATA_ABILITY_DEFAULT = 0xb68800,
    RVA_BUTTON_CLICK = 0x13d7f0, PLAYER_SELECTION = 0x34, SELECTION_ACTIVE = 0x1e0;
typedef int(__fastcall *SeesFn)(void *, int);
typedef int(__fastcall *AbilityCbFn)(void *, void *);
typedef void(__fastcall *ButtonClickFn)(void *, int, DWORD);
static BYTE *g_alTramp;             // the 7 bytes and a jmp back (stays allocated, as Fast menu's)
static bool g_alHooked, g_alBad, g_alClickHooked;

static const DWORD AL_ENEMIES = 2;
// a unit whose card this feature shows: yours or an ally's (a CUnit: owner [+0x58], the alliance
// test of the colours), with AL_ENEMIES anyone's
static bool CardShown(BYTE *unit) {
    if (!unit || (DWORD)(unit - (BYTE *)0x10000) > 0x7ffeffff || *(DWORD *)unit != (DWORD)(g_base + RVA_UNIT_VT))
        return false;
    BYTE *state = *(BYTE **)(g_base + RVA_PLAYERS);
    if (!state)
        return false;
    int owner = *(int *)(unit + UNIT_OWNER), local = *(short *)(state + 0x28);
    if (owner < 0 || owner > 15 || local < 0 || local > 15)
        return false;
    return owner == local || Allied(state, local, owner) || (g_shared->alOn & AL_ENEMIES);
}
// the game's own: does the local player control this unit
static bool Controls(BYTE *unit) { return GameCall(g_base + RVA_CONTROLS, (DWORD)unit, 0, 0, nullptr) != 0; }
static int __fastcall AllySeesHook(void *unit, int edx) {
    int r = ((SeesFn)g_alTramp)(unit, edx);
    if (r || !g_shared->alOn || g_alBad)
        return r;
    __try {
        return CardShown((BYTE *)unit) ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_alBad = true;
        return 0;
    }
}
// the card's first callback (+0x3e4020): the game's, then for a unit only this feature shows the
// abilities' buttons made (+0x6b2650) as the game does for yours
static int __fastcall AllyAbilityMakeHook(void *unit, void *card) {
    int r = ((AbilityCbFn)(g_base + RVA_ABILITY_MAKE_CB))(unit, card);
    if (!g_shared->alOn || g_alBad || !card || !unit)
        return r;
    __try {
        if (CardShown((BYTE *)unit) && !Controls((BYTE *)unit)) {
            BYTE *e = *(BYTE **)((BYTE *)card + 0x1bc);                 // as the game's: [+0x1bc] > 0 ? [[+0x1bc]+8] : [+0xb68800]
            DWORD arg = (LONG)(DWORD)e > 0 ? *(DWORD *)(e + 8) : *(DWORD *)(g_base + DATA_ABILITY_DEFAULT);
            GameCall(g_base + RVA_ABILITY_MAKE, (DWORD)unit, 0, 1, &arg);
            static int logs, enemyLogs;
            if (!logs++)
                Log("allies' abilities: the first buttons made for unit %p (owner %d)", unit, *(int *)((BYTE *)unit + UNIT_OWNER));
            BYTE *st;
            int local, owner = *(int *)((BYTE *)unit + UNIT_OWNER);
            bool enemy = (local = LocalPlayer(&st)) >= 0 && owner != local && !Allied(st, local, owner);
            if (enemyLogs < 2 && enemy)
                enemyLogs++, Log("allies' abilities: an enemy's buttons made (unit %p, owner %d)", unit, owner);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_alBad = true, g_shared->alState = 3;
        Log("allies' abilities: making the buttons faulted: stopping");
    }
    return r;
}
static int __fastcall AllyAbilityHook(void *unit, void *ability) {
    int r = ((AbilityCbFn)(g_base + RVA_ABILITY_CB))(unit, ability);
    if (!g_shared->alOn || g_alBad || !ability || !unit)
        return r;
    __try {
        if (CardShown((BYTE *)unit) && !Controls((BYTE *)unit)) {    // the game's own did the ones you control
            BYTE *a = (BYTE *)ability, *e = *(BYTE **)(a + 0x1bc);     // as the game's: [+0x1bc] > 0 ? [[+0x1bc]+8] : [+0xb68800]
            DWORD arg = (LONG)(DWORD)e > 0 ? *(DWORD *)(e + 8) : *(DWORD *)(g_base + DATA_ABILITY_DEFAULT);
            GameCall(g_base + RVA_ABILITY_DISPLAY, (DWORD)unit, 0, 1, &arg);
            static int logs;
            if (!logs++)
                Log("allies' abilities: the first ability shown for unit %p (owner %d)", unit, *(int *)((BYTE *)unit + UNIT_OWNER));
            static int enemyLogs;
            BYTE *st;
            int local, owner = *(int *)((BYTE *)unit + UNIT_OWNER);
            if (!enemyLogs && (g_shared->alOn & AL_ENEMIES) && (local = LocalPlayer(&st)) >= 0 && owner != local && !Allied(st, local, owner))
                enemyLogs++, Log("allies' abilities: the first enemy's ability shown (unit %p, owner %d)", unit, owner);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_alBad = true, g_shared->alState = 3;
        Log("allies' abilities: showing one faulted: stopping");
    }
    return r;
}
// the selection's active unit is one only this feature shows (see above)
static bool ClickOnAlly() {
    BYTE *state = *(BYTE **)(g_base + RVA_PLAYERS);
    int local = state ? *(short *)(state + 0x28) : -1;
    if (local < 0 || local >= *(int *)(state + 0x54) || local > 15)
        return false;
    BYTE *player = *(BYTE **)(state + 0x58 + 4 * local), *sel = player ? *(BYTE **)(player + PLAYER_SELECTION) : nullptr;
    BYTE *unit = sel ? *(BYTE **)(sel + SELECTION_ACTIVE) : nullptr;
    return CardShown(unit) && !Controls(unit) && !((SeesFn)g_alTramp)(unit, 0);
}
static void __fastcall AllyClickHook(void *btn, int edx, DWORD mouse) {
    if (g_alHooked && !g_alBad && g_alTramp) {
        bool drop = false;
        __try {
            drop = ClickOnAlly();
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            drop = false;
        }
        if (drop) {
            static int logs;
            if (logs++ < 3)
                Log("allies' abilities: a click on an ally's command card dropped (button %p)", btn);
            return;
        }
    }
    ((ButtonClickFn)(g_base + RVA_BUTTON_CLICK))(btn, edx, mouse);
}
// CCommandButton's click entry: ours or the game's again. false: it wasn't the expected one (logged)
static bool SwapAllyClick(bool on) {
    if (on == g_alClickHooked)
        return true;
    DWORD *slot = (DWORD *)(g_base + RVA_COMMAND_BUTTON_VTABLE + 0x6c), want = on ? (DWORD)(g_base + RVA_BUTTON_CLICK) : (DWORD)AllyClickHook;
    if (*slot != want) {
        Log("allies' abilities: the command button's click entry is %08lX, not the %s: left as it is", *slot, on ? "game's" : "hook");
        if (!on)
            g_alClickHooked = false;
        return false;
    }
    DWORD to = on ? (DWORD)AllyClickHook : (DWORD)(g_base + RVA_BUTTON_CLICK), old;
    if (!VirtualProtect(slot, 4, PAGE_READWRITE, &old))
        return false;
    *slot = to;
    VirtualProtect(slot, 4, old, &old);
    g_alClickHooked = on;
    return true;
}
// the two places as 1.28f has them (the start's abs32 is the game state's address)
static bool AlliesPatchable() {
    BYTE *f = g_base + RVA_SEES_ALL, *push = g_base + RVA_ABILITY_CB_PUSH;
    return FnStart(RVA_SEES_ALL) && f[0] == 0x56 && f[1] == 0x8B && f[2] == 0x35 && *(DWORD *)(f + 3) == (DWORD)(g_base + RVA_PLAYERS)
        && f[7] == 0xE8 && FnStart(RVA_ABILITY_CB) && FnStart(RVA_CONTROLS) && FnStart(RVA_ABILITY_DISPLAY) && FnStart(RVA_BUTTON_CLICK)
        && PageIs(push, EXEC) && push[0] == 0x68 && *(DWORD *)(push + 1) == (DWORD)(g_base + RVA_ABILITY_CB)
        && FnStart(RVA_ABILITY_MAKE_CB) && FnStart(RVA_ABILITY_MAKE) && g_base[RVA_ABILITY_MAKE_PUSH] == 0x68
        && *(DWORD *)(g_base + RVA_ABILITY_MAKE_PUSH + 1) == (DWORD)(g_base + RVA_ABILITY_MAKE_CB);
}
// on the game thread (and on unload): both in or out. false = refused (logged)
static bool AlliesHook(bool on) {
    if (on == g_alHooked)
        return true;
    BYTE *f = g_base + RVA_SEES_ALL, *push = g_base + RVA_ABILITY_CB_PUSH;
    if (on) {
        if (!AlliesPatchable()) {
            Log("allies' abilities: refused, +%06lX / +%06lX aren't as 1.28f has them", RVA_SEES_ALL, RVA_ABILITY_CB_PUSH);
            LogBytes("  +6BFFD0", f), LogBytes("  +3FAE1A", push);
            return false;
        }
        if (!g_alTramp && (g_alTramp = (BYTE *)VirtualAlloc(nullptr, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE)) != nullptr) {
            memcpy(g_alTramp, f, 7);
            g_alTramp[7] = 0xE9, *(LONG *)(g_alTramp + 8) = (LONG)((f + 7) - (g_alTramp + 12));
            FlushInstructionCache(GetCurrentProcess(), g_alTramp, 16);
        }
        BYTE jmp[7] = { 0xE9, 0, 0, 0, 0, 0x90, 0x90 };
        *(LONG *)(jmp + 1) = (LONG)((BYTE *)AllySeesHook - (f + 5));
        DWORD to = (DWORD)AllyAbilityHook, toMake = (DWORD)AllyAbilityMakeHook;
        if (!g_alTramp || !WriteCode(f, jmp, 7) || !WriteCode(push + 1, (const BYTE *)&to, 4)
            || !WriteCode(g_base + RVA_ABILITY_MAKE_PUSH + 1, (const BYTE *)&toMake, 4)) {
            Log("allies' abilities: writing the hooks failed");
            return false;
        }
        g_alHooked = true;
        bool clicks = SwapAllyClick(true);
        Log("allies' abilities: on (+%06lX detoured, the callbacks at +3FAE04 / +%06lX are ours; clicks on allies' cards %s; enemies' %s)", RVA_SEES_ALL, RVA_ABILITY_CB_PUSH,
            clicks ? "dropped" : "left to the game's own control test", g_shared->alOn & AL_ENEMIES ? "too" : "not");
        return true;
    }
    SwapAllyClick(false);
    if (f[0] == 0xE9 && f + 5 + *(LONG *)(f + 1) == (BYTE *)AllySeesHook && g_alTramp)
        WriteCode(f, g_alTramp, 7);
    else
        Log("allies' abilities: +%06lX was changed by someone else: left as it is", RVA_SEES_ALL);
    DWORD game = (DWORD)(g_base + RVA_ABILITY_CB), gameMake = (DWORD)(g_base + RVA_ABILITY_MAKE_CB);
    if (push[0] == 0x68 && *(DWORD *)(push + 1) == (DWORD)AllyAbilityHook)
        WriteCode(push + 1, (const BYTE *)&game, 4);
    BYTE *pushMake = g_base + RVA_ABILITY_MAKE_PUSH;
    if (pushMake[0] == 0x68 && *(DWORD *)(pushMake + 1) == (DWORD)AllyAbilityMakeHook)
        WriteCode(pushMake + 1, (const BYTE *)&gameMake, 4);
    g_alHooked = false;
    Log("allies' abilities: off (the game's own again)");
    return true;
}
// on the game thread
static void AlliesPass() {
    bool on = g_shared->alOn && !g_alBad;
    if (on != g_alHooked && !(on && g_shared->alState == 3) && !AlliesHook(on))
        g_shared->alState = 3;
    if (g_shared->alState != 3)
        g_shared->alState = g_alHooked ? 1 : 0;
}

// -- the cooldown ping (WFE's Alt + click on an ability or item) ---------------------------
// WFE (study_cd2.md; 0x10068043, 0x10053cb0) takes the frame under the cursor, the game's
// CSimpleTop [+0xd0f948]'s +0x16c (its mouse-move pass hit-tests the frames and keeps the
// one hit there, +0x13a2f0..+0x13a320), and for a command or inventory button says in the
// allies' chat "<unit> >> <ability> | Cooldown: 7" or "| Ready!". Here the module keeps
// `hover` up to date for the companion's Alt + click key, and command 5 writes the line
// (pingText): the ability's name (the string at [button+0x190]+0x2c, as WFE reads it), the
// unit's name from the info panel ([[[ui+0x3c4]+0x130]+0x128]'s text), the cooldown as the
// timers read it. The companion sends it (its chat line).
// WFE's "Not enough mana!" (0x10053fcf): the button data's int [+0x594] over the unit's mana.
// In the 1.28f Game.dll [+0x594] is the mana cost the tooltip shows: the button's tooltip
// (+0x3fdfb0, ability kind) passes it first to +0x4002b0, whose first cost sets the flag
// +0x164 that +0x40dc7a draws with icon 0 of the table +0xaac684, 'ToolTipManaIcon'. The unit
// is the ability's ([data+0x6d4], AgentOwner, as the game's own ability code reads it), its
// mana the state at +0xb8 (WFE's unit state 2: +0x81b30, as the mana bars).
// Where Enter opens the chat (the companion's way of sending): the chat bar's show
// (+0x3e3890, from the game's Enter) picks allies with Ctrl held, all with Shift held, else
// the Chat dialog's recipient: [ui+0x23c] CChatMode (stored at +0x3a4250), its [+0xc]
// CChatDialog (multiplayer only, +0x3d10c8), [+0x1a0] through +0x3ea100: 0 a player
// ([+0x1a4], -1 = all), 1 allies, 2 observers, 3 all; the dialog starts as allies when the
// local player has an ally (+0x3d0b7b..+0x3d0bf7). pingChat says which, for the companion.
static const DWORD RVA_SIMPLE_TOP = 0xd0f948, RVA_SIMPLE_TOP_VT = 0xa7cae4, TOP_HOVER = 0x16c, DATA_NAME = 0x2c;
static const DWORD DATA_ABILITY = 0x6d4, DATA_MANA_COST = 0x594;
static const DWORD UI_CHAT_MODE = 0x23c, RVA_CHAT_MODE_VT = 0xaade54, CHAT_DIALOG = 0xc, RVA_CHAT_DIALOG_VT = 0xaadb6c, DIALOG_TO = 0x1a0, DIALOG_PLAYER = 0x1a4;
static const char *const CHAT_TO[5] = { "? (no Chat dialog: single player?)", "all", "allies", "observers", "one player" };
static const DWORD FS_TEXT = 0x9c;                  // a CSimpleFontString's text (its setter +0x143430 writes it there)
static BYTE *P(BYTE *f, DWORD off);
// pingChat's value: 0 unknown, 1 all, 2 allies, 3 observers, 4 one player
static DWORD ChatRecipient(BYTE *ui) {
    BYTE *m = P(ui, UI_CHAT_MODE), *d = m && *(DWORD *)m == (DWORD)(g_base + RVA_CHAT_MODE_VT) ? P(m, CHAT_DIALOG) : nullptr;
    if (!d || *(DWORD *)d != (DWORD)(g_base + RVA_CHAT_DIALOG_VT))
        return 0;
    switch (*(DWORD *)(d + DIALOG_TO)) {
    case 0: return *(int *)(d + DIALOG_PLAYER) == -1 ? 1 : 4;
    case 1: return 2;
    case 2: return 3;
    case 3: return 1;
    }
    return 0;
}
// What's under the cursor for the ping: a command card or inventory button (HOVER_BUTTON), or a buff
// bar icon (HOVER_BUFF, layout 34 on: Alt + click a buff, the user's ask 2026-10-30). The game's own
// pick first (CSimpleTop +0x16c); its hit test (+0x13a2f0: the frames in [top+0x8ac], vt+0x38) only
// walks frames that take the mouse, and an ally's or a boss's buttons (Allies' abilities) don't: Alt +
// click on a boss's ability pinged nothing (the user). So then the cursor against each one's laid-out
// rect (+0x44: bottom, left, top, right; UI units over the client area, 0.8 x 0.6 from the bottom
// left): checked against the game's pick while both have one (logged, the first few).
static const int HOVER_NONE = 0, HOVER_BUTTON = 1, HOVER_BUFF = 2, HOVER_DAMAGE = 3, HOVER_ARMOR = 4, HOVER_HERO = 5, HOVER_PORTRAIT = 6;
// The info panel's icons and the portrait (the user's ask, 2026-10-30: stats, HP, mana and the hero's level
// pingable, allies' and enemies'). The icons are found among the info panel's pointers by their class
// (CInfoPanelIconDamage +0xaaf5a8, CInfoPanelIconArmor +0xaaf61c, CInfoPanelIconHero +0xaaf7ec; shown
// [+0x94], as their updates +0x4089d0 / +0x4083a0 / +0x409290 test it), their numbers the font strings
// those updates write (+0x40c6e0 sets [fs+0x9c]): damage / armor [+0x130] and the bonus [+0x134]; the
// hero's strength, agility and intelligence [+0x12c] / [+0x130] / [+0x134]. The portrait [ui+0x3f4].
static const DWORD RVA_ICON_DAMAGE_VT = 0xaaf5a8, RVA_ICON_ARMOR_VT = 0xaaf61c, RVA_ICON_HERO_VT = 0xaaf7ec, ICON_SHOWN = 0x94;
static BYTE *LayOf(BYTE *f);
static const DWORD IND_SHOWN = 0x90, IND_VISIBLE = 0x94, IND_BUFF = 0x978;
static bool CursorUi(float *x, float *y) {
    POINT p;
    RECT rc;
    if (!g_gameWnd || !GetCursorPos(&p) || !ScreenToClient(g_gameWnd, &p) || !GetClientRect(g_gameWnd, &rc) || rc.right <= 0 || rc.bottom <= 0)
        return false;
    *x = p.x * 0.8f / rc.right, *y = (1 - (float)p.y / rc.bottom) * 0.6f;
    return true;
}
static bool (*g_cursorUi)(float *, float *) = CursorUi;     // the tests' cursor
static bool InRect(BYTE *f, float x, float y) {
    BYTE *lay = LayOf(f);
    float *rc = (float *)((lay ? lay : f) + LAYOUT_RECT);
    return rc[3] > rc[1] && rc[2] > rc[0] && x >= rc[1] && x <= rc[3] && y >= rc[0] && y <= rc[2];
}
static BYTE *BuffBar(BYTE *ui) { return P(P(P(ui, 0x3c4), 0x130), 0x16c); }
// f: the game's pick (nullptr: by the cursor). -> the frame, *kind
static BYTE *HoverFind(BYTE *ui, BYTE *f, bool byCursor, float x, float y, int *kind) {
    BYTE *card = *(BYTE **)(ui + 0x3c8);
    int rows = card ? *(int *)(card + 0x124) : 0, cols = card ? *(int *)(card + 0x128) : 0;
    for (int r = 0; rows > 0 && rows <= 3 && cols > 0 && cols <= 4 && r < rows; r++)
        for (int c = 0; c < cols; c++) {
            BYTE *b = GridButton(card, r, c);
            if (b && (f ? b == f : byCursor && *(DWORD *)(b + 0x190) && InRect(b, x, y)))
                return *kind = HOVER_BUTTON, b;
        }
    for (int i = 0; i < 6; i++) {
        BYTE *b = ItemButton(ui, i);
        if (b && (f ? b == f : byCursor && *(DWORD *)(b + 0x190) && InRect(b, x, y)))
            return *kind = HOVER_BUTTON, b;
    }
    BYTE *bar = BuffBar(ui);
    rows = bar ? *(int *)(bar + 0x124) : 0, cols = bar ? *(int *)(bar + 0x128) : 0;
    for (int r = 0; rows > 0 && cols > 0 && rows * cols <= 16 && r < rows; r++)
        for (int c = 0; c < cols; c++) {
            BYTE *b = GridButton(bar, r, c);
            if (!b || !*(DWORD *)(b + IND_SHOWN) || !*(DWORD *)(b + IND_VISIBLE) || !V(*(BYTE **)(b + IND_BUFF)))
                continue;
            if (f ? b == f : byCursor && InRect(b, x, y))
                return *kind = HOVER_BUFF, b;
        }
    BYTE *panel = P(P(ui, 0x3c4), 0x130);
    static int iconLogs;
    for (DWORD o = 0x100; panel && o < 0x300; o += 4) {
        BYTE *ic = V(*(BYTE **)(panel + o));
        if (!ic)
            continue;
        DWORD vt = *(DWORD *)ic - (DWORD)g_base;
        int k = vt == RVA_ICON_DAMAGE_VT ? HOVER_DAMAGE : vt == RVA_ICON_ARMOR_VT ? HOVER_ARMOR : vt == RVA_ICON_HERO_VT ? HOVER_HERO : HOVER_NONE;
        if (!k || !*(DWORD *)(ic + ICON_SHOWN))
            continue;
        if (iconLogs < 3)
            iconLogs++, Log("ping: the info panel's %s icon %p at +%lX", k == HOVER_DAMAGE ? "damage" : k == HOVER_ARMOR ? "armor" : "hero", ic, o);
        if (f ? ic == f : byCursor && InRect(ic, x, y))
            return *kind = k, ic;
    }
    BYTE *portrait = P(ui, 0x3f4);
    if (portrait && (f ? portrait == f : byCursor && InRect(portrait, x, y)))
        return *kind = HOVER_PORTRAIT, portrait;
    return *kind = HOVER_NONE, nullptr;
}
static BYTE *Hovered(BYTE *ui, int *kind) {
    *kind = HOVER_NONE;
    BYTE *top = *(BYTE **)(g_base + RVA_SIMPLE_TOP), *f = nullptr;
    if (top && (DWORD)(top - (BYTE *)0x10000) <= 0x7ffeffff && *(DWORD *)top == (DWORD)(g_base + RVA_SIMPLE_TOP_VT))
        f = *(BYTE **)(top + TOP_HOVER);
    float x = 0, y = 0;
    bool cur = g_cursorUi(&x, &y);
    BYTE *got = f ? HoverFind(ui, f, false, 0, 0, kind) : nullptr;
    static int agree;
    if (got && cur && agree < 3)
        agree++, Log("ping: the game's hover %p (%s), the cursor at %.4f, %.4f in the UI: %s its rect %.4f..%.4f x %.4f..%.4f", got, *kind == HOVER_BUFF ? "a buff" : "a button",
                     x, y, InRect(got, x, y) ? "inside" : "NOT inside", ((float *)(got + LAYOUT_RECT))[1], ((float *)(got + LAYOUT_RECT))[3], ((float *)(got + LAYOUT_RECT))[0], ((float *)(got + LAYOUT_RECT))[2]);
    if (got)
        return got;
    if (!cur)
        return nullptr;
    got = HoverFind(ui, nullptr, true, x, y, kind);
    static int byCursor;
    if (got && byCursor < 3)
        byCursor++, Log("ping: %s %p found by the cursor (%.4f, %.4f; the game's hover: %p)", *kind == HOVER_BUFF ? "a buff" : "a button", got, x, y, f);
    return got;
}
// a game string without its colour codes (|cAARRGGBB, |r), at most n - 1 characters
static void PlainText(const char *src, char *out, size_t n) {
    size_t o = 0;
    for (size_t i = 0; src && src[i] && o + 1 < n && i < 256; i++) {
        if (src[i] == '|' && (src[i + 1] == 'c' || src[i + 1] == 'C') && strlen(src + i) >= 10)
            i += 9;
        else if (src[i] == '|' && (src[i + 1] == 'r' || src[i + 1] == 'R'))
            i++;
        else if ((BYTE)src[i] >= 0x20)
            out[o++] = src[i];
    }
    out[o] = 0;
}
// on the game thread, 10 times a second while the ping key is on
static void HoverPass(BYTE *ui) {
    __try {
        int kind;
        g_shared->hover = ui && Hovered(ui, &kind) ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_shared->hover = 0;
    }
}
// the selected unit's name, as the info panel shows it ("" none)
static void PanelName(BYTE *ui, char *who, size_t n) {
    who[0] = 0;
    BYTE *name = P(P(P(ui, 0x3c4), 0x130), 0x128);
    if (name && *(DWORD *)name == (DWORD)(g_base + RVA_FONTSTRING_VTABLE) && PageIs(*(BYTE **)(name + FS_TEXT), READ))
        PlainText(*(const char **)(name + FS_TEXT), who, n);
}
// a buff bar icon's ping: "<unit> >> <buff> | 12 s left" (the map's timer when it has one, as the
// buff timers draw it), "| active" for an aura or a buff kept up / with no end
static int PingBuff(BYTE *ui, BYTE *ind) {
    BYTE *buff = V(*(BYTE **)(ind + IND_BUFF));
    if (!buff)
        return 2;
    DWORD id = *(DWORD *)(buff + BUFF_ID);
    char name[64], who[64], t[12] = "", state[40];
    if (!BuffName(id, name, sizeof(name)) || !name[0])
        strcpy_s(name, IdText(id).s);
    PanelName(ui, who, sizeof(who));
    bool aura = VirtualInt(buff, 0x1e8) != 0;
    float left = 0, total = 0, ml, mt;
    BuffTimeOf(buff, aura, &left, &total);
    BYTE *unit = AgentOwner(buff);
    bool mapTimer = BuffMapLeft(unit, id, &ml, &mt);
    if (mapTimer)
        left = ml, total = mt;
    bool kept = !mapTimer && left > 0 && BuffKeptUp(unit, id, aura, left, GetTickCount());
    if (left > 0 && left < 3600 && !kept && (!aura || mapTimer))
        TimeText(left, t, sizeof(t), (g_shared->tmMinutes & MIN_BUFFS) != 0);
    sprintf_s(state, t[0] ? "%s s left" : "active", t);
    if (t[0] && strchr(t, ':'))
        sprintf_s(state, "%s left", t);
    _snprintf_s(g_shared->pingText, sizeof(g_shared->pingText), _TRUNCATE, who[0] ? "%s >> %s | %s" : "%s%s | %s", who, name, state);
    g_shared->pingChat = ChatRecipient(ui);
    static int logs;
    if (logs++ < 3)
        Log("ping: \"%s\" (buff '%s' %p%s)", g_shared->pingText, IdText(id).s, buff, mapTimer ? ", the map's timer" : "");
    return 1;
}
// a hero's level as GetHeroLevel (+0x232aa0 -> +0x6b92e0) reads it: [unit+0x1f0]'s counter at +0x6c (its
// handle pair at +8 / +0xc, the object's [+0x78]) + 1; 0 for a unit that isn't a hero
static int HeroLevel(BYTE *unit) {
    BYTE *h = IsHero(unit) ? *(BYTE **)(unit + 0x1f0) : nullptr;
    if (!h)
        return 0;
    BYTE *o = (BYTE *)((LookupFn)(g_base + RVA_HANDLE_LOOKUP))(*(DWORD *)(h + 0x6c + 8), *(DWORD *)(h + 0x6c + 0xc));
    int lv = o ? *(int *)(o + 0x78) + 1 : 0;
    return lv > 0 && lv < 10000 ? lv : 0;
}
// a font string's text without its codes ("" none)
static void FsText(BYTE *fs, char *out, size_t n) {
    out[0] = 0;
    if (fs && *(DWORD *)fs == (DWORD)(g_base + RVA_FONTSTRING_VTABLE) && PageIs(*(BYTE **)(fs + FS_TEXT), READ))
        PlainText(*(const char **)(fs + FS_TEXT), out, n);
    size_t l = strlen(out);
    while (l && out[l - 1] == ' ')
        out[--l] = 0;
}
// a ping's number, short (the user, 2026-10-31: TWRPG's HP runs into the millions): 812, 45.6K, 1.23M, 250M
// (3 figures at most, trailing zeros dropped: 2M, not 2.00M), short
static void ShortNum(float v, char *out, size_t n) {
    static const struct { float at; char u; } UNITS[] = { { 1e9f, 'B' }, { 1e6f, 'M' }, { 1e3f, 'K' } };
    for (const auto &u : UNITS)
        if (v >= u.at - 0.5f) {             // (999.6: 1K, not 1000)
            int d = v >= u.at * 100 ? 0 : v >= u.at * 10 ? 1 : 2;
            sprintf_s(out, n, "%.*f", d, v / u.at);
            size_t l = strlen(out);
            while (d && l && out[l - 1] == '0')
                out[--l] = 0;
            if (l && out[l - 1] == '.')
                out[--l] = 0;
            if (l + 1 < n)
                out[l] = u.u, out[l + 1] = 0;
            return;
        }
    sprintf_s(out, n, "%.0f", v);
}
// the info panel icons' and the portrait's pings: "<unit> (Level 12) >> HP 1.23M / 2M (62%) | Mana ...",
// ">> Damage 300 - 350 +50", ">> Armor 25 +5", ">> Str 120 | Agi 80 | Int 60" (the selection's unit, as the panel shows it)
static int PingStats(BYTE *ui, BYTE *f, int kind) {
    char who[64], head[96], body[96] = "", a[32], b[32], c[32];
    PanelName(ui, who, sizeof(who));
    BYTE *state;
    int local = LocalPlayer(&state);
    BYTE *player = local >= 0 ? *(BYTE **)(state + 0x58 + 4 * local) : nullptr, *sel = player ? *(BYTE **)(player + SEL_PLAYER_SELECTION) : nullptr;
    BYTE *unit = sel ? *(BYTE **)(sel + SEL_ACTIVE) : nullptr;
    if (!IsUnit(unit))
        unit = nullptr;
    int lv = unit ? HeroLevel(unit) : 0;
    if (lv && who[0])
        sprintf_s(head, "%s (Level %d)", who, lv);
    else if (lv)
        sprintf_s(head, "Level %d", lv);
    else
        strcpy_s(head, who);
    if (kind == HOVER_PORTRAIT) {
        if (!unit)
            return 2;
        float hp = 0, maxHp = 0, mp = -1, maxMp = 0;
        UnitStat(unit, UNIT_HP, UNIT_MAXHP_HANDLE, &hp, &maxHp);
        UnitStat(unit, UNIT_MANA, UNIT_MAXMANA_HANDLE, &mp, &maxMp);
        char h1[24], h2[24], m1[24], m2[24];
        ShortNum(hp, h1, sizeof(h1)), ShortNum(maxHp, h2, sizeof(h2));
        int o = sprintf_s(body, "HP %s / %s (%d%%)", h1, h2, maxHp > 0 ? (int)(hp * 100 / maxHp + 0.5f) : 0);
        if (maxMp > 0)
            ShortNum(mp, m1, sizeof(m1)), ShortNum(maxMp, m2, sizeof(m2)),
            sprintf_s(body + o, sizeof(body) - o, " | Mana %s / %s (%d%%)", m1, m2, (int)(mp * 100 / maxMp + 0.5f));
    } else if (kind == HOVER_HERO) {
        FsText(*(BYTE **)(f + 0x12c), a, sizeof(a)), FsText(*(BYTE **)(f + 0x130), b, sizeof(b)), FsText(*(BYTE **)(f + 0x134), c, sizeof(c));
        if (!a[0] && !b[0] && !c[0])
            return 2;
        sprintf_s(body, "Str %s | Agi %s | Int %s", a, b, c);
    } else {
        FsText(*(BYTE **)(f + 0x130), a, sizeof(a)), FsText(*(BYTE **)(f + 0x134), b, sizeof(b));
        if (!a[0])
            return 2;
        sprintf_s(body, b[0] ? "%s %s %s" : "%s %s", kind == HOVER_DAMAGE ? "Damage" : "Armor", a, b);
    }
    _snprintf_s(g_shared->pingText, sizeof(g_shared->pingText), _TRUNCATE, head[0] ? "%s >> %s" : "%s%s", head, body);
    g_shared->pingChat = ChatRecipient(ui);
    static int logs;
    if (logs++ < 4)
        Log("ping: \"%s\" (%s, unit %p)", g_shared->pingText, kind == HOVER_PORTRAIT ? "the portrait" : kind == HOVER_HERO ? "the hero icon" : kind == HOVER_DAMAGE ? "the damage icon" : "the armor icon", unit);
    return 1;
}
static int PingButton(BYTE *ui, BYTE *btn);
// command 5, on the game thread: 1 pingText written, 2 nothing to ping
static int PingCommand(BYTE *ui) {
    g_shared->pingText[0] = 0, g_shared->pingChat = 0;
    __try {
        int kind;
        BYTE *btn = Hovered(ui, &kind);
        if (btn && kind == HOVER_BUFF)
            return PingBuff(ui, btn);
        if (btn && kind >= HOVER_DAMAGE)
            return PingStats(ui, btn, kind);
        return btn && kind == HOVER_BUTTON ? PingButton(ui, btn) : 2;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("ping: reading the button faulted");
        g_shared->pingText[0] = 0;
        return 2;
    }
}
// a card slot (0-11, row by row) or an inventory slot (12-17) of the selected unit
static BYTE *SlotButton(BYTE *ui, DWORD slot) {
    if (slot >= 12)
        return slot < 18 ? ItemButton(ui, slot - 12) : nullptr;
    BYTE *card = P(ui, 0x3c8);
    if (!card)
        return nullptr;
    int rows = *(int *)(card + 0x124), cols = *(int *)(card + 0x128), r = slot / 4, c = slot % 4;
    return rows > 0 && rows <= 3 && cols > 0 && cols <= 4 && r < rows && c < cols ? GridButton(card, r, c) : nullptr;
}
// command 6 (layout 47): a slot's ping by key, the line as command 5's for that button
static int PingSlot(BYTE *ui, DWORD slot) {
    g_shared->pingText[0] = 0, g_shared->pingChat = 0;
    __try {
        BYTE *btn = SlotButton(ui, slot);
        return btn ? PingButton(ui, btn) : 2;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("ping: reading slot %lu faulted", slot);
        g_shared->pingText[0] = 0;
        return 2;
    }
}
// command 7 (layout 47): "<unit> >> On cooldown: Holy Light 7, Divine Shield 40, Potion 20" (the card, then
// the inventory), "<unit> >> Nothing on cooldown" when none is
static int PingAllCooldowns(BYTE *ui) {
    g_shared->pingText[0] = 0, g_shared->pingChat = 0;
    __try {
        char who[64] = "", list[112] = "";
        PanelName(ui, who, sizeof(who));
        int n = 0;
        for (DWORD slot = 0; slot < 18; slot++) {
            BYTE *btn = SlotButton(ui, slot), *data = btn ? *(BYTE **)(btn + 0x190) : nullptr;
            float left = 0, total = 0;
            if (!data || !PageIs(data + DATA_NAME, READ) || (ButtonCooldown(btn, &left, &total), !(left > 0)))
                continue;
            char name[48], t[12];
            PlainText((const char *)(data + DATA_NAME), name, sizeof(name));
            TimeText(left, t, sizeof(t), (g_shared->tmMinutes & MIN_COOLDOWNS) != 0);
            if (!name[0] || !t[0])
                continue;
            size_t o = strlen(list);
            _snprintf_s(list + o, sizeof(list) - o, _TRUNCATE, "%s%s %s", n ? ", " : "", name, t);
            n++;
        }
        _snprintf_s(g_shared->pingText, sizeof(g_shared->pingText), _TRUNCATE, who[0] ? "%s >> %s%s" : "%s%s%s", who,
            n ? "On cooldown: " : "Nothing on cooldown", list);
        g_shared->pingChat = ChatRecipient(ui);
        static int logs;
        if (logs++ < 3)
            Log("ping: \"%s\" (every cooldown: %d)", g_shared->pingText, n);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("ping: reading the cooldowns faulted");
        g_shared->pingText[0] = 0;
        return 2;
    }
}
// an ability or item button's line: "<unit> >> <ability> | Cooldown: 7", "| Ready!" or "| Not enough mana!"
static int PingButton(BYTE *ui, BYTE *btn) {
    BYTE *data = btn ? *(BYTE **)(btn + 0x190) : nullptr;
    __try {
        if (!data || !PageIs(data + DATA_NAME, READ))
            return 2;
        char ability[64], who[64] = "", t[12];
        PlainText((const char *)(data + DATA_NAME), ability, sizeof(ability));
        if (!ability[0])
            return 2;
        PanelName(ui, who, sizeof(who));
        float left = 0, total = 0;
        ButtonCooldown(btn, &left, &total);
        TimeText(left, t, sizeof(t), (g_shared->tmMinutes & MIN_COOLDOWNS) != 0);
        // WFE's order (0x10053fcf..0x1005401c): the mana cost over the unit's mana, else the
        // cooldown, else ready; the seconds after either of the first two
        float mana = -1, maxMana = 0;
        BYTE *ab = *(BYTE **)(data + DATA_ABILITY), *owner = ab ? AgentOwner(ab) : nullptr;
        int cost = ab ? *(int *)(data + DATA_MANA_COST) : 0;
        if (cost > 0 && IsUnit(owner))
            UnitStat(owner, UNIT_MANA, UNIT_MAXMANA_HANDLE, &mana, &maxMana);
        bool noMana = cost > 0 && mana >= 0 && (float)cost > mana;
        char state[40];
        sprintf_s(state, "%s%s%s", noMana ? "Not enough mana!" : t[0] ? "Cooldown:" : "Ready!", t[0] ? " " : "", t);
        _snprintf_s(g_shared->pingText, sizeof(g_shared->pingText), _TRUNCATE, who[0] ? "%s >> %s | %s" : "%s%s | %s", who, ability, state);
        g_shared->pingChat = ChatRecipient(ui);
        static int logs;
        if (logs++ < 3)
            Log("ping: \"%s\" (button %p, mana cost %d, the unit's mana %.0f; Enter opens the chat to %s)", g_shared->pingText, btn, cost, mana,
                CHAT_TO[g_shared->pingChat < 5 ? g_shared->pingChat : 0]);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("ping: reading the button faulted");
        g_shared->pingText[0] = 0;
        return 2;
    }
}

// -- detailed tooltips -----------------------------------------------------------------
// WFE (study_tooltips2/3.md) detours the info panel's damage and armor icon
// updates and rewrites their tooltips with more numbers. 1.28f reaches them
// through their vtables (the first in-game report: CInfoPanelIconDamage
// +0xaaf5a8 and CInfoPanelIconArmor +0xaaf61c, entry +0x6C), so here the entry
// is swapped (a data write, as the bar update's): the game's own update runs
// first and sets the tooltip (+0x4028c0 on [icon+0x128]: it copies its three
// strings to the frame's +0x124 (0x100), +0x224 (0x401, the body) and +0x625
// (0x400)); then the body gets the extra lines and the setter is called again
// with the frame's own strings. A body that already ends with them is left.
static const DWORD RVA_DAMAGE_ICON_VT = 0xaaf5a8, RVA_ARMOR_ICON_VT = 0xaaf61c, ICON_UPDATE = 0x6c;
static const DWORD RVA_DAMAGE_UPDATE = 0x4089d0, RVA_ARMOR_UPDATE = 0x4083a0, RVA_TOOLTIP_SET = 0x4028c0;
static const DWORD ICON_TIP = 0x128, TIP_LINE = 0x124, TIP_BODY = 0x224, TIP_THIRD = 0x625;
typedef DWORD(__fastcall *DamageFn)(void *, int, void *, void *, void *, DWORD);
typedef DWORD(__fastcall *ArmorFn)(void *, int, void *, void *, void *);   // 3 stack arguments: ret 0xC (+0x4089ca)
static DamageFn g_gameDamageTip;
static ArmorFn g_gameArmorTip;
static bool g_ttHooked, g_ttBad;
static volatile LONG g_ttCalls;
static bool TooltipLines(bool damage, BYTE *unit, DWORD attack, char *out, size_t n);
static BYTE *V(BYTE *f);

// after the game's update, on the game thread
static void TooltipAppend(BYTE *icon, bool damage, BYTE *unit, DWORD attack) {
    static int faults;
    if (!g_shared->ttOn || g_ttBad || !unit)
        return;
    __try {
        BYTE *f = V(*(BYTE **)(icon + ICON_TIP));
        if (!f)
            return;
        char extra[256];
        if (!TooltipLines(damage, unit, attack, extra, sizeof(extra)) || !extra[0])
            return;
        char line[0x100], body[0x401], third[0x400];
        strncpy_s(line, (const char *)f + TIP_LINE, _TRUNCATE);
        strncpy_s(body, (const char *)f + TIP_BODY, _TRUNCATE);
        strncpy_s(third, (const char *)f + TIP_THIRD, _TRUNCATE);
        size_t bl = strlen(body), el = strlen(extra);
        if (!line[0] || (bl >= el && !strcmp(body + bl - el, extra)) || bl + el >= sizeof(body))
            return;
        strcat_s(body, extra);
        Game(RVA_TOOLTIP_SET, f, { (DWORD)line, (DWORD)body, (DWORD)third });
        if (InterlockedIncrement(&g_ttCalls) == 1) {
            char rtti[64] = "";
            RttiName(*(DWORD *)f, g_imageSize, rtti, sizeof(rtti));
            Log("tooltips: the first %s tooltip got its lines (frame %p, %s): \"%s\"", damage ? "damage" : "armor", f, rtti[0] ? rtti : "no RTTI", extra);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (faults++ < 3)
            Log("tooltips: adding the lines faulted");
        if (faults >= 3)
            g_ttBad = true, g_shared->ttState = 3, Log("tooltips: stopping");
    }
}
static DWORD __fastcall DamageTipHook(void *icon, int edx, void *unit, void *p2, void *p3, DWORD attack) {
    DWORD r = g_gameDamageTip(icon, edx, unit, p2, p3, attack);
    TooltipAppend((BYTE *)icon, true, (BYTE *)unit, attack);
    return r;
}
static DWORD __fastcall ArmorTipHook(void *icon, int edx, void *unit, void *p2, void *p3) {
    DWORD r = g_gameArmorTip(icon, edx, unit, p2, p3);
    TooltipAppend((BYTE *)icon, false, (BYTE *)unit, 0);
    return r;
}

// the two vtable entries: to the hooks, or back. false: refused (logged)
static bool SwapTooltips(bool on) {
    if (on == g_ttHooked)
        return true;
    DWORD *slot[2] = { (DWORD *)(g_base + RVA_DAMAGE_ICON_VT + ICON_UPDATE), (DWORD *)(g_base + RVA_ARMOR_ICON_VT + ICON_UPDATE) };
    DWORD game[2] = { (DWORD)(g_base + RVA_DAMAGE_UPDATE), (DWORD)(g_base + RVA_ARMOR_UPDATE) }, ours[2] = { (DWORD)DamageTipHook, (DWORD)ArmorTipHook };
    for (int i = 0; i < 2; i++)
        if (*slot[i] != (on ? game[i] : ours[i])) {
            Log("tooltips: vtable +%06lX entry +%X is %08lX, not the %s: left as it is", i ? RVA_ARMOR_ICON_VT : RVA_DAMAGE_ICON_VT, ICON_UPDATE, *slot[i], on ? "game's update" : "hook");
            if (!on)
                g_ttHooked = false;
            return false;
        }
    g_gameDamageTip = (DamageFn)game[0], g_gameArmorTip = (ArmorFn)game[1];
    for (int i = 0; i < 2; i++) {
        DWORD old;
        if (!VirtualProtect(slot[i], 4, PAGE_READWRITE, &old))
            return false;
        InterlockedExchange((volatile LONG *)slot[i], (LONG)(on ? ours[i] : game[i]));
        VirtualProtect(slot[i], 4, old, &old);
    }
    g_ttHooked = on;
    Log(on ? "tooltips: on (the damage / armor icon updates are wrapped)" : "tooltips: off (the updates are the game's again)");
    return true;
}

// The lines (study_tooltips3.md, read in the 1.28f Game.dll and against WFE's
// 0x10079f10 / 0x1007c200): the game's body already has damage, range, a
// speed word, armor, damage reduction and a move speed word, so only the
// numbers behind the words are added, in WFE's colours. The attack: atk =
// [unit+0x1e8], skipped when [atk+0x88+4i] is 0 (as +0x408a2c); its cooldown
// from the game's own getter +0x4cc9e0 (atk, float *out, i) (base
// [atk+0x158+8i] over the clamped speed factor, as the attack code uses it),
// attacks a second 1 / cooldown. Move speed: the game's +0x630a30 (mv, float
// *out) on mv = [unit+0x1ec] (buffs and the map's limits in), as +0x40884d.
static const DWORD RVA_ATTACK_COOLDOWN = 0x4cc9e0, RVA_MOVE_SPEED = 0x630a30;
static const DWORD UNIT_ATTACKS = 0x1e8, UNIT_MOVE = 0x1ec, ATTACK_ON = 0x88;
static bool TooltipLines(bool damage, BYTE *unit, DWORD attack, char *out, size_t n) {
    out[0] = 0;
    if (damage) {
        BYTE *atk = *(BYTE **)(unit + UNIT_ATTACKS);
        if (attack > 1 || !atk || (DWORD)(atk - (BYTE *)0x10000) > 0x7ffeffff || !*(int *)(atk + ATTACK_ON + 4 * attack))
            return false;
        float cd = 0;
        Game(RVA_ATTACK_COOLDOWN, atk, { (DWORD)&cd, attack });
        if (!(cd > 0.01f && cd < 100))
            return false;
        sprintf_s(out, n, "|nCooldown: |cFF00FF00%.2f sec|r|nAttacks: |cFF00FF00%.3f/sec|r", cd, 1 / cd);
    } else {
        BYTE *mv = *(BYTE **)(unit + UNIT_MOVE);
        if (!mv || (DWORD)(mv - (BYTE *)0x10000) > 0x7ffeffff)
            return false;
        float sp = -1;
        Game(RVA_MOVE_SPEED, mv, { (DWORD)&sp });
        if (!(sp >= 0 && sp < 10000))
            return false;
        sprintf_s(out, n, "|nMove speed: |cFF00FF00%.0f|r", sp);
    }
    return true;
}

// the worker's part: check once, then follow the switch
static void FollowTooltips() {
    static int checked;             // 1 checked out, 2 refused
    if (!g_getUi || checked == 2)
        return;
    bool on = g_shared->ttOn && !g_ttBad;
    if (on && !checked) {
        bool ok = FnStart(RVA_DAMAGE_UPDATE) && FnStart(RVA_ARMOR_UPDATE) && FnStart(RVA_TOOLTIP_SET) && FnStart(RVA_ATTACK_COOLDOWN) && FnStart(RVA_MOVE_SPEED)
            && GameVtable(RVA_DAMAGE_ICON_VT, { ICON_UPDATE }) && GameVtable(RVA_ARMOR_ICON_VT, { ICON_UPDATE });
        checked = ok ? 1 : 2;
        if (!ok) {
            g_shared->ttState = 3;
            Log("tooltips: refused (the icon updates, their vtables or the tooltip setter aren't where 1.28f has them)");
            return;
        }
    }
    if (checked && on != g_ttHooked && !SwapTooltips(on))
        checked = 2, g_shared->ttState = 3;
    else if (g_shared->ttState != 3)
        g_shared->ttState = g_ttHooked ? 1 : 0;
}

// -- the name tip over the unit under the mouse ---------------------------------------
// The game's CUnitTip (vtable +0xab2c00, RTTI): one of it, [+0xd328c4], made by +0x3c5f60 under the
// console; the hover code (+0x3c6662 / +0x3c684a / +0x3c998f, the hovered unit [+0xd32900]) fills it
// for a unit (+0x4057c0, ret 4) and shows it there through its vtable +0x68 ([+0x90] = 1 then vt+0x68
// at +0x405bea; the entry is CSimpleFrame's show +0x13c390, thiscall, ret 0); it's hidden with vt+0x64
// (+0x13b940). WFE's [UPGRADEDUI] ISHEROOVERHEADTIP off (0x10079a0e) hides it with vt+0x64 once, through
// the getter ([0x1013a9dc] = +0x3c5f60 on 1.28f, 0x1002a3e6). Here its vtable's +0x68 entry is ours
// (a data write, as the tooltips' entries): with utOn the show is dropped ([+0x90] left 0), else the
// game's own show. The vtable is CUnitTip's alone, so no other frame is touched. A tip shown at the
// moment goes with the game's next hide (the mouse leaving the unit).
static const DWORD RVA_UNITTIP_VT = 0xab2c00, UNITTIP_SHOW = 0x68, RVA_SIMPLEFRAME_SHOW = 0x13c390;
typedef int(__fastcall *ShowFn)(void *, int);     // 1 shown, 0 not (+0x13c41f / +0x13c426)
static bool g_utHooked;
static int __fastcall UnitTipShow(void *tip, int edx) {
    if (g_shared->utOn) {
        *(DWORD *)((BYTE *)tip + 0x90) = 0;     // not wanted shown: as the game's own hide leaves it
        static bool logged;
        if (!logged)
            logged = true, Log("unit names: the first name tip kept hidden (%p)", tip);
        return 0;
    }
    return ((ShowFn)(g_base + RVA_SIMPLEFRAME_SHOW))(tip, edx);
}
static bool SwapUnitTip(bool on) {
    if (on == g_utHooked)
        return true;
    DWORD *slot = (DWORD *)(g_base + RVA_UNITTIP_VT + UNITTIP_SHOW), game = (DWORD)(g_base + RVA_SIMPLEFRAME_SHOW), ours = (DWORD)UnitTipShow;
    if (*slot != (on ? game : ours)) {
        Log("unit names: vtable +%06lX entry +%X is %08lX, not the %s: left as it is", RVA_UNITTIP_VT, UNITTIP_SHOW, *slot, on ? "game's show" : "hook");
        if (!on)
            g_utHooked = false;
        return false;
    }
    DWORD old;
    if (!VirtualProtect(slot, 4, PAGE_READWRITE, &old))
        return false;
    InterlockedExchange((volatile LONG *)slot, (LONG)(on ? ours : game));
    VirtualProtect(slot, 4, old, &old);
    g_utHooked = on;
    Log(on ? "unit names: on (the name tip's show is ours: it stays hidden)" : "unit names: off (the name tip's show is the game's again)");
    return true;
}
// the worker's part: check once, then follow the switch
static void FollowUnitTip() {
    static int checked;             // 1 checked out, 2 refused
    if (!g_getUi || checked == 2)
        return;
    bool on = g_shared->utOn != 0;
    if (on && !checked) {
        char rtti[64] = "";
        RttiName((DWORD)(g_base + RVA_UNITTIP_VT), g_imageSize, rtti, sizeof(rtti));
        bool ok = FnStart(RVA_SIMPLEFRAME_SHOW) && GameVtable(RVA_UNITTIP_VT, { UNITTIP_SHOW }) && (!rtti[0] || !strcmp(rtti, ".?AVCUnitTip@@"));
        checked = ok ? 1 : 2;
        if (!ok) {
            g_shared->utState = 3;
            Log("unit names: refused (the name tip's vtable +%06lX isn't where 1.28f has it; RTTI '%s')", RVA_UNITTIP_VT, rtti);
            return;
        }
    }
    if (checked && on != g_utHooked && !SwapUnitTip(on))
        checked = 2, g_shared->utState = 3;
    else if (g_shared->utState != 3)
        g_shared->utState = g_utHooked ? 1 : 0;
}

// -- the damage feed -------------------------------------------------------------------
// Every damage to a unit goes through its vtable +0x120 (CUnit's +0x6cf530, the only pointer to
// it the slot +0xb68a34; 76 indirect callers: attacks, missiles, abilities, UnitDamageTarget
// +0x24ae80): thiscall(target, float *dealt, record, a3, a4), ret 0x10. It writes what was
// dealt (after armor and type; 0 to an invulnerable unit, +0x6cf553) to *dealt. The record (made
// by +0x6d6f80): the source unit [+0], its amount before armor [+0x10], the attack type bit
// [+0x14], flags [+0xc] (0x100 an attack), the damage type [+0x20]. Here the entry is ours (a
// data write, as the name tip's): the game's own runs first and changes nothing; then what it
// dealt is added to the source unit's owner, when the target is another player's. Names: each
// CPlayer [state+0x58+4i] (the slot byte [+0x30]) has its name as GetPlayerName (+0x233f70 ->
// +0x29a990) reads it: the string at +0x24, its text [[+0x24+8]+0x1c].
static const DWORD RVA_UNIT_DAMAGE = 0x6cf530, UNIT_DAMAGE_SLOT = 0x120, DMG_SOURCE = 0;
typedef void(__fastcall *UnitDamageFn)(void *, int, float *, BYTE *, DWORD, DWORD);
// The record as UnitDamageTarget (+0x24ae80) fills it through its ctor +0x6d6f80: [+4] the weapon type,
// [+0xc] 0x100 an attack | 1 ranged, [+0x14] 1 << the damage type, [+0x20] the attack type (written after).
// Each hit also goes into dmRing (layout 33) with the units' types; a type's name is looked up later on
// the game thread (DamageTypesPass), as GetUnitName (+0x236570) does it: +0x3782b0 fastcall(type, 0),
// the object data's "name" ("Default string" when it has none).
static const DWORD REC_WEAPON = 4, REC_FLAGS = 0xc, REC_AMOUNT = 0x10, REC_DMG_TYPE = 0x14, REC_ATK_TYPE = 0x20, RVA_OBJECT_NAME = 0x3782b0;
typedef const char *(__fastcall *ObjectNameFn)(DWORD, DWORD);
static void PlainName(const char *s, char *out, int n);
static void SkillName(const char *s, char *out, int n);
static bool g_dmHooked;
static DWORD g_dmPend[32];              // types seen, not named yet (the game thread's: the hook and the pass both run there)
static bool g_dmPendAb[32];             //   an ability's (its name cleaned of the editor's extras: SkillName)
static int g_dmPendN;
// name entry i: the first table, then the second (layout 34)
static DWORD &NameId(LONG i) { return i < DM_TYPES ? g_shared->dmTypeId[i] : g_shared->dmTypeId2[i - DM_TYPES]; }
static char *NameText(LONG i) { return i < DM_TYPES ? g_shared->dmTypeName[i] : g_shared->dmTypeName2[i - DM_TYPES]; }
static void DamageType(DWORD id, bool ability = false) {
    if (!id)
        return;
    LONG n = g_shared->dmTypeN;
    for (LONG i = 0; i < n && i < DM_NAMES; i++)
        if (NameId(i) == id)
            return;
    for (int i = 0; i < g_dmPendN; i++)
        if (g_dmPend[i] == id)
            return;
    if (n + g_dmPendN < DM_NAMES && g_dmPendN < 32)
        g_dmPendAb[g_dmPendN] = ability, g_dmPend[g_dmPendN++] = id;
}
// The ability a spell hit came from (layout 34). TWRPG's skills are the map's triggers: UnitDamageTarget
// with the hero as the source and damage type universal for all, so the record can't tell them apart.
//  1. The spell event it's dealt in: GetSpellAbilityId (+0x235000, cdecl, no arguments) reads the
//     running trigger's event from the game state's trigger context [state+0x1c] (+0x2135f0 makes it
//     when it's 0: not asked then): its stack slot 6 the event id (+0x235fc0: [ctx + 6*16 + 0x98]
//     entries at [+0x9c]), a spell event's (272-276, 289-293) data -> the ability's rawcode; else 0.
//  2. Else (a timer's or a missile's damage later on): the source's ability whose cooldown started
//     last, within 5 s: its ability chain ([unit+0x1dc], next [+0x24], as the hero buffs walk it),
//     cooling = flags [+0x20] 0x200 without 0x400, the timer at +0xd0 (left vt+0x18, full vt+0x10),
//     as the cooldowns read them. Kept for 100 ms per unit (a burst of hits). All reads.
static const DWORD RVA_SPELL_ABILITY_ID = 0x235000, STATE_TRIGGER_CTX = 0x1c;
static const float LAST_CAST_SECS = 5;     // (was 30: the user, 2026-12-26: damage credited to a skill not used)
static DWORD SpellNow() {
    BYTE *state = *(BYTE **)(g_base + RVA_PLAYERS);
    if (!state || !*(DWORD *)(state + STATE_TRIGGER_CTX))
        return 0;
    return GameCall(g_base + RVA_SPELL_ABILITY_ID, 0, 0, 0, nullptr);
}
static DWORD LastCast(BYTE *u) {
    static BYTE *unit;
    static DWORD at, id;
    DWORD now = GetTickCount();
    if (u == unit && now - at < 100)
        return id;
    unit = u, at = now, id = 0;
    float best = LAST_CAST_SECS;
    const DWORD *pair = (DWORD *)(u + UNIT_ABILITIES);
    for (int k = 0; pair && k < 64; k++) {
        BYTE *a = PairObject(pair);
        if (!a || *(DWORD *)a < (DWORD)g_base || *(DWORD *)a - (DWORD)g_base >= g_imageSize)
            break;
        pair = (DWORD *)(a + ABILITY_NEXT);
        DWORD fl = *(DWORD *)(a + 0x20), aid = *(DWORD *)(a + 0x34);
        if (!(fl & 0x200) || (fl & 0x400) || (aid >> 24) == 'B')
            continue;                           // not cooling down, or a buff (the same chain)
        float left = TimerValue(a + 0xd0, 0x18), total = TimerValue(a + 0xd0, 0x10), ran = total - left;
        if (total > 0 && ran >= 0 && ran < best)
            best = ran, id = aid;
    }
    return id;
}
// What a hit is credited to beyond the spell event (DMA_TIMER / ONHIT / WHENHIT; all reads, the game thread's):
//  - a hit dealt while another's damage runs (+6cf530 for the outer hit: the map's damage triggers run inside
//    it): your own hit's -> on hit, with the outer's ability (an attack's: 0); someone else's on you -> a reaction
//  - a map timer's callback: CTimerWar3's event entry (vtable +a8efb4 slot +0xc = +2727e0, thiscall(timer, event)
//    ret 4; 0x80204 its expiry, 0x80272 too: both run +272860, which fires the timer's trigger [+0x40]) is ours,
//    noting the timer running. A timer started (+27c160) where a cause is known (a spell event, a hit being
//    dealt, a timer of its own) keeps it, so its callbacks' hits (a damage over time, a missile) are that spell's;
//    one started with none forgets what it had (TimerUtils' recycled timers). Restarted from its own callback: kept.
struct DmCause { DWORD ab; BYTE how, attack, from, hit; };      // hit: an outer hit's cause (resolved per hit)
struct DmTimer { void *timer; DWORD at; float timeout; DmCause cause; BYTE known, periodic; };
static const int DM_TIMERS = 4096, DM_DEPTH = 8;
static DmTimer g_dmTimers[DM_TIMERS];
static void *g_dmRunTimer;              // the map timer whose callback runs (0 none)
static DmCause g_dmStack[DM_DEPTH];     // the hits being dealt, outermost first
static int g_dmDepth;
static DmTimer *DmTimerOf(void *timer, bool make) {
    if (!timer)
        return nullptr;
    DWORD h = ((DWORD)timer >> 3) * 2654435761u >> 20;         // 12 bits
    DmTimer *free = nullptr, *old = nullptr, *oldBare = nullptr;
    for (int k = 0; k < 16; k++) {
        DmTimer &t = g_dmTimers[(h + k) & (DM_TIMERS - 1)];
        if (t.timer == timer)
            return &t;
        if (!t.timer && !free)
            free = &t;
        if (!old || (LONG)(t.at - old->at) < 0)
            old = &t;
        if (!t.known && (!oldBare || (LONG)(t.at - oldBare->at) < 0))
            oldBare = &t;
    }
    if (!make)
        return nullptr;
    DmTimer *t = free ? free : oldBare ? oldBare : old;         // a timer with no cause goes first
    *t = {};
    t->timer = timer;
    return t;
}
// an outer hit's cause for a hit of player `from` dealt inside it
static bool FromHit(const DmCause &o, int from, DmCause *c) {
    if (o.from == from) {
        if (!o.attack && !o.ab)
            return false;                       // inside your own hit of no known cause: no help
        c->ab = o.attack ? 0 : o.ab, c->how = o.how == DMA_COOLDOWN ? DMA_COOLDOWN : DMA_ONHIT;
        return true;
    }
    if (o.from > 15)
        return false;
    c->ab = 0, c->how = DMA_WHENHIT;
    return true;
}
// the cause the running timer was started with
static bool TimerCause(int from, DmCause *c) {
    DmTimer *t = DmTimerOf(g_dmRunTimer, false);
    if (!t || !t->known)
        return false;
    if (t->cause.hit)
        return FromHit(t->cause, from, c);
    c->ab = t->cause.ab, c->how = t->cause.how == DMA_COOLDOWN ? DMA_COOLDOWN : DMA_TIMER;
    return true;
}
// a hit's cause, before the game deals it (what runs inside sees it as the hit being dealt)
static DmCause HitCause(BYTE *rec) {
    DmCause c = { 0, DMA_NONE, 0, 0xff, 0 };
    BYTE *src = rec ? *(BYTE **)(rec + DMG_SOURCE) : nullptr;
    if (!IsUnit(src))
        return c;
    int from = *(int *)(src + UNIT_OWNER);
    c.from = from >= 0 && from <= 15 ? (BYTE)from : 0xff;
    if (*(DWORD *)(rec + REC_FLAGS) & 0x100) {
        c.attack = 1;
        return c;
    }
    if (from < 0 || from > 11)
        return c;                               // the creeps' spells are just their unit's
    __try {
        if ((c.ab = SpellNow()) != 0)
            c.how = DMA_EVENT;
        else if (g_dmDepth > 0 && FromHit(g_dmStack[min(g_dmDepth, DM_DEPTH) - 1], from, &c))
            ;
        else if (TimerCause(from, &c))
            ;
        else if ((c.ab = LastCast(src)) != 0)
            c.how = DMA_COOLDOWN;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        c.ab = 0, c.how = DMA_NONE;
    }
    return c;
}
// a map timer (re)started: the cause known now, else the running timer's (TimerStartHook, the game thread)
static void DamageTimerStarted(void *timer, float timeout, int periodic, DWORD now) {
    DmTimer *t = DmTimerOf(timer, true);
    if (!t)
        return;
    DWORD ab = SpellNow();
    DmTimer *run = timer != g_dmRunTimer ? DmTimerOf(g_dmRunTimer, false) : nullptr;
    if (ab)
        t->cause = { ab, DMA_EVENT, 0, 0xff, 0 }, t->known = 1;
    else if (g_dmDepth > 0)
        t->cause = g_dmStack[min(g_dmDepth, DM_DEPTH) - 1], t->cause.hit = 1, t->known = 1;
    else if (run && run->known)
        t->cause = run->cause, t->known = 1;
    else if (timer != g_dmRunTimer)
        t->known = 0;                           // (restarted from its own callback: it keeps its own)
    t->at = now, t->timeout = timeout, t->periodic = periodic ? 1 : 0;
    static int logs;
    if (t->known && logs < 3)
        logs++, Log("damage: a %.2f s %s map timer started %s: its hits go to '%s'", timeout, periodic ? "periodic" : "one-shot",
                    ab ? "in a spell event" : g_dmDepth > 0 ? "while a hit was dealt" : "from another such timer", t->cause.ab ? IdText(t->cause.ab).s : "(an attack)");
}
// the running trigger's event id (the trigger context's slot 6 top, as +2bb780 reads it), 0 none
static DWORD EventNow() {
    BYTE *state = *(BYTE **)(g_base + RVA_PLAYERS), *ctx = state ? *(BYTE **)(state + STATE_TRIGGER_CTX) : nullptr;
    if (!ctx)
        return 0;
    int n = *(int *)(ctx + 6 * 16 + 0x98);
    DWORD *a = *(DWORD **)(ctx + 6 * 16 + 0x9c);
    return n > 0 && n < 256 && a ? a[n - 1] : 0;
}
// the first spell hits no cause was found for: where they were dealt (what to follow next)
static void NoCauseLog(BYTE *src, const DmCause &c, DWORD now) {
    static int logs;
    if (logs >= 6)
        return;
    logs++;
    char tm[160] = "no map timer running";
    if (g_dmRunTimer) {
        DmTimer *t = DmTimerOf(g_dmRunTimer, false);
        if (t)
            sprintf_s(tm, "in a %.2f s %s map timer started %.1f s before with no spell", t->timeout, t->periodic ? "periodic" : "one-shot", (now - t->at) / 1000.0);
        else
            sprintf_s(tm, "in a map timer started before the feed was on (or not by +27C160)");
    }
    Log("damage: a spell hit with no cause of its own (%s '%s'): trigger event %lu, %s, %d hits deep; %s", (*(DWORD *)(src + 0x30) >> 24) - 'A' < 26 ? "hero" : "unit",
        IdText(*(DWORD *)(src + 0x30)).s, EventNow(), tm, g_dmDepth, c.how == DMA_COOLDOWN ? "guessed by the last cooldown" : "nothing cooling down either");
}
static void DamageSeen(BYTE *target, BYTE *rec, float dealt, const DmCause &c) {
    if (!(dealt > 0 && dealt < 1e12f) || !rec)
        return;
    BYTE *src = *(BYTE **)(rec + DMG_SOURCE);
    if (!IsUnit(src) || !IsUnit(target))
        return;
    int from = *(int *)(src + UNIT_OWNER), to = *(int *)(target + UNIT_OWNER);
    PvHit(src, target, dealt, c.ab, (*(DWORD *)(rec + REC_FLAGS) & 0x100) != 0);     // (every hit: a spell's dummies are neutral)
    if (from < 0 || from > 15 || to < 0 || to > 15 || from == to || from > 11 && to > 11)
        return;                             // one side a player: 12-15 are the neutrals (the creeps among themselves aren't anyone's)
    if (from <= 11) {                       // dealt: players only (the creeps' "Player 13" row, the user's screenshot)
        g_shared->dmTotal[from] += dealt;
        g_shared->dmHits[from]++;
        InterlockedIncrement(&g_shared->dmSeq);
    }
    LONG n = g_shared->dmRingSeq;
    DmHit &h = g_shared->dmRing[n & (DM_RING - 1)];
    DWORD st = *(DWORD *)(src + 0x30), tt = *(DWORD *)(target + 0x30), fl = *(DWORD *)(rec + REC_FLAGS), dm = *(DWORD *)(rec + REC_DMG_TYPE);
    h.amount = dealt, h.srcType = st, h.tgtType = tt, h.target = (DWORD)target;
    h.from = (BYTE)from, h.to = (BYTE)to;
    h.flags = (fl & 0x100 ? DMH_ATTACK : 0) | (fl & 1 ? DMH_RANGED : 0) | ((st >> 24) - 'A' < 26 ? DMH_SRC_HERO : 0) | ((tt >> 24) - 'A' < 26 ? DMH_TGT_HERO : 0);
    unsigned long bit;
    h.dmgType = dm && !(dm & (dm - 1)) && _BitScanForward(&bit, dm) ? (BYTE)bit : 0xff;
    h.atkType = (BYTE)*(DWORD *)(rec + REC_ATK_TYPE), h.weapon = (BYTE)*(DWORD *)(rec + REC_WEAPON);
    bool spell = !(fl & 0x100) && from <= 11;   // a player's spell (the creeps' are just their unit's)
    DWORD ab = spell ? c.ab : 0;
    h.how = spell ? c.how : DMA_NONE;
    g_shared->dmRingAbility[n & (DM_RING - 1)] = ab;
    InterlockedExchange(&g_shared->dmRingSeq, n + 1);
    DamageType(st), DamageType(tt), DamageType(ab, true);
    static int abLogs[6];
    static const char *const HOW[6] = { "not found", "the spell event it was dealt in", "the source's last cooldown", "the map timer it was dealt in, started in that spell",
                                        "dealt inside your own hit's damage: an on-hit effect", "dealt inside a hit on your unit: a reaction" };
    if (h.how < 6 && abLogs[h.how] < 3)
        abLogs[h.how]++, Log("damage: a spell hit's ability: '%s' (%s), from player %d's '%s'", ab ? IdText(ab).s : "", fl & 0x100 ? "an attack" : HOW[h.how], from, IdText(st).s);
    if (spell && (h.how == DMA_COOLDOWN || h.how == DMA_NONE))
        NoCauseLog(src, c, GetTickCount());
    static bool deep;
    if (!deep && g_dmDepth > 0)
        deep = true, Log("damage: a hit dealt while another's damage ran (%d deep): the map's damage triggers run inside it", g_dmDepth);
    static int logs;
    if (logs < 3)
        logs++, Log("damage: player %d's unit %p dealt %.1f to player %d's %p (before armor %.1f, flags %lX, damage type %u, attack type %u, weapon %u)", from, src, dealt, to, target,
                    *(float *)(rec + REC_AMOUNT), fl, h.dmgType, h.atkType, h.weapon);
}
// A skill's name as the player sees it (the user, 2026-12-26: the meter showed the editor's names, extras and
// all). The command card's buttons have it ([button+0x190] the button data, its name +0x2c as the pings read
// it; its ability [+0x6d4], the rawcode [+0x34]): learned there while the feed is on, from any player's unit
// selected (yours, an ally's on its card). A name already given gets a second entry, the companion keeps the
// last. An ability never seen on a card keeps the object data's name, cleaned (SkillName).
struct BtnName { DWORD id; char name[32]; BYTE given; };
static BtnName g_btnNames[64];
static int g_btnNext;
static BtnName *ButtonName(DWORD id) {
    for (auto &b : g_btnNames)
        if (b.id == id)
            return &b;
    return nullptr;
}
static void AppendName(DWORD id, const char *name) {
    LONG n = g_shared->dmTypeN;
    if (n >= DM_NAMES)
        return;
    NameId(n) = id;
    strncpy_s(NameText(n), 32, name, _TRUNCATE);
    InterlockedExchange(&g_shared->dmTypeN, n + 1);
}
static void LearnButtons(BYTE *ui) {
    static int logs;
    for (DWORD slot = 0; slot < 12; slot++) {
        BYTE *btn = SlotButton(ui, slot), *data = btn ? *(BYTE **)(btn + 0x190) : nullptr;
        BYTE *ab = data && PageIs(data + DATA_ABILITY, READ) ? *(BYTE **)(data + DATA_ABILITY) : nullptr;
        if (!ab || !PageIs(ab + 0x34, READ) || !PageIs(data + DATA_NAME, READ))
            continue;
        DWORD id = *(DWORD *)(ab + 0x34);
        if ((id >> 24) < 'A' || (id >> 24) > 'z')
            continue;
        char name[32];
        SkillName((const char *)(data + DATA_NAME), name, sizeof(name));
        if (!name[0])
            continue;
        BtnName *b = ButtonName(id);
        if (b && !strcmp(b->name, name))
            continue;
        if (!b)
            b = &g_btnNames[g_btnNext], g_btnNext = (g_btnNext + 1) % 64;
        b->id = id, b->given = 0;
        strcpy_s(b->name, name);
        if (logs < 12)
            logs++, Log("damage: '%s' is '%s' on its button", IdText(id).s, name);
    }
    // a skill named before its button was seen: named again
    LONG n = g_shared->dmTypeN;
    for (auto &b : g_btnNames) {
        if (!b.id || b.given)
            continue;
        for (LONG i = n - 1; i >= 0; i--)
            if (NameId(i) == b.id) {
                if (strcmp(NameText(i), b.name))
                    AppendName(b.id, b.name);
                b.given = 1;
                break;
            }
    }
}
// on the game thread: the types seen since, named (GetUnitName's lookup; a skill: its button's name when seen)
static void DamageTypesPass() {
    static int logs;
    static DWORD learnAt;
    DWORD now = GetTickCount();
    if (g_shared->dmOn && now - learnAt >= 500 && g_shared->dmSelOwner >= 0 && g_shared->dmSelOwner <= 11) {
        learnAt = now;
        __try {
            if (BYTE *ui = (BYTE *)GameUi())
                LearnButtons(ui);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }
    while (g_dmPendN > 0) {
        --g_dmPendN;
        DWORD id = g_dmPend[g_dmPendN];
        bool ability = g_dmPendAb[g_dmPendN];
        LONG n = g_shared->dmTypeN;
        if (n >= DM_NAMES)
            break;
        char name[32] = "";
        BtnName *b = ability ? ButtonName(id) : nullptr;
        if (b)
            strcpy_s(name, b->name), b->given = 1;
        else
            __try {
                const char *s = ((ObjectNameFn)(g_base + RVA_OBJECT_NAME))(id, 0);
                if (s && strcmp(s, "Default string"))
                    (ability ? SkillName : PlainName)(s, name, sizeof(name));
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                name[0] = 0;
            }
        AppendName(id, name);
        if (logs < 10)
            logs++, Log("damage: '%s' (%s) is named '%s'%s", IdText(id).s, ability ? "an ability" : "a unit type", name, b ? " (its button)" : "");
    }
}
static void __fastcall UnitDamage(void *target, int edx, float *dealt, BYTE *rec, DWORD a3, DWORD a4) {
    DmCause c = { 0, DMA_NONE, 0, 0xff, 0 };
    bool pushed = false;
    if (g_shared->dmOn)
        __try {
            c = HitCause(rec);
            if (g_dmDepth < DM_DEPTH)
                g_dmStack[g_dmDepth] = c;
            g_dmDepth++, pushed = true;         // what the game runs inside (its damage triggers) sees this hit
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    ((UnitDamageFn)(g_base + RVA_UNIT_DAMAGE))(target, edx, dealt, rec, a3, a4);
    if (pushed)
        g_dmDepth--;
    if (g_shared->dmOn)
        __try {
            DamageSeen((BYTE *)target, rec, dealt ? *dealt : 0, c);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
}
// CTimerWar3's event entry: the game's, with the timer noted as running (its callback's hits, timers)
static const DWORD RVA_TIMER_VT = 0xa8efb4, TIMER_EVENT_SLOT = 0x0c, RVA_TIMER_EVENT = 0x2727e0;
typedef int(__fastcall *AgentEventFn)(void *, int, void *);
static bool g_dmTmHooked;
static int __fastcall TimerEvent(void *timer, int edx, void *ev) {
    void *was = g_dmRunTimer;
    g_dmRunTimer = timer;
    int r = ((AgentEventFn)(g_base + RVA_TIMER_EVENT))(timer, edx, ev);
    g_dmRunTimer = was;
    return r;
}
static bool SwapTimerEvent(bool on) {
    if (on == g_dmTmHooked)
        return true;
    DWORD *slot = (DWORD *)(g_base + RVA_TIMER_VT + TIMER_EVENT_SLOT), game = (DWORD)(g_base + RVA_TIMER_EVENT), ours = (DWORD)TimerEvent;
    if (*slot != (on ? game : ours)) {
        Log("damage: the map timers' vtable +%06lX entry +%X is %08lX, not the %s: left as it is", RVA_TIMER_VT, TIMER_EVENT_SLOT, *slot, on ? "game's" : "hook");
        if (!on)
            g_dmTmHooked = false;
        return false;
    }
    DWORD old;
    if (!VirtualProtect(slot, 4, PAGE_READWRITE, &old))
        return false;
    InterlockedExchange((volatile LONG *)slot, (LONG)(on ? ours : game));
    VirtualProtect(slot, 4, old, &old);
    g_dmTmHooked = on;
    Log(on ? "damage: map timers followed (CTimerWar3's event entry is ours: a timer started in a spell gives its hits that spell)"
           : "damage: map timers no longer followed (the entry is the game's again)");
    return true;
}
static bool SwapUnitDamage(bool on) {
    if (on == g_dmHooked)
        return true;
    DWORD *slot = (DWORD *)(g_base + RVA_UNIT_VT + UNIT_DAMAGE_SLOT), game = (DWORD)(g_base + RVA_UNIT_DAMAGE), ours = (DWORD)UnitDamage;
    if (*slot != (on ? game : ours)) {
        Log("damage: vtable +%06lX entry +%X is %08lX, not the %s: left as it is", RVA_UNIT_VT, UNIT_DAMAGE_SLOT, *slot, on ? "game's damage" : "hook");
        if (!on)
            g_dmHooked = false;
        return false;
    }
    DWORD old;
    if (!VirtualProtect(slot, 4, PAGE_READWRITE, &old))
        return false;
    InterlockedExchange((volatile LONG *)slot, (LONG)(on ? ours : game));
    VirtualProtect(slot, 4, old, &old);
    g_dmHooked = on;
    Log(on ? "damage: on (CUnit's damage entry is ours: each hit is counted after the game's own)" : "damage: off (the entry is the game's again)");
    return true;
}
// a name with the game's codes taken out: |cAARRGGBB, |r, |n (a space), || (a |)
static void PlainName(const char *s, char *out, int n) {
    int o = 0;
    for (int i = 0; s[i] && o < n - 1; i++) {
        if (s[i] == '|' && (s[i + 1] == 'c' || s[i + 1] == 'C')) {
            int k = 2;
            while (k < 10 && isxdigit((unsigned char)s[i + k]))
                k++;
            if (k == 10) {
                i += 9;
                continue;
            }
        }
        if (s[i] == '|' && (s[i + 1] == 'r' || s[i + 1] == 'R')) {
            i++;
            continue;
        }
        if (s[i] == '|' && (s[i + 1] == 'n' || s[i + 1] == 'N')) {
            out[o++] = ' ', i++;
            continue;
        }
        if (s[i] == '|' && s[i + 1] == '|')
            i++;
        out[o++] = s[i];
    }
    while (o && out[o - 1] == ' ')
        o--;
    out[o] = 0;
}
// An ability's name without what the editor's object names carry (the user, 2026-12-26): the level and the hotkey a
// button's title has ("Holy Light - [Level 2]", "Fire Bolt (Q)"), a trailing note in brackets ("Nova (Hero)",
// "Strike [dummy]") and the word dummy; "" stays "" (a name of only that keeps itself)
static bool WordAt(const char *s, const char *w) { return !_strnicmp(s, w, strlen(w)); }
static void SkillName(const char *s, char *out, int n) {
    char t[64];
    PlainName(s, t, sizeof(t));
    char keep[64];
    strcpy_s(keep, t);
    for (char *p = t; *p; p++)                  // " - [Level 2]", " [Level 2]", " (Level 2)", " - Level 2", " Lv. 2"
        if (p > t && p[-1] == ' ' && (WordAt(p, "- [level") || WordAt(p, "[level") || WordAt(p, "(level") || WordAt(p, "- level") || WordAt(p, "[lv") || WordAt(p, "(lv") || WordAt(p, "lv.") || WordAt(p, "- lv"))) {
            p[-1] = 0;
            break;
        }
    for (bool cut = true; cut;) {
        cut = false;
        size_t L = strlen(t);
        while (L && (t[L - 1] == ' ' || t[L - 1] == '-' || t[L - 1] == ':'))
            t[--L] = 0;
        if (L && (t[L - 1] == ')' || t[L - 1] == ']')) {    // a trailing (note) / [note]
            char open = t[L - 1] == ')' ? '(' : '[';
            char *o = strrchr(t, open);
            if (o && o > t)
                *o = 0, cut = true;
        } else if (L > 6 && !_stricmp(t + L - 6, " dummy"))
            t[L - 6] = 0, cut = true;
    }
    if (WordAt(t, "dummy ") && t[6])
        memmove(t, t + 6, strlen(t + 6) + 1);
    if (!t[0])
        strcpy_s(t, keep);
    strncpy_s(out, n, t, _TRUNCATE);
}
// The players' names, as GetPlayerName reads them now (every 2 s while on): the map renames players
// with SetPlayerName (+0x246550 writes the same string), as its -convert does (you take a save's
// owner's name, the user's word 2026-10-29: so a name kept from the game's start, or your Battle.net
// account, would be the wrong one). The colour: CPlayer [+0x264], as GetPlayerColor (+0x233ed0) gives it.
// (PLAYER_COLOUR: as the health bar colours read it)
static void DamageNames() {
    // the first reads logged (the user's first game showed "Player N" for everyone): the names found,
    // and for an empty slot where the chain stopped (player, its slot byte, the string, its text)
    static int logs;
    char b[1400];
    int o = 0;
    __try {
        BYTE *state = *(BYTE **)(g_base + RVA_PLAYERS);
        int n = state ? *(int *)(state + 0x54) : 0;
        g_shared->dmLocal = -1;
        if (state) {
            BYTE *dummy;
            g_shared->dmLocal = LocalPlayer(&dummy);
        }
        for (int i = 0; i < 16; i++) {
            BYTE *pl = i < n && n <= 32 ? *(BYTE **)(state + 0x58 + 4 * i) : nullptr;
            if (pl && pl[0x30] != i)
                pl = nullptr;
            int colour = pl ? *(int *)(pl + PLAYER_COLOUR) : -1;
            g_shared->dmColour[i] = colour >= 0 && colour < 24 ? colour : -1;
            BYTE *str = pl ? *(BYTE **)(pl + 0x24 + 8) : nullptr;
            const char *name = str ? *(const char **)(str + 0x1c) : nullptr;
            if (name)
                PlainName(name, g_shared->dmName[i], sizeof(g_shared->dmName[i]));
            else
                g_shared->dmName[i][0] = 0;
            // logged: the name shown, and the game's own (codes and all) when that's another
            if (logs < 2 && pl && o < (int)sizeof(b) - 120) {
                char raw[40] = "";
                if (name)
                    strncpy_s(raw, name, _TRUNCATE);
                if (g_shared->dmName[i][0])
                    o += sprintf_s(b + o, sizeof(b) - o, strcmp(raw, g_shared->dmName[i]) ? " %d '%s' (the game's '%s')" : " %d '%s'", i, g_shared->dmName[i], raw);
                else
                    o += sprintf_s(b + o, sizeof(b) - o, " %d (empty: player %p slot %u, string %p, text %p '%s')", i, pl, pl[0x30], *(BYTE **)(pl + 0x2c), (void *)name, raw);
            }
        }
        if (logs < 2 && state && n > 0 && GameUi())     // in a game only (at the menu and in the lobby the names said nothing)
            logs++, Log("damage: player names (%d players, state %p, you %d):%s", n, state, g_shared->dmLocal, o ? b : " none");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (logs < 2)
            logs++, Log("damage: reading the player names faulted (after:%s)", o ? b : " none");
    }
}
// your selection's active unit (a reader's "this target" filter), read by the worker
static void DamageSelection() {
    BYTE *unit = nullptr;
    __try {
        BYTE *state;
        int local = LocalPlayer(&state);
        BYTE *player = local >= 0 ? *(BYTE **)(state + 0x58 + 4 * local) : nullptr, *sel = player ? *(BYTE **)(player + SEL_PLAYER_SELECTION) : nullptr;
        unit = sel ? *(BYTE **)(sel + SEL_ACTIVE) : nullptr;
        if (!IsUnit(unit))
            unit = nullptr;
        g_shared->dmSelType = unit ? *(DWORD *)(unit + 0x30) : 0, g_shared->dmSelOwner = unit ? *(int *)(unit + UNIT_OWNER) : -1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        unit = nullptr;
    }
    g_shared->dmSelUnit = (DWORD)unit;
}

// -- the map's text lines (a cross-check of the damage feed with the map's own total) ----------
// DisplayTextToPlayer (+0x22ff30), DisplayTimedTextFromPlayer (+0x22ffe0) and DisplayTimedTextToPlayer
// (+0x2300c0) check the player is you (+0x299400), then each calls the game UI's text line +0x3a8eb0
// thiscall(ui, float x, float y, const char *text, float secs, DWORD colour), ret 0x14 (its only 3
// callers: +0x22ffd3, +0x23009d, +0x230123). While the feed is on those calls are pointed at
// MapTextHook: the game's own first, then the line is kept in mtText (the codes out) and the first
// ones logged, so the map's damage line can be found (TWRPG's damage ability: "text shown in the
// game, not the chat", the user's word). Rewritten on the game thread, put back off and on unload.
static const DWORD RVA_UI_TEXT = 0x3a8eb0, MT_SITES[3] = { 0x22ffd3, 0x23009d, 0x230123 };
typedef void(__fastcall *UiTextFn)(void *, int, float, float, const char *, float, DWORD);
static bool g_mtHooked, g_mtBad;
static void __fastcall MapTextHook(void *ui, int edx, float x, float y, const char *text, float secs, DWORD colour) {
    ((UiTextFn)(g_base + RVA_UI_TEXT))(ui, edx, x, y, text, secs, colour);
    __try {
        if (!text || !text[0])
            return;
        LONG n = g_shared->mtSeq;
        char *line = g_shared->mtText[n & 7];
        PlainName(text, line, 128);
        InterlockedExchange(&g_shared->mtSeq, n + 1);
        // logged: the first 20, and up to 40 that say damage (the map's total, to find its form)
        static int logs, dmgLogs;
        char low[128];
        strcpy_s(low, line), _strlwr_s(low);
        bool dmg = strstr(low, "damage") || strstr(low, "dmg") || strstr(low, "dps");
        if (dmg ? dmgLogs++ < 40 : logs++ < 20)
            Log("map text: '%s' (%.1f s)", line, secs);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
static bool MapTextSites(bool on) {
    const BYTE *from = on ? g_base + RVA_UI_TEXT : (BYTE *)MapTextHook, *to = on ? (BYTE *)MapTextHook : g_base + RVA_UI_TEXT;
    for (DWORD rva : MT_SITES) {
        BYTE *site = g_base + rva;
        if (site[0] != 0xE8 || SiteTarget(site) != from && SiteTarget(site) != to) {
            Log("map text: the call at +%06lX isn't the game's to its text line (+%06lX): left as it is", rva, RVA_UI_TEXT);
            return false;
        }
    }
    for (DWORD rva : MT_SITES) {
        BYTE *site = g_base + rva;
        LONG rel = (LONG)(to - (site + 5));
        if (SiteTarget(site) != to && !WriteCode(site + 1, (const BYTE *)&rel, 4)) {
            Log("map text: writing the call at +%06lX failed", rva);
            return false;
        }
    }
    g_mtHooked = on;
    Log(on ? "map text: on (the 3 DisplayText natives' lines are read)" : "map text: off (the calls are the game's again)");
    return true;
}
// on the game thread: with the damage feed
static void MapTextPass() {
    bool on = g_shared->dmOn && !g_mtBad;
    if (on != g_mtHooked && (!on || FnStart(RVA_UI_TEXT)) && !MapTextSites(on))
        g_mtBad = true;
}

// the worker's part: check once, then follow the switch
static void FollowDamage(DWORD now) {
    static int checked;             // 1 checked out, 2 refused
    static DWORD namesAt;
    if (!g_getUi || checked == 2)
        return;
    bool on = g_shared->dmOn != 0;
    if (on && !checked) {
        char rtti[64] = "";
        RttiName((DWORD)(g_base + RVA_UNIT_VT), g_imageSize, rtti, sizeof(rtti));
        BYTE *f = g_base + RVA_UNIT_DAMAGE;
        bool ok = FnStart(RVA_UNIT_DAMAGE) && GameVtable(RVA_UNIT_VT, { UNIT_DAMAGE_SLOT }) && (!rtti[0] || !strcmp(rtti, ".?AVCUnit@@"))
            && f[0] == 0x55 && f[1] == 0x8B && f[2] == 0xEC;     // push ebp; mov ebp, esp (as 1.28f has it)
        checked = ok ? 1 : 2;
        if (!ok) {
            g_shared->dmState = 3;
            Log("damage: refused (CUnit's vtable +%06lX / its damage +%06lX aren't where 1.28f has them; RTTI '%s')", RVA_UNIT_VT, RVA_UNIT_DAMAGE, rtti);
            return;
        }
    }
    if (on && now - namesAt >= 2000)
        namesAt = now, DamageNames();
    if (on)
        DamageSelection();
    if (checked && on != g_dmHooked && !SwapUnitDamage(on))
        checked = 2, g_shared->dmState = 3;
    else if (g_shared->dmState != 3)
        g_shared->dmState = g_dmHooked ? 1 : 0;
    // the map timers (the spells they were started in): refused, the feed goes on without them
    static int timers;              // 1 checked out, 2 refused
    if (checked == 1 && on && !timers) {
        char rtti[64] = "";
        RttiName((DWORD)(g_base + RVA_TIMER_VT), g_imageSize, rtti, sizeof(rtti));
        BYTE *f = g_base + RVA_TIMER_EVENT;
        timers = FnStart(RVA_TIMER_EVENT) && GameVtable(RVA_TIMER_VT, { TIMER_EVENT_SLOT }) && (!rtti[0] || !strcmp(rtti, ".?AVCTimerWar3@@"))
            && !memcmp(f, "\x55\x8B\xEC\x56\x8B\xF1", 6) ? 1 : 2;     // push ebp; mov ebp, esp; push esi; mov esi, ecx
        if (timers == 2)
            Log("damage: the map timers' entry (+%06lX in vtable +%06lX) isn't as 1.28f has it (RTTI '%s'): spells' timers not followed", RVA_TIMER_EVENT, RVA_TIMER_VT, rtti);
    }
    if (timers == 1 && on != g_dmTmHooked && !SwapTimerEvent(on))
        timers = 2;
}

// -- widescreen, FPS unlock, the multiboard ----------------------------------------
// Ported from WFE's 1.28f branches (each address re-checked against WFEDll:
// the tables at 0x10073232, 0x10035715, 0x10070429, 0x1006ff59, 0x1001fec2
// are the `cmp build, 0x1e00; je` ones). All three run on the game thread.

// a game function the module calls: code, right after padding or a ret
static bool FnStart(DWORD rva) {
    BYTE *f = g_base + rva;
    if (!IsGameCode(f) || !PageIs(f - 3, EXEC))
        return false;
    return f[-1] == 0xCC || f[-1] == 0x90 || f[-1] == 0xC3 || (f[-3] == 0xC2 && f[-1] == 0);
}

// Widescreen, as WFE's WIDESCREEN does it on 1.28f (read in the game's
// Game.dll, 2026-10-26): WFE detours the game's perspective projection
// +0x1554f0 (__fastcall(matrix, 0, float fov, float aspect, near, far), ret
// 0x10; WFE's [0x1013a1c8], its 0x1001b8fe for build 0x1E00) with 0x1001b430,
// which builds the same matrix but with the horizontal scale m[0] divided by
// k = 0.75 * width / height of the game window's client area (1 at 4:3): the
// world isn't stretched sideways on a wide screen, you see more of it. Here
// the game's only call to it (+0x1e0829, the camera's update) is pointed at
// ProjHook instead, on the game thread, and back when it's turned off or on
// unload: the game's own function runs, then m[0] /= k. k follows the window
// size. The 2D UI stays the game's 4:3 one stretched to the window, as with
// WFE's WIDESCREEN alone.
// (The setter +0x16f6b0 this used before, WFE's [0x1013ce08] / 0x100665a0, is
// WFE's MOUSELOCK: in Game.dll it's ClipCursor on the game window.)
static const DWORD RVA_PROJECTION = 0x1554f0, RVA_PROJECTION_CALL = 0x1e0829;

typedef void(__fastcall *ProjFn)(float *, int, float, float, float, float);

static volatile float g_wsK;    // the horizontal squeeze while it's on (0 = off)
static bool g_wsApplied;        // the call points at ProjHook
static bool g_wsBad;            // refused for good

// As WFE's 0x1001b430 and RenderEdge_Widescreen (the user's mix file, the same
// matrix): the world's horizontal scale m[0] divided by k = 0.75 * W/H of the
// window, whatever aspect the game passes (it's built for 4:3).
static volatile LONG g_wsLogged;
static void __fastcall ProjHook(float *m, int edx, float fov, float aspect, float zn, float zf) {
    ((ProjFn)(g_base + RVA_PROJECTION))(m, edx, fov, aspect, zn, zf);
    float k = g_wsK;
    if (!InterlockedExchange(&g_wsLogged, 1))
        Log("widescreen: the first projection: the game's aspect argument %.4f, m[0] / %.4f", aspect, k);
    if (k > 0.25f && k < 4)
        m[0] /= k;
}

// the call to the projection: to ProjHook, or back to the game's. false: it isn't what it should be
static bool PointProjection(bool hook) {
    BYTE *site = g_base + RVA_PROJECTION_CALL;
    const BYTE *game = g_base + RVA_PROJECTION, *to = hook ? (const BYTE *)ProjHook : game;
    if (site[0] != 0xE8 || (SiteTarget(site) != game && SiteTarget(site) != (const BYTE *)ProjHook)) {
        Log("widescreen: the call at +%06lX isn't the game's call to its projection +%06lX: left alone", RVA_PROJECTION_CALL, RVA_PROJECTION);
        return false;
    }
    if (SiteTarget(site) == to)
        return true;
    LONG rel = (LONG)(to - (site + 5));
    if (!WriteCode(site + 1, (const BYTE *)&rel, 4)) {
        Log("widescreen: writing the call at +%06lX failed (%lu)", RVA_PROJECTION_CALL, GetLastError());
        return false;
    }
    return true;
}

// k for the game window as it is now (0 if it has no size)
static float WideK() {
    RECT r;
    if (!g_gameWnd || !GetClientRect(g_gameWnd, &r) || r.right <= 0 || r.bottom <= 0)
        return 0;
    return 0.75f * (float)r.right / (float)r.bottom;
}

// on the game thread
// Another module's hook at a game function's start (a Detours jmp out of the game,
// e.g. RenderEdge_Widescreen's mix file): its file name into who. false: the game's own bytes
static bool ForeignDetour(DWORD rva, char *who, size_t n) {
    BYTE *f = g_base + rva;
    if (!PageIs(f, EXEC) || f[0] != 0xE9)
        return false;
    BYTE *t = f + 5 + *(LONG *)(f + 1);
    if (t >= g_base && (DWORD)(t - g_base) < g_imageSize)
        return false;
    HMODULE m = nullptr;
    char path[MAX_PATH] = "";
    if (PageIs(t, EXEC) && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)t, &m))
        GetModuleFileNameA(m, path, MAX_PATH);
    const char *name = strrchr(path, '\\');
    strncpy_s(who, n, path[0] ? (name ? name + 1 : path) : "unknown code", _TRUNCATE);
    return true;
}

static void WidescreenPass() {
    bool on = g_shared->wsOn != 0;
    if (g_wsBad)
        return;
    // another widescreen mod (RenderEdge_Widescreen) already builds the projection for the
    // window: ours would squeeze it a second time, so it's left to that one (state 4)
    static char other[64];
    static int otherChecked;
    if (on && !g_wsApplied && !otherChecked) {
        otherChecked = 1;
        if (ForeignDetour(RVA_PROJECTION, other, sizeof(other))) {
            otherChecked = 2;
            Log("widescreen: the projection +%06lX is already hooked by %s (another widescreen mod): left to it", RVA_PROJECTION, other);
        }
    }
    if (otherChecked == 2) {
        g_shared->wsState = on ? 4 : 0;
        return;
    }
    if (!on) {
        if (g_wsApplied) {
            g_wsK = 0;
            if (PointProjection(false))
                Log("widescreen: off (the camera calls the game's projection again)");
            g_wsApplied = false;
        }
        g_shared->wsState = 0;
        return;
    }
    if (!g_wsApplied) {
        if (!FnStart(RVA_PROJECTION) || !IsGameCode(g_base + RVA_PROJECTION_CALL)) {
            g_wsBad = true, g_shared->wsState = 3;
            Log("widescreen: refused (the projection +%06lX isn't a function start)", RVA_PROJECTION);
            return;
        }
        if (!PointProjection(true)) {
            g_wsBad = true, g_shared->wsState = 3;
            return;
        }
        g_wsApplied = true;
    }
    float k = WideK();
    if (k != g_wsK) {
        g_wsK = k;
        static int logs;
        RECT r = {};
        if (logs++ < 4 && g_gameWnd && GetClientRect(g_gameWnd, &r))
            Log("widescreen: on, the window is %ldx%ld, so the world's width is divided by %.3f", r.right, r.bottom, k);
    }
    g_shared->wsState = k > 0 ? 1 : 2;
}

// FPS unlock, as WFE's 0x1004a440 does it on 1.28f: one byte in the game's
// frame limiter (+0xa50ba, inside +0xa5090) becomes 0xC9, and the game's frame
// limit setting (game option 0x17) is raised to the wanted ceiling (64 at
// least). WFE never puts either back; here the old byte and setting are kept
// and put back when it's turned off (the byte also on unload). Left out: WFE's
// refresh rate options (4 and 0x12) and its detour of the D3D present setup
// (vsync and refresh rate).
static const DWORD RVA_FPS_FN = 0xa5090, RVA_FPS_BYTE = 0xa50ba;   // WFE's [0x1013c344], [0x1013c348]
static const DWORD RVA_OPTIONS = 0x6bf60;       // options *(void) (WFE's [0x1013c39c])
static const DWORD RVA_OPT_SET = 0x6dbc0;       // __fastcall(options, 0, id, value) ([0x1013c3a0])
static const DWORD RVA_OPT_APPLY = 0x6b3a0;     // __fastcall(options, 0, id) ([0x1013c3a4])
static const DWORD RVA_OPT_GET = 0x6c030;       // __fastcall(options, 0, id, DWORD *out) ([0x1013c3a8])
static const DWORD OPT_FPS_LIMIT = 0x17;

typedef void *(__cdecl *OptionsFn)();
typedef void(__fastcall *OptSetFn)(void *, int, DWORD, DWORD);
typedef void(__fastcall *OptApplyFn)(void *, int, DWORD);
typedef void(__fastcall *OptGetFn)(void *, int, DWORD, DWORD *);

static bool g_fpsPatched;       // the limiter's byte is ours
static BYTE g_fpsOrig;          //   and what it was
static DWORD g_fpsSetTo;        // the frame limit setting we set (0 = the game's own)
static DWORD g_fpsOld;          // the game's own setting, to put back
static bool g_fpsOldRead;

static DWORD FpsLimit() {
    DWORD l = g_shared->fpsLimit;
    return l < 64 ? 64 : l > 1000 ? 1000 : l;
}

static bool WriteCodeByte(BYTE *p, BYTE b) {
    DWORD old;
    if (!VirtualProtect(p, 1, PAGE_EXECUTE_READWRITE, &old))
        return false;
    *(volatile BYTE *)p = b;
    VirtualProtect(p, 1, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, 1);
    return true;
}

// on: the limiter's byte becomes 0xC9; off: its own again, if it's still ours
static bool FpsPatch(bool on, bool quiet = false) {
    BYTE *p = g_base + RVA_FPS_BYTE;
    if (on == g_fpsPatched)
        return true;
    if (on) {
        if (*p == 0xC9) {
            Log("FPS: the limiter's byte is C9 already (patched by something else): left as it is");
            return false;
        }
        g_fpsOrig = *p;
        LogBytes("FPS: the limiter before the patch", g_base + RVA_FPS_FN);
    } else if (*p != 0xC9) {
        if (!quiet)
            Log("FPS: the limiter's byte was changed by someone else: left as it is");
        g_fpsPatched = false;
        return false;
    }
    if (!WriteCodeByte(p, on ? 0xC9 : g_fpsOrig))
        return false;
    g_fpsPatched = on;
    if (!quiet)
        Log(on ? "FPS: limiter patched (+%06lX: %02X -> C9)" : "FPS: limiter put back (+%06lX: C9 -> %02X)", RVA_FPS_BYTE, g_fpsOrig);
    return true;
}

// the game's frame limit setting (0 = the game's own again): 1 set, 0 no options yet, -1 faulted
static int FpsOption(DWORD want) {
    __try {
        void *opts = ((OptionsFn)(g_base + RVA_OPTIONS))();
        if (!opts || !PageIs(opts, READ) || PageIs(opts, EXEC))
            return 0;
        if (!g_fpsOldRead) {
            DWORD cur = 0;
            ((OptGetFn)(g_base + RVA_OPT_GET))(opts, 0, OPT_FPS_LIMIT, &cur);
            g_fpsOld = cur, g_fpsOldRead = true;
            g_shared->fpsGameLimit = cur;
            Log("FPS: the game's own frame limit setting (option %lX) is %lu", OPT_FPS_LIMIT, cur);
        }
        ((OptSetFn)(g_base + RVA_OPT_SET))(opts, 0, OPT_FPS_LIMIT, want ? want : g_fpsOld);
        ((OptApplyFn)(g_base + RVA_OPT_APPLY))(opts, 0, OPT_FPS_LIMIT);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// Vsync off with it, as WFE's 0x1004a340 (its ISVSYNC off): the game's present setup +172710
// (thiscall(renderer, D3DPRESENT_PARAMETERS *), ret 4: 0x38 bytes, cleared first) always leaves
// PresentationInterval [+0x34] 0, D3D's DEFAULT = wait for the vertical blank, fullscreen and windowed
// (1.28 has no vsync option): the frame rate held to the refresh rate and a frame or two of input lag
// with only the limiter's byte (a user's report, 2026-11-04: none with WFE). WFE detours it at start
// and writes IMMEDIATE (0x80000000). Here its two calls that hand the setup to D3D go through ours,
// +17249f (CreateDevice, vt+0x40 of [renderer+0x59c]) and +1729a6 (Reset after a lost device); the
// third, +1760ba (a windowed resize's render target), presents nothing. The device is made before
// we're in, so it's reset to take it: windowed ([renderer+0xac] 2 or 3, +169880), the game's own
// flag [renderer+0x73c] (set by +16c7c5 when the window changes; its device check, renderer vtable
// +0x38 = +1728c0, resets on its next frame); fullscreen has none, so that check's own reset
// (+172997): +172600(0) lets go of the device's resources, the setup, device->Reset (vt+0x40),
// +1754a0 makes them again. The renderer: [+d1aca8] (WFE's [0x1013ba38]), vtable +a7dcac.
static const DWORD RVA_RENDERER = 0xd1aca8, RVA_RENDERER_VT = 0xa7dcac, RVA_PP_SETUP = 0x172710, RVA_DEV_RELEASE = 0x172600, RVA_DEV_RESTORE = 0x1754a0;
static const DWORD PP_SITES[2] = { 0x17249f, 0x1729a6 };
static const DWORD R_DEVICE = 0x5a0, R_WINDOW_MODE = 0xac, R_RESET_WANTED = 0x73c, PP_INTERVAL = 0x34, PP_SIZE = 0x38;
static const DWORD D3D_INTERVAL_IMMEDIATE = 0x80000000, D3DERR_NOTRESET = 0x88760869;
typedef DWORD(__fastcall *PpSetupFn)(void *, int, BYTE *);
typedef HRESULT(__stdcall *DevResetFn)(void *, BYTE *);
typedef HRESULT(__stdcall *DevTestFn)(void *);
typedef HRESULT(__stdcall *DevSwapFn)(void *, UINT, void **);
typedef HRESULT(__stdcall *SwapParamsFn)(void *, BYTE *);
typedef ULONG(__stdcall *ReleaseFn)(void *);
static bool g_vsHooked;             // the two calls go through PpSetupHook
static volatile LONG g_vsOff;       // the setups made now: vsync off
static bool g_vsApplied;            // the device was reset for vsync off (else it has the game's)
static bool g_vsRefused;
static DWORD g_vsAskedAt;           // when we last asked for a reset (0 = its outcome seen)
static DWORD __fastcall PpSetupHook(void *r, int, BYTE *pp) {
    DWORD v = ((PpSetupFn)(g_base + RVA_PP_SETUP))(r, 0, pp);
    if (g_vsOff && pp)
        *(DWORD *)(pp + PP_INTERVAL) = D3D_INTERVAL_IMMEDIATE;
    return v;
}
// the two calls to ours, or back (the game thread, and on unload)
static bool VsSites(bool on) {
    const BYTE *from = on ? g_base + RVA_PP_SETUP : (BYTE *)PpSetupHook, *to = on ? (BYTE *)PpSetupHook : g_base + RVA_PP_SETUP;
    for (DWORD rva : PP_SITES) {
        BYTE *s = g_base + rva;
        if (s[0] != 0xE8 || (SiteTarget(s) != from && SiteTarget(s) != to)) {
            Log("FPS: the call at +%06lX isn't the game's present setup (+%06lX) any more: vsync left to the game", rva, RVA_PP_SETUP);
            return false;
        }
    }
    for (DWORD rva : PP_SITES) {
        BYTE *s = g_base + rva;
        LONG rel = (LONG)(to - (s + 5));
        if (SiteTarget(s) != to && !WriteCode(s + 1, (const BYTE *)&rel, 4)) {
            Log("FPS: writing the call at +%06lX failed", rva);
            return false;
        }
    }
    g_vsHooked = on;
    return true;
}
// the renderer, if it's the D3D one (-opengl has its own)
static BYTE *Renderer() {
    BYTE *r = *(BYTE **)(g_base + RVA_RENDERER);
    return r && PageIs(r, READ) && *(DWORD *)r == (DWORD)(g_base + RVA_RENDERER_VT) && *(BYTE **)(r + R_DEVICE) ? r : nullptr;
}
// the device reset for the setting now: 1 asked / done, 0 no renderer yet, -1 faulted
static int VsReset() {
    __try {
        BYTE *r = Renderer();
        if (!r)
            return 0;
        DWORD mode = *(DWORD *)(r + R_WINDOW_MODE);
        if (mode == 2 || mode == 3) {
            *(DWORD *)(r + R_RESET_WANTED) = 1;
            Log("FPS: vsync %s: the game resets its device on its next frame (windowed)", g_vsOff ? "off" : "back to the game's");
        } else {
            BYTE *dev = *(BYTE **)(r + R_DEVICE), pp[PP_SIZE];
            Game(RVA_DEV_RELEASE, r, { 0 });
            PpSetupHook(r, 0, pp);
            HRESULT hr = ((DevResetFn)(*(void ***)dev)[16])(dev, pp);
            if (hr == 0)
                Game(RVA_DEV_RESTORE, r);
            Log("FPS: vsync %s: the device reset (fullscreen): %08lX%s", g_vsOff ? "off" : "back to the game's", (DWORD)hr, hr ? " (the game's own check resets it again)" : "");
        }
        g_vsAskedAt = GetTickCount() | 1;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
// a second after a reset we asked for: what the device presents with now (its swap chain's own
// setup); still not reset (a failed Reset leaves it lost): vsync back to the game's, for good
static void VsCheck() {
    if (!g_vsAskedAt || GetTickCount() - g_vsAskedAt < 1000)
        return;
    g_vsAskedAt = 0;
    __try {
        BYTE *r = Renderer();
        if (!r)
            return;
        void *dev = *(void **)(r + R_DEVICE), *sc = nullptr;
        HRESULT t = ((DevTestFn)(*(void ***)dev)[3])(dev);
        DWORD iv = 0xffffffff;
        if (t == 0 && ((DevSwapFn)(*(void ***)dev)[14])(dev, 0, &sc) == 0 && sc) {
            BYTE pp[PP_SIZE] = {};
            if (((SwapParamsFn)(*(void ***)sc)[9])(sc, pp) == 0)
                iv = *(DWORD *)(pp + PP_INTERVAL);
            ((ReleaseFn)(*(void ***)sc)[2])(sc);
        }
        Log("FPS: the device presents with interval %08lX (%s; device %08lX)", iv,
            iv == D3D_INTERVAL_IMMEDIATE ? "at once, no vsync" : iv == 0 || iv == 1 ? "at the vertical blank" : "not read", (DWORD)t);
        if ((DWORD)t == D3DERR_NOTRESET && g_vsOff) {
            g_vsOff = 0, g_vsRefused = true;
            *(DWORD *)(r + R_RESET_WANTED) = 1;
            Log("FPS: the device wasn't reset with vsync off: back to the game's (its next reset)");
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
static bool VsWork() { return (!g_vsRefused && (g_shared->fpsOn != 0) != g_vsApplied) || g_vsAskedAt; }
static void VsPass() {
    VsCheck();
    if (g_vsRefused || (g_shared->fpsOn != 0) == g_vsApplied)
        return;
    bool on = g_shared->fpsOn != 0;
    if (on && !g_vsHooked) {
        if (!FnStart(RVA_PP_SETUP) || !FnStart(RVA_DEV_RELEASE) || !FnStart(RVA_DEV_RESTORE) || !VsSites(true)) {
            g_vsRefused = true;
            Log("FPS: vsync refused (the present setup isn't where 1.28f has it): the frame rate stays held to the refresh rate");
            return;
        }
        Log("FPS: the present setup +%06lX goes through ours at +%06lX and +%06lX (vsync off)", RVA_PP_SETUP, PP_SITES[0], PP_SITES[1]);
    }
    g_vsOff = on;
    int r = VsReset();
    if (r == 1)
        g_vsApplied = on;
    else if (r < 0) {
        g_vsOff = 0, g_vsRefused = true;
        Log("FPS: the device reset faulted: vsync left to the game");
    }
}

static bool FpsWork() {
    return (g_shared->fpsOn ? !g_fpsPatched || FpsLimit() != g_fpsSetTo : g_fpsPatched || g_fpsSetTo) || VsWork();
}

static void FpsPass() {
    static bool refused;
    VsPass();
    if (refused || !FpsWork())
        return;
    if (!FnStart(RVA_FPS_FN) || !IsGameCode(g_base + RVA_FPS_BYTE) || !FnStart(RVA_OPTIONS) || !FnStart(RVA_OPT_SET)
        || !FnStart(RVA_OPT_APPLY) || !FnStart(RVA_OPT_GET)) {
        refused = true, g_shared->fpsState = 3;
        Log("FPS: refused (the limiter or the game's option functions aren't where 1.28f has them)");
        return;
    }
    int r = 1;
    if (g_shared->fpsOn) {
        if (!FpsPatch(true)) {
            refused = true, g_shared->fpsState = 3;
            return;
        }
        DWORD want = FpsLimit();
        if (want != g_fpsSetTo && (r = FpsOption(want)) == 1) {
            g_fpsSetTo = want;
            Log("FPS: frame limit setting %lu", want);
        }
    } else {
        if (g_fpsSetTo && (r = FpsOption(0)) == 1) {
            g_fpsSetTo = 0;
            Log("FPS: frame limit setting back to %lu", g_fpsOld);
        }
        FpsPatch(false);
        g_fpsSetTo = 0;                 // put back, or no options to put it back in: either way, done
    }
    if (r < 0) {
        Log("FPS: the game's option functions faulted: stopping (limiter put back)");
        FpsPatch(false);
        refused = true, g_fpsSetTo = 0, g_shared->fpsState = 3;
        return;
    }
    g_shared->fpsState = g_fpsPatched ? 1 : 0;
}

// Lobby latency (games you host), as WFE's [DELAY]: WFE replaces three game
// getters with `mov eax, [value]; ret` (its 0x1001b3d0 / e0 / f0, installed
// at 0x10073030..62): +0x924730 LAN, +0x929670 single player (LAN's value
// too), +0x925f00 Battle.net (WFE's order; the game side isn't confirmed).
// Here each getter's first 6 bytes become `mov eax, ms; ret`, only if the
// decoder finds a plain getter there (no calls) that nothing jumps back
// into within those 6 bytes; the game's own values are read and logged
// first. Put back when turned off, and on unload, if they're still ours.
static const DWORD RVA_LATENCY[3] = { 0x924730, 0x929670, 0x925f00 };   // WFE's [0x1013a1b8], [+4], [+8]
static const char *const LATENCY_NAME[3] = { "LAN", "single player", "Battle.net" };
static BYTE g_latOrig[3][6];
static DWORD g_latSet;              // the ms patched in (0 = the game's own)

typedef int(__cdecl *LatencyFn)();

// can f's first 6 bytes be overwritten safely
static bool LatencyPatchable(const BYTE *f) {
    if (!FnStart((DWORD)(f - g_base)) || !WalkGetter(f, 1))     // depth 1: a getter that calls nothing
        return false;
    const BYTE *p = f, *furthest = f;
    for (int i = 0; i < 200; i++) {
        int kind;
        const BYTE *t = nullptr;
        int n = Decode(p, &kind, &t);
        if (kind == I_BAD || n <= 0)
            return false;
        if (t && t > f && t < f + 6)
            return false;                       // something jumps into the bytes we'd overwrite
        if (t && (kind == I_JCC || kind == I_JMP) && t > furthest)
            furthest = t;
        p += n;
        if ((kind == I_RET || kind == I_JMP) && p > furthest) {
            for (const BYTE *q = p; q < f + 6; q++)
                if (*q != 0xCC && *q != 0x90)
                    return false;               // shorter than 6 bytes, and not padding after it
            return true;
        }
    }
    return false;
}

static void LatencyBytes(DWORD ms, BYTE *b) {
    b[0] = 0xB8, memcpy(b + 1, &ms, 4), b[5] = 0xC3;   // mov eax, ms; ret
}

// put the game's own getters back (where they're still ours)
static void LatencyRestore(bool quiet) {
    if (!g_latSet)
        return;
    BYTE ours[6];
    LatencyBytes(g_latSet, ours);
    for (int i = 0; i < 3; i++) {
        BYTE *f = g_base + RVA_LATENCY[i];
        if (!memcmp(f, ours, 6))
            WriteCode(f, g_latOrig[i], 6);
        else if (!quiet) {
            Log("latency: the %s getter was changed by someone else: left as it is", LATENCY_NAME[i]);
            LogBytes("  its bytes now", f);
        }
    }
    if (!quiet)
        Log("latency: the game's own again");
    g_latSet = 0;
}

static DWORD LatencyWanted() {
    DWORD ms = g_shared->latMs;
    return !g_shared->latOn ? 0 : ms < 5 ? 5 : ms > 1000 ? 1000 : ms;
}

static void LatencyPass() {
    static bool refused;
    DWORD want = LatencyWanted();
    if (refused || want == g_latSet)
        return;
    if (!want) {
        LatencyRestore(false);
        g_shared->latState = 0;
        return;
    }
    BYTE b[6];
    if (!g_latSet) {
        for (int i = 0; i < 3; i++)
            if (!LatencyPatchable(g_base + RVA_LATENCY[i])) {
                refused = true, g_shared->latState = 3;
                Log("latency: refused, the %s getter +%06lX isn't a plain getter that can take the patch:", LATENCY_NAME[i], RVA_LATENCY[i]);
                LogBytes("bytes", g_base + RVA_LATENCY[i]);
                return;
            }
        for (int i = 0; i < 3; i++) {
            BYTE *f = g_base + RVA_LATENCY[i];
            memcpy(g_latOrig[i], f, 6);
            int own = -1;
            __try {
                own = ((LatencyFn)f)();
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
            g_shared->latGame[i] = (DWORD)own;
            Log("latency: the game's %s getter +%06lX returns %d", LATENCY_NAME[i], RVA_LATENCY[i], own);
            LogBytes("  its bytes", f);
        }
    } else {
        LatencyBytes(g_latSet, b);      // already ours: just the new value, if still ours
        for (int i = 0; i < 3; i++)
            if (memcmp(g_base + RVA_LATENCY[i], b, 6)) {
                Log("latency: a getter was changed by someone else: stopping");
                refused = true, g_shared->latState = 3;
                return;
            }
    }
    LatencyBytes(want, b);
    for (int i = 0; i < 3; i++)
        if (!WriteCode(g_base + RVA_LATENCY[i], b, 6)) {
            Log("latency: writing the patch failed (%lu)", GetLastError());
            LatencyRestore(true);
            refused = true, g_shared->latState = 3;
            return;
        }
    g_latSet = want;
    g_shared->latState = 1;
    Log("latency: %lu ms (LAN, single player and Battle.net)", want);
}

// The game start countdown (games you host), as WFE's [DELAY] GAMESTART: WFE
// replaces the lobby's start handler +0x324100 (called from +0x322458) with its
// own copy 0x10057c10, which starts the same two timers but the countdown's
// (id 3, on [this+0x1dc], +0x86a3e0) with GAMESTART + 0.1 s (0x100fa7c8)
// instead of the game's 6.0 (+0x324143: mov dword [esp], 0x40C00000). Its copy
// isn't the 1.28f function (it passes this+0x1f8 to +0x2dd7d0 where the game
// passes [this+0x1f8]), so here only that float is changed: the 4 bytes at
// +0x324146, checked in their instruction first (the lea of the timer, the
// mov, the call), on the game thread, put back when off and on unload.
static const DWORD RVA_COUNTDOWN = 0x324100, RVA_COUNTDOWN_SECS = 0x324146, RVA_TIMER_START = 0x86a3e0;
static const BYTE COUNTDOWN_HEAD[] = { 0x6A, 0x00, 0x56, 0x6A, 0x03, 0x51, 0x8D, 0x8E, 0xDC, 0x01, 0x00, 0x00, 0xC7, 0x04, 0x24 };   // +0x324137
static float g_csOrig;              // the game's own countdown (read once)
static float g_csSet;               // the seconds patched in (0 = the game's own)

static float CountdownWanted() {
    float s = g_shared->csSecs;
    return !g_shared->csOn ? 0 : (s == s && s > 0 ? (s < 6 ? s : 6) : 0) + 0.1f;
}
// the countdown's float, if its instruction is where 1.28f has it (else nullptr)
static float *CountdownFloat() {
    BYTE *at = g_base + RVA_COUNTDOWN_SECS;
    if (!FnStart(RVA_COUNTDOWN) || !PageIs(at + 8, EXEC) || memcmp(at - sizeof(COUNTDOWN_HEAD), COUNTDOWN_HEAD, sizeof(COUNTDOWN_HEAD))
        || at[4] != 0xE8 || SiteTarget(at + 4) != g_base + RVA_TIMER_START)
        return nullptr;
    return (float *)at;
}
static void CountdownRestore(bool quiet) {
    if (!g_csSet)
        return;
    float *f = CountdownFloat();
    if (f && *f == g_csSet)
        WriteCode((BYTE *)f, (const BYTE *)&g_csOrig, 4);
    else if (!quiet)
        Log("start countdown: +%06lX was changed by someone else: left as it is", RVA_COUNTDOWN_SECS);
    if (!quiet)
        Log("start countdown: the game's own again (%.1f s)", g_csOrig);
    g_csSet = 0;
}
// on the game thread
static void CountdownPass() {
    static bool refused;
    float want = CountdownWanted();
    if (refused || want == g_csSet)
        return;
    if (!want) {
        CountdownRestore(false);
        g_shared->csState = 0;
        return;
    }
    float *f = CountdownFloat();
    if (!f || (g_csSet ? *f != g_csSet : !(*f >= 1 && *f <= 60))) {
        refused = true, g_shared->csState = 3;
        Log("start countdown: refused, +%06lX isn't the game's countdown as 1.28f has it (or it was changed)", RVA_COUNTDOWN_SECS);
        LogBytes("  its bytes", g_base + RVA_COUNTDOWN_SECS - sizeof(COUNTDOWN_HEAD));
        return;
    }
    if (!g_csSet) {
        g_csOrig = *f, g_shared->csGame = g_csOrig;
        Log("start countdown: the game's own is %.1f s (+%06lX)", g_csOrig, RVA_COUNTDOWN_SECS);
    }
    if (!WriteCode((BYTE *)f, (const BYTE *)&want, 4)) {
        Log("start countdown: writing it failed (%lu)", GetLastError());
        refused = true, g_shared->csState = 3;
        return;
    }
    g_csSet = want;
    g_shared->csState = 1;
    Log("start countdown: %.1f s in games you host", want);
}

// Hiding parts of the UI, as WFE's INTERFACE IS* keys do it for the frames
// it hides with their own calls (study_uihide.md): each is a CGameUI field
// whose vtable has a hide / show pair, __fastcall(frame, 0). The CFrame ones
// +0xd0 / +0xd4, the CSimpleFrame ones +0x64 / +0x68; the minimap gets its
// vtable +0xe4 after either (WFE does; its role isn't known). Hidden again
// every 1.5 s (WFE re-applies too: the game may show them itself) and at each
// game start; shown again once when you turn one off. The 1.5 s pass leaves a
// part that's still hidden alone (UiStillHidden) and the world frame that's
// still over the whole screen too: each call made the game lay the screen out
// again, and the buff bar's icons flickered every 1.5 s (the user, 2026-10-29).
// The console's background (WFE's ISCONSOLE, 0x100890c0; study_uihide2.md):
// the black panel under the bottom UI that stays where the parts were. Its
// pieces are the CSimpleTextures in the console frame's region list
// ([ui+0x428], first link [+0xd8], next [link+4], the region [link+8]; WFE
// takes 9), each hidden with the region hide +0x141ce0 and shown with
// +0x141e80 (WFE's [0x1013aa3c] / [0x1013aa40]). That alone leaves black:
// the game draws the world only inside the world frame ([ui+0x3bc], a
// CWorldFrameWar3), which sits between the top bar and the console. So with
// the background, the world frame is stretched over the whole screen as
// WFE's 0x100221c0 does it: SetPoint(world+0xb4, top right / bottom left,
// ui+0xb4, the same point, 0, 0) (study_uihide3.md), after clearing its own
// anchors. Those are saved first (the 9 point slots at layout+8: relative points vtable
// +0xa7d7e0, absolute ones +0xa7d7cc, as WFE's 0x10087510 reads them) and
// put back when it's turned off.
static const struct UiPart { const char *name; DWORD off, hide, show, after; const char *rtti; } UI_PARTS[5] = {
    { "time of day",    0x3f8, 0xd0, 0xd4, 0,    "TimeOfDay" },     // WFE 0x1008b880
    { "minimap",        0x3c0, 0xd0, 0xd4, 0xe4, "Minimap" },       // 0x1008a250
    { "upper menu bar", 0x3d0, 0x64, 0x68, 0,    nullptr },         // 0x10087cf0
    { "resource bar",   0x3cc, 0x64, 0x68, 0,    nullptr },         // 0x10088100
    { "idle workers",   0x3e0, 0x64, 0x68, 0,    nullptr },         // 0x1008afa0
};
static const DWORD UI_CONSOLE = 0x428, CONSOLE_REGIONS = 0xd8;
static const DWORD UI_WORLD = 0x3bc, FRAME_LAYOUT = 0xb4, LAYOUT_POINTS = 8, RVA_CLEAR_POINTS = 0x13ee90;   // ClearAllPoints __fastcall(layout, 0, 1) ([0x1013a224])
static const DWORD RVA_REL_POINT_VT = 0xa7d7e0, RVA_ABS_POINT_VT = 0xa7d7cc;      // relFrame +4, its point byte +8, x +0xc, y +0x10 / x +4, y +8
enum { PT_TOPRIGHT = 2, PT_BOTTOMLEFT = 6 };
struct SavedPoint { int kind; DWORD rel, relPt; float x, y; };     // kind 0 none, 1 absolute, 2 relative
static SavedPoint g_worldPts[9];
static void *g_worldUi;             // the game UI whose world frame we stretched (its anchors are saved)
static const int UI_PART_COUNT = 7;     // the 5 above, the console's background (bit 0x20) and the buff bar (0x40)
static DWORD g_uiHidden;            // bits hidden by us in this game
static void *g_uiHideUi;
// still hidden, so the game's hide would do nothing (it tests the same first): a CFrame's
// [+0xb0] bit 1 (its hide +0x11c6d0 sets it), a simple frame's shown [+0x94] 0 (+0x13b940 clears it)
static bool UiStillHidden(BYTE *f, bool cframe) {
    return cframe ? (*(DWORD *)(f + 0xb0) & 1) != 0 : *(DWORD *)(f + 0x94) == 0;      // 0xb0: FRAME_HIDDEN (the login's shown test)
}

// one frame: hide (or show). 1 done, 0 not there, -1 refused for good
static int UiPartCall(BYTE *ui, int i, bool hide) {
    static int checked[5];          // 1 checked out, 2 refused
    const UiPart &p = UI_PARTS[i];
    if (checked[i] == 2)
        return -1;
    BYTE *f = UiFrame(ui, p.off);
    if (!f)
        return 0;
    __try {
        DWORD vt = *(DWORD *)f;
        BYTE *fn = *(BYTE **)(vt + (hide ? p.hide : p.show)), *after = p.after ? *(BYTE **)(vt + p.after) : nullptr;
        if (!IsGameCode(fn) || (p.after && !IsGameCode(after))) {
            checked[i] = 2;
            Log("hide UI: %s refused, its vtable +%06lX entries aren't game code", p.name, vt - (DWORD)g_base);
            return -1;
        }
        if (!checked[i]) {
            checked[i] = 1;
            char rtti[64];
            RttiName(vt, g_imageSize, rtti, sizeof(rtti));
            Log("hide UI: %s %p, vtable +%06lX, RTTI %s", p.name, f, vt - (DWORD)g_base, rtti[0] ? rtti : "(none)");
            if (rtti[0] && p.rtti && !strstr(rtti, p.rtti)) {
                Log("  not the %s: refusing it", p.name);
                checked[i] = 2;
                return -1;
            }
        }
        if (hide && UiStillHidden(f, p.hide == 0xd0))
            return 1;                   // nor the minimap's +0xe4 (it redraws it)
        static int again[5];
        if (hide && checked[i] == 1 && again[i] < 3 && (g_uiHidden & (1u << i)))
            again[i]++, Log("hide UI: the %s hidden again (the game showed it: [+0xB0] %08lX, [+0x94] %lu)", p.name, *(DWORD *)(f + 0xb0), *(DWORD *)(f + 0x94));
        ((FrameFn)fn)(f, 0);
        if (after)
            ((FrameFn)after)(f, 0);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        checked[i] = 2;
        Log("hide UI: the game's call for the %s faulted: refusing it", p.name);
        return -1;
    }
}

// the console's background textures: hide (or show). 1 done, 0 none there, -1 refused for good
// the console's background textures (up to 9), as WFE's ISCONSOLE walks its region list (it takes
// the ones its vtable map calls type 5; here CSimpleTexture by RTTI). Hide the UI and the layout use it
static int ConsoleTextures(BYTE *con, BYTE **tex, int *links) {
    int n = 0, k = 0;
    char rtti[64];
    for (BYTE *l = *(BYTE **)(con + CONSOLE_REGIONS); l && (DWORD)(l - (BYTE *)0x10000) <= 0x7ffeffff && k < 64 && n < 9; l = *(BYTE **)(l + 4), k++) {
        BYTE *r = *(BYTE **)(l + 8);
        if (!r || (DWORD)(r - (BYTE *)0x10000) > 0x7ffeffff)
            continue;
        DWORD vt = *(DWORD *)r;
        if (vt < (DWORD)g_base || vt - (DWORD)g_base >= g_imageSize)
            continue;
        RttiName(vt, g_imageSize, rtti, sizeof(rtti));
        if (strstr(rtti, "CSimpleTexture"))
            tex[n++] = r;
    }
    if (links)
        *links = k;
    return n;
}
static int ConsoleCall(BYTE *ui, bool hide) {
    static int checked;             // 1 checked out, 2 refused
    if (checked == 2)
        return -1;
    BYTE *con = UiFrame(ui, UI_CONSOLE);
    if (!con)
        return 0;
    if (!FnStart(RVA_REGION_HIDE) || !FnStart(RVA_REGION_SHOW)) {
        checked = 2;
        Log("hide UI: the console's background refused (the region hide / show aren't functions)");
        return -1;
    }
    BYTE *tex[9];
    int n = 0, links = 0;
    char rtti[64];
    __try {
        n = ConsoleTextures(con, tex, &links);
        if (!checked) {
            checked = 1;
            RttiName(*(DWORD *)con, g_imageSize, rtti, sizeof(rtti));
            Log("hide UI: console %p, vtable +%06lX, RTTI %s: %d regions, %d textures", con, *(DWORD *)con - (DWORD)g_base, rtti[0] ? rtti : "(none)", links, n);
        }
        for (int i = 0; i < n; i++)
            ((FrameFn)(g_base + (hide ? RVA_REGION_HIDE : RVA_REGION_SHOW)))(tex[i], 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        checked = 2;
        Log("hide UI: the console's background faulted: refusing it");
        return -1;
    }
    return n ? 1 : 0;
}
static bool HasPoint(BYTE *lay, DWORD pt, BYTE *rel, DWORD relPt, float x, float y);
// the world frame's layout holds just the two points WorldCall gives it
static bool WorldIsFull(BYTE *lay, BYTE *root) {
    for (int i = 0; i < 9; i++)
        if (i != PT_TOPRIGHT && i != PT_BOTTOMLEFT && *(BYTE **)(lay + LAYOUT_POINTS + i * 4))
            return false;
    return HasPoint(lay, PT_TOPRIGHT, root, PT_TOPRIGHT, 0, 0) && HasPoint(lay, PT_BOTTOMLEFT, root, PT_BOTTOMLEFT, 0, 0);
}
// the world frame: over the whole screen (or back where the game had it). 1 done, 0 not there, -1 refused for good
static int WorldCall(BYTE *ui, bool full) {
    static int checked;             // 1 checked out, 2 refused
    if (checked == 2)
        return -1;
    BYTE *w = UiFrame(ui, UI_WORLD);
    if (!w)
        return 0;
    if (!FnStart(RVA_SET_POINT) || !FnStart(RVA_SET_ABS_POINT) || !FnStart(RVA_CLEAR_POINTS)) {
        checked = 2;
        Log("hide UI: the world frame refused (the point functions aren't functions)");
        return -1;
    }
    BYTE *lay = w + FRAME_LAYOUT, *root = ui + FRAME_LAYOUT;
    __try {
        if (!checked) {
            char rtti[64];
            RttiName(*(DWORD *)w, g_imageSize, rtti, sizeof(rtti));
            Log("hide UI: world frame %p, vtable +%06lX, RTTI %s", w, *(DWORD *)w - (DWORD)g_base, rtti[0] ? rtti : "(none)");
            if (rtti[0] && !strstr(rtti, "WorldFrame")) {
                Log("  not the world frame: refusing it");
                checked = 2;
                return -1;
            }
            checked = 1;
        }
        if (full) {
            if (g_worldUi == ui && WorldIsFull(lay, root))
                return 1;                   // so already (the 1.5 s pass)
            // anchored again in the same game: logged (the first 5), with the points it had, to see what
            // the "so already" test missed (the user's buff bar still flickered on a beat, 2026-10-29)
            static int again;
            if (g_worldUi == ui && again < 5) {
                again++;
                char b[300];
                int o = 0;
                for (int i = 0; i < 9; i++) {
                    BYTE *pt = *(BYTE **)(lay + LAYOUT_POINTS + i * 4);
                    if (pt)
                        o += sprintf_s(b + o, sizeof(b) - o, " %d:vt+%06lX rel %p pt %u %.4f,%.4f", i, *(DWORD *)pt - (DWORD)g_base, *(void **)(pt + 4), pt[8],
                                       *(float *)(pt + 0xc), *(float *)(pt + 0x10));
                }
                Log("hide UI: the world frame anchored again (it wasn't over the whole screen as we left it; root %p):%s", root, o ? b : " no points");
            }
            if (g_worldUi != ui) {          // its own anchors, before the first change in this game
                SavedPoint pts[9] = {};
                char b[200];
                int o = 0;
                for (int i = 0; i < 9; i++) {
                    BYTE *pt = *(BYTE **)(lay + LAYOUT_POINTS + i * 4);
                    if (!pt)
                        continue;
                    DWORD vt = *(DWORD *)pt;
                    if (vt == (DWORD)(g_base + RVA_REL_POINT_VT))
                        pts[i] = { 2, *(DWORD *)(pt + 4), pt[8], *(float *)(pt + 0xc), *(float *)(pt + 0x10) };
                    else if (vt == (DWORD)(g_base + RVA_ABS_POINT_VT))
                        pts[i] = { 1, 0, 0, *(float *)(pt + 4), *(float *)(pt + 8) };
                    else {
                        Log("hide UI: the world frame's point %d has vtable %08lX, neither kind: refusing it (it couldn't be put back)", i, vt);
                        checked = 2;
                        return -1;
                    }
                    o += sprintf_s(b + o, sizeof(b) - o, " %d:%s %.3f,%.3f", i, pts[i].kind == 2 ? "rel" : "abs", pts[i].x, pts[i].y);
                }
                memcpy(g_worldPts, pts, sizeof(pts));
                g_worldUi = ui;
                static int logs;
                if (logs++ < 2)
                    Log("hide UI: the world frame's own points:%s", o ? b : " none");
            }
            Game(RVA_CLEAR_POINTS, lay, { 1 });  // the game's own anchors would fight the two (they're saved)
            Game(RVA_SET_POINT, lay, { PT_TOPRIGHT, (DWORD)root, PT_TOPRIGHT, F(0), F(0), 1 });
            Game(RVA_SET_POINT, lay, { PT_BOTTOMLEFT, (DWORD)root, PT_BOTTOMLEFT, F(0), F(0), 1 });
        } else if (g_worldUi == ui) {
            Game(RVA_CLEAR_POINTS, lay, { 1 });
            for (int i = 0; i < 9; i++) {
                const SavedPoint &p = g_worldPts[i];
                if (p.kind == 2)
                    Game(RVA_SET_POINT, lay, { (DWORD)i, p.rel, p.relPt, F(p.x), F(p.y), 1 });
                else if (p.kind == 1)
                    Game(RVA_SET_ABS_POINT, lay, { (DWORD)i, F(p.x), F(p.y), 1 });
            }
            g_worldUi = nullptr;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        checked = 2;
        Log("hide UI: the world frame's calls faulted: refusing it");
        return -1;
    }
    return 1;
}

// The buff bar, as WFE's ISBUFFBAR (0x100902e0) does with its UI hidden: it's called with
// cl = WFE's UI shown flag [0x1010c09f] (0x10092ffb, 0x100919a6) and hides the bar with its
// vtable +0x64 when it's 0, shows it with +0x68 when it's 1 (0x1009051c), whether the
// Upgraded UI is on or not. The bar: [[[ui+0x3c4]+0x130]+0x16c], a CBuffBar (simple frame).
static BYTE *P(BYTE *f, DWORD off);
static const DWORD RVA_BUFF_BAR_VT = 0xaad510;
static int BuffBarCall(BYTE *ui, bool hide) {
    static int checked;             // 1 checked out, 2 refused
    if (checked == 2)
        return -1;
    BYTE *bar = P(P(P(ui, 0x3c4), 0x130), 0x16c);
    if (!bar)
        return 0;
    __try {
        DWORD vt = *(DWORD *)bar;
        BYTE *fn = *(BYTE **)(vt + (hide ? 0x64 : 0x68));
        if (!checked) {
            char rtti[64];
            RttiName(vt, g_imageSize, rtti, sizeof(rtti));
            Log("hide UI: buff bar %p, vtable +%06lX, RTTI %s", bar, vt - (DWORD)g_base, rtti[0] ? rtti : "(none)");
            if (vt != (DWORD)(g_base + RVA_BUFF_BAR_VT) || (rtti[0] && !strstr(rtti, "CBuffBar"))) {
                Log("  not the buff bar (+%06lX): refusing it", RVA_BUFF_BAR_VT);
                checked = 2;
                return -1;
            }
            checked = 1;
        }
        if (!IsGameCode(fn)) {
            checked = 2;
            Log("hide UI: the buff bar refused, its vtable +%06lX entries aren't game code", vt - (DWORD)g_base);
            return -1;
        }
        if (!hide || !UiStillHidden(bar, false))
            ((FrameFn)fn)(bar, 0);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        checked = 2;
        Log("hide UI: the game's call for the buff bar faulted: refusing it");
        return -1;
    }
}

// The resource bar, region by region instead of the bar (WFE's ISRESOURCEBAR hides the bar, vtable
// +0x64), so the game's frame rate stays (a user's ask, 2026-11-04): /fps writes it in the bar's own
// font string [bar+0x148] (+4023e0, from the bar's update, vtable +0x34, while [bar+0x144] is set),
// and hiding the bar took it too. The bar draws only its regions (the list [bar+0xd8], as the
// console's: the icons and the gold / lumber / food / upkeep texts); its child frames, CResourceCover
// (+3d55c0), are the tooltips' hover areas, drawn by nothing. Each region we hid is kept, and only
// those are shown again; the region hide does nothing to one hidden already (its [+0x7c] bit 1).
static const DWORD BAR_FPS_TEXT = 0x148;
static BYTE *g_rbHid[32];
static int g_rbHidN;
static void *g_rbUi;
static int ResourceBarCall(BYTE *ui, bool hide) {
    static int checked;             // 1 checked out, 2 refused
    if (checked == 2)
        return -1;
    BYTE *bar = UiFrame(ui, UI_PARTS[3].off);
    if (!bar)
        return 0;
    if (!FnStart(RVA_REGION_HIDE) || !FnStart(RVA_REGION_SHOW)) {
        checked = 2;
        Log("hide UI: the resource bar refused (the region hide / show aren't functions)");
        return -1;
    }
    __try {
        DWORD vt = *(DWORD *)bar;
        BYTE *frameShow = *(BYTE **)(vt + UI_PARTS[3].show);
        if (!checked) {
            char rtti[64];
            RttiName(vt, g_imageSize, rtti, sizeof(rtti));
            if (rtti[0] && !strstr(rtti, "CResourceBar")) {
                Log("hide UI: resource bar %p, RTTI %s: not the resource bar, refusing it", bar, rtti);
                checked = 2;
                return -1;
            }
            checked = 1;
        }
        if (g_rbUi != ui)
            g_rbUi = ui, g_rbHidN = 0;
        if (!hide) {
            for (int i = 0; i < g_rbHidN; i++)
                ((FrameFn)(g_base + RVA_REGION_SHOW))(g_rbHid[i], 0);
            g_rbHidN = 0;
            // a module before this one hid the whole bar (live swap): shown again too
            if (UiStillHidden(bar, false) && IsGameCode(frameShow))
                ((FrameFn)frameShow)(bar, 0);
            return 1;
        }
        BYTE *fps = *(BYTE **)(bar + BAR_FPS_TEXT);
        int n = 0, k = 0, again = 0;
        char rtti[64];
        for (BYTE *l = *(BYTE **)(bar + CONSOLE_REGIONS); l && (DWORD)(l - (BYTE *)0x10000) <= 0x7ffeffff && k < 64; l = *(BYTE **)(l + 4), k++) {
            BYTE *r = *(BYTE **)(l + 8);
            if (!r || r == fps || (DWORD)(r - (BYTE *)0x10000) > 0x7ffeffff)
                continue;
            DWORD rv = *(DWORD *)r;
            if (rv < (DWORD)g_base || rv - (DWORD)g_base >= g_imageSize)
                continue;
            RttiName(rv, g_imageSize, rtti, sizeof(rtti));
            if (!strstr(rtti, "CSimpleTexture") && !strstr(rtti, "CSimpleFontString"))
                continue;
            n++;
            if (!(*(DWORD *)(r + 0x7c) & 1))
                continue;                   // hidden already (by us, or by the game)
            bool ours = false;
            for (int i = 0; i < g_rbHidN && !ours; i++)
                ours = g_rbHid[i] == r;
            if (ours)
                again++;
            else if (g_rbHidN < 32)
                g_rbHid[g_rbHidN++] = r;
            else
                continue;                   // (more than we can show again: left)
            ((FrameFn)(g_base + RVA_REGION_HIDE))(r, 0);
        }
        static void *logged;
        static int agains;
        if (logged != ui) {
            logged = ui;
            Log("hide UI: resource bar %p, vtable +%06lX: %d of its %d regions hidden, the frame rate text %p left", bar, vt - (DWORD)g_base, g_rbHidN, k, fps);
        } else if (again && agains++ < 3)
            Log("hide UI: the resource bar's regions hidden again (%d: the game showed them)", again);
        return n ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        checked = 2;
        Log("hide UI: the resource bar's regions faulted: refusing it");
        return -1;
    }
}

// the console's background goes with the world frame over the whole screen
static int UiHideCall(BYTE *ui, int i, bool hide) {
    if (i == 6)
        return BuffBarCall(ui, hide);
    if (i == 3)
        return ResourceBarCall(ui, hide);
    if (i != 5)
        return UiPartCall(ui, i, hide);
    int r = ConsoleCall(ui, hide);
    WorldCall(ui, hide);
    return r;
}

static void UiHidePass() {
    static DWORD at;
    DWORD want = g_shared->uiHide & 0x7f, now = GetTickCount();
    void *ui = GameUi();
    if (!ui) {
        g_uiHidden = 0, g_uiHideUi = nullptr;           // between games: the next one starts fresh
        g_shared->uiState &= 0x80000000;
        return;
    }
    if (ui != g_uiHideUi)
        g_uiHideUi = ui, g_uiHidden = 0, at = 0;
    for (int i = 0; i < UI_PART_COUNT; i++)             // turned off: show it again, once
        if ((g_uiHidden & (1u << i)) && !(want & (1u << i))) {
            UiHideCall((BYTE *)ui, i, false);
            g_uiHidden &= ~(1u << i);
        }
    bool fresh = (want & ~g_uiHidden) != 0;
    if (want && (fresh || now - at >= 1500)) {
        at = now;
        for (int i = 0; i < UI_PART_COUNT; i++)
            if (want & (1u << i)) {
                int r = UiHideCall((BYTE *)ui, i, true);
                if (r == 1)
                    g_uiHidden |= 1u << i;
                else if (r < 0)
                    g_shared->uiState |= 0x80000000;
            }
    }
    g_shared->uiState = (g_shared->uiState & 0x80000000) | g_uiHidden;
}

// -- the chat and the trigger messages hidden (layout 52) --------------------------------
// The game UI's message frames (its init +0x39c655, read by hand, pinned in test_gamedll): [ui+0x3e4]
// "WorldFrameMessage" (the game's own: not enough mana...), [ui+0x3f0] "WorldFrameTopMessage", [ui+0x3e8]
// "WorldFrameUnitMessage" (the maps' text messages: the one Clear messages empties), [ui+0x3ec]
// "WorldFrameChatMessage" (the chat: Clear chat's). Each a CSimpleMessageFrame (vtable +0xa7d2a8), a simple
// frame: hidden with its vt+0x64 (+0x13b940, which does nothing to a hidden one: [+0x94] 0), shown with vt+0x68
// (+0x13c390), as Hide the UI does the upper menu bar. Hidden, the lines still come in (and their time runs):
// shown again, the ones still up are there. Done again every 1.5 s, in case the game shows them.
static const DWORD RVA_MSG_FRAME_VT = 0xa7d2a8, RVA_SIMPLE_HIDE = 0x13b940, RVA_SIMPLE_SHOW = 0x13c390;
static const struct { const char *name; DWORD off; } MSG_HIDE[2] = { { "chat", UI_CHAT }, { "trigger messages", UI_MESSAGES } };
static DWORD g_mhHidden;            // bits hidden by us in this game
static void *g_mhUi;
static bool g_mhBad;
// one frame: 1 done, 0 not there, -1 refused (for good)
static int MsgHideCall(BYTE *ui, int i, bool hide) {
    BYTE *f = UiFrame(ui, MSG_HIDE[i].off);
    if (!f)
        return 0;
    __try {
        DWORD vt = *(DWORD *)f;
        if (vt != (DWORD)(g_base + RVA_MSG_FRAME_VT) || *(DWORD *)(vt + 0x64) != (DWORD)(g_base + RVA_SIMPLE_HIDE)
            || *(DWORD *)(vt + 0x68) != (DWORD)(g_base + RVA_SIMPLE_SHOW)) {
            Log("hide %s: the frame %p has vtable +%06lX (hide +%06lX), not a CSimpleMessageFrame's +%06lX: refusing", MSG_HIDE[i].name, f,
                vt - (DWORD)g_base, *(DWORD *)(vt + 0x64) - (DWORD)g_base, RVA_MSG_FRAME_VT);
            return -1;
        }
        if (hide && UiStillHidden(f, false))
            return 1;
        ((FrameFn)(g_base + (hide ? RVA_SIMPLE_HIDE : RVA_SIMPLE_SHOW)))(f, 0);
        static int said[2][2];
        if (!said[i][hide])
            said[i][hide] = 1, Log("hide %s: %s (frame %p)", MSG_HIDE[i].name, hide ? "hidden" : "shown again", f);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("hide %s: the game's call faulted: refusing", MSG_HIDE[i].name);
        return -1;
    }
}
static void MsgHidePass() {
    static DWORD at;
    DWORD want = g_mhBad ? 0 : g_shared->mhOn & 3, now = GetTickCount();
    void *ui = GameUi();
    if (!ui) {
        g_mhHidden = 0, g_mhUi = nullptr;               // between games: the next one starts fresh
        g_shared->mhState &= 0x80000000;
        return;
    }
    if (ui != g_mhUi)
        g_mhUi = ui, g_mhHidden = 0, at = 0;
    for (int i = 0; i < 2; i++)                         // turned off: shown again, once
        if ((g_mhHidden & (1u << i)) && !(want & (1u << i))) {
            if (MsgHideCall((BYTE *)ui, i, false) < 0)
                g_mhBad = true, g_shared->mhState |= 0x80000000;
            g_mhHidden &= ~(1u << i);
        }
    if (want && ((want & ~g_mhHidden) || now - at >= 1500)) {
        at = now;
        for (int i = 0; i < 2; i++)
            if (want & (1u << i)) {
                int r = MsgHideCall((BYTE *)ui, i, true);
                if (r == 1)
                    g_mhHidden |= 1u << i;
                else if (r < 0)
                    g_mhBad = true, g_shared->mhState |= 0x80000000;
            }
    }
    g_shared->mhState = (g_shared->mhState & 0x80000000) | g_mhHidden;
}


// -- WFE's widescreen UI layout ("Upgraded UI") ------------------------------------------
// On a wide window the game draws its 0.8 x 0.6 UI stretched. WFE's Upgraded
// UI ([UPGRADEDUI] ISENABLED, aspect index 1 = 16:9) lays the frames out
// again in that same space so they look right: narrower widths and moved
// anchors, frame by frame, from its tables (study_upgradedui_a/b/c.md, each
// value read in WFEDll). Here the same calls on the game thread: each frame's
// own anchors and size are saved before its first change (WFE's 0x10087510:
// the 9 point slots at layout+8, width +0x58, height +0x5c), the layout is
// applied at game start and again every 2 s (the game may move frames
// itself), and turning it off puts every saved frame back (WFE's 0x100872d0).
// A frame's layout part, as WFE's 0x10087510 finds it: the object itself for
// a region (CSimpleRegion / CSimpleFontString / CSimpleTexture vtable) or a
// simple frame ([+0x68] a CSimpleTop), frame+0xb4 for a CFrame ([+0x44] is
// itself), else none (WFE leaves it alone too). Some of WFE's writes skip
// that and go to [frame+0x58] directly (hero buttons, a button's [+0x194]):
// "raw" here. Only on a window at least 1.5 wide for 1 tall: WFE's 4:3
// values are a different layout, not the game's.
// Every op below was checked by hand in WFEDll (2026-10-26) after the first
// version crashed: the studies had the upper menu bar's anchor on the wrong
// child and relative to the bar's +0xb4, which a simple frame doesn't have.
struct LaySave { BYTE *frame, *lay; SavedPoint pts[9]; float w, h; bool raw, cleared; };
static const DWORD RVA_REGION_VT = 0xa7d100, RVA_TEXTURE_VT = 0xa7d13c;   // WFE's [0x1013aa34], - (CSimpleTop's +0xa7cae4: [0x1013a4f8], with the ping)
static LaySave g_ul[160];
static int g_ulN;
static void *g_ulUi;                // the game UI the saves belong to
static bool g_ulBad;                // a frame's point couldn't be read: no more layout this session
static DWORD g_ulAt;

static int g_ulLogSaves;             // log this many more saves (a handler's first frames)
static BYTE *V(BYTE *f);
static BYTE *LayOf(BYTE *f) {
    if (!f)
        return nullptr;
    DWORD vt = *(DWORD *)f;
    if (vt == (DWORD)(g_base + RVA_REGION_VT) || vt == (DWORD)(g_base + RVA_FONTSTRING_VTABLE) || vt == (DWORD)(g_base + RVA_TEXTURE_VT))
        return f;                                   // kind 1: a region
    BYTE *top = V(*(BYTE **)(f + 0x68));
    if (top && *(DWORD *)top == (DWORD)(g_base + RVA_SIMPLE_TOP_VT))
        return f;                                   // kind 2: a simple frame
    if (*(BYTE **)(f + 0x44) == f)
        return f + FRAME_LAYOUT;                    // kind 3: a CFrame
    return nullptr;
}

static bool LayoutCapture(BYTE *f, BYTE *lay, bool raw, LaySave &s);
// a frame's own anchors and size, once per game (nullptr: refused, or no layout part)
static LaySave *UlSave(BYTE *f, bool raw = false) {
    if (!V(f))
        return nullptr;
    for (int i = 0; i < g_ulN; i++)
        if (g_ul[i].frame == f && g_ul[i].raw == raw)
            return &g_ul[i];
    if (g_ulN >= (int)(sizeof(g_ul) / sizeof(g_ul[0])))
        return nullptr;
    BYTE *lay = raw ? f : LayOf(f);
    if (!lay) {
        if (g_ulLogSaves > 0)           // WFE leaves these alone too (0x10087510 kind 0)
            g_ulLogSaves--, Log("  frame %p (vtable +%06lX): no layout part of a known kind, left alone", f, *(DWORD *)f - (DWORD)g_base);
        return nullptr;
    }
    LaySave &s = g_ul[g_ulN];
    if (!LayoutCapture(f, lay, raw, s))
        return nullptr;
    g_ulN++;
    if (g_ulLogSaves > 0) {             // the first frames of a handler, the first time: their own anchors
        g_ulLogSaves--;
        char b[240];
        int o = 0;
        for (int i = 0; i < 9; i++)
            if (s.pts[i].kind)
                o += sprintf_s(b + o, sizeof(b) - o, " %d:%s %.4f,%.4f", i, s.pts[i].kind == 2 ? "rel" : "abs", s.pts[i].x, s.pts[i].y);
        Log("  frame %p (layout +%lX): %.4f x %.4f, points%s", f, (DWORD)(s.lay - f), s.w, s.h, o ? b : " none");
    }
    return &s;
}
// a frame's anchors and size into s (false: a point of neither kind, logged)
static bool LayoutCapture(BYTE *f, BYTE *lay, bool raw, LaySave &s) {
    s.frame = f, s.lay = lay, s.raw = raw, s.cleared = false;
    for (int i = 0; i < 9; i++) {
        BYTE *pt = *(BYTE **)(s.lay + LAYOUT_POINTS + i * 4);
        s.pts[i] = {};
        if (!pt)
            continue;
        DWORD vt = *(DWORD *)pt;
        if (vt == (DWORD)(g_base + RVA_REL_POINT_VT))
            s.pts[i] = { 2, *(DWORD *)(pt + 4), pt[8], *(float *)(pt + 0xc), *(float *)(pt + 0x10) };
        else if (vt == (DWORD)(g_base + RVA_ABS_POINT_VT))
            s.pts[i] = { 1, 0, 0, *(float *)(pt + 4), *(float *)(pt + 8) };
        else {
            Log("UI layout: frame %p's point %d has vtable %08lX, neither kind: stopping (it couldn't be put back)", f, i, vt);
            g_ulBad = true;
            return false;
        }
    }
    s.w = *(float *)(s.lay + 0x58), s.h = *(float *)(s.lay + 0x5c);
    return true;
}
static void UlRestore(LaySave &s) {
    Game(RVA_CLEAR_POINTS, s.lay, { 1 });
    for (int i = 0; i < 9; i++) {
        const SavedPoint &p = s.pts[i];
        if (p.kind == 2)
            Game(RVA_SET_POINT, s.lay, { (DWORD)i, p.rel, p.relPt, F(p.x), F(p.y), 1 });
        else if (p.kind == 1)
            Game(RVA_SET_ABS_POINT, s.lay, { (DWORD)i, F(p.x), F(p.y), 1 });
    }
    *(float *)(s.lay + 0x58) = s.w;
    Game(RVA_LAYOUT_REFRESH, s.lay, { 0 });
    *(float *)(s.lay + 0x5c) = s.h;
    Game(RVA_LAYOUT_REFRESH, s.lay, { 0 });
}

// the ops (each saves the frame first; a frame that can't be saved is left alone)
static void UlWidth(BYTE *f, float w, bool raw = false) {
    LaySave *s = UlSave(f, raw);
    if (s && *(float *)(s->lay + 0x58) != w)
        *(float *)(s->lay + 0x58) = w, Game(RVA_LAYOUT_REFRESH, s->lay, { 0 });
}
static void UlHeight(BYTE *f, float h, bool raw = false) {
    LaySave *s = UlSave(f, raw);
    if (s && *(float *)(s->lay + 0x5c) != h)
        *(float *)(s->lay + 0x5c) = h, Game(RVA_LAYOUT_REFRESH, s->lay, { 0 });
}
// Every op checks the frame first and only calls the game when it isn't so
// already: the layout is applied again every 2 s, and setting a point the
// frame already has still makes the game lay it out again (the minimap
// flickered with it, the user's report).
static bool HasPoint(BYTE *lay, DWORD pt, BYTE *rel, DWORD relPt, float x, float y) {
    BYTE *p = pt < 9 ? *(BYTE **)(lay + LAYOUT_POINTS + pt * 4) : nullptr;
    if (!p)
        return false;
    if (rel)
        return *(DWORD *)p == (DWORD)(g_base + RVA_REL_POINT_VT) && *(BYTE **)(p + 4) == rel && p[8] == relPt
            && *(float *)(p + 0xc) == x && *(float *)(p + 0x10) == y;
    return *(DWORD *)p == (DWORD)(g_base + RVA_ABS_POINT_VT) && *(float *)(p + 4) == x && *(float *)(p + 8) == y;
}
// a raw SetPoint: the object itself is the layout, as WFE passes it in places. true: it changed
static bool UlPointRaw(BYTE *f, DWORD pt, BYTE *rel, DWORD relPt, float x, float y) {
    LaySave *s = UlSave(f, true);
    if (!s || !rel || HasPoint(s->lay, pt, rel, relPt, x, y))
        return false;
    Game(RVA_SET_POINT, s->lay, { pt, (DWORD)rel, relPt, F(x), F(y), 1 });
    return true;
}
// rel: the layout part anchored to (as WFE passes it). true: it changed
static bool UlPoint(BYTE *f, DWORD pt, BYTE *rel, DWORD relPt, float x, float y) {
    LaySave *s = UlSave(f);
    if (!s || !rel || HasPoint(s->lay, pt, rel, relPt, x, y))
        return false;
    Game(RVA_SET_POINT, s->lay, { pt, (DWORD)rel, relPt, F(x), F(y), 1 });
    return true;
}
static void UlAbs(BYTE *f, DWORD pt, float x, float y) {
    LaySave *s = UlSave(f);
    if (s && !HasPoint(s->lay, pt, nullptr, 0, x, y))
        Game(RVA_SET_ABS_POINT, s->lay, { pt, F(x), F(y), 1 });
}
// cleared once a game (the points set after it stay ours; one the game changes is set again by its op)
static void UlClear(BYTE *f, bool raw = false) {
    LaySave *s = UlSave(f, raw);
    if (s && !s->cleared)
        Game(RVA_CLEAR_POINTS, s->lay, { 1 }), s->cleared = true;
}
// a game object: its vtable is in the game's data (else nullptr: nothing is written to it)
static BYTE *V(BYTE *f) {
    if (!f || (DWORD)(f - (BYTE *)0x10000) > 0x7ffeffff)
        return nullptr;
    DWORD vt = *(DWORD *)f;
    return vt >= (DWORD)g_base && vt - (DWORD)g_base < g_imageSize && !PageIs((void *)vt, EXEC) ? f : nullptr;
}
static BYTE *P(BYTE *f, DWORD off) { return f ? V(*(BYTE **)(f + off)) : nullptr; }

// WFE's handlers' widescreen path (aspect index 1), in its order (0x100919a0)
// One function per handler: they're taken one at a time the first time in a
// game (each logged first, with its frame's class), so a log shows how far
// it got; each is guarded on its own.
static void UlMinimap(BYTE *ui, BYTE *root) {
    // ISMINIMAP 0x1008a250: two corners, then CMinimap +0xe4 as WFE does
    BYTE *mm = P(ui, 0x3c0);
    if (mm) {
        bool moved = UlPoint(mm, 6, root, 6, 0.1075f, 0.007f);
        moved |= UlPoint(mm, 2, root, 6, 0.210f, 0.145f);
        DWORD f = *(DWORD *)(*(DWORD *)mm + 0xe4);
        if (moved && IsGameCode((BYTE *)f))             // its refresh only when it moved (every 2 s it flickered)
            ((FrameFn)f)(mm, 0);
    }
}
static void UlMinimapButtons(BYTE *ui, BYTE *root) {
    // ISMINIMAPBUTTONS 0x1008a580: 5 buttons
    for (DWORD o = 0x408; o <= 0x418; o += 4) {
        UlWidth(P(ui, o), 0.016f);
        UlPoint(P(ui, o), 0, root, 0, 0.2165f, -0.456f);
    }
}
static void UlHeroes(BYTE *ui, BYTE *) {
    // ISHEROBAR 0x1008b2b0: every hero button and its parts
    BYTE *hb = P(ui, 0x3dc);
    if (hb) {
        int rows = *(int *)(hb + 0x124), cols = *(int *)(hb + 0x128);
        for (int r = 0; rows > 0 && rows <= 12 && cols > 0 && cols <= 12 && r < rows; r++)
            for (int c = 0; c < cols; c++) {
                BYTE *b = GridButton(hb, r, c);
                if (!b)
                    continue;
                UlWidth(b, 0.0275f, true);          // all four straight to +0x58
                UlWidth(P(b, 0x1cc), 0.0275f, true);
                UlWidth(P(b, 0x1d0), 0.0275f, true);
                UlWidth(P(b, 0x194), 0.0125f, true);
            }
    }
}
static const float CARD_BUTTON_W = 0.0275f, CARD_BUTTON_H = 0.039f;   // the Widescreen UI's command buttons (WFE's width, the game's height)
static const float CARD_Y = 0.003f - 0.0045f;
static void UlCard(BYTE *ui, BYTE *root) {
    // ISABILITYBAR 0x1008c0a0: the command card narrower, its buttons and their small part too, to the top right
    BYTE *card = P(ui, 0x3c8);
    if (card) {
        UlWidth(card, 0.130f);
        int rows = *(int *)(card + 0x124), cols = *(int *)(card + 0x128);
        for (int r = 0; rows > 0 && rows <= 3 && cols > 0 && cols <= 4 && r < rows; r++)
            for (int c = 0; c < cols; c++)
                if (BYTE *b = GridButton(card, r, c))
                    UlWidth(b, CARD_BUTTON_W), UlWidth(P(b, 0x194), 0.0125f, true);
        // WFE's y is 0.003; the user's 1080p screenshot showed each row ~6.5 px (0.0045) above the inventory's: lowered to line up
        UlPoint(card, 8, root, 8, -0.107f, CARD_Y);
    }
}
static void UlPortrait(BYTE *ui, BYTE *) {
    // ISPORTRAIT 0x1008ac30: narrower, anchored to [ui+0x424]'s layout
    if (BYTE *pf = P(ui, UI_PORTRAIT))
        if (BYTE *pa = P(ui, 0x424))
            UlWidth(pf, 0.060f), UlPoint(pf, 6, pa + FRAME_LAYOUT, 6, 0.260f, 0.031f);
}
static bool g_icDone;                // the cover is off the screen now
static void UlCover(BYTE *ui, BYTE *) {
    // ISINVENTORYCOVER 0x1008bc80; with it off (icOn: WFE's cl = 0, 0x1008bf29) its bottom right
    // corner goes to x 2.0 ([0x100fa8b8]), off the screen to the right, Widescreen UI or not
    BYTE *info0 = P(ui, 0x3c4);
    BYTE *cover = P(info0, 0x14c);
    g_icDone = false;
    if (!cover)
        return;
    if (!g_shared->icOn) {
        UlWidth(cover, 0.095f), UlClear(cover), UlAbs(cover, 8, 0.550f, 0);
        return;
    }
    UlClear(cover), UlAbs(cover, 8, 2.0f, 0);
    LaySave *sv = UlSave(cover);
    g_icDone = sv && HasPoint(sv->lay, 8, nullptr, 0, 2.0f, 0);
    static bool logged;
    if (g_icDone && !logged)
        logged = true, Log("inventory cover: moved off the screen (frame %p)", cover);
}
static void UlItems(BYTE *ui, BYTE *root) {
    BYTE *info0 = P(ui, 0x3c4);
    // ISITEMBAR 0x1008d790: the inventory around the screen's centre, its slots 2 a row
    if (BYTE *inv = P(info0, 0x150)) {
        UlClear(inv), UlPoint(inv, 4, root, 4, 0.110f, -0.175f);
        BYTE *list = P(info0, 0x148);
        int n = list ? *(int *)(list + 0x12c) : 0;
        float y0 = (float)(n >> 1) * 0.039f - 0.32f;
        for (int i = 0; n > 0 && n <= 6 && i < n; i++)
            if (BYTE *slot = ItemButton(ui, i)) {
                UlClear(slot), UlWidth(slot, 0.021f);
                UlPoint(slot, 4, root, 4, (float)(i & 1) * 0.030f + 0.0975f, y0 - (float)(i >> 1) * 0.039f);
                UlWidth(P(slot, 0x194), 0.013f, true);
            }
    }
}

// ISINFOBAR 0x10090940 (read by hand: 0x100909d3..0x100916cf): the info panel
// [ui+0x3c4] to the console's bottom left at 0.33, its unit panel P = [+0x130]:
// P's [+0x128] (the name) on P's top, the two bars [+0x144] / [+0x148] (XP,
// ...) 0.135 wide, and each stat block Q = [P+0x14c..0x168]: its icon
// [Q+0x124] 0.02 wide, some anchored to Q's corner, and its text [Q+0x134]
// beside the icon. Raw pointers where WFE passes them raw.
static void UlInfo(BYTE *ui, BYTE *) {
    BYTE *info = P(ui, 0x3c4), *con = P(ui, 0x428), *pp = P(info, 0x130);
    if (!info || !con || !pp)
        return;
    UlClear(info), UlPoint(info, 6, con, 6, 0.33f, 0);
    UlPoint(P(pp, 0x128), 1, pp, 1, -0.0225f, 0);
    UlWidth(P(pp, 0x144), 0.135f), UlWidth(P(pp, 0x148), 0.135f);
    static const struct { DWORD off; int anchor; bool text; } Q[] = {
        { 0x14c, -1, true }, { 0x150, 0, true }, { 0x154, -1, true }, { 0x158, 0, true },
        { 0x15c, 0, false }, { 0x160, -1, false }, { 0x164, 3, false }, { 0x168, 3, false } };
    for (const auto &q : Q) {
        BYTE *blk = P(pp, q.off), *icon = P(blk, 0x124);
        if (!blk || !icon)
            continue;
        UlWidth(icon, 0.02f);
        if (q.off == 0x164)
            UlHeight(icon, 0.034f);
        if (q.anchor >= 0)
            UlPoint(icon, (DWORD)q.anchor, blk, (DWORD)q.anchor, -0.01f, 0);
        if (q.text)
            if (BYTE *t = P(blk, 0x134))
                UlPointRaw(t, 4, icon, 8, -0.004f, 0.00687f);
    }
}

// ISUPPERMENUBAR 0x10087cf0 (read by hand): the bar [ui+0x3d0] (CUpperButtonBar)
// isn't moved; its Quests button [bar+0x138] (the leftmost) 0.064 wide (.rdata
// 0x100fabd0[0]) and its top left on the game UI's at 0.1, 0 (0x100fad10[0];
// pushes 1, 0, x, 0, ui+0xb4, 0 at 0x10087f4c), the Menu [+0x130], Allies
// [+0x134] and Chat [+0x160] buttons 0.064 wide too. Each through its layout
// part (0x10087510 states 0x1013e7b0 / e930 / eab0 / ec30). WFE's bar show
// (vtable +0x68) and its quest sprite squeeze (0x10087750) are left out.
static void UlMenuBar(BYTE *ui, BYTE *root) {
    BYTE *bar = P(ui, 0x3d0), *quests = P(bar, 0x138);
    if (!quests)
        return;
    UlWidth(quests, 0.064f);
    UlPoint(quests, 0, root, 0, 0.1f, 0);
    UlWidth(P(bar, 0x130), 0.064f), UlWidth(P(bar, 0x134), 0.064f), UlWidth(P(bar, 0x160), 0.064f);
}

// ISRESOURCEBAR 0x10088100 (read by hand): the bar [ui+0x3cc] (CResourceBar) stays;
// its two font strings [+0x148] / [+0x14c] raw, top to the game UI's top at
// -0.045 / 0.0375, -0.1 (0x100881fd / 0x10088237); its first 7 regions (the
// list [bar+0xd8], next [link+4], region [link+8], as the console's; states
// 0x1013edb0 + i * 0x180), each anchored to the bar raw at y -0.003125:
// 0..2 0.0125 wide (0x100faa10[0]), top left at -0.015 / 0.05 / 0.115
// (0x100fae90 / fab40 / fac20), 3..6 top right at -0.2975 / -0.2325 /
// -0.1675 / -0.0925 (0x100fafc0 / fafa0 / faf90 / faf10), in WFE's order.
static void UlResources(BYTE *ui, BYTE *root) {
    BYTE *bar = P(ui, 0x3cc);
    if (!bar)
        return;
    UlPointRaw(P(bar, 0x148), PT_TOP, root, PT_TOP, -0.045f, -0.1f);
    UlPointRaw(P(bar, 0x14c), PT_TOP, root, PT_TOP, 0.0375f, -0.1f);
    BYTE *r[7] = {};
    int n = 0;
    for (BYTE *l = *(BYTE **)(bar + 0xd8); l && (DWORD)(l - (BYTE *)0x10000) <= 0x7ffeffff && n < 7; l = *(BYTE **)(l + 4))
        r[n++] = V(*(BYTE **)(l + 8));
    static void *logged;
    if (logged != ui) {
        logged = ui;
        for (int i = 0; i < n; i++) {
            char rtti[64] = "";
            if (r[i])
                RttiName(*(DWORD *)r[i], g_imageSize, rtti, sizeof(rtti));
            Log("  resource bar region %d: %p %s", i, r[i], r[i] ? (rtti[0] ? rtti : "no RTTI") : "not an object");
        }
    }
    const float Y = -0.003125f;
    UlWidth(r[0], 0.0125f), UlPoint(r[0], 0, bar, 0, -0.015f, Y);
    UlPoint(r[3], 2, bar, 2, -0.2975f, Y);
    UlWidth(r[1], 0.0125f), UlPoint(r[1], 0, bar, 0, 0.05f, Y);
    UlPoint(r[4], 2, bar, 2, -0.2325f, Y);
    UlWidth(r[2], 0.0125f), UlPoint(r[2], 0, bar, 0, 0.115f, Y);
    UlPoint(r[5], 2, bar, 2, -0.1675f, Y);
    UlPoint(r[6], 2, bar, 2, -0.0925f, Y);
}

// ISIDLEWORKERS 0x1008afa0 (read by hand): [ui+0x3e0] (CPeonBar, a simple frame)
// 0.0275 wide (0x100fab00[0]), its bottom left on the game UI's at 0.1, 0.1725
// (0x100fad20[0]; pushes 1, y, x, 6, ui+0xb4, 6 at 0x1008b227); no clear.
static void UlIdle(BYTE *ui, BYTE *root) {
    if (BYTE *pb = P(ui, 0x3e0))
        UlWidth(pb, 0.0275f), UlPoint(pb, 6, root, 6, 0.1f, 0.1725f);
}

// ISTIMEOFDAYINDICATOR 0x1008b880 (read by hand): [ui+0x3f8] (CTimeOfDayIndicator,
// a CFrame: its layout +0xb4) cleared and its centre at 0.1635, 0 on the screen
// (0x100fad40[0]; SetAbsPoint pushes 1, 0, x, 4 at 0x1008bbad). The clock
// model's x squeeze (0.75, 0x100fae10) goes with the other models.
static void UlTimeOfDay(BYTE *ui, BYTE *) {
    if (BYTE *tod = P(ui, 0x3f8))
        UlClear(tod), UlAbs(tod, PT_CENTER, 0.1635f, 0);
}

// ISTOOLTIP 0x10091730 (read by hand): the tooltip [ui+0x1cc] (CUberToolTipWar3,
// made by the game the first time one shows) raw, its bottom right to the game
// UI's top left at 0.6875 (0x100fa874 with Upgraded UI), -0.435 (pushes 1, y,
// x, 0, ui+0xb4, 8 at 0x100918fe). WFE's [INTERFACE] ISCUSTOMUIDRAW
// ([0x1013d0f8]) only skips it when its tooltip follows the cursor.
static void UlTooltip(BYTE *ui, BYTE *root) {
    if (BYTE *tt = P(ui, 0x1cc))
        UlPointRaw(tt, 8, root, 0, 0.6875f, -0.435f);
}

// 0x10088b90 (read by hand; the studies called it black bars): the message frames
// (CSimpleMessageFrame): the world messages [ui+0x3e4] bottom to the console
// [ui+0x428]'s bottom (raw) at -0.025 (0x100fab90[0]), 0.18; the unit messages
// [ui+0x3e8] bottom to their top (raw) at -0.098125 + 0.025 (0x100fa98c),
// 0.0005, so they stay where they were. All three or nothing.
static void UlMessages(BYTE *ui, BYTE *) {
    BYTE *con = P(ui, 0x428), *msg = P(ui, 0x3e4), *unit = P(ui, 0x3e8);
    if (!con || !msg || !unit)
        return;
    UlPoint(msg, PT_BOTTOM, con, PT_BOTTOM, -0.025f, 0.18f);
    UlPoint(unit, PT_BOTTOM, msg, PT_TOP, -0.098125f + 0.025f, 0.0005f);
}

// 0x10088dd0 (read by hand): the chat box [ui+0x3fc] (CChatEditBar, a CFrame)
// left / right to the full-screen frame [ui+0x41c]'s bottom corners (its +0xb4)
// at +-0.25 (0x100fad80 / 0x100fafb0[0]), 0.2: clear of the minimap. The
// two slots replaced, no clear (pushes 1, y, x, 6, rel, 3 / 1, y, x, 8, rel, 5).
static void UlChat(BYTE *ui, BYTE *) {
    BYTE *chat = P(ui, 0x3fc), *full = P(ui, 0x41c);
    if (chat && full)
        UlPoint(chat, 3, full + FRAME_LAYOUT, 6, 0.25f, 0.2f), UlPoint(chat, 5, full + FRAME_LAYOUT, 8, -0.25f, 0.2f);
}

// ISCONSOLE 0x100890c0 (read by hand 0x10089113..0x1008a213, its apply 0x100873d0):
// the console's 9 background textures (ConsoleTextures, WFE's states 0x1013fb30
// + i * 0x180), each cleared, sized and put on the console [ui+0x428]'s same
// point (raw) at x, 0: the 4:3 art squeezed into the middle of the screen,
// every width x 0.75 (aspect index 1 of the tables below; the case's point at
// 0x10089367 .. 0x1008a08d). Hiding them stays with Hide the UI.
static const struct { float w, h, x; DWORD pt; } UL_CONSOLE[9] = {
    { 0.192f, 0.032f, 0.0993f, 0 },         // 0x100891bd: width 0x100face0, x 0x100facf0, height 0.032
    { 0.065f, 0.032f, 0.2915f, 0 },         // 0x10089370: 0x100fabe0, 0x100fadb0
    { 0.040185f, 0.032f, -0.31525f, 2 },    // 0x10089520: 0x100faba0, 0x100fafd0
    { 0.192f, 0.032f, -0.123f, 2 },         // 0x100896d3: 0x100facc0, 0x100faf70
    { 0.0228f, 0.032f, -0.10085f, 2 },      // 0x10089860: 0x100faaa0, 0x100faf30
    { 0.192f, 0.176f, 0.1f, 6 },            // 0x100899d2: 0x100facd0, 0x100fad00
    { 0.192f, 0.15f, 0.292f, 6 },           // 0x10089b70: 0x100facd0, 0x100fada0
    { 0.192f, 0.176f, -0.125f, 8 },         // 0x10089d26: 0x100facd0, 0x100faf80
    { 0.025f, 0.176f, -0.1f, 8 },           // 0x10089edc: 0x100faae0, 0x100faf40
};
static void UlConsole(BYTE *ui, BYTE *) {
    BYTE *con = P(ui, UI_CONSOLE), *tex[9];
    int n = con ? ConsoleTextures(con, tex, nullptr) : 0;
    for (int i = 0; i < n; i++) {
        const auto &c = UL_CONSOLE[i];
        UlClear(tex[i]), UlWidth(tex[i], c.w), UlHeight(tex[i], c.h);
        UlPoint(tex[i], c.pt, con, c.pt, c.x, 0);
    }
}

// ISBUFFBAR 0x100902e0 (read by hand 0x1009033f..0x100908f6): the buff bar
// B = [[[ui+0x3c4]+0x130]+0x16c] (CBuffBar), all raw (no 0x10087510 here):
// cleared, k x cols x 0.0182725 wide (0x100faa70[0]) and rows x 0.0165 (x h)
// high (0x100fab50[0]), its bottom right on the game UI's at cols x 0.0182725
// - 0.435 (0x100fa860), y; its label [B+0x15c] right to B's left at -0.0025
// (0x100fa948); each indicator 0.0182725 x 0.0165. WFE's [BUFFUI] options:
// ISDRAWBUFFDURATION (it draws the seconds under the buffs: here when the
// timers are drawn in the game, itOn) k = 1.1 (0x100fa89c), h = 1.25
// (0x100fa8a0), y = 0.00375 (0x100fa6dc), else k = 1.05 (0x100fa898), h = 1,
// y = 0 (0x10090761..0x10090787); ISUPGRADEDBUFFBAR (ulOn bit 2) raises it
// by rows x 0.0165 + 0.13 (0x100fa7e8, 0x1009079a) and puts the label off
// at x -1 (0x100fa9c0, 0x100907fa). WFE's show / hide of the bar with its UI
// is Hide the UI's (BuffBarCall). One change from WFE (the user's, 2026-10-27): WFE's icons come
// out wider than tall (0.0182725 x 0.0165 in the 4:3 UI, stretched sideways on a 16:9 screen: about
// 1.5 : 1, next to the nearly square command buttons, 0.0275 x 0.039), so each icon gets the command
// buttons' shape (BUFF_ICON_W) at WFE's height, the bar its gaps over that, and its left edge
// stays where WFE's is.
static const float BUFF_W = 0.0182725f, BUFF_H = 0.0165f;
static const float BUFF_ICON_W = BUFF_H * CARD_BUTTON_W / CARD_BUTTON_H;
static float BuffBarScale() {
    float k = g_shared->bbScale;
    return k > 1 && k <= 2 ? k : 1;
}
static void UlBuffs(BYTE *ui, BYTE *root) {
    BYTE *bar = P(P(P(ui, 0x3c4), 0x130), 0x16c);
    if (!bar)
        return;
    int rows = *(int *)(bar + 0x124), cols = *(int *)(bar + 0x128);
    if (rows < 1 || rows > 4 || cols < 1 || cols > 16)
        return;
    // bbScale: the bar and its icons k times bigger, WFE's left edge kept (its right edge moves out)
    bool dur = g_shared->itOn != 0, up = (g_shared->ulOn & 2) != 0;
    float k = BuffBarScale(), gap = dur ? 1.1f : 1.05f, bw = gap * (float)cols * BUFF_ICON_W;
    float left = (float)cols * BUFF_W - 0.435f - gap * (float)cols * BUFF_W;    // WFE's left edge
    float h = (float)rows * BUFF_H, y = dur ? 0.00375f : 0;
    if (up)
        y += h * k + 0.13f;
    UlClear(bar, true);
    UlWidth(bar, bw * k, true), UlHeight(bar, (dur ? h * 1.25f : h) * k, true);
    UlPointRaw(bar, 8, root, 8, left + bw * k, y);
    BYTE *label = P(bar, 0x15c);
    if (label && *(DWORD *)label == (DWORD)(g_base + RVA_FONTSTRING_VTABLE))
        UlPointRaw(label, 5, bar, 3, up ? -1.0f : -0.0025f, 0);
    for (int r = 0; r < rows; r++)
        for (int c = 0; c < cols; c++)
            if (BYTE *b = GridButton(bar, r, c))
                UlWidth(b, BUFF_ICON_W * k, true), UlHeight(b, BUFF_H * k, true);
}

// A bigger buff bar without the widescreen UI (bbScale). The bar is a grid (CBuffBar: 1 row of 8
// CBuffIndicators, its ctor +0x3d0100: 0.12 x 0.015, each icon 0.015 x 0.015, +0x13d380(1, 8));
// a grid lays its cells out again whenever its rect changes (CBuffBar vt+0 = +0x13cc90: cell =
// the rect / rows or columns, each item pointed to its cell), and the info panel pins the bar by
// its bottom right (+0x3e8126: SetPoint 8 -> 8, -0.003, 0.0057). So the bar and each icon get
// k times the game's size here, and the bar grows left and up with its icons spread over it. The
// width / height written as the layout ops do (+0x58 / +0x5c, the layout refresh), only when not
// so already; back to the game's sizes when off. With the widescreen UI on, its UlBuffs does it.
static const float GAME_BUFF_BAR_W = 0.12f, GAME_BUFF_BAR_H = 0.015f, GAME_BUFF_ICON = 0.015f;
static const DWORD RVA_BUFF_INDICATOR_VT = 0xaad470;
static float g_bbApplied;          // the scale this pass left the bar at (0: the game's own)
static bool SizeRaw(BYTE *f, float w, float h) {
    bool changed = false;
    if (fabsf(*(float *)(f + LAYOUT_WIDTH) - w) > 1e-6f)
        *(float *)(f + LAYOUT_WIDTH) = w, Game(RVA_LAYOUT_REFRESH, f, { 0 }), changed = true;
    if (fabsf(*(float *)(f + LAYOUT_HEIGHT) - h) > 1e-6f)
        *(float *)(f + LAYOUT_HEIGHT) = h, Game(RVA_LAYOUT_REFRESH, f, { 0 }), changed = true;
    return changed;
}
static void BuffBarSizePass() {
    static bool bad;
    float k = BuffBarScale();
    if (bad || g_shared->ulOn || k == 1 && !g_bbApplied) {
        if (!bad)
            g_shared->bbState = g_shared->ulOn && k > 1 ? 1 : 0;
        if (g_shared->ulOn)
            g_bbApplied = 0;                    // the widescreen UI's layout has it (and puts back what it found)
        return;
    }
    BYTE *ui = (BYTE *)GameUi();
    int rows, cols;
    BYTE *bar = BuffBarOf(ui, &rows, &cols);
    if (!bar) {
        g_shared->bbState = k > 1 ? 2 : 0;
        return;
    }
    __try {
        if (*(DWORD *)bar != (DWORD)(g_base + RVA_BUFF_BAR_VT)) {
            bad = true, g_shared->bbState = 3;
            Log("buff bar size: the bar %p has vtable +%06lX, not CBuffBar's +%06lX: refused", bar, *(DWORD *)bar - (DWORD)g_base, RVA_BUFF_BAR_VT);
            return;
        }
        int n = SizeRaw(bar, GAME_BUFF_BAR_W * (float)cols / 8 * k, GAME_BUFF_BAR_H * (float)rows * k);
        for (int r = 0; r < rows; r++)
            for (int c = 0; c < cols; c++)
                if (BYTE *b = GridButton(bar, r, c))
                    n += *(DWORD *)b == (DWORD)(g_base + RVA_BUFF_INDICATOR_VT) && SizeRaw(b, GAME_BUFF_ICON * k, GAME_BUFF_ICON * k);
        if (n && g_bbApplied != k)
            Log("buff bar size: x%.2f (%d frames resized; bar %p %dx%d)", k, n, bar, rows, cols);
        g_bbApplied = k > 1 ? k : 0;
        g_shared->bbState = k > 1 ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        bad = true, g_shared->bbState = 3;
        Log("buff bar size: resizing faulted: left to the game");
    }
}

// The buff bar raised over the console without the Widescreen UI (bbUp, layout 35; the user's ask
// 2026-10-30): as the Widescreen UI's UlBuffs does it for WFE's ISUPGRADEDBUFFBAR, its bottom right on
// the game UI's at the bar's height + 0.13 (the console's top, 0x100fa7e8), its right edge where the
// game put it (its laid-out rect +0x50 against the UI's 0.8 width), and its label off at x -1. The
// bar's and the label's own anchors are saved first and put back when off or on unload; set again
// when the game anchors the bar anew (the info panel's +0x3e8126); forgotten with the game UI.
static LaySave g_bbUpBar, g_bbUpLabel;
static bool g_bbUpApplied, g_bbUpHasLabel;
static BYTE *g_bbUpUi;
static float g_bbUpX;
static void BuffBarRaiseBack() {
    if (!g_bbUpApplied)
        return;
    g_bbUpApplied = false;
    __try {
        UlRestore(g_bbUpBar);
        if (g_bbUpHasLabel)
            UlRestore(g_bbUpLabel);
        Log("buff bar raise: off (the bar's own anchors back)");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("buff bar raise: putting the bar back faulted");
    }
}
static void BuffBarRaisePass() {
    static bool bad;
    BYTE *ui = (BYTE *)GameUi();
    if (ui != g_bbUpUi)
        g_bbUpApplied = false, g_bbUpUi = ui;   // a new game UI: its frames aren't the saved ones
    bool want = g_shared->bbUp && !g_shared->ulOn && !bad;
    if (!want) {
        BuffBarRaiseBack();
        if (!bad)
            g_shared->bbUpState = 0;
        return;
    }
    int rows, cols;
    BYTE *bar = BuffBarOf(ui, &rows, &cols);
    if (!bar) {
        g_shared->bbUpState = 2;
        return;
    }
    __try {
        if (*(DWORD *)bar != (DWORD)(g_base + RVA_BUFF_BAR_VT)) {
            bad = true, g_shared->bbUpState = 3;
            Log("buff bar raise: the bar %p has vtable +%06lX, not CBuffBar's: refused", bar, *(DWORD *)bar - (DWORD)g_base);
            return;
        }
        BYTE *root = ui + FRAME_LAYOUT, *label = P(bar, 0x15c);
        bool hasLabel = label && *(DWORD *)label == (DWORD)(g_base + RVA_FONTSTRING_VTABLE);
        if (!g_bbUpApplied) {
            float right = ((float *)(bar + LAYOUT_RECT))[3];
            if (!(right > 0.05f && right <= 0.8f))
                return;                         // not laid out yet
            if (!LayoutCapture(bar, bar, true, g_bbUpBar) || hasLabel && !LayoutCapture(label, label, true, g_bbUpLabel)) {
                bad = true, g_shared->bbUpState = 3;
                Log("buff bar raise: the bar's anchors couldn't be saved: refused");
                return;
            }
            g_bbUpHasLabel = hasLabel, g_bbUpX = right - 0.8f, g_bbUpApplied = true;
            Game(RVA_CLEAR_POINTS, bar, { 1 });
        }
        float y = *(float *)(bar + LAYOUT_HEIGHT) + 0.13f;
        static int logs;
        if (!HasPoint(bar, 8, root, 8, g_bbUpX, y)) {
            Game(RVA_SET_POINT, bar, { 8, (DWORD)root, 8, F(g_bbUpX), F(y), 1 });
            if (logs++ < 3)
                Log("buff bar raise: the bar %p over the console (its bottom right at %.4f, %.4f from the screen's)", bar, g_bbUpX, y);
        }
        if (g_bbUpHasLabel && hasLabel && !HasPoint(label, 5, bar, 3, -1.0f, 0))
            Game(RVA_SET_POINT, label, { 5, (DWORD)bar, 3, F(-1.0f), F(0.0f), 1 });
        g_shared->bbUpState = 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        bad = true, g_shared->bbUpState = 3;
        Log("buff bar raise: faulted: left to the game");
    }
}

// -- the buttons' models, squeezed sideways (the cooldown sweep, autocast, hero point, the clock)
// A model frame draws its model at the frame's height, so on the narrower
// square buttons it overhangs them. WFE (read by hand: ISABILITYBAR
// 0x1008c499, ISHEROBAR 0x1008b6fb, ISTIMEOFDAYINDICATOR 0x1008b9c4, its
// Cooldown UI 0x100811b0) takes the frame's first sprite ([frame+0x174] > 0,
// [[frame+0x178]]), its 3x3 matrix by the sprite's vtable (0x10036d80: +0x64
// for CSpriteMini_, +0x108 for CSpriteUber_; the game's own vtable +0x38
// getters read the same 36 bytes), takes the matrix apart into angles
// (0x10035310 atan2, 0x10035570) and rebuilds it as a pure rotation times
// (sx, 1, 1) (0x10035390: m0, m1 x sx; m3, m4 x sy; m8 x sz), written straight
// in. sx = 0.725 (0x1008bfd0: .rdata 0x100fae00[0]) for the buttons, 0.75
// (0x100fae10[0]) for the time of day clock. For an unrotated model that's
// diag(sx, 1, 1), which is what's written here, only to unrotated ones (WFE's
// angle round trip isn't exact otherwise), each saved first and put back
// while its frame still holds the same sprite. The models: a command button's
// cooldown sweep [+0x19c] (WFE's Cooldown UI does it) and autocast [+0x1a8], an
// inventory button's sweep [+0x19c], a hero button's point model [+0x1d8], the
// time of day [ui+0x3f8] itself, the upper menu bar's quest sprite [+0x13c]. The game makes the sweep and autocast ones
// the first time they're needed (+0x3e1a60 / +0x3e1930; WFE detours the
// autocast maker): the 2 s pass picks them up.
static const DWORD RVA_SPRITE_MINI_VT[2] = { 0xa825a4, 0xa82784 }, RVA_SPRITE_UBER_VT[2] = { 0xa8266c, 0xa8270c };
struct ModelSave { BYTE *frame, *sprite; float orig[9], sx; };
static ModelSave g_ulModels[64];
static int g_ulModelN, g_ulModelResets;

static float *ModelMatrix(BYTE *frame, BYTE **sprite) {
    int n = V(frame) ? *(int *)(frame + 0x174) : 0;
    BYTE **list = n > 0 && n < 64 ? *(BYTE ***)(frame + 0x178) : nullptr;
    BYTE *s = list && (DWORD)((BYTE *)list - (BYTE *)0x10000) <= 0x7ffeffff ? V(list[0]) : nullptr;
    if (!s)
        return nullptr;
    DWORD vt = *(DWORD *)s - (DWORD)g_base;
    *sprite = s;
    if (vt == RVA_SPRITE_MINI_VT[0] || vt == RVA_SPRITE_MINI_VT[1])
        return (float *)(s + 0x64);
    if (vt == RVA_SPRITE_UBER_VT[0] || vt == RVA_SPRITE_UBER_VT[1])
        return (float *)(s + 0x108);
    return nullptr;
}
static void UlModel(BYTE *frame, float sx) {
    BYTE *s;
    float *m = ModelMatrix(frame, &s);
    if (!m)
        return;
    ModelSave *sv = nullptr;
    for (int i = 0; i < g_ulModelN && !sv; i++)
        if (g_ulModels[i].sprite == s)
            sv = &g_ulModels[i];
    if (!sv) {
        static const int OFF[] = { 1, 2, 3, 5, 6, 7 };
        for (int i : OFF)
            if (fabsf(m[i]) > 1e-4f) {
                Log("UI layout: model %p (frame %p) is turned (m[%d] %.3f): left alone", s, frame, i, m[i]);
                return;
            }
        if (m[0] <= 0 || m[4] <= 0 || m[8] <= 0 || g_ulModelN >= (int)(sizeof(g_ulModels) / sizeof(g_ulModels[0])))
            return;
        sv = &g_ulModels[g_ulModelN++];
        sv->frame = frame, sv->sprite = s, sv->sx = sx;
        memcpy(sv->orig, m, sizeof(sv->orig));
        if (g_ulModelN <= 3)
            Log("  model %p (frame %p, %s): %.3f / %.3f / %.3f -> x %.3f", s, frame, (BYTE *)m - s == 0x64 ? "mini" : "uber", m[0], m[4], m[8], sx);
    } else if (m[0] != sx && !g_ulModelResets++)
        Log("UI layout: the game put model %p's matrix back (m[0] %.3f): squeezed again every 2 s", s, m[0]);
    m[0] = sx, m[4] = 1, m[8] = 1;
}
// the matrix the Widescreen UI's squeeze found on a sprite (0: it hasn't touched it)
static float *UlOriginal(BYTE *sprite) {
    for (int i = 0; i < g_ulModelN; i++)
        if (g_ulModels[i].sprite == sprite)
            return g_ulModels[i].orig;
    return nullptr;
}
// put back while the frame still holds the same sprite (else it's gone, or a new one)
static void UlModelsRestore() {
    for (int i = g_ulModelN - 1; i >= 0; i--) {
        BYTE *s = nullptr;
        float *m = ModelMatrix(g_ulModels[i].frame, &s);
        if (m && s == g_ulModels[i].sprite)
            memcpy(m, g_ulModels[i].orig, sizeof(g_ulModels[i].orig));
    }
    if (g_ulModelN)
        Log("UI layout: %d models put back", g_ulModelN);
    g_ulModelN = 0;
}
static const float UL_MODEL_X = 0.725f, UL_CLOCK_X = 0.75f;
static void UlModels(BYTE *ui, BYTE *) {
    if (BYTE *card = P(ui, 0x3c8)) {
        int rows = *(int *)(card + 0x124), cols = *(int *)(card + 0x128);
        for (int r = 0; rows > 0 && rows <= 3 && cols > 0 && cols <= 4 && r < rows; r++)
            for (int c = 0; c < cols; c++)
                if (BYTE *b = GridButton(card, r, c))
                    (g_clockHidden ? (void)0 : UlModel(P(b, 0x19c), UL_MODEL_X)), UlModel(P(b, 0x1a8), UL_MODEL_X);
    }
    if (BYTE *hb = P(ui, 0x3dc)) {
        int rows = *(int *)(hb + 0x124), cols = *(int *)(hb + 0x128);
        for (int r = 0; rows > 0 && rows <= 12 && cols > 0 && cols <= 12 && r < rows; r++)
            for (int c = 0; c < cols; c++)
                if (BYTE *b = GridButton(hb, r, c))
                    UlModel(P(b, 0x1d8), UL_MODEL_X);
    }
    for (int i = 0; i < 6; i++)
        if (BYTE *b = g_clockHidden ? nullptr : ItemButton(ui, i))
            UlModel(P(b, 0x19c), UL_MODEL_X);
    UlModel(P(ui, 0x3f8), UL_CLOCK_X);
    // the quest sprite (WFE's 0x10087750, after ISUPPERMENUBAR and in its hook of the game's
    // +0x3e4d80): the menu bar's [+0x13c], a CSpriteFrame the game makes the first time a quest
    // flashes (+0x3e4df8) and fits onto the Quests button itself (SetAllPoints +0x13fad0 on
    // [bar+0x138], +0x3e4e36), so with the button narrowed only its model needs the squeeze
    // (0x100fae00[0] = 0.725, as the buttons'); the 2 s pass picks it up once it's made
    UlModel(P(P(ui, 0x3d0), 0x13c), UL_MODEL_X);
}

// -- the portrait's HP / mana text, as WFE's Upgraded UI draws it
// WFE (read by hand: 0x10086cd0, its object 0x1013e008) doesn't move the
// portrait's own two lines: after each portrait update it empties them
// (0x100863c0: [0x1013aa28] = +0x143430 with "" on [portrait+0x240] / +0x244)
// and shows text frames of its own, WFEHPTextFrame / WFEMPTextFrame
// (0x100214f0: SMemAlloc(0x240) + the CTextFrame constructor, parent the game
// UI, layer 0; set up as NewText does, 0x10085250), each centred on the game
// UI's centre (0x10086aa0: SetPoint(text+0xb4, 4, ui+0xb4, 4, x, y, 1),
// x = -0.11 for 16:9 (.rdata 0x100faef0[0]), y -0.278 HP / -0.2915 mana), in
// the game's font at FontHeights / PortraitStats (the game reads it with
// +0x71240 for its own lines, +0x40d2f7) times 0.8 with the console's art
// shown, 1.3635 without (0x100867a0 / 0x10086950: [INTERFACE] ISCONSOLE),
// shown while the portrait has a unit and [ui+0x180] is 0, 2 or 4
// (0x10086710). Here the same frames, with the game's own lines' text (its
// buffer [string+0x9c], "%u / %u", or the regen lines when those are on) and
// colour (+0x68..+0x6b, as +0x141e40 stores it) copied in. The game only
// writes a line when the value changes, so the last text is kept; turning it
// off writes it back into the game's lines.
static const DWORD RVA_FONT_HEIGHT = 0x71240;      // __fastcall(section, key, float default) -> float in st0 (the game's FontHeights lookup)
static const DWORD RVA_FONT_HEIGHTS_NAME = 0xcb30a4;   // data: -> "FontHeights" (what +0x40d2ea passes)
static const DWORD UI_STATE180 = 0x180, FS_COLOUR = 0x68;     // (FS_TEXT = 0x9c: with the ping)
static const float PT_X = -0.11f, PT_Y[2] = { -0.278f, -0.2915f };
static BYTE *g_pt[2];                // our two text frames (the game UI's children: the game frees them)
static BYTE *g_ptUi;                // the game UI they belong to
static float g_ptHeight;            // the font height they have
static char g_ptText[2][96];        // the last text of the game's lines
static bool g_ptBad;                // refused for the session (logged); g_ptOn (above): the portrait's lines go to ours

static DWORD __declspec(noinline) GameCallFloat(const void *fn, DWORD rc, DWORD rd, DWORD a0, float *out) {
    float r;
    __asm {
        mov esi, esp
        push a0
        mov ecx, rc
        mov edx, rd
        mov eax, fn
        call eax
        mov esp, esi
        fstp dword ptr r
    }
    *out = r;
    return 0;
}
static float PortraitFontHeight() {
    static float h;
    if (!h) {
        const char *const *sec = (const char *const *)(g_base + RVA_FONT_HEIGHTS_NAME);
        float v = 0;
        __try {
            if (FnStart(RVA_FONT_HEIGHT) && PageIs(sec, READ) && PageIs(*sec, READ) && !strcmp(*sec, "FontHeights"))
                GameCallFloat(g_base + RVA_FONT_HEIGHT, (DWORD)*sec, (DWORD)"PortraitStats", 0, &v);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            v = 0;
        }
        h = v > 0.004f && v < 0.05f ? v : 0.0115f;
        Log("portrait text: FontHeights / PortraitStats %.4f (%s)", v, h == v ? "the game's" : "not usable: 0.0115");
    }
    return h;
}
static DWORD FsColour(BYTE *fs) {    // ARGB, from the bytes +0x141e40 stores (A, B, G, R)
    BYTE *c = fs + FS_COLOUR;
    return (DWORD)c[0] << 24 | (DWORD)c[3] << 16 | (DWORD)c[2] << 8 | c[1];
}
static BYTE *PortraitString(BYTE *p, int i) {
    BYTE *fs = *(BYTE **)(p + (i ? PORTRAIT_MP : PORTRAIT_HP));
    return fs && *(DWORD *)fs == (DWORD)(g_base + RVA_FONTSTRING_VTABLE) ? fs : nullptr;
}

// from PortraitHook, on the game thread, after the game's update (and the regen lines)
static void PortraitTextUpdate(BYTE *p) {
    if (!g_ptOn || !g_pt[0] || !g_pt[1] || (BYTE *)GameUi() != g_ptUi)
        return;
    for (int i = 0; i < 2; i++)
        if (BYTE *fs = PortraitString(p, i)) {
            const char *t = *(const char **)(fs + FS_TEXT);
            if (t && t[0]) {
                strncpy_s(g_ptText[i], t, _TRUNCATE);
                TextSet(g_pt[i], g_ptText[i]);
                TextColour(g_pt[i], FsColour(fs));
                Game(RVA_FONTSTRING_SET, fs, { (DWORD)"" });
            }
        }
    DWORD mode = *(DWORD *)(g_ptUi + UI_STATE180);
    bool show = *(BYTE **)(p + PORTRAIT_UNIT) && (mode == 0 || mode == 2 || mode == 4);
    TextShow(g_pt[0], show), TextShow(g_pt[1], show);
}

// the game's lines get their text back, ours hide (on the game thread)
static void PortraitTextOff() {
    if (!g_ptOn)
        return;
    g_ptOn = false;
    BYTE *ui = (BYTE *)GameUi(), *p = ui == g_ptUi ? P(ui, UI_PORTRAIT) : nullptr;
    __try {
        for (int i = 0; i < 2; i++) {
            BYTE *fs = p ? PortraitString(p, i) : nullptr;
            if (fs && g_ptText[i][0] && !(*(const char **)(fs + FS_TEXT) && **(const char **)(fs + FS_TEXT)))
                Game(RVA_FONTSTRING_SET, fs, { (DWORD)g_ptText[i] });
            if (g_pt[i] && ui == g_ptUi)
                TextShow(g_pt[i], false);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("portrait text: giving the lines back faulted");
    }
    Log("portrait text: off (the portrait's own lines again)");
}

// with the layout, on the game thread: make the two frames (once a game), place them and set their font
static void UlPortraitText(BYTE *ui, BYTE *root) {
    if (g_ptBad)
        return;
    if (g_shared->prState == 3) {       // the update can't be wrapped: the game would write its lines again
        g_ptBad = true;
        Log("portrait text: the portrait update isn't wrapped (refused, see above): the portrait's own lines stay");
        return;
    }
    if (ui != g_ptUi)
        g_pt[0] = g_pt[1] = nullptr, g_ptUi = ui, g_ptHeight = 0, g_ptText[0][0] = g_ptText[1][0] = 0;
    if (!g_pt[0] || !g_pt[1]) {
        int fc = FramesCheck();
        if (fc != 1 || g_framesBad) {
            g_ptBad = true;
            Log("portrait text: no frames (%s): the portrait's own lines stay", fc == 2 ? "no Storm.dll in the game" : "refused, see above");
            return;
        }
        for (int i = 0; i < 2; i++)
            if (!g_pt[i] && !(g_pt[i] = NewText(ui, 0, PortraitFontHeight(), 0xffffffff))) {
                g_ptBad = true;
                Log("portrait text: making its frames failed: the portrait's own lines stay");
                return;
            }
        for (int i = 0; i < 2; i++) {
            BYTE *t = g_pt[i];
            *(DWORD *)(t + 0x200) = 0xe6000000, *(DWORD *)(t + 0x22c) = 1;     // as 0x10085250: its shadow colour,
            *(float *)(t + 0x208) = 0, *(float *)(t + 0x20c) = 0;              // and offset (.rdata 0x100fae60)
            *(float *)(t + 0x210) = 0.0012f, *(float *)(t + 0x214) = -0.0012f;
        }
        Log("portrait text: frames %p / %p (game UI mode [ui+%lX] = %lu)", g_pt[0], g_pt[1], UI_STATE180, *(DWORD *)(ui + UI_STATE180));
    }
    float h = PortraitFontHeight() * ((g_uiHidden & 0x20) ? 1.3635f : 0.8f);
    for (int i = 0; h != g_ptHeight && i < 2; i++) {        // once, and when the font changes (not every pass: no flicker)
        Game(RVA_SET_FONT, g_pt[i], { (DWORD)FontPath(), F(h), 0 });
        TextAnchor(g_pt[i], root, PT_CENTER, PT_CENTER, PT_X, PT_Y[i]);
    }
    g_ptHeight = h;
    if (!g_ptOn) {
        g_ptOn = true;
        Log("portrait text: on (font height %.4f)", h);
        if (BYTE *p = P(ui, UI_PORTRAIT))
            PortraitTextUpdate(p);
    }
}

typedef void (*UlFn)(BYTE *, BYTE *);
static const struct UlGroup { const char *name; UlFn fn; DWORD frame; } UL_GROUPS[] = {
    // each read by hand in WFEDll (2026-10-26); the newer ones last, so a log that stops names them
    { "minimap", UlMinimap, 0x3c0 }, { "minimap buttons", UlMinimapButtons, 0x408 }, { "hero buttons", UlHeroes, 0x3dc },
    { "command card", UlCard, 0x3c8 }, { "portrait", UlPortrait, UI_PORTRAIT }, { "inventory cover", UlCover, 0x3c4 },
    { "inventory", UlItems, 0x3c4 }, { "info panel", UlInfo, 0x3c4 }, { "portrait text", UlPortraitText, UI_PORTRAIT },
    { "upper menu bar", UlMenuBar, 0x3d0 }, { "resource bar", UlResources, 0x3cc }, { "idle workers", UlIdle, 0x3e0 },
    { "time of day", UlTimeOfDay, 0x3f8 }, { "tooltip", UlTooltip, 0x1cc }, { "messages", UlMessages, 0x3e4 },
    { "chat box", UlChat, 0x3fc }, { "console art", UlConsole, UI_CONSOLE }, { "buff bar", UlBuffs, 0x3c4 },
    { "button models", UlModels, 0x3c8 },
};
static const int UL_GROUP_COUNT = sizeof(UL_GROUPS) / sizeof(UL_GROUPS[0]);
static int g_ulStage;               // groups taken so far in this game (one more each pass at first)
static DWORD g_ulGroupBad;          // groups that faulted: left out

// the groups up to `upTo`, each guarded; the newest is logged first
static void UlApply(BYTE *ui, int upTo, bool logNewest) {
    BYTE *root = ui + FRAME_LAYOUT;     // the game UI's own layout: the whole screen
    for (int i = 0; i < upTo && i < UL_GROUP_COUNT; i++) {
        if (g_ulGroupBad >> i & 1)
            continue;
        const UlGroup &g = UL_GROUPS[i];
        if (logNewest && i == upTo - 1) {
            char rtti[64] = "";
            BYTE *f = P(ui, g.frame);
            if (f)
                RttiName(*(DWORD *)f, g_imageSize, rtti, sizeof(rtti));
            Log("UI layout: %s ([ui+%lX] %p, %s)", g.name, g.frame, f, f ? (rtti[0] ? rtti : "no RTTI") : "not there");
            g_ulLogSaves = 3;
        }
        __try {
            g.fn(ui, root);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            g_ulGroupBad |= 1u << i;
            Log("UI layout: the %s faulted: left out", g.name);
        }
    }
}

// the inventory cover off without the Widescreen UI: only its group, every second
static const int UL_COVER = 5;          // UL_GROUPS' "inventory cover"
static void CoverOnlyPass(BYTE *ui) {
    static DWORD at;
    DWORD now = GetTickCount();
    if (at && now - at < 1000 && g_icDone)
        return;
    at = now;
    if (g_ulGroupBad >> UL_COVER & 1)
        return;
    __try {
        UlCover(ui, ui + FRAME_LAYOUT);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_ulGroupBad |= 1u << UL_COVER, g_icDone = false;
        Log("UI layout: the inventory cover faulted: left out");
    }
}

// on the game thread
static bool g_ulFull;                   // the last pass laid the whole UI out (not only the cover)
static void UiLayoutPass() {
    bool on = g_shared->ulOn != 0 && !g_ulBad;
    BYTE *ui = (BYTE *)GameUi();
    if (ui != g_ulUi) {
        g_ulN = 0, g_ulUi = ui, g_ulAt = 0, g_shared->ulCount = 0, g_ulStage = 0;    // a new game: its own frames
        g_ptOn = false, g_ulModelN = 0, g_icDone = false;                               // (the old models went with the old game)
    }
    RECT r = {};
    bool wide = g_gameWnd && GetClientRect(g_gameWnd, &r) && r.bottom > 0 && r.right * 2 >= r.bottom * 3;
    bool coverOnly = g_shared->icOn && !g_ulBad && ui && !(on && wide);
    g_shared->icState = !g_shared->icOn ? 0 : g_ulBad || (g_ulGroupBad >> UL_COVER & 1) ? 3 : g_icDone ? 1 : 2;
    if (coverOnly && !g_ulFull) {       // the cover's own save stays (put back when it's turned off)
        CoverOnlyPass(ui);
        g_shared->ulState = !g_shared->ulOn ? 0 : 2;
        return;
    }
    if (!on || !ui || !wide) {
        g_ulFull = false;
        g_icDone = false;
        PortraitTextOff();
        if (g_ulModelN && ui) {
            __try {
                UlModelsRestore();
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                Log("UI layout: putting a model back faulted");
                g_ulModelN = 0;
            }
        }
        if (g_ulN && ui) {
            __try {
                for (int i = g_ulN - 1; i >= 0; i--)
                    UlRestore(g_ul[i]);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                Log("UI layout: putting a frame back faulted");
            }
            Log("UI layout: %d frames put back", g_ulN);
            g_ulN = 0, g_shared->ulCount = 0;
        }
        g_ulStage = 0;
        g_ulAt = 0;                 // laid out at once when it's wanted again
        g_shared->ulState = g_ulBad ? 3 : !g_shared->ulOn ? 0 : 2;
        return;
    }
    g_ulFull = true;
    DWORD now = GetTickCount();
    bool rampUp = g_ulStage < UL_GROUP_COUNT;   // at first one more handler a pass (4 a second)
    if (!rampUp && g_ulAt && now - g_ulAt < 2000)
        return;
    g_ulAt = now;
    if (rampUp)
        g_ulStage++;
    int before = g_ulN;
    UlApply(ui, g_ulStage, rampUp);
    if (g_ulN != before && !rampUp)
        Log("UI layout: %d more frames laid out", g_ulN - before);
    if (g_ulStage == UL_GROUP_COUNT && rampUp)
        Log("UI layout: %d frames laid out for a %ldx%ld window", g_ulN, r.right, r.bottom);
    g_shared->ulCount = g_ulN;
    g_shared->ulState = g_ulBad ? 3 : 1;
}

// -- fast menus ----------------------------------------------------------------------
// WFE's Fast Menu ([FUNCTIONS] FASTMENU, read by hand: 0x1006f5b7..0x1006f7a8,
// its hook 0x10053a60): the menus' (glue screens') transitions go through
// the game's +0x33a790 (__fastcall(model, anim, a, b, c, d) -> float in st0,
// ret 0x10; about 95 callers): it plays the backdrop model's animation, has
// the game call back when it ends, and returns how long it takes. WFE calls
// it, then sets the animation speed of the glue's two backdrop models (the
// first sprite +0x190 of [glue+0x194] / [glue+0x198], glue = the game's
// +0x3112a0()) to 100 (.rdata 0x100fa910) and returns 0.01. With so many
// callers the function's own start is detoured here (its first 6 bytes,
// 55 8B EC 83 EC 18, go to a copy that jumps back; nothing in it jumps into
// them), on the game thread; off and unload put the bytes back and the
// models' speed to 1, as WFE's off branch writes.
static const DWORD RVA_MENU_ANIM = 0x33a790, RVA_GLUE = 0x3112a0, DATA_GLUE = 0xd31824, GLUE_MODELS = 0x194, SPRITE_SPEED = 0x190;
static const BYTE MENU_ANIM_START[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x18 };
static const float FAST_MENU_SPEED = 100, FAST_MENU_TIME = 0.01f;
typedef float(__fastcall *MenuAnimFn)(DWORD, DWORD, DWORD, DWORD, DWORD, DWORD);
static BYTE *g_fmTramp;             // the 6 bytes and a jmp back (stays allocated: a retired module may still be on the stack)
static bool g_fmHooked, g_fmBad;
static volatile LONG g_fmCalls;

// the glue's singleton as +0x3112a0 keeps it ([+0xd31824]; that getter makes one when there's none, so it isn't called here)
static void GlueSpeed(float speed) {
    BYTE *glue = *(BYTE **)(g_base + DATA_GLUE);
    if (!glue || (DWORD)(glue - (BYTE *)0x10000) > 0x7ffeffff)
        return;
    for (int i = 0; i < 2; i++) {
        BYTE *f = V(*(BYTE **)(glue + GLUE_MODELS + i * 4));
        BYTE **list = f && *(int *)(f + 0x174) > 0 ? *(BYTE ***)(f + 0x178) : nullptr;
        BYTE *sp = list ? V(list[0]) : nullptr;
        if (sp)
            *(float *)(sp + SPRITE_SPEED) = speed;
    }
}
static float __fastcall MenuAnimHook(DWORD model, DWORD anim, DWORD a, DWORD b, DWORD c, DWORD d) {
    float t = ((MenuAnimFn)g_fmTramp)(model, anim, a, b, c, d);
    if (!g_shared->fmOn || g_fmBad)
        return t;
    __try {
        GlueSpeed(FAST_MENU_SPEED);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_fmBad = true, g_shared->fmState = 3;
        Log("fast menu: setting the models' speed faulted: stopping");
        return t;
    }
    if (InterlockedIncrement(&g_fmCalls) == 1)
        Log("fast menu: the first transition sped up (the game's %.2f s -> %.2f s)", t, FAST_MENU_TIME);
    return FAST_MENU_TIME;
}

// nothing branches into the first 6 bytes (the function's own jumps, up to its last ret)
static bool MenuAnimPatchable(const BYTE *f) {
    if (!FnStart((DWORD)(f - g_base)) || memcmp(f, MENU_ANIM_START, 6))
        return false;
    const BYTE *p = f, *furthest = f;
    for (int i = 0; i < 400; i++) {
        int kind;
        const BYTE *t = nullptr;
        int n = Decode(p, &kind, &t);
        if (kind == I_BAD || n <= 0)
            return false;
        if (t && t > f && t < f + 6)
            return false;
        if (t && (kind == I_JCC || kind == I_JMP) && t > furthest)
            furthest = t;
        p += n;
        if ((kind == I_RET || kind == I_JMP) && p > furthest)
            return true;
    }
    return false;
}

// on the game thread (and on unload): the detour in or out. false = refused (logged)
static bool FastMenuHook(bool on) {
    if (on == g_fmHooked)
        return true;
    BYTE *f = g_base + RVA_MENU_ANIM;
    if (on) {
        if (!MenuAnimPatchable(f)) {
            Log("fast menu: refused, +%06lX isn't the game's menu animation as 1.28f has it", RVA_MENU_ANIM);
            LogBytes("  its bytes", f);
            return false;
        }
        if (!g_fmTramp && (g_fmTramp = (BYTE *)VirtualAlloc(nullptr, 16, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE)) != nullptr) {
            memcpy(g_fmTramp, MENU_ANIM_START, 6);
            g_fmTramp[6] = 0xE9, *(LONG *)(g_fmTramp + 7) = (LONG)((f + 6) - (g_fmTramp + 11));
            FlushInstructionCache(GetCurrentProcess(), g_fmTramp, 16);
        }
        BYTE jmp[6] = { 0xE9, 0, 0, 0, 0, 0x90 };
        *(LONG *)(jmp + 1) = (LONG)((BYTE *)MenuAnimHook - (f + 5));
        if (!g_fmTramp || !WriteCode(f, jmp, 6)) {
            Log("fast menu: writing the detour failed");
            return false;
        }
        g_fmHooked = true;
        Log("fast menu: on (+%06lX detoured)", RVA_MENU_ANIM);
        return true;
    }
    if (f[0] != 0xE9 || f + 5 + *(LONG *)(f + 1) != (BYTE *)MenuAnimHook) {
        Log("fast menu: +%06lX was changed by someone else: left as it is", RVA_MENU_ANIM);
        g_fmHooked = false;
        return false;
    }
    WriteCode(f, MENU_ANIM_START, 6);
    g_fmHooked = false;
    __try {
        GlueSpeed(1);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    Log("fast menu: off (the game's menu animation again)");
    return true;
}

// on the game thread
static void FastMenuPass() {
    bool on = g_shared->fmOn && !g_fmBad;
    if (on != g_fmHooked && !(on && g_shared->fmState == 3) && !FastMenuHook(on))
        g_shared->fmState = 3;
    if (g_shared->fmState != 3)
        g_shared->fmState = g_fmHooked ? 1 : 0;
}

// -- the slim cursor (layout 46) ------------------------------------------------------
// WFE's Slim Cursor ([INTERFACE] ISSLIMCURSOR; read by hand: its option handler 0x10095570
// calls 0x100879e0 with dl = on): the 4:3 UI is drawn stretched on a wide window, and the
// cursor with it. WFE narrows the cursor's model as it narrows the buttons' (0x10036d80,
// 0x10035390: the matrix rebuilt with x scaled), x 0.75 on 16:9 ([0x100fade0] by aspect
// index; 1 when off), in two places: the menus' cursor [[glue]+0x16c] ([0x1013a648] = the
// glue's getter +0x3112a0 on 1.28f, 0x1002284f) and the game's [[ui]+0x16c] (+0x3a0b70).
// Both are the CCursorFrame (vtable +0xa7d42c) the game's +0x14c420 makes at its root's
// +0x16c. Here the scale is 4:3 over the window's shape (0.75 on 16:9, 0.5 at least), only
// to an unrotated model (as the buttons'), each saved first and put back while its frame
// still holds it; done again whenever the game puts it back.
static const DWORD RVA_CURSOR_FRAME_VT = 0xa7d42c, ROOT_CURSOR = 0x16c;
struct CursorSave { BYTE *sprite; float orig[9]; };
static CursorSave g_csr[2];             // 0 the game's cursor, 1 the menus'
static bool g_csrBad;
static float CursorSlim() {
    RECT r = {};
    if (!g_gameWnd || !GetClientRect(g_gameWnd, &r) || r.bottom <= 0 || r.right * 3 <= r.bottom * 4)
        return 1;
    float k = 4.0f * r.bottom / (3.0f * r.right);
    return k < 0.5f ? 0.5f : k;
}
// one cursor: true when it's narrowed
static bool CursorOne(int i, BYTE *root, float sx) {
    CursorSave &c = g_csr[i];
    BYTE *f = P(root, ROOT_CURSOR), *s = nullptr;
    if (f && *(DWORD *)f != (DWORD)(g_base + RVA_CURSOR_FRAME_VT))
        f = nullptr;
    float *m = f ? ModelMatrix(f, &s) : nullptr;
    if (c.sprite && (s != c.sprite || sx >= 1)) {
        if (m && s == c.sprite) {           // turned off: put back (another model now: it went with its frame)
            memcpy(m, c.orig, sizeof(c.orig));
            Log("slim cursor: the %s cursor put back", i ? "menus'" : "game's");
        }
        c.sprite = nullptr;
    }
    if (!m || sx >= 1)
        return false;
    if (!c.sprite) {
        static const int OFF[] = { 1, 2, 3, 5, 6, 7 };
        for (int k : OFF)
            if (fabsf(m[k]) > 1e-4f) {
                static bool turned;
                if (!turned)
                    turned = true, Log("slim cursor: the %s cursor's model %p is turned (m[%d] %.3f): left alone", i ? "menus'" : "game's", s, k, m[k]);
                return false;
            }
        if (m[0] <= 0 || m[4] <= 0 || m[8] <= 0)
            return false;
        c.sprite = s;
        memcpy(c.orig, m, sizeof(c.orig));
        Log("slim cursor: the %s cursor (model %p, %s) x %.3f -> %.3f", i ? "menus'" : "game's", s, (BYTE *)m - s == 0x64 ? "mini" : "uber", m[0], c.orig[0] * sx);
    }
    float want = c.orig[0] * sx;
    if (m[0] != want)
        m[0] = want, m[4] = c.orig[4], m[8] = c.orig[8];
    return true;
}
// on the game thread
static void CursorPass() {
    if (g_csrBad)
        return;
    float sx = g_shared->csrOn ? CursorSlim() : 1;
    __try {
        BYTE *glue = *(BYTE **)(g_base + DATA_GLUE);    // the glue's getter makes one when there's none: not called
        bool a = CursorOne(0, (BYTE *)GameUi(), sx), b = CursorOne(1, V(glue), sx);
        g_shared->csrState = !g_shared->csrOn ? 0 : a || b ? 1 : 2;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_csrBad = true, g_shared->csrState = 3;
        g_csr[0].sprite = g_csr[1].sprite = nullptr;
        Log("slim cursor: the cursor's model faulted: left to the game");
    }
}

// on the game thread
static void LoginPass();
// How long a screen's controls must have been shown and enabled before the next step (1 s up to
// the user's tests: the logon failures turned out to be their own input, not timing), and how often
// the passes run while a step waits (the display passes' 4 a second otherwise)
static const DWORD MENU_SETTLE = 300, MENU_PASS_MS = 50;
static DWORD g_blWatchUntil;        // Battle.net login: watching the menus after Logon until then (0 = not)
static int g_blStep;                // Battle.net login: 0 waiting for the main menu, 1 Battle.net clicked, 2 at the login screen, 9 done for this game start;
                                    //   then 10 the chat panel's Custom Game, 11 the custom games, 12 the name typed: Alt+J, 13 watching the join, 14 waiting to try again
static DWORD g_blFirstJoin;         // the first Join's tick (the tries go on for blRetryFor from it)
// -- the boss timers' feed (layout 36) ------------------------------------------------------
// Every spell's effect goes through the unit's SPELL_EFFECT event (+6b0fc0, thiscall(unit, ability),
// ret 4: the unit and the player event 0x80323 / 0x80312 checked for listeners, then fired), called from
// the 3 places an ability takes effect (+42cd27, +43f4a4, +595a76: ecx the ability's owner [+0x30], the
// ability pushed; its rawcode [+0x34]). Those calls are pointed at ours while the boss timers are on:
// it notes an enemy's cast (not yours, not an ally's) with its HP, then goes on into the game's own,
// whether a trigger listens or not. All reads.
static const DWORD RVA_SPELL_EFFECT = 0x6b0fc0;
static const DWORD BC_SITES[3] = { 0x42cd27, 0x43f4a4, 0x595a76 };
typedef void(__fastcall *SpellEffectFn)(void *, int, void *);
static bool g_bcHooked, g_bcBad;
static void DamageType(DWORD id, bool ability);
static void BossCastSeen(BYTE *unit, BYTE *ability) {
    if (!IsUnit(unit) || !ability)
        return;
    BYTE *state;
    int local = LocalPlayer(&state), owner = *(int *)(unit + UNIT_OWNER);
    if (owner == local)
        PvCast(unit, ability);
    if (local < 0 || owner < 0 || owner > 15 || owner == local || Allied(state, local, owner))
        return;
    DWORD id = *(DWORD *)(ability + 0x34);
    if ((id >> 24) - 'A' >= 26 && (id >> 24) - 'a' >= 26)
        return;                             // not a rawcode
    float hp = 0, mx = 0;
    UnitStat(unit, UNIT_HP, UNIT_MAXHP_HANDLE, &hp, &mx);
    LONG n = g_shared->bcSeq;
    BcCast &c = g_shared->bcRing[n & (BC_RING - 1)];
    c.at = GetTickCount(), c.unit = (DWORD)unit, c.unitType = *(DWORD *)(unit + 0x30), c.ability = id;
    c.hp = hp == hp ? hp : 0, c.hpMax = mx, c.owner = (BYTE)owner;
    InterlockedExchange(&g_shared->bcSeq, n + 1);
    DamageType(c.unitType), DamageType(id, true);         // named on the game thread, as the feed's
    static int logs;
    if (logs < 5) {
        char rtti[48] = "";
        RttiName(*(DWORD *)ability, g_imageSize, rtti, sizeof(rtti));
        logs++, Log("boss casts: player %d's '%s' (unit %p) cast '%s' (%s) at %.0f of %.0f HP", owner, IdText(c.unitType).s, unit, IdText(id).s, rtti, hp, mx);
    }
}
static void __fastcall BossCastHook(void *unit, int edx, void *ability) {
    if ((g_shared->bcOn || PvWants()) && !g_bcBad)
        __try {
            BossCastSeen((BYTE *)unit, (BYTE *)ability);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            g_bcBad = true, g_shared->bcState = 3;
            Log("boss casts: reading a cast faulted: no more");
        }
    ((SpellEffectFn)(g_base + RVA_SPELL_EFFECT))(unit, edx, ability);
}
static bool BossCastSites(bool on) {
    const BYTE *from = on ? g_base + RVA_SPELL_EFFECT : (BYTE *)BossCastHook, *to = on ? (BYTE *)BossCastHook : g_base + RVA_SPELL_EFFECT;
    for (DWORD rva : BC_SITES) {
        BYTE *site = g_base + rva;
        if (site[0] != 0xE8 || SiteTarget(site) != from && SiteTarget(site) != to) {
            Log("boss casts: the call at +%06lX isn't the game's to its SPELL_EFFECT (+%06lX): left as it is", rva, RVA_SPELL_EFFECT);
            return false;
        }
    }
    for (DWORD rva : BC_SITES) {
        BYTE *site = g_base + rva;
        LONG rel = (LONG)(to - (site + 5));
        if (SiteTarget(site) != to && !WriteCode(site + 1, (const BYTE *)&rel, 4)) {
            Log("boss casts: writing the call at +%06lX failed", rva);
            return false;
        }
    }
    g_bcHooked = on;
    Log(on ? "boss casts: on (the 3 calls to the units' SPELL_EFFECT are ours: enemies' spells noted)" : "boss casts: off (the calls are the game's again)");
    return true;
}
// on the game thread: the calls follow the switch; the boss engaged's HP
static void BossCastPass() {
    bool on = (g_shared->bcOn || PvWants()) && !g_bcBad;    // (the local part needs your hero's casts too)
    if (on != g_bcHooked && (!on || FnStart(RVA_SPELL_EFFECT)) && !BossCastSites(on))
        g_bcBad = true;
    if (g_shared->bcState != 3)
        g_shared->bcState = g_bcBad ? 3 : g_bcHooked ? 1 : 0;
    BYTE *u = (BYTE *)g_shared->bcWatch;
    float hp = 0, mx = 0;
    bool alive = false;
    if (u && on)
        __try {
            alive = IsUnit(u) && UnitStat(u, UNIT_HP, UNIT_MAXHP_HANDLE, &hp, &mx) && hp > 0;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            alive = false;
        }
    g_shared->bcWatchHp = alive ? hp : 0, g_shared->bcWatchMax = alive ? mx : 0;
    g_shared->bcWatchAlive = alive ? 1 : 0;
    static DWORD logged;
    if (u && (DWORD)u != logged)
        logged = (DWORD)u, Log("boss casts: following unit %p: %s, %.0f of %.0f HP", u, alive ? "alive" : "dead or gone", hp, mx);
}

static void KeyCastSnapshot();
static void SelectionWatch();
// Out of a game (no game UI): every feature's "the game UI my frames belong to" is forgotten, so the
// next game counts as new even when the game puts its UI at the very same address (a user's report,
// 2026-12-01: the third game's UI was the second's 2A2D0088 again; the portrait text kept the second
// game's frames, freed with it: its lines moved left, then 'portrait: writing a line faulted'; Hide the
// UI took the world frame's anchors as its own). The features that compared addresses only when a game
// UI was there: the portrait text, the resource bar's hidden regions, the world frame, the raised buff bar.
static void ForgetGameUi() {
    g_ptUi = nullptr, g_pt[0] = g_pt[1] = nullptr, g_ptHeight = 0, g_ptText[0][0] = g_ptText[1][0] = 0;
    g_rbUi = nullptr, g_rbHidN = 0;
    g_worldUi = nullptr;
    g_bbUpUi = nullptr, g_bbUpApplied = false;
}
static void MultiboardPass();
static void DisplayPass() {
    if (!g_getUi)
        return;
    if (!GameUi())
        ForgetGameUi();
    KeyCastSnapshot();
    SelectionWatch();
    FastMenuPass();
    WidescreenPass();
    FpsPass();
    LatencyPass();
    CountdownPass();
    AlliesPass();
    BossCastPass();
    PvPass();
    DamageTypesPass();
    MultiboardPass();
    MapTextPass();
    UiHidePass();
    MsgHidePass();
    UiLayoutPass();
    CursorPass();
    BuffBarSizePass();
    BuffBarRaisePass();
    LoginPass();
}

// the worker's part: a pass 4 times a second while any is on, or has something to put back
static void QueueDisplay() {
    static DWORD at;
    DWORD now = GetTickCount();
    bool menuStep = g_shared->blOn && g_blStep != 9 || g_blStep >= 10 && g_blStep <= 14;
    if (!g_getUi || now - at < (menuStep ? MENU_PASS_MS : 250) || (!g_shared->wsOn && !g_wsApplied && !FpsWork() && LatencyWanted() == g_latSet && !g_shared->uiHide && !g_uiHidden && !g_shared->mhOn && !g_mhHidden && !g_shared->ulOn && !g_ulN && !g_ulModelN && !g_shared->icOn && !g_shared->csrOn && !g_csr[0].sprite && !g_csr[1].sprite && !g_ptOn && !g_shared->fmOn && !g_fmHooked && CountdownWanted() == g_csSet && !g_shared->alOn && !g_alHooked && !g_shared->dmOn && !g_mtHooked && !g_dmPendN && !g_shared->bcOn && !g_bcHooked && !PvWants() && BuffBarScale() == 1 && !g_bbApplied && !g_shared->bbUp && !g_bbUpApplied && !(g_shared->blOn && g_blStep != 9) && !g_blWatchUntil && !(g_blStep >= 10 && g_blStep <= 14)))
        return;
    at = now;
    if (Subclass())
        PostOnce(&g_dispQueued, g_dispMsg, "display");
}

// The multiboard, as WFE's Toggle Multiboard State (its readme: minimise /
// maximise; handler 0x1005c3f5): the game UI's multiboard [ui+0x3ac], and
// [+0x1b8] 0 -> +0x4128d0, else +0x4127d0, each __fastcall(board, 0).
static const DWORD UI_MULTIBOARD = 0x3ac, MB_STATE = 0x1b8;
static const DWORD RVA_MB_STATE0 = 0x4127d0, RVA_MB_STATE1 = 0x4128d0;    // WFE's [0x1013a468], [0x1013a46c]

static int ToggleMultiboard(BYTE *ui) {
    static int checked;             // 1 checked out, 2 refused for good
    if (!checked && (!FnStart(RVA_MB_STATE0) || !FnStart(RVA_MB_STATE1))) {
        checked = 2;
        Log("multiboard: refused (its functions aren't function starts)");
    }
    BYTE *mb = checked == 2 ? nullptr : UiFrame(ui, UI_MULTIBOARD);
    if (!mb)
        return 2;
    __try {
        DWORD st = *(DWORD *)(mb + MB_STATE);
        if (!checked) {
            checked = 1;
            char rtti[64];
            RttiName(*(DWORD *)mb, g_imageSize, rtti, sizeof(rtti));
            Log("multiboard: %p, vtable +%06lX, RTTI %s, state %lu", mb, *(DWORD *)mb - (DWORD)g_base, rtti[0] ? rtti : "(none)", st);
            if (rtti[0] && !strstr(rtti, "Multiboard")) {
                Log("  not a multiboard: refusing (this and later toggles)");
                checked = 2;
                return 2;
            }
        }
        ((FrameFn)(g_base + (st ? RVA_MB_STATE0 : RVA_MB_STATE1)))(mb, 0);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("multiboard: the game's call faulted");
        return 2;
    }
}

// The map's multiboard read (layout 55; the user, 2026-12-26: TWRPG's own damage meter is one). All read by hand in
// Game.dll (pinned in test_gamedll): the natives set a cell through the board shown, MultiboardSetItemValue (+241460)
// -> the item's (+27b7e0: its row [+0x28], column [+0x2c]) -> the frame's +4135a0 thiscall(row, col, text): the cell
// (+4122d0 -> +412300) is the grid [frame+0x1ac] (CMultiboardList)'s row (+2e19a0: a list at [+0x1e8], the count
// [+0x1f0]; a node's next [+4], > 0 while there is one, its row [+8], a CMultiboardRowData) [row+0x50][col] (the
// row's count [+0x4c]), a CMultiboardElementData: its text a string at +8 (+98130), whose data [+8] has the text
// [+0x1c] (+98d90); the icon's at +0x20. The title (+413490): the string at [frame+0x184]. Only read, the game thread.
static const DWORD RVA_MULTIBOARD_VT = 0xab356c, RVA_MB_LIST_VT = 0xab33c4, RVA_MB_ROW_VT = 0xab3268, RVA_MB_CELL_VT = 0xab325c;
static const DWORD MB_GRID = 0x1ac, MB_TITLE = 0x184, MBL_HEAD = 0x1e8, MBL_COUNT = 0x1f0, MBR_COUNT = 0x4c, MBR_CELLS = 0x50, MBC_TEXT = 8;
static bool IsA(BYTE *p, DWORD vt) { return p && PageIs(p, READ) && *(DWORD *)p == (DWORD)(g_base + vt); }
// a game string's text (a string holder: its data [+8], the text [+0x1c]) into out, colour codes out
static void HolderText(BYTE *holder, char *out, size_t n) {
    out[0] = 0;
    BYTE *d = PageIs(holder + 8, READ) ? *(BYTE **)(holder + 8) : nullptr;
    const char *t = d && PageIs(d + 0x1c, READ) ? *(const char **)(d + 0x1c) : nullptr;
    if (t && PageIs((void *)t, READ))
        PlainText(t, out, n);
}
struct MuCells { char cell[MU_ROWS][MU_COLS][48]; };
static void MultiboardPass() {
    static DWORD at;
    static int logs, refusedLogs;
    DWORD now = GetTickCount();
    if (!g_shared->dmOn) {
        g_shared->muState = 0;
        return;
    }
    if (now - at < 250)
        return;
    at = now;
    static MuCells cur;             // (built here, copied when it differs)
    char title[64] = "";
    DWORD rows = 0, cols = 0, state = 0;
    memset(&cur, 0, sizeof(cur));
    __try {
        BYTE *ui = (BYTE *)GameUi(), *mb = ui ? UiFrame(ui, UI_MULTIBOARD) : nullptr;
        BYTE *grid = mb && IsA(mb, RVA_MULTIBOARD_VT) ? *(BYTE **)(mb + MB_GRID) : nullptr;
        if (mb && !IsA(mb, RVA_MULTIBOARD_VT))
            state = 3;
        else if (grid && !IsA(grid, RVA_MB_LIST_VT))
            state = 3;
        else if (grid) {
            HolderText(mb + MB_TITLE, title, sizeof(title));
            int count = *(int *)(grid + MBL_COUNT);
            BYTE *node = *(BYTE **)(grid + MBL_HEAD + 4);
            for (int r = 0; r < count && r < 64 && (LONG)(DWORD)node > 0 && PageIs(node + 8, READ); r++, node = *(BYTE **)(node + 4)) {
                BYTE *row = *(BYTE **)(node + 8);
                if (!IsA(row, RVA_MB_ROW_VT)) {
                    state = 3;
                    break;
                }
                DWORD n = *(DWORD *)(row + MBR_COUNT);
                BYTE **cells = *(BYTE ***)(row + MBR_CELLS);
                rows = r + 1, cols = max(cols, min(n, 16u));
                for (DWORD c = 0; r < MU_ROWS && c < n && c < (DWORD)MU_COLS && cells && PageIs(cells + c, READ); c++)
                    if (IsA(cells[c], RVA_MB_CELL_VT))
                        HolderText(cells[c] + MBC_TEXT, cur.cell[r][c], sizeof(cur.cell[r][c]));
            }
            if (state != 3)
                state = rows ? 1 : 0;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        state = 3;
    }
    if (state == 3) {
        if (refusedLogs++ < 3)
            Log("multiboard: refused: a part of the board isn't the game's (vtables +%06lX / +%06lX / +%06lX / +%06lX expected), or reading it faulted",
                RVA_MULTIBOARD_VT, RVA_MB_LIST_VT, RVA_MB_ROW_VT, RVA_MB_CELL_VT);
        rows = cols = 0, title[0] = 0, memset(&cur, 0, sizeof(cur));
    }
    MuCells &sh = *(MuCells *)g_shared->muCell;
    bool changed = g_shared->muState != state || g_shared->muRows != rows || g_shared->muCols != cols || strcmp(g_shared->muTitle, title) || memcmp(&sh, &cur, sizeof(cur));
    if (!changed)
        return;
    g_shared->muState = state, g_shared->muRows = rows, g_shared->muCols = cols;
    strcpy_s(g_shared->muTitle, title), memcpy(&sh, &cur, sizeof(cur));
    InterlockedIncrement(&g_shared->muSeq);
    if (state == 1 && logs < 20) {                  // what it holds, for the meter's reading of it
        logs++;
        char line[600];
        int o = sprintf_s(line, "multiboard: '%s', %lu x %lu:", title, rows, cols);
        for (DWORD r = 0; r < rows && r < (DWORD)MU_ROWS && o < 520; r++) {
            o += sprintf_s(line + o, sizeof(line) - o, " |");
            for (DWORD c = 0; c < cols && c < (DWORD)MU_COLS && o < 540; c++)
                o += _snprintf_s(line + o, sizeof(line) - o, _TRUNCATE, " %s", cur.cell[r][c][0] ? cur.cell[r][c] : "-");
        }
        Log("%s", line);
    }
}

// -- self-cast and the autocast toggle -------------------------------------------------
// Both as WFE's key handler (0x10066a20) does them on 1.28f, without its hook
// of the game's key input.
// Self-cast: when the game waits for a target while the self-cast key is
// held, WFE clicks the portrait (0x10067b00): [ui+0x3f4], through the CControl
// function +0x1407b0 (WFE's [0x1013a2a0]), __fastcall(control, 0, 1). The
// game takes that as the target: your selected unit. Here the worker watches
// for it (once per aim) and hands the click to the game thread.
static const DWORD RVA_CONTROL_CLICK = 0x1407b0;

typedef int(__fastcall *ClickFn)(void *, int, int);

// -- Battle.net login (layout 24) ------------------------------------------------------
// The menus, read by hand in Game.dll (study: the commit message): the main menu (CMainMenu)
// registers its "BattleNetButton" as command 1 (+0x30e9b7, through +0x314480 -> +0x141430:
// the click event 0x40090064 sent to the menu), which connects to the gateway chosen in the
// game (+0x318eb0, BNET_CONNECT_INIT); the login screen (CBattleNetMain, its init +0x30a420)
// keeps the "AccountName" / "Password" edit boxes at +0x1f8 / +0x1fc and registers its
// "LogonButton" as command 5 (+0x30a4c8), whose handler +0x32d450 reads both boxes' text
// (+0x1311c0: [box+0x1e4]), sends the logon and empties the password box. Frames are found
// by name as the game's screens find theirs (+0x1212f0, fastcall(name, 0): a read-only
// lookup, the record's +0x18); a frame is shown when ([+0xb0] & 3) == 0 (+0x11cdf0: bit 1
// its own hide, bit 2 a hidden parent); a click is the control's own +0x1407b0(control, 0, 1)
// (it sends 0x40090064 through the control's vt+0x10, as a mouse click does); text goes in
// with the edit box's setter +0x132820(text, 1), ret 8 (the screen's own fill of the last
// account name, +0x30aff8). Once per game start, only outside a game: the main menu's
// Battle.net clicked (unless Shift is held then), then on the login screen the companion is
// asked for the account (blState 2), it's typed in and Logon clicked; the password's copy here
// is wiped at once. A failed logon isn't tried again (the game shows its own message).
static const DWORD RVA_FRAME_BY_NAME = 0x1212f0, RVA_EDIT_SET_TEXT = 0x132820, FRAME_HIDDEN = 0xb0;
static const DWORD RVA_BNET_MAIN_VT = 0xa9e764, BNET_ACCOUNT = 0x1f8, BNET_PASSWORD = 0x1fc, BNET_LOGON = 0x214;
static const char BNET_SCREEN_NAME[] = "BattleNetMainFrame";
// the login screen's boxes are plain CEditBoxes (+0xa7c03c, the first in-game test), the glue one derives from it;
// the setter +0x132820 and the text [+0x1e4] are CEditBox's own (its ctor +0x13069f)
static const DWORD RVA_GLUE_BUTTON_VT[2] = { 0xa93b68, 0xa93ca4 }, RVA_EDIT_VT[2] = { 0xa93f1c, 0xa7c03c };
typedef BYTE *(__fastcall *FrameByNameFn)(const char *, int);
static DWORD g_blAt;
static BYTE *GlueCheck(BYTE *f, bool edit, const char *name);
static BYTE *GlueFrame(const char *name, bool edit) { return GlueCheck(((FrameByNameFn)(g_base + RVA_FRAME_BY_NAME))(name, 0), edit, name); }
static BYTE *GlueCheck(BYTE *f, bool edit, const char *name) {
    if (!f || (DWORD)(f - (BYTE *)0x10000) > 0x7ffeffff)
        return nullptr;
    DWORD vt = *(DWORD *)f - (DWORD)g_base;
    if (edit ? vt != RVA_EDIT_VT[0] && vt != RVA_EDIT_VT[1] : vt != RVA_GLUE_BUTTON_VT[0] && vt != RVA_GLUE_BUTTON_VT[1]) {
        static int logs;
        if (logs < 4)
            logs++, Log("battle.net login: the frame '%s' %p has vtable +%06lX, not a%s: left alone", name, f, vt, edit ? "n edit box" : " glue button");
        return nullptr;
    }
    return f;
}
static bool GlueShown(BYTE *f) { return f && !(*(DWORD *)(f + FRAME_HIDDEN) & 3); }
// a control the game has enabled: its SetEnabled (vt+0x10c, +0x12b9c0) sets / clears bit 1 of
// [+0x1d4] (+0x1406e0 / +0x141700). The second in-game test clicked Logon 0.25 s after the
// login screen showed and the server answered with the failed-logon path that empties the
// account box (+0x329bea): the click came before the screen was ready (a mouse can't click a
// disabled button; the control click +0x1407b0 doesn't ask). So: all three enabled, for 1 s.
static const DWORD CONTROL_STATE = 0x1d4, CONTROL_ENABLED = 1, EDIT_TEXT = 0x1e4;   // an edit box's text (+0x1311c0)
static bool GlueEnabled(BYTE *f) { return GlueShown(f) && (*(DWORD *)(f + CONTROL_STATE) & CONTROL_ENABLED); }
static void LoginEnd(DWORD state, const char *why) {
    g_blStep = 9, g_shared->blState = state;
    SecureZeroMemory(g_shared->blPassword, sizeof(g_shared->blPassword));
    Log("battle.net login: %s", why);
}
// After Logon: 15 s of what the menus do (the fourth / fifth tests: everything emptied, and no
// message seen, though every failed result in the game's logon handler +0x329a20 shows one and
// only result 1, success, goes on quietly to +0x329a70). Each change of which screens are shown
// (the login screen, the chat room, the main menu) and of whether the account box holds a name.
static void LoginWatch() {
    DWORD now = GetTickCount();
    if (g_blWatchUntil && (LONG)(now - g_blWatchUntil) > 0)
        g_blWatchUntil = 0;
    if (!g_blWatchUntil)
        return;
    __try {
        BYTE *scr = ((FrameByNameFn)(g_base + RVA_FRAME_BY_NAME))(BNET_SCREEN_NAME, 0);
        BYTE *chat = ((FrameByNameFn)(g_base + RVA_FRAME_BY_NAME))("BattleNetChatroom", 0);
        BYTE *menu = ((FrameByNameFn)(g_base + RVA_FRAME_BY_NAME))("MainMenuFrame", 0);
        auto ok = [](BYTE *f) { return f && (DWORD)(f - (BYTE *)0x10000) <= 0x7ffeffff; };
        bool login = ok(scr) && GlueShown(scr), room = ok(chat) && GlueShown(chat), main = ok(menu) && GlueShown(menu);
        BYTE *acc = login && *(DWORD *)scr == (DWORD)(g_base + RVA_BNET_MAIN_VT) ? *(BYTE **)(scr + BNET_ACCOUNT) : nullptr;
        const char *at = acc && ok(acc) ? *(const char **)(acc + EDIT_TEXT) : nullptr;
        bool named = at && ok((BYTE *)at) && at[0];
        DWORD key = (login ? 1 : 0) | (room ? 2 : 0) | (main ? 4 : 0) | (named ? 8 : 0);
        static DWORD last = 0xFFFFFFFF;
        if (key != last) {
            last = key;
            Log("battle.net login: after Logon: the login screen %s, the chat room %s, the main menu %s; the account box %s",
                login ? "shown" : "not shown", room ? "shown" : "not shown", main ? "shown" : "not shown", named ? "holds the name" : "empty");
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_blWatchUntil = 0;
    }
}
// After the login: the custom games. Read by hand in Game.dll (pinned in test_gamedll): the chat
// panel (CBattleNetChatPanel, vtable +0xa9c130, its frame "BattleNetChatPanel" in the panels' name
// list +0xa995dc) registers "CustomGameButton" as its command 3 (+0x307cba, kept at +0x2e0), which
// opens the custom games (+0x320356 -> +0x31e4f0); the custom games panel (CBattleNetCustomJoinPanel,
// +0xa9dfe0, "BattleNetCustomJoinPanel") keeps the game name box "JoinGameNameEditBox" at +0x204 and the
// games list (a CListBoxWar3, +0xa941b8) at +0x208. Its init (+0x309980) registers "JoinGameButton" as
// command 4 and puts it at +0x214 (+0x309a0b), but later in the same init "LoadGameButton" (command 3:
// +0x328f50 opens the load game screen) goes to +0x214 too (+0x309cc1): the field ends up as Load, which
// is why the first try's click loaded a game. Join isn't kept in any field: it's found by name, as the
// init itself finds it (+0x314150 -> +0x1212f0(name, 0)), and only read here (it has to be enabled);
// the join itself is the game's own shortcut, Alt+J. Join
// (+0x320ffc -> +0x3270d0) joins the list's selected game if there is one (its selected item
// [list+0x1f4], +0x2e1fcc; +0x32717e), else the name in the box (+0x32727f -> +0x307540). So the name
// is typed in and Join clicked only while nothing is selected; with no name set (or a game selected,
// or nothing ready in time) the list is left open: the fallback. Each step waits for its frames to be
// shown and enabled for 1 s, as the login does.
static const DWORD RVA_CHAT_PANEL_VT = 0xa9c130, CHAT_CUSTOM_BUTTON = 0x2e0, RVA_JOIN_PANEL_VT = 0xa9dfe0, JOIN_NAME = 0x204, JOIN_LIST = 0x208,
    JOIN_LOAD_BUTTON = 0x214, RVA_LISTBOX_WAR3_VT = 0xa941b8, LIST_SELECTED = 0x1f4;
static const char JOIN_BUTTON_NAME[] = "JoinGameButton";
static BYTE *GluePanel(const char *name, DWORD vt) {
    BYTE *f = ((FrameByNameFn)(g_base + RVA_FRAME_BY_NAME))(name, 0);
    return f && (DWORD)(f - (BYTE *)0x10000) <= 0x7ffeffff && *(DWORD *)f == (DWORD)(g_base + vt) && GlueShown(f) ? f : nullptr;
}
static bool GameInFront();
static void Key(INPUT *in, int &n, WORD vk, bool up);
// Join by the game's own shortcut, Alt+J (the user's first try clicked the panel's +0x214, which is
// LoadGameButton, see above; the key is whatever the panel's Join is bound to): only with the game in front
static void PressAltJ() {
    INPUT in[4];
    int n = 0;
    Key(in, n, VK_MENU, false), Key(in, n, 'J', false), Key(in, n, 'J', true), Key(in, n, VK_MENU, true);
    SendInput(n, in, sizeof(INPUT));
}
static void (*g_pressAltJ)() = PressAltJ;   // the tests' own (they never send keys)
static bool (*g_gameInFront)() = GameInFront;

// -- straight into the lobby (layout 51) ----------------------------------------------
// Read by hand in Game.dll (pinned in test_gamedll): the menus are screens the glue (CGlueMgr, vtable
// +0xa9a268, at +0xd31824: its getter +0x3112a0) shows one at a time through +0x337240 (fastcall(id,
// force)), the one up in [glue+0x180]: an index into the screen table +0xcb3128 (12 bytes each: name,
// maker, id), 11 "GameChatroom" (the lobby), 15 "BattleNetMainFrame", 16 "BattleNetChatroom"; 0x11 while
// one is being swapped for the next. The game's messages are one dialog, CDialogWar3 (vtable +0xa94f88,
// kept at +0xd316fc by +0x2eedc0, the message box: fastcall(kind, text, ...)): its kind [+0x170] (0 a
// message, 1 and 3 an error: the OK button alone; 2 a question: Yes / No, +0x2ec9a0), its text frame
// "DialogText" [+0x18c] (a CTextFrame, +0xa7b3d0: the text [+0x1e8], +0x12c500), "DialogButtonOK" [+0x194]
// (its init +0x2e0099..+0x2e00fa). A join that fails (no such game, full, started) shows the message;
// one that works swaps the screen for the lobby. So after Join: the lobby = done; the message (not a
// question) = OK clicked, then after blRetry ms the name typed and Join again, for blRetryFor ms.
static const DWORD RVA_GLUE_VT = 0xa9a268, GLUE_SCREEN = 0x180, SCREEN_LOBBY = 11, SCREEN_SWAPPING = 0x11;
static const DWORD DATA_DIALOG = 0xd316fc, RVA_DIALOG_VT = 0xa94f88, DIALOG_KIND = 0x170, DIALOG_TEXT = 0x18c, DIALOG_OK = 0x194,
    DIALOG_QUESTION = 2, RVA_TEXT_FRAME_VT = 0xa7b3d0, TEXT_FRAME_TEXT = 0x1e8;
static const DWORD JOIN_WATCH_MS = 20000;
// the screen up now, 0xFFFFFFFF none / not known (the glue isn't the one 1.28f makes: said once)
static DWORD GlueScreen() {
    BYTE *g = *(BYTE **)(g_base + DATA_GLUE);
    if (!g || !PageIs(g, READ))
        return 0xFFFFFFFF;
    if (*(DWORD *)g != (DWORD)(g_base + RVA_GLUE_VT)) {
        static bool said;
        if (!said)
            said = true, Log("into the lobby: the glue %p has vtable +%06lX, not CGlueMgr's +%06lX: the lobby isn't watched", g, *(DWORD *)g - (DWORD)g_base, RVA_GLUE_VT);
        return 0xFFFFFFFF;
    }
    return *(DWORD *)(g + GLUE_SCREEN);
}
// the game's message dialog when it's up, else null
static BYTE *ShownDialog() {
    BYTE *d = *(BYTE **)(g_base + DATA_DIALOG);
    return d && PageIs(d, READ) && *(DWORD *)d == (DWORD)(g_base + RVA_DIALOG_VT) && GlueShown(d) ? d : nullptr;
}
static void DialogText(BYTE *d, char *out, size_t n) {
    out[0] = 0;
    BYTE *t = *(BYTE **)(d + DIALOG_TEXT);
    const char *s = t && PageIs(t, READ) && *(DWORD *)t == (DWORD)(g_base + RVA_TEXT_FRAME_VT) ? *(const char **)(t + TEXT_FRAME_TEXT) : nullptr;
    if (s && PageIs(s, READ))
        PlainText(s, out, n);
}
// ms since the game's process started (the steps' times)
static DWORD SinceStart() {
    FILETIME c, e, k, u, now;
    if (!GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u))
        return 0;
    GetSystemTimeAsFileTime(&now);
    ULONGLONG a = ((ULONGLONG)c.dwHighDateTime << 32) | c.dwLowDateTime, b = ((ULONGLONG)now.dwHighDateTime << 32) | now.dwLowDateTime;
    return b > a ? (DWORD)((b - a) / 10000) : 0;
}
static DWORD (*g_sinceStart)() = SinceStart;     // the tests' own
static void Step(int i, bool again = false) {
    if (!g_shared->blT[i] || again) {
        DWORD t = g_sinceStart();
        g_shared->blT[i] = t ? t : 1;
    }
}
// the whole way in one line, at the lobby (or where it stopped)
static void TimelineLog(const char *end) {
    static const char *NAMES[8] = { "main menu", "Battle.net clicked", "login screen", "Logon", "Custom Game", "first Join", "last Join", "lobby" };
    char line[400];
    int n = sprintf_s(line, "into the lobby: %s; from the game's start:", end);
    for (int i = 0; i < 8 && n > 0 && n < (int)sizeof(line) - 40; i++)
        if (g_shared->blT[i])
            n += sprintf_s(line + n, sizeof(line) - n, " %s %.1f s,", NAMES[i], g_shared->blT[i] / 1000.0);
    if (n > 0 && line[n - 1] == ',')
        line[n - 1] = 0;
    Log("%s (%lu %s)", line, g_shared->blTries, g_shared->blTries == 1 ? "try" : "tries");
}
// the screen and the window's kind (the menus' screen: Shared blScreen / blWindowed)
static void PublishMenus() {
    Shared *s = g_shared;
    __try {
        s->blScreen = GameUi() ? 0xFFFFFFFF : GlueScreen();
        BYTE *r = Renderer();
        s->blWindowed = !r ? 2 : *(DWORD *)(r + R_WINDOW_MODE) == 2 || *(DWORD *)(r + R_WINDOW_MODE) == 3 ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        s->blScreen = 0xFFFFFFFF, s->blWindowed = 2;
    }
}

// after Join: the lobby, the game's message (tried again), or nothing (left to you)
static void JoinWatch(DWORD now) {
    Shared *s = g_shared;
    DWORD scr = GlueScreen();
    if (scr == SCREEN_LOBBY) {
        Step(7);
        g_blStep = 9, s->blState = 10;
        TimelineLog("in the lobby");
        return;
    }
    BYTE *d = ShownDialog();
    if (d && *(DWORD *)(d + DIALOG_KIND) != DIALOG_QUESTION) {
        char why[sizeof(s->blWhy)];
        DialogText(d, why, sizeof(why));
        BYTE *ok = GlueCheck(*(BYTE **)(d + DIALOG_OK), false, "the message's OK");
        bool again = s->blRetry && now - g_blFirstJoin < s->blRetryFor;
        strcpy_s(s->blWhy, why);
        if (ok && GlueEnabled(ok) && again) {
            ((ClickFn)(g_base + RVA_CONTROL_CLICK))(ok, 0, 1);
            g_blStep = 14, g_blAt = now, s->blState = 9;
            if (s->blTries <= 3 || !(s->blTries % 20))
                Log("into the lobby: try %lu for '%s': the game says '%s': OK clicked, again in %.1f s", s->blTries, s->blGame, why, s->blRetry / 1000.0);
            return;
        }
        g_blStep = 9, s->blState = 8;
        Log("into the lobby: try %lu for '%s': the game says '%s': %s", s->blTries, s->blGame, why,
            !again ? s->blRetry ? "no more tries (the time for them is up): left to you" : "no second try (off): left to you" : "its OK isn't a button that can be clicked: left to you");
        TimelineLog("stopped");
        return;
    }
    if (now - g_blAt > JOIN_WATCH_MS) {
        g_blStep = 9, s->blState = 8;
        Log("into the lobby: %lu s after Join neither the lobby nor a message (screen %lu, the dialog %s): left to you",
            JOIN_WATCH_MS / 1000, scr, d ? "a question" : "not up");
        TimelineLog("stopped");
    }
}
static void AfterLoginPass() {
    Shared *s = g_shared;
    DWORD now = GetTickCount();
    static DWORD readySince;
    auto settled = [&](bool ready) { readySince = ready ? readySince ? readySince : now : 0; return ready && now - readySince >= MENU_SETTLE; };
    __try {
        if (g_blStep == 13)
            return JoinWatch(now);
        if (g_blStep == 14) {                   // the game wasn't there: again after blRetry ms (Shift held: stop)
            if (GetAsyncKeyState(VK_SHIFT) & 0x8000) {
                g_blStep = 9, s->blState = 8;
                Log("into the lobby: Shift held: no more tries for '%s'", s->blGame);
                return;
            }
            if (now - g_blAt >= s->blRetry)
                g_blStep = 11, g_blAt = now, readySince = 0;
            return;
        }
        if (g_blStep == 12) {                   // the name typed: Alt+J once the game is in front
            if (g_gameInFront()) {
                g_pressAltJ();
                if (!s->blTries++)
                    g_blFirstJoin = now, Step(5);
                Step(6, true);
                g_blStep = 13, g_blAt = now, s->blState = 7;
                if (s->blTries <= 3)
                    Log("battle.net login: Alt+J pressed (the game's Join shortcut) for '%s' (try %lu): watching for the lobby or the game's message", s->blGame, s->blTries);
            } else if (now - g_blAt > 10000) {
                g_blStep = 9, s->blState = 8;
                Log("battle.net login: the game wasn't in front for 10 s: '%s' is typed in, press Join yourself", s->blGame);
            }
            return;
        }
        if (g_blStep == 10) {                   // logged in: the chat panel's Custom Game
            BYTE *chat = GluePanel("BattleNetChatPanel", RVA_CHAT_PANEL_VT);
            BYTE *custom = chat ? GlueCheck(*(BYTE **)(chat + CHAT_CUSTOM_BUTTON), false, "the chat panel's Custom Game") : nullptr;
            if (settled(custom && GlueEnabled(custom))) {
                ((ClickFn)(g_base + RVA_CONTROL_CLICK))(custom, 0, 1);
                Step(4);
                g_blStep = 11, g_blAt = now, readySince = 0;
                Log("battle.net login: logged in: Custom Game clicked (chat panel %p, button %p)", chat, custom);
            } else if (now - g_blAt > 30000) {
                g_blStep = 9, s->blState = 8;
                Log("battle.net login: no chat panel within 30 s of Logon (not logged in?): the custom games left to you");
            }
            return;
        }
        // the custom games panel: the name typed and Join clicked, or the list left open
        BYTE *join = GluePanel("BattleNetCustomJoinPanel", RVA_JOIN_PANEL_VT);
        BYTE *box = join ? GlueCheck(*(BYTE **)(join + JOIN_NAME), true, "the custom games' name box") : nullptr;
        BYTE *button = join ? GlueCheck(((FrameByNameFn)(g_base + RVA_FRAME_BY_NAME))(JOIN_BUTTON_NAME, 0), false, "the custom games' Join") : nullptr;
        BYTE *list = join ? *(BYTE **)(join + JOIN_LIST) : nullptr;
        bool listOk = list && (DWORD)(list - (BYTE *)0x10000) <= 0x7ffeffff && *(DWORD *)list == (DWORD)(g_base + RVA_LISTBOX_WAR3_VT);
        if (!settled(box && GlueEnabled(box) && listOk)) {
            if (now - g_blAt > 15000) {
                g_blStep = 9, s->blState = 8;
                Log("battle.net login: the custom games panel wasn't ready in 15 s (panel %p, name box %p, list %p): left to you", join, box, list);
            }
            return;
        }
        s->blGame[sizeof(s->blGame) - 1] = 0;
        g_blStep = 9;
        if (!s->blGame[0]) {
            s->blState = 6;
            Log("battle.net login: the custom games list is open (no game name set: pick one)");
            return;
        }
        if (*(BYTE **)(list + LIST_SELECTED)) {
            s->blState = 8;
            Log("battle.net login: a game is selected in the list (Join would join it, not '%s'): the list left to you", s->blGame);
            return;
        }
        if (!button || !GlueEnabled(button)) {
            s->blState = 8;
            Log("battle.net login: the custom games' Join isn't enabled: the list left to you");
            return;
        }
        Game(RVA_EDIT_SET_TEXT, box, { (DWORD)s->blGame, 1 });
        const char *held = *(const char **)(box + EDIT_TEXT);
        if (s->blTries < 3)
            Log("battle.net login: joining '%s' (the name box holds '%s'; Join %p, the panel's +0x214 = Load %p): pressing Alt+J",
                s->blGame, held ? held : "", button, *(BYTE **)(join + JOIN_LOAD_BUTTON));
        g_blStep = 12, g_blAt = now;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_blStep = 9, s->blState = 5;
        Log("battle.net login: a custom games call faulted: left to you");
    }
}
static void LoginPass() {
    static bool bad;
    Shared *s = g_shared;
    LoginWatch();
    PublishMenus();
    if (!bad && g_blStep >= 10 && g_blStep <= 14)
        return AfterLoginPass();
    if (bad || g_blStep == 9)
        return;
    if (!s->blOn) {
        if (g_blStep)
            LoginEnd(4, "turned off: left to you");
        return;
    }
    if (GameUi())
        return LoginEnd(4, "a game is running: not now (only at game start)");
    DWORD now = GetTickCount();
    __try {
        // the login screen itself (its frame "BattleNetMainFrame", the glue's screen list +0xcb31dc, a
        // CBattleNetMain), and its own boxes and Logon (+0x1f8 / +0x1fc / +0x214, its init +0x30a420):
        // the fourth test's Logon found by name sat next to the main menu's frames, likely another
        // screen's button of that name, and everything was emptied with no message
        BYTE *bn = GlueFrame("BattleNetButton", false), *logon = nullptr, *acc = nullptr, *pw = nullptr;
        BYTE *scr = ((FrameByNameFn)(g_base + RVA_FRAME_BY_NAME))(BNET_SCREEN_NAME, 0);
        if (scr && (DWORD)(scr - (BYTE *)0x10000) <= 0x7ffeffff && *(DWORD *)scr == (DWORD)(g_base + RVA_BNET_MAIN_VT)) {
            acc = GlueCheck(*(BYTE **)(scr + BNET_ACCOUNT), true, "the screen's account box");
            pw = GlueCheck(*(BYTE **)(scr + BNET_PASSWORD), true, "the screen's password box");
            logon = GlueCheck(*(BYTE **)(scr + BNET_LOGON), false, "the screen's Logon");
            static bool compared;
            if (!compared && GlueShown(scr)) {
                compared = true;
                Log("battle.net login: the login screen %p: its Logon %p (by name %p), account box %p (by name %p), password %p (by name %p)", scr, logon,
                    ((FrameByNameFn)(g_base + RVA_FRAME_BY_NAME))("LogonButton", 0), acc, ((FrameByNameFn)(g_base + RVA_FRAME_BY_NAME))("AccountName", 0),
                    pw, ((FrameByNameFn)(g_base + RVA_FRAME_BY_NAME))("Password", 0));
            }
            if (!GlueShown(scr))
                logon = acc = pw = nullptr;
        } else if (!scr) {
            static bool said;                       // the by-name boxes are up, but the screen itself isn't found: nothing is typed
            BYTE *nAcc = ((FrameByNameFn)(g_base + RVA_FRAME_BY_NAME))("AccountName", 0);
            if (!said && nAcc && (DWORD)(nAcc - (BYTE *)0x10000) <= 0x7ffeffff && GlueShown(nAcc))
                said = true, Log("battle.net login: an 'AccountName' box is up but no frame '%s' is found by name: not typing (send this line)", BNET_SCREEN_NAME);
        } else {
            static bool said;
            if (!said)
                said = true, Log("battle.net login: '%s' %p has vtable +%06lX, not CBattleNetMain's +%06lX: left alone", BNET_SCREEN_NAME, scr, *(DWORD *)scr - (DWORD)g_base, RVA_BNET_MAIN_VT);
        }
        bool shownLogin = GlueShown(logon) && GlueShown(acc) && GlueShown(pw);
        bool ready = shownLogin && GlueEnabled(logon) && GlueEnabled(acc) && GlueEnabled(pw);
        static DWORD readySince;                // the login screen ready (enabled) since then, 0 = not now
        readySince = ready ? readySince ? readySince : now : 0;
        bool atLogin = ready && now - readySince >= MENU_SETTLE;
        static bool saidWaiting;
        if (shownLogin && !ready && !saidWaiting)
            saidWaiting = true, Log("battle.net login: the login screen is up but not ready (Logon %s, account box %s, password %s): waiting",
                                    GlueEnabled(logon) ? "enabled" : "disabled", GlueEnabled(acc) ? "enabled" : "disabled", GlueEnabled(pw) ? "enabled" : "disabled");
        if (g_blStep == 0) {
            if (atLogin) {
                g_blStep = 2, g_blAt = now, s->blState = 2, Step(2);
                Log("battle.net login: at the login screen (account box %p, password %p, Logon %p): asking for the account", acc, pw, logon);
            } else if (GlueShown(bn)) {
                if (!g_blAt) {
                    g_blAt = now;                       // the menu's own animation first
                    Step(0);
                    Log("battle.net login: the main menu is up (Battle.net button %p, vtable +%06lX)", bn, *(DWORD *)bn - (DWORD)g_base);
                } else if (now - g_blAt > MENU_SETTLE) {
                    if (GetAsyncKeyState(VK_SHIFT) & 0x8000)
                        return LoginEnd(4, "Shift held at the main menu: skipped this time");
                    ((ClickFn)(g_base + RVA_CONTROL_CLICK))(bn, 0, 1);
                    Step(1);
                    g_blStep = 1, g_blAt = now, s->blState = 1;
                    Log("battle.net login: Battle.net clicked");
                }
            }
            return;
        }
        if (g_blStep == 1) {
            if (atLogin) {
                g_blStep = 2, g_blAt = now, s->blState = 2, Step(2);
                Log("battle.net login: at the login screen (account box %p, password %p, Logon %p): asking for the account", acc, pw, logon);
            } else if (now - g_blAt > 30000)
                LoginEnd(4, shownLogin ? "the login screen never got ready in 30 s (Logon disabled): left to you" : "no login screen within 30 s (not connected?): left to you");
            return;
        }
        // at the login screen: the companion's account (blSeq moved past blDone)
        if (!atLogin || s->blSeq == s->blDone) {
            if (now - g_blAt > 15000)
                LoginEnd(4, "the companion gave no account in 15 s: left to you");
            return;
        }
        s->blDone = s->blSeq;
        s->blAccount[sizeof(s->blAccount) - 1] = 0, s->blPassword[sizeof(s->blPassword) - 1] = 0;
        if (!s->blAccount[0] || !s->blPassword[0])
            return LoginEnd(4, "no account name or password set in the companion: left to you");
        Game(RVA_EDIT_SET_TEXT, acc, { (DWORD)s->blAccount, 1 });
        Game(RVA_EDIT_SET_TEXT, pw, { (DWORD)s->blPassword, 1 });
        // what the boxes hold now, as the Logon handler reads them ([box+0x1e4], +0x1311c0): the
        // account as it is, the password never, only whether it's what was handed over (a line of
        // its own only when something differs: then it says what the box holds, and the lengths)
        const char *at = *(const char **)(acc + EDIT_TEXT), *pt = *(const char **)(pw + EDIT_TEXT);
        size_t given = strlen(s->blPassword), held = pt ? strnlen(pt, 256) : 0;
        bool same = pt && held == given && !memcmp(pt, s->blPassword, given), named = at && !strcmp(at, s->blAccount);
        SecureZeroMemory(s->blPassword, sizeof(s->blPassword));
        if (!same || !named)
            Log("battle.net login: the boxes don't hold what was typed: account '%s' (the companion's '%s'), a password of %u characters (%s the companion's %u)",
                at ? at : "(none)", s->blAccount, (unsigned)held, same ? "the same as" : "NOT the same as", (unsigned)given);
        ((ClickFn)(g_base + RVA_CONTROL_CLICK))(logon, 0, 1);
        Step(3);
        g_blStep = s->blAfter ? 10 : 9, s->blState = 3, g_blWatchUntil = GetTickCount() + 15000, g_blAt = GetTickCount();
        Log("battle.net login: account '%s' typed in, Logon clicked", s->blAccount);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        bad = true, s->blState = 5;
        SecureZeroMemory(s->blPassword, sizeof(s->blPassword));
        Log("battle.net login: a menu call faulted: no more tries");
    }
}

static bool GameInFront();
static bool SelfHeld() { return g_shared->scHeld == 2; }

// the worker's part: t is this round's Targeting()
static void WatchSelfCast(int t) {
    static bool aimDone;            // this aim was handed over: once per aim (the key held as it began, or pressed during it)
    if (t != 1) {
        aimDone = false;
        return;
    }
    if (aimDone || !SelfHeld() || !GameInFront() || g_shared->scState == 3)
        return;
    aimDone = true;
    if (Subclass())
        PostMessageA(g_gameWnd, g_selfMsg, 0, 0);
}

// on the game thread
static void SelfCast() {
    static int checked;             // 1 checked out, 2 refused for good
    if (checked == 2)
        return;
    if (!checked && !FnStart(RVA_CONTROL_CLICK)) {
        checked = 2, g_shared->scState = 3;
        Log("self-cast: refused (the control click isn't a function start)");
        return;
    }
    BYTE *ui = (BYTE *)GameUi();
    BYTE *pb = ui ? UiFrame(ui, UI_PORTRAIT) : nullptr;
    if (!pb)
        return;
    __try {
        DWORD target = *(DWORD *)(ui + UI_TARGET_MODE);
        if (!target || *(DWORD *)(ui + UI_MODE) != target)
            return;                     // the aim ended before the game thread got here
        if (!checked) {
            checked = 1;
            char rtti[64];
            RttiName(*(DWORD *)pb, g_imageSize, rtti, sizeof(rtti));
            Log("self-cast: portrait %p, vtable +%06lX, RTTI %s", pb, *(DWORD *)pb - (DWORD)g_base, rtti[0] ? rtti : "(none)");
            if (rtti[0] && !strstr(rtti, "Portrait")) {
                Log("  not the portrait: refusing (this and later self-casts)");
                checked = 2, g_shared->scState = 3;
                return;
            }
        }
        ((ClickFn)(g_base + RVA_CONTROL_CLICK))(pb, 0, 1);
        g_shared->scCount++;
        static int logs;
        if (logs < 3)
            logs++, Log("self-cast: clicked the portrait");
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("self-cast: the game's click faulted: stopping");
        checked = 2, g_shared->scState = 3;
    }
}

// The autocast toggle: WFE's 0x10053c20 presses a command button through its
// own click, vtable +0x6c __fastcall(button, 0, mouse button), with 4 (the
// right button: autocast on / off) while the autocast key is held, and with
// [button+0x138] bit 2 set for the call. The button: the command card
// [ui+0x3c8] grid, slot row by row; it needs an ability ([+0x190]).
static const DWORD BTN_CLICK = 0x6c, BTN_FLAGS = 0x138, BTN_DATA = 0x190;

static int AutocastToggle(BYTE *ui, DWORD slot) {
    static int checked;             // 1 checked out, 2 refused for good
    if (checked == 2 || slot > 11)
        return 2;
    __try {
        BYTE *card = *(BYTE **)(ui + 0x3c8);
        if (!card)
            return 2;
        int rows = *(int *)(card + 0x124), cols = *(int *)(card + 0x128);
        if (rows <= 0 || cols <= 0 || rows > 3 || cols > 4 || (int)slot >= rows * 4)
            return 2;
        BYTE *btn = (int)(slot % 4) < cols ? GridButton(card, slot / 4, slot % 4) : nullptr;
        if (!btn || !*(DWORD *)(btn + BTN_DATA))
            return 2;                   // an empty slot
        DWORD vt = *(DWORD *)btn;
        if (!InImage(vt, g_imageSize) || PageIs((void *)vt, EXEC))
            return 2;
        BYTE *fn = *(BYTE **)(vt + BTN_CLICK);
        if (!IsGameCode(fn)) {
            Log("autocast: refused, the button's click (%p) isn't game code", fn);
            checked = 2;
            return 2;
        }
        if (!checked) {
            checked = 1;
            char rtti[64];
            RttiName(vt, g_imageSize, rtti, sizeof(rtti));
            Log("autocast: button %p, vtable +%06lX (click +%06lX), RTTI %s", btn, vt - (DWORD)g_base, (DWORD)(fn - g_base), rtti[0] ? rtti : "(none)");
            if (rtti[0] && !strstr(rtti, "CommandButton")) {
                Log("  not a command button: refusing (this and later toggles)");
                checked = 2;
                return 2;
            }
        }
        DWORD flags = *(DWORD *)(btn + BTN_FLAGS);
        *(DWORD *)(btn + BTN_FLAGS) = flags | 2;
        ((ClickFn)fn)(btn, 0, 4);
        *(DWORD *)(btn + BTN_FLAGS) = flags;
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Log("autocast: the game's click faulted: stopping");
        checked = 2;
        return 2;
    }
}

// a command from the companion: handed to the game thread, answered within 1 s
static void ServeCommand(LONG seq) {
    DWORD cmd = g_shared->cmd;
    int result = 2;
    if (g_getUi && Subclass()) {
        InterlockedExchange(&g_running, (LONG)cmd);
        g_shared->cmdResult = 0;
        if (!PostMessageA(g_gameWnd, g_runMsg, (WPARAM)seq, 0))
            Log("game thread: posting to the game window failed (%lu)", GetLastError());
        for (int i = 0; i < 100 && g_shared->cmdDone != seq; i++)
            Sleep(10), g_shared->heartbeat = GetTickCount();   // a slow game thread isn't a dead module (quickcast would stand down)
        if (g_shared->cmdDone == seq)
            return;                     // answered by the game thread
        InterlockedExchange(&g_running, 0);
        result = 3;
    }
    g_shared->cmdResult = result;
    InterlockedExchange(&g_shared->cmdDone, seq);
}

// -- the click -------------------------------------------------------------------
static bool GameInFront() {
    DWORD pid = 0;
    HWND w = GetForegroundWindow();
    return w && GetWindowThreadProcessId(w, &pid) && pid == GetCurrentProcessId();
}
static void Key(INPUT *in, int &n, WORD vk, bool up) {
    ZeroMemory(&in[n], sizeof(INPUT));
    in[n].type = INPUT_KEYBOARD;
    in[n].ki.wVk = vk;
    in[n].ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
    n++;
}
// our clicks' mark (dwExtraInfo): the game window's procedure sees our click's button-up go by, so KeyCast knows
// when the game has it (ClickOut)
static const ULONG_PTR KC_CLICK_TAG = 0x54574351;  // 'TWCQ'
static void Mouse(INPUT *in, int &n, DWORD flags) {
    ZeroMemory(&in[n], sizeof(INPUT));
    in[n].type = INPUT_MOUSE;
    in[n].mi.dwFlags = flags;
    in[n].mi.dwExtraInfo = KC_CLICK_TAG;
    n++;
}
// A left click at the cursor. Modifiers still held from your hotkey are let go
// around it and pressed again after (as AutoHotkey's Send does), so Ctrl+Q
// doesn't become a Ctrl+click; Shift stays for a queued order (flags 1), or is
// pressed around the click (flags 2: it was down for the key, sent with it, and
// is up by now). Letting go of Alt or Win alone would open a menu, so a dummy
// key (vkE8) goes first.
// The right button down (a right-click attack spammed with the keys) is let go first, as WFE's fire does
// (0x10066640: GetKeyState(VK_RBUTTON) -> RIGHTUP, then LEFTUP, then the click): with it still down the game
// took no click, the reticle stayed up and the next press waited for it (two users' reports, 2026-11-02:
// "breaks every time" spamming right-click with RQRQ / AWEA). On the game thread its own key state, as
// WFE's (what the game has read so far); elsewhere the mouse as it is. Flags 4: KeyCast let it go already.
static int ClickInputs(INPUT *in, DWORD flags) {
    static const WORD MODS[] = { VK_LCONTROL, VK_RCONTROL, VK_LMENU, VK_RMENU, VK_LWIN, VK_RWIN, VK_LSHIFT, VK_RSHIFT };
    int n = 0;
    WORD lifted[8];
    int nl = 0;
    bool mask = false;
    for (WORD vk : MODS) {
        if ((vk == VK_LSHIFT || vk == VK_RSHIFT) && (flags & 1))
            continue;
        if (GetAsyncKeyState(vk) & 0x8000) {
            if (vk != VK_LSHIFT && vk != VK_RSHIFT && vk != VK_LCONTROL && vk != VK_RCONTROL && !mask) {
                Key(in, n, 0xE8, false), Key(in, n, 0xE8, true);
                mask = true;
            }
            Key(in, n, vk, true);
            lifted[nl++] = vk;
        }
    }
    bool own = g_gameWnd && GetWindowThreadProcessId(g_gameWnd, nullptr) == GetCurrentThreadId();
    if (!(flags & 4) && (own ? GetKeyState(VK_RBUTTON) : GetAsyncKeyState(VK_RBUTTON)) & 0x8000) {
        Mouse(in, n, MOUSEEVENTF_RIGHTUP);
        static int logs;
        if (logs++ < 5)
            Log("quickcast: the right button was down at the click: let go first (as WFE)%s", own ? "" : " (not the game thread)");
    }
    if (GetAsyncKeyState(VK_LBUTTON) & 0x8000)
        Mouse(in, n, MOUSEEVENTF_LEFTUP);
    if (flags & 2)
        Key(in, n, VK_LSHIFT, false);
    Mouse(in, n, MOUSEEVENTF_LEFTDOWN);
    Mouse(in, n, MOUSEEVENTF_LEFTUP);
    if (flags & 2)
        Key(in, n, VK_LSHIFT, true);
    for (int i = 0; i < nl; i++)
        Key(in, n, lifted[i], false);
    return n;
}
static void Click(DWORD flags) {
    INPUT in[32];
    int n = ClickInputs(in, flags);
    SendInput(n, in, sizeof(INPUT));
}
static void (*g_click)(DWORD) = Click;     // the tests' own (they never send clicks)
// the right button let go before KeyCast presses a button, as WFE does (0x10067938) before its press
static void RightUp() {
    INPUT in[1];
    int n = 0;
    Mouse(in, n, MOUSEEVENTF_RIGHTUP);
    SendInput(n, in, sizeof(INPUT));
}
static void (*g_rightUp)() = RightUp;      // the tests' own

// -- answering a quickcast request -------------------------------------------------
// Each request is answered once, by whoever gets to it first: the target mode's
// Enter on the game thread (TargetEnter) or the worker's poll (ServeQuickcast).
static volatile LONG g_qcClaim;     // the last request claimed for an answer
static volatile LONG g_qcSeenSeq;   // the request the worker (or the hook) saw first, and when
static volatile DWORD g_qcSeenAt;
static SRWLOCK g_qcLock = SRWLOCK_INIT;  // QcCount: from either thread
static bool ClaimRequest(LONG seq) { return InterlockedExchange(&g_qcClaim, seq) != seq; }
static void QcCount(DWORD result, bool cancelled, DWORD ms);
static void Answer(LONG seq, DWORD result, DWORD ms) {
    Shared *s = g_shared;
    s->qcMs = ms;
    s->qcResult = result;
    InterlockedExchange(&s->qcDone, seq);
    AcquireSRWLockExclusive(&g_qcLock);
    QcCount(result, result == 2 && !s->qcUntil, ms);
    ReleaseSRWLockExclusive(&g_qcLock);
}

// -- quickcast the moment the game asks for a target (as WFE: on the game thread) ----
// WFE clicks right after the game handled the key, on the game thread, when [ui+0x1b4] ==
// [ui+0x210] (its key dispatch hook, 0x10067ad2..af9, fire 0x10066640: SendInput LEFTDOWN /
// LEFTUP at the cursor); no polling, no other process in between. Here the same moment is
// taken from the target mode itself: [ui+0x210] is the game's CTargetMode (vtable +0xaaa220,
// RTTI .?AVCTargetMode@@, made by +0x39cfa0, the only writer of that vtable: +0x39cfcd).
// CGameUI's SetMode +0x3a8330 (thiscall(ui, mode, flag), ret 8) returns at once for the mode
// it's in (+0x3a8361 je), else lets the old one go and calls the new one's Enter, vtable +0x24
// (+0x3a843c), then writes [ui+0x1b4] (+0x3a8451) only if Enter gave nonzero. CTargetMode's
// Enter is +0x3dd8f0 (thiscall, ret 0; its one exit returns 1, +0x3ddf07), held only in that
// vtable slot (+0xaaa244). Ours calls the game's, then, with a request open (not past its
// deadline), the game in front and the mode being the game UI's own target mode, clicks: the
// click is queued for the game's next input pass, as WFE's. Requests nobody clicked here (the
// entry refused, a target mode already up when the request came, self-cast) stay the worker's.
static const DWORD RVA_TARGETMODE_VT = 0xaaa220, TARGETMODE_ENTER = 0x24, RVA_TARGETMODE_ENTER = 0x3dd8f0;
typedef int(__fastcall *EnterFn)(void *, int);
static bool g_tmHooked;
static bool SelfHeld();
static void QcOnEnter(void *mode) {
    Shared *s = g_shared;
    LONG seq = s->qcSeq;
    DWORD until = s->qcUntil, now = GetTickCount();
    if (seq == s->qcDone || seq == g_qcClaim || !until || (LONG)(now - until) >= 0 || SelfHeld() || !g_gameInFront() || !g_getUi)
        return;
    BYTE *ui = (BYTE *)g_getUi(0, 0);
    if (!ui || *(DWORD *)ui != g_uiVtable || *(void **)(ui + UI_TARGET_MODE) != mode || !ClaimRequest(seq))
        return;
    g_click(s->qcFlags);
    if (g_qcSeenSeq != seq)
        g_qcSeenSeq = seq, g_qcSeenAt = now;
    Answer(seq, 1, now - g_qcSeenAt);
    static int clicks;
    if (clicks++ < 3)
        Log("quickcast: clicked as the game opened the target mode, %lu ms after the request (on the game thread)", now - g_qcSeenAt);
}
static int __fastcall TargetEnter(void *mode, int edx) {
    int r = ((EnterFn)(g_base + RVA_TARGETMODE_ENTER))(mode, edx);
    if (r) {
        __try {
            QcOnEnter(mode);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            static bool told;
            if (!told)
                told = true, Log("quickcast: the target mode hook faulted: the worker clicks instead");
        }
    }
    return r;
}
static bool SwapTargetEnter(bool on) {
    if (on == g_tmHooked)
        return true;
    DWORD *slot = (DWORD *)(g_base + RVA_TARGETMODE_VT + TARGETMODE_ENTER), game = (DWORD)(g_base + RVA_TARGETMODE_ENTER), ours = (DWORD)TargetEnter;
    if (*slot != (on ? game : ours)) {
        Log("quickcast: vtable +%06lX entry +%X is %08lX, not the %s: left as it is (the worker clicks)", RVA_TARGETMODE_VT, TARGETMODE_ENTER, *slot, on ? "game's Enter" : "hook");
        if (!on)
            g_tmHooked = false;
        return false;
    }
    DWORD old;
    if (!VirtualProtect(slot, 4, PAGE_READWRITE, &old))
        return false;
    InterlockedExchange((volatile LONG *)slot, (LONG)(on ? ours : game));
    VirtualProtect(slot, 4, old, &old);
    g_tmHooked = on;
    Log(on ? "quickcast: the target mode's Enter is ours (the click goes out as the game asks for a target)" : "quickcast: the target mode's Enter is the game's again");
    return true;
}
// the worker's part: once the probe passed, check the vtable once and take the entry (kept until unload)
static void FollowTargetMode() {
    static int checked;             // 1 taken, 2 refused
    if (!g_getUi || checked)
        return;
    char rtti[64] = "";
    RttiName((DWORD)(g_base + RVA_TARGETMODE_VT), g_imageSize, rtti, sizeof(rtti));
    bool ok = FnStart(RVA_TARGETMODE_ENTER) && GameVtable(RVA_TARGETMODE_VT, { TARGETMODE_ENTER }) && (!rtti[0] || !strcmp(rtti, ".?AVCTargetMode@@"));
    if (!ok)
        Log("quickcast: the target mode's vtable +%06lX isn't where 1.28f has it (RTTI '%s'): the worker clicks", RVA_TARGETMODE_VT, rtti);
    checked = ok && SwapTargetEnter(true) ? 1 : 2;
}

// -- quickcast keys, as WFE does them -----------------------------------------------
// The game's window procedure (+0x0bad40, fastcall(hwnd, msg, wParam, lParam), ret 8: the one
// WFE hooks, its [0x1013ce14] = +0x0bad40 for build 0x1E00 at 0x1007326e) only queues input:
// +0x0bac80 (ret 0xc) puts each event in a 16-entry ring at +0xd05010 (20 bytes each, write
// index +0xd05150, read +0xd05154), and the game reads it once a frame. So a key opens the
// target mode a frame later, and a click sent then lands another frame later: two frames, with
// room for other input in between. WFE doesn't wait: in its window procedure hook, on the key,
// it presses the slot's own button (0x10053c20: [btn+0x138] |= 2, vtable +0x6c __fastcall(btn,
// 0, 1), +0x138 put back; the same call as the autocast toggle's, with 1 for a left click), then
// at once, if the game waits for a target ([ui+0x1b4] == [ui+0x210], 0x10067ad2), clicks at the
// cursor with SendInput (0x10066640). Its checks first (0x10066a86..0x10066abb): no game UI,
// [[ui+0x3fc]+0x1dc] != 0, [[ui+0x3d0]+0x164] == 0 ([ui+0x3d0] is the UpperButtonBarFrame,
// +0x39c471) or [ui+0x258] != 0: not now. A slot whose ability is cooling down isn't pressed
// (0x10067a87..0x10067abd: the cooldown of [btn+0x190], WFE's 0x10023850), so the game gets
// the key as usual. No mana check (the game says "not enough mana"). Held, the key's own
// repeat presses again (WFE's AutoCast, "repeated until it's being held"). Here the same, in
// our subclass of the game window: the key is kept from the game when its button was pressed
// (the game would press it again a frame later: an instant spell or an item twice).
// One click per target mode, as WFE's [0x1013cfd4] (set when it fires, cleared as the target mode
// ends): the key's repeat comes every ~30 ms, faster than the game reads its input (once a frame),
// so a repeat could press the button again with the reticle still up and our click not read yet,
// and click a second time: the first click cast and ended the target mode, the second landed as a
// plain click and selected what was under the cursor (the user, 2026-10-29: holding a key
// "targeted the boss" and dropped the hero). Now, while our click is out (the target mode we
// clicked is still up, under 250 ms): the same key again is dropped (the cast is on its way), and
// another quickcast key is held back and done as soon as that target mode ends (the worker posts
// g_kcMsg), within 500 ms, so a quick Q then W still casts both.
static const DWORD UI_CHAT_STATE = 0x3fc, UI_UPPER_BAR = 0x3d0, UI_BUSY = 0x258;
// A map's dialog (DialogDisplay +22FDC0 -> the dialog's show +27BF30 -> CGameUI +3A8AC0(frame, x, y)): the game
// keeps its frame at [ui+0x3b4] and switches the UI into its dialog mode, [ui+0x244] (SetMode +3A8330, as the
// target mode's), so the current mode [ui+0x1b4] is that one while it's up; its buttons take their keys then
// (the user, 2026-11-01: 1 on TWRPG's teleport menu, remapped to an item, never reached it)
static const DWORD UI_DIALOG_MODE = 0x244, UI_DIALOG = 0x3b4;
static bool DialogUp(BYTE *ui) { DWORD m = *(DWORD *)(ui + UI_DIALOG_MODE); return m && *(DWORD *)(ui + UI_MODE) == m; }
// A reticle already up when a quickcast key comes (another ability's waiting for a target, or one whose
// click missed): the card shows only Cancel then, so the slot's button is empty and the key did nothing
// (the user, 2026-10-29: "it should still press the ability"). Now the target mode is cancelled as Esc
// does it (Esc straight to the game's own window procedure: queued like any key, read next frame) and
// the key is held back as above, pressed once the target mode has ended. One Esc per 150 ms.
// That never ran for the card's keys (the user, 2026-10-31: "a reticle open, another ability or A
// doesn't work"): with the reticle up the card's buttons are empty (only Cancel), and the empty-slot
// check came first, so the key went to the game, which ignores it. Now what each card slot held with no
// reticle up is kept (g_kcHad: each key, and the display pass 4 a second), and a key whose slot had
// something is the "reticle already up" case even with its button empty now.
// Our click out: WFE allows the next one ~10 ms later (its fired flag, cleared by its timer 9 at the
// shortest elapse); ours waited 250 ms, the "cast delays" of a click the game never took (a user's report,
// 2026-11-02), for a held key clicked twice per reticle and selected the boss (2026-10-29). In between: until
// the game has the click (its button-up through the window's procedure, our mark: then it's in the game's
// input, read next frame) and KC_LAND_GAP after it (~3 frames at 60 fps), else the 250 ms as before; still
// aiming then = the click missed, and the same key clicks again at once, as WFE does
static const DWORD KC_CLICK_OUT = 250, KC_HOLD_MAX = 500, KC_CANCEL_GAP = 150, KC_LAND_GAP = 50;
static volatile DWORD g_kcCancelAt;  // when our last Esc went to the game (0 = none pending)
static volatile DWORD g_kcFiredAt;  // when our last click went out (0 = none out)
static volatile DWORD g_kcLastClick;    // when our last click went out (kept: SelectionWatch's log)
static volatile LONG g_kcFiredVk;
static volatile DWORD g_kcLandedAt; // when that click's button-up reached the game's window (0 = not yet)
static volatile LONG g_kcAimVk;     // the key whose reticle this is (ours, not yet gone; 0 = none)
static DWORD (WINAPI *g_kcNow)() = GetTickCount;    // the tests' clock
static LPARAM (WINAPI *g_msgExtra)() = GetMessageExtraInfo;     // the tests' own
static bool Aiming(BYTE *ui) { return *(DWORD *)(ui + UI_TARGET_MODE) && *(DWORD *)(ui + UI_MODE) == *(DWORD *)(ui + UI_TARGET_MODE); }
static bool g_kcHad[12];            // the card slot had a button with something on it, last seen with no reticle up
static BYTE *CardSlot(BYTE *ui, int slot) {
    BYTE *card = *(BYTE **)(ui + 0x3c8);
    int rows = card ? *(int *)(card + 0x124) : 0, cols = card ? *(int *)(card + 0x128) : 0;
    return rows > 0 && cols > 0 && rows <= 3 && cols <= 4 && slot / 4 < rows && slot % 4 < cols ? GridButton(card, slot / 4, slot % 4) : nullptr;
}
// on the game thread (the display pass): what each card slot holds, while no reticle is up
static void KeyCastSnapshot() {
    if (g_shared->qkState != 1 || !g_getUi)
        return;
    __try {
        BYTE *ui = (BYTE *)GameUi(), *b;
        if (!ui || Aiming(ui))
            return;
        g_kcAimVk = 0;
        for (int i = 0; i < 12; i++)
            g_kcHad[i] = (b = CardSlot(ui, i)) && *(DWORD *)(b + BTN_DATA);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
// our click still out: the target mode it was for still up, and the game not had it long enough (KC_LAND_GAP
// after it reached the game, else 250 ms after it went)
static bool ClickOut(BYTE *ui) {
    if (!g_kcFiredAt)
        return false;
    DWORD now = g_kcNow(), landed = g_kcLandedAt;
    if (!Aiming(ui) || now - g_kcFiredAt >= KC_CLICK_OUT || landed && now - landed >= KC_LAND_GAP)
        return g_kcFiredAt = 0, false;
    return true;
}
// a left button-up through the game's window: ours (our mark) -> the game has our click
static void KeyCastLanded() {
    if (g_kcFiredAt && !g_kcLandedAt && g_msgExtra() == (LPARAM)KC_CLICK_TAG) {
        DWORD now = g_kcNow();
        g_kcLandedAt = now ? now : 1;
    }
}
// the click at the cursor, Shift kept for a queued order: down for this key (its message's state); still
// down -> kept, up by now (sent with the key) -> pressed around the click; rightUp: let go already
static void KeyCastClick(WPARAM vk, bool rightUp) {
    g_kcLandedAt = 0, g_kcFiredAt = g_kcNow(), g_kcFiredVk = (LONG)vk, g_kcAimVk = (LONG)vk;
    if (!g_kcFiredAt)
        g_kcFiredAt = 1;
    g_kcLastClick = g_kcFiredAt;
    bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    g_click((!shift ? 0 : (GetAsyncKeyState(VK_SHIFT) & 0x8000) ? 1 : 3) | (rightUp ? 4 : 0));
    g_shared->qkClicked++;
}
// A sub menu on the card (a skill that opens one: the Paladin's): its buttons sit where the card's own
// were, so the card's keys would press the wrong ones (the user, 2026-11-01: R pressed the sub menu's
// Cancel, slot 11). WFE has a key set for it ("SA" keybinds, table 0x10143324) and uses it when
// (0x100675cf..0x10067619) the card's list at +0x1b4 (a TSList: +0x1bc its first node, ~ a tag when
// empty; set up by the card's ctor +3d158d) holds a node whose +8 isn't 0; the same check here.
static const DWORD CARD_MENUS = 0x1bc;
static bool SubMenuOpen(BYTE *ui) {
    BYTE *card = *(BYTE **)(ui + 0x3c8);
    DWORD n = card ? *(DWORD *)(card + CARD_MENUS) : 0;
    return n - 0x10000 <= 0x7ffeffff && *(DWORD *)(n + 8);
}
// Quickcast keys passed on to the game (not pressed by us), by why: every 10 s, if any, one log line (FollowKeyCast).
// A user's report, 2026-12-03: for a while neither moving nor skills worked, and nothing in the log said why.
enum { KP_MODS, KP_CHAT, KP_BAR, KP_BUSY, KP_DIALOG, KP_EMPTY, KP_NOT_BUTTON, KP_COOLING, KP_HIDDEN, KP_N };
static volatile LONG g_kcPass[KP_N];
static bool KcPass(int why) { InterlockedIncrement(&g_kcPass[why]); return false; }
static void KcPassLog(DWORD now) {
    static DWORD at;
    if (now - at < 10000)
        return;
    at = now;
    static const char *NAMES[KP_N] = { "Ctrl / Alt held", "the chat open", "the top menu bar hidden", "the game UI busy [ui+0x258]",
        "a map's dialog up", "an empty slot", "not a game button", "cooling down", "under a reticle's card" };
    char line[400];
    int n = 0, total = 0;
    for (int i = 0; i < KP_N; i++) {
        LONG c = InterlockedExchange(&g_kcPass[i], 0);
        if (c && n >= 0 && n < (int)sizeof(line) - 60)
            n += sprintf_s(line + n, sizeof(line) - n, "%s%s %ld", n ? ", " : "", NAMES[i], c), total += c;
    }
    static int logs;
    if (total && logs++ < 200)
        Log("quickcast keys: %d passed on to the game in 10 s (not pressed by us): %s", total, line);
}
// Your selection, followed (the display pass, on the game thread): when its active unit stops being one of yours, and
// when it is again, with how long since our last click went out (a click of ours that missed the reticle lands as a
// plain click and selects what's under the cursor: an ally's card then takes your keys, and right-clicks order nothing)
static void SelectionWatch() {
    static int was = -1;            // 1 yours, 0 not (another's unit, or nothing), -1 not in a game
    static DWORD since;
    static int logs;
    int now = -1, owner = -1;
    BYTE *u = nullptr;
    __try {
        BYTE *state;
        int local = GameUi() ? LocalPlayer(&state) : -1;
        if (local >= 0) {
            BYTE *player = *(BYTE **)(state + 0x58 + 4 * local), *sel = player ? *(BYTE **)(player + SEL_PLAYER_SELECTION) : nullptr;
            u = sel ? *(BYTE **)(sel + SEL_ACTIVE) : nullptr;
            owner = u && IsUnit(u) ? *(int *)(u + UNIT_OWNER) : -1;
            now = owner == local ? 1 : 0;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        now = -1;
    }
    if (now == was)
        return;
    DWORD t = g_kcNow();
    if (was == 1 && now == 0 && logs < 40) {
        logs++;
        DWORD fired = g_kcLastClick;
        char ago[48] = "none out yet";
        if (fired)
            sprintf_s(ago, "went out %lu ms before", t - fired);
        Log("selection: your unit is no longer selected (now %s %p, owner %d); our last click %s", u ? "unit" : "nothing", u, owner, ago);
    } else if (was == 0 && now == 1 && logs < 40) {
        logs++;
        Log("selection: one of yours selected again after %.1f s", (t - since) / 1000.0);
    }
    was = now, since = t;
}
static bool KeyCast(WPARAM vk) {
    Shared *s = g_shared;
    if (!vk || vk > 0xff || !g_getUi || s->qkState != 1)
        return false;
    bool any = false;
    for (int i = 0; i < 18 && !any; i++)
        any = s->qkVk[i] == vk || i < 12 && s->qkSubVk[i] == vk;
    if (!any)
        return false;                   // not a quickcast key: the game's
    if ((GetKeyState(VK_CONTROL) & 0x8000) || (GetKeyState(VK_MENU) & 0x8000))
        return KcPass(KP_MODS);         // Ctrl / Alt with it: the game's
    static int logs;
    __try {
        BYTE *ui = (BYTE *)GameUi();
        if (!ui)
            return false;
        BYTE *a = *(BYTE **)(ui + UI_CHAT_STATE), *b = *(BYTE **)(ui + UI_UPPER_BAR);
        if (a && *(DWORD *)(a + 0x1dc))
            return KcPass(KP_CHAT);
        if (b && !*(DWORD *)(b + 0x164))
            return KcPass(KP_BAR);
        if (*(DWORD *)(ui + UI_BUSY))
            return KcPass(KP_BUSY);
        if (DialogUp(ui))
            return KcPass(KP_DIALOG);   // (a map's dialog up: its buttons' keys, Q Prev / E Next on TWRPG's teleport)
        // the card's slots from the sub menu's keys while one is open, the inventory's always from qkVk
        // (sub menu keys off, none set: the card's keys always, as before layout 45)
        bool anySub = false;
        for (int i = 0; i < 12 && !anySub; i++)
            anySub = s->qkSubVk[i] != 0;
        bool sub = anySub && SubMenuOpen(ui);
        const BYTE *card = sub ? s->qkSubVk : s->qkVk;
        int slot = -1;
        for (int i = 0; i < 18 && slot < 0; i++)
            if ((i < 12 ? card[i] : s->qkVk[i]) == vk)
                slot = i;
        s->qkSubSeen += sub;
        // what the card's menu list holds each time the check turns (the user, 2026-11-01: sub menus
        // worked, the card's own keys stopped quickcasting: is it set outside sub menus too?)
        static int subWas = -1, turns, subLogs;
        bool turned = anySub && (int)sub != subWas && turns < 40;
        if (turned || sub && subLogs < 20) {
            turns += turned, subLogs += sub, subWas = sub;
            DWORD n = *(DWORD *)(*(BYTE **)(ui + 0x3c8) + CARD_MENUS);
            DWORD w[6] = {};
            if (n - 0x10000 <= 0x7ffeffff)
                memcpy(w, (void *)n, sizeof w);
            // slot 11: the sub menu's Cancel in one, an ability (R) on TWRPG's own card
            BYTE *b11 = CardSlot(ui, 11), *d11 = b11 ? *(BYTE **)(b11 + BTN_DATA) : nullptr, *a11 = d11 ? *(BYTE **)(d11 + DATA_ABILITY) : nullptr;
            Log("quickcast keys: key %02X: %s (the card's +0x%lX node %08lX: %08lX %08lX [+8] %08lX %08lX %08lX %08lX; slot 11 %s '%s') -> %s",
                (DWORD)vk, sub ? "a sub menu open, its keys" : "the card's own keys", CARD_MENUS, n, w[0], w[1], w[2], w[3], w[4], w[5],
                !d11 ? "empty" : a11 ? "ability" : "a button, no ability", a11 ? IdText(*(DWORD *)(a11 + 0x34)).s : "",
                slot < 0 ? "the game's" : slot < 12 ? "a card slot" : "an item");
        }
        if (slot < 0)
            return false;
        BYTE *btn = slot < 12 ? CardSlot(ui, slot) : ItemButton(ui, slot - 12);
        bool there = btn && *(DWORD *)(btn + BTN_DATA), aiming = Aiming(ui);
        if (slot < 12 && !aiming)
            g_kcHad[slot] = there;
        if (!aiming)
            g_kcAimVk = 0;
        // a reticle up: the card shows only Cancel; the slot had something before it: cancel it, then this key
        bool hidden = !there && aiming && slot < 12 && g_kcHad[slot];
        if (!there && !hidden)
            return KcPass(KP_EMPTY);    // an empty slot: the game's
        DWORD vt = hidden ? 0 : *(DWORD *)btn;
        BYTE *fn = !hidden && InImage(vt, g_imageSize) && !PageIs((void *)vt, EXEC) ? *(BYTE **)(vt + BTN_CLICK) : nullptr;
        // the game's click, or ours from Allies' abilities (CCommandButton's entry +0x6c while it's on: it
        // passes your units' clicks on to the game's +0x13d7f0); the first in-game try refused it (2026-10-29)
        if (!hidden && (!fn || (!IsGameCode(fn) && fn != (BYTE *)AllyClickHook))) {
            if (logs++ < 3)
                Log("quickcast keys: slot %d's button %p isn't a game button (vtable %08lX): the game's key", slot, btn, vt);
            return KcPass(KP_NOT_BUTTON);
        }
        float left = 0, total = 0;
        if (!hidden && (ButtonCooldown(btn, &left, &total) & CD_COOLING))
            return KcPass(KP_COOLING);  // cooling down: not pressed (as WFE), the game says so
        // its own reticle still up, our click missed (the game had it, or 250 ms): click again at once, as WFE
        // (0x100678b4: a reticle up before the key -> its fire), no Esc and no wait
        if (aiming && (LONG)vk == g_kcAimVk && !ClickOut(ui)) {
            KeyCastClick(vk, false);
            static int again;
            if (again++ < 5)
                Log("quickcast keys: key %02X with its own reticle still up (our click missed): clicked again", (DWORD)vk);
            return true;
        }
        if (aiming && !ClickOut(ui) && g_oldProc && g_gameWnd) {
            DWORD now = g_kcNow();
            g_kcAimVk = 0;                  // (cancelled: another key's now)
            if (!g_kcHeldVk || g_kcHeldVk != (LONG)vk)
                g_kcHeldVk = (LONG)vk, g_kcHeldAt = now;
            if (!g_kcCancelAt || now - g_kcCancelAt >= KC_CANCEL_GAP) {
                g_kcCancelAt = now ? now : 1;
                auto call = g_wide ? CallWindowProcW : CallWindowProcA;
                call(g_oldProc, g_gameWnd, WM_KEYDOWN, VK_ESCAPE, 0x00010001);
                call(g_oldProc, g_gameWnd, WM_KEYUP, VK_ESCAPE, 0xC0010001);
                static int cancels;
                if (cancels++ < 3)
                    Log("quickcast keys: key %02X with a reticle already up: cancelled it (Esc), the key's ability once it's gone%s", (DWORD)vk,
                        hidden ? " (its slot hidden under the reticle's card)" : "");
            }
            return true;
        }
        if (ClickOut(ui)) {
            if ((LONG)vk != g_kcFiredVk)
                g_kcHeldVk = (LONG)vk, g_kcHeldAt = g_kcNow();    // another key: once the target mode ends
            static int drops;
            if (drops++ < 3)
                Log("quickcast keys: key %02X while our click is out (the target mode still up): %s", (DWORD)vk,
                    (LONG)vk == g_kcFiredVk ? "dropped, the cast is on its way" : "held back until it ends");
            return true;
        }
        if (hidden)
            return KcPass(KP_HIDDEN);   // (no button to press: the game's)
        // the right button down (a right-click attack spammed with the keys): let go first, as WFE before its
        // press (0x10067938); the click then needn't again
        bool rightUp = (GetKeyState(VK_RBUTTON) & 0x8000) != 0;
        if (rightUp)
            g_rightUp();
        DWORD flags = *(DWORD *)(btn + BTN_FLAGS);
        *(DWORD *)(btn + BTN_FLAGS) = flags | 2;
        ((ClickFn)fn)(btn, 0, 1);
        *(DWORD *)(btn + BTN_FLAGS) = flags;
        s->qkPressed++;
        bool aim = Aiming(ui);
        if (aim)
            KeyCastClick(vk, rightUp);
        static int told;
        if (told++ < 3)
            Log("quickcast keys: key %02X pressed slot %d's button %p (vtable +%06lX)%s", (DWORD)vk, slot, btn, vt - (DWORD)g_base,
                aim ? ": the game wants a target, clicked" : ": no target wanted (an instant spell, an item, or the game refused)");
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        s->qkState = 3;
        Log("quickcast keys: pressing a button faulted: off (the key goes to the game, quickcast as before)");
        return false;
    }
}
// on the game thread (g_kcMsg): a key held back while our click was out, now that it's read
static void KeyCastHeld() {
    LONG vk = InterlockedExchange(&g_kcHeldVk, 0);
    g_kcCancelAt = 0;
    if (vk && g_kcNow() - g_kcHeldAt <= KC_HOLD_MAX && g_shared->qkOn)
        KeyCast((WPARAM)vk);
}
// the worker's part: the window ours while the companion wants the keys; a held-back key posted
// to the game thread once the target mode it waited for has ended (t: this round's Targeting())
static void FollowKeyCast(int t) {
    KcPassLog(g_kcNow());
    if (g_kcHeldVk && g_gameWnd && g_kcMsg) {
        DWORD now = g_kcNow();
        if (now - g_kcHeldAt > KC_HOLD_MAX)
            g_kcHeldVk = 0, g_kcCancelAt = 0;
        else if (t != 1 || !g_kcCancelAt && (now - g_kcFiredAt >= KC_CLICK_OUT || g_kcLandedAt && now - g_kcLandedAt >= KC_LAND_GAP))
            PostMessageA(g_gameWnd, g_kcMsg, 0, 0);     // (after our Esc: once the target mode is gone)
    }
    if (t != 1)
        g_kcAimVk = 0;                  // no reticle up: none of ours
    Shared *s = g_shared;
    if (s->qkState == 3 || !g_getUi)
        return;
    if (s->qkOn && s->qkState != 1) {
        if (!Subclass()) {
            s->qkState = 3;
            Log("quickcast keys: the game window couldn't be subclassed: off");
            return;
        }
        s->qkState = 1;
        int n = 0, ns = 0;
        for (int i = 0; i < 18; i++)
            n += s->qkVk[i] != 0, ns += i < 12 && s->qkSubVk[i] != 0;
        Log("quickcast keys: on (%d slots, %d in sub menus: their buttons pressed as the key comes, as WFE)", n, ns);
    } else if (!s->qkOn && s->qkState == 1) {
        s->qkState = 0;
        static int offs;
        if (offs++ < 5)
            Log("quickcast keys: off");
    }
}

// the worker's part: whether the game's chat box is open (the check WFE and KeyCast make), for the companion: its
// own count (Enter, Esc, a click) drifted, and a click counted as chat closed, so remaps typed in the chat (the
// user's report, 2026-11-01: 5, remapped to an item, typed 1 with the chat open)
static void FollowChat() {
    DWORD st = 0, dl = 0, frame = 0;
    if (g_getUi)
        __try {
            BYTE *ui = (BYTE *)GameUi(), *a = ui ? *(BYTE **)(ui + UI_CHAT_STATE) : nullptr;
            st = !ui ? 0 : a && *(DWORD *)(a + 0x1dc) ? 2 : 1;
            dl = !ui ? 0 : DialogUp(ui) ? 2 : 1;
            frame = ui ? *(DWORD *)(ui + UI_DIALOG) : 0;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            st = 0, dl = 0;
        }
    static DWORD was, dlWas;
    static int logs, dlLogs;
    if (st != was && logs < 40)
        logs++, Log("chat: %s (the game's)", st == 2 ? "open" : st == 1 ? "closed" : "no game UI");
    if (dl != dlWas && dlLogs < 40)
        dlLogs++, Log("dialog: %s (frame %08lX)", dl == 2 ? "a map's dialog shown: remaps stand aside" : dl == 1 ? "none" : "no game UI", frame);
    was = st, g_shared->chatState = st;
    dlWas = dl, g_shared->dialogState = dl;
}

// -- the loop ----------------------------------------------------------------------
// A quickcast request is answered once: clicked when the game waits for a
// target (and is in front), or given up at its deadline. Between requests the
// targeting flag is refreshed now and then for the companion's status.
// -- unloading (a newer module replaces this one) ---------------------------------------
// The companion asks (unload = 1) and stops writing. Every switch goes off here,
// so the passes take their frames and changes away (2 s), then the game thread
// gives back what's left (vtable entries, rewritten calls, code bytes, the
// window) and the worker waits a second more, so no game call can still be in
// our code. Then it retires: the module stays mapped (nothing of ours left
// running), its shared memory and names go so the new copy can make its own.
// Not FreeLibrary: the game may keep a pointer into our data (the names our
// frames were allocated under), and the first live swap crashed the game
// right after freeing. If someone subclassed the window after us, ours
// can't be taken out: the module stays (status 5).
static volatile LONG g_finalDone;   // 1 given back, 2 can't unload
static bool g_unloadNow;            // Worker retires the module when Run returns
static Shared g_retired;            // what g_shared points at once retired (nothing reads it)

// another module's shared memory, and that module is running (its heartbeat moves): not ours to take
static bool LiveModuleThere(const Shared *s) {
    if (s->magic != 'TWC1' || (s->status != 1 && s->status != 2 && s->status != 5))
        return false;
    if (s->status != 1)
        return true;                    // idle on another build / staying: alive, but no heartbeat
    return GetTickCount() - s->heartbeat < 1000;    // the worker writes it every 30-50 ms (no waiting here: the loader lock)
}

static void SwitchesOff() {
    Shared *s = g_shared;
    s->hbOn = s->hcOn = s->wsOn = s->fpsOn = s->latOn = s->uiHide = s->itOn = s->hnOn = s->mbOn = s->prOn = s->tmWant = s->scHeld = s->ulOn = s->ttOn = s->fmOn = s->csOn = s->alOn = s->pingOn = s->hrWant = 0;
    s->bbScale = 0, s->blOn = 0, s->utOn = 0, s->dmOn = 0, s->bbUp = 0, s->csrOn = 0, s->icOn = 0, s->mhOn = 0;
    SecureZeroMemory(s->blPassword, sizeof(s->blPassword));
    s->qcUntil = 0;
    s->qkOn = 0, s->qkState = s->qkState == 3 ? 3 : 0;
}
static void RestoreAll() {
    SwapTargetEnter(false);
    if (g_portraitSlot)
        SwapPortrait(false);
    SwapTooltips(false);
    SwapUnitTip(false);
    SwapUnitDamage(false);
    SwapTimerEvent(false);
    if (g_bcHooked)
        BossCastSites(false);
    PvOff();
    if (g_mtHooked)
        MapTextSites(false);
    TimerStartWatch(false);
    FastMenuHook(false);
    if (g_prSites && g_portraitHooked)
        PointSites(false);
    if (g_wsApplied)
        PointProjection(false), g_wsApplied = false;
    SwapBarExtras(false), SwapBarUpdate(false), FpsPatch(false, true), LatencyRestore(true), CountdownRestore(true), AlliesHook(false);
    if (g_vsHooked)
        g_vsOff = 0, VsSites(false);    // (the device keeps vsync off till its next reset)
}
// on the game thread: the last of it, and the window back
static void FinalPass() {
    RestoreAll();
    Unsubclass();
    InterlockedExchange(&g_finalDone, g_oldProc ? 2 : 1);  // still in the window's chain: can't go
}

// true when Run should end (unloading)
static bool UnloadStep(DWORD now) {
    static DWORD askedAt, finalAt;
    static bool asked, posted;
    if (g_shared->unload != 1 && !asked)
        return false;
    if (!asked) {
        asked = true, askedAt = now;
        g_shared->status = 4;
        Log("unloading: a newer module replaces this one; turning everything off");
    }
    SwitchesOff();
    if (now - askedAt < 2000)
        return false;
    if (!posted) {
        posted = true, finalAt = now;
        if (g_oldProc && g_gameWnd)
            PostMessageA(g_gameWnd, g_finalMsg, 0, 0);
        else
            RestoreAll(), InterlockedExchange(&g_finalDone, 1);     // never subclassed: nothing runs on the game thread
    }
    LONG done = g_finalDone;
    if (!done && now - finalAt < 5000)
        return false;
    if (done != 1) {
        // the module stays, and keeps working: status 1 again (it said 5 before, and the companion's
        // quickcast only uses a module at 1, so quickcast went quiet until the game was restarted;
        // the switches come back with the companion's next pushes). unload 2: not asked again
        g_shared->unload = 2;
        g_shared->status = 1;
        Log(done == 2 ? "unloading: the game window was subclassed after us: this module stays and carries on (restart the game for the new one)"
                      : "unloading: the game thread didn't answer: this module stays and carries on");
        if (done == 0)
            InterlockedExchange(&g_finalDone, 0);
        asked = posted = false;
        return false;
    }
    Sleep(1000);                    // any game call still in our code returns
    Log("unloading: everything given back");
    asked = posted = false;
    g_unloadNow = true;
    return true;
}

// quickcast's state (Targeting's g_qcSt) into qcState, and a log line when it
// changes: at most one a second; changes too brief for a line of their own are
// counted into the next one
static void QcStateLog(DWORD now) {
    static const char *const TEXT[] = {
        "waiting: no game UI (not in a game)",
        "ready: the game UI checks out",
        "waiting: the game UI's getter gives something that isn't the game UI (a game ending or starting)",
        "waiting: reading the game UI faulted",
        "off: the address check failed",
    };
    static DWORD logged = 0xFFFFFFFF, at, seen = 0xFFFFFFFF;
    static int brief;
    DWORD st = g_qcSt;
    g_shared->qcState = st;
    if (st != seen) {
        if (seen != 0xFFFFFFFF && seen != logged)
            brief++;                    // left before it got a line
        seen = st;
    }
    if (st == logged || (logged != 0xFFFFFFFF && now - at < 1000))
        return;
    if (brief)
        Log("quickcast: %s (%d brief changes since the last line)", TEXT[st < 5 ? st : 0], brief);
    else
        Log("quickcast: %s", TEXT[st < 5 ? st : 0]);
    logged = st, at = now, brief = 0;
}
// a request answered (result: 1 clicked, 2 no target, 3 not in front; cancelled:
// the companion called it off): the counts in Shared, and a summary line every 25
static void QcCount(DWORD result, bool cancelled, DWORD ms) {
    static DWORD clickMs[25];
    static int n, clicks, none, front, off;
    Shared *s = g_shared;
    s->qcAsked++;
    if (result == 1)
        s->qcClicked++, clickMs[clicks++ % 25] = ms;
    else if (cancelled)
        s->qcCancelled++, off++;
    else if (result == 3)
        s->qcNotFront++, front++;
    else
        s->qcNoTarget++, none++;
    if (++n < 25)
        return;
    char med[64] = "";
    if (clicks) {
        int k = clicks < 25 ? clicks : 25;
        DWORD v[25];
        memcpy(v, clickMs, k * sizeof(DWORD));
        for (int i = 1; i < k; i++)
            for (int j = i; j > 0 && v[j - 1] > v[j]; j--) {
                DWORD x = v[j]; v[j] = v[j - 1]; v[j - 1] = x;
            }
        sprintf_s(med, " (median %lu ms, slowest %lu)", v[k / 2], v[k - 1]);
    }
    Log("quickcast: the last 25 requests (%lu in all): %d clicked%s, %d no target in time, %d not in front, %d called off; now %s",
        s->qcAsked, clicks, med, none, front, off, s->qcState == 1 ? "ready" : "waiting");
    n = clicks = none = front = off = 0;
}

// the worker's answer to an open request seq (t: this round's Targeting()); handled: the
// last one it's done with. A request the target mode's hook already clicked is left alone
static void ServeQuickcast(LONG seq, int t, DWORD now, LONG &handled) {
    static int clicks;
    if (g_qcSeenSeq != seq)
        g_qcSeenSeq = seq, g_qcSeenAt = now;
    DWORD askedAt = g_qcSeenAt;
    if (g_shared->qcDone == seq || g_qcClaim == seq) {
        handled = seq;              // answered on the game thread (or being answered)
        return;
    }
    DWORD result = 0;
    if (t == 1 && g_gameInFront() && SelfHeld() && g_shared->scState == 1)
        result = 1;                     // self-cast takes this aim: no click at the cursor
    else if (t == 1 && g_gameInFront())
        result = 1;
    else if (!g_shared->qcUntil || (LONG)(now - g_shared->qcUntil) >= 0)
        result = t == 1 ? 3 : 2;
    if (!result)
        return;
    if (!ClaimRequest(seq)) {
        handled = seq;
        return;
    }
    if (result == 1 && !(SelfHeld() && g_shared->scState == 1)) {
        g_click(g_shared->qcFlags);
        if (clicks++ < 3)
            Log("quickcast: clicked %lu ms after the request", now - askedAt);
    }
    Answer(seq, result, now - askedAt);
    handled = seq;
}

static void Run() {
    LONG handled = g_shared->qcDone;     // not qcSeq: a request made while probing (probe already 1) is answered too
    g_qcClaim = handled;
    bool fast = false;
    DWORD timersAt = 0;
    while (!g_stop) {
        DWORD now = GetTickCount();
        g_shared->heartbeat = now;
        if (UnloadStep(now))
            break;
        if (!g_getUi) {
            if (fast)
                timeEndPeriod(1), fast = false;
            g_qcSt = 4, QcStateLog(now);
            Sleep(50);
            continue;
        }
        LONG seq = g_shared->qcSeq;
        bool asked = seq != handled;
        if (asked && !fast) {
            timeBeginPeriod(1);         // 1 ms sleeps while a request is open
            fast = true;
        }
        int t = Targeting();
        g_shared->targeting = t == 1;
        QcStateLog(now);
        if (g_shared->scState != 3)
            g_shared->scState = g_shared->scHeld ? 1 : 0;
        WatchSelfCast(t);
        if (g_shared->tmWant && !g_itReading && now - timersAt >= 100) {
            timersAt = now;                     // 10 a second is plenty for whole seconds
            QueueTimers();                      // (drawn in the game: TimerFramesPass reads them)
        }
        QueueBars();
        FollowColours();
        FollowPortrait();
        FollowTooltips();
        FollowUnitTip();
        FollowDamage(GetTickCount());           // (not t: that's Targeting()'s, which kept the names from being read again)
        FollowTargetMode();
        FollowKeyCast(t);
        FollowChat();
        QueueDisplay();
        QueueFrames();
        QueueSweeps();
        LONG cseq = g_shared->cmdSeq;
        if (cseq != g_shared->cmdDone)
            ServeCommand(cseq);
        if (asked)
            ServeQuickcast(seq, t, now, handled);
        if (g_kcHeldVk && !fast) {
            timeBeginPeriod(1);         // a quickcast key waits for the target mode to end: look every 1 ms
            fast = true;
        }
        if (fast && seq == handled && !g_kcHeldVk) {
            timeEndPeriod(1);
            fast = false;
        }
        if (fast)
            Sleep(1);
        else
            WaitForSingleObject(g_wake, g_swAny ? 10 : 30);    // a sweep showing: redrawn about every frame (QueueSweeps)
    }
    if (fast)
        timeEndPeriod(1);
}

static DWORD WINAPI Worker(void *) {
    DWORD build = GameBuild();
    g_shared->build = build;
    if (build != BUILD_128F) {
        g_shared->status = 2;
        Log("game build %lu is not 1.28f (7680): staying idle", build);
        return 0;
    }
    g_shared->status = 1;
    Log("1.28f found: probing");
    char why[sizeof(g_shared->probeText)];
    bool ok = Probe(why, sizeof(why));
    strcpy_s(g_shared->probeText, why);
    g_shared->probe = ok ? 1 : 2;
    Log(ok ? "probe passed: quickcast can run" : "probe failed: %s. Staying idle", why);
    if (ok)
        g_getUi = (GetUiFn)(g_base + RVA_GET_UI);
    Run();
    if (g_unloadNow) {
        // Retired, not freed: the game may still hold pointers into this
        // module's data (e.g. the names given to Storm with our frames), so
        // the code and data stay mapped; only the names go, for the new one
        Log("unloading: retired (stays mapped, idle); the shared memory is the next module's");
        g_shared->status = 3;
        Shared *sh = g_shared;
        g_shared = &g_retired;
        UnmapViewOfFile(sh);
        if (g_map)
            CloseHandle(g_map), g_map = nullptr;
        if (g_wake)
            CloseHandle(g_wake), g_wake = nullptr;
    }
    return 0;
}

// A *_s call given too small a buffer (a sprintf_s's text longer than its buffer) calls the CRT's invalid-parameter
// handler, whose default ends the process: here the game's (a security check, 2026-10-31: the pings' text, 128
// characters, from a unit's and an ability's names that can add up to more). Ours just returns: the call gives -1 and
// an empty string, the game goes on. The CRT is the module's own (/MT): the game's isn't touched.
static volatile LONG g_badParams;
static void __cdecl NoAbort(const wchar_t *, const wchar_t *, const wchar_t *, unsigned, uintptr_t) { InterlockedIncrement(&g_badParams); }
static void NoAbortOnOverflow() { _set_invalid_parameter_handler(NoAbort); }

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = inst;
        NoAbortOnOverflow();
        DisableThreadLibraryCalls(inst);
        GetModuleFileNameA(inst, g_logPath, MAX_PATH);
        char *slash = strrchr(g_logPath, '\\');
        strcpy_s(slash ? slash + 1 : g_logPath, MAX_PATH - (slash ? slash + 1 - g_logPath : 0), "twc-game.log");
        char name[64];
        sprintf_s(name, "Local\\TWC_Game_%lu", GetCurrentProcessId());
        g_map = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Shared), name);
        if (!g_map)
            return FALSE;
        bool existed = GetLastError() == ERROR_ALREADY_EXISTS;
        g_shared = (Shared *)MapViewOfFile(g_map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared));
        if (!g_shared)
            return FALSE;
        // Loaded again into a game whose module is alive (injected a second time): two modules in one
        // game answered the same quickcast requests, and this one's start wiped the other's shared
        // memory, so quickcast stopped (WFE does the same when injected twice). This copy stays idle
        // and leaves the live one alone. A module that's unloading or gone (status 3 / 4, a stale
        // heartbeat) doesn't count: the companion's view can keep its memory after it went.
        if (existed && LiveModuleThere(g_shared)) {
            Log("---- twc-game.dll loaded again into pid %lu, but the module there is alive (status %lu): this copy stays idle",
                GetCurrentProcessId(), g_shared->status);
            UnmapViewOfFile(g_shared), g_shared = &g_retired;
            CloseHandle(g_map), g_map = nullptr;
            return TRUE;
        }
        ZeroMemory(g_shared, sizeof(Shared));
        g_shared->magic = 'TWC1';
        g_shared->layout = 55;
        g_shared->stamp = ((IMAGE_NT_HEADERS *)((BYTE *)inst + ((IMAGE_DOS_HEADER *)inst)->e_lfanew))->FileHeader.TimeDateStamp;
        sprintf_s(name, "Local\\TWC_GameQc_%lu", GetCurrentProcessId());
        g_wake = CreateEventA(nullptr, FALSE, FALSE, name);
        Log("---- twc-game.dll loaded into pid %lu (built %s %s)", GetCurrentProcessId(), __DATE__, __TIME__);
        HANDLE t = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
        if (t)
            CloseHandle(t);
    } else if (reason == DLL_PROCESS_DETACH) {
        g_stop = 1;
        if (!reserved)
            Unsubclass(), g_portraitSlot && SwapPortrait(false), g_prSites && g_portraitHooked && PointSites(false), g_wsApplied && PointProjection(false), SwapBarExtras(false), SwapBarUpdate(false), FpsPatch(false, true), LatencyRestore(true), CountdownRestore(true), AlliesHook(false), g_mtHooked && MapTextSites(false), g_vsHooked && VsSites(false);  // FreeLibrary, not the game exiting: give back the window, the bar update, the limiter, the latency getters, the allies hooks
                                                    // (the frame limit setting and widescreen need the game thread: they stay)
        if (g_shared)
            g_shared->status = 3;
        if (!reserved) {            // unloaded: free the names for the next module (the companion's view keeps it until it lets go)
            if (g_shared && g_shared != &g_retired)
                UnmapViewOfFile(g_shared), g_shared = nullptr;
            if (g_map)
                CloseHandle(g_map), g_map = nullptr;
            if (g_wake)
                CloseHandle(g_wake), g_wake = nullptr;
        }
    }
    return TRUE;
}

// -- the local part (not in git): companion\private\native\twc-private.inc, built into twc-game-local.dll
// (build.bat); the shipped twc-game.dll is built without it (TWC_PUBLIC): its hooks do nothing
#if !defined(TWC_PUBLIC) && __has_include("../private/native/twc-private.inc")
#include "../private/native/twc-private.inc"
#else
static bool PvWants() { return false; }
static bool PvTimer(HWND, WPARAM) { return false; }
static bool PvKey(WPARAM, LPARAM) { return false; }
static void PvCast(BYTE *, BYTE *) {}
static void PvUnitMade(BYTE *, DWORD) {}
static void PvUnitGone(BYTE *) {}
static void PvHit(BYTE *, BYTE *, float, DWORD, bool) {}
static void PvPass() {}
static void PvOff() {}
#endif
