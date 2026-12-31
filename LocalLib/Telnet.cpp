#include "Telnet.h"
#include "Shell.h"
#include <ESP8266mDNS.h>
#include <lwip/tcp.h>
#include <new>

EscapeCodes ansi;

namespace LampTelnet {
constexpr U16 port = 23;
constexpr U8 peerCount = 2;
constexpr U8 readBudget = 64;
constexpr U16 queueLimit = 2048;
constexpr U32 heapFloor = 4096;
constexpr U32 idleLimit = 30UL * 60UL * 1000UL;
constexpr U32 stallLimit = 30000;
static WiFiServer server(port);
static bool listening;

// The line shell has a fixed layout. Consume subnegotiation without
// interpreting its contents as shell input, even across TCP fragments.
class Parser {
    enum State : U8 { Data, Command, Option, Suboption, Subcommand };
    enum : U8 { SE=240, SB=250, WILL=251, WONT=252, DO=253, DONT=254, IAC=255, Echo=1, Sga=3 };
    State state = Data;
    U8 command = 0;
    bool echo = true, localSga = true, remoteSga = true;

public:
    template<class Writer>
    void greet(Writer write) {
        const U8 bytes[] = {IAC,WILL,Echo,IAC,WILL,Sga,IAC,DO,Sga};
        write(bytes,sizeof(bytes));
    }

    template<class Writer,class Input>
    void feed(U8 ch, Writer write, Input input) {
        switch (state) {
            case Data:
                if (ch == IAC) state = Command;
                else input(ch);
                break;
            case Command:
                state = Data;
                if (ch == IAC) input(ch);
                else if (ch == SB) state = Suboption;
                else if (ch >= WILL && ch <= DONT) {
                    command = ch;
                    state = Option;
                }
                break;
            case Option: {
                state = Data;
                U8 reply = 0;
                if (command == DO || command == DONT) {
                    const bool allow = command == DO;
                    if (ch == Echo || ch == Sga) {
                        bool &enabled = ch == Echo ? echo : localSga;
                        if (enabled != allow) reply = allow ? WILL : WONT;
                        enabled = allow;
                    } else if (allow) reply = WONT;
                } else if (ch == Sga) {
                    const bool allow = command == WILL;
                    if (allow != remoteSga) reply = allow ? DO : DONT;
                    remoteSga = allow;
                } else if (command == WILL) reply = DONT;
                if (reply) {
                    const U8 bytes[] = {IAC,reply,ch};
                    write(bytes,sizeof(bytes));
                }
                break;
            }
            case Suboption:
                if (ch == IAC) state = Subcommand;
                break;
            case Subcommand:
                state = ch == SE ? Data : Suboption;
                break;
        }
    }
};

// Coalesce individual keystrokes, allocating extra blocks only during
// bursts. Keep partial writes in order and isolate slow readers.
struct Block {
    Block *next = nullptr;
    U16 sent = 0, used = 0;
    U8 bytes[256];
};

struct Peer {
    WiFiClient socket;
    ShellSession shell{};
    Parser parser;
    U32 lastRead = 0, lastDrain = 0;
    U16 queued = 0;
    bool closing = false, fault = false;
    Block *head = nullptr, *tail = nullptr;

    ~Peer() {
        ShellDisconnect(shell);
        while (head) {
            Block *old = head;
            head = head->next;
            delete old;
        }
        socket.stop(1);
    }

    bool append(const U8 *data, size_t count) {
        if (fault || closing || !count) return false;
        while (count) {
            // A full renderer frame can exceed the TCP window. Hand off
            // complete blocks first so a fast terminal reuses its buffer.
            if (tail && tail->used == sizeof(tail->bytes)) drain();
            if (fault || queued == queueLimit) {
                fault = true;
                return false;
            }
            if (!queued) lastDrain = millis();
            if (!tail || tail->used == sizeof(tail->bytes)) {
                auto *block = ESP.getFreeHeap() > heapFloor + sizeof(Block)
                    ? new(std::nothrow) Block : nullptr;
                if (!block) {
                    fault = true;
                    return false;
                }
                if (tail) tail->next = block;
                else head = block;
                tail = block;
            }
            const size_t space = sizeof(tail->bytes) - tail->used;
            const size_t remaining = queueLimit - queued;
            const size_t room = space < remaining ? space : remaining;
            const size_t n = count < room ? count : room;
            memcpy(tail->bytes + tail->used, data, n);
            tail->used += n;
            queued += n;
            count -= n;
            data += n;
        }
        return true;
    }

    void drain() {
        for (U8 budget = 3; budget && queued && !fault; --budget) {
            const int room = socket.availableForWrite();
            if (room <= 0) break;
            const int left = head->used - head->sent;
            const size_t count = left < room ? left : room;
            const size_t sent = socket.write(head->bytes + head->sent, count);
            if (!sent) break;
            if (sent > count) { fault = true; break; }
            lastDrain = millis();
            head->sent += sent;
            queued -= sent;
            if (head->sent == head->used) {
                if (head == tail) head->used = head->sent = 0;
                else {
                    Block *old = head;
                    head = head->next;
                    delete old;
                }
            }
            if (sent != count) break;
        }
    }

