# Shared traffic and pedestrians: specification

How the traffic, the pedestrians, the police, the trams and the late join of MafiaCoop work, what was found out about the engine on
the way (Steam `Game.exe` 1.2) and why things are done as they are. A working document: written stage by stage, newer sections
correct older ones. "The user" is mafinovich, the mod's author, who tested every stage in the game.

## 1. Goal

When players ride or walk together, they must see **the same** traffic cars and pedestrians: same
models, same places, same motion, same crashes and reactions. Today every game runs its own traffic
generator, so two players driving side by side see different cars, crash into cars the partner does not
have, and so on. Switching traffic off is explicitly **not** acceptable: the mod's aim
is coop woven seamlessly into the original game.

Nobody has done shared traffic for Mafia 1 before; expect real reverse engineering.

## 2. Where the project stands (read first)

- `src/client/` - the whole mod, one ASI (`MafiaCoop.asi`) loaded by Ultimate ASI Loader:
  - `main.cpp` - init, per-frame tick (`HookOnGameTick`), wiring of net events to modules
  - `net/protocol.h`, `net/session.*` - wire format and ENet host/client on its own thread
    (game thread only queues outgoing messages and handles incoming ones in `Poll()`)
  - `players/remote_players.*` - remote players as puppet humans (state, weapons, shots, reloads, death)
  - `vehicles/remote_cars.*` - cars of players: `CarRef`, replicas, seats, get in/out, driver stream
  - `vehicles/car_damage.*` - one damage authority per car, outcome replay
  - `combat.*`, `window.*`, `display.*`, `multi_instance.*`, `dev_tools.*` (F5 weapon kit)
- `third_party/mafia-sdk` - reverse-engineered SDK (Apache-2.0) matching our exe; local fixes in
  `third_party/mafia-sdk/PATCHES.md`. Many SDK field names are wrong or misleading; trust logs, not names.

### Conventions that already exist and must be reused

- **Host is player 0 and relays everything.** Clients talk only to the host.
- **Authority model** (`car_damage.cpp`): one game decides, the others replay the engine's *outcome*
  calls with the same arguments; local copies that are not the authority have those calls muted.
  Replaying *inputs* (hits) diverged because the engine rolls its own randomness per game.
- **Car identity** (`net::CarRef`): (whose copy, name, model). Every game has its own copy of every scene
  car; replicas we spawn are named `<name>#<owner>`. Traffic cars will need their own identity (see 5.2).
- **Car-local coordinates** for points/directions sent about a car (copies never stand at the same spot).
- **Requested vs local engine state** (e.g. `animState`/`animStateLocal`): write only the requested
  value and let the engine play the transition; forcing the local one every frame breaks animations.
- Protocol version is bumped on every wire change (`kProtocolVersion`, now 18).
- Comments explain *why*, in the code's existing tone; no comment noise.

### Engine facts already established (Steam `Game.exe` 1.2, SHA-256 303eb95e...f298)

| What | Where |
|---|---|
| frame name / model file of a frame | `frame+0x100` / `frame+0x154` (`"Models\\taxi00.i3d"`) |
| child frame names | `"<root frame name>.<part>"`; `FindChildFrame(name, 0xFFFFFFFF)` (mask 0 finds nothing) |
| model frame world position | `frame+0x40` (use it, entity position lags in some animations) |
| `C_Mission::FindActorByName` | `0x540490` |
| actor types (`entity.objectType`) | Car 4, TrafficSetup 12, PedestrianSetup 18, Enemy 27, Player 2 |
| `C_Car::GetOwner(seat)` | seat 0 = driver |
| vehicle inside car | `car+0x70`; pose/velocity fields in `C_Vehicle_Interface` |
| car hit / deform / glass / damage / explosion | `0x423600` / `0x4D5610` / `0x4D6670` / `0x4D6720` / `0x421D60` |
| `C_Human::Use_Actor` (get in/out: action 1/2) | `0x582180` |
| human hit / do_shoot | `0x5762A0` / `0x583590` |
| game tick / game init hooks | mafia-sdk `C_Game_Hooks` (`0x5A6D40`, `0x5A395B`) |

The game pauses its tick in the pause menu and during loads; the network keeps running on its thread.

## 3. Other projects

Addresses, structures and names of functions were looked up in these and checked against the game; no code of theirs is used here,
and none may be brought in: the first two forbid derivative works, the third has no licence.

