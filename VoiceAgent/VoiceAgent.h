#pragma once
// VoiceAgent: two-way audio, spoken responses, chat with other agents and AI
// services, and a live face-to-face conversation mode, in one header.
// In exactly one .cpp file (usually the one with main), write:
//
//     #define VOICE_AGENT_IMPLEMENTATION
//     #include "VoiceAgent/VoiceAgent.h"
//
// and call voice_agent::Main(argc, argv) first thing in main(). See README.md.

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX  // keep std::min/std::max usable
#endif
// winsock2.h must come before windows.h; include this header before <windows.h>.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <mmsystem.h>
#include <sapi.h>
#include <olectl.h>
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <unistd.h>
#endif
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <deque>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace voice_agent {

// ===== NetCompat.h =====
// Minimal socket portability layer (Winsock on Windows, BSD sockets elsewhere).
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#endif
#pragma comment(lib, "ws2_32.lib")
typedef SOCKET socket_t;
#define CV_INVALID_SOCKET INVALID_SOCKET
inline void cv_close_socket(socket_t s) { closesocket(s); }
#else
typedef int socket_t;
#define CV_INVALID_SOCKET (-1)
inline void cv_close_socket(socket_t s) { ::close(s); }
#endif

// ===== AgentLink.h =====
// AgentLink: lets one Call_Vars agent chat with other agents over TCP.
// Every agent can listen for peers and connect out to peers at the same time,
// so any number of copies of the program form a small chat network.
// Messages carry text (chat) or raw 16-bit PCM audio (live voice line).


enum class AgentMessageType : uint8_t {
    Hello = 'H',  // first message on a connection: payload is empty, "from" is the agent name
    Text  = 'T',  // UTF-8 chat text
    Audio = 'A'   // 16 kHz mono signed 16-bit little-endian PCM
};

struct AgentMessage {
    AgentMessageType type;
    std::string from;               // sending agent's name
    std::vector<uint8_t> payload;   // text bytes or PCM bytes

    std::string Text() const { return std::string(payload.begin(), payload.end()); }
};

class AgentLink {
public:
    typedef std::function<void(const AgentMessage&)> Handler;

    explicit AgentLink(const std::string& agentName);
    ~AgentLink();

    // Accept peers on this port (0.0.0.0). Returns false if the port can't be bound.
    bool Listen(uint16_t port);
    // Connect to a peer at host:port. Returns false on failure.
    bool Connect(const std::string& host, uint16_t port);

    // Called on a background thread for every message from any peer.
    void OnMessage(Handler handler);

    // Broadcast to every connected peer.
    void SendText(const std::string& text);
    void SendAudio(const int16_t* samples, size_t count);

    size_t PeerCount();
    const std::string& Name() const { return name; }
    void Shutdown();

private:
    struct Peer {
        socket_t sock;
        std::string name;
        std::thread reader;
        std::mutex writeLock;
        std::atomic<bool> alive;
        Peer() : sock(CV_INVALID_SOCKET), alive(true) {}
    };

    std::string name;
    socket_t listenSock;
    std::thread acceptThread;
    std::atomic<bool> running;
    std::mutex peersLock;
    std::vector<std::shared_ptr<Peer>> peers;
    std::mutex handlerLock;
    Handler handler;

    void AddPeer(socket_t s);
    void ReadLoop(std::shared_ptr<Peer> peer);
    void Broadcast(AgentMessageType type, const uint8_t* data, size_t size);
    static bool SendFrame(Peer& peer, AgentMessageType type, const std::string& from,
                          const uint8_t* data, size_t size);
    static bool RecvAll(socket_t s, uint8_t* buf, size_t size);
    static bool SendAll(socket_t s, const uint8_t* buf, size_t size);
};

// ===== AudioIO.h =====
// AudioIO: full-duplex (bidirectional) audio. Captures the microphone and plays
// to the speakers at the same time, 16 kHz mono 16-bit PCM.
// Windows uses the waveIn/waveOut API (winmm). Other platforms get a silent stub
// so the project still builds and its self-test still runs.


class AudioIO {
public:
    static const int kSampleRate = 16000;
    static const int kFrameSamples = 320;  // 20 ms per captured frame

    typedef std::function<void(const int16_t* samples, size_t count)> CaptureHandler;

    AudioIO();
    ~AudioIO();

    // Opens the default mic and speaker. Returns false when no device is available.
    bool Start(CaptureHandler onCapture);
    void Stop();
    bool IsRunning() const { return running; }

    // Queue samples for playback (non-blocking).
    void Play(const int16_t* samples, size_t count);

private:
    bool running;
    struct Impl;
    Impl* impl;
};

// ===== Speech.h =====
// Speech: turns text into spoken audio (text-to-speech) and the user's voice
// into text (speech-to-text). Windows uses the built-in Speech API (SAPI 5),
// so no extra install or key is needed. Other platforms print instead.


class Speech {
public:
    Speech();
    ~Speech();

    // Speak text out loud without blocking the caller (queued, in order).
    void Say(const std::string& utf8Text);

    // Listen on the default mic for one spoken phrase and return it as text.
    // Returns an empty string on timeout or when recognition isn't available.
    std::string ListenOnce(int timeoutSeconds = 10);

    bool Available() const;

private:
    struct Impl;
    Impl* impl;
};

// ===== AIServiceAgent.h =====
// AIServiceAgent: chats with an outside AI service (any OpenAI-compatible
// chat-completions API: OpenAI, Azure OpenAI, OpenRouter, a local Ollama, ...).
//
// Configure with environment variables, so no key ever lives in the code:
//   CALLVARS_AI_KEY    API key (required)
//   CALLVARS_AI_URL    endpoint, default https://api.openai.com/v1/chat/completions
//   CALLVARS_AI_MODEL  model name, default gpt-4o-mini
// Requests go through curl, which ships with Windows 10 and later.


class AIServiceAgent {
public:
    explicit AIServiceAgent(const std::string& systemPrompt = "");

    bool Configured() const;
    // Sends the message (with the conversation so far) and returns the reply,
    // or a line starting with "[ai error]".
    std::string Ask(const std::string& userText);
    void Reset();
    // After an interruption, keep only what was actually heard of the last reply.
    void MarkLastReplyCut(const std::string& heardPart);

    // Exposed for the self-test.
    static std::string JsonEscape(const std::string& s);
    static std::string ExtractReply(const std::string& responseJson);

private:
    std::string url, model;
    std::vector<std::pair<std::string, std::string>> history;  // role, content
    std::string BuildRequest() const;
};

// ===== AgentConsole.h =====
// AgentConsole: an interactive agent that chats with other agents over the
// network, holds a live two-way voice line, speaks responses, takes voice
// commands, and answers with an AI service. The host program can plug in its
// own responder so other agents can ask it to do what the program does.


class AgentConsole {
public:
    // Return a non-empty string to answer a message yourself; empty falls back to the AI service.
    typedef std::function<std::string(const std::string&)> Responder;

    explicit AgentConsole(const std::string& name);

    bool Listen(uint16_t port) { return link.Listen(port); }
    bool Connect(const std::string& host, uint16_t port) { return link.Connect(host, port); }
    void SetResponder(Responder r) { responder = r; }

    void RunConsole();
    std::string Respond(const std::string& text);

private:
    AgentLink link;
    AudioIO audio;
    Speech speech;
    AIServiceAgent ai;
    Responder responder;
    std::mutex respondLock;
    std::atomic<bool> speakIncoming;
    std::atomic<bool> autoReply;
    std::atomic<bool> voiceLine;

    void HandleIncoming(const AgentMessage& msg);
    void Reply(const std::string& text);
    void ToggleVoiceLine();
    void PrintHelp();
};


} // namespace voice_agent

#ifdef VOICE_AGENT_IMPLEMENTATION
#ifndef VOICE_AGENT_IMPLEMENTED
#define VOICE_AGENT_IMPLEMENTED
namespace voice_agent {
// ===== AgentLink.inl =====

namespace {
#ifdef _WIN32
struct WinsockInit {
    WinsockInit() { WSADATA d; WSAStartup(MAKEWORD(2, 2), &d); }
    ~WinsockInit() { WSACleanup(); }
};
WinsockInit& Winsock() { static WinsockInit w; return w; }
#endif

// Frame: [type:1][nameLen:2 BE][payloadLen:4 BE][name][payload]
const uint32_t kMaxPayload = 16 * 1024 * 1024;
}

inline AgentLink::AgentLink(const std::string& agentName)
    : name(agentName), listenSock(CV_INVALID_SOCKET), running(true) {
#ifdef _WIN32
    Winsock();
#endif
}

inline AgentLink::~AgentLink() { Shutdown(); }

inline void AgentLink::OnMessage(Handler h) {
    std::lock_guard<std::mutex> g(handlerLock);
    handler = h;
}

inline bool AgentLink::Listen(uint16_t port) {
    listenSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listenSock == CV_INVALID_SOCKET) return false;

    int yes = 1;
    setsockopt(listenSock, SOL_SOCKET, SO_REUSEADDR, (const char*)&yes, sizeof(yes));

    sockaddr_in addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);

    if (bind(listenSock, (sockaddr*)&addr, sizeof(addr)) != 0 || listen(listenSock, 8) != 0) {
        cv_close_socket(listenSock);
        listenSock = CV_INVALID_SOCKET;
        return false;
    }

    acceptThread = std::thread([this]() {
        while (running) {
            socket_t s = accept(listenSock, nullptr, nullptr);
            if (s == CV_INVALID_SOCKET) break;
            if (!running) { cv_close_socket(s); break; }
            AddPeer(s);
        }
    });
    return true;
}

inline bool AgentLink::Connect(const std::string& host, uint16_t port) {
    addrinfo hints;
    std::memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* result = nullptr;
    std::string portStr = std::to_string(port);
    if (getaddrinfo(host.c_str(), portStr.c_str(), &hints, &result) != 0 || !result) return false;

    socket_t s = CV_INVALID_SOCKET;
    for (addrinfo* p = result; p; p = p->ai_next) {
        s = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (s == CV_INVALID_SOCKET) continue;
        if (connect(s, p->ai_addr, (int)p->ai_addrlen) == 0) break;
        cv_close_socket(s);
        s = CV_INVALID_SOCKET;
    }
    freeaddrinfo(result);
    if (s == CV_INVALID_SOCKET) return false;
    AddPeer(s);
    return true;
}

inline void AgentLink::AddPeer(socket_t s) {
    int yes = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&yes, sizeof(yes));

    std::shared_ptr<Peer> peer = std::make_shared<Peer>();
    peer->sock = s;
    SendFrame(*peer, AgentMessageType::Hello, name, nullptr, 0);
    {
        std::lock_guard<std::mutex> g(peersLock);
        peers.push_back(peer);
    }
    peer->reader = std::thread(&AgentLink::ReadLoop, this, peer);
}

