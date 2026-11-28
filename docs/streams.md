# Streams: adding data without breaking Solo

Dolo's data reaches Solo as **streams**. This document explains how streams work, the rules that keep them compatible,
and how to add or change one.

- [The idea](#the-idea)
- [How a connection negotiates streams](#how-a-connection-negotiates-streams)
- [The current streams](#the-current-streams)
- [Which Solo works with which Dolo](#which-solo-works-with-which-dolo)
- [Rules for names and versions](#rules-for-names-and-versions)
- [Adding a stream](#adding-a-stream)
- [Changing a stream](#changing-a-stream)
- [Delivery: what a slow client sees](#delivery-what-a-slow-client-sees)
- [Limits](#limits)

## The idea

The goal: **Dolo can gain streams, and Solo can move between Dolos, without rebuilding Solo each time.**

- Each stream has a **name** (`"gnss"`) and a **version** (`1`). Both are plain values sent at runtime.
- The protobuf *envelope* never mentions any particular stream. Every stream rides in one generic message, `StreamData`.
  Adding a stream therefore never changes the envelope, the handshake, or any other stream.
- At connect time Solo says which streams and versions **it can decode**. Dolo advertises everything **it can produce**,
  then grants the highest version both sides know for each stream.
- Dolo sends only what was granted. Solo ignores anything it does not recognise.

What that buys you:

| Situation | What happens |
|---|---|
| Dolo gets a new stream | Solo never asked for it, so nothing changes for Solo |
| Dolo has 200 streams, Solo understands 3 | Solo requests 3 and receives 3. The other 197 cost nothing on the wire |
| Dolo adds `gnss` v2 and keeps v1 | An old Solo keeps getting v1; a new Solo gets v2. Both at the same time |
| Solo connects to an older Dolo that lacks a stream | That stream is simply not granted; the others work |
| Dolo's streams are slow or chatty | Each stream has its own queue, so one cannot starve another |

## How a connection negotiates streams

```mermaid
sequenceDiagram
    autonumber
    participant S as Solo
    participant D as Dolo

    S->>D: ClientHello, protocol 2, streams: gnss [1], traffic [1]
    Note over D: 10 s clock starts at connect
    D->>D: for each requested stream, pick the highest common version
    D-->>S: ServerHello with the catalog of everything Dolo offers
    D-->>S: ...and granted: gnss 1, traffic 1
    D-->>S: replay of the newest gnss and traffic values
    loop while connected
        D-->>S: StreamData gnss v1 (a GnssFix)
        D-->>S: StreamData traffic v1 (a TrafficSnapshot)
    end
    Note over D,S: status v1 is in the catalog, but Solo did not ask, so it is never sent
```

- **`ClientHello.streams`:** one entry per stream the client can decode, each listing *every* version it understands.
- **`ServerHello.streams` (the catalog):** every stream Dolo has, with its versions and a description. For diagnostics:
  it shows what a newer Solo could request.
- **`ServerHello.granted`:** what *this* connection receives, one `(stream, version)` per granted stream.
- **`StreamData`:** `stream` + `version` + `payload`, where `payload` is the serialized message type defined for
  that pair. Every frame is self-describing, so a receiver needs no state to decode it.
- **Replay:** right after the hello, Dolo sends the newest value of each granted *state* stream, so a new connection has
  data immediately.

### One Dolo, two different Solos

```mermaid
sequenceDiagram
    participant O as Older Solo (knows gnss v1)
    participant N as Newer Solo (knows gnss v1 and v2)
    participant D as Dolo (serves gnss v1 and v2)

    O->>D: ClientHello gnss [1]
    D-->>O: granted gnss 1
    N->>D: ClientHello gnss [1, 2]
    D-->>N: granted gnss 2
    Note over D: a new GNSS fix arrives
    D-->>O: StreamData gnss v1 (payload built as the v1 message)
    D-->>N: StreamData gnss v2 (payload built as the v2 message)
    Note over D: each version is encoded once per update, and only if some client was granted it
```

### Refusing a mismatched protocol

- The envelope and handshake have their own number, `protocol_version` (currently **2**).
- It changes only for a breaking change to `solodolo.proto` itself, which should be very rare. Streams never bump it.
- On a mismatch, Dolo answers with a `ServerHello` that carries only its `protocol_version`, then closes.
  Solo shows "Dolo speaks protocol v2, Solo speaks v1" instead of a bare dropped connection.

## The current streams

| Stream | Version | Payload message | Defined in | Sent | Delivery |
|---|---|---|---|---|---|
| `gnss` | 1 | `GnssFix` | `streams/gnss.proto` | on every GNSS update (only if a receiver is configured) | latest |
| `traffic` | 1 | `TrafficSnapshot` | `streams/traffic.proto` | at `traffic_hz` (default 1 Hz) | latest |
| `status` | 1 | `DoloStatus` | `streams/status.proto` | once a second | latest |

- `gnss` is only offered when `gnss.enabled` is true, so the catalog never advertises what cannot be sent.
- `status` is Dolo's own health: uptime, aircraft tracked, connected Solo apps, whether dump1090 is connected, and the
  GNSS receiver model. Solo does not use it yet. It exists as the worked example of adding a stream with no Solo change.
- You can see the live catalog and data in readable form with `nc <pi> 5556`.

## Which Solo works with which Dolo

| Solo | Dolo | Result |
|---|---|---|
| same streams and versions | same | everything works |
| knows fewer streams | newer, has extra streams | works; the extras are never requested |
| knows a stream | older, lacks it | the connection works; that stream is not granted (`missingStreams`), its UI shows "no data" |
| knows `gnss` v1 only | has `gnss` v1 and v2 | gets v1, as long as Dolo still serves it |
| knows `gnss` v1 only | retired `gnss` v1, only v2 | `gnss` is not granted; other streams work |
| knows `gnss` v2 | has `gnss` v1 and v2 | gets v2 |
| built for protocol 1 (before streams) | this Dolo | refused with a clear protocol message |
| any | different `protocol_version` | refused with a clear protocol message |

## Rules for names and versions

**Names**
- Lowercase letters, digits, `_` and `.`; start with a letter; at most 64 characters (`gnss`, `radio.rssi`).
- A name is a permanent identifier. Never reuse one for different data.

**What a version means**
- A version fixes the payload **message type and its meaning**, e.g. `gnss` v1 is `GnssFix`.
- Versions are whole numbers starting at 1. They need not be consecutive.

**Changing a stream without a new version** (compatible)
- Add a new field to the payload message, as `optional` (or something whose default is safe).
- Never remove, renumber or repurpose a field. To retire one, `reserved` its number and name.
- Older Solos ignore fields they do not know. Newer Solos treat a missing field as "not provided".

**Changing a stream with a new version** (breaking)
- Anything else, such as changing a field's meaning or units, or restructuring the message.
- Create a **new message type** (e.g. `GnssFixV2`) and serve it as version 2, *alongside* version 1.

**Messages and sizes**
- Each stream message must fit in one frame: under 1 MiB.
- The whole catalog must also fit in one `ServerHello` frame. An entry is roughly 60 bytes, so this allows thousands of streams.

## Adding a stream

Worked example: the `status` stream. Nothing in the hub, the envelope, the handshake, or Solo changed.

**On Dolo** (four steps):

1. **Define the message** in its own file, `proto/solodolo/v1/streams/status.proto`:

   ```proto
   message DoloStatus {
     uint32 uptime_s         = 1;
     uint32 aircraft_tracked = 2;
     uint32 clients          = 3;
     bool   adsb_connected   = 4;
     string gnss_receiver    = 5;
   }
   ```

   CMake picks up every file in `streams/` automatically.

2. **Define the stream** in `dolo/src/app/streams.cpp`, in `defineAll()`:

   ```cpp
   hub.defineStream({.name = kStatus, .description = "Dolo's own health", .versions = {1}});
   ```

3. **Add a publish function** in the same file:

   ```cpp
   void publishStatus(Hub& hub, solodolo::v1::DoloStatus status) {
       hub.publish(kStatus, onlyVersion(1, std::move(status)));
   }
   ```

4. **Call it where the data is produced** (`app/main.cpp`, a one-second timer for `status`).

Then add a test. `tests/app/streams_test.cpp` shows the pattern: define, publish, read it back as a client.

**On Solo** (only if Solo should *use* the stream; otherwise do nothing):

1. Run `scripts/generate-proto.sh` on the Mac. The new message type (`SDDoloStatus`) appears.
2. Add one line to `makeStreamHandlers()` in `BridgeConnection.swift`:

   ```swift
   StreamHandler(stream: "status", version: 1) { [weak self] payload in
       self?.doloStatus = try SDDoloStatus(serializedBytes: payload)
   },
   ```

3. Show it in the UI.

That is the only Solo change. Dolos that do not have `status` simply never grant it.

**Delivery choice:** pass `.delivery = Delivery::Queued` for a stream of *events* where every value matters (the default,
`Latest`, is for state where only the newest value matters). See [below](#delivery-what-a-slow-client-sees).

## Changing a stream

Worked sketch: `gnss` gets a breaking change, so version 2 is added while version 1 keeps working.

1. Add `GnssFixV2` to `streams/gnss.proto` (leave `GnssFix` untouched).
2. In Dolo, declare both versions and build whichever one is asked for:

   ```cpp
   hub.defineStream({.name = kGnss, .description = "...", .versions = {1, 2}});

   void publishGnss(Hub& hub, const GnssState& state) {
       hub.publish(kGnss, [state](uint32_t version) -> std::shared_ptr<const google::protobuf::Message> {
           if (version == 1) return std::make_shared<solodolo::v1::GnssFix>(state.toProto());
           if (version == 2) return std::make_shared<solodolo::v1::GnssFixV2>(state.toProtoV2());
           return nullptr;
       });
   }
   ```

3. Update Solo when convenient: register `StreamHandler(stream: "gnss", version: 2)` as well. It then requests `[1, 2]` and
   gets v2 from the new Dolo and v1 from an old one.

**Retiring a version:** remove it from Dolo only once no Solo you care about still asks for it.
Dolo logs what each client was granted when it connects:

```text
client fd 7 connected (1.0 (3)): granted gnss:1 traffic:1 (Dolo offers 3 streams)
```

If `gnss:1` still appears, a Solo still depends on v1.

## Delivery: what a slow client sees

Each client gets its own queue, with limits **per stream**, so a busy stream cannot crowd out the others.

| Delivery | For | What a slow client gets | Replayed on connect |
|---|---|---|---|
| `Latest` (default) | state: position, traffic picture, health | an unsent older frame is replaced by the newer one, so it only ever sees current values | yes |
| `Queued` | events: every value matters | up to 8 queued frames per stream; the oldest is dropped first | no |

```text
Slow client, "traffic" updating every second and a busy "events" stream:

  queue before:  traffic(t=1)  events e1 e2 e3 ... e8
  new traffic(t=2) arrives -> replaces traffic(t=1)          (Latest)
  new event e9 arrives     -> drops e1, keeps e2 ... e9       (Queued, 8 per stream)
  "events" can never push "traffic" out, however fast it runs.
```

- A frame already partly written to the socket is never dropped, so a receiver never sees half a frame.
- A global cap of 512 queued frames per client is a final safety net.

## Limits

- **Stream count:** not a practical limit. Solo's request is small, Dolo's per-client state is a small map, and the catalog
  is one frame. Tests run with 300 streams and a client using 2.
- **Message size:** under 1 MiB per message.
- **Rate:** streams are independent, but all share one TCP connection per client, so total bandwidth is the limit.
- **Ordering:** frames of one stream arrive in order. Different streams have no ordering relationship.
- **No resubscribe yet:** streams are chosen at connect. To change them, reconnect. (A later `Subscribe` message could
  be added to the envelope without breaking anything, in the same way streams were.)
