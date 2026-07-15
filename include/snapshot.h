#pragma once

#include <string>

#include "matching_engine.h"

// Binary snapshot format (little-endian, fixed-width fields):
//   magic "LOBSNAP\0" | u32 version | engine header | u64 restingCount | orders...
//   | u64 stopCount | orders... | u64 FNV-1a checksum of everything before it
//
// Fields are written one by one, never as a raw struct dump, so padding and
// compiler layout cannot corrupt the file. The file is written to a temporary
// path, flushed to disk, then renamed over the old snapshot, so a crash mid-write
// always leaves the previous good snapshot in place.
namespace snapshot {

bool write(const std::string& path, const EngineState& state, std::string* err = nullptr);

// Returns false if the file is missing, truncated, or fails the checksum.
bool read(const std::string& path, EngineState& state, std::string* err = nullptr);

}  // namespace snapshot