- [MafiaOnline](https://github.com/MafiaHub) - how the stock population is created and deleted, addresses and layouts of the railway
  and of cars.
- Mafia: Oakwood (rc1) - had no traffic.
- [mafia-re](https://github.com/Marvisak/mafia-re) - a decompilation of this very exe and of `LS3DF.dll`, every function tagged
  with its address.

## 4. Requirements

### 4.1 Functional
1. One authority for all traffic cars and pedestrians: **the host**. Clients never generate their own.
2. Traffic and pedestrians exist around **every** player, not only around the host (players may split up
   across the city). The stock generator spawns around one player; it must be taught several centres.
3. A client sees host-owned traffic as replicas: same model, position, orientation, wheels/steering,
   lights/horn where relevant; pedestrians with the same model, walk animation and route.
4. Interactions work for everyone:
   - a client crashes into a traffic car: damage follows the existing car authority rules;
   - a client shoots / runs over a pedestrian: the pedestrian reacts and dies the same for everyone
     (hit goes to the host, the outcome comes back, like `combat`/`car_damage`);
   - a client hijacks a traffic car: it stops being traffic and becomes that player's car
     (`vehicles` authority = driver); the thrown-out driver is a host pedestrian.
   - traffic AI reacts to client players (honks, brakes, flees) the same way it does to the host.
5. Police: traffic police cars and their reactions to crimes by any player (at least: they exist and are
   shared; full wanted-level logic can be a later milestone).
6. Works in Free Ride, big Free Ride and inside story missions (missions also spawn traffic/pedestrians).
7. Late join: a client joining mid-ride gets the current population.

### 4.2 Non-functional
- Two players on one PC (two windows, loopback) at 60 fps without hitches; LAN/Internet 2-4 players.
- Bandwidth: relevance by distance to each client; far objects rarer or not at all; budget it explicitly.
- Smooth motion: interpolation/extrapolation like player cars (`ApplyState` in `remote_cars.cpp`).
- Nothing pops in or out in view of any player (spawn/despawn only beyond view distance, as stock does).
- No dangling actor pointers: traffic deletes actors at any time; look up by identity, never cache blindly.

## 5. Proposed design (validate with diagnostics before committing to it)

### 5.1 Host side
- Hook the traffic and pedestrian generators (find them first, see 6.1). Make them consider every
  player's position as a population centre (client positions are known from `PlayerState`).
- Give every host traffic object a network id at creation, drop it at deletion.
- Stream `TrafficCarState` / `PedestrianState` to each client for objects relevant to that client.

### 5.2 Client side
- Disable the client's own traffic and pedestrian generation (generator hooks return early; existing
  scene setup actors stay inert).
- Spawn replicas by network id (car models from `frame+0x154`, pedestrian models the same way), keep a
  map id -> actor, apply streamed state, despawn on host's delete or when out of relevance.
- Replicas must not run their own AI (cars: `C_car::AI` 0x41F780 is a candidate to mute per replica;
  humans: mute AI decisions the way puppets mute pose calls) - the host's simulation drives them.

### 5.3 Ownership transfers
- Hijack: when a player takes a traffic car's driver seat, the car leaves the traffic system on the host
  and becomes a player car (`CarRef` owner = that player, existing vehicles code takes over).
- Killing/injuring pedestrians and traffic drivers: hits from clients go to the host (pattern of
  `combat.cpp` `HitMsg`), outcome (reaction, death) is streamed back.

## 6. Milestones (each ended with a two-window test in the game)

1. **Research and diagnostics, no sync yet.** Find traffic and pedestrian generator entry points, create/
   delete calls, the actors' types, and how a traffic car's AI is driven. Deliverable: a short findings
   section appended to this file + dev logging (e.g. a hotkey dumping the current population with names,
   models, positions). Acceptance: the user sees in the log every car and pedestrian that appears/vanishes.
2. **Client generators off.** The client's world has no own traffic/pedestrians; host unchanged.
3. **Traffic cars replicated around the host** (players riding together). Acceptance: both windows show
   the same cars in the same places, moving smoothly; no pop-in in view.
4. **Pedestrians replicated** the same way.
5. **Population around every player** (multi-centre generator on the host). Acceptance: players far apart
   both have living streets.
6. **Interactions**: crashes, shooting/running over pedestrians, hijacking, AI reactions to clients.
7. **Weapons of AI humans** (police, gangsters, later the story's enemies) and the players' own bullets: weapon in
   hand, aiming, shots, reloads, drops, hits on players.
8. **Police, trams and the metro, late join.**

## 7. How to work (lessons)

- **Diagnostics first.** Every time we guessed, it took 3-4 rounds; every time we logged the right fields, one round was enough. Put
  targeted `LOG` lines (the two games write `MafiaCoop.log` and `MafiaCoop.2.log` next to `Game.exe`), read them, then fix.
- **Two windows on one PC:** `tools\run_two.ps1` starts a host and a client from `MafiaDev`, a copy of the game in the project's folder.
- Keep changes small per round; do not batch several unverified fixes.

## 8. Findings

### Stage 1 (research and diagnostics), Free Ride `freeitaly`, 2026-11-03

Tools: `tools/scripts/disasm.py` (capstone; `dis`, `calls`, `refs`, `str`), runtime logging in
`src/client/traffic/population_diag.cpp` (read only, no hooks; F6 dumps everything).
Ghidra 12.2 runs headless with the portable JDK 25 in `tools/jdk25` (not in git; set `JAVA_HOME` to it);
the analysed project is `ghidra/MafiaGame`. Ghidra's own settings/cache must live outside the sandboxed
AppData: `tools/ghidra_12.2_PUBLIC/support/launch.properties` got `VMARGS=-Dapplication.settingsdir=...`,
`-Dapplication.cachedir=...`, `-Djava.io.tmpdir=...` pointing into `ghidra/`. Decompile functions with
`analyzeHeadless ghidra MafiaGame -process Game.exe -noanalysis -readOnly -scriptPath tools/scripts
-postScript Decompile.java <out.c> <hex address>...`.
`tools/scripts/run_coop.ps1` starts host and client from `MafiaDev`.

**Traffic cars**
- One scene actor of type 12 (TrafficSetup) named `"cars"` owns them. `setup+0x220` = max active cars
  (13 in free ride), `setup+0x218` = active count, `setup+0x74` = `slot*[setup+0x220]`: the active slots,
  entries are filled on activation (a fresh setup has all of them null).
- A slot is a pooled record: `+0x00` byte active, `+0x0C` its `C_car*`, `+0x14` AI/route data,
  `+0x151` / `+0x154` flags. The car belongs to the record for the whole mission: the same record comes back
  later with the same car and model (pool of model instances, probably `setup+0x7C`, count `setup+0x238`).
- Global `std::vector<slot*>` at `0x63D848` (begin) / `0x63D84C` (end): the slots the traffic AI drives.
  In practice it always equals the active slots. Insert at `0x4AEC97` / `0x4AEE7F` (activation, followed by
  `++setup+0x218`); removal at `0x4AB57B` (slot deactivation) and `0x4BC0E7..0x4BC13F` (a car leaving traffic,
  matched by `slot+0x0C == car`). Another vector at `0x63D838` is cleaned up alongside (unknown yet).
- Every traffic car frame is named `"traffic_element"`; models vary (`foraro12.i3d`, `TruckA10.i3d`,
  `taxi10.i3d`, `ambulance10.i3d`, ...). **Name is not an identity** - a network id is needed.
- Traffic cars are in neither the mission actor list (`mission+0x38`) nor the game's temporary actor list
  (`game+0x124`): the setup ticks them itself.
- Their driver is not a seat owner: `GetOwner(0)` is 0 while the car drives. Jacking one calls
  `Do_ThrowCocotFromCar` with an empty seat 0; the slot leaves traffic at once (`slot gone`) and the
  thrown driver appears as a free pedestrian `"trf_car_driver"`. Traffic drivers parking/leaving also
  produce `"trf_car_driver"` free pedestrians.
- Spawn: about 100-150 m from the player (2D), on road nodes (with the player standing still, almost all
  spawned at the same 2-3 points); max seen at appearance ~150. Slots are recycled constantly (a slot goes
  and another comes back within ~0.1-1 s) to keep 13 active.
- `C_game::SetTrafficVisible` `0x5A8470` (script `SETCITYTRAFFICVISIBLE`): calls generator `SetVisible`
  `0x44E960`, `C_traffic_car::Scipni` `0x4AAA00` with the inverse (walks the `0x63D848` vector, toggles
  vehicle flag `+0x11C` bit `0x10000`, calls `0x4CDCC0`), writes police freeze `0x63D7AC`.

**Pedestrians**
- Generators are scene actors of type 18: `"dummy2"`, `"dummy3"`, `"dummy4"`, `"manhatan people"` in free ride.
- Live pedestrians: `std::vector<C_traffic_element*>` at `0x63D768` / `0x63D76C` (`g_vTrafficElements`).
  Element (0x200 bytes): `+0x04` generator (null = free element), `+0x08` animation machine, `+0x0C` byte
  active, `+0x40` model frame (`"p_traff_elem"` for generated ones, `"trf_car_driver"` for thrown/parked
  drivers; model e.g. `Models\civil12.i3d`, `czena04.i3d`, `FREEgang01.I3D`).
- `AddElement` `0x44EBE0` (called from `Activate` `0x458204` and `ActivateFree` `0x45755C`) and
  `DelElement` `0x44ED00` (from `Deactivate` `0x4587C0`) are thiscall without stack arguments: the natural
  hook points for appear/vanish.
- 14-20 pedestrians live around the player. Appear: median 85 m, 10% under 55 m (some pop in view at 8-20 m);
  vanish: median 105 m, p90 130 m. Initial batch at mission start spawns 5..115 m and immediately culls the
  far ones.

**Consequences for the design**
- Car identity on the wire: (host slot record pointer or a host-assigned id) -> replica keyed by id with the
  model from `frame+0x154`; the frame name is useless.
- Hijack: the moment the slot leaves the `0x63D848` vector (or `Do_ThrowCocotFromCar` on a car whose slot
  is active) is the "traffic car becomes a player car" event.
- Pedestrian spawn/vanish distances (~55-130 m) are short: replicas must be streamed to a client within
  at least ~150 m of that client.

## 9. Network entity layer (foundation of stage 3)

Traffic is the first user; player cars and puppets move onto it later, separately, once traffic works.
Code: `src/client/entities/`.

**Entity** = network id + kind + authority + the game object standing for it in each game.
- `EntityId` is 16 bit, allocated by the authority (the host for all traffic), never reused within a mission;
  the wire key is (kind, id). Kinds now: `TrafficCar`, `Pedestrian` (later `PlayerCar`, `Puppet`, `Police`).
- Authority = the player whose game simulates it (host for traffic). Hijacking (stage 6) transfers it.
- Game objects are never cached blindly. On the authority, each kind's adapter enumerates the live native
  objects every frame (traffic: the `0x63D848` slot vector; pedestrians: `0x63D768`) and binds/unbinds ids by
  diffing - the same proven approach as the stage 1 diagnostics, no lifecycle hooks needed. On the others, the
  replica is an actor we created and own, looked up by id; it is deleted only by us.

**Lifecycle messages** (host -> one client, `Delivery::ToPlayer`, reliable):
- `EntitySpawn` (kind, id, model, pose, kind-specific baseline) when the entity becomes relevant to that client;
- `EntityDespawn` (kind, id) when it stops being relevant or the authority retires it.
A client starts with nothing and gets spawns for whatever is relevant: late join and teleports need nothing
special. A mission load clears every entity on both sides; messages carry the mission so stale ones are dropped.

**State stream** (`EntityState`, state channel, unreliable, newest wins): pose, velocity, kind-specific fields
(cars: wheel angle, rpm, pedals, lights/horn; pedestrians: anim). Rate by importance: <= 60 m 20 Hz,
<= 150 m 5 Hz; farther ones are not relevant at all. Replicas follow with the same extrapolation + smoothing
as player cars (`ApplyState` in `remote_cars.cpp`), snapping beyond a threshold.

**Relevance** is computed on the host per client from the client's player position (its `PlayerState`):
relevant within 150 m, dropped beyond 180 m (hysteresis), and only while the client is in the same mission and
in the world. Budget: 13 traffic cars x 20 Hz x ~70 B ~= 18 kB/s per client at worst - fine for 2-4 players.

**Replica rules** (client): a traffic car replica is a plain `C_car` made from the model (like player car
replicas), registered as a temporary actor, with no traffic AI; it is moved only by the stream. It must not
pop in view: the host's own traffic already spawns 100-150 m from the host, and a client next to the host
sees the same; a client far away gets population around itself only in stage 5.

**Open questions for stage 3** (diagnose first): how a traffic car's driver is shown (the slot's driver is
not a seat owner - a model linked to the car, or a pedestrian element?); whether `C_car::AI` must be muted on
replicas the way MafiaOnline does, or writing the pose each frame (as for player cars) is enough.

### Stage 3, first round (traffic cars replicated), 2026-11-03

- Works as designed in section 9: `entities/` (ids, relevance, spawn/despawn/state per client) and the
  `TrafficCar` kind in `traffic/traffic.cpp`; protocol v23 (`EntitySpawn`, `EntityDespawn`, `EntitiesReset`,
  `TrafficCarState`, shared `CarMotion`). All 46 traffic cars of a 2-minute run reached the client 1:1.
- **A car nobody sits in goes to sleep.** `C_vehicle +0x1A4` bit 0 = moving; without it the vehicle update skips
  physics and model (`0x4E0C73`). Writing the pose is not enough: such a car's model stayed where it spawned
  (logs: pose matching the host, model 200 m behind), and jumped when something woke it (a crash) - the
  "phantoms". `+0xC0` is a keep-awake counter (`0x4CD600(bool)` +/-1, sets `0x10000000` while > 0).
- **The model frame is the truth for a car we move ourselves.** Far away cars are not updated every frame
  either, so traffic replicas get their frame written (`SetWorldPos`, `SetWorldDir(forward, roll)`, `Update`)
  and `C_vehicle 0x4CDE90` (`__fastcall`, vehicle) copies the frame pose into the vehicle. Player cars must
  NOT get this: someone sits in them, the engine updates them anyway and the extra writes jerk the rider's
  camera (`vehicles::Follow::Physics` vs `Follow::Frame`). A replica standing where it should is left alone
  (writing it every frame against the suspension makes it shiver).
- Traffic car drivers: `slot+0x1C` is a model frame `"trf_car_driver"` (e.g. `Models\civil15.i3d`),
  `slot+0x20` an optional passenger `"trf_car_driver2"`, both linked into the car and unlinked/deleted when the
  car leaves traffic (`0x4BBE90`). Next round: the same models seated in the replicas.
- Police cars drive as ordinary traffic slots; when the host's police reacts (a crash into it) the car leaves
  traffic and its replica goes. Police get their own stage (7).
- Trams and the metro are not traffic: they are rail (`C_rail_generator::AI 0x597BF0`, railway actors) and
  get their own kind later.

### Stage 3 drivers and stage 4 pedestrians, first rounds, 2026-11-04

- Traffic car replicas get a human of the slot's driver (and passenger) model seated at the wheel. A driver
  who gets out (`0x4B0693` in `C_traffic_car::AI`) becomes a free pedestrian (`AddFreePersonFromCar 0x450F80`)
  and the slot goes into the `std::vector<slot*>` at `0x63D838` (begin) / `0x63D83C` (end): "driver out" is
  the slot being in that vector, its driver frame stays where it was. Our seated human is removed then; the
  get-out animation itself happens while the driver is still part of the car on the host and is not shown on
  clients yet (to find: where the AI starts it).
- Pedestrians are the `Pedestrian` entity kind (`traffic/pedestrians.cpp`): model frame position, facing from
  its matrix (`frame+0x10`, rows right/up/forward/position), speed measured by the host over 100 ms.
- A pedestrian's animation comes from `C_traffic_element::SetAnim 0x459450`: `+0x160` the playing id (`+0x164`
  asked for), walk (6) by `+0x1B4` style 0..4 (`ChuzeRuceZaZady1`, `ChuzeVychazkova`, `ChuzeDelnasTaska`,
  `ChuzeRukaVKapse`, `ChuzeSpech`) or `+0x158` woman (`"walk woman1.i3d"` - a space), anything else through
  `0x408760(id)` -> index into `{file, ...}[8 bytes]` at `0x62E488`; played with `0x40E950` on the animation
  machine at `+0x08`, loop flag `+0x16C`. A `C_human` has the same machine: `Do_PlayAnim 0x585E80(file, loop, 0)`
  plays the same file on the replica. Seen ids: 1 breath01a, 6 walks, 8/9 left1/right1, 11 strafL1,
  111, 141, 322-324, 337/338 (hits and falls).
