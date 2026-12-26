# Networking and Polling

NexusWasm plans to preserve standard WASI networking frontends while introducing host-controlled policy and replaceable backends.

## Policy examples

```text
TCP: allowed
UDP: denied
DNS: allowed
Bind: localhost only
Ports: 3000-3010
Maximum sockets: 5
```

## Provider virtualization

A host may map a logical network endpoint to something that is not an OS socket.

```text
guest connect("service.internal")
      ↓
NetworkService
      ↓
VirtualNetworkProvider
      ↓
internal host service
```

## Polling

Guest semantics remain portable.

Backend implementations may use platform mechanisms such as epoll, kqueue, or Windows-specific readiness mechanisms without exposing those APIs to guest code.

## Async

Network waits should integrate with Wasmtime-native async execution rather than blocking a Store or wrapping blocking work in `std::async`.

## Library interoperability and live quotas (planned)

The Network/Poll Service must expose standard frontends where supported by
the guest ABI/toolchain; a guest library implementing RPC, TLS or HTTP/2
can use them if its required sockets, DNS, entropy, clocks, polling, file
and threading interfaces are supported. Merely providing TCP/UDP does not
guarantee that an unmodified gRPC library or every language target builds.
Keep providers replaceable, allow UDP to be disabled independently, and
separate live connection/listener/operation limits from cumulative or
rate budgets. For example, a quota of eight live TCP sockets returns one
unit when an authorized socket is fully closed/reaped. Reserve against
all ancestor limits. Async recv/connect/poll waits integrate with the
[M:N scheduler](execution-scheduler.md) and do not block a sole native worker.
