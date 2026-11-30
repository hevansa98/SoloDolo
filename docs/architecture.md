# SoloDolo — System Architecture

**Dolo**, on a Raspberry Pi, decodes ADS-B traffic and reads GNSS. It streams both over TCP to **Solo**, an iPad dashboard.
The two halves share exactly one artifact: the wire contract under `proto/solodolo/v1/`: `solodolo.proto` (transport and handshake) plus one file per data stream in `streams/`.
Dolo's internals (components, GNSS receiver classes, UBX handling) are in [`dolo/ARCHITECTURE.md`](../dolo/ARCHITECTURE.md).

Sections marked *(planned)* describe intended behavior that isn't built yet. Everything else matches the code as of this revision.

## 1. System overview

```mermaid
flowchart LR
    subgraph RF["RF / Sensors"]
        ANT1(["1090 MHz antenna"])
        ANT2(["GNSS antenna"])
    end

    subgraph PI["Raspberry Pi — Dolo"]
        direction TB
        SDR["NooElec RTL-SDR<br/>(USB)"]
        GNSSHW["GNSS module<br/>MAX-M8Q (or GT-U7) on UART"]

        DUMP["dump1090-mutability<br/>SBS on localhost:30003"]
        GPSD["gpsd :2947<br/>(alternative source)"]

        DOLO["dolo (C++20, epoll)<br/>merge · range/bearing · 1 Hz snapshots<br/>:5555 protobuf · :5556 NDJSON debug"]
        AVAHI["avahi<br/>mDNS: _solodolo._tcp"]

        SDR --> DUMP
        DUMP -->|SBS lines| DOLO
        GNSSHW -->|"UBX + NMEA, /dev/ttyAMA0"| DOLO
        GNSSHW -.->|or| GPSD
        GPSD -.->|TPV / SKY JSON| DOLO
    end

    subgraph NET["Network"]
        LINK[["Ethernet (USB-C adapter)<br/>or shared LAN"]]
    end

    subgraph IPAD["iPad — Solo"]
        direction TB
        CONNECT["Connect screen<br/>host + port entry"]
        CONN["BridgeConnection<br/>NWConnection TCP client"]
        PARSE["FrameDecoder +<br/>swift-protobuf"]
        STATE["Observable state<br/>GPSStatus · TrafficSnapshot · Ownship"]
        UI["SwiftUI dashboard<br/>Map · GPS gumballs · closest-5 table"]
        CONNECT --> CONN --> PARSE --> STATE --> UI
    end

    ANT1 --> SDR
    ANT2 --> GNSSHW
    DOLO <--> LINK <--> CONN
    AVAHI -.->|advertised; Solo discovery planned| CONNECT
```

**Not built yet:**
- PPS time discipline (chrony). Dolo always reports `pps_locked: false`.
- A DHCP server on the Pi's `eth0`. The Pi and iPad currently need to share a network that hands out addresses.
- Bonjour discovery in Solo. Dolo advertises `_solodolo._tcp`, but Solo connects to a typed host and port.

## 2. Repository layout

| Path | What it is |
|---|---|
| `proto/solodolo/v1/solodolo.proto` | Wire contract for the transport and handshake. The single source of truth for both halves. Small and stable. |
| `proto/solodolo/v1/streams/*.proto` | One file per data stream: the payload messages (`gnss.proto`, `traffic.proto`, `status.proto`). See [`streams.md`](streams.md). |
| `dolo/` | Pi bridge (C++20, CMake). Self-contained: it never reads anything under `solo/`. See `dolo/README.md` and `dolo/ARCHITECTURE.md`. |
| `dolo/deploy/` | `install.sh`, `start.sh`, systemd unit, avahi service record |
| `solo/` | iPad app: Xcode project plus `README.md` |
| `solo/SoloDolo/` | iPad app sources (Xcode target `SoloDolo`) |
| `solo/SoloDolo/Generated/*.pb.swift` | Swift code generated from the `.proto` files (one per file). Don't edit by hand. |
| `scripts/generate-proto.sh` | Regenerates the Swift code. Run it after changing the `.proto`. |
| `solo/SoloDolo.xcodeproj` | Xcode project; depends on `apple/swift-protobuf` 1.40.x via SPM |
| `docs/` | This document, and [`streams.md`](streams.md) (how streams and their versions work) |

### Solo source map

Paths are relative to `solo/SoloDolo/`.