- Falls and jumps turn the body themselves: replicas keep their own facing during them (following the host's
  facing too turned them twice).
- The driver's hands on the wheel follow `C_vehicle +0x628` (steering target, next to the input `+0x624` =
  SDK `wheel_angle`); `CarMotion.steerTarget` carries it.


### Stage 5 research and design (population around every player), 2026-11-04

What ties the stock population to one place (all decompiled):
- The camera frame is `[[0x63788C]+0x10]+0x17C`; its world position is at `frame+0x40`, its direction is the row at
  `frame+0x30`.
- **Traffic cars.** `C_traffic_car::AI 0x4AFC40` copies the camera position into `setup+0x23C` and its direction
  into `setup+0x248` at the start of every tick, and works only from those copies. Every 350 ms
  (`setup+0x260` counter), while fewer than `setup+0x220` (13) cars are active, it calls `0x4AB910(0, -1)`
  (`__thiscall`, `ret 8`), which places one car relative to `+0x23C`/`+0x248`. Cars are retired through
  `0x4AB140(index, 0)` (`__thiscall`, `ret 8`). The two calls that matter:
  - `0x4B307C` (return `0x4B3081`): far from the camera or behind it;
  - `0x4AFF96` (return `0x4AFF9B`): the pool is full and a car is recycled for a new one.

  Every other caller (failed placement, destroyed cars, hijack) must keep working.
- **Pedestrians.** `TickElements 0x44EF70` writes each element's squared XZ distance to the camera into
  `element+0x54`, and the element's `Tick 0x452CD0` retires it by that distance. The generator AI and element
  `Activate 0x4577F0` read the camera frame directly to choose where to spawn. Only one generator is active at
  a time (`C_game::SetActiveTrafficP`, inline: the one nearest the camera).

Design (host only; clients get the result through the entity layer as before):
- Centres = the host's camera plus every client's player that is far from it (> 120 m).
- Cars, spawn: the hook on `0x4AB910` takes the centres in turn. For a client centre it writes that client's
  position and facing into `setup+0x23C`/`+0x248` around the original call, so the new car is placed around
  that client.
- Cars, retire: the hook on `0x4AB140` refuses the two calls above while the car is within 150 m of a client
  centre (the host camera still decides for itself).
- The pool stays 13 cars shared by all centres in round 1. Enlarging it (before `GameInit 0x4B54A0` builds it)
  comes later if the streets are too thin.
- Pedestrians, round 2: the element `Tick` hook first writes the minimum squared distance over all centres
  into `+0x54`. Spawning swaps the camera frame for a dummy frame at a client's position around the generator
  AI call on alternate frames. Which generator is active around a client is still to find out.

### Stage 5 density, 2026-11-04

