#pragma once

#include <string>
#include <utility>
#include <variant>
#include <vector>

// Just enough JSON for hyprctl's answers, the settings and the saved session.
class Json {
  public:
    using Array  = std::vector<Json>;
    using Object = std::vector<std::pair<std::string, Json>>;

    Json() = default;
    Json(bool value) : m_value(value) {}
    Json(int value) : m_value(double(value)) {}
    Json(double value) : m_value(value) {}
    Json(const char* value) : m_value(std::string{value}) {}
    Json(std::string value) : m_value(std::move(value)) {}
    Json(Array value) : m_value(std::move(value)) {}
    Json(Object value) : m_value(std::move(value)) {}

    // Throws std::runtime_error when the text is not JSON.
    static Json parse(const std::string& text);
    std::string dump(int depth = 0) const;

    // Asking for something that is not there gives an empty value, never an error.
    const Json&   operator[](const std::string& key) const;
    const Array&  items() const;
    const Object& members() const;
    std::string   text(const std::string& otherwise = "") const;
    double        number(double otherwise = 0) const;
    bool          truth() const; // false, 0, "" and null are false
    bool          isNull() const {
        return std::holds_alternative<std::monostate>(m_value);
    }
    bool isText() const {
        return std::holds_alternative<std::string>(m_value);
    }

  private:
    std::variant<std::monostate, bool, double, std::string, Array, Object> m_value;
};
