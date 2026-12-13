// Link room — one server with no window, and any number of windowed copies that dial it. Each player's square
// moves on every screen.
//
// The server is a net::Link listening on a TCP port, ticked by a RunLoop over a SteadyClock: no window, no GPU
// device and no Platform. Every peer that dials in is a player, and its seat is its peer index. Each tick the
// server reads every player's position, welcomes a player whose first position arrived with its seat, tells every
// player when another player's link closes, and sends each player the seat and position of every other player.
//
// A copy dials the server and sends its position every tick. It draws its own square, and a square for every seat
// the server sends it, each seat in a color of its own. When the server hangs up, the copy dials again; the dials
// that fail are spaced by backoffDelay.
//
// Keys:
//   ARROWS      move your square
//
// Modes:
//   --serve [port]     no window: the server, on the port given or 47625. It prints the port and runs until the
//                      process is ended.
//   --join host:port   the window: dials the server at that address
//   --verify           no window: a server and three copies on the loopback in one process — every copy is
//                      welcomed with its own seat, holds the other two positions under their seats, hears when a
//                      copy leaves, and the server reads which peer sent each position. One line per check; exits
//                      nonzero on any miss (CI runs this on every platform).

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>

#include "retropp/asset_policy.h"
#include "retropp/clock.h"
#include "retropp/draw_state.h"
#include "retropp/engine_config.h"
#include "retropp/geometry.h"
#include "retropp/input.h"
#include "retropp/input_actions.h"
#include "retropp/messages.h"
#include "retropp/net.h"
#include "retropp/palette.h"
#include "retropp/renderer.h"
#include "retropp/run_loop.h"
#include "retropp/sdl_platform.h"
#include "retropp/viewport.h"
#include "retropp/windowed_host.h"

namespace {

using namespace retropp;
using namespace std::chrono_literals;
namespace net = retropp::net;

// ── The room's messages ───────────────────────────────────────────────────────────────────────────
// A copy sends its Position every tick. The server answers a copy's first position with Welcome and the copy's
// seat, sends every copy a Seat for each other player every tick, and sends every copy Left when a player's link
// closes. A seat is the player's peer index on the server's link.
enum class Message : std::uint8_t { Position, Welcome, Seat, Left };

struct Position {
    std::uint16_t x = 0;
    std::uint16_t y = 0;

    bool operator==(const Position&) const = default;
};
struct Welcome {
    std::uint16_t seat = 0;
};
struct Seat {
    std::uint16_t seat = 0;
    std::uint16_t x    = 0;
    std::uint16_t y    = 0;
};
struct Left {
    std::uint16_t seat = 0;
};

[[nodiscard]] net::MessageMap roomMessages() {
    return net::MessageMap{
        {Message::Position, net::wire(&Position::x, &Position::y)},
        {Message::Welcome, net::wire(&Welcome::seat)},
        {Message::Seat, net::wire(&Seat::seat, &Seat::x, &Seat::y)},
        {Message::Left, net::wire(&Left::seat)},
    };
}

constexpr std::uint16_t kServerPort = 47625;

// ── The server ────────────────────────────────────────────────────────────────────────────────────
// One player per peer of the server's link, at the peer's index.
struct Player {
    std::optional<Position> at;                 // the last position the player sent
    bool                    welcomed  = false;  // Welcome went to the player
    bool                    connected = false;  // the player's peer read connected at the last tick
};

struct Server {
    net::Link           link;
    std::vector<Player> players;

    Server() { link.messages(roomMessages()); }

