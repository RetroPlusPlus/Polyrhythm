# Messages — a game's own vocabulary, carried between machines

`messages.h`

A game names its messages as its own enum and declares the wire format of each, field by field, in a `MessageMap`. A link carries them to the peers it is handed — over TCP, over a pair inside one process, or in datagrams — and the same map runs in a test with no network and on a network. The surface is `<retropp/messages.h>`, in namespace `retropp::net`, and a binary carries it when its code names it.

```cpp
#include "retropp/messages.h"

namespace net = retropp::net;

enum class Message : std::uint8_t { Frame, Ready, Bye };

struct LinkFrame {
    std::uint8_t  role;
    std::uint8_t  protocolState;
    std::uint8_t  payload;
    std::uint16_t sequence;
};
struct Ready {
    std::uint8_t code;
};
struct Bye {};

net::MessageMap map{
    {Message::Frame,
     net::wire(&LinkFrame::role, &LinkFrame::protocolState, &LinkFrame::payload, &LinkFrame::sequence)},
    {Message::Ready, net::wire(&Ready::code)},
    {Message::Bye, net::wire<Bye>()},
};
```

## Contents

- [The vocabulary](#the-vocabulary)
- [Declaring a wire format](#declaring-a-wire-format)
- [What crosses the wire](#what-crosses-the-wire)
- [A link and its peers](#a-link-and-its-peers)
- [Sending](#sending)
- [Reading what arrived](#reading-what-arrived)
- [When a peer stops answering](#when-a-peer-stops-answering)
- [How much a link holds](#how-much-a-link-holds)
- [One thread per link](#one-thread-per-link)
- [TLS peers](#tls-peers)
- [Datagram peers](#datagram-peers)
- [Many peers, one server](#many-peers-one-server)
- [Try it](#try-it)
- [Related pages & where to change things](#related-pages--where-to-change-things)

## The vocabulary

A game's messages are its own enum — `Frame`, `Ready`, `Bye`, whatever the game means — and a `MessageMap` holds one row per message: the message, and the wire format of the struct it carries. Every call that takes a message is templated on the game's enum, or on a plain integer id (the `MessageLike` concept), and casts it at the call to a `MessageId`, the one byte a frame begins with. The game never handles a `MessageId` itself.

A map is built in the list form above, with `declare`, or both, and `undeclare` removes a message's row:

```cpp
struct Other {
    std::uint32_t x;
};
```

```cpp
map.declare(Message::Ready, net::wire(&Other::x));
map.undeclare(Message::Bye);
```

Each message has at most one row. Declaring a message that already has a row replaces its wire format where the row stands, and the list form keeps the last row it is given for a message. `rows()` answers every row in the order its message was first declared, and `row(id)` answers the row for one `MessageId`, or `nullptr` when the message is undeclared.

The map is a plain value the game owns. Changing it is editing a copy, and a copy taken earlier keeps the rows it had:

```cpp
const net::MessageMap before = map;
map.undeclare(Message::Bye);
```

`before` still holds three rows. A map declares up to `kMaxMessages`, 256 messages, one for each `MessageId`. The vocabulary follows the grammar of the action model in [input.md](input.md), where an `ActionMap` is rows of the game's own actions.

## Declaring a wire format

`net::wire(&T::a, &T::b, …)` names a struct's fields in the order they cross the wire. Each field travels as the bytes it holds in memory, with no padding between fields and no change of byte order. A struct with a byte and then a four-byte value lies in eight bytes of memory and crosses in five:

```cpp
struct Padded {
    std::uint8_t  a;
    std::uint32_t b;
};
```

```cpp
static_assert(sizeof(Padded) == 8);
const auto padded = net::wire(&Padded::a, &Padded::b);
static_assert(decltype(padded)::kSize == 5);
```

The order is the declaration's, whatever order the fields lie in within the struct. This declaration sends `third` first, then `first`, then `second`:

```cpp
struct Three {
    std::uint8_t first  = 0x11;
    std::uint8_t second = 0x22;
    std::uint8_t third  = 0x33;
};
```

```cpp
const auto three = net::wire(&Three::third, &Three::first, &Three::second);
```

A field is an arithmetic type, `bool`, an enum, or a `std::array` of any of these, arrays of arrays included — the `WireField` concept. The struct is standard-layout, trivially copyable and default-constructible — the `WireStruct` concept — so its fields copy as bytes and a received one is built from a default value. A declaration outside either concept is refused at compile time with the concept's name in the diagnostic. A pointer is not a field, and neither is a struct: a wire struct holds its fields directly, and each one is named.

`net::wire<T>()` declares a message that carries no fields, whose frame is its header alone: `net::wire<Bye>()`.

What `wire` answers is a `Wire<T, F...>`: its `kSize` is the fields' bytes on the wire, known at compile time, and its `format` is the `WireFormat` a row holds. A `WireFormat` answers `size()`, the same bytes; `fields()`, each field's offset in the struct and its width, in the order they cross; and `type()`, a tag naming the struct, the same for every format of one struct. A struct whose fields exceed `kMaxFrameBytes`, 65535 bytes, is refused at compile time.

## What crosses the wire

A message crosses the wire as a frame: a three-byte header, `kFrameHeaderBytes`, and then its fields. The header is the message's id and then the length of its fields as two bytes, least significant first, written the same on every machine. The fields follow in the declaration's order, each as the bytes it holds in memory, so a multi-byte field keeps the byte order of the machine that sent it.

The `Frame` message of the map above, carrying `LinkFrame{.role = 0x29, .protocolState = 0x02, .payload = 0x7A, .sequence = 0x1234}`, crosses as eight bytes:

| Bytes | What they are |
|---|---|
| `00` | the message's id: `Message::Frame` |
| `05 00` | the length of the fields: 5 |
| `29` | `role` |
| `02` | `protocolState` |
| `7A` | `payload` |
| `34 12` | `sequence`, as a little-endian machine holds `0x1234` |

A receiver that has no row for a frame's message drops the frame: the length tells it where the next header begins, so a stream stays in step. A frame whose length differs from the receiver's row for its message is dropped the same way. A datagram carries exactly one frame, and a datagram that is not one whole frame is dropped.

## A link and its peers

A `Link` carries a map's messages to the peers on the transports it is handed. The game constructs it and hands it a copy of its map with `messages(map)`, which replaces the link's vocabulary wholesale. A link needs no window and no `Platform`, so a server with neither holds one the same way a windowed game does. A link is neither copied nor moved; a game that replaces one holds it in a `std::optional` or a `std::unique_ptr`:

```cpp
link.emplace();
link->messages(messages);
const net::Taken taken = udp ? link->bind({.port = 0}) : link->listen({.port = 0});
```

Each transport is a row handed to the link, and each call answers a status beside what it made:

| Call | Answers | What it makes |
|---|---|---|
| `open(const Tcp&)` | `Joined{status, peer}` | a dialed TCP stream, waiting at most the row's timeout; its far end is a peer |
| `open(const Tcp&, const TlsClientConfig&)` | `Joined` | the same with TLS, settled before the far end is a peer |
| `open(const InProcess&)` | `Joined` | one end of a named in-process pair; the other end is a peer |
| `open(const Udp&)` | `Joined` | a datagram peer at an address, which this side speaks to first |
| `listen(const Endpoint&, int backlog = 16)` | `Taken{status, port}` | a listening TCP port; whoever dials in is a peer |
| `listen(const Endpoint&, const TlsServerConfig&, int backlog = 16)` | `Taken` | the same over TLS |
| `bind(const Endpoint&)` | `Taken` | a bound UDP port; whoever sends it a declared message is a peer |

`Joined::peer` is the new peer's index when the status is `Ok`, and `-1` otherwise: a dial that fails makes no peer. `Taken::port` is the port taken — the one the operating system chose when the endpoint asked for port 0. A link may listen on several ports and bind several. An empty host is every interface's IPv4 address when listening or binding and the loopback when dialing, as in [networking.md](networking.md). A dial waits inside the call, as `net::open` does:

```cpp
const net::Joined dialed =
    udp ? link->open(net::Udp{.host = target->host, .port = target->port})
        : link->open(net::Tcp{.host = target->host, .port = target->port, .timeout = 1000ms});
```

The in-process pair carries the same map with no network, which is how a test runs it:

```cpp
const net::Joined a = first.link.open(net::InProcess{.pair = "lan link verify"});
const net::Joined b = second.link.open(net::InProcess{.pair = "lan link verify"});
```

Peers are indexed in the order they arrived, dialed or accepted, from 0, and an index stays with its peer for the link's life. `peerCount()` is one past the last index; a peer that closes keeps its index, and the next peer takes the next one. `peer(n)` answers a `Peer`, a view of the link and that index, with `connected()`, `status()`, `address()`, `index()`, `send`, `arrived` and `close()`. `address()` is the endpoint a dialed stream peer was opened with; for a datagram peer it is the literal address and port its datagrams travel to and from; and it is empty for a peer accepted on a listening port and for the far end of an in-process pair. An index with no peer behind it — `peer(5)` on a link with one peer, or `peer(-1)` — is a view of no peer: `connected()` is false, `status()` is `Closed`, a send answers `Closed`, and nothing arrives from it.

## Sending

`link.send(message, value)` sends to every connected peer, and `link.peer(n).send(message, value)` sends to one. A send encodes the value as a frame and queues it, and the link's thread writes it, so the call returns at once:

```cpp
(void)link->send(Message::Position, mine);
```

| `send` answers | When |
|---|---|
| `Ok` | the frame is queued to every peer the send addressed |
| `WouldBlock` | a peer's outgoing bytes have no room for the frame within `kStreamBudget`; on the link's send, the peers with room took it |
| `Closed` | no peer is connected, or the addressed peer is gone |
| `Undeclared` | the message is not in the map, or its row declares another struct than the value's; nothing was sent |

A link with no map answers `Undeclared` to every send.

## Reading what arrived

`link.arrived<T>(message)` takes every `message` that arrived from every peer since the last read — peer by peer in index order, and in arrival order within a peer — and `link.peer(n).arrived<T>(message)` takes those from one peer. The frames of other messages stay where they are for their own read. A read of a message the map does not declare, or with a `T` other than its row's struct, takes nothing.

```cpp
for (const net::Arrived<Position>& arrived : link->arrived<Position>(Message::Position)) {
    peerAt = arrived.value;
}
```

Each `Arrived<T>` carries:

| Field | What it is |
|---|---|
| `value` | the message's fields, copied into a default-constructed `T`; a member the wire format does not name keeps its default |
| `peer` | the index of the peer that sent it |
| `sequence` | its place among everything that peer delivered, counting every message, 0 for the first |
| `at` | the instant the link read its bytes off the transport, as `std::chrono::nanoseconds` on `std::chrono::steady_clock`, the clock `SteadyClock` answers; messages cut from one read share one instant |

`sequence` is the order one peer's messages arrived in, which orders two different messages against each other. A game that pairs a reply with the message it answers does so by a field of its own struct.

The span `arrived` answers lies in storage the link keeps for that message. It is valid until the next `arrived` of the same message on the same link, through the link or any of its peers, and the storage is reused, so a game that reads every tick allocates nothing once the storage has grown. A message read is gone from the link: a second read takes only what arrived after the first.

## When a peer stops answering

| `status()` | `connected()` | When |
|---|---|---|
| `Ok` | true | messages reach the peer and arrive from it |
| `WouldBlock` | false | a peer accepted on a TLS port, its handshake still running |
| `Untrusted` | false | that handshake refused the peer's certificate |
| `Closed` | false | the peer closed, the link hung up on it, its transport failed, or the index has no peer |

`lan_link` reads its peer gone with `link->peer(peer).connected()` and searches again with a fresh link. `peer(n).close()` hangs up on a peer: it reads not connected at once and `Closed` from then on, and the far end's link reads its own peer closed. What a peer delivered before it closed stays readable, and its index stays its own.

A datagram peer reads differently, because datagrams carry no connection: it is connected from the moment it is a peer until the link hangs up on it, and its `status()` is what the last send to it answered, or `Closed` once it is hung up on. Whether a datagram peer is still there is the game's to judge from what arrives, as [Datagram peers](#datagram-peers) describes.

## How much a link holds

A link holds at most `kStreamBudget`, 128 KiB, for each peer in each direction. A send that would take a peer's outgoing bytes past the budget answers `WouldBlock`, and a send after the link's thread has written them is taken. The largest frame, `kFrameHeaderBytes + kMaxFrameBytes` bytes, fits well inside the budget.

From a stream peer, messages that arrived and have not been read pass the budget only by the frame being read when they reached it; from there the link reads nothing more from that peer until the game reads them below it. Over TCP the sender is then held by the connection's own window — its link's outgoing bytes fill and its sends answer `WouldBlock` — and nothing is lost.

From a datagram peer, a link holds at most `kDatagramRing`, 128, messages that have not been read. A message that arrives while that many are waiting pushes out the oldest of them, so a game that reads late reads the newest, in the order they arrived.

## One thread per link

A link moves bytes on one thread of its own, started by the first transport that answers `Ok` and joined when the link is destroyed. The thread waits on every socket the link holds at once, and a send, a new transport, a hang-up and bytes arriving on an in-process pair each wake it, so it takes no time while nothing happens and a send reaches its transport on the wake the send causes. Messages the game sent before it destroyed its link are written on the way out.

A link and its peers are used from one thread at a time, the game's. A send and a read take the link's lock briefly, and encoding and decoding happen on the game's thread. The link's thread never calls into the game: what arrived waits until the game reads it.

## TLS peers

A dialed TLS peer is settled before it is a peer. `open(const Tcp&, const TlsClientConfig&)` dials, brings TLS up and drives the handshake within the row's timeout, as `net::open` does with the same arguments; an empty `hostname` takes the row's host, and `Untrusted` or `TimedOut` makes no peer:

```cpp
const net::Joined joined = client.open(net::Tcp{.host = "127.0.0.1", .port = taken.port, .timeout = kSettle},
                                       net::TlsClientConfig{.hostname = "localhost", .pinned = {pinned}});
```

A port listening with a `TlsServerConfig` presents that identity to whoever dials in:

```cpp
const net::Taken taken = server.listen({.host = "127.0.0.1", .port = 0},
                                       net::TlsServerConfig{.identity = identity, .password = kPassword});
```

An accepted peer appears at once and reads `WouldBlock`, not connected, while its handshake runs; it is connected once the handshake settles, and reads `Untrusted` or `Closed` when it does not. A message sent with `peer(n).send` to a peer whose handshake is running waits and goes once it settles; the link's send reaches connected peers only. Each accepted peer's handshake runs on its own, so a slow client holds back only itself. **On Linux the TLS library is the system's OpenSSL, which the player's machine must have at run time.**

## Datagram peers

A datagram peer is reached in UDP datagrams, one message to a datagram. `bind` takes a UDP port, and whoever sends it a declared message is a peer from that datagram on; `open(const Udp&)` makes a peer at an address, one this side speaks to first. In `lan_link`'s check over datagram peers, one link binds and the other opens a peer at its port:

```cpp
const net::Taken taken = second.link.bind({.host = "127.0.0.1", .port = 0});
```

```cpp
const net::Joined opened = first.link.open(net::Udp{.host = "127.0.0.1", .port = taken.port});
```

`open(const Udp&)` resolves the host once, in the call, and answers `Unreachable` when it does not resolve. The peer's `address()` is the literal address the host resolved to, with the port, which is the form the operating system names a datagram's sender in. The link sends to the peers it opened from a datagram socket of its own — one for IPv4 peers and one for IPv6, each on a port the operating system picks — and the far end sees their datagrams come from that port. A datagram reaching that socket is a peer's only when it comes from exactly the peer's address and port; one from anywhere else is dropped. A datagram reaching a bound port from an address that belongs to no peer makes a new peer, whose `address()` is where it came from. Stream peers and datagram peers share one link's map and its indices, and the link's send reaches both.

A datagram that is not exactly one frame of a declared message at its row's length is dropped, as [What crosses the wire](#what-crosses-the-wire) describes. A message is sent as one datagram, so one larger than the operating system sends in a datagram — about 64 KB over IPv4 — is dropped by the sending link, and the messages after it still go.

A datagram peer is connected until the link hangs up on it, whether or not the far end is still there, so its liveness is the game's to read from what arrives: `lan_link --udp` judges its peer gone when no position has arrived for 120 ticks. A datagram peer the link hangs up on is not told; the datagrams it sends from then on are dropped.

## Many peers, one server

A server is a link that listens: every copy that dials in is a peer, at the next index. It declares a map, sends and reads with the same calls a two-party game makes, and `Arrived::peer` names which copy sent each message. `examples/link_room/` is a room built this way — a server with no window, and windowed copies that dial it. Its messages are its own: a copy sends its `Position` every tick, and the server answers with a `Welcome` carrying the copy's seat, a `Seat` for every other player, and a `Left` when a player's link closes.

```cpp
enum class Message : std::uint8_t { Position, Welcome, Seat, Left };
```

```cpp
[[nodiscard]] net::MessageMap roomMessages() {
    return net::MessageMap{
        {Message::Position, net::wire(&Position::x, &Position::y)},
        {Message::Welcome, net::wire(&Welcome::seat)},
        {Message::Seat, net::wire(&Seat::seat, &Seat::x, &Seat::y)},
        {Message::Left, net::wire(&Left::seat)},
    };
}
```

A player's seat is the index of the peer its positions arrive from, which stays its own for the link's life. The server reads every position from every peer, and answers a player's first one with a send to that one peer:

```cpp
for (const net::Arrived<Position>& arrived : link.arrived<Position>(Message::Position)) {
    Player& player = players[static_cast<std::size_t>(arrived.peer)];
    player.at      = arrived.value;
    if (!player.welcomed) {
        (void)link.peer(arrived.peer).send(Message::Welcome,
                                           Welcome{.seat = static_cast<std::uint16_t>(arrived.peer)});
        player.welcomed = true;
    }
}
```

A player whose peer reads closed has left, and the link's own send tells every player still connected:

```cpp
const bool connected = link.peer(static_cast<int>(seat)).connected();
if (players[seat].connected && !connected) {
    (void)link.send(Message::Left, Left{.seat = static_cast<std::uint16_t>(seat)});
}
```

A copy that dials again after it left is a new peer at the next index, and so a new seat.

One stream carries a peer's messages in the order they were sent, and each message is read with its own `arrived`. A copy reads the `Seat` messages before the `Left` ones, so a seat's last position, sent ahead of its `Left`, is read first and the `Left` removes it; `Arrived::sequence` orders them exactly when a game needs that.

The server needs no window, no GPU device and no `Platform`. It holds its link, listens, and ticks in a run loop over a `SteadyClock`, sleeping a quarter of a tick after each advance so it wakes about four times a tick:

```cpp
const net::Taken taken = server.link.listen({.port = port});
```

```cpp
SteadyClock clock;
RunLoop     loop{clock};
loop.simTick([&](const InputState&) { server.tick(); });
for (;;) {
    loop.advance();
    std::this_thread::sleep_for(loop.tickPeriod() / 4);
}
```

## Try it

`examples/lan_link/` is two copies of one program that find each other on the local network and link. Each player's position travels as a declared message on a link, and each square moves on both screens. Finding a peer is in [networking.md](networking.md#finding-a-peer-on-the-local-network), and the run is described in that page's [Try it](networking.md#try-it). With `--udp` on both copies the positions travel in datagrams between datagram peers. Its `--verify` carries positions between two links over the in-process pair, over a loopback socket and over datagram peers, and reads a peer that closed as not connected.

`examples/link_room/` is a room of any number of players. Start the server on any machine with `--serve`, which listens on port 47625, or on the port given after it, and prints the address and port a copy joins with; then start copies on that machine or others with `--join` and that address and port. Each player's square moves on every screen, each seat in a color of its own, and a copy that closes leaves the others' screens. A copy whose server hangs up dials again. Its `--verify` runs a server and three copies on the loopback in one process: every copy is welcomed with its own seat, each holds the other two positions under their seats, the two that stay hear when the third leaves, and the server reads which peer sent each position.

## Related pages & where to change things

- [networking.md](networking.md) — the streams, datagram sockets and TLS a game opens with `net.h`.
- [run-loop-and-timing.md](run-loop-and-timing.md) — the tick a game handles its messages in.
- [input.md](input.md) — the action model: a game's own enum as its vocabulary, and a map of rows the game owns.
- The public header is `include/retropp/messages.h`. The implementation is `src/net/messages.cpp` — the map, and the frame a message crosses the wire as, declared in `src/net/frame.h` — and `src/net/link.cpp`: the link, its peers and its thread.
- The worked examples are `examples/lan_link/main.cpp`: the position message, and the link that carries it between two copies over TCP or, with `--udp`, between datagram peers; and `examples/link_room/main.cpp`: a server with no window that welcomes each copy that dials it with its seat and relays every player's seat and position to every other player.