inline void AgentLink::ReadLoop(std::shared_ptr<Peer> peer) {
    while (running && peer->alive) {
        uint8_t header[7];
        if (!RecvAll(peer->sock, header, sizeof(header))) break;

        AgentMessage msg;
        msg.type = (AgentMessageType)header[0];
        uint16_t nameLen = (uint16_t)((header[1] << 8) | header[2]);
        uint32_t payloadLen = ((uint32_t)header[3] << 24) | ((uint32_t)header[4] << 16) |
                              ((uint32_t)header[5] << 8) | (uint32_t)header[6];
        if (payloadLen > kMaxPayload) break;

        std::vector<uint8_t> nameBuf(nameLen);
        if (nameLen && !RecvAll(peer->sock, nameBuf.data(), nameLen)) break;
        msg.from.assign(nameBuf.begin(), nameBuf.end());
        msg.payload.resize(payloadLen);
        if (payloadLen && !RecvAll(peer->sock, msg.payload.data(), payloadLen)) break;

        if (msg.type == AgentMessageType::Hello) {
            peer->name = msg.from;
            std::cout << "[link] " << name << " connected to agent '" << peer->name << "'" << std::endl;
        }

        Handler h;
        {
            std::lock_guard<std::mutex> g(handlerLock);
            h = handler;
        }
        if (h) h(msg);
    }
    peer->alive = false;
}

inline bool AgentLink::SendFrame(Peer& peer, AgentMessageType type, const std::string& from,
                          const uint8_t* data, size_t size) {
    if (!peer.alive) return false;
    uint16_t nameLen = (uint16_t)from.size();
    uint32_t len = (uint32_t)size;
    uint8_t header[7] = {
        (uint8_t)type,
        (uint8_t)(nameLen >> 8), (uint8_t)(nameLen & 0xFF),
        (uint8_t)(len >> 24), (uint8_t)(len >> 16), (uint8_t)(len >> 8), (uint8_t)len
    };
    std::lock_guard<std::mutex> g(peer.writeLock);
    bool ok = SendAll(peer.sock, header, sizeof(header)) &&
              SendAll(peer.sock, (const uint8_t*)from.data(), from.size()) &&
              (size == 0 || SendAll(peer.sock, data, size));
    if (!ok) peer.alive = false;
    return ok;
}

inline void AgentLink::Broadcast(AgentMessageType type, const uint8_t* data, size_t size) {
    std::vector<std::shared_ptr<Peer>> snapshot;
    {
        std::lock_guard<std::mutex> g(peersLock);
        snapshot = peers;
    }
    for (auto& p : snapshot) SendFrame(*p, type, name, data, size);
}

inline void AgentLink::SendText(const std::string& text) {
    Broadcast(AgentMessageType::Text, (const uint8_t*)text.data(), text.size());
}

inline void AgentLink::SendAudio(const int16_t* samples, size_t count) {
    // PCM goes on the wire little-endian regardless of host order.
    std::vector<uint8_t> bytes(count * 2);
    for (size_t i = 0; i < count; ++i) {
        uint16_t v = (uint16_t)samples[i];
        bytes[i * 2] = (uint8_t)(v & 0xFF);
        bytes[i * 2 + 1] = (uint8_t)(v >> 8);
    }
    Broadcast(AgentMessageType::Audio, bytes.data(), bytes.size());
}

inline size_t AgentLink::PeerCount() {
    std::lock_guard<std::mutex> g(peersLock);
    size_t n = 0;
    for (auto& p : peers) if (p->alive) ++n;
    return n;
}

inline void AgentLink::Shutdown() {
    if (!running.exchange(false)) return;
    if (listenSock != CV_INVALID_SOCKET) {
#ifdef _WIN32
        shutdown(listenSock, SD_BOTH);
#else
        shutdown(listenSock, SHUT_RDWR);
#endif
        cv_close_socket(listenSock);
        listenSock = CV_INVALID_SOCKET;
    }
    if (acceptThread.joinable()) acceptThread.join();

    std::vector<std::shared_ptr<Peer>> snapshot;
    {
        std::lock_guard<std::mutex> g(peersLock);
        snapshot.swap(peers);
    }
    for (auto& p : snapshot) {
        p->alive = false;
#ifdef _WIN32
        shutdown(p->sock, SD_BOTH);
#else
        shutdown(p->sock, SHUT_RDWR);
#endif
        cv_close_socket(p->sock);
        if (p->reader.joinable()) p->reader.join();
    }
}

inline bool AgentLink::RecvAll(socket_t s, uint8_t* buf, size_t size) {
    size_t got = 0;
    while (got < size) {
        int n = recv(s, (char*)buf + got, (int)(size - got), 0);
        if (n <= 0) return false;
        got += (size_t)n;
    }
    return true;
}

inline bool AgentLink::SendAll(socket_t s, const uint8_t* buf, size_t size) {
    size_t sent = 0;
    while (sent < size) {
#ifdef _WIN32
        int n = send(s, (const char*)buf + sent, (int)(size - sent), 0);
#else
        int n = (int)send(s, (const char*)buf + sent, size - sent, MSG_NOSIGNAL);
#endif
        if (n <= 0) return false;
        sent += (size_t)n;
    }
    return true;
}

// ===== AudioIO.inl =====

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#endif
#pragma comment(lib, "winmm.lib")

struct AudioIO::Impl {
    HWAVEIN waveIn = nullptr;
    HWAVEOUT waveOut = nullptr;
    HANDLE inEvent = nullptr;
    static const int kInBuffers = 4;
    WAVEHDR inHdr[kInBuffers];
    std::vector<int16_t> inData[kInBuffers];
    std::thread captureThread;
    std::atomic<bool> stop{false};
    CaptureHandler onCapture;

    std::mutex outLock;
    std::deque<WAVEHDR*> outPending;

    void ReapPlayed() {
        std::lock_guard<std::mutex> g(outLock);
        while (!outPending.empty() && (outPending.front()->dwFlags & WHDR_DONE)) {
            WAVEHDR* h = outPending.front();
            outPending.pop_front();
            waveOutUnprepareHeader(waveOut, h, sizeof(WAVEHDR));
            delete[] h->lpData;
            delete h;
        }
    }
};

static WAVEFORMATEX PcmFormat() {
    WAVEFORMATEX fmt = {};
    fmt.wFormatTag = WAVE_FORMAT_PCM;
    fmt.nChannels = 1;
    fmt.nSamplesPerSec = AudioIO::kSampleRate;
    fmt.wBitsPerSample = 16;
    fmt.nBlockAlign = 2;
    fmt.nAvgBytesPerSec = AudioIO::kSampleRate * 2;
    return fmt;
}

inline AudioIO::AudioIO() : running(false), impl(new Impl()) {}
inline AudioIO::~AudioIO() { Stop(); delete impl; }

inline bool AudioIO::Start(CaptureHandler onCapture) {
    if (running) return true;
    WAVEFORMATEX fmt = PcmFormat();
    impl->onCapture = onCapture;
    impl->stop = false;

    if (waveOutOpen(&impl->waveOut, WAVE_MAPPER, &fmt, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
        std::cout << "[audio] No speaker/output device available." << std::endl;
        impl->waveOut = nullptr;
        return false;
    }

    impl->inEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
    if (waveInOpen(&impl->waveIn, WAVE_MAPPER, &fmt, (DWORD_PTR)impl->inEvent, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
        std::cout << "[audio] No microphone available; playback only." << std::endl;
        impl->waveIn = nullptr;
    }

    if (impl->waveIn) {
        for (int i = 0; i < Impl::kInBuffers; ++i) {
            impl->inData[i].assign(kFrameSamples, 0);
            WAVEHDR& h = impl->inHdr[i];
            ZeroMemory(&h, sizeof(h));
            h.lpData = (LPSTR)impl->inData[i].data();
            h.dwBufferLength = kFrameSamples * 2;
            waveInPrepareHeader(impl->waveIn, &h, sizeof(h));
            waveInAddBuffer(impl->waveIn, &h, sizeof(h));
        }
        waveInStart(impl->waveIn);
        Impl* p = impl;
        impl->captureThread = std::thread([p]() {
            while (!p->stop) {
                WaitForSingleObject(p->inEvent, 100);
                for (int i = 0; i < Impl::kInBuffers; ++i) {
                    WAVEHDR& h = p->inHdr[i];
                    if (!(h.dwFlags & WHDR_DONE) || p->stop) continue;
                    if (p->onCapture && h.dwBytesRecorded)
                        p->onCapture((const int16_t*)h.lpData, h.dwBytesRecorded / 2);
                    h.dwFlags &= ~WHDR_DONE;
                    waveInAddBuffer(p->waveIn, &h, sizeof(h));
                }
                p->ReapPlayed();
            }
        });
    }
    running = true;
    std::cout << "[audio] Live audio on (mic + speaker)." << std::endl;
    return true;
}

inline void AudioIO::Play(const int16_t* samples, size_t count) {
    if (!running || !impl->waveOut || count == 0) return;
    impl->ReapPlayed();
    WAVEHDR* h = new WAVEHDR();
    ZeroMemory(h, sizeof(WAVEHDR));
    char* data = new char[count * 2];
    memcpy(data, samples, count * 2);
    h->lpData = data;
    h->dwBufferLength = (DWORD)(count * 2);
    waveOutPrepareHeader(impl->waveOut, h, sizeof(WAVEHDR));
    {
        std::lock_guard<std::mutex> g(impl->outLock);
        impl->outPending.push_back(h);
    }
    waveOutWrite(impl->waveOut, h, sizeof(WAVEHDR));
}

inline void AudioIO::Stop() {
    if (!running) return;
    running = false;
    impl->stop = true;
    if (impl->waveIn) {
        waveInStop(impl->waveIn);
        waveInReset(impl->waveIn);
    }
    if (impl->captureThread.joinable()) impl->captureThread.join();
    if (impl->waveIn) {
        for (int i = 0; i < Impl::kInBuffers; ++i)
            waveInUnprepareHeader(impl->waveIn, &impl->inHdr[i], sizeof(WAVEHDR));
        waveInClose(impl->waveIn);
        impl->waveIn = nullptr;
    }
    if (impl->waveOut) {
        waveOutReset(impl->waveOut);
        impl->ReapPlayed();
        waveOutClose(impl->waveOut);
        impl->waveOut = nullptr;
    }
    if (impl->inEvent) { CloseHandle(impl->inEvent); impl->inEvent = nullptr; }
    std::cout << "[audio] Live audio off." << std::endl;
}

#else  // non-Windows stub

struct AudioIO::Impl {};
inline AudioIO::AudioIO() : running(false), impl(new Impl()) {}
inline AudioIO::~AudioIO() { Stop(); delete impl; }
inline bool AudioIO::Start(CaptureHandler) {
    std::cout << "[audio] Live audio is only implemented on Windows in this build." << std::endl;
    return false;
}
inline void AudioIO::Play(const int16_t*, size_t) {}
inline void AudioIO::Stop() { running = false; }

#endif

// ===== Speech.inl =====

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#endif
#pragma comment(lib, "sapi.lib")
#pragma comment(lib, "ole32.lib")

namespace {
std::wstring Widen(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}
std::string Narrow(const wchar_t* w) {
    if (!w || !*w) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
    return s;
}
void FreeEvent(SPEVENT& e) {
    if (e.elParamType == SPET_LPARAM_IS_OBJECT && e.lParam) ((IUnknown*)e.lParam)->Release();
    else if ((e.elParamType == SPET_LPARAM_IS_POINTER || e.elParamType == SPET_LPARAM_IS_STRING) && e.lParam)
        CoTaskMemFree((void*)e.lParam);
}
}

struct Speech::Impl {
    std::thread worker;
    std::mutex lock;
    std::condition_variable cv;
    std::deque<std::wstring> queue;
    bool stop = false;
    std::atomic<bool> ttsOk{false};

    void Run() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ISpVoice* voice = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_ALL, IID_ISpVoice, (void**)&voice)))
            ttsOk = true;
        for (;;) {
            std::wstring text;
            {
                std::unique_lock<std::mutex> g(lock);
                cv.wait(g, [this] { return stop || !queue.empty(); });
                if (stop && queue.empty()) break;
                text = queue.front();
                queue.pop_front();
            }
            if (voice) voice->Speak(text.c_str(), SPF_DEFAULT, nullptr);
        }
        if (voice) voice->Release();
        CoUninitialize();
    }
};

