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

## Related pages & where to change things

- [networking.md](networking.md) — the streams, datagram sockets and TLS a game opens with `net.h`.
- [run-loop-and-timing.md](run-loop-and-timing.md) — the tick a game handles its messages in.
- [input.md](input.md) — the action model: a game's own enum as its vocabulary, and a map of rows the game owns.
- The public header is `include/retropp/messages.h`. The implementation is `src/net/messages.cpp`: the map, and the frame a message crosses the wire as, declared in `src/net/frame.h`.
