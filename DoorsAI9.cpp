// ============================================================
// AIDoors Hardened Core
// Work-Stealing | Cache-Line Optimized | Lock-free PSO | Real-time
// Nicholas Jackson Production Architecture
// ============================================================
// Fixes applied by Muse 2026-11-20 (approved by Saul):
//  - Added missing includes: <functional>, <future>, <iomanip>,
//    <cstdint>, and "Vector7D.h" (Vector7D + CACHE_LINE live there)
//  - Removed duplicate CACHE_LINE definition (Vector7D.h defines it)
//  - Worker loop unwraps std::optional<std::function<...>> from
//    pop()/steal() instead of assigning it to std::function
//  - Removed invalid Particle pad array (negative size); the struct
//    already spans exactly 4 cache lines without it
//  - bestFitness is an aligned double, not a struct: use it directly
//    instead of bestFitness.value
//  - AtomicStigmergyField::deposit uses a CAS loop: std::atomic<double>
//    has no fetch_add in C++17
//  - Door::bifurcate uses PSOEngine::swarmSize() (swarm is private)
//  - Global best now tracks the MINIMUM fitness (Rastrigin min = 0),
//    matching the personal-best minimization
//  - parallelFor completes its promise exactly once (finished counter)
//    instead of a racy counter check that could set it twice
//  - _USE_MATH_DEFINES for M_PI on MSVC; ThreadPool falls back to 1
//    thread if hardware_concurrency() returns 0; parallelFor returns
//    immediately for an empty range
//  - AIDoorsNexus declares the ThreadPool FIRST so it is destroyed
//    last: a Door's loop thread calls pool.parallelFor(), and the old
//    order destroyed the pool while Doors were still stepping, which
//    hung the program on quit after a few seconds of running
// ============================================================

#ifdef _MSC_VER
#define _USE_MATH_DEFINES
#endif

#define VOICE_AGENT_IMPLEMENTATION
#include "VoiceAgent/VoiceAgent.h"

#include <iostream>
#include <fstream>
#include <ctime>
#include <cctype>
#include <vector>
#include <string>
#include <map>
#include <memory>
#include <random>
#include <mutex>
#include <thread>
#include <atomic>
#include <chrono>
#include <algorithm>
#include <queue>
#include <condition_variable>
#include <array>
#include <cmath>
#include <sstream>
#include <optional>
#include <functional>
#include <future>
#include <iomanip>
#include <cstdint>
#include <immintrin.h>
#include "Vector7D.h"

// ============================================================
// CACHE-LINE OPTIMIZATION
// (CACHE_LINE is defined in Vector7D.h)
// NOTE: MSVC rejects alignas in a type alias ("using Aligned =
// alignas(...) T"), so alignment is applied directly on the
// member instead (see Particle::bestFitness below).
// ============================================================

// ============================================================
// WORK-STEALING QUEUE (Chase-Lev Deque)
// Based on Nhat Minh Lê et al. PPoPP 2013 [^29^][^36^]
// ============================================================

template<typename T>
class WorkStealingQueue {
    struct CircularArray {
        std::vector<std::optional<T>> buffer;
        size_t mask;

        CircularArray(size_t capacity) : buffer(capacity), mask(capacity - 1) {}

        size_t size() const { return buffer.size(); }

        std::optional<T>& operator[](size_t i) { return buffer[i & mask]; }
    };

    alignas(CACHE_LINE) std::atomic<size_t> top{0};
    alignas(CACHE_LINE) std::atomic<size_t> bottom{0};
    alignas(CACHE_LINE) std::atomic<CircularArray*> array{nullptr};

public:
    WorkStealingQueue(size_t initialCapacity = 1024) {
        array.store(new CircularArray(initialCapacity), std::memory_order_relaxed);
    }

    ~WorkStealingQueue() {
        delete array.load(std::memory_order_relaxed);
    }

    // Owner: push to bottom
    void push(T item) {
        size_t b = bottom.load(std::memory_order_relaxed);
        size_t t = top.load(std::memory_order_acquire);
        CircularArray* a = array.load(std::memory_order_relaxed);

        if(b - t > a->size() - 1) {
            // Resize needed
            CircularArray* newArray = new CircularArray(a->size() * 2);
            for(size_t i = t; i < b; ++i) {
                (*newArray)[i] = (*a)[i];
            }
            array.store(newArray, std::memory_order_release);
            delete a;
            a = newArray;
        }

        (*a)[b] = item;
        std::atomic_thread_fence(std::memory_order_release);
        bottom.store(b + 1, std::memory_order_relaxed);
    }