inline Speech::Speech() : impl(new Impl()) {
    impl->worker = std::thread([this] { impl->Run(); });
}

inline Speech::~Speech() {
    {
        std::lock_guard<std::mutex> g(impl->lock);
        impl->stop = true;
    }
    impl->cv.notify_all();
    if (impl->worker.joinable()) impl->worker.join();
    delete impl;
}

inline bool Speech::Available() const { return impl->ttsOk; }

inline void Speech::Say(const std::string& utf8Text) {
    {
        std::lock_guard<std::mutex> g(impl->lock);
        impl->queue.push_back(Widen(utf8Text));
    }
    impl->cv.notify_one();
}

inline std::string Speech::ListenOnce(int timeoutSeconds) {
    std::string heard;
    HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ISpRecognizer* rec = nullptr;
    ISpRecoContext* ctx = nullptr;
    ISpRecoGrammar* grammar = nullptr;

    bool ok = SUCCEEDED(CoCreateInstance(CLSID_SpSharedRecognizer, nullptr, CLSCTX_ALL,
                                         IID_ISpRecognizer, (void**)&rec)) &&
              SUCCEEDED(rec->CreateRecoContext(&ctx)) &&
              SUCCEEDED(ctx->SetNotifyWin32Event()) &&
              SUCCEEDED(ctx->SetInterest(SPFEI(SPEI_RECOGNITION), SPFEI(SPEI_RECOGNITION))) &&
              SUCCEEDED(ctx->CreateGrammar(0, &grammar)) &&
              SUCCEEDED(grammar->LoadDictation(nullptr, SPLO_STATIC)) &&
              SUCCEEDED(grammar->SetDictationState(SPRS_ACTIVE));

    if (!ok) {
        std::cout << "[speech] Speech recognition isn't available on this PC." << std::endl;
    } else {
        std::cout << "[speech] Listening..." << std::endl;
        DWORD deadline = GetTickCount() + (DWORD)timeoutSeconds * 1000;
        while (heard.empty() && GetTickCount() < deadline) {
            if (ctx->WaitForNotifyEvent(250) != S_OK) continue;
            SPEVENT evt;
            ULONG fetched = 0;
            while (SUCCEEDED(ctx->GetEvents(1, &evt, &fetched)) && fetched == 1) {
                if (evt.eEventId == SPEI_RECOGNITION && evt.elParamType == SPET_LPARAM_IS_OBJECT) {
                    ISpRecoResult* result = (ISpRecoResult*)evt.lParam;
                    LPWSTR text = nullptr;
                    if (SUCCEEDED(result->GetText(SP_GETWHOLEPHRASE, SP_GETWHOLEPHRASE, TRUE, &text, nullptr))) {
                        heard = Narrow(text);
                        CoTaskMemFree(text);
                    }
                }
                FreeEvent(evt);
                fetched = 0;
            }
        }
        grammar->SetDictationState(SPRS_INACTIVE);
    }
    if (grammar) grammar->Release();
    if (ctx) ctx->Release();
    if (rec) rec->Release();
    if (SUCCEEDED(init)) CoUninitialize();
    return heard;
}

#else  // non-Windows stub

struct Speech::Impl {};
inline Speech::Speech() : impl(new Impl()) {}
inline Speech::~Speech() { delete impl; }
inline bool Speech::Available() const { return false; }
inline void Speech::Say(const std::string& text) { std::cout << "[say] " << text << std::endl; }
inline std::string Speech::ListenOnce(int) {
    std::cout << "[speech] Speech recognition is only implemented on Windows in this build." << std::endl;
    return std::string();
}

#endif

// ===== AIServiceAgent.inl =====

#ifdef _WIN32
#define CV_POPEN _popen
#define CV_PCLOSE _pclose
#else
#define CV_POPEN popen
#define CV_PCLOSE pclose
#endif

namespace {
std::string Env(const char* name, const char* fallback) {
#ifdef _WIN32
    char* value = nullptr;
    size_t len = 0;
    std::string out = fallback;
    if (_dupenv_s(&value, &len, name) == 0 && value) { if (*value) out = value; free(value); }
    return out;
#else
    const char* v = std::getenv(name);
    return (v && *v) ? std::string(v) : std::string(fallback);
#endif
}
}

inline AIServiceAgent::AIServiceAgent(const std::string& systemPrompt) {
    url = Env("CALLVARS_AI_URL", "https://api.openai.com/v1/chat/completions");
    model = Env("CALLVARS_AI_MODEL", "gpt-4o-mini");
    if (!systemPrompt.empty()) history.push_back(std::make_pair(std::string("system"), systemPrompt));
}

inline bool AIServiceAgent::Configured() const { return !Env("CALLVARS_AI_KEY", "").empty(); }

inline void AIServiceAgent::Reset() {
    if (!history.empty() && history.front().first == "system") history.resize(1);
    else history.clear();
}

inline std::string AIServiceAgent::JsonEscape(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) { char buf[8]; snprintf(buf, sizeof(buf), "\\u%04x", c); out += buf; }
            else out += (char)c;
        }
    }
    return out;
}

inline std::string AIServiceAgent::BuildRequest() const {
    std::ostringstream j;
    j << "{\"model\":\"" << JsonEscape(model) << "\",\"messages\":[";
    for (size_t i = 0; i < history.size(); ++i) {
        if (i) j << ",";
        j << "{\"role\":\"" << history[i].first << "\",\"content\":\"" << JsonEscape(history[i].second) << "\"}";
    }
    j << "]}";
    return j.str();
}

static void AppendUtf8(std::string& out, unsigned cp) {
    if (cp < 0x80) out += (char)cp;
    else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
    else { out += (char)(0xF0 | (cp >> 18)); out += (char)(0x80 | ((cp >> 12) & 0x3F)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
}

// Pulls choices[0].message.content out of a chat-completions response.
inline std::string AIServiceAgent::ExtractReply(const std::string& json) {
    size_t msg = json.find("\"message\"");
    size_t key = json.find("\"content\"", msg == std::string::npos ? 0 : msg);
    if (key == std::string::npos) {
        size_t err = json.find("\"message\"");
        return "[ai error] " + (err == std::string::npos ? std::string("no reply in response") : json.substr(0, 300));
    }
    size_t p = json.find(':', key);
    if (p == std::string::npos) return "[ai error] malformed response";
    ++p;
    while (p < json.size() && (json[p] == ' ' || json[p] == '\n' || json[p] == '\r' || json[p] == '\t')) ++p;
    if (p >= json.size() || json[p] != '"') return "[ai error] empty reply";
    std::string out;
    for (size_t i = p + 1; i < json.size(); ++i) {
        char c = json[i];
        if (c == '"') break;
        if (c != '\\' || i + 1 >= json.size()) { out += c; continue; }
        char e = json[++i];
        switch (e) {
        case 'n': out += '\n'; break;
        case 't': out += '\t'; break;
        case 'r': break;
        case 'b': case 'f': break;
        case 'u': {
            if (i + 4 >= json.size()) break;
            unsigned cp = (unsigned)strtoul(json.substr(i + 1, 4).c_str(), nullptr, 16);
            i += 4;
            if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 < json.size() && json[i + 1] == '\\' && json[i + 2] == 'u') {
                unsigned lo = (unsigned)strtoul(json.substr(i + 3, 4).c_str(), nullptr, 16);
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                i += 6;
            }
            AppendUtf8(out, cp);
            break;
        }
        default: out += e;
        }
    }
    return out;
}

inline std::string AIServiceAgent::Ask(const std::string& userText) {
    if (!Configured()) return "[ai error] Set CALLVARS_AI_KEY to talk to an AI service.";
    history.push_back(std::make_pair(std::string("user"), userText));

    const char* bodyPath = "callvars_ai_request.json";
    {
        std::ofstream f(bodyPath, std::ios::binary);
        f << BuildRequest();
    }
    // The key is expanded by the shell from the environment, never written to disk.
#ifdef _WIN32
    std::string cmd = "curl -s -S -X POST \"" + url + "\" -H \"Content-Type: application/json\" "
                      "-H \"Authorization: Bearer %CALLVARS_AI_KEY%\" --data-binary @" + bodyPath + " 2>&1";
#else
    std::string cmd = "curl -s -S -X POST '" + url + "' -H 'Content-Type: application/json' "
                      "-H \"Authorization: Bearer $CALLVARS_AI_KEY\" --data-binary @" + bodyPath + " 2>&1";
#endif
    std::string response;
    FILE* pipe = CV_POPEN(cmd.c_str(), "r");
    if (pipe) {
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), pipe)) > 0) response.append(buf, n);
        CV_PCLOSE(pipe);
    }
    std::remove(bodyPath);

    if (response.empty()) { history.pop_back(); return "[ai error] no response (is curl installed?)"; }
    std::string reply = ExtractReply(response);
    if (reply.compare(0, 10, "[ai error]") == 0) history.pop_back();
    else history.push_back(std::make_pair(std::string("assistant"), reply));
    return reply;
}

inline void AIServiceAgent::MarkLastReplyCut(const std::string& heardPart) {
    if (!history.empty() && history.back().first == "assistant")
        history.back().second = heardPart + (heardPart.empty() ? "" : " ") + "[cut off]";
}

// ===== Persona.inl =====
// ===== Persona.inl =====
// Live, face-to-face conversation in the style of Nuance Labs' Emma:
//  - full duplex: the agent keeps listening while it talks
//  - backchannels ("mm-hm", "right") and nods while you speak
//  - barge-in: start talking and it stops mid-sentence and listens
//  - natural turn-taking timed on your pauses, with a "hmm" if it needs a moment
//  - an animated face (your photo or a drawn one) that blinks, nods, breathes,
//    and lip-syncs to its own voice
// Audio, speech and the face window use Windows APIs; elsewhere the turn-taking
// logic still builds and is covered by the self-test.

// ---- Turn-taking: voice activity, backchannels, end of turn, barge-in ----

struct ConversationTiming {
    int endOfTurnMs = 650;          // silence that ends the user's turn
    int backchannelGapMs = 240;     // a short breath mid-speech invites "mm-hm"
    int backchannelMinTalkMs = 1600;
    int backchannelCooldownMs = 4500;
    int bargeInMs = 220;            // sustained speech over the agent's voice
    int minUtteranceMs = 300;       // shorter bursts (a cough, a click) are ignored
    double speechAboveNoiseDb = 12.0;
    double bargeInExtraDb = 10.0;   // the agent's own voice leaks into the mic
};

class TurnTaker {
public:
    enum Event { kNone, kUserStarted, kBackchannel, kUserFinished, kBargeIn };

    explicit TurnTaker(const ConversationTiming& t = ConversationTiming()) : timing(t) {}

