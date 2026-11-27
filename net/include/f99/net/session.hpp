#pragma once
// Lockstep session with the semantics of the original game layer (docs/reverse/NETWORK.md):
// - machine ids 0..7 assigned by the server (control sub-code 1, receive handler 0x457EC7), 0 = host;
// - every machine submits one record per 30 Hz tick (command 0x18 FUN_004583C4), at most `lead` ticks
//   ahead of the executed tick (the tick callback skips sampling once 5 frames are queued, command 0x10);
// - the host merges the records of all machines into one frame per tick (type 3, FUN_00458AE0) and sends
//   it to every client; a tick runs only once its frame is there (FUN_0042E618 stall);
// - controllers are numbered machine-major in table order among devices with a side (0x466600), and
//   controller c reads its pad word from frame[machine][kPadWord + slot] (Input_readPadBits 0x4664F8);
// - a front-end network game runs the whole front end on these frames after the lobby start (docs/NETWORK_PROTOCOL.md).
// Not in the original: every `hashInterval` ticks each machine reports sim::stateHash and the host
// compares them (the exe has no sync check, only CRC-16 on bulk transfers, FUN_004994D0).
// Loss/reorder: every datagram repeats all unacknowledged records/frames/control messages.
#include "f99/net/protocol.hpp"
#include "f99/net/transport.hpp"

#include <array>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace f99::net {

struct SessionConfig {
    std::string gameName = "Game Name", machineName = "Machine Name"; // mltset.dat defaults (text 0x40E / 0x562)
    int maxMachines = 2;
    int lead = 5;                   // records submitted ahead of the executed tick (command 0x10 threshold)
    int hashInterval = 30;          // ticks between state-hash comparisons (1 s)
    std::uint64_t timeoutMs = 10'000;
    std::uint64_t resendMs = 30;    // idle repeat interval of a Sync to one peer
    std::uint64_t helloMs = 250;
    // Identity of the game data the lockstep depends on (gameplay::dataIdentity); the host refuses a joining machine
    // whose hash differs (Reject 3).
    std::uint64_t dataHash = 0;
};

enum class State { Joining, Lobby, Running, Ended, Desynced };

struct ChatLine {
    int machine = 0;
    std::string text;
};

// A side assignment per local device that plays (0 home, 1 away), in device order.
using Sides = std::vector<std::int8_t>;

class Session {
public:
    // host == nullptr: host a game (machine 0); else join the game at `*host`.
    Session(Transport& t, const SessionConfig& cfg, Sides localSides, const Addr* host, std::uint32_t id);

    // Receive, time out, (re)send. Call often (every frame); never blocks.
    void poll(std::uint64_t nowMs);

    [[nodiscard]] State state() const { return state_; }
    [[nodiscard]] bool isHost() const { return host_; }
    [[nodiscard]] int machine() const { return machine_; }
    [[nodiscard]] const std::vector<RosterEntry>& roster() const { return roster_; }
    [[nodiscard]] const std::string& endReason() const { return endReason_; }
    // Running game ended by a machine leaving (its Bye or silence; the exe's machine-left callback code 2, 0x477E0C):
    // that machine, else -1.
    [[nodiscard]] int lostMachine() const { return lostMachine_; }
    [[nodiscard]] const std::optional<DesyncInfo>& desync() const { return desync_; }

    // Host, in the lobby: freeze the roster and start; `setup` reaches every client unchanged.
    void start(std::vector<std::uint8_t> setup);
    [[nodiscard]] const std::vector<std::uint8_t>& setup() const { return setup_; }

    // Lockstep.
    [[nodiscard]] bool canSubmit() const;
    void submit(Record pads);           // resized to kRecordWords
    std::optional<Frame> nextFrame();   // frame of tick executed(), then executed() advances
    [[nodiscard]] std::uint32_t executed() const { return nextExec_; }
    [[nodiscard]] std::uint32_t submitted() const { return local_; }
    // State hash after running tick `tick` (only ticks % hashInterval == 0 are compared).
    void reportHash(std::uint32_t tick, std::uint64_t hash);

    void chat(std::string text);        // F9 chat (blob command 0x1D: machine byte + text, 0x51E5A8)
    std::vector<ChatLine> takeChat();
    // Event word (net command 0x1A 0x458518 -> server -> every machine's frame queue, read by 0x1C): delivered to
    // every machine including the sender, in the host's order.
    void event(std::uint32_t word);
    std::vector<std::uint32_t> takeEvents();
    void hangUp(std::uint64_t nowMs);   // Bye to everyone (command 6 FUN_00459598 / TAPI lineDrop); a client's Bye in
                                        // the lobby only removes it (net_killplayer), the host renumbers the rest

    std::size_t packetsSent = 0, packetsReceived = 0;