    // Owner: pop from bottom
    std::optional<T> pop() {
        size_t b = bottom.load(std::memory_order_relaxed) - 1;
        CircularArray* a = array.load(std::memory_order_relaxed);
        bottom.store(b, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_seq_cst);
        size_t t = top.load(std::memory_order_relaxed);

        if(t <= b) {
            std::optional<T> item = (*a)[b];
            if(t == b) {
                // Last item - race with thieves
                if(!top.compare_exchange_strong(t, t + 1,
                                                  std::memory_order_seq_cst,
                                                  std::memory_order_relaxed)) {
                    bottom.store(b + 1, std::memory_order_relaxed);
                    return std::nullopt;
                }
                bottom.store(b + 1, std::memory_order_relaxed);
            }
            return item;
        } else {
            bottom.store(b + 1, std::memory_order_relaxed);
            return std::nullopt;
        }
    }

    // Thieves: steal from top
    std::optional<T> steal() {
        size_t t = top.load(std::memory_order_acquire);
        std::atomic_thread_fence(std::memory_order_seq_cst);
        size_t b = bottom.load(std::memory_order_acquire);

        if(t < b) {
            CircularArray* a = array.load(std::memory_order_consume);
            std::optional<T> item = (*a)[t];
            if(top.compare_exchange_strong(t, t + 1,
                                          std::memory_order_seq_cst,
                                          std::memory_order_relaxed)) {
                return item;
            }
        }
        return std::nullopt;
    }
};

// ============================================================
// THREAD POOL WITH WORK-STEALING
// Based on PAPSO fork-join model [^28^]
// ============================================================

class ThreadPool {
    std::vector<std::thread> workers;
    std::vector<WorkStealingQueue<std::function<void()>>> localQueues;
    std::queue<std::function<void()>> globalQueue;
    std::mutex globalMutex;
    std::condition_variable cv;
    std::atomic<bool> stop{false};
    std::atomic<size_t> idleCount{0};

    thread_local static WorkStealingQueue<std::function<void()>>* localQueue;

public:
    ThreadPool(size_t numThreads = std::thread::hardware_concurrency())
        : localQueues(numThreads == 0 ? 1 : numThreads) {

        size_t n = localQueues.size();
        for(size_t i = 0; i < n; ++i) {
            workers.emplace_back([this, i] {
                localQueue = &localQueues[i];

                while(!stop) {
                    std::function<void()> task;

                    // Try local queue first
                    if(auto opt = localQueue->pop()) {
                        (*opt)();
                        continue;
                    }

                    // Try stealing from others
                    bool stolen = false;
                    for(size_t j = 0; j < localQueues.size(); ++j) {
                        if(j == i) continue;
                        if(auto opt = localQueues[j].steal()) {
                            (*opt)();
                            stolen = true;
                            break;
                        }
                    }
                    if(stolen) {
                        continue;
                    }

                    // Try global queue
                    {
                        std::unique_lock<std::mutex> lock(globalMutex);
                        if(!globalQueue.empty()) {
                            task = std::move(globalQueue.front());
                            globalQueue.pop();
                        } else {
                            idleCount++;
                            cv.wait(lock, [this] { return stop || !globalQueue.empty(); });
                            idleCount--;
                            if(stop) return;
                            if(!globalQueue.empty()) {
                                task = std::move(globalQueue.front());
                                globalQueue.pop();
                            }
                        }
                    }
                    if(task) task();
                }
            });
        }
    }

    template<typename F>
    void enqueue(F&& f) {
        if(localQueue) {
            localQueue->push(std::forward<F>(f));
        } else {
            std::lock_guard<std::mutex> lock(globalMutex);
            globalQueue.push(std::forward<F>(f));
        }
        cv.notify_one();
    }

    void parallelFor(size_t begin, size_t end, std::function<void(size_t)> fn) {
        if(end <= begin) return;

        std::atomic<size_t> counter{begin};
        std::atomic<size_t> finished{0};
        std::promise<void> promise;
        auto future = promise.get_future();

        size_t numTasks = std::min(end - begin, workers.size());

        for(size_t t = 0; t < numTasks; ++t) {
            enqueue([&, t] {
                while(true) {
                    size_t i = counter.fetch_add(1, std::memory_order_relaxed);
                    if(i >= end) break;
                    fn(i);
                }
                // Exactly one task completes the promise
                if(finished.fetch_add(1, std::memory_order_acq_rel) + 1 == numTasks) {
                    promise.set_value();
                }
            });
        }

        future.wait();
    }

