#include "scheduler.h"
#include "report.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <iomanip>
#include <sstream>

static constexpr int TICK_MS = 10;       
static constexpr int GEN_TICKS_PER_FREQ = 10;  

Scheduler::~Scheduler() { shutdown(); }

void Scheduler::init(const Config& cfg) {
    shutdown();
    {
        std::lock_guard<std::mutex> lk(mtx_);
        cfg_ = cfg;
        cores_.assign(cfg.numOfCpu, Core{});
        cycles_ = 0;
        sinceLastGen_ = 0;
        activeTicks_ = 0;
        idleTicks_ = 0;
        mem_.init(cfg.maxOverallMemory, cfg.memPerFrame);
    }
    running_ = true;
    thread_ = std::thread(&Scheduler::run, this);
}

void Scheduler::shutdown() {
    running_ = false;
    if (thread_.joinable()) thread_.join();
}

void Scheduler::run() {
    while (running_) {
        tick();
        std::this_thread::sleep_for(std::chrono::milliseconds(TICK_MS));
    }
}

void Scheduler::startGenerating() {
    std::lock_guard<std::mutex> lk(mtx_);
    if (!generating_) sinceLastGen_ = 0;
    generating_ = true;
}

void Scheduler::stopGenerating() { generating_ = false; }

uint64_t Scheduler::cycles() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return cycles_;
}

void Scheduler::createLocked(const std::string& name, uint32_t memSize) {
    auto res = processes_.emplace(name, generateProcess(nextId_++, name, memSize, cfg_));
    ready_.push_back(&res.first->second);
}

bool Scheduler::createProcess(const std::string& name, uint32_t memSize) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (processes_.count(name)) return false;
    createLocked(name, memSize);
    return true;
}

bool Scheduler::createProcess(const std::string& name, uint32_t memSize,
                              std::vector<Instruction> prog) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (processes_.count(name)) return false;
    auto res = processes_.emplace(
        name, buildProcess(nextId_++, name, memSize, std::move(prog), cfg_));
    ready_.push_back(&res.first->second);
    return true;
}

std::string Scheduler::nextAutoName() {
    for (;;) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "p%02d", autoCounter_++);
        if (!processes_.count(buf)) return buf;
    }
}

bool Scheduler::snapshot(const std::string& name, Process& out) const {
    std::lock_guard<std::mutex> lk(mtx_);
    auto it = processes_.find(name);
    if (it == processes_.end()) return false;
    out = it->second;
    return true;
}

std::string Scheduler::report() const {
    std::lock_guard<std::mutex> lk(mtx_);
    std::vector<const Process*> procs;
    procs.reserve(processes_.size());
    for (const auto& kv : processes_) procs.push_back(&kv.second);
    std::sort(procs.begin(), procs.end(),
              [](const Process* a, const Process* b) { return a->uniqueId < b->uniqueId; });
    int used = 0;
    for (const auto& c : cores_) if (c.proc) ++used;
    return buildReport(procs, static_cast<int>(cores_.size()), used);
}

std::string Scheduler::processSmi() const {
    std::lock_guard<std::mutex> lk(mtx_);
    int busy = 0;
    for (const auto& c : cores_) if (c.proc) ++busy;
    int cpuUtil = cores_.empty() ? 0 : busy * 100 / static_cast<int>(cores_.size());
    uint64_t total = mem_.totalBytes(), used = mem_.usedBytes();
    int memUtil = total ? static_cast<int>(used * 100 / total) : 0;

    std::ostringstream o;
    o << "----------------------------------------------\n"
      << "| PROCESS-SMI V01.00 Driver Version: 01.00   |\n"
      << "----------------------------------------------\n"
      << "CPU-Util: " << cpuUtil << "%\n"
      << "Memory Usage: " << used << "B / " << total << "B\n"
      << "Memory Util: " << memUtil << "%\n\n"
      << "==============================================\n"
      << "Running processes and memory usage:\n"
      << "----------------------------------------------\n";
    for (const auto& kv : processes_) {
        const Process& p = kv.second;
        if (p.isFinished()) continue;
        uint64_t r = mem_.residentBytes(p);
        if (r > 0) o << std::left << std::setw(12) << p.name << r << "B\n";
    }
    o << "----------------------------------------------\n";
    return o.str();
}