- Traffic cars: `C_traffic_car::GameInit` sets the most active cars `+0x220 = ftol(setup+0x21C * [0x63D7FC])`
  (`0x4B5A50`): the mission's maximum times the density setting. The model weights (`+0x234`, stride 0x20,
  `+0x14`) are only the proportions. The hook scales `+0x21C` for the build and puts it back.
- Pedestrians: `C_traffic_generator::GameInit 0x44E500` builds the pool from the model counts
  (`+0xA0[+0x9C]`) and limits active ones by `+0xA8`. Both are scaled. GameInit can run again on a
  generator mid-mission, so the stock `+0xA8` is remembered.

### Stage 6 starting point: hijacking traffic cars (found in the first test, 2026-11-04)

Bugs in the test:
- the hijack animation is not seen by the other player;
- once, a car hijacked from the client drove on without a driver on the host;
- the puppet does not get into a traffic car: it stays at the door and appears next to the car when it gets
  out, while the hijacker's own game is fine.

Cause: a traffic car is an entity (`traffic#<id>` replica on the client, a pooled slot car on the host), not a
player car (`CarRef` by name, `vehicles/remote_cars`). `CarRef` cannot name it (all frames are
`"traffic_element"`), so `UseCar`/`CarJack`/`CarState` for it resolve to nothing. Needed:
- a `CarRef` form for entities (kind + id);
- on the host, the slot leaving traffic (`0x4BBE90`, the `0x63D848` erase) hands the car over as that
  player's car, and the replica is kept rather than deleted;
- the jack replayed with the slot's driver frame on the host and our seated driver human on the client.


### Stage 6, first round: hijacking traffic cars, 2026-11-04

Engine (decompiled):
- `0x4BBE90` is not the hijack: it is called only from `0x499DC0` (a cleanup over a car list), and frees the slot
  record outright.
- The hijack is `Do_ThrowCocotFromCar` on a traffic car (driver seat empty): it calls `0x4B8480` (`__fastcall`, car),
  which finds the car's slot in the `0x63D848` vector, pushes the car into the vector at `0x63D828`, unlinks the
  passenger frame (`slot+0x20`, cleared) or else the driver frame (`slot+0x1C`, kept), sets `slot+0x14D` = 1 and
  returns the frame the thrown human is made from. The slot is retired later through `0x4AB140`; with `+0x154` set
  the retire frees the slot record and hands the car over (`0x49E490` / `0x49E820` on a car manager), so the slot
  pointer must never be read after the car left the vector.

Design (implemented, to be tested):
- `CarRef` has an entity form `(kind, entity)`: a car that is a `TrafficCar` entity is named by it on the wire
  (`DescribeCar` asks `entities::IdOf`, `ResolveCar` asks `entities::ObjectOf`: the host's car or our replica's).
  So `UseCar`, `CarJack`, `CarState`, `PlayerState.car`, `CarHit` and `CarDamage` all work on traffic cars.
- Host: a traffic car is *taken* when its slot is jacked (`+0x14D`) or a player (ours or a puppet) sits in it or is
  getting in or out, seen while the slot is still in the vector. Taken cars stay in the `TrafficCar` enumeration
  after they leave traffic: same entity id, the client keeps the replica. The retire hook never holds back a jacked
  car (it would stay a traffic car next to a client).
- A jacked slot reports no driver or passenger: the client's seated humans are deleted once out of the car (the
  host's thrown driver is a free pedestrian there, replicated as one).
- Jack: whoever jacks sends `CarJack` (victim `0xFF` = the traffic driver) with the entity ref. The host's puppet
  replays the throw on the real traffic car (the engine's own hijack, `0x4B8480`); a client's puppet replays it on
  the replica, where our seated driver human is thrown out natively.
- Client replicas: the host's `TrafficCarState` is not applied while a player (us, or a puppet) is at the wheel;
  that car follows its driver's `CarState` like any player car.

Open: whether the engine ever deletes a taken car (abandoned cars) - the taken set would then hold a stale pointer.

Test 1 (2026-11-04), findings:
- **Getting into a traffic car swaps it.** `Use_Actor` calls `0x4BA300` on the car (`0x5822C0`), for players and
  puppets alike: a car still in the traffic vector is replaced by a new full-detail car (`foraro13` -> `FORARO03`)
  named `"Corle auto<n>"`, the traffic car is hidden (`slot+0x152`) and later goes back to traffic. Without handling
  it the host's car could not be named (duplicate replica on the client, the client's get-in lost on the host), and a
  puppet was seated into the hidden pooled car, which traffic then drove off with it. Now the hook moves the entity
  to the new car (`entities::Rebind`), swapped slots are skipped, and `UseCar` names the car before the call.
- **The thrown driver is no pedestrian on the host** (no `trf_car_driver` element appears): it is a human of its
  own. Our thrown human on the client now stays 30 s (`TrafficCarState` bit 3 = taken) instead of vanishing; a
  proper entity kind for such humans comes with the AI reactions.
- Car damage across games (bullet holes, glass cracking vs breaking) is a known issue of its own (fixed in stage C),
  not traffic-specific.

Test 2 (2026-11-04): hijacking works both ways, passengers included.
- A passenger could not get into a client's replica: the replica kept the traffic model (`chev12`), which has no
  passenger seats, while the host's car was already the full-detail one. The client now swaps its replica the same
  way on the first get-in (`SwapCarHook` on the client: `"<base>1<d>.i3d"` -> `"<base>0<d>.i3d"`, old car moved away
  and deleted next frame, since `Use_Actor` still holds it).