| File | Responsibility |
|---|---|
| `App/SoloDoloApp.swift` | Entry point; owns the single shared `BridgeConnection` |
| `Networking/BridgeConnection.swift` | TCP connection, handshake, receive loop, keepalive; publishes `status`, `gps`, `traffic`, and which streams Dolo granted |
| `Networking/StreamHandlers.swift` | The table of stream versions this build can decode; drives the `ClientHello` and routes each `StreamData` frame |
| `Networking/FrameCodec.swift` | 4-byte length-prefix framing; 1 MiB frame limit |
| `Networking/EndpointValidation.swift` | Host (IPv4 or hostname) and port (1–65535) validation |
| `Models/GPSStatus.swift` | Fix, satellites, HDOP, PPS, position, and their quality thresholds |
| `Models/Ownship.swift` | Ownship position: the current GPS fix, or the last known one; none before the first fix |
| `Models/CoordinateFormatter.swift` | Lat/lon as DD.MM.SSSS (seconds to hundredths) and altitude as ft MSL |
| `Models/NearbyAircraft.swift` | Distance/bearing from ownship; sorting by distance |
| `Views/ContentView.swift` | Connect screen; opens the dashboard once connected |
| `Views/DashboardView.swift` | Map + GPS tiles, ADS-B table below |
| `Views/TrafficMap.swift`, `GPSStatusPanel.swift`, `TrafficPanel.swift` | The three dashboard tiles |
| `Views/ConnectionIndicator.swift`, `StatusDot.swift`, `ValidatedFieldStyle.swift` | Shared UI pieces |

## 3. Connection and data flow

```mermaid
sequenceDiagram
    autonumber
    participant D as dump1090-mutability
    participant G as GNSS (NMEA serial or gpsd)
    participant B as dolo (Pi)
    participant I as Solo (iPad)

    Note over B: systemd starts dump1090, then dolo
    B->>D: connect localhost:30003 (retries every 5 s)
    B->>G: open /dev/ttyAMA0, or gpsd ?WATCH

    I->>B: TCP connect :5555 (host/port typed by the user)
    I->>B: Envelope{ClientHello{protocol_version: 2, app_version, streams: [gnss 1, traffic 1]}}
    Note over B: drops clients with no ClientHello within 10 s.<br/>An unsupported protocol_version gets a ServerHello naming Dolo's protocol, then a close
    B->>B: grant the highest version both sides know, per requested stream
    B-->>I: Envelope{ServerHello{protocol_version, bridge_version, pps_locked, streams (catalog), granted}}
    B-->>I: replay of the latest value of each granted stream

    loop Continuous
        G-->>B: position / fix updates
        B-->>I: Envelope{StreamData{gnss, v1, GnssFix}} (on each GNSS update)
        D-->>B: SBS MSG,1…8
        B->>B: merge per ICAO, prune after 60 s,<br/>range/bearing from GNSS or ownship_fallback
        B-->>I: Envelope{StreamData{traffic, v1, TrafficSnapshot}} @ traffic_hz (1 Hz)
    end

    loop Every 5 s (after ServerHello)
        I->>B: Envelope{Ping{seq}}
        B-->>I: Envelope{Pong{seq}}
    end

    Note over I: No pong for 10 s, a bad frame, or a closed socket<br/>sets status to failed, and clears GPS and traffic
```

- Each client has its own outgoing queue with limits per stream: for a state stream a newer frame replaces an unsent older one,
  and an event stream keeps a bounded backlog. A slow client therefore never stalls the server or the other streams.