    void tick() {
        players.resize(static_cast<std::size_t>(link.peerCount()));

        for (const net::Arrived<Position>& arrived : link.arrived<Position>(Message::Position)) {
            Player& player = players[static_cast<std::size_t>(arrived.peer)];
            player.at      = arrived.value;
            if (!player.welcomed) {
                (void)link.peer(arrived.peer).send(Message::Welcome,
                                                   Welcome{.seat = static_cast<std::uint16_t>(arrived.peer)});
                player.welcomed = true;
            }
        }

        // A player whose peer read connected at the last tick and reads closed at this one has left; every player
        // still connected hears it.
        for (std::size_t seat = 0; seat < players.size(); ++seat) {
            const bool connected = link.peer(static_cast<int>(seat)).connected();
            if (players[seat].connected && !connected) {
                (void)link.send(Message::Left, Left{.seat = static_cast<std::uint16_t>(seat)});
            }
            players[seat].connected = connected;
        }

        // Every connected player hears where every other connected player is. A player that left is never sent
        // again, so the Left a copy reads comes after the last Seat that names the same seat.
        for (std::size_t to = 0; to < players.size(); ++to) {
            if (!players[to].connected) continue;
            for (std::size_t from = 0; from < players.size(); ++from) {
                if (from == to || !players[from].connected || !players[from].at) continue;
                (void)link.peer(static_cast<int>(to))
                    .send(Message::Seat, Seat{.seat = static_cast<std::uint16_t>(from),
                                              .x    = players[from].at->x,
                                              .y    = players[from].at->y});
            }
        }
    }
};

// The first v4 address another machine on the network dials to reach this one.
[[nodiscard]] std::optional<std::string> networkAddress() {
    for (const net::Interface& iface : net::localAddresses()) {
        if (!iface.loopback && iface.address.find(':') == std::string::npos) return iface.address;
    }
    return std::nullopt;
}

[[noreturn]] void serve(Server& server, std::uint16_t port) {
    const std::optional<std::string> address = networkAddress();
    std::printf("link room: serving on port %u; a copy joins with --join %s:%u\n", static_cast<unsigned>(port),
                address.value_or("this machine's address").c_str(), static_cast<unsigned>(port));
    std::fflush(stdout);

    // The loop ticks the server at the run loop's rate and sleeps a quarter of a tick after each advance, so it
    // wakes about four times a tick and never spins.
    SteadyClock clock;
    RunLoop     loop{clock};
    loop.simTick([&](const InputState&) { server.tick(); });
    for (;;) {
        loop.advance();
        std::this_thread::sleep_for(loop.tickPeriod() / 4);
    }
}

// ── A copy ────────────────────────────────────────────────────────────────────────────────────────
// A copy's link to the server, and what the server told it: its seat, and every other player's position.
struct Client {
    net::Link                         link;
    Position                          mine;
    std::optional<std::uint16_t>      seat;
    std::map<std::uint16_t, Position> others;    // every other player's last position, by seat
    std::vector<std::uint16_t>        departed;  // the seats a Left named, in the order they arrived

    Client() { link.messages(roomMessages()); }

    // Send this player's position, then read what the server sent. Seats are read before departures: a Seat
    // that names a departed seat arrived ahead of its Left, so reading the departures last leaves no departed
    // seat on the board.
    void tick() {
        (void)link.send(Message::Position, mine);
        for (const net::Arrived<Welcome>& welcome : link.arrived<Welcome>(Message::Welcome)) {
            seat = welcome.value.seat;
        }
        for (const net::Arrived<Seat>& other : link.arrived<Seat>(Message::Seat)) {
            others[other.value.seat] = Position{.x = other.value.x, .y = other.value.y};
        }
        for (const net::Arrived<Left>& left : link.arrived<Left>(Message::Left)) {
            others.erase(left.value.seat);
            departed.push_back(left.value.seat);
        }
    }

    [[nodiscard]] bool up() noexcept { return link.peer(0).connected(); }
};

// ── --verify ──────────────────────────────────────────────────────────────────────────────────────
constexpr std::chrono::milliseconds kSettle  = 5000ms;
constexpr std::size_t               kClients = 3;

// Every position copy c sends has x in [100·c, 100·c + 99], so a position names the copy that sent it.
[[nodiscard]] Position firstPosition(std::size_t c) {
    return Position{.x = static_cast<std::uint16_t>(100 * c + 10), .y = static_cast<std::uint16_t>(50 + c)};
}
[[nodiscard]] Position secondPosition(std::size_t c) {
    return Position{.x = static_cast<std::uint16_t>(100 * c + 20), .y = static_cast<std::uint16_t>(60 + c)};
}

[[nodiscard]] const char* statusName(net::Status status) {
    switch (status) {
        case net::Status::Ok:          return "Ok";
        case net::Status::WouldBlock:  return "WouldBlock";
        case net::Status::Closed:      return "Closed";
        case net::Status::Refused:     return "Refused";
        case net::Status::Unreachable: return "Unreachable";
        case net::Status::TimedOut:    return "TimedOut";
        case net::Status::Other:       return "Other";
        case net::Status::Truncated:   return "Truncated";
        case net::Status::Untrusted:   return "Untrusted";
        case net::Status::Undeclared:  return "Undeclared";
    }
    return "?";
}

// The server and three copies, each copy's link dialed to the server's port on the loopback.
struct Room {
    std::unique_ptr<Server>                        server = std::make_unique<Server>();
    std::array<std::unique_ptr<Client>, kClients> clients{};

