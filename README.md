**[Русская версия](README.ru.md)**

# Mafia COOP

A co-op mod for the original **Mafia: The City of Lost Heaven** (2002), by **mafinovich**. Up to four players walk and drive around the
same Lost Heaven: the same traffic, the same people in the street, the same police, trams and drawbridges.

**[Download MafiaCoop.exe](https://github.com/Mafinovich/MafiaCoop/releases/latest/download/MafiaCoop.exe)** ·
[What is new](CHANGELOG.md) · [Report a bug](https://github.com/Mafinovich/MafiaCoop/issues/new/choose) · [Support the mod](#supporting-the-mod)

<!-- The trailer: put the video's id in both places and take the comment away
[![Trailer](https://img.youtube.com/vi/VIDEO_ID/maxresdefault.jpg)](https://www.youtube.com/watch?v=VIDEO_ID)
-->

| | |
|---|---|
| ![Two players and their cars in the street](docs/images/cars.jpg) | ![Two players on a wooden bridge in the country](docs/images/bridge.jpg) |
| ![A policeman arrests the other player](docs/images/arrest.jpg) | ![The other player inside the same tram](docs/images/tram.jpg) |
| ![The police ram the players' car](docs/images/chase.jpg) | ![Two armoured cars, the friend is on the radar](docs/images/blackmetal.jpg) |

## What there is, and what there is not

**There is** a free ride together ("Walk" in the launcher):

- players: movement, weapons, shots, wounds and deaths, hits between players, cars with passengers and shooting out of them;
- one city for everybody: traffic, pedestrians, police and gangsters, trams and the metro, drawbridges, damage of cars, dropped weapons;
- the police go after each player separately and may arrest one of you;
- chat, commands, 60 skins, the friends on the map and on the radar;
- joining a game already running, coming back after a lost connection;
- a launcher which installs the mod and updates it.

**There is no** story for two yet. The launcher shows "Story" as "soon": the missions are not synchronised, this is the next big stage.

**Good to know before you play:**

- It was mostly played by two. The mod is written for four, but three and four players were checked only briefly.
- Coming back to the city after death without the menu, and the inventory which does not stop the game, are new in 0.9.4. They were
  checked in test windows, not yet in long games with real players.
- Two rare crashes are known, their cause is not found yet (see [CHANGELOG](CHANGELOG.md)).
- The gun shop still stops the game, the host's for everybody.

## Installing

1. You need **Mafia 1.2 from Steam**. The mod does not work with other versions of `Game.exe`.
2. Download [MafiaCoop.exe](https://github.com/Mafinovich/MafiaCoop/releases/latest/download/MafiaCoop.exe) and start it. `update.txt` in the
   release is for the launcher, you do not need it.
3. The launcher looks for the game in Steam by itself. If it does not find it, show it the folder.
4. Type your nickname. The mod is installed when you press "Start the game" or "Join" for the first time.

Your saves and profiles stay as they are: the mod makes a profile of its own, "MafiaCoop".

**Everybody needs the same version of the mod.** The launcher updates itself when it starts.

## Playing together

**The host:** set a password if you like, press "Start the game", choose the place and the car in the game's own Free Ride menu, and send your
friends the address from the launcher.

**The others:** type the host's address (and password) and press "Join". While the host is still in the menu the launcher waits, then starts
the game by itself.

### Over the internet

The game uses UDP port **27015**. The launcher shows the addresses it finds; choose the one that fits:

| Way | What to do |
|---|---|
| **Radmin VPN, Hamachi, ZeroTier** | Everybody installs the same program and joins one network. The host sends the address the launcher shows for it |
| **Tailscale** | The same, friends have to be in your network or have your computer shared with them |
| **Without a VPN (UPnP)** | If your router supports UPnP, the launcher opens the port itself and shows the "internet" address |
| **By hand** | Forward UDP 27015 on the router to the host's computer and send your external address |
| **One local network** | The "local network" address |

UPnP depends on the router and has not been confirmed on a real one yet. If the launcher says that the router did not open the port, take a
VPN from the first line.

## Chat commands

**Enter** opens the chat. Commands start with `/` and also have Russian names; one typed in the wrong keyboard layout is understood too.

| Command | What it does | Example | Who |
|---|---|---|---|
| `/help`, `/help 2` | The list of commands, first and second page | `/help` | all |
| `/help en`, `/help ru` | The language of the mod's messages | `/help en` | all |
| `/help <command>` | About one command | `/help car` | all |
| `/car [name or number]` | Makes a car and puts you at the wheel; without a name, any car | `/car speedster` | walk |
| `/cars [word] [page]` | The list of cars, or a search in it | `/cars bolt` | walk |
| `/fix` | Your car from `/car` is as good as new. You have to drive it, without passengers | `/fix` | walk |
| `/flip` | Puts the car you drive on its wheels | `/flip` | walk |
| `/del` | Removes your empty cars made with `/car` | `/del` | walk |
| `/gun <name>`, `/gun all` | Gives a weapon with ammunition, or a set | `/gun thompson` | walk |
| `/guns` | The list of weapons | `/guns` | walk |
| `/heal` | Full health | `/heal` | walk |
| `/cops` | The police come after you | `/cops` | walk |
| `/clear` | The police stop and forget everything | `/clear` | walk |
| `/tp <nick or number>` | Moves you to a player, with your car if you drive | `/tp 2` | walk |
| `/skin [name or number]` | Changes your look; `/skin my` gives back your usual one | `/skin sailor` | walk |
| `/skins [group or word]` | The list of skins, a page is a group | `/skins 4` | walk |
| `/players` | Numbers, nicks and ping of the players | `/players` | all |
| `/me <text>` | Says what you do | `/me looks at the bridge` | all |
| `/pm <nick or number> <text>` | A message to one player | `/pm 2 hello` | all |
| `/kick <nick or number>` | Turns a player out. It is not a ban: after a restart of the game they may come back | `/kick 2` | host |
| `/pvp on`, `/pvp off` | Whether players hurt each other | `/pvp off` | host |
| `/commands on`, `/commands off` | Whether the others may use the "walk" commands | `/commands off` | host |

- **all**: everybody, always. **walk**: everybody in the "Walk" mode, unless the host has said `/commands off`. **host**: only the host.
- Each player may have up to five cars from `/car`. For a new one the oldest empty car goes away.
- With only one other player `/tp` needs no name.
- Weapons: `bat`, `knife`, `knuckles`, `crowbar`, `colt`, `revolver`, `magnum`, `police`, `thompson`, `shotgun`, `sawnoff`, `rifle`,
  `sniper`, `molotov`, `grenade`.

## Skins

By default the players are Tommy, Paulie, Sam and Salieri's man, in the order they joined. `/skin` and a number or a word of the name
changes it.

| Group | Skins |
|---|---|
| `/skins 1` Tommy | 1 in a suit, 2 in a hat, 3 in a coat, 4 in a shirt, 5 taxi driver, 6 sailor, 7 racer, 8 worker, 9 boxer, 10 in a white cap, 11 old |
| `/skins 2` Salieri's family | 12 Paulie, 13 Paulie in a coat, 14 Sam, 15 Sam in a coat, 16 Don Salieri, 17 Frank, 18 Ralph, 19 Vincenzo, 20 Luigi, 21 Sarah, 22 Salieri's man, 23 a young man of the family |
| `/skins 3` Enemies and gangsters | 24 Morello, 25 Sergio Morello, 26 Carlo in his pants, 27 gangster in a suit, 28 in a hat, 29 in a trench coat, 30 in a black coat, 31 hooligan, 32 hooligan in a cap, 33 Biff, 34 Joe, 35 Tony |
| `/skins 4` Police and services | 36 policeman, 37 fat policeman, 38 detective, 39 fireman, 40 lifeguard, 41 guard in a tuxedo, 42 port guard, 43 petrol station man, 44 station master, 45 waiter, 46 barman |
| `/skins 5` Townspeople | 47 girl in a jacket, 48 lady in red, 49 lady in a dress, 50 Alice, 51 Berta, 52 priest, 53 pianist, 54 seaman, 55 tramp, 56 worker, 57 Lucas Bertone, 58 politician, 59 farmer, 60 receptionist |

## Keys

The mod's profile differs from the original in this, everything else is as in the game and may be changed in its options:

| Key | What it does |
|---|---|
| Enter | Chat. Up and down: what you sent before, Ctrl+V: paste, Esc: close |
| Tab | The city's map, with the players and their ping |
| The use key next to a player | Shows their nickname |
| Space | Jump |
| R | Reload |
| W A S D | The car too |
| T, G | Gear up, gear down |
| Mouse wheel press | The rifle's scope |

## Settings

`MafiaCoop.ini` lies next to `Game.exe`. What you choose in the launcher comes first.

| Section | Setting | What it does | Default |
|---|---|---|---|
| `[Display]` | `Windowed`, `Width`, `Height` | Window and its size when the game is started without the launcher | `1`, `1280`, `720` |
| `[Net]` | `Mode`, `Address`, `Port`, `Nickname`, `Password` | The same without the launcher. `Mode`: `off`, `host`, `client` | `off`, `127.0.0.1`, `27015`, `Player`, none |
| `[Traffic]` | `Cars`, `Pedestrians` | How many times more than in the original, set by the host | `2.5`, `2.5` |
| `[View]` | `Detail` | How many times farther models keep their full detail. Make it less on a weak computer | `100` |
| `[View]` | `Distance` | How far the city is seen, in metres; `0`: as in the game | `2000` |
| `[Text]` | `Language` | The mod's messages: `ru`, `en`, `auto` | `auto` |
| `[Text]` | `Fonts` | `1`: the mod's Russian fonts, `0`: the game's own | `1` |
| `[Chat]` | `Key` | The chat's key: `Enter`, a letter or a digit | `Enter` |
| `[Log]` | `Net`, `Cars`, `Traffic`... | More detailed logs, for bug reports | `0` |

The password keeps strangers out, but it is not strong protection: do not use one you have elsewhere.

## Questions

**Windows warns about an unknown publisher.** The file has no paid signature. If you downloaded it from this page, press "More info", then
"Run anyway". If in doubt, build it from the sources.

**"Different versions of the mod".** Everybody has to have the same version. Restart the launcher on both computers, it will find the new one.
0.9.4 does not play with 0.9.3 and older.

**"Host not found".** Check the address, whether the host's game runs, whether both are in the same VPN network, and whether the firewall lets
`Game.exe` through.

**The antivirus removed the files.** Add the game's folder to its exceptions and press the launcher's button again.

**Where are the logs?** `MafiaCoop.log` next to `Game.exe`. A second game on the same computer writes `MafiaCoop.2.log`. A new start of the game
overwrites them, so copy them before that. They contain the players' nicknames.

**How to remove the mod?** Delete from the game's folder `scripts\MafiaCoop.asi`, the folder `scripts\MafiaCoop`,
`scripts\MafiaCoop-licenses.txt`, `MafiaCoop.ini`, `MafiaCoop*.log` and `MafiaCoop.exe` if it is there. If you have no other mods, also `d3d8.dll`,
`d3d8.ini` and `scripts\Mafia.WidescreenFix.*`. The launcher's settings are in `%APPDATA%\MafiaCoop`. The "MafiaCoop" profile can be deleted in the
game's menu.

## Reporting a bug

[Open an issue](https://github.com/Mafinovich/MafiaCoop/issues/new/choose): what you did, what you saw, what the others saw, and the version. Attach
`MafiaCoop.log` of **every** player, before anybody starts the game again. Russian and English are both fine.

## Building from the sources

You need Windows 10 or 11, Visual Studio 2022 (or its Build Tools) with "Desktop development with C++", which brings CMake, and the
[.NET SDK](https://dotnet.microsoft.com/download) 8 or newer. In "Developer PowerShell for VS 2022":

```
git clone https://github.com/Mafinovich/MafiaCoop.git
cd MafiaCoop
cmake --preset win32
cmake --build --preset release
dotnet build launcher -c Release
```

- The mod: `build\src\client\RelWithDebInfo\MafiaCoop.asi`.
- The launcher with the mod inside: `launcher\bin\Release\net48\MafiaCoop.exe`. The mod has to be built first.

The game is not needed to build. With a copy of it in `MafiaDev` in the project's folder both are copied there by themselves, and
`tools\run_two.ps1` starts two windows on one computer.

Two differences from the released file: the Russian fonts are not in the sources, because their author is unknown (the game then keeps its own),
and only the author can sign an update (`tools\release.ps1`). A launcher you built updates itself from this page as usual; `updates=off` in
`%APPDATA%\MafiaCoop\launcher.ini` turns that off.

## How the project is laid out

| Path | What is there |
|---|---|
| `src/client` | The mod, one `MafiaCoop.asi` (C++) |
| `src/client/net` | The network: ENet, the protocol in `protocol.h` |
| `src/client/players`, `vehicles`, `traffic`, `entities` | Players, cars and rails, traffic and AI, objects the host shares |
| `src/client/game/engine.h` | Everything known about the engine: addresses and offsets |
| `launcher` | The launcher (C#, WPF, .NET Framework 4.8) |
| `config` | The default settings |
| `docs/TRAFFIC_SPEC.md` | How shared traffic, police and trams work, and what was found out about the engine |
| `tools` | Two test windows, the release, small helpers |
| `third_party` | Other people's libraries, each with its licence |

The host's game is the one that decides: it runs traffic, pedestrians and police, the others show the same. Each player's own game decides about
that player and the car they drive.

## Supporting the mod

The mod is free, and updates are released to everyone at the same time. Donations are voluntary and go towards development:

- [Ko-fi](https://ko-fi.com/mafinovich): worldwide
- [Boosty](https://boosty.to/mafinovich): Russia and the CIS

## Licences

The mod's own code is under the [MIT licence](LICENSE). Other people's parts have their own, all of them are listed in [NOTICE.txt](NOTICE.txt):
mafia-sdk (Apache 2.0), MinHook and d3d8to9 (BSD 2-Clause), ENet, Ultimate ASI Loader and Mafia.WidescreenFix (MIT), Oswald (OFL 1.1).

The MIT licence does not cover the logo, the backgrounds in `launcher/assets`, the pictures in `docs/images` and the saved games in
`assets/saves.bin`: they come from the game.

Mafia: The City of Lost Heaven is the property of Take-Two Interactive. This is a free fan project, not affiliated with or endorsed by them. You
need your own copy of the game, none of its program files are here.
