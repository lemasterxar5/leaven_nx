// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Just enough JSON to read GitHub's list of releases and the community's.

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lsfg::json {

struct Value {
    enum class Kind { null, boolean, number, text, list, object };

    Kind kind{Kind::null};
    bool boolean{};
    double number{};
    std::string text;
    std::vector<Value> items;                          // a list's
    std::vector<std::pair<std::string, Value>> members;  // an object's

    // A member by its name; a null one when there is none.
    [[nodiscard]] const Value& operator[](std::string_view name) const noexcept;
};

// Empty when the text is not JSON, or is nested deeper than 32.
[[nodiscard]] std::optional<Value> parse(std::string_view text);

} // namespace lsfg::json