    // One round: each copy's tick, then the server's, then a millisecond's pause for the links' threads.
    void round() {
        for (const std::unique_ptr<Client>& client : clients) {
            if (client) client->tick();
        }
        server->tick();
        std::this_thread::sleep_for(1ms);
    }

    // Rounds until `done` answers true, or until kSettle passes. Answers `done` at the end.
    template <typename Done>
    bool settle(Done done) {
        const auto deadline = std::chrono::steady_clock::now() + kSettle;
        while (!done() && std::chrono::steady_clock::now() < deadline) round();
        return done();
    }
};

[[nodiscard]] std::unique_ptr<Room> openRoom(std::string& why) {
    auto             room  = std::make_unique<Room>();
    const net::Taken taken = room->server->link.listen({.host = "127.0.0.1", .port = 0});
    if (taken.status != net::Status::Ok) {
        why = std::string("listen answered ") + statusName(taken.status);
        return nullptr;
    }
    for (std::size_t c = 0; c < kClients; ++c) {
        auto& client = room->clients[c];
        client       = std::make_unique<Client>();
        client->mine = firstPosition(c);
        const net::Joined dialed =
            client->link.open(net::Tcp{.host = "127.0.0.1", .port = taken.port, .timeout = kSettle});
        if (dialed.status != net::Status::Ok) {
            why = "copy " + std::to_string(c) + "'s dial answered " + statusName(dialed.status);
            return nullptr;
        }
    }
    const auto deadline = std::chrono::steady_clock::now() + kSettle;
    while (room->server->link.peerCount() < static_cast<int>(kClients) &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(1ms);
    }
    if (room->server->link.peerCount() != static_cast<int>(kClients)) {
        why = "the server holds " + std::to_string(room->server->link.peerCount()) + " peers, want 3";
        return nullptr;
    }
    return room;
}

// Check 1. Every copy is welcomed, and the three seats are 0, 1 and 2.
[[nodiscard]] std::string everyCopyIsWelcomed(Room& room) {
    const bool welcomed = room.settle([&] {
        return std::all_of(room.clients.begin(), room.clients.end(), [](const auto& c) { return c->seat.has_value(); });
    });
    if (!welcomed) return "a copy has no Welcome";
    std::set<std::uint16_t> seats;
    for (const std::unique_ptr<Client>& client : room.clients) seats.insert(*client->seat);
    if (seats != std::set<std::uint16_t>{0, 1, 2}) {
        std::string held;
        for (const std::unique_ptr<Client>& client : room.clients) held += " " + std::to_string(*client->seat);
        return "the seats are" + held + ", want 0, 1 and 2";
    }
    return {};
}

// Whether copy c holds exactly the other copies, each under its seat at its position.
[[nodiscard]] bool holdsTheOthers(const Room& room, std::size_t c) {
    const Client& client = *room.clients[c];
    if (client.others.size() != kClients - 1) return false;
    for (std::size_t d = 0; d < room.clients.size(); ++d) {
        if (d == c) continue;
        const Client& other = *room.clients[d];
        const auto    held  = client.others.find(*other.seat);
        if (held == client.others.end() || held->second != other.mine) return false;
    }
    return true;
}

// Check 2. Each copy moves to a second position, and each holds the other two positions under their seats and
// no seat of its own.
[[nodiscard]] std::string eachCopyHoldsTheOthers(Room& room) {
    for (std::size_t c = 0; c < room.clients.size(); ++c) room.clients[c]->mine = secondPosition(c);
    const bool held = room.settle([&] {
        for (std::size_t c = 0; c < room.clients.size(); ++c) {
            if (!holdsTheOthers(room, c)) return false;
        }
        return true;
    });
    if (held) return {};
    for (std::size_t c = 0; c < room.clients.size(); ++c) {
        if (holdsTheOthers(room, c)) continue;
        std::string seats;
        for (const auto& [seat, at] : room.clients[c]->others) {
            seats += " " + std::to_string(seat) + "@" + std::to_string(at.x) + "," + std::to_string(at.y);
        }
        return "copy " + std::to_string(c) + " (seat " + std::to_string(*room.clients[c]->seat) + ") holds" +
               (seats.empty() ? std::string(" nothing") : seats);
    }
    return "the copies settled late";
}

// Check 3. The last copy's link is destroyed. The other two hear Left with its seat, and the server's link keeps
// the peer's index.
[[nodiscard]] std::string aCopyThatLeavesIsHeard(Room& room) {
    const std::uint16_t gone = *room.clients[kClients - 1]->seat;
    room.clients[kClients - 1].reset();
    const auto heard = [&](const Client& client) {
        return std::find(client.departed.begin(), client.departed.end(), gone) != client.departed.end();
    };
    const bool everyoneHeard = room.settle([&] {
        for (std::size_t c = 0; c + 1 < room.clients.size(); ++c) {
            if (!heard(*room.clients[c])) return false;
        }
        return true;
    });
    if (!everyoneHeard) return "a copy did not hear Left for seat " + std::to_string(gone);
    if (room.server->link.peerCount() != static_cast<int>(kClients)) {
        return "the server holds " + std::to_string(room.server->link.peerCount()) + " peers, want 3";
    }
    return {};
}

// Check 4. The copies send while the server's link is read directly: every position names, in its peer, the
// seat of the copy that sent it, and all three peers are heard.
[[nodiscard]] std::string theServerReadsWhoSentEachPosition(Room& room) {
    std::set<int> heard;
    std::string   miss;
    const auto    deadline = std::chrono::steady_clock::now() + kSettle;
    while (miss.empty() && heard.size() < kClients && std::chrono::steady_clock::now() < deadline) {
        for (const std::unique_ptr<Client>& client : room.clients) client->tick();
        for (const net::Arrived<Position>& arrived : room.server->link.arrived<Position>(Message::Position)) {
            const std::size_t sender = arrived.value.x / 100;
            if (sender >= room.clients.size() || arrived.peer != *room.clients[sender]->seat) {
                miss = "a position from copy " + std::to_string(sender) + " names peer " + std::to_string(arrived.peer);
                break;
            }
            heard.insert(arrived.peer);
        }
        std::this_thread::sleep_for(1ms);
    }
    if (!miss.empty()) return miss;
    if (heard.size() != kClients) return "the server heard " + std::to_string(heard.size()) + " peers, want 3";
    return {};
}

int runVerify() {
    std::string                 why;
    const std::unique_ptr<Room> room = openRoom(why);

    // Checks 2 to 4 read each copy's seat, so they run once every copy holds one. Check 4 reads all three copies,
    // so it runs before check 3 sends one away; the lines print in order.
    std::array<std::string, 4> misses{};
    if (room) {
        misses[0]         = everyCopyIsWelcomed(*room);
        const bool seated = std::all_of(room->clients.begin(), room->clients.end(),
                                        [](const auto& c) { return c->seat.has_value(); });
        misses[1] = seated ? eachCopyHoldsTheOthers(*room) : "a copy has no seat";
        misses[3] = seated ? theServerReadsWhoSentEachPosition(*room) : "a copy has no seat";
        misses[2] = seated ? aCopyThatLeavesIsHeard(*room) : "a copy has no seat";
    } else {
        misses.fill(why);
    }

    constexpr std::array<std::string_view, 4> kChecks{
        "every copy is welcomed with its own seat",
        "each copy holds the other positions under their seats",
        "a copy that leaves is heard by the others",
        "the server reads which peer sent each position",
    };
    int failures = 0;
    for (std::size_t i = 0; i < kChecks.size(); ++i) {
        const std::string_view check = kChecks[i];
        if (misses[i].empty()) {
            std::printf("link room verify: %zu %.*s: PASS\n", i + 1, static_cast<int>(check.size()), check.data());
            continue;
        }
        std::printf("link room verify: %zu %.*s: FAIL — %s\n", i + 1, static_cast<int>(check.size()), check.data(),
                    misses[i].c_str());
        ++failures;
    }
    std::printf("link room verify: %s\n", failures == 0 ? "PASS" : "FAIL");
    return failures == 0 ? 0 : 1;
}

// ── The window ────────────────────────────────────────────────────────────────────────────────────
constexpr int kViewW      = 640;
constexpr int kViewH      = 360;
constexpr int kCell       = 8;
constexpr int kMapW       = kViewW / kCell;
constexpr int kMapH       = kViewH / kCell;
constexpr int kSquare     = 24;
constexpr int kSpeed      = 4;   // pixels a tick
constexpr int kPlayTop    = 72;  // the squares stay below the status lines
constexpr int kPlayBottom = kViewH - 40;
constexpr int kGlyphPx    = 16;

// The color of each seat, by seat modulo their count; a copy with no seat draws its own square in kUnseated.
constexpr std::array<Rgba8, 8> kSeatColors{{
    Rgba8{.r = 80, .g = 210, .b = 200},
    Rgba8{.r = 250, .g = 150, .b = 60},
    Rgba8{.r = 230, .g = 90, .b = 140},
    Rgba8{.r = 140, .g = 220, .b = 90},
    Rgba8{.r = 120, .g = 140, .b = 250},
    Rgba8{.r = 250, .g = 220, .b = 80},
    Rgba8{.r = 190, .g = 120, .b = 230},
    Rgba8{.r = 240, .g = 240, .b = 240},
}};
constexpr Rgba8 kUnseated{.r = 110, .g = 110, .b = 120};

// One 32×32 sheet: index 1 over its top-left 24×24, index 0 elsewhere. A square is a 24×24 sprite at cell 0,
// and the backdrop draws cell 0, all index 1, through a palette whose two entries are its one color.
struct Scene {
    AtlasId                                  sheet{};
    PaletteId                                backdrop{};
    PaletteId                                unseated{};
    std::array<PaletteId, kSeatColors.size()> seats{};
    std::vector<TileCell>                    cells;
};

[[nodiscard]] Scene uploadScene(Renderer& r) {
    constexpr int             kSheet = 32;
    std::vector<std::uint8_t> px(static_cast<std::size_t>(kSheet) * kSheet, 0);
    for (int y = 0; y < kSquare; ++y)
        for (int x = 0; x < kSquare; ++x) px[static_cast<std::size_t>(y) * kSheet + static_cast<std::size_t>(x)] = 1;

    const auto two = [&](Rgba8 color) {
        const std::array<Rgba8, 2> entries{{color, color}};
        return r.uploadPalette(std::span<const Rgba8>(entries));
    };
    Scene scene;
    scene.sheet    = r.uploadAtlas(px.data(), kSheet, kSheet).atlasId;
    scene.backdrop = two(Rgba8{.r = 16, .g = 20, .b = 32});
    scene.unseated = two(kUnseated);
    for (std::size_t i = 0; i < kSeatColors.size(); ++i) scene.seats[i] = two(kSeatColors[i]);
    scene.cells.assign(static_cast<std::size_t>(kMapW) * kMapH,
                       TileCell{.atlas = scene.sheet, .tile = 0, .palette = scene.backdrop});
    return scene;
}

[[nodiscard]] PaletteId seatPalette(const Scene& scene, std::uint16_t seat) {
    return scene.seats[seat % scene.seats.size()];
}

[[nodiscard]] DrawLayer backdropLayer(const Scene& scene) {
    DrawLayer layer{.key = "backdrop"};
    layer.z       = 0;
    layer.size    = PixelSize{kViewW, kViewH};
    layer.content = TileContent{.widthInTiles  = kMapW,
                                .heightInTiles = kMapH,
                                .cells         = std::span<const TileCell>(scene.cells),
                                .wrap          = TileWrap::Blank};
    return layer;
}

[[nodiscard]] Sprite square(std::string key, Position at, const Scene& scene, PaletteId palette) {
    return Sprite{.key     = std::move(key),
                  .x       = at.x,
                  .y       = at.y,
                  .size    = AssetDimensions{.width = kSquare, .height = kSquare},
                  .atlas   = scene.sheet,
                  .tile    = 0,
                  .palette = palette};
}

struct Fonts {
    AtlasManifest font;
    PaletteId     text;
    PaletteId     dim;
};

// The font's cell for a character. Letters draw as capitals, so a host name typed in lowercase reads in the
// font's one case.
[[nodiscard]] std::size_t glyphCell(char ch) {
    if (ch >= '0' && ch <= '9') return static_cast<std::size_t>(ch - '0');
    if (ch >= 'A' && ch <= 'Z') return static_cast<std::size_t>(10 + (ch - 'A'));
    if (ch >= 'a' && ch <= 'z') return static_cast<std::size_t>(10 + (ch - 'a'));
    switch (ch) {
        case '.': return 38;
        case '-': return 39;
        default:  return 36;  // a space, and any character the font has no glyph for
    }
}

void write(std::vector<Sprite>& out, const Fonts& fonts, int y, std::string_view text, PaletteId palette,
           std::string_view keyPrefix) {
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (glyphCell(text[i]) == 36) continue;
        out.push_back(Sprite{.key     = std::string(keyPrefix) + std::to_string(i),
                             .x       = 16 + static_cast<int>(i) * kGlyphPx,
                             .y       = y,
                             .size    = AssetDimensions{.width = kGlyphPx, .height = kGlyphPx},
                             .atlas   = fonts.font.atlasId,
                             .tile    = static_cast<std::uint16_t>(fonts.font[glyphCell(text[i])].tile),
                             .palette = palette});
    }
}

