// SPDX-FileCopyrightText: 2026 Peter Kruger and the Umbriel Bass contributors
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// Force-included into every file that sees NAM's headers (see CMakeLists.txt, N15), so it precedes nlohmann/json.hpp.
// nlohmann uses JSON_ASSERT for preconditions such as "this key exists" when NAM reads a const json with operator[];
// by default that's assert() (abort in Debug, undefined behaviour in Release). A damaged capture file can break those
// preconditions, so here they throw instead, and NamModel::load turns the exception into a readable error.
#ifdef __cplusplus
    #include <stdexcept>

namespace umbriel
{
struct JsonAssertion : std::logic_error
{
    using std::logic_error::logic_error;
};
} // namespace umbriel

    #define JSON_ASSERT(x) ((x) ? static_cast<void>(0) : throw ::umbriel::JsonAssertion("JSON precondition failed"))
#endif