    ~ThreadPool() {
        stop = true;
        cv.notify_all();
        for(auto& w : workers) w.join();
    }
};

thread_local WorkStealingQueue<std::function<void()>>* ThreadPool::localQueue = nullptr;

// ============================================================
// LOCK-FREE PSO ENGINE
// Cache-aligned particles, atomic global best
// Based on PAPSO nonblocking protocol [^28^]
// ============================================================

struct alignas(CACHE_LINE) Particle {
    Vector7D position;
    Vector7D velocity;
    Vector7D bestPosition;
    alignas(CACHE_LINE) double bestFitness;
};

static_assert(sizeof(Particle) == CACHE_LINE * 4, "Particle spans cache lines");

class PSOEngine {
    std::vector<Particle> swarm;

    // Global best - fitness and position are updated together
    // under bestMutex, so they can never disagree.
    alignas(CACHE_LINE) std::atomic<double> globalBestFitness;
    alignas(CACHE_LINE) Vector7D globalBestPosition;
    alignas(CACHE_LINE) mutable std::mutex bestMutex;

    static constexpr double W = 0.729;
    static constexpr double C1 = 1.49445;
    static constexpr double C2 = 1.49445;

    ThreadPool& pool;

public:
    PSOEngine(size_t count, ThreadPool& p) : globalBestFitness(1e308), pool(p) {
        std::mt19937 rng(std::random_device{}());
        std::uniform_real_distribution<double> dist(-1.0, 1.0);

        swarm.resize(count);

        for(auto& p : swarm) {
            for(int i = 0; i < 7; ++i) {
                p.position.data[i] = dist(rng);
                p.velocity.data[i] = dist(rng) * 0.1;
            }
            p.bestPosition = p.position;
            p.bestFitness = fitness(p.position);
            updateGlobalBest(p.bestFitness, p.bestPosition);
        }
    }

    double fitness(const Vector7D& v) {
        // Rastrigin-like function for testing convergence
        double sum = 0;
        for(int i = 0; i < 7; ++i) {
            sum += v.data[i] * v.data[i] - 10 * std::cos(2 * M_PI * v.data[i]);
        }
        return 10 * 7 + sum;
    }

    void updateGlobalBest(double fitness, const Vector7D& pos) {
        // Fitness and position are updated together under one
        // lock, so they can never disagree. The old code set the
        // fitness with a lock-free CAS and stored the position
        // under a separate check (fitness < globalBestFitness) —
        // after a winning CAS the fitness already equalled the
        // new best, so that check was always false and the
        // position was never stored: Best improved while Pos
        // stayed at [0, 0, ...].
        std::lock_guard<std::mutex> lock(bestMutex);
        if(fitness < globalBestFitness.load(std::memory_order_relaxed)) {
            globalBestFitness.store(fitness, std::memory_order_relaxed);
            globalBestPosition = pos;
        }
    }

    void step() {
        // Snapshot the best position once per step under the
        // lock, so every worker thread reads the same position
        // and no thread reads it while updateGlobalBest writes it.
        Vector7D bestSnapshot;
        {
            std::lock_guard<std::mutex> lock(bestMutex);
            bestSnapshot = globalBestPosition;
        }

        pool.parallelFor(0, swarm.size(), [this, &bestSnapshot](size_t i) {
            auto& p = swarm[i];
            std::mt19937 rng(std::random_device{}() + i);
            std::uniform_real_distribution<double> r(0.0, 1.0);

            // Vectorized update would go here with AVX-512

            for(int d = 0; d < 7; ++d) {
                double r1 = r(rng), r2 = r(rng);

                p.velocity.data[d] = W * p.velocity.data[d] +
                                    C1 * r1 * (p.bestPosition.data[d] - p.position.data[d]) +
                                    C2 * r2 * (bestSnapshot.data[d] - p.position.data[d]);

                p.velocity.data[d] = std::clamp(p.velocity.data[d], -0.5, 0.5);
                p.position.data[d] += p.velocity.data[d];
                p.position.data[d] = std::clamp(p.position.data[d], -5.12, 5.12);
            }

            double f = fitness(p.position);
            if(f < p.bestFitness) {
                p.bestFitness = f;
                p.bestPosition = p.position;
                updateGlobalBest(f, p.position);
            }
        });
    }