enum class Action : std::uint8_t { Left, Right, Up, Down };

int runWindow(const net::Endpoint& server) {
    const EngineConfig config{
        .identity = {.organization = "Retro++", .application = "LinkRoom"},
        .window   = {.title = "Polyrhythm — link room"},
        .viewport = ViewportResolution{kViewW, kViewH},
    };
    EngineConfig::setActive(config);

    SteadyClock clock;
    RunLoop     loop{clock};
    SdlPlatform platform;
    Renderer    renderer{platform.device(), platform.sdlWindow()};

    ActionMap map{{Action::Left, {SDL_SCANCODE_LEFT}},
                  {Action::Right, {SDL_SCANCODE_RIGHT}},
                  {Action::Up, {SDL_SCANCODE_UP}},
                  {Action::Down, {SDL_SCANCODE_DOWN}}};
    platform.actions(map);

    Fonts fonts;
    fonts.font = renderer.loadAtlas("examples/link_room/assets/art/font.png",
                                    AssetDimensions{.width = 16, .height = 16}, ContentKind::Tileset,
                                    ReadOrder::LeftRightThenDown, 64, TransparentIndices::None, 0, AssetPolicy::Embed);
    fonts.text = renderer.loadPaletteImage("examples/link_room/assets/palettes/font.png", ReadOrder::LeftRightThenDown,
                                           0, AssetPolicy::Embed);
    fonts.dim  = renderer.loadPaletteImage("examples/link_room/assets/palettes/mono.png", ReadOrder::LeftRightThenDown,
                                           0, AssetPolicy::Embed);
    const Scene scene = uploadScene(renderer);

    // This copy's link to the server. A link the server hangs up on is replaced by a fresh one, which dials again.
    std::optional<Client>                 client;
    bool                                  linked  = false;
    int                                   attempt = 0;  // dials that failed since the last link
    std::chrono::steady_clock::time_point notBefore{};  // the next dial waits until then
    const std::uint32_t                   tag = std::random_device{}();
    Position mine{.x = static_cast<std::uint16_t>(40 + tag % (kViewW - 80 - kSquare)),
                  .y = static_cast<std::uint16_t>(kPlayTop + (tag >> 16) % (kPlayBottom - kPlayTop - kSquare))};

    loop.simTick([&](const InputState& in) {
        const int dx = (in.isHeld(Action::Right) ? kSpeed : 0) - (in.isHeld(Action::Left) ? kSpeed : 0);
        const int dy = (in.isHeld(Action::Down) ? kSpeed : 0) - (in.isHeld(Action::Up) ? kSpeed : 0);
        mine.x       = static_cast<std::uint16_t>(std::clamp(mine.x + dx, 0, kViewW - kSquare));
        mine.y       = static_cast<std::uint16_t>(std::clamp(mine.y + dy, kPlayTop, kPlayBottom - kSquare));

        // A dial waits at most one second inside the tick; one that fails waits backoffDelay before the next.
        if (!linked && std::chrono::steady_clock::now() >= notBefore) {
            client.emplace();
            const net::Joined dialed =
                client->link.open(net::Tcp{.host = server.host, .port = server.port, .timeout = 1000ms});
            if (dialed.status == net::Status::Ok) {
                linked  = true;
                attempt = 0;
            } else {
                client.reset();
                notBefore = std::chrono::steady_clock::now() + net::backoffDelay(attempt++, {.seed = tag});
            }
        }
        if (!linked) return;

        client->mine = mine;
        client->tick();
        if (!client->up()) {
            client.reset();
            linked = false;
        }
    });

    const std::string where = server.host + " PORT " + std::to_string(server.port);
    FrameDrawState    frame;
    loop.renderLoop([&]() {
        std::vector<Sprite> sprites;
        std::string         status = "DIALING " + where;
        std::string         count;
        if (linked && client->seat) {
            status = "SEAT " + std::to_string(*client->seat) + " IN THE ROOM AT " + where;
            count  = std::to_string(client->others.size()) +
                    (client->others.size() == 1 ? " OTHER PLAYER" : " OTHER PLAYERS");
        } else if (linked) {
            status = "JOINING THE ROOM AT " + where;
        }
        write(sprites, fonts, 12, status, fonts.text, "status");
        write(sprites, fonts, 36, count, fonts.dim, "count");
        write(sprites, fonts, kViewH - 28, "ARROWS MOVE YOUR SQUARE", fonts.dim, "keys");

        if (linked) {
            for (const auto& [seat, at] : client->others) {
                sprites.push_back(square("seat" + std::to_string(seat), at, scene, seatPalette(scene, seat)));
            }
        }
        const PaletteId own = linked && client->seat ? seatPalette(scene, *client->seat) : scene.unseated;
        sprites.push_back(square("mine", mine, scene, own));

        DrawLayer top{.key = "top"};
        top.z       = 10;
        top.size    = PixelSize{kViewW, kViewH};
        top.content = SpriteContent{.sprites = std::span<const Sprite>(sprites)};

        frame.layers = {backdropLayer(scene), top};
        renderer.renderFrame(frame);
    });

    std::printf(
        "Link room: start the server with --serve on any machine, then copies with --join and the address and port\n"
        "it prints. Every player's square moves on every screen, each seat in its own color. ARROWS move your\n"
        "square. Close to quit.\n\n");

    WindowedHost host{loop, platform};
    host.run();
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "--verify") == 0) {
        return runVerify();
    }
    if (argc > 1 && std::strcmp(argv[1], "--serve") == 0) {
        std::uint16_t port = kServerPort;
        if (argc > 2) {
            char*               end   = nullptr;
            const unsigned long given = std::strtoul(argv[2], &end, 10);
            if (end == argv[2] || *end != '\0' || given == 0 || given > 65535 || argc > 3) {
                std::fprintf(stderr, "link room: --serve takes a port from 1 to 65535, as --serve 47625\n");
                return 2;
            }
            port = static_cast<std::uint16_t>(given);
        }
        Server           server;
        const net::Taken taken = server.link.listen({.port = port});
        if (taken.status != net::Status::Ok) {
            std::fprintf(stderr, "link room: listening on port %u answered %s\n", static_cast<unsigned>(port),
                         statusName(taken.status));
            return 1;
        }
        serve(server, taken.port);
    }
    if (argc == 3 && std::strcmp(argv[1], "--join") == 0) {
        if (const std::optional<net::Endpoint> server = net::parseEndpoint(argv[2])) return runWindow(*server);
        std::fprintf(stderr, "link room: --join takes the server's host:port, as 192.168.1.42:47625\n");
        return 2;
    }
    std::fprintf(stderr, "link room: run with --serve [port], --join host:port, or --verify\n");
    return 2;
}