    // Bulk file transfer (net commands 0x1F / 0x21): the host sends the bytes of a file its front end loaded under
    // `tag`; a client takes them (nullopt until they have arrived). Ordered with the other control messages.
    void shareFile(const std::string& tag, const std::vector<std::uint8_t>& bytes);
    std::optional<std::vector<std::uint8_t>> takeFile(const std::string& tag);
    // Barrier (net command 0x14, 0x458D34: counter broadcast, wait until every machine reports the same one): enter
    // the next one, then poll until barrierPassed(). Match_run 0x40A75F passes one after loading the match, before
    // its 30 Hz tick timer starts (0x41AED0).
    void enterBarrier();
    [[nodiscard]] bool barrierPassed() const { return released_ >= barrier_; }

    // Every peer has acknowledged everything we sent (records, frames, control): safe to leave.
    [[nodiscard]] bool settled() const;
private:
    struct Peer {
        Addr addr;
        bool used = false;
        std::uint32_t nonce = 0;
        std::uint64_t lastRecv = 0, lastSend = 0;
        bool dirty = true;
        std::vector<CtlMsg> out;          // unacknowledged control messages
        std::uint32_t outSeq = 1, inSeq = 1;
        std::uint32_t ack = 0;            // host: next record tick expected from it; client: next frame tick expected
        std::uint32_t remoteAck = 0;      // its ack of our stream
        std::map<std::uint32_t, Record> records; // host: received, not yet merged
        std::map<std::uint32_t, std::uint64_t> hashes; // host: reported hashes
        std::vector<std::uint8_t> partial; // Ctl::Part data received ahead of the message it belongs to
    };
    void send(Peer& p, std::uint64_t now);
    void sendCtl(Ctl kind, std::vector<std::uint8_t> data);
    void handle(const Addr& from, const Packet& p, std::uint64_t now);
    void handleCtl(int m, const CtlMsg& c);
    void dropMachine(std::size_t m);    // host, lobby: remove machine m, renumber the later ones, resend the roster
    void buildFrames();
    void checkHashes(int m);
    void end(State s, std::string why);

    Transport& t_;
    SessionConfig cfg_;
    bool host_;
    State state_;
    int machine_ = 0;
    std::uint32_t id_;                  // host: session id; client: hello nonce
    std::uint32_t session_ = 0;
    std::vector<RosterEntry> roster_;
    std::vector<Peer> peers_;           // host: by machine id (0 unused); client: [0] = host
    std::vector<std::uint8_t> setup_;
    std::uint64_t now_ = 0, lastHello_ = 0;
    bool started_ = false;
    std::uint32_t local_ = 0, nextExec_ = 0, nextBuild_ = 0;
    std::map<std::uint32_t, Record> mine_;     // client: own records not yet acknowledged
    std::map<std::uint32_t, Frame> frames_;    // ready frames (host: built, kept until all clients have them)
    std::map<std::string, std::vector<std::uint8_t>> files_; // client: received Ctl::File data by tag
    std::uint32_t barrier_ = 0, released_ = 0; // barrier entered / released (host: reached by every machine)
    void checkBarrier();
    std::array<std::uint32_t, kMaxMachines> reached_{}; // host: last barrier each machine reported
    std::map<std::uint32_t, std::uint64_t> ownHashes_;
    std::deque<std::pair<std::uint32_t, std::uint64_t>> hashOut_; // client: recent hashes, repeated
    std::vector<ChatLine> chat_;
    std::vector<std::uint32_t> events_;
    std::vector<std::size_t> drops_;    // host: machines that said Bye in the lobby (dropped after the receive loop)
    std::optional<DesyncInfo> desync_;
    std::string endReason_;
    int lostMachine_ = -1;
};

struct GameInfo {
    Addr addr;
    std::uint32_t session = 0;
    Offer offer;
};
// LAN discovery (NET_initbroadcast / NET_sendbroadcast 0x547BF0 in the original): broadcast Discover
// on `port`, collect Offers for `waitMs`. One entry per hosted session.
std::vector<GameInfo> discover(UdpTransport& t, std::uint16_t port, std::uint64_t waitMs);

// Non-blocking game browser for a lobby screen (NET_getgames 0x547AD0 as MLTIPLYR polls it every 2 s, 0x4FB670):
// refresh() publishes the Offers answered since the previous refresh and sends a new Discover (broadcast on `port`
// plus unicast to each `direct` address); poll() takes Offers off the transport.
class Browser {
public:
    Browser(UdpTransport& t, std::uint16_t port, std::vector<Addr> direct = {}) : t_(t), port_(port), direct_(std::move(direct)) {}
    void refresh();
    void poll();
    [[nodiscard]] const std::vector<GameInfo>& games() const { return games_; }

private:
    UdpTransport& t_;
    std::uint16_t port_;
    std::vector<Addr> direct_;
    std::uint32_t nonce_ = 0;
    std::vector<GameInfo> games_, round_;
};

// Controller mapping (0x466600 / Input_readPadBits 0x4664F8): controller c -> (machine, slot).
struct PadRef {
    int machine = 0, slot = 0;
    std::int8_t side = 0;
};
// The session clock (ms, steady): every caller of Session::poll / hangUp in a process uses this one.
std::uint64_t nowMs();
std::vector<PadRef> controllerMap(const std::vector<RosterEntry>& roster);

} // namespace f99::net