    size_t swarmSize() const { return swarm.size(); }
    Vector7D getGlobalBest() const {
        std::lock_guard<std::mutex> lock(bestMutex);
        return globalBestPosition;
    }
    double getBestFitness() const { return globalBestFitness.load(); }
};

// ============================================================
// ATOMIC STIGMERGY FIELD
// Lock-free grid with relaxed memory ordering
// ============================================================

class AtomicStigmergyField {
    static constexpr int SIZE = 64;
    static constexpr double DECAY = 0.99;

    // Each cell padded to prevent false sharing
    struct alignas(CACHE_LINE) Cell {
        std::atomic<double> value{0.0};
    };

    std::array<std::array<Cell, SIZE>, SIZE> grid;
    std::thread decayThread;
    std::atomic<bool> running{true};

public:
    AtomicStigmergyField() {
        decayThread = std::thread([this] {
            while(running) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
                for(auto& row : grid) {
                    for(auto& cell : row) {
                        double v = cell.value.load(std::memory_order_relaxed);
                        if(v > 0.001) {
                            cell.value.store(v * DECAY, std::memory_order_relaxed);
                        }
                    }
                }
            }
        });
    }

    ~AtomicStigmergyField() {
        running = false;
        if(decayThread.joinable()) decayThread.join();
    }

    void deposit(int x, int y, double v) {
        x = std::clamp(x, 0, SIZE - 1);
        y = std::clamp(y, 0, SIZE - 1);
        // std::atomic<double> has no fetch_add in C++17: CAS loop
        double old = grid[x][y].value.load(std::memory_order_relaxed);
        double desired;
        do {
            desired = old + v;
        } while(!grid[x][y].value.compare_exchange_weak(old, desired,
                    std::memory_order_relaxed, std::memory_order_relaxed));
    }

    double sense(int x, int y) const {
        x = std::clamp(x, 0, SIZE - 1);
        y = std::clamp(y, 0, SIZE - 1);
        return grid[x][y].value.load(std::memory_order_relaxed);
    }
};

// ============================================================
// DOOR (Resource Container)
// ============================================================

class Door {
    std::string id;
    std::unique_ptr<PSOEngine> pso;
    std::unique_ptr<AtomicStigmergyField> field;
    std::atomic<bool> running{true};
    std::thread loopThread;
    ThreadPool& pool;

    // Statistics
    std::atomic<uint64_t> iterations{0};
    std::chrono::steady_clock::time_point startTime;

public:
    Door(const std::string& id_, size_t swarmSize, ThreadPool& p)
        : id(id_), pool(p) {

        field = std::make_unique<AtomicStigmergyField>();
        pso = std::make_unique<PSOEngine>(swarmSize, pool);

        startTime = std::chrono::steady_clock::now();

        loopThread = std::thread([this] {
            while(running) {
                pso->step();

                Vector7D best = pso->getGlobalBest();
                int gx = static_cast<int>((best.data[0] + 5.12) * 6.25);
                int gy = static_cast<int>((best.data[1] + 5.12) * 6.25);
                field->deposit(gx, gy, 1.0 / (1.0 + pso->getBestFitness()));

                iterations++;
                std::this_thread::sleep_for(std::chrono::milliseconds(16));
            }
        });
    }

    ~Door() {
        running = false;
        if(loopThread.joinable()) loopThread.join();
    }

    void status() const {
        auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now() - startTime).count();

        // One snapshot, so both coordinates come from the same
        // best position instead of two separate reads.
        Vector7D best = pso->getGlobalBest();

        std::cout << "[" << std::setw(20) << id << "] "
                  << "Iter: " << std::setw(8) << iterations.load()
                  << " | Best: " << std::setw(10) << std::fixed << std::setprecision(6)
                  << pso->getBestFitness()
                  << " | Pos: [" << std::setprecision(2) << best.data[0]
                  << ", " << best.data[1] << "...]"
                  << " | Uptime: " << elapsed << "s\n";
    }

    std::shared_ptr<Door> bifurcate(const std::string& newId, ThreadPool& pool) {
        // Create new door with same config but forked PSO state
        return std::make_shared<Door>(newId, pso->swarmSize(), pool);
    }
};

// ============================================================
// NEXUS
// ============================================================

class AIDoorsNexus {
    // pool is declared first so it is destroyed LAST: the Doors' loop
    // threads call pool.parallelFor(), so the pool must outlive them.
    // (Members are destroyed in reverse declaration order.)
    std::unique_ptr<ThreadPool> pool;
    std::map<std::string, std::shared_ptr<Door>> doors;
    std::mutex doorsMutex;

public:
    AIDoorsNexus() : pool(std::make_unique<ThreadPool>()) {}