std::string Scheduler::vmstat() const {
    std::lock_guard<std::mutex> lk(mtx_);
    uint64_t total = mem_.totalBytes(), used = mem_.usedBytes();
    std::ostringstream o;
    auto row = [&](uint64_t v, const char* label) {
        o << std::right << std::setw(12) << v << " " << label << "\n";
    };
    uint64_t activeProcs = 0, inactiveProcs = 0, activeMem = 0, inactiveMem = 0;
    for (const auto& kv : processes_) {
        const Process& p = kv.second;
        if (p.isFinished()) continue;
        uint64_t r = mem_.residentBytes(p);
        if (p.core >= 0) { ++activeProcs; activeMem += r; }
        else             { ++inactiveProcs; inactiveMem += r; }
    }
    row(total, "bytes total memory");
    row(used, "bytes used memory");
    row(total - used, "bytes free memory");
    row(idleTicks_, "idle cpu ticks");
    row(activeTicks_, "active cpu ticks");
    row(idleTicks_ + activeTicks_, "total cpu ticks");
    row(mem_.pagedIn(), "pages paged in");
    row(mem_.pagedOut(), "pages paged out");
    return o.str();
}

void Scheduler::tick() {
    std::lock_guard<std::mutex> lk(mtx_);
    ++cycles_;
    const bool rr = (cfg_.scheduler == "rr");

    for (size_t i = 0; i < sleeping_.size();) {
        Process* p = sleeping_[i];
        if (tickSleep(*p)) {
            sleeping_.erase(sleeping_.begin() + static_cast<std::ptrdiff_t>(i));
            if (p->isFinished()) mem_.release(*p);
            else ready_.push_back(p);
        } else ++i;
    }

    if (generating_) {
        if (++sinceLastGen_ >= static_cast<uint64_t>(cfg_.batchProcessFreq) * GEN_TICKS_PER_FREQ) {
            sinceLastGen_ = 0;
            createLocked(nextAutoName(), randomMemorySize(cfg_));
        }
    }
    auto dispatch = [&]() {
        auto fits = [&](Process* q) { return uint64_t(q->memSize) <= mem_.totalBytes(); };
        for (size_t i = 0; i < cores_.size() && !ready_.empty(); ++i) {
            if (cores_[i].proc) continue;
            auto it = std::find_if(ready_.begin(), ready_.end(), fits);
            if (it == ready_.end()) break;
            Process* p = *it;
            ready_.erase(it);
            p->pState = ProcessStates::RUNNING;
            p->core = static_cast<int>(i);
            cores_[i].proc = p;
            cores_[i].ran = 0;
        }
    };
    dispatch();

    for (size_t i = 0; i < cores_.size(); ++i) {
        Core& c = cores_[i];
        if (!c.proc) { ++idleTicks_; continue; }
        ++activeTicks_;
        Process& p = *c.proc;

        if (p.waitRemaining > 0) {
            --p.waitRemaining;                       
        } else {
            exeNext(p, static_cast<int>(i), mem_);
            p.waitRemaining = cfg_.delayPerExec;
        }
        ++c.ran;

        if (p.isFinished()) {
            mem_.release(p);
            p.core = -1;
            c.proc = nullptr;
        } else if (p.pState == ProcessStates::SLEEPING) {  
            p.core = -1;
            c.proc = nullptr;
            sleeping_.push_back(&p);
        } else if (rr && c.ran >= cfg_.quantumCycles) {     
            if (!ready_.empty()) {
                p.pState = ProcessStates::READY;
                p.core = -1;
                c.proc = nullptr;
                ready_.push_back(&p);
            } else {
                c.ran = 0;                                  
            }
        }
    }
    dispatch();
}