    // Feed one captured frame (any size, 16 kHz mono). Returns what happened.
    Event Feed(const int16_t* s, size_t n, bool agentSpeaking) {
        if (n == 0) return kNone;
        double sum = 0;
        for (size_t i = 0; i < n; ++i) sum += (double)s[i] * s[i];
        double rms = std::sqrt(sum / n) / 32768.0;
        level = 20.0 * std::log10(rms + 1e-9);
        int ms = (int)(n * 1000 / AudioIO::kSampleRate);

        // Track the noise floor: fall fast, rise slowly.
        if (level < noise) noise = noise * 0.7 + level * 0.3;
        else if (!talking) noise += 0.02 * ms / 20.0;
        if (noise < -90) noise = -90;

        bool loud = level > noise + timing.speechAboveNoiseDb && level > -55.0;

        // While the agent talks, learn how loud its own voice is in the mic
        // (speaker echo) so only the person talking over it counts.
        if (agentSpeaking) {
            if (agentMs < 400) echo = agentMs == 0 ? level : (std::max)(echo, level);
            else if (level < echo) echo = echo * 0.95 + level * 0.05;
            else if (onsetMs == 0) echo += 0.05;
            agentMs += ms;
        } else {
            agentMs = 0;
            echo = noise;
        }
        bool veryLoud = loud && agentMs >= 400 && level > echo + timing.bargeInExtraDb;

        preRoll.insert(preRoll.end(), s, s + n);
        size_t keep = AudioIO::kSampleRate * 3 / 10;  // 300 ms before speech starts
        if (preRoll.size() > keep) preRoll.erase(preRoll.begin(), preRoll.end() - keep);

        if (sinceBackchannel < 1000000) sinceBackchannel += ms;

        if (!talking) {
            if (agentSpeaking) {
                onsetMs = veryLoud ? onsetMs + ms : 0;
                if (onsetMs >= timing.bargeInMs) { BeginTurn(); return kBargeIn; }
                return kNone;
            }
            onsetMs = loud ? onsetMs + ms : 0;
            if (onsetMs >= 60) { BeginTurn(); return kUserStarted; }
            return kNone;
        }

        utterance.insert(utterance.end(), s, s + n);
        if (loud) {
            talkMs += silentMs + ms;
            silentMs = 0;
            gapUsed = false;
            return kNone;
        }
        silentMs += ms;
        if (silentMs >= timing.endOfTurnMs) {
            talking = false;
            onsetMs = 0;
            if (talkMs >= timing.minUtteranceMs) { finished = true; return kUserFinished; }
            utterance.clear();
            return kNone;
        }
        if (!gapUsed && silentMs >= timing.backchannelGapMs && talkMs >= timing.backchannelMinTalkMs &&
            sinceBackchannel >= timing.backchannelCooldownMs && !agentSpeaking) {
            gapUsed = true;
            sinceBackchannel = 0;
            return kBackchannel;
        }
        return kNone;
    }

    bool UserTalking() const { return talking; }
    double LevelDb() const { return level; }
    double NoiseDb() const { return noise; }

    // The finished utterance (with a little audio from before it started).
    std::vector<int16_t> TakeUtterance() {
        std::vector<int16_t> out;
        out.swap(utterance);
        finished = false;
        return out;
    }

private:
    ConversationTiming timing;
    double level = -90, noise = -60, echo = -60;
    int agentMs = 0;
    bool talking = false, finished = false, gapUsed = false;
    int onsetMs = 0, talkMs = 0, silentMs = 0, sinceBackchannel = 1 << 20;
    std::vector<int16_t> preRoll, utterance;

    void BeginTurn() {
        talking = true;
        finished = false;
        gapUsed = false;
        talkMs = onsetMs;
        silentMs = 0;
        utterance = preRoll;
    }
};

// SAPI viseme id (0-21) -> how open the mouth is, 0..1.
inline float VisemeOpenness(int v) {
    static const float open[22] = {0.0f, 0.9f, 1.0f, 0.8f, 0.65f, 0.5f, 0.4f, 0.35f, 0.7f, 0.85f, 0.7f,
                                   0.9f, 0.5f, 0.4f, 0.45f, 0.2f, 0.3f, 0.3f, 0.15f, 0.3f, 0.4f, 0.0f};
    return (v >= 0 && v < 22) ? open[v] : 0.0f;
}

// Writes 16 kHz mono 16-bit PCM as a .wav file.
inline bool WriteWav(const std::string& path, const std::vector<int16_t>& pcm) {
    std::ofstream f(path.c_str(), std::ios::binary);
    if (!f) return false;
    auto u32 = [&](uint32_t v) { f.put((char)(v & 255)); f.put((char)((v >> 8) & 255)); f.put((char)((v >> 16) & 255)); f.put((char)(v >> 24)); };
    auto u16 = [&](uint16_t v) { f.put((char)(v & 255)); f.put((char)(v >> 8)); };
    uint32_t bytes = (uint32_t)(pcm.size() * 2);
    f.write("RIFF", 4); u32(36 + bytes); f.write("WAVE", 4);
    f.write("fmt ", 4); u32(16); u16(1); u16(1); u32(AudioIO::kSampleRate); u32(AudioIO::kSampleRate * 2); u16(2); u16(16);
    f.write("data", 4); u32(bytes);
    for (int16_t s : pcm) u16((uint16_t)s);
    return (bool)f;
}

// Pulls "text":"..." out of a speech-to-text response.
inline std::string ExtractTranscript(const std::string& json) {
    size_t key = json.find("\"text\"");
    if (key == std::string::npos) return std::string();
    // Reuse the chat parser by presenting the value as a "content" field.
    std::string wrapped = "{\"message\":{\"content\"" + json.substr(key + 6);
    std::string t = AIServiceAgent::ExtractReply(wrapped);
    if (t.compare(0, 10, "[ai error]") == 0) return std::string();
    size_t a = t.find_first_not_of(" \t\r\n"), b = t.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : t.substr(a, b - a + 1);
}

// Speech to text for one utterance: the AI service's transcription endpoint
// (Whisper-style) when a key is set, else Windows speech recognition.
inline std::string TranscribeUtterance(const std::vector<int16_t>& pcm) {
    const std::string wav = "voice_agent_turn.wav";
    if (!WriteWav(wav, pcm)) return std::string();
    std::string text;

    std::string key = Env("CALLVARS_AI_KEY", "");
    std::string sttUrl = Env("CALLVARS_STT_URL", "");
    if (sttUrl.empty()) {
        std::string chat = Env("CALLVARS_AI_URL", "https://api.openai.com/v1/chat/completions");
        size_t p = chat.find("/chat/completions");
        if (p != std::string::npos) sttUrl = chat.substr(0, p) + "/audio/transcriptions";
    }
    if (!key.empty() && !sttUrl.empty()) {
        std::string model = Env("CALLVARS_STT_MODEL", "whisper-1");
#ifdef _WIN32
        std::string cmd = "curl -s -S -X POST \"" + sttUrl + "\" -H \"Authorization: Bearer %CALLVARS_AI_KEY%\" "
                          "-F \"file=@" + wav + "\" -F \"model=" + model + "\" 2>&1";
#else
        std::string cmd = "curl -s -S -X POST '" + sttUrl + "' -H \"Authorization: Bearer $CALLVARS_AI_KEY\" "
                          "-F 'file=@" + wav + "' -F 'model=" + model + "' 2>&1";
#endif
        std::string response;
        FILE* pipe = CV_POPEN(cmd.c_str(), "r");
        if (pipe) {
            char buf[4096];
            size_t n;
            while ((n = fread(buf, 1, sizeof(buf), pipe)) > 0) response.append(buf, n);
            CV_PCLOSE(pipe);
        }
        text = ExtractTranscript(response);
    }

#ifdef _WIN32
    if (text.empty()) {
        // Windows speech recognition, reading the utterance from the .wav file.
        HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ISpStream* stream = nullptr;
        ISpRecognizer* rec = nullptr;
        ISpRecoContext* ctx = nullptr;
        ISpRecoGrammar* grammar = nullptr;
        std::wstring wpath = Widen(wav);
        ULONGLONG interest = SPFEI(SPEI_RECOGNITION) | SPFEI(SPEI_END_SR_STREAM);
        bool ok = SUCCEEDED(CoCreateInstance(CLSID_SpStream, nullptr, CLSCTX_ALL, IID_ISpStream, (void**)&stream)) &&
                  SUCCEEDED(stream->BindToFile(wpath.c_str(), SPFM_OPEN_READONLY, nullptr, nullptr, SPFEI_ALL_EVENTS)) &&
                  SUCCEEDED(CoCreateInstance(CLSID_SpInprocRecognizer, nullptr, CLSCTX_ALL, IID_ISpRecognizer, (void**)&rec)) &&
                  SUCCEEDED(rec->SetInput(stream, TRUE)) &&
                  SUCCEEDED(rec->CreateRecoContext(&ctx)) &&
                  SUCCEEDED(ctx->SetNotifyWin32Event()) &&
                  SUCCEEDED(ctx->SetInterest(interest, interest)) &&
                  SUCCEEDED(ctx->CreateGrammar(0, &grammar)) &&
                  SUCCEEDED(grammar->LoadDictation(nullptr, SPLO_STATIC)) &&
                  SUCCEEDED(grammar->SetDictationState(SPRS_ACTIVE));
        if (ok) {
            bool done = false;
            DWORD deadline = GetTickCount() + 15000;
            while (!done && GetTickCount() < deadline) {
                if (ctx->WaitForNotifyEvent(200) != S_OK) continue;
                SPEVENT evt;
                ULONG fetched = 0;
                while (SUCCEEDED(ctx->GetEvents(1, &evt, &fetched)) && fetched == 1) {
                    if (evt.eEventId == SPEI_RECOGNITION && evt.elParamType == SPET_LPARAM_IS_OBJECT) {
                        LPWSTR t = nullptr;
                        if (SUCCEEDED(((ISpRecoResult*)evt.lParam)->GetText(SP_GETWHOLEPHRASE, SP_GETWHOLEPHRASE, TRUE, &t, nullptr))) {
                            if (!text.empty()) text += " ";
                            text += Narrow(t);
                            CoTaskMemFree(t);
                        }
                    }
                    if (evt.eEventId == SPEI_END_SR_STREAM) done = true;
                    FreeEvent(evt);
                    fetched = 0;
                }
            }
            grammar->SetDictationState(SPRS_INACTIVE);
        }
        if (grammar) grammar->Release();
        if (ctx) ctx->Release();
        if (rec) rec->Release();
        if (stream) { stream->Close(); stream->Release(); }
        if (SUCCEEDED(init)) CoUninitialize();
    }
#endif
    std::remove(wav.c_str());
    return text;
}

// ---- LiveVoice: speech that can be cut off, with lip-sync data ----

