# CabinServiceMiddleware

C++17 service middleware for a vehicle cabin. CAN signals, seat, HVAC, lighting and driver-profile
services run as separate processes and talk over a SOME/IP-style protocol; a gateway exposes them
as REST. One interface definition file generates the types, serialization, service stubs and docs.

Everything runs on an ordinary Linux or macOS machine; SocketCAN needs Linux.

## Results

Measured in CI on a GitHub-hosted Ubuntu 26.04 runner.

| What | p50 | p95 | p99 | Max |
| --- | ---: | ---: | ---: | ---: |
| CAN frame on `vcan0` to service event | 50 µs | 60 µs | 72 µs | 910 µs |
| Publish to receive, 5,000 msg/s, 2 subscribers | 97 µs | 110 µs | 117 µs | 2,663 µs |
| Apply a driver profile (seat, HVAC, lights), debug build | 1,182 µs | 1,303 µs | 1,459 µs | 1,582 µs |

- **CAN:** 5,000 frames went over a virtual CAN interface and all 5,000 came back as events;
  `candump` recorded the same 5,000 on the bus.
- **Throughput:** 151,926 messages/s with 2 subscribers and nothing dropped. At that load a message
  waits in a backlog of up to 2,048 deliveries, so its p99 is 2,893 µs.

| Check | Result |
| --- | --- |
| Tests | 306 on Linux: 253 generated from the interface definition, 53 hand-written |
| Sanitizers | ASan + UBSan on the whole suite and TSan on broker, gateway and profiles: clean |
| Fuzzing | libFuzzer, 10 s per target: 10.1 M runs on frames, 1.3 M on signal decoding, no crash |
| Coverage of `src/` | 65.6% of lines, 78.0% of functions |

Files: [`results/`](results). CI fails when a number crosses its limit in
[`thresholds.json`](thresholds.json).

### What is validated and what is not

- **Validated:** the full path from a SocketCAN socket to a subscriber, the REST path to the
  services, version negotiation, and behaviour on damaged frames.
- **Not validated:** a physical CAN bus or ECU, a real SOME/IP stack, automotive hardware, and any
  safety certification.

## Architecture

```
  CAN ECUs / candump capture                 REST client (curl, vehicle HMI)
            │                                          │ HTTP/1.1
            ▼                                          ▼
  ┌───────────────────┐                      ┌──────────────────────┐
  │ signald           │                      │ cabin-gateway        │
  │ ICanSource        │                      │ /healthz             │
  │  replay | SocketCAN│                     │ /v1/signals          │
  │ SignalCodec       │                      │ /v1/profiles/{id}    │
  │ SignalCache       │                      │ .../apply            │
  └────────┬──────────┘                      └──────────┬───────────┘
           │ NOTIFY SignalChanged                       │ IDL RPC
           ▼                                            ▼
  ┌──────────────────────────────────────────────────────────────────┐
  │ cabind                                                           │
  │  OFFER/FIND/SERVICE_AVAILABLE, SUBSCRIBE/NOTIFY, REQUEST/RESPONSE│
  │  per-client bounded queues, CRC, major/minor negotiation         │
  └───▲──────────────▲──────────────▲──────────────▲─────────────────┘
      │              │              │              │
  ┌───┴────┐    ┌────┴────┐    ┌────┴─────┐   ┌────┴─────────────────┐
  │ Seat   │    │ HVAC    │    │ Lighting │   │ Personalization      │
  │Service │    │Service  │    │ Service  │   │ Get/Put/ApplyProfile │
  └────────┘    └─────────┘    └──────────┘   │ profiles.json (v1.2) │
                                              └──────────────────────┘
```

- **One definition.** `tools/idlc.py` turns `idl/cabin.yaml` into the types with ranges, the
  serialization, the client and server stubs, the CAN mapping, a schema and
  [`docs/api_v1.md`](docs/api_v1.md). CI fails if generated code differs from the generator output.
- **Wire format.** Every frame carries an interface version, a trace id and a CRC. A different
  major version is rejected; a newer minor version is accepted and its new fields get defaults.
- **Discovery.** Services offer themselves to the broker and clients look them up, so no component
  knows another's address.
- **Tracing.** A trace id follows a request from the HTTP header through every process;
  `tools/logtool.py trace` rebuilds the timeline.

More: [deployment](docs/deployment.md), [safety rationale](docs/safety.md),
[mapping to vSomeIP and gRPC](docs/gateway_mapping.md),
[a worked incident](docs/incident_report.md).

## How to run

Needs CMake 3.20+, a C++17 compiler, Python 3 and `curl`. The first configure downloads GoogleTest.

```sh
./scripts/build.sh        # build/ (Debug) and build-release/ (Release)
./scripts/test.sh
./scripts/demo.sh         # starts every process, stores a profile over REST and applies it
```

Benchmarks:

```sh
./build-release/bench_ipc --messages 50000 --rate 5000 --subscribers 2                       # latency
./build-release/bench_ipc --messages 200000 --subscribers 2 --out results/ipc_throughput.json
python3 tools/check_thresholds.py
```

CAN on Linux:

```sh
sudo ./scripts/setup_vcan.sh vcan0
./scripts/run_vcan_latency.sh vcan0 5000
./build/signald --source socketcan:vcan0 --runtime-dir /tmp/cabin
```

Recorded traffic works on any system: `./build/signald --source replay:captures/cabin_normal.log --once`.

Quality gates: `./scripts/run_sanitizers.sh`, `./scripts/run_coverage.sh`, `./scripts/run_fuzz_smoke.sh`,
or `./scripts/ci_local.sh` for most of CI at once. Formatting uses clang-format 20.1.8.

## Limitations

- The transport is a Unix-socket broker shaped like SOME/IP, not SOME/IP itself.
- The broker is a single point of failure.
- CAN mappings are written in the interface file; there is no DBC or ARXML import.
- The CRC catches accidental damage, not a malicious sender.
- The ASIL levels in the docs are a rationale, not a certification.
- Latencies come from a shared virtual machine without a real-time kernel.

## What I learned

- **I was measuring my own backlog.** My first latency test published as fast as it could, so its p99 of 5 to 10 ms was mostly
  queueing. At a fixed 5,000 messages per second the p99 is 117 µs. Latency and throughput need separate tests.
- **Impossible numbers are a clue.** The coverage tool reported negative counts, which looked like a tool bug. The cause was
  threads racing on the counters, and atomic updates fixed it.
- **Shutdown code has races too.** My broker closed its wake pipe while another thread could still write to it.
- **A test limit has to be checked.** My fuzz script looked for the compiler name in a file that never contains it, so the time
  limit was never applied.
- **Tight limits are useful only when the measurement is right.** After fixing the benchmark I could lower the latency limit from
  2.6 ms to 1 ms.

## Licence

See [LICENSE](LICENSE).
