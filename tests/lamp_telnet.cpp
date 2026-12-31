#include <cassert>
#include <cstdint>
#include <cstring>
#include <deque>
#include <iostream>
#include <string>
#ifdef TEST_LAMP_CONTROLLER
#include <firmware/esp/src/portable-shell/portable_shell_editor.hpp>
#endif

using U8 = uint8_t;
using U16 = uint16_t;
using U32 = uint32_t;
using String = std::string;
constexpr int WL_CONNECTED = 1, LISTEN = 1, ANSI_BRIGHT_GREEN = 92;
U32 clockMs = UINT32_MAX-40;
U32 millis() { return clockMs; }
struct { U32 heap=32000; U32 getFreeHeap() { return heap; } } ESP;
struct EscapeCodes { String setFG(int) { return ""; } String reset() { return ""; } };
struct Address {
    bool active;
    bool isSet() const { return active; }
    String toString() const { return "192.0.2.1"; }
};
struct {
    bool station = true, ap = false;
    int status() { return station; }
    Address softAPIP() { return {ap}; }
    String hostname() { return "fixture"; }
} WiFi;
struct {
    int registrations = 0;
    void addService(const char *,const char *,U16 port) { assert(port==23); ++registrations; }
    void removeService(const char *) { --registrations; }
} MDNS;

struct Wire {
    bool open = true;
    size_t maxWrite = 2048;
    int room = 2048;
    String input, output;
    void bytes(std::initializer_list<U8> values) {
        for (auto c:values) input+=static_cast<char>(c);
    }
};
struct WiFiClient {
    Wire *wire = nullptr;
    void setNoDelay(bool) {}
    void setTimeout(int) {}
    Address remoteIP() { return {true}; }
    bool connected() { return wire && wire->open; }
    int available() { return wire->input.size(); }
    int availableForWrite() { return wire->room; }
    int read() {
        if (wire->input.empty()) return -1;
        const auto value=static_cast<U8>(wire->input[0]);
        wire->input.erase(0,1);
        return value;
    }
    size_t write(const U8 *data,size_t size) {
        assert(size<=static_cast<size_t>(wire->room));
        size=std::min(size,wire->maxWrite);
        wire->output.append(reinterpret_cast<const char *>(data),size);
        return size;
    }
    void stop(unsigned timeout) { assert(timeout==1); if(wire) wire->open=false; }
};
std::deque<Wire *> pending;
struct WiFiServer {
    bool listening = false;
    explicit WiFiServer(U16 port) { assert(port==23); }
    void begin(U16 port,U8 backlog) { assert(port==23 && backlog==2); listening=true; }
    int status() { return listening?LISTEN:0; }
    void stop() { listening=false; }
    bool hasClient() { return !pending.empty(); }
    WiFiClient accept() {
        Wire *wire=pending.front();
        pending.pop_front();
        return {wire};
    }
};

enum Transport { ShellTransport_Telnet };
struct ShellSession {
    using Write=size_t (*)(void *,const U8 *,size_t);
    using Close=void (*)(void *);
    void *context=nullptr;
    Write write=nullptr;
    Close close=nullptr;
    String input;
    int width=80, height=24, ticks=0;
};
int active=0;
void ShellInitialize(ShellSession &s,Transport t,ShellSession::Write w,ShellSession::Close c,void *ctx) {
    assert(t==ShellTransport_Telnet);
    s.write=w; s.close=c; s.context=ctx; ++active;
}
void ShellDisconnect(ShellSession &) { --active; }
void ShellResize(ShellSession &s,U16 w,U16 h) { s.width=w;s.height=h; }
void ShellTick(ShellSession &s) { ++s.ticks; }
void String_ToShell(ShellSession &s,const char *line) {
    s.write(s.context,reinterpret_cast<const U8 *>(line),strlen(line));
}
void String_NewLine_ToShell(ShellSession &s,const char *line) {
    String_ToShell(s,line); String_ToShell(s,"\r\n");
}
void ShellWriteEventLine(ShellSession &s,const char *line) { String_NewLine_ToShell(s,line); }
void ShellClearScreen(ShellSession &) {}
void ShellNewPrompt(ShellSession &s,bool) { String_ToShell(s,"> "); }
void ShellService(ShellSession &s,U8 byte) {
    if (byte==4) s.close(s.context);
    else { s.input+=static_cast<char>(byte); s.write(s.context,&byte,1); }
}