- Left for the next round: the thrown driver. On the host the jack creates a new AI human (`0x587D70` after
  `0x4B8480`: `operator new(0x128c)`, ctor `0x5071A0`, frame = the slot's driver model) that falls and panics; on the
  client ours only stands. Plan: an entity kind for such humans (position, facing, the human's own animation state),
  found on the host right after the throw; then reactions of AI to a client's car and shots.


### Stage 6, second round: the thrown driver as an entity, 2026-11-04

Engine (decompiled `0x587D70`): on a traffic car, after `0x4B8480` returns the slot's driver frame, the throw
duplicates that frame, makes `operator new(0x128c)` + ctor `0x5071A0` (a C_human, actor type `0x1B`), inits it,
adds it to the game's temporary actors (`0x5A77C0`, C_game `+0x124`) and makes it fall. On a replica (not in the
traffic vector) `0x4B8480` returns null and nothing is made: our seated driver human is thrown natively.

Design (implemented, to be tested), `traffic/ai_humans.cpp`, entity kind `AiHuman`:
- Host: every `Do_ThrowCocotFromCar` on a traffic car entity (ours or a puppet's replay) notes the temporary
  actors before and takes the new type-`0x1B` actors after as entities, with the car entity and seat they came
  from. Gone when no longer among the temporary actors. State (`AiHumanState`): position, facing, velocity,
  health, anim state + mode (`*Local`, what it plays), ducking, and the last `Do_PlayAnim` (`0x585E80`, hooked)
  on it with a counter.
- Client: the spawn names the car and seat; the human of ours that fell out of that replica's seat becomes the
  replica (else a new human of the model). It is moved only once out of the car (the native throw plays first);
  then position/facing eased in, anim state written like a puppet's, a new `Do_PlayAnim` replayed.
- Diagnostics (`[Log] Traffic=1`): `AI human %p ...` on the host every 0.5 s (anim state, action, health), every
  `Do_PlayAnim` on it, `AI human replica ...` on the client.

Test 1 (2026-11-04): falling out, getting up and running away match exactly, both ways, no duplicate.
- The panicking AI uses no `Do_PlayAnim` at all: everything is anim states (52 thrown out, 64-66 on the ground and
  getting up, 62 standing...). The anim state alone is enough.
- Driving ~200 m away the host's game deletes the thrown human (and the taken cars) by itself; the client's
  replicas go with them. Stock behaviour, fine.
- Death: the host's human keeps anim state 134 with health 0; the client's replica lived (health 100), so the
  death restarted every time it ended. Now the replica plays it once with health 0 and is left alone (ForceDeath
  if it leaves the death state anyway). To be tested.
- Weapons branch brought over: drops, grenades, Molotovs and exploding traffic cars sync. Smoke from a damaged
  bonnet may differ between games (minor).

Test 2 (2026-11-04), deaths: writing the host's death anim state does not work (a death is a chain of states,
e.g. 151 -> 152 -> 154, 108 -> 110 -> 0, that the client's human leaves). Now hits replicate as for puppets:
- Host: combat's Hit hook sees its AI human hit (`AiHumanOf` = Real) and sends `AiHumanHitReact` (Hit arguments,
  fatal, and the attacker car for run-overs); a puppet's replayed bullets do not hurt it.
- Client: a replica takes no hit of its own game (its physics knocked it off the host's path); the host's hits
  are replayed with the original Hit (`combat::ReplayHit`, the puppets' code), the fatal one plays the matching
  death. Our player's hits on a replica go to the host (`AiHumanHit`), applied there from our puppet.
- Run-overs: hit type 8, attacker = the car (actor type 4), also a client's car replica on the host.

Test 3: shots both ways and wounds match. Left: a hit during the throw-out was skipped on the client (now
replayed, as the host's hit cuts the throw too); run-over knocks the client's replica much farther than the
host's (now replayed with the attacker car; logs show model frame vs actor position); corpses may lie apart.

Test 4 (2026-11-04): with the attacker car a run-over knocks the client's replica 1-2 m off the host's (it is
back on the host's path within a second or two); corpses lie in the same place, shot or run over, by either
player. A shot during the throw-out kills on both sides but with different death anims (cosmetic). Done for the
thrown driver; next: hits and run-overs by a client on the host's pedestrians, AI reacting to a client.

### Stage 6, third round: hits on pedestrians, 2026-11-04

Engine (decompiled; names match `Marvisak/mafia-re`, a decompilation of the same 1.2 exe: facts only, no code,
it has no licence):
- Bullets hit an element's model frame, owned by one actor of type 0x13 (`C_don_ocas`, vtable `0x623EF8`, made by
  `C_game` init, `game+0x2A1C`). Its Hit `0x44CCF0` (vtable +0x7C, C_Human::Hit's arguments, `this` unused) finds the
  element by `frame == element+0x40` (`0x450830`) and calls `C_traffic_element::Hit 0x4588D0` (thiscall: type, dir*,
  part, attacker, damage). Its Collision `0x44CA50` (+0x78) is a car: element Hit(5, velocity, 5, car,
  |v| * [0x623F90]). Explosions: `0x450780` (type 3 in a radius).
- Element hit types match C_Human's (0 bullets, 2 explosions), except cars (element 5, human 8). Health `+0x15C`,
  anim asked for `+0x164`, next anim `+0x168`; a knock-down or death takes its collision out (`+0x150` = 0).
  Shot dead, it keeps the death anim (e.g. 132 "smrt stoj zada B") on its last frame.
- Kind `+0x15A`: 4 becomes an AI human when hit (`0x459B90`: new C_human, AddTemporaryActor, `+0x1A5` = 1, Deactivate,
  then the hit on the human); 1/3 become AI humans when a shot nearby scares them (`0x44FDE0`, from `0x49F980`).
  Everyone else dies as an element.

Implemented (`traffic/pedestrians.cpp`):
- Client: a pedestrian replica takes no hit of its own game. Our player's hits go to the host (`PedestrianHit`),
  which applies them through the proxy's Hit from our puppet (`combat::ClientHitScope`: hits by a puppet count only
  then; its replayed bullets are skipped in the element Hit hook). Run-overs by the car we drive go with its velocity
  and car ref; the host hits the element with its replica of that car, only while the element still has collision.
- Host: a fatal element hit goes out as `PedestrianHitReact`; the replica dies as a human with `combat::ReplayHit`
  (the element's death anim ends and the human would get up) and stops playing element anims. `PedestrianState.dead`
  drops one dead that arrives dead.
- Element made an AI human: Deactivate hook (`+0x1A5`) adopts the newest temporary human as an `AiHuman` entity whose
  spawn names the pedestrian (`fromKind`); `entities::Handover` forgets the pedestrian without a despawn for clients
  near it, and the client's AI human takes over the pedestrian replica's human. The hit that made it is queued until
  the AI human has an id.

Test 1: shots and grenades by the client match on both sides; corpses got up on the client (fixed by the death replay).
Test 2: shots and grenades fine, corpses stay down; host kills look as before. Run-overs by the client work. One
pedestrian hit over and over by the forwarded run-over (every 250 ms, also lying) got stuck on the host (anim 0):
now only while it has collision. To test.

Open:
- Client crash on mission reload after its player died (restart): `0x44E1D3` in the client's pedestrian generator
  `+0x60` (`0x44E120`, restores its elements): an element's model frame `+0x40` points to freed memory. Suspect: the
  client's replica humans of the same models and `DeleteHuman` (shared I3D cache frames?). Log the client generators'
  element frames before/after a replica delete to confirm.
- Drivers and passengers shot dead inside a traffic car: their corpses are not synced (the host's are part of the car).
- AI reacting to a client (panic from its shots and car, police): next.

Test 3 (2026-11-04, round closed): run-overs on lying pedestrians by either player are fine, shots and corpses match.

### Stage 6, fourth round: restart, deaths in traffic cars, a client's run-overs, 2026-11-04

Engine (decompiled):
- **The restart after death is a mission load followed by a saved-state load** (corrected 2026-12-24; it was taken for a
  state load only): `SaveGameLoad 0x606150` runs `C_game::Done 0x5A3C60` and `C_game::Init 0x5A0810` in full, so every
  temporary actor (puppets, replicas, items) is deleted and our "mission loaded" fires; only the scene stays open when the
  mission is the same. Then every scene actor's state loader runs (vtable +0x60). A pedestrian generator's (`0x44E120`) deactivates its active elements, then puts back
  and activates every saved one (u16 index into its elements, model frame `+0x40`); `0x406B00` reads the actor's own
  part first. The client's generators are muted: it now skips the saved elements, moving the cursor on exactly as the
  original (10-byte header, 0xBC per entry). The crash at `0x44E1D3` is gone (3 restarts out of 3).
- **Traffic drivers and passengers are frames, not humans**: C_car::Hit's bullet on a frame of its own that has no
  actor (`0x423728`) calls `0x4BADD0(car, frame)`, which plays `smrt_auto_ridic01.I3D` on the slot's driver or
  passenger frame; for the driver `car+0x2131` = 1 and the car stops. No health: one bullet kills.
- **A car hit takes a pedestrian's health only when the local player drives the car** (`0x4588D0`: type 5 and
  `GetOwner(0)` == player). Hit returns at once for health < 0, kills below 0.5 (health -1, collision out).
- **A car hitting a pedestrian more than 20 m from the scene camera deactivates it** instead of hitting it
  (`0x44CA50`, element `+0x50` clear): the "vanishing" pedestrians.
- **The HUD health is set by C_player::Hit** (`0x594210`, the player's vtable +0x7C: C_Human::Hit, then
  `0x5F88E0(health / max(+0x604) * 100)` on the indicators at `0x6BF980`). Hits applied with C_Human::Hit directly
  never showed on the HUD.
- The crime manager `0x49F980` runs about every 1.3 s for our player; a client's shots already scare the host's
  pedestrians and bring the police (test: works for both players).

Implemented: seat deaths in `TrafficCarStateMsg.seated` bits 4/5 (the client's seated human dies by a replayed
bullet, then plays the host's anim); a client's shot on a seated replica human goes to the host (`TrafficSeatHit`);
a client's car's hits take health on the host (taken before Hit, never below 0); near a client's puppet the
collision uses the puppet as the camera; replayed hits mute car damage (`car_damage::MuteScope`: our own car as the
attacker cracked its glass); dead pedestrian replicas play the host's element anims on the host's facing, their
model frame moved with them (corpses lie exactly where the host's do); the HUD follows hits from other players; a
client keeps reconnecting (it had tried once, before the host listened).

Tests: all of the above confirmed in game. Left: when the client kills a traffic driver, its in-car death anim differs
from the host's (cosmetic, accepted).

### Stage 6, fifth round: the AI takes cars from traffic, 2026-12-24

Cause (logs, then decompiled): the police and gangsters leave traffic as a player does: the engine makes a **new
car**, sets slot `+0x152` and hides the old one. The host enumerated neither, so the entity ended and the client got a
despawn within 20 ms.

Engine:
- **Police `0x4B8940`** (`__fastcall(around, out vector, count, ahead, only, distance2)`, called only by the crime
  manager `0x49F980`): from the last slot to the first, a police slot (`+0x150`) near enough becomes "Police auto<n>"
  or a free road-block car (`0x49E240`), appended to `out`. Then 1-2 policemen of the police's pool (`0x49E610`) are
  seated at once (`0x57E020`), and they and the car go to the clean-up list (`0x49E820`).
- **Gangsters `0x4B95A0`** (`__fastcall(car, attacker)`, from `0x4B94D0`: the player rams or shoots a slot with
  `+0x155`): new car, a temporary actor, then 1-2 AI humans of the driver's and passenger's models.
- **A pedestrian gets into a parked car `0x4B8550`** (`__fastcall(model frame, car)`; the element's `+0x1A8` is the car,
  chosen by `0x44F0E0`): it is deactivated, a copy of its model is the driver, but **in the passenger's place, slot
  `+0x20`, while `+0x14E` is set**; `+0x1C` is the old driver's.
- After a chase `0x4BAEC0` puts the same car back into traffic as a new slot (`+0x150`, `+0x154`); a slot with `+0x154`
  gives its car to the clean-up list when retired. The clean-up (`0x49EA80`) deletes empty cars far from the camera.
- **C_Human getting in / out**: `carLeavingOrEntering` is the car during both; `playersCar` is set only while sitting
  (null while getting in and while getting out). The seat (`GetOwner`) is taken at the start of getting in and freed at
  the start of getting out.
- `C_actor::IsGlobalActor 0x407FB0` tells whether a pointer is still an actor. All temporary actors, the pool's
  policemen on duty too, are in `game+0x124`.
- `0x49D130` (police manager `game+0x2DA0`, human, on, b) has the police arrest somebody whatever they did.
- `GM_Menu::ExecuteMenu 0x5EBA40` runs a menu and returns its choice; the main menu's vtable is `0x625EB8`. The profile
  menu runs through it too, before the first mission.

Implemented (`traffic/traffic.cpp`, protocol 40):
- Hooks on both takeovers rebind the entity to the new car, which is enumerated from then on (`g_aiCars`) until it is
  deleted or hidden, also when it goes back into traffic. Cars players took are checked for being alive as well.
- `TrackCrew` compares who sits in every car with the last tick. Somebody new goes out as the reliable `TrafficCrew`
  (car model, both seats, the entity one of them was) and counts `crew` up; car states about another crew move only
  the car, so an old unreliable state cannot empty the new seats.
- Client: the replica gets the full-detail model and the new people. A pedestrian's or AI human's own human gets in with
  the native Use_Actor, and is put into the seat if that takes over 5 s.
- Police and gangsters getting out: `seated` bits 2 and 6 start ours at the same time; once out, the host's human is an
  `AiHuman` entity naming car and seat, and the client's one that got out becomes its replica (`TakeThrownHuman`).
- Hits on those sitting in the car go to the host as `TrafficSeatHit` and are applied to the human; a puppet's replayed
  bullets do not count there.

Test: confirmed by the user in game. Empty hands on the client are expected until stage 7. Not seen in any log yet: one of
the police or gangsters getting back into a car (coded, `fromKind` AiHuman).

### Stage 7, first round: weapons for everyone, 2026-12-24

Cause (logs of the old build): a puppet fired by itself with its own aim and random spread. Its bullets went 5-17 deg off
the owner's target (the owner's own: 0.2-0.4 deg), and 12 shot messages made 8 bullets. The AI's weapon was never sent.

Engine (`tools/scripts/decompile.sh <out> <address>...` decompiles in ~8 s):
- `C_human::Do_Shoot 0x583590`: the first press only aims while `aimed` (`+0x1E5`) is clear (250 ms); `Shooting 0x584620`
  fires once the fire steps (`+0x1F0` list, `+0x1F4` index, `+0x1F8` time; ready list `0x6368D0`) are at their end.
  The spread is the weapon's accuracy (item `+0x88`) by the human's shooting property; recoil is the local player's only.
- **Every human bullet is one call of `C_game::NewShoot 0x5A84A0`** (actor, position, direction, power, muzzle, frame,
  pellets). Pellets spread inside it with the CRT `rand` (seed at `0x63A200`): the same seed gives the same pellets.
- `+0x1FC` reloading, `+0x1FE` loading shells (pump shotgun), `+0x210`/`+0x214` muzzle, `+0x5FC` human type, `+0xA7C` pose,
  `+0xA88` pose flags (2 aimed, 4 none). The AI fires with flags 5: it uses no pose.
- `0x410150(anim machine +0xBC, 4.0f)` ends the hands' extended animation, such as a reload.
- The police hold weapon 8 (S&W, 6+30 rounds), a provoked gangster or civilian 9 (Colt 1911). Out of rounds, the AI drops to
  empty hands and fights with its fists.

Implemented (protocol 41):
- `arms.cpp` holds what a replayed human (`IsReplayed`: a puppet, or on a client an entity's human) carries: weapon, aim,
  reload, strikes. Its own AI cannot turn its aim. A story enemy needs only to be an entity to get all of it.
- `gunfire.cpp`: the NewShoot hook sends `ShotMsg` (line, power, pellets, seed) for our player and the host's AI. The others
  run the native `Shooting` (sound, flash, animation) and put the owner's values into its bullet; if it does not fire, the
  bullet is made alone ("only the bullet" in the log). Any other bullet of a replayed human is dropped.
- Hits: the shooter's game decides. The host's AI hitting a puppet sends the hit to that player, with the attacker
  (`HumanRef`); the same for a car another player has authority over.
- Drops of the host's AI are `WeaponDrop` items with a `dropper`. The crew of a car the AI took is armed by `TrafficCrewArms`.
- A strike or shot equips its weapon at once; the states around it may be older, so they switch it again only after 250 ms.

Seen in the logs: 77 bullets on the host (its player's Thompson, two policemen, a gangster) and the same 77 on the client,
same origin and direction within rounding, 20 ms later at most; reloads and deaths follow. **Not seen yet**: the client's own
bullets on the host, the AI hitting the client's player, shotgun pellets, shooting from cars, taking a policeman's weapon,
the reload cut by crouch+jump.

### Stage 7, second round: cars and who the AI goes after, 2026-12-24

The user's test of the first round: bullet holes match, the AI's shooting matches, a dropped revolver is shared. Wrong: a
car's lights break in both games only half of the time; a passenger's Colt out of the window is not seen; the police and
gangsters never go after the client's player.

Causes:
- **Aiming out of a car** is an event of the engine: `C_human::Movement` compares `aimed` with the car stance (`+0x5E4`,
  its time `+0x5E8`), opens the window, plays "raise", then "aim", turns the arm to the shot target (`+0x200`), and on
  letting go plays "lower". `PersonAnim 0x573E50` does nothing when the asked animation's id is the current one, and we wrote
  the owner's id over it every frame. Seated puppets get only `aimed`, the weapon and the target now, as the AI's crews do.
  (`+0xAD4`, sent before, belongs to `C_player` only.)
- **Lights**: broken inside `C_car::Hit`. A shot by the car's authority was never sent as a hit. Now every own bullet that hits a
  car goes out as `CarHit`; those who are not the authority get what is drawn inside the hit.
- **The police could not hit a puppet**: `0x58E270` (table at `0x636908`) forbids type 4 (police) to hit type 4, which Enemy
  actors are from the start. Puppets are type 1 now, as `C_player`. NPC attention by type should follow as well.
- **Gangsters**: `0x4B94D0(car, attacker, force)` turns on `0x4B95A0` only for the game's own player (or a car with
  `+0x215C`). What comes after takes any attacker (target of the humans `0x5240A0`, of the car `0x4A0760`: types 2 and
  0x1B). Our hook calls it for puppets and the cars they drive.
- **Police** (not done, stage 8): `C_shvestky` (`game+0x2DA0`) keeps a vector of 0x80-byte records (`+0x3C`), one per watched
  human: state, crimes, wanted time. Everything is per record; the HUD alone looks for the player's. `AddPerson 0x49C7E0`
  (this, human) makes one, the script command POLICEMANAGER_ADD. So the way is to give each puppet a record, report
  the crimes the engine does not see on a puppet, and send the record's state to its owner's HUD. Drop the record before
  the puppet is deleted.

Protocol 42. Dev: Shift+F8 on the host, or `gangsters2` in `MafiaCoop.dev`, sends the gangsters at the other player.
Seen in the logs: sent at the client with `gangsters2`, a gangster shot the client's player dead (sawed-off shotgun, every
hit applied on the client, the puppet died on the host). The police's hits, aiming out of cars and lights: not tested yet.

### Stage 8, first part: the police go after every player, 2026-12-24

How the engine does it (`C_shvestky`, mafia-re `game/ai/C_shvestky.cpp` has its Tick in full; addresses in `engine.h`):
- A record per watched human. `C_human`'s own actions report crimes with `this` (shots `0x49CB20`, stolen cars `0x49D0B0`,
  driving `0x49CBB0`, crashes `0x49CC90`, a policeman hit `0x4A0040`), so a puppet with a record reports what it replays.
- For its own player only: whether the police know where they are (`+0x51`), reinforcements (`0x49EEE0`, `+0x5C`), the
  wanted time set by the alert (`0x49FF80`), the HUD and its texts. `police.cpp` does these for puppets.
- The chase code (`0x538C80`-`0x53E4AC`, `AIManager.police` at `0x646D10`) takes any human. **The arrest does not**: the
  policeman's AI (`0x515CE9`) starts a scene, stops the police meanwhile and sets a countdown (`AIManager.police+0x24`) that
  ends in the failure menu of the game it runs in. For a puppet our hook on `0x53CB70` ends the AI item there, forgives
  the record and sends `ArrestMsg`; the arrested player's own game locks the controls and runs that countdown.
- `AddPerson` leaves the reason (`+0x64`) as the memory was; we set -1.

`police.cpp`: the host gives each living puppet a record while its own player has one; it goes before the puppet does
(`Forget`), on death, and on arrest until that player's mission starts again. A client's engine watches nobody
(its player's record is deleted), the HUD shows `WantedMsg`. A policeman pulling a puppet out of a car sends `CarJackMsg` with
`jacker`. Protocol 43. Dev: Shift+F7 or `police2`; `[Log] Police=1`.

Seen in the logs, twice with `police2`: a police car came for the client, symbol "arrest" reached the client, the policeman
arrested the puppet, the client's game was told and the host's went on; after one of them the client's mission started again
and it was watched anew. **Not seen yet**: a wanted level from real crimes (shots, speed, crashes, stolen cars) of
the client, the wanted bar and losing the police, fines, the police shooting the client, a policeman pulling the client's
player out of a car (the first run showed the client was not told; `jacker` is the untested fix).

### Stage 8, second round: the arrest scene and being pulled out of a car, 2026-12-24

The user: the client sees no animation of its arrest, nor of being pulled out of a car. Protocol 44.
- **The scene** is the policeman's AI item: `0x515CE9` start, 0.8 s later both are put in place, the camera `0x5F3A70`
  (the call at `0x5171C1`), both animations (`PolicajtZatykany` / `PolicajtPokutovany` for the caught one), and for an arrest
  the countdown `0x53CBE0`. The item goes on for any target when the start returns to `0x51A498` instead of freezing the
  police for the player. So with a puppet the host plays it natively, minus camera and countdown, and the puppet is
  held (`HoldPuppet`: its owner's states do not touch it) until the owner starts the mission again.
- The client gets `ArrestMsg` twice: `scene 0` locks its controls, `scene 1` has the policeman, place and direction: it
  runs the camera, its own animation and the countdown itself. The policeman's replica plays his as any AI animation.
- A fine gives the controls back when the animation ends; the fines so far (`+0x28`) are kept, the third is an arrest.
- **Pulled out**: `CarJackMsg.jacker`, with the replica of the policeman doing the throw on the client.

The user confirmed both in the game. The wanted level running out (the bar, losing the police)
works too, by the user's test. A fine was not reported on separately.

### Stage 8, third round: trams and the metro, 2026-12-24

Protocol 45, `vehicles/railways.cpp` (movement, riders), `vehicles/railways_dev.cpp` (diagnostics, dev commands).

**What the logs showed before the fix.** Both games have the same 29 railways in the same order, placed by the scene (22
trams "salinaN", 7 trains "metroN" with one more wagon); the generator makes none. They start the same, then every game
drives its own. Within 500 m of *its own camera* a railway stops at stops, brakes for people and cars and for red lights;
farther away it just runs. That is the whole drift: two cameras, two different rides. The people inside are random in every
game. A puppet whose owner got in stayed standing in the street, and `playersCar` was taken for a car.

**Engine** (`C_railway`, 0x370 bytes; offsets in `game/engine.h`): vector of all at `0x63D7A0`; `+0xDC` state: 0 drives,
9 brakes, 1 opens, 2 people out, 3 people in, 4 waits 10 s, 5 waits for the lock (`+0x288`), 6 leaves, 7 something ahead,
10 red light, 11 stopped, 12 another railway ahead; `+0x80/84` waypoints; AI `0x488140`, move `0x48F860`, waypoints from a
point `0x486DB0`, a hit `0x490B40`. A human inside: `+0x98` is the railway, position and direction are **in the wagon's
space**, `+0x584` the wagon, `+0x9C` while getting in, `+0x410` = 4 while getting out; `0x571B90` puts in or out at once.
`game::CarOf` / `game::RailwayOf` tell a car from a railway: use them, never `playersCar` itself.

**How it works now**
- The host runs the engine's own AI, with the camera slot pointing at the player nearest to that railway, so it stops for
  every player. `RailStateMsg`: 15 times a second near a player and at every change of state, once a second far away.
- The client never decides: its AI only runs the doors, the people and the sound; the move is ours, with the host's speed
  plus the correction of what it is behind. It jumps when more than 10 m off (40 m far away).
- The people inside are seeded by the railway's name, so they are the same everywhere.
- Riders: `PlayerStateMsg.ride` with the place in the wagon's space, `UseRailMsg` replays getting in and out natively, and a
  puppet that is on the wrong side of the doors for a while is put in or out at once.
- Shots of a rider travel in the wagon's space. The wagon's own hit (`0x490B40`) is called first by `C_human::Shooting`;
  only if nothing of the wagon stops it does a normal bullet fly. The owner's game sends both. A rider's bullet starts at the
  camera, inside the own body of the puppet: the replay starts it level with the muzzle.
- That hit tests the drawn models of the wagon and of everybody linked to it, puppets too, so players hit each other inside,
  and from the street through the glass, with no code of ours; the damage goes the usual way (`HitMsg`). The body part is
  always 5 there. Right at the side of a wagon the engine does not let a player raise a gun: not a bug of the mod.

**Known differences**: a street pedestrian who boards on the host does not on the client (its pedestrians are replicas), so
the count inside may differ by one after a stop.

**Checked.** By the user: the shared trams and riding ("all works", 2026-12-24, before the last changes to shooting). By the logs
of both windows only: the client's railways within centimetres of the host's, one jump each when they come near or after a restart;
getting in and out together, tram and metro; shots inside and from the street with the same end and the same damage in both
windows; a client that vanishes while riding; a client killed in the metro, who loads the mission again.
Not checked: a red light or an obstacle between stops with a player at the doors, more than two players, running over people.

**Dev commands** (a word in `MafiaDev\MafiaCoop.dev`): `tram`, `metro` (both players to the stop that one reaches first, then to its
doors), `ride`, `leave`, `fire`; with 1 or 2 at the end only the host's or the client's player. `[Log] Rails=1` logs it all.

### Stage 8, fourth round: review of the old code, the pause menu, 2026-12-24

All 54 hooks and about 45 direct engine calls were compared with the game's `ret N` and with mafia-re: addresses, offsets and
signatures hold, the one mistake was `Do_Shoot`'s result (a bool, the hook dropped it). The mistakes were in what is left after
a player or a session; they are listed in the commit "Leaving and coming back".

**The pause menu** (`menus.cpp`). The game loop (`0x5BE750`) opens it between two ticks and runs `ExecuteMenu 0x5EBA40` without
ticking the mission, so a host in it froze everybody's world. Now it runs with `tick_mission = 1`:
- The bound controls are emptied every frame: that loop does not read them, they would stay as they were at Esc.
- The sounds are not paused (`0x5B8430` keeps bare pointers to them, in a living world they may be gone by the end).
- A failure menu opens inside the tick and clears the active menu (`0x6BD890`), which the pause menu's loop would then use: it
  is put back and both menus close. Usually it waits for the pause menu to close, since the fade is drawn with the HUD.
- The game opens the inventory inside the player's tick (`0x59015A`, `0x592028`, `0x592C7C`), where the world cannot go on. The menu is kept,
  its caller told that nothing was chosen, and it opens at the end of `C_mission::Tick`; what the caller does with the choice (change the
  weapon, throw items out) is done after it. It closes when its player dies, has their controls locked (an arrest) or uses a car's door.
- The other menus inside the tick (shop, failure) still stop the world, the host's for everybody.
- Shots that waited more than a second (a load, one of those menus) are dropped: they are only drawn here.

**Checked by the logs of both windows:** a mission restart by either player, a restart after death, a host and a client killed
and started again (noticed after about 7 s, ENet's timeout), gangsters' car and crew handed over, police after the host, metro
ridden together with the client in the pause menu, melee hits with the same damage, the host shot dead by the gangsters (also in
the pause menu) and its puppet with it; a failure menu over the pause menu (forced by a temporary line). Not repeated after the
changes: the players' own guns and grenades, boarding a tram, an arrest. **Not tested by the user yet.**

**Dev:** `restart` in `MafiaCoop.dev` starts the mission again; a client reads `MafiaCoop.2.dev` (`kit`, `restart`);
`MafiaCoop.key` / `MafiaCoop.2.key` with `esc`, `enter`, `up`, `down` press a key in the menus without the window in front.

### Stage 8, fifth round: late join and coming back, 2026-12-24

Three ways to the same question, what is there that was only ever sent as it happened: a player who connects late, one whose
connection dropped, one who loads the mission again (protocol 47).

| What | Before | Now |
|---|---|---|
| The dead | stood for 0.5 s and fell in another pose | lie at once, same place, facing and animation |
| Weapons on the ground | none | `LeftoversAskMsg` -> a `WeaponOnGroundMsg` each |
| Damage of cars | whole cars | `CarAskMsg` -> `CarSavedMsg`: the engine's own save of the car |
| Burnt-out cars | none, or whole | `WreckMsg` with the weapons |
| The players' cars at the start | one inside the other, thrown ~2 m apart | side by side, 3.4 m |
| A rider in a tram | put into the same wagon at once | not changed |
| Wanted level | clean after coming back, as after loading in the game itself | not changed |

**Who asks whom.** A client asks the host; a host who loaded the mission again asks every client. Whoever makes a replica of a
car asks whose copy it is for the damage. A client that connects again in the same process first removes the items it knew.

**Engine**
- `C_human::ForceDeath 0x5878D0` asks `GetAnimIndex 0x408760` for the animation first: hooked once, it gives the host's, and the
  body is in its last frame at once.
- An actor's state (`+0x1C`) must be changed with `0x406DA0`: written directly, the restored weapons ended up at (0,0,0).
- `C_vehicle::Save 0x4CEE00`, its size `0x4CEB30`, `Load 0x4CFAB0` (vehicle = car + 0x70). A replica keeps its own header, seats
  and wheel motion; health, lamps, parts with every vertex, and which wheels are gone are the owner's (`car_snapshot.cpp`).
- `C_car::Explosion 0x421D60` hides the car and makes a new car actor, the wreck: "aaaaa", byte `+0x220C`. Byte `+0x20` of the
  car set: the explosion touches nothing around. So a wreck is made of a whole car of that model, exploded in silence.
- Collisions `0x647F48`: `TestLineHStatic 0x5C74D0` is a horizontal line against the level only, no cars.

**The start** (`vehicles/start_place.cpp`). 0.3 s after a mission load or a connection a client moves its car to a lane of its own
beside the start, the host only when somebody stands there; not into walls, off a kerb or into another car. Until then we do
not report ourselves in the world, or the others would make a copy of our car inside theirs. Only the car we sit in as driver
and have not driven off counts.

**Checked by the logs of both windows** (free ride, two players): late join, client killed and started again, client restart, host
restart, host killed and started again while the client lives on. Compared with `world`: weapons within 5 cm, damage by the
number of vertices moved, parts, wheels and lamps gone. Confirmed by the user in the game (2026-12-24): four scenarios, late join
to a damaged street, taking a restored weapon, the host's restart with the client's dented car, the client's death and restart.

**Not checked:** more than two players, corpses of players and of thrown drivers
separately from pedestrians, a mission start on foot or in a narrow place.

**Known differences**
- A wreck comes without the dents it got after burning out.
- In one run a traffic car hit live had 143 vertices moved for the host and 212 for the client: crashes are replayed, not
  compared. A replica made afresh gets the owner's.
- After the host's process dies the client drops the old host's weapons and wrecks belong to nobody: the new host's world counts.
- A crashed client is noticed after about 7 s: if it is back sooner, its old puppet stands there until then.
- Mission state is stage D, not this.

**Dev:** `world`, `dent`, `boom`, `slay`, `drop` in `MafiaCoop.dev` / `MafiaCoop.2.dev`; `run_two.ps1 -ClientOnly`; `-background 1` for the
game (what `run_two.ps1` passes unless `-Front`): the window opens behind the one in front, measured, the focus never left it.

### Stage C: lamps, glass and dents of cars, the fists, 2026-12-24

The user's test: lamps shot off match only half of the time, whoever shoots.

**Causes**
- `CarHit` carried the name of the part, and no game ever found it: `I3D_frame::FindChildFrame` compares the name inside the model
  (`DOOR0`), not the full one (`TomyhoAuto.DOOR0`). Without a part `C_car::Hit` looks along the bullet again, and finds it or not.
- A lamp is a part with health of its own (vehicle `+0x218`, 0x34 each: kind `+0xC`, 3 glass, 5 lamp; flags `+0xE`, bit 0 gone;
  cracks below `+0x1C`; health `+0x20`). At 0 the engine drops it (`0x426EC0(car, part, speed, extra)`), and every game did so
  by its own count. What shines is another list (`+0x100`, 0x20 each: flags `+0x14`, health `+0x18`).
- `Deform 0x4D5610` moves every vertex by a random share.

**Now**: around `Hit` and `Deform` the health is compared (`PartsScope`): the authority sends what changed, a copy puts its own back.
Parts that fall off and glass come as `CarDamage` with their arguments, `Deform` with its seed. An explosion takes its own car to
pieces in every game; what it does to other cars is their authority's to say. `CarSavedMsg` would not do for a hit: `Vehicle::Load`
places the whole car again, motion included.

**The fists**: aimed with fists, a knife or a bat, `C_human::Update` raises the hands in guard: an extended animation, byte `+0x22C`.
Only `Do_Aimed(false) 0x57F830` ends it; we cleared the aiming byte alone. A puppet's guard now falls 15-50 ms after its owner's.

**Checked by the logs**: 162 replayed hits, every part found; the same health of every part in both games after shots from both sides,
a crash forced by `dent`, a lost wheel and an explosion 3 m away. The user's test
(shots, crashes while driving, the fists): everything matches.
