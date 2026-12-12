#pragma once
// Wire format of the modern lockstep protocol (docs/NETWORK_PROTOCOL.md). The semantics follow the
// original IPX game layer (docs/reverse/NETWORK.md): every machine submits one pad record per 30 Hz
// tick (net command 0x18, FUN_004583C4), the server merges the records of all machines into one
// frame (type 3, FUN_00458AE0 / FUN_00458A18) and every machine runs a tick only once that frame is
// there (FUN_0042E618 stalls MatchLoop_runPendingTicks 0x41B764 otherwise).
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace f99::net {

inline constexpr std::uint16_t kDefaultPort = 0x452; // the original IPX socket number (Net_ipxBind 0x548330)
inline constexpr std::uint8_t kVersion =
    6; // 6: simulation version, physics recipe, checked barriers and ordered tick hashes
inline constexpr int kMaxMachines = 8;          // 8 machine slots (FUN_00459814; frame = 8 records, 0x460D58)
inline constexpr int kMaxPads = 4;              // devices per machine (machine block 0x6648CC + 0x38: 4 x 0xC)
inline constexpr std::size_t kMaxPacket = 1200; // stays below common path MTUs
inline constexpr std::uint8_t kNoMachine = 0xFF;

// One machine's record for one tick (the exe's 0x12-byte record 0x6605F4, built per input mode by 0x48110C /
// 0x481264 / 0x48135C): [0] front-end button word (FEJ bits), [1] pointer, [2] character word, [3] hotkey index,
// [4 + s] the word of device slot s (s 0..3: in Controller Select the 0x480D24 slot words, in a match the pad word
// of the device bound to entry s, Input_readPadBits 0x4664F8). Always kRecordWords long.
inline constexpr int kRecordWords = 8;
inline constexpr int kPadWord = 4; // index of slot 0's word
using Record = std::vector<std::uint32_t>;
using Frame = std::vector<Record>;         // the records of all machines for one tick, in machine order
// Pointer fields occupy bits 0..21. Delayed PMCNTRL slot words must never become gameplay pad words.
inline constexpr std::uint32_t kControllerSelectRecord = 1u << 31;
inline bool controllerSelectRecord(const Record& record) {
    return record.size() >= kRecordWords && (record[1] & kControllerSelectRecord) != 0;
}

// Event: the 4-byte event word of net commands 0x1A / 0x1C (type 2, 0x458518): MLTIPLYR lobby signals
// (0x10000 game gone, 0x20000 start, 0x30000 | machine eject). Assign: a client's new machine id after a
// machine left the lobby (net_killplayer 0x559220.. renumbers the gathering). Part: a leading piece of the next
// control message (bulk data of net commands 0x1F / 0x21 such as the user tables, 0x439FB0), prefixed on receipt.
// File: the server's copy of a file the front end loads during the game (0x1F after the server's read, 0x21 on
// the clients: save list 0x43B67A, game save 0x43A279), u8 tag length + tag + bytes.
// Barrier: u32 counter (net command 0x14, 0x458D34) plus a u64 fingerprint, released only on agreement.
// Hash: reliable ordered match tick report. Never skip a divergent tick due to packet loss.
enum class Ctl : std::uint8_t { Roster = 1, Start = 2, Chat = 3, Bye = 4, Desync = 5, Event = 6, Assign = 7, Part = 8, File = 9, Barrier = 10, Hash = 11 };
inline constexpr std::size_t kCtlChunk = 1000;        // control data bytes per message (fits kMaxPacket)
inline constexpr std::size_t kMaxCtlData = 1u << 22;  // reassembled control message cap (untrusted input)
struct CtlMsg {
    std::uint32_t seq = 0;
    Ctl kind = Ctl::Chat;
    std::vector<std::uint8_t> data;
};

struct Discover { std::uint32_t nonce = 0; };
struct Offer {
    std::uint32_t nonce = 0;
    std::uint8_t machines = 0, maxMachines = 0;
    bool running = false;
    std::string gameName, machineName;
    std::uint64_t key = 0; // the game's key (Session::key) for an asker on the local network (net::isLocal), else 0
};
struct Hello {
    std::uint32_t nonce = 0;
    std::string machineName;
    std::vector<std::int8_t> sides; // per local device: 0 home, 1 away (devices without a side are not listed)
    std::uint64_t dataHash = 0;     // SessionConfig::dataHash of the joining machine
    std::uint64_t key = 0;          // the game's key from the join code or a local Offer; the host refuses any other
    std::uint32_t simVersion = 0;
};
struct Welcome {
    std::uint32_t nonce = 0;
    std::uint8_t machine = 0;
};
struct Reject {
    std::uint32_t nonce = 0;
    std::uint8_t reason = 0;
}; // 1 full, 2 running, 3 different game data, 4 wrong key, 5 simulation version
struct Sync {
    std::uint32_t ctlAck = 0;            // next control seq the sender expects from the receiver
    std::vector<CtlMsg> ctl;             // unacknowledged control messages
    std::uint32_t ack = 0;               // next tick the sender expects from the receiver (records or frames)
    std::uint32_t first = 0;             // tick of ticks[0]
    std::vector<Frame> ticks;            // client -> server: one record per tick; server -> client: full frames
};

struct Packet {
    std::uint8_t machine = kNoMachine; // sender machine id
    std::uint32_t session = 0;         // random per hosted game (0 before joining)
    std::variant<Discover, Offer, Hello, Welcome, Reject, Sync> body;
};

std::vector<std::uint8_t> encode(const Packet& p);
// nullopt for anything malformed (bad magic/version, truncated, out-of-range counts): untrusted input.
std::optional<Packet> decode(std::span<const std::uint8_t> bytes);

// Control payloads.
struct RosterEntry {
    std::string name;
    std::vector<std::int8_t> sides;
};
std::vector<std::uint8_t> encodeRoster(const std::vector<RosterEntry>& r);
std::optional<std::vector<RosterEntry>> decodeRoster(std::span<const std::uint8_t> b);
using HashGroups = std::array<std::uint32_t, 8>;
struct TickHash {
    std::uint32_t tick;
    std::uint64_t value;
    HashGroups groups;
};
std::vector<std::uint8_t> encodeHash(const TickHash& report);
std::optional<TickHash> decodeHash(std::span<const std::uint8_t> bytes);
struct DesyncInfo {
    std::uint32_t tick = 0;
    std::uint8_t machine = 0;
    std::uint64_t hostHash = 0, peerHash = 0;
    std::uint8_t group = 8; // first divergent stateHash prefix; 8 = script arena or full hash only
};
std::vector<std::uint8_t> encodeDesync(const DesyncInfo& d);
std::optional<DesyncInfo> decodeDesync(std::span<const std::uint8_t> b);

} // namespace f99::net