    void create(const std::string& id, size_t swarmSize = 64) {
        std::lock_guard<std::mutex> lock(doorsMutex);
        doors[id] = std::make_shared<Door>(id, swarmSize, *pool);
    }

    void destroy(const std::string& id) {
        std::lock_guard<std::mutex> lock(doorsMutex);
        doors.erase(id);
    }

    void list() {
        std::lock_guard<std::mutex> lock(doorsMutex);
        std::cout << "\n=== ACTIVE DOORS ===\n";
        for(const auto& [id, door] : doors) {
            door->status();
        }
    }

    void bifurcate(const std::string& id, const std::string& newId) {
        std::lock_guard<std::mutex> lock(doorsMutex);
        auto it = doors.find(id);
        if(it != doors.end()) {
            doors[newId] = it->second->bifurcate(newId, *pool);
        }
    }

    size_t count() {
        std::lock_guard<std::mutex> lock(doorsMutex);
        return doors.size();
    }

    bool exists(const std::string& id) {
        std::lock_guard<std::mutex> lock(doorsMutex);
        return doors.find(id) != doors.end();
    }
};

// ============================================================
// DOORKEEPER — the AIDoors9 character
// ============================================================
// A real conversational character inside the AIDoors9 CLI: type
// "talk" at the main prompt. It remembers the user across runs in
// aidoors9_character_memory.txt (name + facts), answers from bundled
// knowledge, holds opinions, never guesses, and acts on the Nexus's
// real features (create / list / destroy / bifurcate doors, live
// status and door count).
//
// Honest limits: a console build with no microphone, camera, or
// speaker, and no network — so no live news or weather, never
// invented. FoxMail and Call_VarsAI14 are the projects in Saul's
// ecosystem that have live data.
class DoorCharacter {
    std::string memoryPath = "aidoors9_character_memory.txt";
    std::string userName;
    std::vector<std::string> facts;

    static std::string lower(std::string value) {
        for(char& c : value) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return value;
    }

    static std::string trim(const std::string& value) {
        size_t first = value.find_first_not_of(" \t");
        if(first == std::string::npos) return "";
        size_t last = value.find_last_not_of(" \t");
        return value.substr(first, last - first + 1);
    }

    static bool contains(const std::string& text, const std::string& needle) {
        return text.find(needle) != std::string::npos;
    }

    void loadMemory() {
        std::ifstream in(memoryPath);
        if(!in) return;
        std::string line;
        while(std::getline(in, line)) {
            if(line.rfind("name=", 0) == 0) userName = line.substr(5);
            else if(line.rfind("fact=", 0) == 0) facts.push_back(line.substr(5));
        }
    }

    void saveMemory() {
        std::ofstream out(memoryPath, std::ios::trunc);
        if(!out) return;
        out << "name=" << userName << "\n";
        for(const auto& fact : facts) out << "fact=" << fact << "\n";
    }

    struct Entry {
        std::vector<std::string> keys;
        std::string answer;
    };