    static size_t writeShell(void *context, const U8 *data, size_t size) {
        Peer &peer = *static_cast<Peer *>(context);
        if (!data || !size) return 0;
        // User output must quote IAC. Telnet negotiations bypass this path.
        const U8 escaped[] = {255,255};
        size_t start = 0;
        for (size_t i=0; i<size; ++i) {
            if (data[i] != 255) continue;
            if (i != start && !peer.append(data + start, i - start)) return 0;
            if (!peer.append(escaped, sizeof(escaped))) return 0;
            start = i + 1;
        }
        if (start != size && !peer.append(data + start, size - start)) return 0;
        return size;
    }

    static void closeShell(void *context) {
        // Wait until the dispatcher returns before releasing its session.
        static_cast<Peer *>(context)->closing = true;
    }

    void begin(WiFiClient &client) {
        socket = client;
        socket.setNoDelay(true);
        socket.setTimeout(2);
        lastRead = millis();
        ShellInitialize(shell, ShellTransport_Telnet, writeShell, closeShell, this);
        parser.greet([this](const U8 *p, size_t n){ append(p,n); });
        ShellClearScreen(shell);
        String_ToShell(shell, ansi.setFG(ANSI_BRIGHT_GREEN).c_str());
        const String welcome = "Welcome " + socket.remoteIP().toString() + " to " + WiFi.hostname() + "!";
        String_NewLine_ToShell(shell, welcome.c_str());
        String_ToShell(shell, ansi.reset().c_str());
        ShellNewPrompt(shell, false);
    }

    bool service() {
        const U32 now = millis();
        if (!socket.connected() || fault || U32(now-lastRead) >= idleLimit ||
            (queued && U32(now-lastDrain) >= stallLimit)) return false;
        drain();
        if (closing || fault) return !fault && queued;
        if (queued) return true;
        // Read only what this peer can service. Never discard fast input
        // sent in the same TCP segment as the first negotiation.
        for (U8 budget = readBudget; budget && !fault && !closing &&
             queued < 512 && socket.available(); --budget) {
            const int byte = socket.read();
            if (byte < 0) break;
            lastRead = millis();
            parser.feed(static_cast<U8>(byte),
                [this](const U8 *p,size_t n){ append(p,n); },
                [this](U8 ch){ ShellService(shell,ch); });
        }
        drain();
        return !fault && (!closing || queued);
    }
};

static Peer *peers[peerCount]{};

static void release(Peer *&slot) {
    Peer *old = slot;
    slot = nullptr;
    delete old;
}

static void acceptOne() {
    WiFiClient client = server.accept();
    if (!client.connected()) { client.stop(1); return; }
    for (Peer *&slot : peers) {
        if (slot) continue;
        if (ESP.getFreeHeap() <= heapFloor + sizeof(Peer) + sizeof(Block)) break;
        auto *peer = new(std::nothrow) Peer;
        if (!peer) break;
        peer->begin(client);
        slot = peer;
        return;
    }
    // A third client must never replace a connected client, even when
    // they share an address behind the same NAT.
    static const char busy[] = "Shell busy. Try again later.\r\n";
    client.setTimeout(2);
    if (client.availableForWrite() >= static_cast<int>(sizeof(busy)-1))
        client.write(reinterpret_cast<const U8 *>(busy), sizeof(busy)-1);
    client.stop(1);
}
} // namespace LampTelnet

void TelnetBroadcastLine(const char *line) {
    for (auto *peer : LampTelnet::peers) {
        if (peer && !peer->closing && !peer->fault)
            ShellWriteEventLine(peer->shell,line);
    }
}

bool Telnet_Setup() {
    if (LampTelnet::listening) return true;
    LampTelnet::server.begin(LampTelnet::port, LampTelnet::peerCount);
    LampTelnet::listening = LampTelnet::server.status() == LISTEN;
    if (LampTelnet::listening) MDNS.addService("telnet", "tcp", LampTelnet::port);
    return LampTelnet::listening;
}

void Telnet_End() {
    LampTelnet::server.stop();
    while (LampTelnet::server.hasClient()) LampTelnet::server.accept().stop(1);
    for (auto *&peer : LampTelnet::peers) LampTelnet::release(peer);
    if (LampTelnet::listening) MDNS.removeService("telnet");
    LampTelnet::listening = false;
}

void Telnet_Service() {
    if (WiFi.status() != WL_CONNECTED && !WiFi.softAPIP().isSet()) {
        if (LampTelnet::listening) Telnet_End();
        return;
    }
    if (!LampTelnet::listening && !Telnet_Setup()) return;
    for (auto *&peer : LampTelnet::peers)
        if (peer && !peer->service()) LampTelnet::release(peer);
    if (LampTelnet::server.hasClient()) LampTelnet::acceptOne();
}
