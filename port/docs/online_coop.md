# Online co-op

The campaign's online co-op works again: one player hosts, the other joins over
a LAN or a virtual network (Radmin VPN, ZeroTier, Tailscale...). It is the
first game's port's approach (its `aot/docs/online_coop.md` has the background)
with this game's addresses and protocol differences.

## Playing

Online play goes one of three ways (`ao2_net_mode`, the launcher's
*Network*):

- **OpenPortroid** (default): the OpenPortroid server, **openportroid.com**.
  Anyone on the internet, no VPN, no ports to open, no roles to set: the host
  is whoever starts the game in the menu. The game goes straight between the
  PCs when the routers let it (NAT punching), else through the server.
- **LAN**: the local network or a virtual one (Radmin VPN, ZeroTier,
  Tailscale...), the host's game runs the lobby server - the rest of this
  section.
- **Steam** supports campaign co-op, Versus and Extraction. Both players sign in to Steam, select
  Steam in the launcher and start the same build. The host creates an online
  campaign lobby. In F1 > Co-op the host can open the Steam invite dialog
  or copy the seven-character account code. The partner can enter this code,
  accept the overlay invitation while the game is running, or select a room
  from the list. Refresh searches worldwide. Quick match searches public
  campaign rooms with a free slot. It runs from F1 only.
  The code identifies an account and stays the same across sessions.
  Friends-only rooms are excluded from quick match.
  This integration uses Spacewar (480) and requires the Steamworks SDK in
  steamworks/sdk at build time and steam_api64.dll beside the executable.
  Check steam.log and the invite and EA server logs if joining fails.
  Two-account gameplay and reconnects still need testing.

### Steam in Versus and Extraction

Start Versus with Steam selected in the launcher on both PCs. Use the
game's Browse or Quick Match command. Browse lists compatible public
matches with space for the group. Quick Match prioritizes fuller matches
with lower estimated latency. Create a match in the game to publish it.
Use the in-game invite command to open the Steam lobby invite dialog.
The friends command opens the Steam friends overlay. Enable the Steam
overlay for invitations and keep the game running on the receiving PC.

The native list uses Theater LLST and GLST. Steam advertises the host's
game number and public B-U attributes. The local server assigns separate
numbers to different hosts, even if both created game 1. Selecting a game
opens its Steam connection and translates game numbers in both directions.
The original game handles entry. No extra invite is issued for this path.

An accepted Steam invitation, a code or a selection in the optional F1
panel instead requests an invitation from the owner over Steam's reliable
message channel. The title receives XN_LIVE_INVITE_ACCEPTED and looks up
the host automatically. Browse remains available if this times out.
Campaign invitations require the campaign title.

The Steam lobby owner runs Theater. The guest keeps its local sign-in and
forwards Theater requests to the owner on virtual TCP 18485. The game uses
UDP 1000 for simulation. A local lobby disappearing removes its Steam room.
The host advertises the capacity and mode from CGAM and UGAM.

### Steam checks

With Steam running, use an isolated test directory with no other lobby
server on the PC. These commands create short-lived friends-only rooms.
Run the test once the game has started and steam.log shows a signed-in user.

```powershell
python tools/run.py --dir work/steam_campaign_check --ao2_net_mode=steam --ao2_coop_server --net_gamertag=SteamTest
python tools/steam_lobby_test.py work/steam_campaign_check campaign
python tools/run.py stop --dir work/steam_campaign_check

python tools/run.py --dir work/steam_mp_check --versus --ao2_net_mode=steam --ao2_coop_server --net_gamertag=SteamTest
python tools/steam_lobby_test.py work/steam_mp_check mp
python tools/run.py stop --dir work/steam_mp_check
```

These tests use simulated Theater clients and the real Steam lobby API.
A second Steam account on another machine is needed to verify overlay
invites, relayed gameplay, disconnects and reconnects.


Both players need the **same build** (`ao40recomp.exe` + `rexruntime.dll`) and
their own game files in `assets/`. Settings live in
[`settings/online.toml`](../settings/online.toml) (or the same names as
`--flags`):

