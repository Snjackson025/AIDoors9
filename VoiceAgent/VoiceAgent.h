#pragma once
// VoiceAgent: two-way audio, spoken responses, and chat with other agents and
// AI services, in one header. In exactly one .cpp file (usually the one with
// main), write:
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
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <iostream>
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

inline static WAVEFORMATEX PcmFormat() {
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

inline static void AppendUtf8(std::string& out, unsigned cp) {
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

    bool pass = selftest_detail::Failures() == 0;
    std::cout << "Voice agent self-test: " << (pass ? "PASS" : "FAIL") << std::endl;
    return pass ? 0 : 1;
}

// Call first thing in main(). Returns -1 when no voice-agent flag was given,
// so the program carries on as before; otherwise returns the exit code.
//   --agent NAME [--listen PORT] [--connect HOST:PORT ...]
//   --agent-selftest
inline int Main(int argc, char** argv, AgentConsole::Responder responder = AgentConsole::Responder()) {
    if (argc < 2) return -1;
    std::string first = argv[1];
    if (first == "--agent-selftest") return RunSelfTest();
    if (first != "--agent") return -1;
    if (argc < 3) { std::cout << "Usage: --agent NAME [--listen PORT] [--connect HOST:PORT]" << std::endl; return 1; }

    AgentConsole agent(argv[2]);
    if (responder) agent.SetResponder(responder);
    for (int i = 3; i + 1 < argc; i += 2) {
        std::string flag = argv[i], value = argv[i + 1];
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
    agent.RunConsole();
    return 0;
}

} // namespace voice_agent
#endif
#endif
