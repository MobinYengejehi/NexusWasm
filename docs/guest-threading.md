# Guest threading and synchronization (planned)

See [Execution Scheduler](execution-scheduler.md) for the M:N scheduling
decision. The guest-facing goal is standard C++ and the matching supported
Wasm/WASI threading ABI, not a Nexus-only replacement for std::thread.

```cpp
std::mutex mutex;
std::condition_variable changed;
bool ready = false;

std::thread worker([&] {
    std::unique_lock lock(mutex);
    changed.wait(lock, [&] { return ready; });
    // Continue when the scheduler wakes this logical guest thread.
});
{
    std::lock_guard lock(mutex);
    ready = true;
}
changed.notify_one();
worker.join();
```

This example is a target, **not an API supported by the current runtime**.
The host may execute both guest threads on one native worker or distribute
them over authorized workers. A blocking guest operation must not hold that
one worker indefinitely; wait queues and readiness must integrate with
the execution scheduler. Guest thread creation reserves quota before
publishing the thread; failures unwind all partial allocations. Thread
exit, joining/detaching, cancellation, stack/TLS reaping and cancellation
of outstanding operations need explicit lifecycle rules.

True shared memory, atomics and thread-local state must follow the selected
ABI. Distinguish shared guest bytes from Host state and do not equate
native async functions with shared-memory threading. The compiler's atomic
wait instructions may need backend support beyond ordinary host imports:
see the feasibility gates. Unsupported operations must fail or be clearly
gated rather than silently block or emulate concurrency incorrectly.

Guest data races, incorrect lock ordering, missed signals and application
logic are the developer's responsibility. The runtime must protect Host
ownership, memory safety and process stability irrespective of guest logic;
optional debug diagnostics are helpful but cannot detect every race or
deadlock. See [Concurrency Safety](concurrency-safety.md).