    // (keywords, answer) — bundled knowledge. The longest matching
    // keyword wins; a question matching nothing gets the no-guess
    // fallback.
    static const std::vector<Entry>& knowledge() {
        static const std::vector<Entry> entries = {
            {{"who are you", "what are you", "your name", "introduce yourself"},
             "I am the Doorkeeper, the conversational character inside AIDoors9. "
             "I watch over the Doors — each one a particle-swarm optimizer running "
             "in 7 dimensions — and I talk while they work. I was built by Saul as "
             "part of his portfolio of standalone programs."},
            {{"what is aidoors9", "what does this do", "what is this", "what are doors"},
             "AIDoors9 is the AIDoors Hardened Core: a work-stealing thread pool, a "
             "lock-free particle-swarm optimizer (PSO) in 7 dimensions, an atomic "
             "stigmergy field, and Doors that each run their own swarm. A Door "
             "searches for the minimum of a Rastrigin-like function while its best "
             "positions leave pheromone trails on the field. You can create, list, "
             "destroy, and bifurcate doors — or ask me to do it from this chat."},
            {{"pso", "particle swarm", "swarm"},
             "PSO — particle swarm optimization — is how each Door searches: a swarm "
             "of particles flies through 7-dimensional space, each one remembering "
             "its own best position and pulled toward the swarm's best. Here the "
             "fitness is a Rastrigin-like function whose minimum is 0, the inertia "
             "weight is 0.729, and both learning factors are 1.49445."},
            {{"stigmergy", "pheromone", "field"},
             "The stigmergy field is a 64x64 grid of atomic cells. Every 16 "
             "milliseconds each Door deposits pheromone where its swarm's best "
             "position is, and the field decays by 0.99 every 100 milliseconds — "
             "so the trails show where the swarm has recently been, then fade."},
            {{"7d", "seven dimensions", "dimensions", "vector7d"},
             "Every particle lives in 7 dimensions (Vector7D). Seven was the design "
             "choice for this engine: enough room for a hard search landscape, and "
             "the same 3D-to-7D idea Saul uses for his AI characters — CALL-VARS "
             "moves in 3D to 7D too."},
            {{"work-stealing", "thread pool", "threads"},
             "The thread pool is work-stealing: each worker has its own Chase-Lev "
             "deque, pops its own tasks from the bottom and steals from the top of "
             "other workers' queues when it runs dry. The pool is created first in "
             "the Nexus so it is destroyed last — the Doors' loop threads call it, "
             "so it must outlive them."},
            {{"bifurcate", "fork", "split"},
             "Bifurcate copies a Door: the new Door gets the same swarm size and "
             "starts its own fresh search. Say \"bifurcate <id> <newid>\" here in "
             "chat, or at the main prompt."},
            {{"saul", "who built", "who made", "portfolio", "ecosystem"},
             "Saul built AIDoors9 and the rest of his portfolio of standalone "
             "programs: FoxMail (email and calendar), CALL-VARS (the black fox "
             "assistant), AI MAN (risk and audit ledger), MAN (asset management), "
             "GeoFenceAI (geographical ads), 2ndOpinionAIDR (medical second "
             "opinions), and more — over 30 projects, each its own repo with its "
             "own workflow."},
            {{"foxmail"},
             "FoxMail is Saul's email and calendar system — Work, Personal, and "
             "Professional inboxes, multiple accounts, IMAP, drafts, folders, and "
             "signatures, with its own Foxmail assistant inside. It is the polished "
             "one: if an app of Saul's looks like a kid toy next to FoxMail, it is "
             "not finished."},
            {{"weather", "news", "headlines", "what is happening"},
             "I have no live weather or news feed in this build — I am a console "
             "program with no network — so I will not invent a forecast or "
             "headlines. FoxMail and Call_VarsAI14 are the projects in Saul's "
             "ecosystem with live data. I can answer from my bundled knowledge, "
             "from what you asked me to remember, or by running a real Door."},
            {{"mic", "microphone", "camera", "speaker", "voice", "can you hear", "can you see"},
             "Not in this build: I am a typed chat character in a console, with no "
             "microphone, camera, or speaker. I talk in text, I remember what you "
             "tell me, and I act on AIDoors9's real features. For a character that "
             "talks out loud and sees through a camera, Call_VarsAI14 is the one."},
            {{"help", "what can you do"},
             "I can talk about AIDoors9, the Doors, the swarm, and the stigmergy "
             "field — and I can act: \"list\" shows the live doors, \"create "
             "<id> [swarm]\" starts a door, \"destroy <id>\" stops one, "
             "\"bifurcate <id> <newid>\" copies one, and \"how many doors\" counts "
             "them. I also tell you the time, remember facts (\"remember ...\"), "
             "recall them (\"what do you remember\"), and forget them (\"forget "
             "...\"). Anything I do not know, I say so — I never guess."},
        };
        return entries;
    }

    // (keywords, answer) — opinions with reasons. Where the ground is
    // solid, the Doorkeeper disagrees instead of agreeing.
    static const std::vector<Entry>& opinions() {
        static const std::vector<Entry> entries = {
            {{"pso better", "is pso better", "pso vs gradient", "better than gradient"},
             "My opinion: for this landscape, yes — PSO is the better tool here. "
             "The Rastrigin-like fitness is full of local minima, and gradient "
             "descent would fall into the nearest one and stay there. A swarm "
             "keeps many candidates alive at once, so it can climb out. But I "
             "would not say PSO is better in general: on a smooth, single-bowl "
             "function, gradient descent is faster and exact where a swarm just "
             "wanders."},
            {{"more doors", "should i make more doors", "lots of doors", "many doors"},
             "My opinion: more doors only help up to a point. Each Door runs its "
             "own swarm on the same pool, so past the number of real cores you "
             "are just slicing the same work thinner and paying for the threads. "
             "Two or three doors searching different corners beats ten doors "
             "tripping over each other."},
            {{"7d better", "is 7d better", "7d vs 3d", "more dimensions"},
             "My opinion: 7D is not better than 3D — it is harder. Every added "
             "dimension multiplies the space the swarm must search, so the same "
             "swarm covers less of it. Seven was chosen here because the search "
             "is the point. If you wanted the answer fast instead of the search "
             "thorough, fewer dimensions would win."},
            {{"bigger swarm", "bigger is better", "huge swarm"},
             "I disagree — a bigger swarm is not automatically better. A swarm of "
             "64 already covers this 7D space well; doubling it doubles the work "
             "per step while the best fitness barely moves. Spend the extra cores "
             "on another Door searching elsewhere instead of a fatter swarm "
             "searching the same place."},
        };
        return entries;
    }

