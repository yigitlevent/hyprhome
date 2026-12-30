#include "Json.hpp"

#include <charconv>
#include <cmath>
#include <cstdint>
#include <format>
#include <stdexcept>

namespace {
    struct Reader {
        const std::string& text;
        size_t             at = 0;

        [[noreturn]] void fail() const {
            throw std::runtime_error(std::format("not JSON at character {}", at));
        }

        char peek() {
            while (at < text.size() && (text[at] == ' ' || text[at] == '\n' || text[at] == '\t' || text[at] == '\r'))
                ++at;
            return at < text.size() ? text[at] : '\0';
        }

        void expect(char c) {
            if (peek() != c)
                fail();
            ++at;
        }

        bool word(const char* wanted) {
            const std::string WORD = wanted;
            if (text.compare(at, WORD.size(), WORD) != 0)
                return false;
            at += WORD.size();
            return true;
        }

        uint32_t hex() {
            if (at + 4 > text.size())
                fail();
            uint32_t   code = 0;
            const auto DONE = std::from_chars(text.data() + at, text.data() + at + 4, code, 16);
            if (DONE.ptr != text.data() + at + 4)
                fail();
            at += 4;
            return code;
        }

        static void append(std::string& out, uint32_t code) {
            if (code < 0x80)
                out += char(code);
            else if (code < 0x800) {
                out += char(0xC0 | code >> 6);
                out += char(0x80 | (code & 0x3F));
            } else if (code < 0x10000) {
                out += char(0xE0 | code >> 12);
                out += char(0x80 | (code >> 6 & 0x3F));
                out += char(0x80 | (code & 0x3F));
            } else {
                out += char(0xF0 | code >> 18);
                out += char(0x80 | (code >> 12 & 0x3F));
                out += char(0x80 | (code >> 6 & 0x3F));
                out += char(0x80 | (code & 0x3F));
            }
        }

        std::string string() {
            expect('"');
            std::string out;
            while (true) {
                if (at >= text.size())
                    fail();
                const char C = text[at++];
                if (C == '"')
                    return out;
                if (C != '\\') {
                    out += C;
                    continue;
                }
                if (at >= text.size())
                    fail();
                switch (const char ESCAPED = text[at++]) {
                    case 'n': out += '\n'; break;
                    case 't': out += '\t'; break;
                    case 'r': out += '\r'; break;
                    case 'b': out += '\b'; break;
                    case 'f': out += '\f'; break;
                    case 'u': {
                        uint32_t code = hex();
                        if (code >= 0xD800 && code < 0xDC00 && text.compare(at, 2, "\\u") == 0) {
                            at += 2;
                            code = 0x10000 + ((code - 0xD800) << 10) + (hex() - 0xDC00);
                        }
                        append(out, code);
                        break;
                    }
                    default: out += ESCAPED;
                }
            }
        }

        Json value(int depth = 0) {
            if (depth > 100)
                fail();
            switch (peek()) {
                case '{': {
                    Json::Object out;
                    ++at;
                    if (peek() == '}') {
                        ++at;
                        return out;
                    }
                    while (true) {
                        if (peek() != '"')
                            fail();
                        auto key = string();
                        expect(':');
                        out.emplace_back(std::move(key), value(depth + 1));
                        if (peek() != ',')
                            break;
                        ++at;
                    }
                    expect('}');
                    return out;
                }
                case '[': {
                    Json::Array out;
                    ++at;
                    if (peek() == ']') {
                        ++at;
                        return out;
                    }
                    while (true) {
                        out.push_back(value(depth + 1));
                        if (peek() != ',')
                            break;
                        ++at;
                    }
                    expect(']');
                    return out;
                }
                case '"': return string();
                default: break;
            }
            if (word("true"))
                return true;
            if (word("false"))
                return false;
            if (word("null"))
                return {};
            double     number = 0;
            const auto DONE   = std::from_chars(text.data() + at, text.data() + text.size(), number);
            if (DONE.ec != std::errc{})
                fail();
            at = DONE.ptr - text.data();
            return number;
        }
    };

    std::string quoted(const std::string& text) {
        std::string out = "\"";
        for (const char C : text) {
            if (C == '"' || C == '\\')
                (out += '\\') += C;
            else if (uint8_t(C) < 0x20)
                out += std::format("\\u{:04x}", int(C));
            else
                out += C;
        }
        return out + "\"";
    }
}

Json Json::parse(const std::string& text) {
    Reader reader{text};
    auto   out = reader.value();
    if (reader.peek() != '\0')
        reader.fail();
    return out;
}

std::string Json::dump(int depth) const {
    const std::string INDENT(depth + 1, ' '), END = "\n" + std::string(depth, ' ');
    if (const auto* B = std::get_if<bool>(&m_value))
        return *B ? "true" : "false";
    if (const auto* N = std::get_if<double>(&m_value))
        return std::isfinite(*N) ? std::format("{}", *N) : "0";
    if (const auto* S = std::get_if<std::string>(&m_value))
        return quoted(*S);
    std::string out;
    if (const auto* A = std::get_if<Array>(&m_value)) {
        for (const auto& item : *A)
            out += (out.empty() ? "\n" : ",\n") + INDENT + item.dump(depth + 1);
        return out.empty() ? "[]" : "[" + out + END + "]";
    }
    if (const auto* O = std::get_if<Object>(&m_value)) {
        for (const auto& [key, item] : *O)
            out += (out.empty() ? "\n" : ",\n") + INDENT + quoted(key) + ": " + item.dump(depth + 1);
        return out.empty() ? "{}" : "{" + out + END + "}";
    }
    return "null";
}

const Json& Json::operator[](const std::string& key) const {
    static const Json NOTHING;
    for (const auto& [name, value] : members()) {
        if (name == key)
            return value;
    }
    return NOTHING;
}

const Json::Array& Json::items() const {
    static const Array NONE;
    const auto*        A = std::get_if<Array>(&m_value);
    return A ? *A : NONE;
}

const Json::Object& Json::members() const {
    static const Object NONE;
    const auto*         O = std::get_if<Object>(&m_value);
    return O ? *O : NONE;
}

std::string Json::text(const std::string& otherwise) const {
    const auto* S = std::get_if<std::string>(&m_value);
    return S ? *S : otherwise;
}

double Json::number(double otherwise) const {
    const auto* N = std::get_if<double>(&m_value);
    return N ? *N : otherwise;
}

bool Json::truth() const {
    if (const auto* B = std::get_if<bool>(&m_value))
        return *B;
    if (const auto* S = std::get_if<std::string>(&m_value))
        return !S->empty();
    return number() != 0 || !items().empty() || !members().empty();
}
