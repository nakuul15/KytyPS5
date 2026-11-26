#ifndef KYTY_KERNEL_WAIT_MONITOR_H_
#define KYTY_KERNEL_WAIT_MONITOR_H_

#include <cstdint>
#include <string>

// Diagnostic aid for games that hang or trip their own watchdogs: records every guest wait that
// actually blocks (semaphores, event flags, event queues) and reports, from a background thread,
// any that stays blocked longer than a threshold, together with the guest thread that is waiting.
// When a guest thread faults, the waits still in progress are dumped as well.
//
// It also reports slow disk reads and slow shader/pipeline compiles (see ReportSlow).
//
// Off by default. Enable with the environment variable KYTY_WAIT_MONITOR=1; the report threshold
// defaults to 500 ms and can be changed with KYTY_WAIT_MONITOR_MS=<milliseconds>.
namespace Libs::LibKernel::WaitMonitor {

bool IsEnabled();

// Returns 0 when the monitor is disabled; pass the result to End() either way.
uint64_t Begin(const char* kind, const std::string& object_name);
void     End(uint64_t token);

// Slow operations (disk reads, shader and pipeline compiles). Callers time the operation, ask
// ShouldReportSlow() and only then build a description, so a disabled monitor costs one branch.
// Threshold: KYTY_WAIT_MONITOR_SLOW_MS, default 100 ms.
bool ShouldReportSlow(uint64_t elapsed_ns);
void ReportSlow(const char* kind, const std::string& detail, uint64_t elapsed_ns);

// Prints every wait still in progress. Safe to call from the fault handler: it never blocks.
void DumpInProgress(const char* reason);

// RAII helper for a wait that is about to block.
class Scope {
public:
	Scope(const char* kind, const std::string& object_name)
	    : m_token(IsEnabled() ? Begin(kind, object_name) : 0) {}
	~Scope() {
		if (m_token != 0) {
			End(m_token);
		}
	}
	Scope(const Scope&)            = delete;
	Scope& operator=(const Scope&) = delete;

private:
	uint64_t m_token;
};

} // namespace Libs::LibKernel::WaitMonitor

#endif /* KYTY_KERNEL_WAIT_MONITOR_H_ */