    static const Entry* bestMatch(const std::string& text, const std::vector<Entry>& entries) {
        const Entry* best = nullptr;
        size_t bestScore = 0;
        for(const auto& entry : entries) {
            for(const auto& key : entry.keys) {
                if(contains(text, key) && key.size() > bestScore) {
                    bestScore = key.size();
                    best = &entry;
                }
            }
        }
        return best;
    }

    static std::string localTime() {
        std::time_t now = std::time(nullptr);
        std::tm* tmInfo = std::localtime(&now);
        char buffer[32];
        std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", tmInfo);
        return std::string(buffer);
    }

    std::string recallText() {
        std::string out;
        if(!userName.empty()) out += "Your name is " + userName + ".\n";
        if(facts.empty()) {
            out += "I have not remembered any facts yet.";
        } else {
            out += "Here is what I remember:\n";
            for(const auto& fact : facts) out += "- " + fact + "\n";
            if(!out.empty() && out.back() == '\n') out.pop_back();
        }
        return out;
    }

public:
    DoorCharacter() { loadMemory(); }

    std::string answer(const std::string& input, AIDoorsNexus& nexus) {
        std::string text = lower(trim(input));
        if(text.empty()) return "Say something and I will answer — try \"help\".";

        // --- identity and memory ---
        if(text.rfind("my name is ", 0) == 0) {
            userName = trim(input.substr(std::string("my name is ").size()));
            if(!userName.empty() && (userName.back() == '.' || userName.back() == '!')) userName.pop_back();
            saveMemory();
            return "Nice to meet you, " + userName + ". I will remember your name.";
        }
        if(contains(text, "what is my name") || contains(text, "who am i")) {
            if(!userName.empty()) return "Your name is " + userName + ".";
            return "You have not told me your name yet. Say \"my name is ...\" and I will remember it.";
        }
        if(text.rfind("remember ", 0) == 0) {
            std::string fact = trim(input.substr(std::string("remember ").size()));
            if(fact.empty()) return "There was nothing to remember.";
            facts.push_back(fact);
            saveMemory();
            return "Remembered: " + fact;
        }
        if(text == "forget all" || text == "forget everything") {
            size_t count = facts.size();
            facts.clear();
            saveMemory();
            return "Forgot all " + std::to_string(count) + " remembered fact" + (count == 1 ? "" : "s") + ".";
        }
        if(text.rfind("forget ", 0) == 0) {
            std::string needle = lower(trim(text.substr(std::string("forget ").size())));
            size_t before = facts.size();
            facts.erase(std::remove_if(facts.begin(), facts.end(), [&](const std::string& f) {
                return contains(lower(f), needle);
            }), facts.end());
            size_t removed = before - facts.size();
            if(removed == 0) return "I could not find anything matching \"" + needle + "\" to forget.";
            saveMemory();
            return "Forgot " + std::to_string(removed) + " fact" + (removed == 1 ? "" : "s") + " matching \"" + needle + "\".";
        }
        if(contains(text, "what do you remember") || text == "recall") {
            return recallText();
        }

        // --- real local time ---
        if(contains(text, "what time") || contains(text, "time is it") || text == "time") {
            return "The local time here is " + localTime() + ".";
        }

        // --- real actions on the Nexus ---
        if(text == "list" || contains(text, "show the doors") || contains(text, "show doors")) {
            nexus.list();
            size_t n = nexus.count();
            return "That is the live state — " + std::to_string(n) + " door" + (n == 1 ? "" : "s") + " running.";
        }
        if(text == "how many doors" || contains(text, "how many doors")) {
            size_t n = nexus.count();
            return "There " + std::string(n == 1 ? "is 1 door" : "are " + std::to_string(n) + " doors") + " running right now.";
        }
        if(text.rfind("create ", 0) == 0) {
            std::istringstream iss(text);
            std::string cmd, id;
            size_t swarm = 64;
            iss >> cmd >> id >> swarm;
            if(id.empty()) return "To create a door, say \"create <id> [swarm]\" — for example \"create alpha 16\".";
            nexus.create(id, swarm);
            return "Created door '" + id + "' (swarm " + std::to_string(swarm) + ") — it is already running.";
        }
        if(text.rfind("destroy ", 0) == 0) {
            std::istringstream iss(text);
            std::string cmd, id;
            iss >> cmd >> id;
            if(id.empty() || !nexus.exists(id)) return "There is no door '" + id + "' to destroy.";
            nexus.destroy(id);
            return "Destroyed door '" + id + "'.";
        }
        if(text.rfind("bifurcate ", 0) == 0) {
            std::istringstream iss(text);
            std::string cmd, id, newId;
            iss >> cmd >> id >> newId;
            if(id.empty() || newId.empty() || !nexus.exists(id)) {
                return "To bifurcate, say \"bifurcate <id> <newid>\" and the first door must exist.";
            }
            nexus.bifurcate(id, newId);
            return "Bifurcated '" + id + "' into '" + newId + "' — the new door is running.";
        }

        // --- opinions (checked before general knowledge) ---
        if(const Entry* opinion = bestMatch(text, opinions())) return opinion->answer;

        // --- bundled knowledge ---
        if(const Entry* known = bestMatch(text, knowledge())) return known->answer;

        return "I do not know that yet. I will not guess.";
    }
};

