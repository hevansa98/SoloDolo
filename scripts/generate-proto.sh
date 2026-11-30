#!/usr/bin/env bash
# Regenerates Solo's Swift protobuf code from the shared wire contract.
# Requires: brew install swift-protobuf   (provides protoc and protoc-gen-swift)
# Keep protoc-gen-swift's version in step with the SwiftProtobuf package in Xcode.
set -euo pipefail

repo_root="$(cd "$(dirname "$0")/.." && pwd)"
out_dir="$repo_root/solo/SoloDolo/Generated"

mkdir -p "$out_dir"
# The core protocol plus every stream's payload messages (proto/solodolo/v1/streams/*.proto).
cd "$repo_root/proto"
protoc \
  --proto_path=. \
  --swift_out="$out_dir" \
  --swift_opt=Visibility=Internal \
  --swift_opt=FileNaming=DropPath \
  solodolo/v1/solodolo.proto solodolo/v1/streams/*.proto

echo "Generated:"
ls "$out_dir"/*.pb.swift
echo "A new *.pb.swift file must also be added to the Xcode target once (File > Add Files)."
