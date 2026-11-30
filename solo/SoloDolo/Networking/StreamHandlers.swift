//
//  StreamHandlers.swift
//  SoloDolo
//
//  The Dolo streams this build can decode, and what to do with each message.
//
//  Dolo's data travels as named, versioned streams ("gnss" v1, "traffic" v1, ...). The ClientHello is generated
//  from this table, so Solo is only ever sent streams and versions listed here:
//    - a stream Dolo has that Solo doesn't list is never requested, however many there are;
//    - a stream an older Dolo lacks simply never arrives (see BridgeConnection.missingStreams);
//    - a newer Dolo that adds streams or versions keeps working, because Solo asks for what it knows.
//  None of that needs a new Solo build. See docs/streams.md.
//
//  To consume a new stream: run scripts/generate-proto.sh (its message type appears), then register one
//  StreamHandler in BridgeConnection.makeStreamHandlers().
//

import Foundation

/// One version of one Dolo stream that this build can decode.
struct StreamHandler {
    let stream: String
    let version: UInt32
    /// Decodes one message's payload and applies it. Throws if the payload doesn't parse.
    let apply: (Data) throws -> Void
}

/// The table of stream versions this build understands.
struct StreamHandlers {
    private struct Key: Hashable {
        let stream: String
        let version: UInt32
    }

    private let byKey: [Key: StreamHandler]
    /// Stream names in registration order, so the ClientHello is stable.
    private let order: [String]

    init(_ handlers: [StreamHandler]) {
        var byKey: [Key: StreamHandler] = [:]
        var order: [String] = []
        for handler in handlers {
            if !order.contains(handler.stream) { order.append(handler.stream) }
            byKey[Key(stream: handler.stream, version: handler.version)] = handler
        }
        self.byKey = byKey
        self.order = order
    }

    /// The handler for one stream version, or nil for anything this build doesn't know.
    func handler(stream: String, version: UInt32) -> StreamHandler? {
        byKey[Key(stream: stream, version: version)]
    }

    /// Every stream name with every version this build can decode. Becomes ClientHello.streams.
    var requests: [(stream: String, versions: [UInt32])] {
        order.map { name in
            let versions = byKey.keys.filter { $0.stream == name }.map(\.version).sorted()
            return (stream: name, versions: versions)
        }
    }
}