// ============================================================
// CLI
// ============================================================

int main(int argc, char** argv) {
    { int va = voice_agent::Main(argc, argv); if (va >= 0) return va; }
    AIDoorsNexus nexus;
    std::string line;

    std::cout << "AIDoors Hardened Core (Work-Stealing PSO)\n";
    std::cout << "Commands: create <id> [swarm] | destroy <id> | list | bifurcate <id> <newid> | talk | quit\n";
    std::cout << "Type 'talk' to speak with the Doorkeeper, the AIDoors9 character.\n\n";

    while(std::cout << "> " && std::getline(std::cin, line)) {
        // Sanitize the line: some Windows shells pipe a UTF-8 BOM at the
        // start of stdin and CRLF line endings. A BOM glued to the first
        // token would make "create" unrecognizable, so the door would
        // never be created while "list" still worked.
        if(line.size() >= 3 && (unsigned char)line[0] == 0xEF &&
           (unsigned char)line[1] == 0xBB && (unsigned char)line[2] == 0xBF)
            line.erase(0, 3);
        if(!line.empty() && line.back() == '\r') line.pop_back();

        std::istringstream iss(line);
        std::string cmd;
        iss >> cmd;

        if(cmd == "quit") break;
        else if(cmd == "talk") {
            DoorCharacter keeper;
            std::cout << "Doorkeeper: Hello. I watch the Doors while they work. "
                         "Say \"help\" to see what I can do, or \"bye\" to go back.\n";
            std::string chatLine;
            while(std::cout << "you: " && std::getline(std::cin, chatLine)) {
                if(chatLine.size() >= 3 && (unsigned char)chatLine[0] == 0xEF &&
                   (unsigned char)chatLine[1] == 0xBB && (unsigned char)chatLine[2] == 0xBF)
                    chatLine.erase(0, 3);
                if(!chatLine.empty() && chatLine.back() == '\r') chatLine.pop_back();
                std::string lowered = chatLine;
                for(char& c : lowered) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if(lowered == "bye" || lowered == "quit" || lowered == "exit") {
                    std::cout << "Doorkeeper: Back to the Nexus. The Doors keep running.\n";
                    break;
                }
                std::cout << "Doorkeeper: " << keeper.answer(chatLine, nexus) << "\n";
            }
        }
        else if(cmd == "create") {
            std::string id;
            size_t swarm = 64;
            iss >> id >> swarm;
            if(!id.empty()) {
                nexus.create(id, swarm);
                std::cout << "Created door '" << id << "' (swarm " << swarm << ")\n";
            }
        }
        else if(cmd == "destroy") {
            std::string id; iss >> id;
            nexus.destroy(id);
        }
        else if(cmd == "list") {
            nexus.list();
        }
        else if(cmd == "bifurcate") {
            std::string id, newId;
            iss >> id >> newId;
            nexus.bifurcate(id, newId);
        }
    }

    return 0;
}
