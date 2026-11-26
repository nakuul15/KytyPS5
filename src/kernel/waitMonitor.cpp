#include "kernel/waitMonitor.h"

#include "common/timer.h"
#include "kernel/pthread.h"

#include <atomic>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace Libs::LibKernel::WaitMonitor {

namespace {

struct Entry {
	const char* kind = "";
	std::string object;
	Pthread     thread   = nullptr;
	uint64_t    start_ns = 0;
	bool        reported = false;
};

struct State {
	std::mutex                          mutex;
	std::unordered_map<uint64_t, Entry> entries;
	std::atomic<uint64_t>               next_token {1};
	uint64_t                            threshold_ns = 500ull * 1000ull * 1000ull;
	uint64_t                            slow_ns      = 100ull * 1000ull * 1000ull;
	std::once_flag                      thread_started;
};

State& GetState() {
	static State state;
	return state;
}

bool ReadEnabled() {
	const char* v = std::getenv("KYTY_WAIT_MONITOR");
	return v != nullptr && v[0] != '\0' && v[0] != '0';
}

std::string ThreadName(Pthread thread) {
	if (thread == nullptr) {
		return "(host thread)";
	}
	char name[64] = {};
	if (PthreadGetname(thread, name) != 0 || name[0] == '\0') {
		return "(unnamed guest thread)";
	}
	return name;
}

void PrintEntry(const char* prefix, const Entry& e, uint64_t now_ns) {
	const double ms = static_cast<double>(now_ns - e.start_ns) / 1.0e6;
	std::printf("[WaitMonitor] %s %s '%s' on thread '%s', blocked %.0f ms\n", prefix, e.kind,
	            e.object.empty() ? "(unnamed)" : e.object.c_str(), ThreadName(e.thread).c_str(),
	            ms);
}

void MonitorLoop() {
	auto& s = GetState();
	for (;;) {
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		std::lock_guard lock(s.mutex);
		const uint64_t  now = Common::SteadyNs();
		bool            any = false;
		for (auto& [token, e]: s.entries) {
			if (!e.reported && now - e.start_ns >= s.threshold_ns) {
				e.reported = true;
				PrintEntry("STALL", e, now);
				any = true;
			}
		}
		if (any) {
			std::fflush(stdout);
		}
	}
}

void StartMonitor() {
	auto& s = GetState();
	if (const char* ms = std::getenv("KYTY_WAIT_MONITOR_MS"); ms != nullptr) {
		const long v = std::strtol(ms, nullptr, 10);
		if (v > 0) {
			s.threshold_ns = static_cast<uint64_t>(v) * 1000ull * 1000ull;
		}
	}
	if (const char* ms = std::getenv("KYTY_WAIT_MONITOR_SLOW_MS"); ms != nullptr) {
		const long v = std::strtol(ms, nullptr, 10);
		if (v > 0) {
			s.slow_ns = static_cast<uint64_t>(v) * 1000ull * 1000ull;
		}
	}
	std::printf("[WaitMonitor] slow disk reads and shader/pipeline compiles reported above %" PRIu64
	            " ms\n",
	            s.slow_ns / 1000000ull);
	std::printf("[WaitMonitor] enabled, reporting guest waits blocked longer than %" PRIu64 " ms\n",
	            s.threshold_ns / 1000000ull);
	std::fflush(stdout);
	std::thread(MonitorLoop).detach();
}

} // namespace

bool IsEnabled() {
	static const bool enabled = ReadEnabled();
	return enabled;
}

uint64_t Begin(const char* kind, const std::string& object_name) {
	if (!IsEnabled()) {
		return 0;
	}
	auto& s = GetState();
	std::call_once(s.thread_started, StartMonitor);

	const uint64_t token = s.next_token.fetch_add(1, std::memory_order_relaxed);
	Entry          e;
	e.kind     = kind;
	e.object   = object_name;
	e.thread   = PthreadSelfOrNull();
	e.start_ns = Common::SteadyNs();

	std::lock_guard lock(s.mutex);
	s.entries.emplace(token, std::move(e));
	return token;
}

void End(uint64_t token) {
	if (token == 0) {
		return;
	}
	auto&           s = GetState();
	std::lock_guard lock(s.mutex);
	auto            it = s.entries.find(token);
	if (it == s.entries.end()) {
		return;
	}
	if (it->second.reported) {
		PrintEntry("RESUMED", it->second, Common::SteadyNs());
		std::fflush(stdout);
	}
	s.entries.erase(it);
}

bool ShouldReportSlow(uint64_t elapsed_ns) {
	if (!IsEnabled()) {
		return false;
	}
	auto& s = GetState();
	std::call_once(s.thread_started, StartMonitor);
	return elapsed_ns >= s.slow_ns;
}

void ReportSlow(const char* kind, const std::string& detail, uint64_t elapsed_ns) {
	std::printf("[WaitMonitor] SLOW %s %s: %.0f ms\n", kind, detail.c_str(),
	            static_cast<double>(elapsed_ns) / 1.0e6);
	std::fflush(stdout);
}

void DumpInProgress(const char* reason) {
	if (!IsEnabled()) {
		return;
	}
	auto&            s = GetState();
	std::unique_lock lock(s.mutex, std::try_to_lock);
	if (!lock.owns_lock()) {
		std::printf("[WaitMonitor] (%s) wait list busy, skipped\n", reason);
		return;
	}
	const uint64_t now = Common::SteadyNs();
	std::printf("[WaitMonitor] waits in progress at %s: %zu\n", reason, s.entries.size());
	for (const auto& [token, e]: s.entries) {
		// Short waits are normal traffic; list only the ones that have been blocked a while.
		if (now - e.start_ns >= 50ull * 1000ull * 1000ull) {
			PrintEntry("  -", e, now);
		}
	}
	std::fflush(stdout);
}

} // namespace Libs::LibKernel::WaitMonitor