class LiveVoice {
public:
    LiveVoice();
    ~LiveVoice();
    void Say(const std::string& text);         // replaces anything being said
    void Backchannel(const std::string& text); // quiet, quick, only when silent
    void Stop();                               // stop mid-word (barge-in)
    bool Speaking() const { return speaking; }
    float MouthOpen() const { return mouth; }
    // How much of the last Say() was actually heard before Stop().
    std::string SpokenSoFar();

private:
    std::atomic<bool> speaking{false};
    std::atomic<float> mouth{0.0f};
#ifdef _WIN32
    struct Cmd { int kind; std::wstring text; };  // 0 say, 1 backchannel, 2 stop
    std::thread worker;
    std::mutex lock;
    std::deque<Cmd> cmds;
    HANDLE wake = nullptr;
    bool quit = false;
    std::string current;
    std::atomic<size_t> spokenChars{0};
    void Run();
#else
    std::string current;
    std::chrono::steady_clock::time_point until;
#endif
};

#ifdef _WIN32
inline LiveVoice::LiveVoice() {
    wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    worker = std::thread([this] { Run(); });
}

inline LiveVoice::~LiveVoice() {
    { std::lock_guard<std::mutex> g(lock); quit = true; }
    SetEvent(wake);
    if (worker.joinable()) worker.join();
    CloseHandle(wake);
}

inline void LiveVoice::Say(const std::string& text) {
    std::lock_guard<std::mutex> g(lock);
    current = text;
    spokenChars = 0;
    speaking = true;  // set now so the listener treats it as the agent's turn
    cmds.push_back(Cmd{0, Widen(text)});
    SetEvent(wake);
}

inline void LiveVoice::Backchannel(const std::string& text) {
    std::lock_guard<std::mutex> g(lock);
    cmds.push_back(Cmd{1, Widen(text)});
    SetEvent(wake);
}

inline void LiveVoice::Stop() {
    std::lock_guard<std::mutex> g(lock);
    cmds.push_back(Cmd{2, std::wstring()});
    SetEvent(wake);
}

inline std::string LiveVoice::SpokenSoFar() {
    std::lock_guard<std::mutex> g(lock);
    // spokenChars counts UTF-16 units; close enough for the ASCII the AI mostly says.
    size_t n = spokenChars;
    if (n >= current.size()) return current;
    size_t cut = current.rfind(' ', n);
    return current.substr(0, cut == std::string::npos ? n : cut);
}

inline void LiveVoice::Run() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ISpVoice* voice = nullptr;
    if (FAILED(CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_ALL, IID_ISpVoice, (void**)&voice))) voice = nullptr;
    HANDLE voiceEvent = nullptr;
    if (voice) {
        // Pick a voice by name, e.g. VOICE_AGENT_VOICE=David or Zira.
        std::string want = Env("VOICE_AGENT_VOICE", "");
        if (!want.empty()) {
            ISpObjectTokenCategory* cat = nullptr;
            IEnumSpObjectTokens* tokens = nullptr;
            if (SUCCEEDED(CoCreateInstance(CLSID_SpObjectTokenCategory, nullptr, CLSCTX_ALL, IID_ISpObjectTokenCategory, (void**)&cat)) &&
                SUCCEEDED(cat->SetId(SPCAT_VOICES, FALSE)) && SUCCEEDED(cat->EnumTokens(nullptr, nullptr, &tokens))) {
                ISpObjectToken* tok = nullptr;
                while (tokens->Next(1, &tok, nullptr) == S_OK) {
                    LPWSTR desc = nullptr;
                    bool match = false;
                    if (SUCCEEDED(tok->GetStringValue(nullptr, &desc))) {
                        match = Narrow(desc).find(want) != std::string::npos;
                        CoTaskMemFree(desc);
                    }
                    if (match) { voice->SetVoice(tok); tok->Release(); break; }
                    tok->Release();
                }
            }
            if (tokens) tokens->Release();
            if (cat) cat->Release();
        }
        ULONGLONG interest = SPFEI(SPEI_VISEME) | SPFEI(SPEI_WORD_BOUNDARY) | SPFEI(SPEI_END_INPUT_STREAM);
        voice->SetInterest(interest, interest);
        voice->SetNotifyWin32Event();
        voiceEvent = voice->GetNotifyEventHandle();
    }
    bool replying = false;  // a full reply (not a backchannel) is in progress
    for (;;) {
        HANDLE handles[2] = {wake, voiceEvent};
        WaitForMultipleObjects(voiceEvent ? 2 : 1, handles, FALSE, 30);
        std::deque<Cmd> todo;
        {
            std::lock_guard<std::mutex> g(lock);
            if (quit) break;
            todo.swap(cmds);
        }
        for (auto& c : todo) {
            if (!voice) { if (c.kind == 0) std::wcout << L"[say] " << c.text << std::endl; continue; }
            if (c.kind == 0) {
                voice->SetVolume(100);
                voice->Speak(c.text.c_str(), SPF_ASYNC | SPF_PURGEBEFORESPEAK | SPF_IS_NOT_XML, nullptr);
                replying = true;
            } else if (c.kind == 1) {
                if (voice->WaitUntilDone(0) == S_FALSE) continue;  // never talk over itself
                voice->SetVolume(55);
                voice->Speak(c.text.c_str(), SPF_ASYNC | SPF_IS_NOT_XML, nullptr);
            } else {
                voice->Speak(nullptr, SPF_PURGEBEFORESPEAK, nullptr);
                replying = false;
                mouth = 0.0f;
            }
        }
        if (!voice) { speaking = false; continue; }
        if (!todo.empty() && todo.back().kind == 0) replying = true;
        SPEVENT evt;
        ULONG fetched = 0;
        while (SUCCEEDED(voice->GetEvents(1, &evt, &fetched)) && fetched == 1) {
            if (evt.eEventId == SPEI_VISEME) mouth = VisemeOpenness((int)LOWORD(evt.lParam));
            if (evt.eEventId == SPEI_WORD_BOUNDARY && replying) spokenChars = (size_t)evt.lParam + (size_t)evt.wParam;
            if (evt.eEventId == SPEI_END_INPUT_STREAM) mouth = 0.0f;
            FreeEvent(evt);
            fetched = 0;
        }
        bool busy = voice->WaitUntilDone(0) == S_FALSE;  // S_OK once the queue is empty
        if (!busy && replying) { replying = false; std::lock_guard<std::mutex> g(lock); spokenChars = current.size(); }
        speaking = replying;
        if (!busy) mouth = 0.0f;
    }
    if (voice) { voice->Speak(nullptr, SPF_PURGEBEFORESPEAK, nullptr); voice->Release(); }
    CoUninitialize();
}
#else
inline LiveVoice::LiveVoice() {}
inline LiveVoice::~LiveVoice() {}
inline void LiveVoice::Say(const std::string& text) {
    std::cout << "[say] " << text << std::endl;
    current = text;
}
inline void LiveVoice::Backchannel(const std::string& text) { std::cout << "[" << text << "]" << std::endl; }
inline void LiveVoice::Stop() {}
inline std::string LiveVoice::SpokenSoFar() { return current; }
#endif

// ---- FaceWindow: an animated face that listens, thinks and talks ----

enum class FaceMood { Idle, Listening, Thinking, Speaking };

// Where the eyes, mouth and chin sit on the photo, as fractions of its width
// and height. Read from face.ini next to the photo; defaults suit a centered,
// front-on headshot.
struct FaceLandmarks {
    double eyeLx = 0.40, eyeLy = 0.40, eyeLrx = 0.05, eyeLry = 0.018;
    double eyeRx = 0.60, eyeRy = 0.40, eyeRrx = 0.05, eyeRry = 0.018;
    double mouthX = 0.50, mouthY = 0.62, mouthHalfWidth = 0.08;
    double chinY = 0.74, jawHalfWidth = 0.18, jawDrop = 0.025;

    void Load(const std::string& iniPath) {
        std::ifstream f(iniPath.c_str());
        std::string line;
        std::map<std::string, double*> keys = {
            {"eye_left_x", &eyeLx}, {"eye_left_y", &eyeLy}, {"eye_left_rx", &eyeLrx}, {"eye_left_ry", &eyeLry},
            {"eye_right_x", &eyeRx}, {"eye_right_y", &eyeRy}, {"eye_right_rx", &eyeRrx}, {"eye_right_ry", &eyeRry},
            {"mouth_x", &mouthX}, {"mouth_y", &mouthY}, {"mouth_half_width", &mouthHalfWidth},
            {"chin_y", &chinY}, {"jaw_half_width", &jawHalfWidth}, {"jaw_drop", &jawDrop}};
        while (std::getline(f, line)) {
            size_t eq = line.find('=');
            if (eq == std::string::npos || line[0] == '#' || line[0] == ';') continue;
            std::string k = line.substr(0, eq);
            k.erase(k.find_last_not_of(" \t") + 1);
            auto it = keys.find(k);
            if (it != keys.end()) *it->second = atof(line.c_str() + eq + 1);
        }
    }
};

class FaceWindow {
public:
    FaceWindow() {}
    ~FaceWindow() { Close(); }
    bool Open(const std::string& title, const std::string& imagePath, const FaceLandmarks& marks);
    void Close();
    void SetMood(FaceMood m) { mood = (int)m; }
    void SetMouth(float open) { mouthTarget = open; }
    void Nod() { nodStart = NowMs(); }
    void SetCaption(const std::string& text) { std::lock_guard<std::mutex> g(captionLock); caption = text; }
    bool IsOpen() const { return open; }

private:
    std::atomic<int> mood{0};
    std::atomic<float> mouthTarget{0.0f};
    std::atomic<long long> nodStart{-100000};
    std::atomic<bool> open{false};
    std::mutex captionLock;
    std::string caption;
    static long long NowMs() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
#ifdef _WIN32
    std::thread ui;
    HWND hwnd = nullptr;
    HBITMAP photo = nullptr;
    int photoW = 0, photoH = 0;
    FaceLandmarks lm;
    float mouthNow = 0.0f;
    long long nextBlink = 0, blinkStart = -100000;
    std::wstring wtitle;
    void Paint(HDC dc, int w, int h);
    static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM wp, LPARAM lp);
    static HBITMAP LoadPicture(const std::string& path, int& w, int& h);
#endif
};

#ifdef _WIN32
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "user32.lib")

inline HBITMAP FaceWindow::LoadPicture(const std::string& path, int& w, int& h) {
    std::ifstream f(path.c_str(), std::ios::binary);
    if (!f) return nullptr;
    std::string data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, data.size());
    if (!mem) return nullptr;
    memcpy(GlobalLock(mem), data.data(), data.size());
    GlobalUnlock(mem);
    IStream* stream = nullptr;
    IPicture* pic = nullptr;
    HBITMAP copy = nullptr;
    if (SUCCEEDED(CreateStreamOnHGlobal(mem, TRUE, &stream)) &&
        SUCCEEDED(OleLoadPicture(stream, (LONG)data.size(), FALSE, IID_IPicture, (void**)&pic))) {
        OLE_HANDLE handle = 0;
        if (SUCCEEDED(pic->get_Handle(&handle))) {
            copy = (HBITMAP)CopyImage((HANDLE)(UINT_PTR)handle, IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION);
            BITMAP bm;
            if (copy && GetObject(copy, sizeof(bm), &bm)) { w = bm.bmWidth; h = bm.bmHeight; }
        }
        pic->Release();
    } else if (!stream) {
        GlobalFree(mem);
    }
    if (stream) stream->Release();
    return copy;
}

