// Shared by every test file: GoogleTest, plus the namespaces the tests use unqualified.
#pragma once

#include <gtest/gtest.h>

#include <string>

#include "solodolo.pb.h"
#include "streams/gnss.pb.h"
#include "streams/status.pb.h"
#include "streams/traffic.pb.h"

namespace dolo {}
using namespace dolo;
namespace pb = solodolo::v1;

// "prefix" + number, e.g. numbered("e", 3) == "e3". (Spelled with append because GCC 12 reports a false -Wrestrict
// on `"e" + std::to_string(i)`.)
inline std::string numbered(const char* prefix, int i) {
    std::string s(prefix);
    s += std::to_string(i);
    return s;
}