#include "Telnet.cpp"

void pump(int repeat=1) { while(repeat-- > 0) { ++clockMs; Telnet_Service(); } }

int main() {
    Wire a,b,c,d,e,f;
    a.input="early";
    pending={&a,&b};
    pump(4);
    assert(active==2 && MDNS.registrations==1);
    assert(a.output.find("Welcome ")!=String::npos && a.output.find("early")!=String::npos);
    assert(b.output.find("early")==String::npos);
    a.output.clear(); b.output.clear();
    a.bytes({255,251}); b.input="peer"; pump();
    assert(b.output=="peer" && a.output.empty());
    a.bytes({31,255,250,31,0}); pump();
    b.input="2"; pump();
    a.bytes({100,0,30,255,240,255,255}); pump(2);
    assert(b.output=="peer2");
#ifdef TEST_LAMP_CONTROLLER
    assert(a.output==String(2,char(255)));
    assert(LampTelnet::peers[0]->shell.width==100 && LampTelnet::peers[0]->shell.height==30);
    assert(LampTelnet::peers[1]->shell.width==80);
#else
    // The fixed-size line editor declines NAWS and escapes literal IAC.
    assert(a.output==String("\xff\xfe\x1f\xff\xff",5));
#endif
    pending={&c}; pump();
    assert(!c.open && c.output.find("busy")!=String::npos && a.open && b.open);
    a.output.clear(); b.output.clear();
    TelnetBroadcastLine("state"); pump();
    assert(a.output=="state\r\n" && b.output==a.output);
    a.output.clear();b.output.clear();a.room=0;
    a.input="stalled";pump();
    a.input="later";b.input="responsive"; pump();
    assert(a.input=="later" && b.output=="responsive");
    a.maxWrite=2;a.room=3;pump(12);
    assert(a.output=="stalledlater");
    a.output.clear();a.room=2048;a.maxWrite=2048;
    String frame(LampTelnet::queueLimit+512,'F');
    String_ToShell(LampTelnet::peers[0]->shell,frame.c_str());
    assert(LampTelnet::peers[0]->queued<=256);
    pump(12);
    assert(a.output==frame);
    a.output.clear();a.room=0;
    frame.resize(LampTelnet::queueLimit);
    String_ToShell(LampTelnet::peers[0]->shell,frame.c_str());
    assert(LampTelnet::peers[0]->queued==frame.size());
    b.input="!";pump();
    assert(b.output=="responsive!" && a.output.empty());
    a.room=2048;pump(20);
    assert(a.output==frame);
    a.bytes({4,'X'});pump();
    assert(!a.open && a.input=="X" && b.open && active==1);
    pending={&d};d.input="new";pump(3);
    assert(active==2 && LampTelnet::peers[0]->shell.input=="new");
    d.room=0;d.input="blocked";pump();clockMs+=30001;pump();
    assert(!d.open && active==1 && b.open);
    ESP.heap=1000;pending={&e};pump();ESP.heap=32000;
    assert(!e.open && b.open && active==1);
    WiFi.station=false;WiFi.ap=true;pump();
    assert(b.open && active==1);
    WiFi.ap=false;pending={&f};pump();
    assert(!b.open && !f.open && !active && !MDNS.registrations);
    WiFi.station=true;Wire g;pending={&g};pump(2);
    assert(g.open && active==1);
    clockMs+=1800001; pump();
    assert(!g.open && active==0);
    Telnet_End();Telnet_End();
    assert(!MDNS.registrations);
    std::cout << "Telnet session isolation, fragmented input, backpressure, teardown and reuse passed.\n";
}
