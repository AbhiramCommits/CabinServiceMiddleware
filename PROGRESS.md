# Progress

## Done

- **CI jobs.** Lint uses a pinned clang-format 20.1.8. Coverage counters are updated atomically, which
  removes the negative counts gcov reported (they came from threads racing, not from a parser bug).
  The fuzz script read the compiler id from a file that never contains it, so libFuzzer got no time
  limit; it now runs 10 seconds per target. All jobs pass.
- **IPC benchmark.** It published as fast as possible with up to 2,048 deliveries in flight, so its p99
  measured the backlog (5.3 to 9.5 ms in every earlier CI run, against a 2.6 ms limit). Latency is now
  measured at 5,000 msg/s from the time each message was due, with a tighter 1 ms limit. The flat-out
  run stays as a throughput test with a floor of 75,000 msg/s.
- **Broker race.** `cleanup()` closed the wake pipe while `stop()` could still write to it.
- **Real CAN path.** `scripts/run_vcan_latency.sh` measures CAN frame to service event over SocketCAN,
  and CI runs it with can-utils recording the bus.
- **README** rewritten from the committed result files.

## Blocked

- Nothing. A physical CAN bus would need hardware.