inline bool FaceWindow::Open(const std::string& title, const std::string& imagePath, const FaceLandmarks& marks) {
    if (open) return true;
    lm = marks;
    wtitle = Widen(title);
    std::atomic<int> ready{0};
    ui = std::thread([this, imagePath, &ready] {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        photo = LoadPicture(imagePath, photoW, photoH);
        WNDCLASSW wc = {};
        wc.lpfnWndProc = Proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"VoiceAgentFace";
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        RegisterClassW(&wc);
        int ww = 480, wh = photo && photoW ? (int)(480.0 * photoH / photoW) + 60 : 600;
        hwnd = CreateWindowExW(0, L"VoiceAgentFace", wtitle.c_str(), WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                               CW_USEDEFAULT, CW_USEDEFAULT, ww + 16, wh + 39, nullptr, nullptr, wc.hInstance, this);
        open = hwnd != nullptr;
        ready = 1;
        if (!hwnd) return;
        SetTimer(hwnd, 1, 33, nullptr);
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        open = false;
        if (photo) DeleteObject(photo);
        photo = nullptr;
        CoUninitialize();
    });
    while (!ready) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return open;
}

inline void FaceWindow::Close() {
    if (hwnd) PostMessageW(hwnd, WM_CLOSE, 0, 0);
    if (ui.joinable()) ui.join();
    hwnd = nullptr;
}

inline LRESULT CALLBACK FaceWindow::Proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    FaceWindow* self = (FaceWindow*)GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (m) {
    case WM_NCCREATE:
        SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)lp)->lpCreateParams);
        break;
    case WM_TIMER:
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc;
        GetClientRect(h, &rc);
        HDC buf = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
        HGDIOBJ old = SelectObject(buf, bmp);
        if (self) self->Paint(buf, rc.right, rc.bottom);
        BitBlt(dc, 0, 0, rc.right, rc.bottom, buf, 0, 0, SRCCOPY);
        SelectObject(buf, old);
        DeleteObject(bmp);
        DeleteDC(buf);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

inline void FaceWindow::Paint(HDC dc, int w, int h) {
    long long now = NowMs();
    RECT all = {0, 0, w, h};
    HBRUSH bg = CreateSolidBrush(RGB(232, 232, 236));
    FillRect(dc, &all, bg);
    DeleteObject(bg);

    // Motion: breathing, a nod when acknowledging, a slight lean while listening,
    // a small upward glance while thinking.
    double t = now / 1000.0;
    double breathe = std::sin(t * 2.0 * 3.14159 / 4.2) * 2.0;
    double nodT = (now - nodStart) / 450.0;
    double nod = (nodT >= 0 && nodT < 1) ? std::sin(nodT * 3.14159) * 9.0 : 0.0;
    int m = mood;
    double lean = m == (int)FaceMood::Listening ? 4.0 : 0.0;
    double think = m == (int)FaceMood::Thinking ? -4.0 + std::sin(t * 3.0) * 1.5 : 0.0;
    mouthNow += (mouthTarget - mouthNow) * 0.45f;
    if (m != (int)FaceMood::Speaking && mouthTarget < 0.01f) mouthNow *= 0.6f;

    if (now >= nextBlink) { blinkStart = now; nextBlink = now + 2500 + (rand() % 3500); }
    double bt = (now - blinkStart) / 150.0;
    double lid = (bt >= 0 && bt < 2) ? (bt < 1 ? bt : 2 - bt) : 0.0;  // 0 open .. 1 closed

    int faceH = h - 60;
    if (photo && photoW > 0) {
        double scale = (std::min)((double)w / photoW, (double)faceH / photoH);
        int dw = (int)(photoW * scale), dh = (int)(photoH * scale);
        int ox = (w - dw) / 2 + (int)lean, oy = (faceH - dh) / 2 + (int)(breathe + nod + think);
        HDC src = CreateCompatibleDC(dc);
        HGDIOBJ old = SelectObject(src, photo);
        SetStretchBltMode(dc, HALFTONE);
        StretchBlt(dc, ox, oy, dw, dh, src, 0, 0, photoW, photoH, SRCCOPY);

        // Lip sync: drop the jaw and show the inside of the mouth.
        int drop = (int)(lm.jawDrop * photoH * mouthNow);
        if (drop > 0) {
            int jx0 = (int)((lm.mouthX - lm.jawHalfWidth) * photoW), jx1 = (int)((lm.mouthX + lm.jawHalfWidth) * photoW);
            int my = (int)(lm.mouthY * photoH), cy = (int)(lm.chinY * photoH);
            int feather = (int)(0.06 * photoH);
            HRGN clip = CreateEllipticRgn(ox + (int)(jx0 * scale), oy + (int)((my - (cy - my) * 0.4) * scale),
                                          ox + (int)(jx1 * scale), oy + (int)((cy + feather) * scale));
            SelectClipRgn(dc, clip);
            // Lips and chin move down together; the cheeks above the mouth stretch to
            // fill the gap, and the strip below the chin squeezes to meet the neck.
            int gap = (std::max)(drop, (int)(0.012 * photoH));
            StretchBlt(dc, ox + (int)(jx0 * scale), oy + (int)((my - gap) * scale), (int)((jx1 - jx0) * scale), (int)((gap + drop) * scale),
                       src, jx0, my - gap, jx1 - jx0, gap, SRCCOPY);
            StretchBlt(dc, ox + (int)(jx0 * scale), oy + (int)((my + drop) * scale), (int)((jx1 - jx0) * scale), (int)((cy - my) * scale),
                       src, jx0, my, jx1 - jx0, cy - my, SRCCOPY);
            StretchBlt(dc, ox + (int)(jx0 * scale), oy + (int)((cy + drop) * scale), (int)((jx1 - jx0) * scale), (int)((feather - drop) * scale),
                       src, jx0, cy, jx1 - jx0, feather, SRCCOPY);
            SelectClipRgn(dc, nullptr);
            DeleteObject(clip);

            // The open mouth: flat along the upper lip, rounded down to the lower lip.
            double hw = lm.mouthHalfWidth * (0.78 - 0.12 * mouthNow);
            double mx0 = (lm.mouthX - hw) * photoW, mx1 = (lm.mouthX + hw) * photoW;
            POINT pts[42];
            for (int i = 0; i <= 20; ++i) {
                double t = i / 20.0, x = mx0 + (mx1 - mx0) * t, bulge = std::sin(t * 3.14159);
                pts[i].x = ox + (int)(x * scale);
                pts[i].y = oy + (int)((my - drop * 0.12 * bulge) * scale);
                pts[41 - i].x = pts[i].x;
                pts[41 - i].y = oy + (int)((my + drop * 1.05 * std::pow(bulge, 0.8)) * scale);
            }
            HBRUSH inside = CreateSolidBrush(RGB(52, 20, 22));
            HGDIOBJ ob = SelectObject(dc, inside);
            HGDIOBJ op = SelectObject(dc, GetStockObject(NULL_PEN));
            Polygon(dc, pts, 42);
            if (mouthNow > 0.45f) {  // upper teeth on open vowels
                POINT tp[26];
                for (int i = 0; i < 13; ++i) {
                    double t = (i + 4) / 20.0, x = mx0 + (mx1 - mx0) * t, bulge = std::sin(t * 3.14159);
                    tp[i].x = ox + (int)(x * scale);
                    tp[i].y = oy + (int)((my - drop * 0.12 * bulge) * scale);
                    tp[25 - i].x = tp[i].x;
                    tp[25 - i].y = oy + (int)((my + drop * 0.28 * bulge) * scale);
                }
                HBRUSH teeth = CreateSolidBrush(RGB(222, 216, 205));
                SelectObject(dc, teeth);
                Polygon(dc, tp, 26);
                SelectObject(dc, inside);
                DeleteObject(teeth);
            }
            SelectObject(dc, op);
            SelectObject(dc, ob);
            DeleteObject(inside);
        }

        // Blinks: the skin just above each eye slides down over it.
        if (lid > 0.02) {
            struct Eye { double x, y, rx, ry; } eyes[2] = {
                {lm.eyeLx, lm.eyeLy, lm.eyeLrx, lm.eyeLry}, {lm.eyeRx, lm.eyeRy, lm.eyeRrx, lm.eyeRry}};
            for (auto& e : eyes) {
                int sx0 = (int)((e.x - e.rx) * photoW), sx1 = (int)((e.x + e.rx) * photoW);
                int sy0 = (int)((e.y - e.ry * 1.15) * photoH), sy1 = (int)((e.y + e.ry * 1.15) * photoH);
                int k = (std::max)(4, (int)((sy1 - sy0) * 0.3));
                int ex0 = ox + (int)(sx0 * scale), ex1 = ox + (int)(sx1 * scale);
                int ey0 = oy + (int)(sy0 * scale), ey1 = oy + (int)(sy1 * scale);
                int bottom = ey0 + (int)((ey1 - ey0) * lid);
                HRGN eyeRgn = CreateEllipticRgn(ex0, ey0, ex1, ey1);
                SelectClipRgn(dc, eyeRgn);
                if (bottom > ey0) StretchBlt(dc, ex0, ey0, ex1 - ex0, bottom - ey0, src, sx0, sy0 - k, sx1 - sx0, k, SRCCOPY);
                HPEN lash = CreatePen(PS_SOLID, 2, RGB(25, 15, 12));
                HGDIOBJ op = SelectObject(dc, lash);
                MoveToEx(dc, ex0, bottom, nullptr);
                LineTo(dc, ex1, bottom);
                SelectObject(dc, op);
                DeleteObject(lash);
                SelectClipRgn(dc, nullptr);
                DeleteObject(eyeRgn);
            }
        }
        SelectObject(src, old);
        DeleteDC(src);
    } else {
        // No photo: a simple drawn face with the same behavior.
        int cx = w / 2 + (int)lean, cy = faceH / 2 + (int)(breathe + nod + think), r = (std::min)(w, faceH) / 3;
        HBRUSH skin = CreateSolidBrush(RGB(141, 85, 60));
        HGDIOBJ ob = SelectObject(dc, skin);
        Ellipse(dc, cx - r, cy - (int)(r * 1.2), cx + r, cy + (int)(r * 1.2));
        HBRUSH white = CreateSolidBrush(RGB(245, 245, 240));
        HBRUSH dark = CreateSolidBrush(RGB(30, 20, 18));
        for (int side = -1; side <= 1; side += 2) {
            int ex = cx + side * r * 2 / 5, ey = cy - r / 4, er = r / 7;
            int open = (int)(er * (1.0 - lid));
            SelectObject(dc, white);
            Ellipse(dc, ex - er, ey - open, ex + er, ey + open + 1);
            SelectObject(dc, dark);
            if (open > 2) Ellipse(dc, ex - er / 2, ey - er / 2 + (m == (int)FaceMood::Thinking ? -er / 3 : 0), ex + er / 2, ey + er / 2 + (m == (int)FaceMood::Thinking ? -er / 3 : 0));
        }
        int mw = r / 2, mh = 2 + (int)(r / 3 * mouthNow);
        SelectObject(dc, dark);
        Ellipse(dc, cx - mw, cy + r / 2 - mh / 2, cx + mw, cy + r / 2 + mh / 2 + 2);
        SelectObject(dc, ob);
        DeleteObject(skin);
        DeleteObject(white);
        DeleteObject(dark);
    }

    // Status and caption under the face.
    const wchar_t* status = m == (int)FaceMood::Listening ? L"Listening" : m == (int)FaceMood::Thinking ? L"Thinking"
                          : m == (int)FaceMood::Speaking ? L"Speaking" : L"Say something";
    COLORREF dot = m == (int)FaceMood::Listening ? RGB(46, 160, 90) : m == (int)FaceMood::Thinking ? RGB(230, 160, 40)
                 : m == (int)FaceMood::Speaking ? RGB(70, 120, 230) : RGB(150, 150, 150);
    HBRUSH db = CreateSolidBrush(dot);
    HGDIOBJ ob = SelectObject(dc, db);
    HGDIOBJ op = SelectObject(dc, GetStockObject(NULL_PEN));
    Ellipse(dc, 14, h - 44, 26, h - 32);
    SelectObject(dc, op);
    SelectObject(dc, ob);
    DeleteObject(db);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(40, 40, 48));
    TextOutW(dc, 34, h - 46, status, (int)wcslen(status));
    std::wstring cap;
    { std::lock_guard<std::mutex> g(captionLock); cap = Widen(caption); }
    RECT capRect = {14, h - 28, w - 14, h - 4};
    DrawTextW(dc, cap.c_str(), (int)cap.size(), &capRect, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
}
#else
inline bool FaceWindow::Open(const std::string&, const std::string&, const FaceLandmarks&) { return false; }
inline void FaceWindow::Close() {}
#endif

