# mesh-deck

A Meshtastic and MeshCore client for Linux, written in C with [LVGL](https://lvgl.io) (v9.6). It runs the LoRa radio itself, the one on a HackerGadgets AIO board or the one on a LoRa board plugged into USB, so there's no meshtasticd, web server, command-line options or config file to set up. Made for the uConsole and for any arm64 or x86 PC, and built the same way as [gps-client](https://github.com/ak-rex/gps-client) and [adsb-radar](https://github.com/ak-rex/adsb-radar): same look, a window on a desktop and fullscreen without one, same map tiles.

It sends and receives on both, lets the sender know it got the message, and takes on a role the way any other node does: passing on other people's packets, tracking, running a room.

## What you see

The **MESHTASTIC** / **MESHCORE** button at the top switches networks. Each one keeps its own nodes, messages and settings, and the radio listens to one at a time.

- **CHATS:** messages on your channels and private ones to you, with who sent them, when, and how many hops they took. Replies and reactions say what they answer. Write at the bottom; the button next to the box picks the channel, node or room it goes to.
- **NODES:** every node heard, latest first. Tap one for its board, role, signal, battery, uptime, position and weather readings. Green is direct, yellow came through other nodes, grey hasn't been heard for 2 hours. **MSG** writes to that node privately, **STAR** marks it for the Client Base role.
- **MAP:** the nodes that share a position. Tap one to pick it, drag to look around, **SHOW ALL** fits them all in, **STYLE** changes the map.
- **RADIO:** region, preset and frequency slot, your role, the frequency, packet counts and the noise level. Your channels, your name, transmitting on or off, sharing your position, and how long you've been on the air this hour.
- **LOG:** every packet as it comes in, including the ones on channels you don't have the key for.

**CLEAR** on the CHATS tab empties the chats, and on the NODES tab the node list, for the network you're on. The first press asks, a second one within 5 seconds clears. On a small screen it's a trash can. Clearing the chats also drops messages still waiting to go out, and empties your room. Clearing the nodes also forgets their stars and keys: nodes come back as they're heard, and their keys when they announce themselves.

Private messages between other nodes show in the log as locked. Emoji show as `?`.

## Starting

    mesh-deck

It finds the radio by itself: the AIO board's if there is one, a LoRa board on USB if there isn't. Pick your region on the RADIO tab the first time. It's remembered, along with everything else you set and the nodes and messages, in `~/.local/share/mesh-deck`.

The pencil buttons on the RADIO tab change the rest:

- **CHANNELS** adds and removes channels, up to 8 on each network. Copy the name and key from the phone app. On Meshtastic a channel with no key uses the public one.
- **YOUR NAME** is what other people see, on both networks.
- **YOUR POSITION** takes a latitude and longitude, if you don't have a GPS on it.

Ctrl+V pastes when it's running in a window.

## Sending

Nothing goes out until a region is picked, or a preset on MeshCore. TRANSMIT on the RADIO tab turns everything off and leaves it listening. On Meshtastic the app announces your name and key when it starts, when you change your name or role, then every 3 hours.

| Next to your message | Means |
|---|---|
| sending | waiting for a gap on the channel |
| one tick, sent | it went out |
| two ticks, passed on | another node repeated it |
| two ticks, delivered | the node you wrote to answered that it has it |
| a cross | it didn't get there, and why |

- Private messages are encrypted for that one node, with the keys Meshtastic and MeshCore use. On Meshtastic they need the other node's key, which arrives with its node info. If the app doesn't have it, it asks for it.
- If a Meshtastic node's key changes, the app keeps the old one and asks before it uses the new one.
- On Meshtastic a message is up to 200 bytes. Channel messages go out up to 3 times if nobody repeats them, private ones up to 5.
- A private message that comes in gets an answer, so the sender sees it delivered. A Meshtastic channel message has no answer of its own: the sender knows somebody heard it when a node passes it on, which this app does in every role but Client Mute. MeshCore has no answer for channel messages.
- The app listens before it sends, keeps to each region's power limit, and stops when a region's hourly airtime is used up.
- Your keys are in `~/.local/share/mesh-deck/identity`: keep that file private, and copy it to stay the same node on another machine.

Your position is private until you turn it on with YOUR POSITION on the RADIO tab. It comes from the GPS, found by itself on any onboard serial port, which only one program can read at a time, or from the one you typed in. On a public channel it's rounded to about 3 km.

## Roles

ROLE on the RADIO tab sets what your node does for the rest of the mesh. Each network keeps its own, and a change takes effect right away. TRANSMIT off stops all of it.

| Meshtastic role | What the app does |
|---|---|
| Client | passes on what it hears, unless another node does it first. It starts on this one |
| Client Mute | passes on nothing |
| Client Base | like Client, but always passes on for nodes you star |
| Client Hidden | passes on your own channels only, never announces itself |
| Router | always passes on, first in line |
| Router Late | always passes on, after everyone else |
| Tracker | like Client, sends your position hourly and when you move |
| Sensor | like Client, sends battery and uptime hourly |
| Lost and Found | like Client, posts your position in the chat every 5 minutes |
| TAK | like Client, announces itself once a day |
| TAK Tracker | like TAK, sends your position to ATAK every 3 minutes |

- Tracker, Lost and Found and TAK Tracker only send a position if YOUR POSITION is on. On a public channel it's rounded to about 3 km.
- Other people's Meshtastic apps leave out the message button for a Router, Router Late, Tracker, Sensor or TAK Tracker.

| MeshCore role | What the app does |
|---|---|
| Companion | sends and receives for you, passes on nothing. It starts on this one |
| Repeater | passes everything on, answers status requests |
| Room Server | keeps the last 32 posts for people who log in |
| Sensor | answers battery requests |

- A room needs a password before anybody gets in: tap ROLE, or press Enter on it, and type one of up to 15 letters. It holds 32 people, and they stay in until you change the password. When it's full, the next one takes the place of whoever has been quiet the longest.
- To post in your own room, pick YOUR ROOM next to the box on the CHATS tab. A post is up to 151 bytes.
- Repeater, Room Server and Sensor announce themselves when you switch to them, then every 47 hours.
- Nobody can change your settings over the air.

## MeshCore

- Pick your preset on the RADIO tab the first time. They're the ones the MeshCore app suggests, and each sets the frequency and the rest of the radio.
- The Public channel is there from the start. A hashtag channel, like `#name`, needs no key. A private one takes the key the way the MeshCore app shows it.
- Nodes show up when they advertise themselves. An advert with a bad signature is ignored.
- The name on a channel message is whatever the sender typed. MeshCore doesn't sign those.
- Channel messages go out once, with your name in front. Name and message together are up to 160 bytes.
- Private messages are up to 160 bytes and go to people's nodes, not repeaters, rooms or sensors. They take the last route that worked, twice, then go out to the whole mesh, twice.
- The other person can only read a private message if their radio has heard your announcement. The app sends one before your first private message, and again if the last one is a day old. YOUR NAME on the RADIO tab, or N, sends one any time. If you share a position, it's in there, rounded to about 3 km.
- Other people's private messages, logins and requests show in the log as locked.

## uConsole with the HackerGadgets AIO board

- The radio is on `/dev/spidev1.0`, with IRQ on GPIO 26, busy on 24 and reset on 25.
- `/boot/firmware/config.txt` needs `dtparam=spi=on` and `dtoverlay=spi1-1cs`.
- Your user needs the `spi` and `gpio` groups.
- Only one program can use the radio: `sudo systemctl stop meshtasticd` first if you have it.

## LoRa boards on USB

Plug one in and the app runs its LoRa chip directly, on both networks. It loads a small program into the board's memory that passes bytes between USB and the radio, works out which board it is by how the radio is wired, and remembers it for next time.

It takes boards with an ESP32-S3 and an SX1262:

| Make | Boards |
|---|---|
| Seeed Studio | Wio Tracker L2, XIAO ESP32-S3 with the Wio-SX1262 |
| Heltec | V3, V4, Wireless Stick Lite V3, Wireless Tracker, Wireless Paper, Vision Master, Capsule Sensor V3, Sensor Hub, RC32 |
| LilyGO | T-Deck, T-Deck Pro, T3-S3, T-Beam Supreme, T-Beam 1W, T-Lora Pager, T-Watch S3, T-Watch Ultra, T5 e-paper, T-Connect Pro, T-ETH-Elite, T-Energy-S3 |
| RAK | 3112, 3312, WisMesh Tap V2 |
| Elecrow | ThinkNode M2, M5 and G3, CrowPanel e-paper, CrowPanel Advance |
| M5Stack | Cardputer ADV with the LoRa cap |
| B&Q | Station G2, Station G3 |
| Others | EBYTE EoRa-S3, LINK32 S3, TrackSenger, Hackaday Communicator, and boards wired like any of these |

- Nothing is written to flash. Quit the app and the board restarts into its own firmware. If the app dies, that happens by itself within about 15 seconds.
- The firmware on the board isn't used. The app is the node, with its own name, key, channels and settings, and the phone app can't reach the board while it's running.
- If the board is asleep, the app says so. Press a button on it and the app takes it from there.
- To look for a radio, the app restarts a board it hasn't seen before. If there's no radio it can use, it leaves that board alone from then on. The round arrow on STATE on the RADIO tab, or L, looks again. Boards whose USB chip carries the stock serial number `0001` all look the same, so those are looked at again each time the app opens or they're plugged in.
- Boards are found by their USB port: the ESP32-S3's own, a CP210x, or a CH343 or CH9102. A CH340 is never touched.
- Your user needs the `dialout` group, and only one program can use the port at a time.

## Keys

| Key | Does |
|---|---|
| 1-5, Tab, Shift+Tab | switch tabs |
| Up, Down, Page Up, Page Down | scroll, pick a node, move the map, pick a setting on the RADIO tab |
| + and - | zoom the map, change the picked radio setting |
| Enter | in CHATS, write and send; show the picked node on the map; on the map, show all; on the RADIO tab, change the picked setting |
| Tab, Esc | while writing: pick who gets it, stop writing |
| Tab, Enter, Esc | while changing a setting: next box, save, go back |
| S | on the MAP tab: change the map. On the NODES tab: star the picked node, on Meshtastic |
| W | write to the picked node |
| T, P, N | on the RADIO tab: transmitting on or off, your position, announce yourself on MeshCore |
| L | on the RADIO tab: look for a radio again, when a board on USB has none |
| Space | pause the log |
| C | clear the chats, the node list or the log, whichever is open. The first two ask: C again clears |
| M | switch between Meshtastic and MeshCore |
| A | about |
| Q, Esc | quit |

## Building

    sudo apt install gcc-aarch64-linux-gnu libsdl2-dev libcurl4-openssl-dev
    make

For x86, `make CC=gcc`. `make test` runs the tests. The bridge comes built in `src/bridge_code.h`; `make bridge` rebuilds it from `bridge/esp32s3.c` with Espressif's Xtensa compiler.

## Building the .deb

    make
    rsync -a --delete --exclude=.gitkeep mesh-deck/ build/mesh-deck/
    install -D -m 755 build/aarch64-linux-gnu/mesh-deck build/mesh-deck/usr/bin/mesh-deck
    dpkg-deb --root-owner-group --build build/mesh-deck build/mesh-deck.deb

For amd64, build with `make CC=gcc`, install `build/x86_64-linux-gnu/mesh-deck` and set `Architecture: amd64` in `build/mesh-deck/DEBIAN/control`. The package depends on `libc6 (>= 2.38), libsdl2-2.0-0, libcurl4t64`, puts a Mesh Deck entry in the Accessories menu and in the Cardputer Zero's APPLaunch, and installs a man page (`man mesh-deck`).

## Releases

Pushing a tag like `v0.4` runs `.github/workflows/release.yml`: it builds and tests on amd64 and arm64 in Debian trixie, packages both debs and publishes them as `mesh-deck-amd64.deb` and `mesh-deck-arm64.deb` on a GitHub release, with the top changelog entry as the notes. The tag has to match the version in the Makefile and `DEBIAN/control`.

## License

GPL-3.0, see [LICENSE](LICENSE). The region table, presets, packet format and roles follow the [Meshtastic firmware](https://github.com/meshtastic/firmware), which is GPL-3.0. The MeshCore packet format, presets and roles follow [MeshCore](https://github.com/meshcore-dev/MeshCore), which is MIT. The signature check and curve math in `ed25519` is Orson Peters' library, zlib license. LVGL is MIT. Not connected with or endorsed by Meshtastic or MeshCore. Meshtastic is a registered trademark of Meshtastic LLC.