| | Host | Partner |
|---|---|---|
| `ao2_coop_server` | `true` | `false` |
| `ao2_coop_host` | empty | host's IP address |
| `net_gamertag` | a name | a name |

The game signs in to the lobby server when START is pressed on the title
screen; only then does *Campaign* offer *Online Private Co-op* and *Online
Public Co-op*.

Ports: host TCP 18131, 18485, 13505 (lobby) and UDP 1000 (game); partner UDP
1000; both UDP 18491 (players list, invites). Allow the game in Windows
Firewall *for all network types*.

### Online Private Co-op (invites)

1. Host: *Campaign → Online Private Co-op* → save slot → character and
   difficulty → the lobby → **Invite Friend** (X): the **Players** window opens
   (instead of the Xbox guide) → *Invite* next to the partner.
2. Partner (in the menus): a notice "<host> invites you…" → **F6** accepts (or
   **F8** → the Players window → Accept / Decline). The game asks for a save
   slot and goes to the host's lobby by itself - the partner needs no
   `ao2_coop_host`.
3. Both: *Ready*; host: *Start Game*.

The Players window lists no strangers. It shows:

- **In your network**: everyone running the game on the LAN / VPN (UDP
  broadcast, port 18491), and anyone added by address (`ao2_friends` in
  settings/online.toml);
- **Recent partners**: the players you were in a network game with
  (`recent_players.txt` in the user folder, the last 20; recorded every 5 s
  in a game: the accepted inviter / invitee, or the only peer in a game). On
  OpenPortroid the window asks the server every 15 s which of them are online
  (`/ao2/find`) and connects to them, so they can be invited at once;
- **Find by name**: a nick (OpenPortroid) or an address.

Other OpenPortroid players are never listed. F8 opens the window at any time;
`ao2_invites = false` turns it all off. Each page starts with numbered steps
for a newcomer, in the game's own menu words.

### Online Public Co-op

1. Host: *Campaign → Online Public Co-op* → save slot → *Continue*: the lobby
   opens at once.
2. Partner: the same menu, but an **empty save slot** or **New** on a used one
   (it overwrites that slot): the game then looks for an open game of that
   chapter and enters it. *Continue* never looks for a game - it opens the
   partner's own lobby. With a save you want to keep, use Private Co-op.
3. Both: *Ready*; host: *Start Game*.

Or, from anywhere in the menus: **F8 → Open rooms** (key 2 / Tab) lists the
public lobbies - on OpenPortroid the server's (`/ao2/games`, refreshed every
4 s), on the LAN the hosts whose presence says they host one - with the
chapter and players; **Join** sends the host a `JOIN`. The host's game invites
the sender like *Invite Friend* would, and the sender takes that invite by
itself (save slot, then the host's lobby). A refusal (`JOINNO`: no game,
private, full) or no answer in 20 s shows on the room. A private lobby is
never listed: it is joined only by an invite, which goes by nick.

### Movies and cutscenes