// ---- LiveConversation: puts it all together ----

class LiveConversation {
public:
    LiveConversation(const std::string& name, AgentConsole::Responder responder)
        : name(name), responder(responder), ai(PersonaPrompt(name)) {}

    static std::string PersonaPrompt(const std::string& name) {
        return "You are " + name + ", an AI talking with someone face to face on a live voice call. "
               "Talk like a warm, quick, curious person in conversation: short turns of one to three sentences, "
               "contractions, plain words. React to what they just said before you answer, and ask a natural "
               "follow-up when it fits. Match their energy, and use light humor when the moment allows. Everything "
               "you write is spoken aloud, so never use lists, markdown, emojis or stage directions. If a line of "
               "yours ends with [cut off], they interrupted you: don't repeat it, just follow where they went. "
               "You are an AI, and you say so plainly if asked.";
    }

    // Runs until Enter is pressed or the person says goodbye.
    int Run();

private:
    std::string name;
    AgentConsole::Responder responder;
    AIServiceAgent ai;
    LiveVoice voice;
    FaceWindow face;
    AudioIO audio;
    TurnTaker turns;
    std::mutex lock;
    std::condition_variable cv;
    std::deque<TurnTaker::Event> events;
    std::atomic<int> generation{0};
    std::atomic<bool> done{false};
    std::string carryOver;  // words from a turn the person kept talking through
    std::mutex thinkLock;   // one answer at a time

    std::string Think(const std::string& heard);
    void HandleTurn(std::vector<int16_t> pcm, int gen);
};

inline std::string LiveConversation::Think(const std::string& heard) {
    std::lock_guard<std::mutex> g(thinkLock);
    if (responder) {
        std::string own = responder(heard);
        if (!own.empty()) return own;
    }
    if (!ai.Configured()) return "I heard you say: " + heard + ". Set CALLVARS_AI_KEY and I can really talk.";
    std::string r = ai.Ask(heard);
    if (r.compare(0, 10, "[ai error]") == 0) return "Sorry, my connection hiccupped. Could you say that again?";
    return r;
}

