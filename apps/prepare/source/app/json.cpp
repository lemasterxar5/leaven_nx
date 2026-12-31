// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "json.hpp"

#include <cstdint>
#include <cstdlib>

namespace leaven::app::json {
namespace {

class Reader {
public:
    explicit Reader(const std::string_view text) noexcept : text_(text) {}

    [[nodiscard]] bool whole(Value& out) {
        if (!value(out, 0)) {
            return false;
        }
        space();
        return at_ == text_.size();
    }

private:
    void space() noexcept {
        while (at_ < text_.size() && (text_[at_] == ' ' || text_[at_] == '\t' || text_[at_] == '\n' || text_[at_] == '\r')) {
            ++at_;
        }
    }
    [[nodiscard]] bool take(const char what) noexcept {
        space();
        if (at_ < text_.size() && text_[at_] == what) {
            ++at_;
            return true;
        }
        return false;
    }
    [[nodiscard]] bool word(const std::string_view what) noexcept {
        if (text_.substr(at_, what.size()) != what) {
            return false;
        }
        at_ += what.size();
        return true;
    }

    static void put(std::string& out, const std::uint32_t code) {
        if (code < 0x80U) {
            out += static_cast<char>(code);
        } else if (code < 0x800U) {
            out += static_cast<char>(0xC0U | (code >> 6U));
            out += static_cast<char>(0x80U | (code & 0x3FU));
        } else if (code < 0x10000U) {
            out += static_cast<char>(0xE0U | (code >> 12U));
            out += static_cast<char>(0x80U | ((code >> 6U) & 0x3FU));
            out += static_cast<char>(0x80U | (code & 0x3FU));
        } else {
            out += static_cast<char>(0xF0U | (code >> 18U));
            out += static_cast<char>(0x80U | ((code >> 12U) & 0x3FU));
            out += static_cast<char>(0x80U | ((code >> 6U) & 0x3FU));
            out += static_cast<char>(0x80U | (code & 0x3FU));
        }
    }

    [[nodiscard]] bool four(std::uint32_t& out) noexcept {
        if (at_ + 4U > text_.size()) {
            return false;
        }
        out = 0;
        for (int index = 0; index < 4; ++index) {
            const char digit = text_[at_++];
            out <<= 4U;
            if (digit >= '0' && digit <= '9') {
                out |= static_cast<std::uint32_t>(digit - '0');
            } else if (digit >= 'a' && digit <= 'f') {
                out |= static_cast<std::uint32_t>(digit - 'a' + 10);
            } else if (digit >= 'A' && digit <= 'F') {
                out |= static_cast<std::uint32_t>(digit - 'A' + 10);
            } else {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] bool string(std::string& out) {
        if (!take('"')) {
            return false;
        }
        while (at_ < text_.size()) {
            const char next = text_[at_++];
            if (next == '"') {
                return true;
            }
            if (next != '\\') {
                out += next;
                continue;
            }
            if (at_ >= text_.size()) {
                return false;
            }
            switch (text_[at_++]) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                std::uint32_t code = 0;
                if (!four(code)) {
                    return false;
                }
                if (code >= 0xD800U && code < 0xDC00U) {
                    std::uint32_t low = 0;
                    if (!word("\\u") || !four(low) || low < 0xDC00U || low > 0xDFFFU) {
                        return false;
                    }
                    code = 0x10000U + ((code - 0xD800U) << 10U) + (low - 0xDC00U);
                }
                put(out, code);
                break;
            }
            default:
                return false;
            }
        }
        return false;
    }

    [[nodiscard]] bool value(Value& out, const int depth) {
        if (depth > 32) {
            return false;
        }
        space();
        if (at_ >= text_.size()) {
            return false;
        }
        switch (text_[at_]) {
        case '{':
            ++at_;
            out.kind = Value::Kind::object;
            if (take('}')) {
                return true;
            }
            do {
                std::pair<std::string, Value> member;
                if (!string(member.first) || !take(':') || !value(member.second, depth + 1)) {
                    return false;
                }
                out.members.push_back(std::move(member));
            } while (take(','));
            return take('}');
        case '[':
            ++at_;
            out.kind = Value::Kind::list;
            if (take(']')) {
                return true;
            }
            do {
                Value item;
                if (!value(item, depth + 1)) {
                    return false;
                }
                out.items.push_back(std::move(item));
            } while (take(','));
            return take(']');
        case '"':
            out.kind = Value::Kind::text;
            return string(out.text);
        case 't':
            out.kind = Value::Kind::boolean;
            out.boolean = true;
            return word("true");
        case 'f':
            out.kind = Value::Kind::boolean;
            return word("false");
        case 'n':
            return word("null");
        default: {
            std::size_t end = at_;
            while (end < text_.size() && std::string_view{"+-.0123456789eE"}.find(text_[end]) != std::string_view::npos) {
                ++end;
            }
            if (end == at_) {
                return false;
            }
            const std::string digits(text_.substr(at_, end - at_));
            char* stop = nullptr;
            out.kind = Value::Kind::number;
            out.number = std::strtod(digits.c_str(), &stop);
            at_ = end;
            return stop == digits.c_str() + digits.size();
        }
        }
    }

    std::string_view text_;
    std::size_t at_{};
};

} // namespace

const Value& Value::operator[](const std::string_view name) const noexcept {
    static const Value none;
    for (const auto& member : members) {
        if (member.first == name) {
            return member.second;
        }
    }
    return none;
}

std::optional<Value> parse(const std::string_view text) {
    Value out;
    if (!Reader(text).whole(out)) {
        return std::nullopt;
    }
    return out;
}

} // namespace leaven::app::json