Holding Enter for one second skips a movie for both players (the level's intro).
The game sends the skip to the partner. In-engine cinematics cannot be
skipped with a partner connected (it would desync the game).

## How it works

### EA lobby (built-in server, `src/ea_server.cpp`)

The game asks `XOnlineGetServiceInfo` (services `45410004`, `45410805`) for the
server; the SDK answers with `net_title_server_ip`, which `ao2_coop_server` /
`ao2_coop_host` set. It then logs in to FESL (TCP **18131**, plain text, no
SSL), and uses Theater (TCP 18485) to create, list and enter games. Packets
and the join flow (EGAM → EGRQ to the host → EGRS → EGEG) are the first
game's. What differs:

- FESL: `NuXBL360Login` (answered like `XBL360Login`: `lkey`, `userId`,
  `profileId`, names), `asso GetAssociations` / `AddAssociations` (empty
  lists), `acct GetTelemetryToken`, `GetLockerURL`, `NuGetEntitlements`,
  `pres SetPresenceStatus`. Without a proper login answer the host crashed on
  its own `EGRQ` (`UID=0`).
- Public games: `GLST` with `FILTER-ATTR-U-*` (chapter `Friendly`, `Mode`,
  `ChangeList`, `Private`) only from an empty slot / *New*; then `EGAM`.
- Invites: the invited game sends **`GDAT XUID=<inviter> TYPE=G`** (the first
  game sent `EGAM` with the XUID) and waits for `GDAT`, `GDET` and **one
  `PDAT` per player** (the `GDAT`'s `AP`); without the `PDAT`s it stays in the
  menu silently. The library's own LAN mode (`sub_82340460`) builds exactly
  that sequence.

The lobby server also exists on its own, `ao2_lobby_server`; it is in the
repository ArmyOfTwoOpenPortroid (`ao2/lobby/`). Both games then use
`ao2_coop_host`.

### The OpenPortroid server (repository ArmyOfTwoOpenPortroid; the game's end is `src/openportroid_net.cpp`)

The server lives in the repository ArmyOfTwoOpenPortroid, together with the
first game's server: the lobby (`ao2/lobby/`, its `ea_server.cpp` began as a
copy of this one and adds the server-only parts: names, relay, statistics),
the relay and the names (`common/`), and deploy, systemd units, nginx and the
statistics. A change to the lobby protocol goes into both copies of
`ea_server.cpp`. `server/deploy.sh` builds the server with g++ on the VPS and
runs it as `ao2-lobby` with `--tunnel-port 18100 --udp-port 18500`. Only
HTTP(S) and one UDP port reach it.

The lobby (TCP) through nginx (ArmyOfTwoOpenPortroid `server/nginx/site.conf.in`):

- The game listens on its own loopback address (127.0.0.1, or `net_bind_ip`)
  at the three lobby ports and sets `net_title_server_ip` to it. Each
  connection becomes an HTTP request to `http://openportroid.com/ao2/<fesl |
  theater | messenger>` with `Upgrade: ao2-tunnel`, this game's key
  (`X-AO2-Key`) and its loopback address (`X-AO2-Local`); nginx passes it to
  127.0.0.1:18100 with the player's address (`X-Real-IP`); the server answers
  101 and from then on both sides carry the lobby's own bytes. The server
  gives the player's loopback address as the Theater / Messenger address.
- GAMEQ (the game a player hosts, for its invites) is a plain
  `GET /ao2/gameq?name=`.
- The open rooms: `GET /ao2/games`, one line per public, not full CAMPAIGN
  game: `name<TAB>chapter<TAB>players<TAB>max<TAB>difficulty<TAB>address`
  (chapter: `B-U-Friendly`, e.g. `01_02`; address: the host's virtual address,
  which the `JOIN` goes to). The game sets `B-U-Private` to `true` / `false`,
  not 1 / 0 - the server reads both.
- The player is shown to the others at its virtual address (below) when its
  key signed in, else at its real one (the game traffic then goes straight
  and needs an open UDP 1000 on the host).

The game traffic (UDP) on a virtual LAN (`openportroid.h`, the first game's
Steam play has the same design):

- Every game signs in to the server's UDP port with a random key and gets a
  virtual address in 127.128.0.0/10. For each player it knows (introduced by
  the server, or whose packets arrive) the bridge binds that player's address
  on UDP 1000 and the presence port; what the game sends there goes to that
  player, and arrives from a socket bound to the sender's address.
- When the lobby pairs two players (EGRQ) the server introduces them: both
  get the other's public and LAN ends and punch at all of them for 10 s; the
  first that answers is the straight way, kept with a punch every 3 s. Until
  then, and when the straight way is silent for 10 s, everything goes through
  the server (relayed with the sender's own address, at most 256 KB/s a
  player). `ao2_openportroid_direct = false` turns punching off.
- Invites: the presence service announces itself to the known players too,
  and an invite introduces the invited player first.
- `openportroid.log` has the sign-in and every peer's way.

Player names (ArmyOfTwoOpenPortroid `common/nick_registry.cpp`, `nicks.tsv` in the server's folder):
a name (1-15 of `A-Z a-z 0-9 _ -`, without case) belongs to the first key
that claims it; unused for 180 days it is free again. The key is the account,
no password: the launcher makes it once (`op_key`, copy / paste on the Network
page) and passes it as `ao2_openportroid_key`; it claims the name on Play.
`/ao2/nick?name=` and `/ao2/claim?name=` (with `X-AO2-Key`) answer `free`,
`yours`, `taken` or `invalid`; `/ao2/find?name=` answers `online <virtual
ip>`, `offline` or `unknown` (the players window's "by name or address"
field). A player who signs in to the lobby with another key's name is shown
as `Guest-xxxx`.

Custom masks: the server stores none. The game shows a partner's custom mask
and asks its locker (`mask_locker.cpp`) for the partner's persona; the locker
asks the partner's game through the presence service (`MLISTQ` / `MLIST`, then
`MGETQ` / `MDAT` in 900-byte chunks), which goes straight or through the relay
like any game packet. The site only hosts the mask editor (`/masks/`,
ArmyOfTwoOpenPortroid `ao2/www/masks/`, without the game's mesh). Writing into the game folder needs
HTTPS, which the site has (Let's Encrypt); the game's tunnel stays on plain
HTTP.

Statistics: ArmyOfTwoOpenPortroid `ao2/stats.py`, run by `ao2-stats.timer`,
reads `/ao2/stats` (players signed in, games, accounts) and `connections.log`
(the relay's sign-ins); it is shown only in that repository's admin panel.
The launcher's status dot pings the relay with `I` (answered `i`), which is
not a sign-in.

The launcher's connection check (Network page, `launcher/src/NatCheck.cs`): one
UDP socket asks two public STUN servers (Cloudflare, Google) for its outside
address - the same port for both means NAT punching works with most partners,
a port each means a symmetric NAT (the relay carries the game) - and pings the
relay with `I` (the median of five). Through the relay the delay is about both
players' pings together; over 100 ms with a symmetric NAT the page suggests LAN
with a VPN instead.

Tested 2026-11-04 on one PC, the server on Windows (`--tunnel-port 18100
--udp-port 18500`, the game with `ao2_openportroid_server =
127.0.0.1:18100`): both signed in, private lobby, invite, the game in `01_02`
straight (punched at once) and with `ao2_openportroid_direct = false` through
the relay, ~30 packets a second each way. Not tested: two PCs, real NAT, the
server on cube behind nginx.

The server on a LAN without the OpenPortroid parts: `--public` only makes it
give its public address to players outside the LAN (it sits behind NAT and
sees only its LAN address); two players behind one NAT are given each other's
own address from the XNADDR (`PlayerIpFor`); it answers GAMEQ on the presence
port itself.

### Invites (`src/coop_invite.cpp`)

The presence service (UDP 18491, `AO2I1 <TYPE>` + `key=value` lines) and the
Players window are the first game's. This game's hooks:

- `XamShowFriendsUI` (`sub_82E85A20`; the lobby's *Invite Friend* calls this
  one) and `XamShowGameInviteUI` (`sub_82E85A70`) open the Players window
  (`perf_host.h` `OpenWindow`).
- Accepting broadcasts `XN_LIVE_INVITE_ACCEPTED`; `XInviteGetAcceptedInfo`
  (`sub_82FBC2A8`, XMsgInProcessCall 0xFC / 0x58023) is answered with the
  invite (the invitee XUID from `XUserGetSigninInfo`, `sub_82E830A0`).
- In the game: the notification handler `sub_82D54AF0` passes the info to the
  Plasma manager (`[0x837AD660]`, `sub_82C764D0`; listener `sub_82C801C8`),
  which finds the inviter's game (the `GDAT` above), then `sub_82C72CE8` →
  the front end's popup `sub_824F3D88` → `sub_824F3EA0` → the Flash screen's
  `OnJoinGameFromInvite` → `EGAM`. Outside the front end (flag `+7217` clear)
  it would relaunch itself with ` -invite=<hex XINVITE_INFO>` - not tried.

### Lockstep (`src/coop.h`)

Deterministic lockstep, as in the first game: the frame sync object
(`[0x837AD64C]`, ticked by `sub_82C8C480`) has the first game's layout + 4
(frame number `+96`, checksums `+48` / `+50`, input delay limits `+72` /
`+76`); `sub_82C8AC28` compares the checksums and reports a mismatch to
`sub_82C821D0`. Its mode (`+20`) is 1 in the menus too, so a network game is
told by the Plasma manager's roster instead (`+5904`, count at `+4`: 0 in the
menus, 1 hosting alone, 2 with the partner - `ao2::coop::InNetworkGame`).

Both peers use the Xbox viewport dimensions (1280x720) for gameplay and
camera updates. The display setting still controls the RHI viewport, the
scene projection, the HUD and the final frame. The viewport draw temporarily
exposes its local dimensions to the game. Camera and world updates reached
during a draw use the same simulation dimensions as a normal tick.

Nothing may change the simulation on one machine only. The cutscene skip
(`src/cutscene_skip.cpp`): a Bink movie is outside the simulation (who skipped
waits on a black screen for the partner), so the skip is sent to the partner
(`SKIP` packet with the lockstep frame; taken only by a game within 600
frames of it, i.e. the same game); `CANCELMATINEE` is off with a partner.

### Correcting a desync (`src/coop_resync.cpp`)

The sync tick (`sub_82C8C480`) counts the frames in a row whose checksums differ
(`+328`) and past 600 sets the Plasma manager's `+376`. Rollback does not fit:
the lockstep never guesses input, the checksums show a desync long after its
cause, and object addresses differ between the machines. So the host's state
overrides the partner's:

- The partner sends a hash of the characters and `rand()` every 60 frames (`RSD`,
  presence port). A different hash or 30 differing frames: the host picks a frame
  45 ahead (`RSS`); right before that frame's world tick it sends the state
  (`RSB`) and the partner waits there and applies it (a stall of 0-40 ms on one
  PC). Characters are matched by name, moved with `FarMoveActor`.
- Corrected: Location, Rotation, Velocity, Acceleration, DesiredRotation, Physics,
  Health of the living, their controllers' Location and Rotation, `rand()`. Not
  corrected: animation nodes, bones, rigid bodies, projectiles, doors, Kismet. A
  character on one machine only or dead on one only is left out of the hash.
- At 500 differing frames the count is set back, at most 4 times since the last
  correction. `--ao2_coop_resync=false` turns it off. `resync.log` has every step.
- In a network game random animations (`sub_828B8DE0` AnimNodeRandom,
  `sub_82DFDBA0` TCAnimRandomSequence) and the level's random scripts
  (`sub_82A8BA70` SeqVar_RandomFloat, `sub_82E0BB28` SeqAct_AkPostEvent,
  `sub_82A99558` SeqAct_RandomSwitch) take their numbers from two streams of their
  own. On the game's one stream, what they had picked while `rand()` differed stayed
  different, the next number went on another frame and `rand()` split again 1-6
  frames after every correction; copying the animation nodes over did not stop that.
  The streams go with a correction and are not in the hash. These script classes
  were seen in `01_02` (war ambience sound, VFX toggles); the hooks take them in
  every level, so a script that decides gameplay by them is not watched by checksum
  0 any more, only by what it does to the characters.
- A character moved by a correction needs a second one: the move turns the view
  (the controller's Rotation comes from `Actions.Looking` and the character's looking
  rotation), and the next correction, with nothing to move, puts it back. Checksum 1
  differs until then (225 frames). Those fields, the aiming ones too, go with a
  correction and are not in the hash: aiming follows the bones, which are not
  corrected, so it stays a little different. Their offsets are read at every level
  through the class chain (`PropertyOffset` does not find them on the native classes).
- `desync.txt` in the working folder (0 place, 1 `rand()`, 2 speed, 3 the two
  streams) or the debug menu's button (0) breaks this machine's state for a test.

Tested 2026-11-02, two instances on one PC, `01_02`, 30 steps/s, characters standing,
one run of 6345 frames with each break in turn: place moved, 2 corrections, checksum 1
the same from then on; `rand()` broken, one correction 75 frames later, `rand()` the
same to the end; speed changed, one correction; the two streams broken, none. The count
of differing frames never reached 500. `rand()` broken in `02_01` (before the last
fields were added): one correction. Not tested on the final code: a player controlling
the characters. Not tested at all: enemies (`02_01` had only the two players), two
PCs, a real desync: all of the above broke the state by hand.

### The checkpoint reload after a death (`src/coop_reload.cpp`)

The game sometimes ended right after a death: the downed player bled out, a
minute of the waiting screen, then *Игра прервана* (the partner "left") on both,
the host's `coop_debug.log` saying `GameManagerHostedGame::EndGame()`.

- Failing makes both machines reload the checkpoint on one lockstep frame X:
  a pending request (+8 set, +12 = X) that the native `sub_82DCD6C8` checks every
  tick; on X it runs `sub_82DCD508`: `LoadingCoin.bik`, the load (about a
  second), then the network sync point `sub_82C8AB48` → the barrier
  `sub_82C89F50` (object `[0x837AD654]`): each machine counts its arrivals (+4),
  sends them and waits, pumping the network, until the partner's count (Plasma
  manager +392) is the same. After +36 = 60 s of real time it sets +32 and ends
  the network game (`sub_82C56E98` → `EndGame`). Its other callers: the level
  start (`sub_829A1060`) and the engine tick (`sub_829A3C90`, no wait).
- The native does not carry out the request while the frame sync object's +320
  is set: the sync tick (`sub_82C8C480`) sets it once it has waited over 1.0 s
  for the partner's frame record (the waiting screen, `sub_82C5AB50`); only a
  later sync tick clears it.
- The race: the machine a frame ahead reaches X first and loads for a second;
  its frame record the other one still needs sits in the Plasma manager's queue
  until the barrier pumps the network, after the load. The one behind waits
  that second, sets +320, and in its world tick of X the reload is put off. The
  frame never moves on after that (the other machine sits in the barrier and
  sends nothing), the request is never carried out, the barrier runs out. On
  one PC about one death in three (the load takes as long as the threshold),
  with or without decoupling.
- Fix: in a network game the network is pumped once (`sub_82C892F0`, what the
  barrier and the sync tick's wait call) right before the load
  (`ao2_coop_reload_pump`, on): the queued record goes out and the partner
  reloads on X too. Letting a reload that +320 holds back go ahead instead kept
  the game but desynced it for good, through later reloads too: the sync tick
  that waited had returned early and the frame records stayed a frame apart.
- `coop_reload.log` has every request, the pumps and a reload held back by
  +320 (the race again); with `--ao2_coop_debug=true`, `coop_debug.log` has the
  barrier (`barrier: enter / left after N ms`), every sync point and the guest
  callers of an `EndGame` or a leave.

Tested 2026-11-08, two instances on one PC, `01_013`, decoupled at 60 steps/s:
without the fix the game ended on the 1st to 3rd death in five runs (also with
`--ao2_decouple=false`); with it 12 deaths in a row (each player in turn), every
one reloaded on both, the longest barrier wait 969 ms, no `DESYNC`.

A death on the test bench: `coop.py mission 01_013`, `autopilot.py go 01_013 --dir
work\runA` (or B) for ~25 s into the fight in the yard, `autopilot.py stop`, then the
character is shot down. The partner gets the *Игрок ранен* hint (a pause until OK,
`a` in `input.script`), the other the waiting screen; the downed one bleeds out and
both reload. "suicide" does nothing in this game, and a character put below the
level does not die (no `KillZ`).

### Rendering decoupled from the simulation (`src/decouple.cpp`)

With `ao2_decouple` the simulation targets `ao2_sim_hz` and the frames
in between only draw. Online both machines must step the same way:

- The settings travel in the presence packets (`coop_invite.cpp`, HELLO / HERE
  `sim_d` / `sim_hz` own, `eff_d` / `eff_hz` agreed; HERE every second in a
  network game). The partner takes the host's; the host turns decoupling on
  only once the partner has agreed to the same.
- Both apply them at a level start - the lockstep frame number (`+96`) goes
  from `-1` to `0` on both machines - and keep them through the level;
  decoupling is off in the lobby. (Switching when each machine heard of it
  desynced the game: the two switched ~50 ms apart, mid-lockstep.)
- The nominal step is 1 / `ao2_sim_hz` on both. When both builds advertise
  adaptive timing (`sim_timing` / `eff_timing`, version 2), each player reports
  an ordinary frame duration in milliseconds. Both clients use the same
  rolling average of the replayed time reports when it exceeds the nominal
  step (`frame_time.cpp`). A missing report or an older build uses the
  nominal step.
- While a step waits for the partner's input, the sync tick's `appSleep(0)`
  (`sub_82CEC868`, returning to `0x82C8C668`) draws the last state again.
- The viewport draw reaches a world update (`sub_82C000D8`) that takes
  `rand()` numbers: in an extra draw it set up on one machine what the
  partner's next tick did, and the game desynced on frame ~790 of `01_00`.
  Extra draws skip it.

Tested 2026-10-24, two instances on one PC, `01_00`, 120 FPS target, 60
steps/s, both players moving: 6.5 min without a mismatch.

### Debugging

`--ao2_coop_debug=true` writes `coop_debug.log`: the EA library's debug output
(sink `[0x837F713C]`, `Printf` `sub_82358228`), the accepted invite's way
through the game, Plasma manager events and **`DESYNC`** lines (checksum and
frame of every lockstep mismatch). `ea_server.log` has every lobby packet,
`invite.log` the players found and invites (and their simulation settings),
`net.log` the SDK's network calls. `--ao2_decouple_debug=true` writes
`decouple.log`: frame statistics, the settings and every `rand()` taken in an
extra draw.

The two checksum words of a frame (`DESYNC` "checksum 0 / 1"): `+48` = the
shared `rand()` the sync tick draws at its start, `+50` = what `UWorld::Tick`
(`sub_829F1D20`) XORs in at its end: for every `PlayerController` of the level
(the actor iterator, `Cast<PlayerController>` `sub_823FD610`) its words
`+240..+260`, i.e. `Actor.Location` and `Actor.Rotation` (the control
rotation); nothing while the world is paused. The next sync tick builds the
next frame's record with them (`sub_82C87D58`) and clears both.
`--ao2_coop_checksum_log=true` (`src/coop_checksum.cpp`) writes
`checksum.log`: per world tick the lockstep frame, `+50` before / after, and
every controller the hash took with its six words (and its pawn's place, not
hashed); `ok` when they account for the whole change. `python
tools\checksum_diff.py` compares `work\runA` and `work\runB` (or two given
logs) and prints the first frame, controller and word that differ.

2026-10-25, `01_01`, two instances on one PC: checksum 1 split on frame 9006
(~2:50 into the level), while both machines ran slow (40-50 steps/s) and the
one waiting for the other changed sides.

## Testing on one PC

`python tools\coop.py boot` starts two instances (`work\runA` hosting on
127.0.0.1 with the server, `work\runB` joining from 127.0.0.2) and brings both
to the main menu; `coop.py private` / `coop.py public` take them to one lobby
(the invite is sent and accepted with the `invite` / `accept` steps of
`input.script`), `coop.py play` starts the game; `coop.py A|B NAME [steps]`
sends pad input to one of them and saves its picture. `tools\peek.py` reads
guest memory of a running instance.

OpenPortroid on one PC: run ArmyOfTwoOpenPortroid's `ao2_lobby_server --tunnel-port 18100 --udp-port
18500` in a folder of its own, set `AO2_SERVER_LOG` to its `ea_server.log`
(coop.py reads the lobby there), then `coop.py mission 01_02
--ao2_net_mode=openportroid --ao2_openportroid_server=127.0.0.1:18100
--ao2_openportroid_port=18500`. coop.py's own `--ao2_net_mode=lan` gives way
to the one given (the game takes a flag once: a second one dropped all the
flags after it).

## Not done yet

- A game between two PCs (only two instances on one PC were run), and more
  than a few minutes of play.
- What the first game's port needed for long sessions: the input delay rule at
  high frame rates (`coop_input_delay.cpp`), pawn LOD and streaming-level
  determinism, the garbage collector's audio listener guard - none of it has
  shown up here yet, none is ported.
- Leaving a game, rejoining, the partner dropping out; invites accepted while
  already in a game.
- Versus and Extraction need two-machine gameplay testing over Steam.
- OpenPortroid: a list of who is online (invites reach only players this game
  already met: the lobby, the LAN), friends / join codes, the masks and the
  site on the server.