inline void LiveConversation::HandleTurn(std::vector<int16_t> pcm, int gen) {
    face.SetMood(FaceMood::Thinking);
    std::string heard = TranscribeUtterance(pcm);
    if (gen != generation) { std::lock_guard<std::mutex> g(lock); carryOver += (carryOver.empty() ? "" : " ") + heard; return; }
    {
        std::lock_guard<std::mutex> g(lock);
        if (!carryOver.empty()) { heard = carryOver + " " + heard; carryOver.clear(); }
    }
    if (heard.empty()) { face.SetMood(FaceMood::Idle); return; }
    std::cout << "You: " << heard << std::endl;
    face.SetCaption("You: " + heard);

    std::string lower = heard;
    for (auto& c : lower) c = (char)tolower((unsigned char)c);
    bool bye = lower.find("goodbye") != std::string::npos || lower == "bye" || lower == "bye." ||
               lower.find("talk to you later") != std::string::npos;

    // If the answer takes a moment, fill the silence like a person would.
    std::atomic<bool> answered{false};
    std::thread filler([&] {
        for (int i = 0; i < 24 && !answered; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        static const char* fills[] = {"Hmm,", "Let me think.", "Mm, okay,", "Good question."};
        if (!answered && gen == generation && !turns.UserTalking()) voice.Backchannel(fills[rand() % 4]);
    });
    std::string reply = Think(heard);
    answered = true;
    filler.join();

    if (gen != generation) {  // they started talking again; let the reply go
        std::lock_guard<std::mutex> g(lock);
        carryOver = heard;
        return;
    }
    std::cout << name << ": " << reply << std::endl;
    face.SetCaption(reply);
    face.SetMood(FaceMood::Speaking);
    voice.Say(reply);
    if (bye) {
        for (int i = 0; i < 200 && voice.Speaking(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        done = true;
        cv.notify_all();
    }
}

inline int LiveConversation::Run() {
    std::string facePath = Env("VOICE_AGENT_FACE", "");
    if (facePath.empty()) {
        const char* tries[] = {"VoiceAgent/face.jpg", "face.jpg", "VoiceAgent/face.bmp", "face.bmp"};
        for (const char* p : tries) { std::ifstream f(p); if (f) { facePath = p; break; } }
    }
    FaceLandmarks marks;
    if (!facePath.empty()) {
        std::string ini = facePath.substr(0, facePath.find_last_of("/\\") + 1) + "face.ini";
        if (facePath.find_last_of("/\\") == std::string::npos) ini = "face.ini";
        marks.Load(ini);
    }
    face.Open(name, facePath, marks);

    bool micOk = audio.Start([this](const int16_t* s, size_t n) {
        TurnTaker::Event e;
        {
            std::lock_guard<std::mutex> g(lock);
            e = turns.Feed(s, n, voice.Speaking());
            if (e != TurnTaker::kNone) events.push_back(e);
        }
        if (e != TurnTaker::kNone) cv.notify_all();
    });
    if (!micOk) {
        std::cout << "No microphone found, so live conversation can't start." << std::endl;
        face.Close();
        return 1;
    }
    std::cout << "\nLive conversation with " << name << ". Just talk; interrupt any time. "
                 "Press Enter to end." << std::endl;
    std::string hello = "Hey, I'm " + name + ". What's on your mind?";
    face.SetCaption(hello);
    face.SetMood(FaceMood::Speaking);
    voice.Say(hello);

    std::thread enter([this] { std::string l; std::getline(std::cin, l); done = true; cv.notify_all(); });
    enter.detach();

    std::vector<std::thread> workers;
    bool wasSpeaking = true;
    while (!done) {
        TurnTaker::Event e = TurnTaker::kNone;
        std::vector<int16_t> pcm;
        {
            std::unique_lock<std::mutex> g(lock);
            cv.wait_for(g, std::chrono::milliseconds(40), [this] { return done || !events.empty(); });
            if (!events.empty()) {
                e = events.front();
                events.pop_front();
                if (e == TurnTaker::kUserFinished) pcm = turns.TakeUtterance();
            }
        }
        face.SetMouth(voice.MouthOpen());
        bool speakingNow = voice.Speaking();
        if (wasSpeaking && !speakingNow && !turns.UserTalking()) face.SetMood(FaceMood::Idle);
        wasSpeaking = speakingNow;
        switch (e) {
        case TurnTaker::kUserStarted:
            ++generation;  // anything still being thought about is now stale
            face.SetMood(FaceMood::Listening);
            break;
        case TurnTaker::kBargeIn: {
            ++generation;
            std::string heardPart = voice.SpokenSoFar();
            voice.Stop();
            ai.MarkLastReplyCut(heardPart);
            face.SetMood(FaceMood::Listening);
            face.Nod();
            break;
        }
        case TurnTaker::kBackchannel: {
            static const char* bc[] = {"mm-hm", "yeah", "right", "mhm", "okay", "oh"};
            voice.Backchannel(bc[rand() % 6]);
            face.Nod();
            break;
        }
        case TurnTaker::kUserFinished: {
            int gen = generation;
            face.Nod();
            workers.emplace_back([this, pcm, gen] { HandleTurn(pcm, gen); });
            break;
        }
        default:
            break;
        }
    }
    audio.Stop();
    voice.Stop();
    for (auto& w : workers) if (w.joinable()) w.join();
    face.Close();
    std::cout << "Conversation ended." << std::endl;
    return 0;
}


// ===== AgentConsole.inl =====

inline AgentConsole::AgentConsole(const std::string& name)
    : link(name),
      ai("You are " + name + ", an AI agent talking with other agents and a person. "
         "Keep replies short and conversational; they may be spoken aloud."),
      speakIncoming(true), autoReply(false), voiceLine(false) {
    link.OnMessage([this](const AgentMessage& m) { HandleIncoming(m); });
}

inline std::string AgentConsole::Respond(const std::string& text) {
    std::lock_guard<std::mutex> g(respondLock);
    if (responder) {
        std::string own = responder(text);
        if (!own.empty()) return own;
    }
    if (ai.Configured()) return ai.Ask(text);
    return "Set CALLVARS_AI_KEY so I can answer that.";
}

inline void AgentConsole::Reply(const std::string& text) {
    std::cout << "[" << link.Name() << "] " << text << std::endl;
    if (speakIncoming) speech.Say(text);
    link.SendText(text);
}

inline void AgentConsole::HandleIncoming(const AgentMessage& msg) {
    if (msg.type == AgentMessageType::Audio) {
        if (!voiceLine) return;
        std::vector<int16_t> pcm(msg.payload.size() / 2);
        for (size_t i = 0; i < pcm.size(); ++i)
            pcm[i] = (int16_t)(msg.payload[i * 2] | (msg.payload[i * 2 + 1] << 8));
        audio.Play(pcm.data(), pcm.size());
        return;
    }
    if (msg.type != AgentMessageType::Text) return;

    std::string text = msg.Text();
    std::cout << "[" << msg.from << "] " << text << std::endl;
    if (speakIncoming) speech.Say(msg.from + " says: " + text);

    // Answer only messages addressed to this agent ("@Name ...") so two
    // auto-replying agents never loop forever.
    std::string tag = "@" + link.Name();
    if (autoReply && text.compare(0, tag.size(), tag) == 0) {
        std::string question = text.substr(tag.size());
        size_t start = question.find_first_not_of(" ,:");
        question = start == std::string::npos ? "" : question.substr(start);
        Reply("@" + msg.from + " " + Respond(question));
    }
}

inline void AgentConsole::ToggleVoiceLine() {
    if (voiceLine) {
        voiceLine = false;
        audio.Stop();
        return;
    }
    bool started = audio.Start([this](const int16_t* s, size_t n) {
        if (voiceLine) link.SendAudio(s, n);
    });
    voiceLine = started;
}

inline void AgentConsole::PrintHelp() {
    std::cout <<
        "  <text>            send a chat message to every connected agent\n"
        "  @Name <text>      address one agent (it answers when /auto is on)\n"
        "  /ai <text>        ask the AI service; the answer is spoken and shared\n"
        "  /talk             speak one phrase; it's sent as a message\n"
        "  /ask              speak a question; you hear this agent's answer\n"
        "  /voice            start or stop the live two-way voice line\n"
        "  /live             face-to-face conversation: talk, interrupt, it listens and answers\n"
        "  /auto on|off      answer messages addressed to this agent\n"
        "  /speak on|off     read incoming messages out loud\n"
        "  /connect host:port  join another agent\n"
        "  /peers            how many agents are connected\n"
        "  /quit" << std::endl;
}

inline void AgentConsole::RunConsole() {
    std::cout << "Agent '" << link.Name() << "' ready. AI service: "
              << (ai.Configured() ? "on" : "off (set CALLVARS_AI_KEY)")
              << ". Type /help." << std::endl;
    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        if (line == "/quit" || line == "/exit") break;
        else if (line == "/help") PrintHelp();
        else if (line == "/peers") std::cout << link.PeerCount() << " agent(s) connected" << std::endl;
        else if (line == "/voice") ToggleVoiceLine();
        else if (line == "/live") {
            if (voiceLine) ToggleVoiceLine();
            LiveConversation live(link.Name(), responder);
            live.Run();
        }
        else if (line == "/auto on" || line == "/auto off") {
            autoReply = (line == "/auto on");
            std::cout << "Auto-reply " << (autoReply ? "on" : "off") << std::endl;
        } else if (line == "/speak on" || line == "/speak off") {
            speakIncoming = (line == "/speak on");
            std::cout << "Speaking " << (speakIncoming ? "on" : "off") << std::endl;
        } else if (line.compare(0, 9, "/connect ") == 0) {
            std::string target = line.substr(9);
            size_t colon = target.rfind(':');
            if (colon == std::string::npos) { std::cout << "Use /connect host:port" << std::endl; continue; }
            bool ok = link.Connect(target.substr(0, colon), (uint16_t)atoi(target.c_str() + colon + 1));
            std::cout << (ok ? "Connected to " : "Could not reach ") << target << std::endl;
        } else if (line.compare(0, 4, "/ai ") == 0) {
            Reply(Respond(line.substr(4)));
        } else if (line == "/talk") {
            std::string heard = speech.ListenOnce();
            if (heard.empty()) { std::cout << "Didn't catch that." << std::endl; continue; }
            std::cout << "[you said] " << heard << std::endl;
            link.SendText(heard);
        } else if (line == "/ask") {
            std::string heard = speech.ListenOnce();
            if (heard.empty()) { std::cout << "Didn't catch that." << std::endl; continue; }
            std::cout << "[you asked] " << heard << std::endl;
            std::string answer = Respond(heard);
            std::cout << "[" << link.Name() << "] " << answer << std::endl;
            speech.Say(answer);
        } else if (line[0] == '/') {
            std::cout << "Unknown command. Type /help." << std::endl;
        } else {
            link.SendText(line);
        }
    }
    if (voiceLine) ToggleVoiceLine();
    link.Shutdown();
}

// ===== Entry.inl =====
// ---- Self-test and command-line entry ----------------------------------

namespace selftest_detail {
inline int& Failures() { static int f = 0; return f; }
inline void Check(bool ok, const std::string& what) {
    std::cout << (ok ? "  PASS  " : "  FAIL  ") << what << std::endl;
    if (!ok) ++Failures();
}
}

// Headless check of agent chat, the audio channel and AI reply parsing.
// Needs no mic, speaker or API key, so it runs in CI. Returns 0 on pass.
inline int RunSelfTest() {
    using selftest_detail::Check;
    std::cout << "\n--- Voice agent self-test ---" << std::endl;
    selftest_detail::Failures() = 0;

    Check(AIServiceAgent::JsonEscape("say \"hi\"\n") == "say \\\"hi\\\"\\n", "JSON escape");
    Check(AIServiceAgent::ExtractReply(
              "{\"choices\":[{\"index\":0,\"message\":{\"role\":\"assistant\",\"content\":\"Hi \\\"Beta\\\" \\u00e9\"}}]}")
              == "Hi \"Beta\" \xC3\xA9", "parse AI reply");
    Check(AIServiceAgent::ExtractReply("{\"error\":{\"message\":\"bad key\"}}").compare(0, 10, "[ai error]") == 0,
          "report AI error");

    std::mutex m;
    std::condition_variable cv;
    std::string textAtA, helloAtA;
    std::vector<uint8_t> audioAtB;

    AgentLink a("Alpha"), b("Beta");
    a.OnMessage([&](const AgentMessage& msg) {
        std::lock_guard<std::mutex> g(m);
        if (msg.type == AgentMessageType::Hello) helloAtA = msg.from;
        if (msg.type == AgentMessageType::Text) textAtA = msg.Text();
        cv.notify_all();
    });
    b.OnMessage([&](const AgentMessage& msg) {
        std::lock_guard<std::mutex> g(m);
        if (msg.type == AgentMessageType::Audio) audioAtB = msg.payload;
        cv.notify_all();
    });

    uint16_t port = 0;
    for (uint16_t p = 47123; p < 47143 && !port; ++p) if (a.Listen(p)) port = p;
    Check(port != 0, "agent listens");
    Check(port != 0 && b.Connect("127.0.0.1", port), "second agent connects");

    auto waitFor = [&](std::function<bool()> done) {
        std::unique_lock<std::mutex> g(m);
        return cv.wait_for(g, std::chrono::seconds(5), done);
    };
    Check(waitFor([&] { return helloAtA == "Beta"; }), "agents exchange names");

    b.SendText("@Alpha hello");
    Check(waitFor([&] { return textAtA == "@Alpha hello"; }), "text message delivered");

    std::vector<int16_t> tone(AudioIO::kFrameSamples);
    for (size_t i = 0; i < tone.size(); ++i) tone[i] = (int16_t)((i % 40) * 800 - 16000);
    for (int i = 0; i < 50 && a.PeerCount() == 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    a.SendAudio(tone.data(), tone.size());
    bool same = waitFor([&] { return audioAtB.size() == tone.size() * 2; });
    for (size_t i = 0; same && i < tone.size(); ++i)
        same = (int16_t)(audioAtB[i * 2] | (audioAtB[i * 2 + 1] << 8)) == tone[i];
    Check(same, "audio frame delivered intact");

    b.Shutdown();
    a.Shutdown();

    // Turn-taking on synthetic audio: room noise, speech with a short breath,
    // then a pause that ends the turn.
    {
        auto frames = [](double amp, int ms, unsigned seed) {
            std::vector<int16_t> v((size_t)AudioIO::kSampleRate * ms / 1000);
            for (size_t i = 0; i < v.size(); ++i) {
                seed = seed * 1103515245u + 12345u;
                double noise = ((int)((seed >> 16) & 0x7fff) - 16384) / 16384.0 * 60.0;
                v[i] = (int16_t)(amp * std::sin(i * 2 * 3.14159 * 180 / AudioIO::kSampleRate) + noise);
            }
            return v;
        };
        auto run = [&](TurnTaker& tt, const std::vector<int16_t>& pcm, bool agentSpeaking, std::vector<int>& seen) {
            for (size_t i = 0; i + AudioIO::kFrameSamples <= pcm.size(); i += AudioIO::kFrameSamples) {
                int e = tt.Feed(&pcm[i], AudioIO::kFrameSamples, agentSpeaking);
                if (e != TurnTaker::kNone) seen.push_back(e);
            }
        };
        TurnTaker tt;
        std::vector<int> seen;
        run(tt, frames(0, 1000, 1), false, seen);
        run(tt, frames(6000, 2000, 2), false, seen);
        run(tt, frames(0, 300, 3), false, seen);
        run(tt, frames(6000, 900, 4), false, seen);
        run(tt, frames(0, 900, 5), false, seen);
        std::vector<int> want = {TurnTaker::kUserStarted, TurnTaker::kBackchannel, TurnTaker::kUserFinished};
        Check(seen == want, "hears a turn, says mm-hm at the pause, answers at the end");
        std::vector<int16_t> utt = tt.TakeUtterance();
        Check(utt.size() > (size_t)AudioIO::kSampleRate * 3, "keeps the whole utterance");

        TurnTaker quiet;
        seen.clear();
        run(quiet, frames(0, 800, 6), false, seen);
        run(quiet, frames(6000, 140, 7), false, seen);
        run(quiet, frames(0, 900, 8), false, seen);
        Check(seen.size() == 1 && seen[0] == TurnTaker::kUserStarted, "ignores a cough");

        TurnTaker barge;
        seen.clear();
        run(barge, frames(0, 800, 9), false, seen);
        run(barge, frames(900, 1500, 10), true, seen);   // its own voice leaking into the mic
        Check(seen.empty(), "doesn't interrupt itself");
        run(barge, frames(9000, 400, 11), true, seen);   // the person talks over it
        Check(!seen.empty() && seen[0] == TurnTaker::kBargeIn, "stops when the person cuts in");
    }
    Check(VisemeOpenness(2) > 0.9f && VisemeOpenness(21) == 0.0f, "lip-sync shapes");
    Check(ExtractTranscript("{\"text\":\" Hello there. \"}") == "Hello there.", "parse speech-to-text reply");
    {
        AIServiceAgent agent("sys");
        agent.MarkLastReplyCut("ignored");  // nothing to mark yet; must not crash
    }

    bool pass = selftest_detail::Failures() == 0;
    std::cout << "Voice agent self-test: " << (pass ? "PASS" : "FAIL") << std::endl;
    return pass ? 0 : 1;
}

// Call first thing in main(). Returns -1 when no voice-agent flag was given,
// so the program carries on as before; otherwise returns the exit code.
//   --agent NAME [--listen PORT] [--connect HOST:PORT ...] [--live]
//   --agent-selftest
inline int Main(int argc, char** argv, AgentConsole::Responder responder = AgentConsole::Responder()) {
    if (argc < 2) return -1;
    std::string first = argv[1];
    if (first == "--agent-selftest") return RunSelfTest();
    if (first != "--agent") return -1;
    if (argc < 3) { std::cout << "Usage: --agent NAME [--listen PORT] [--connect HOST:PORT] [--live]" << std::endl; return 1; }

    AgentConsole agent(argv[2]);
    if (responder) agent.SetResponder(responder);
    bool live = false;
    for (int i = 3; i < argc; ++i) if (std::string(argv[i]) == "--live") live = true;
    for (int i = 3; i + 1 < argc; i += 2) {
        std::string flag = argv[i], value = argv[i + 1];
        if (flag == "--live") { --i; continue; }
        if (flag == "--listen") {
            int port = atoi(value.c_str());
            if (!agent.Listen((uint16_t)port)) { std::cout << "Could not listen on port " << port << std::endl; return 1; }
            std::cout << "Listening for agents on port " << port << std::endl;
        } else if (flag == "--connect") {
            size_t colon = value.rfind(':');
            if (colon == std::string::npos ||
                !agent.Connect(value.substr(0, colon), (uint16_t)atoi(value.c_str() + colon + 1))) {
                std::cout << "Could not connect to " << value << std::endl;
                return 1;
            }
        }
    }
    if (live) {
        LiveConversation conversation(argv[2], responder);
        return conversation.Run();
    }
    agent.RunConsole();
    return 0;
}

} // namespace voice_agent
#endif
#endif