- Streams, versions and the negotiation are explained in [`streams.md`](streams.md).
- Timing inside Dolo (startup, GNSS epochs, the UBX fallback) is in [`dolo/ARCHITECTURE.md`](../dolo/ARCHITECTURE.md#timing).

## 4. Solo connection states

### As built

```mermaid
stateDiagram-v2
    [*] --> Idle
    Idle --> Connecting: Connect tapped (host + port valid)
    Connecting --> Waiting: host unreachable (NWConnection retries)
    Waiting --> Connecting: path available
    Connecting --> Connected: ServerHello received, version matches
    Connecting --> Failed: refused / version mismatch / closed
    Connected --> Failed: socket closed / bad frame / no pong > 10 s
    Failed --> Connecting: Connect tapped
    Connected --> Connecting: Connect tapped again (replaces connection)
```

The status drives the gumball color: blue for idle or connecting, orange for waiting, green for connected, red for failed.
The dashboard opens automatically on **Connected**. Tapping the "D" gumball returns to the connect screen; the connection stays open.

### Planned

- **Discovering:** browse for `_solodolo._tcp`, and fall back to the typed address.
- **Stale:** no data for more than 3 s while still connected.
- **Backoff:** reconnect automatically after 1 s, 2 s, 4 s… up to 30 s, instead of stopping at **Failed**.

## 5. Wire protocol

Protocol Buffers (proto3) over one TCP socket per client. Port 5555 is protobuf; port 5556 is a read-only NDJSON mirror for debugging.
Dolo generates its C++ code with `protoc` at build time. Solo commits generated Swift (`scripts/generate-proto.sh`, protoc-gen-swift 1.40.0), which has to stay in step with the SwiftProtobuf package version.

### Framing

```
┌──────────────────────────┬──────────────────────────────┐
│ uint32 length (4 bytes,  │ Envelope (protobuf bytes,    │
│ big-endian)              │ `length` bytes)              │
└──────────────────────────┴──────────────────────────────┘
```

- Frames over **1 MiB** are rejected on both sides, and the connection is dropped.
- Every frame is exactly one `Envelope`, which carries `sent_unix_ms` and a `oneof payload`.
- The envelope is transport only: `ClientHello`, `ServerHello`, `Ping`, `Pong`, and `StreamData`. All *data* travels inside `StreamData`.
- Solo reads up to 64 KiB at a time and lets `FrameDecoder` split or join reads into whole frames.

### Messages

The `.proto` file is authoritative; this table is a summary.

| Payload | Direction | When | Key fields |
|---|---|---|---|
| `ClientHello` (10) | Solo → Dolo | First frame after connecting | `protocol_version` (2), `app_version` e.g. "1.0 (1)", `streams`: each stream Solo can decode with all its versions |
| `ServerHello` (11) | Dolo → Solo | Reply to `ClientHello` | `protocol_version`, `bridge_version`, `pps_locked`, `streams` (the catalog of everything Dolo offers), `granted` (what this connection gets) |
| `Ping` (12) / `Pong` (13) | Solo → Dolo / back | Every 5 s | `seq` echoed back |
| `StreamData` (20) | Dolo → Solo | Whenever a granted stream has a new value, plus a replay after the handshake | `stream`, `version`, `payload`: the serialized message for that stream and version |

The streams Dolo carries today (full rules and how to add one: [`streams.md`](streams.md)):

| Stream | Version | Payload message | Contents |
|---|---|---|---|
| `gnss` | 1 | `GnssFix` | `fix_mode`, lat/lon (2D/3D fix only), `satellites_used/visible`, optional `hdop`/`vdop`, altitude, speed, track, climb, horizontal error (the last two only over UBX or gpsd) |
| `traffic` | 1 | `TrafficSnapshot` | `aircraft[]` (full picture, not deltas), `messages_total` |
| `status` | 1 | `DoloStatus` | uptime, aircraft tracked, connected clients, dump1090 connected, GNSS receiver model |

Each `Aircraft` has: `icao_address`, and optional `callsign`, `squawk`, lat/lon, baro/geom altitude, ground speed, track and vertical rate.
It also has `on_ground`, freshness fields (`seen_s`, `seen_pos_s`, `rssi_dbfs`), and Dolo-computed `range_nm`, `bearing_true_deg` and `relative_alt_ft`.

### Schema rules

- **Never reuse or renumber field tags.** To retire a field, add `reserved <tag>;` and `reserved "<name>";`.
- New fields are `optional` or have a safe default, so older peers keep working.
- **A breaking change to a stream's payload is a new stream version** with a new message type, served alongside the old one.
  It does not touch `protocol_version`. See [`streams.md`](streams.md#rules-for-names-and-versions).
- Bump `protocol_version` (Dolo `kProtocolVersion`, Solo `BridgeConnection.protocolVersion`) only for a breaking change to
  `solodolo.proto` itself, which should be very rare. Dolo answers a mismatched client with its own protocol version before closing.
- Generated code is never hand-edited. Dolo regenerates on every build; Solo runs `scripts/generate-proto.sh`.

To change a payload or add a stream: edit or add a file under `proto/solodolo/v1/streams/`, following the rules above, then regenerate Solo's Swift code (Dolo regenerates its C++ automatically on the next build):

```bash
brew install swift-protobuf        # once; provides protoc and protoc-gen-swift
./scripts/generate-proto.sh        # regenerates solo/SoloDolo/Generated/*.pb.swift
```

### Debugging

```bash
nc <pi-address> 5556
# first line: the ServerHello with the catalog of every stream Dolo offers
# then one line per update:
# {"sentUnixMs":"1794420000123","stream":"traffic","version":1,"data":{"aircraft":[{"icaoAddress":10597059,"callsign":"UAL123",...}]}}
```

Port 5556 sends every stream as readable JSON, using the newest version Dolo can produce. Set `server.debug_port: null` in `dolo.yaml` to turn it off.

## 6. Ownship, range and bearing

| | With a 2D/3D GNSS fix | Fix lost | Never had a fix |
|---|---|---|---|
| **Dolo** (`range_nm`, `bearing_true_deg` in each `Aircraft`) | GNSS position | `ownship_fallback` in `dolo.yaml` | `ownship_fallback` |
| **Solo** ownship (map dot) | `GnssFix` lat/lon, blue dot | last known position, orange dot | none; no dot |
| **Solo** range/bearing (ADS-B table) | computed from ownship | computed from last known position | Dolo's `range_nm` / `bearing_true_deg` |

- Solo ignores `GnssFix` lat/lon unless `fix_mode` is 2D or 3D. Without a fix they arrive as proto3 zeros.
- The last known position survives disconnects and reconnects. It is cleared only when the app restarts.
- Solo computes distance (CoreLocation, in nautical miles) and initial great-circle bearing on the iPad, from each aircraft's lat/lon. Aircraft without a decoded position are left off the map and the table.
- Before the first fix, the map is centred on `Ownship.defaultMapCenter` (Lewisville City Hall, 33.0462, -96.9942). Nothing is drawn there.

## 7. Dashboard

| Tile | Content |
|---|---|
| Connection gumball "D" (top-left) | Connection status color; tap to return to the connect screen |
| Map (square) | Ownship dot (blue = current fix, orange = last known; hidden before any fix) and every positioned aircraft, rotated to its track (orange airborne, gray on ground). It starts about 30 nm across and recentres once, when the first position arrives. |
| GPS (square) | Four gumballs (thresholds below), then Lat/Lon as DD.MM.SSSS with N/S/E/W (e.g. `N 33.02.4632`, `W 096.59.3912`) and Alt in ft MSL (3D fix only). Position rows show "—" without a fix. |
| ADS-B (full width) | Closest 5 aircraft: callsign (or ICAO hex), distance, bearing, altitude (or GND), speed, track, squawk |

| GPS gumball | Green | Orange | Red | Gray |
|---|---|---|---|---|
| Fix | 3D | 2D | No fix | No data |
| Satellites (used) | 6 or more | 4–5 | fewer than 4 | No data |
| HDOP | 2 or less | up to 5 | over 5 | No data |
| PPS | Locked | Unlocked | — | No data |

## 8. Decisions

| Topic | Decision | Alternatives considered |
|---|---|---|
| Bridge language | C++20 with a single-threaded epoll loop (`dolo/`) | Python (asyncio), Go, Rust |
| Wire encoding | Protobuf (proto3), 4-byte big-endian length prefix | Varint prefix (`writeDelimitedTo`); NDJSON |
| Adding data | Named, versioned streams negotiated at connect and carried in one generic `StreamData` message; payloads in `streams/*.proto` | A `oneof` arm per data type (every new type changes the envelope and needs a new Solo build); `google.protobuf.Any` |
| Stream versions | Explicit integer per stream; a breaking change is a new message type served alongside the old one | Version only the whole protocol |
| Protobuf toolchain | libprotobuf + `protoc` at build time (Dolo); swift-protobuf 1.40 via SPM with committed generated code (Solo) | SwiftProtobuf build plugin; `buf` for linting and breaking-change checks |
| Traffic updates | Full snapshot at 1 Hz | Per-aircraft deltas (only if the link gets slower) |
| Debug visibility | NDJSON copy of the stream on :5556 | Debug-build-only switch in Solo |
| ADS-B source | `dump1090-mutability` SBS on localhost:30003 | dump1090-fa; polling `aircraft.json` |
| GNSS source | Straight from the UART, one `GnssReceiver` class per module (`gnss.receiver: max-m8q` uses UBX with an NMEA fallback; `gt-u7` uses NMEA), or gpsd (`gnss.receiver: gpsd`) | gpsd only |
| Solo addressing | Typed host/port (defaults 192.168.50.1:5555) | Bonjour discovery *(planned)*; DHCP on the Pi's eth0 *(planned)* |
| iPad network | USB-C Ethernet adapter (ideally with PD passthrough), or a shared LAN | Lightning adapter on older iPads |
| Time source | System clock; PPS via chrony *(planned)* | NTP only |
| iOS permissions | `NSLocalNetworkUsageDescription`; `NSBonjourServices = _solodolo._tcp` | — |

## 9. Known gaps

- **Solo:** no automatic reconnect or backoff, no Stale state, no Bonjour discovery, no Disconnect button (leaving the dashboard keeps the link open), and no unit tests.
- **Streams:**
  - Solo's stream-aware code (`StreamHandlers.swift` and the `BridgeConnection` changes) was written without a Swift compiler.
    Run `scripts/generate-proto.sh` and build in Xcode before relying on it.
  - Streams are chosen at connect. Changing them means reconnecting.
- **Dolo:**
  - PPS lock is never reported.
  - The gpsd path is tested only against canned messages.
  - If the GNSS source stops talking, the last fix is not marked stale.
  - After a restart, the first GNSS reports can be a few seconds old while the module's output queue drains.
- **End-to-end:** Solo has been tested against a local fake Dolo, not yet against a real Pi.
